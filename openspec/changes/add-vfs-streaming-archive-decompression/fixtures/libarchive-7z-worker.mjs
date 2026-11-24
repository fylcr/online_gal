import createProbe from './libarchive-7z-probe.mjs';

const ARCHIVE_OK = 0;
const ARCHIVE_EOF = 1;
let session;

async function open({ blob, url, size, etag, target, fullTrace }) {
  if (!Number.isSafeInteger(size) || size < 32 || (blob ? blob.size !== size : !url)) {
    throw new Error('Invalid source size or location');
  }
  const phases = {};
  const operations = fullTrace ? [] : undefined;
  let phase = 'open';
  let sourceError;
  let allocPeakBytes = 0;
  let wasmPeakBytes = 0;
  let peakReadBytes = 0;
  let peakInputScratchBytes = 0;
  let peakOutputBlockBytes = 0;
  let deliveredBytes = 0;
  let blocks = 0;
  const started = performance.now();
  const trace = (record) => operations?.push({ phase, ...record });
  const metrics = () => phases[phase] ??= { reads: 0, bytes: 0, seeks: 0, skips: 0 };
  const module = await createProbe({
    async probeRead(offset, length, destination) {
      try {
        const end = offset + length - 1;
        if (blob) {
          const buffer = await blob.slice(offset, end + 1).arrayBuffer();
          if (buffer.byteLength !== length) throw new Error('Short Blob read');
          peakInputScratchBytes = Math.max(peakInputScratchBytes, buffer.byteLength);
          module.HEAPU8.set(new Uint8Array(buffer), destination);
        } else {
          const abort = new AbortController();
          try {
            const response = await fetch(url, {
              headers: { Range: `bytes=${offset}-${end}` }, cache: 'no-store', signal: abort.signal,
            });
            const expectedRange = `bytes ${offset}-${end}/${size}`;
            const contentLength = response.headers.get('Content-Length');
            if (response.status !== 206 || response.headers.get('Content-Range') !== expectedRange
              || (etag && response.headers.get('ETag') !== etag)
              || (contentLength !== null && Number(contentLength) !== length) || !response.body) {
              throw new Error(`Invalid HTTP range response (${response.status}) for ${expectedRange}`);
            }
            let copied = 0;
            const reader = response.body.getReader({ mode: 'byob' });
            // One fixed scratch buffer per callback. The extra byte detects an overlong body.
            let scratch = new ArrayBuffer(length + 1);
            peakInputScratchBytes = Math.max(peakInputScratchBytes, scratch.byteLength);
            for (;;) {
              const { done, value } = await reader.read(new Uint8Array(scratch, 0, length - copied + 1));
              if (done) break;
              if (value.length > length - copied) throw new Error('Long HTTP byte-source read');
              module.HEAPU8.set(value, destination + copied);
              copied += value.length;
              scratch = value.buffer;
            }
            if (copied !== length) throw new Error('Short HTTP byte-source read');
          } catch (error) {
            abort.abort();
            throw error;
          }
        }
        const row = metrics();
        row.reads++;
        row.bytes += length;
        peakReadBytes = Math.max(peakReadBytes, length);
        trace({ type: 'read', offset, length });
        return length;
      } catch (error) {
        sourceError = error.message;
        return -1;
      }
    },
    probeMove(skip, offset) {
      const type = skip ? 'skip' : 'seek';
      metrics()[`${type}s`]++;
      trace({ type, offset });
    },
  });
  const call = (name, pointer) => module.ccall(name, 'number', ['number'], [pointer], { async: true });
  const allocatedStartBytes = module._probe_allocated();
  const wasmStartBytes = module.HEAPU8.byteLength;
  function sample() {
    allocPeakBytes = Math.max(allocPeakBytes, module._probe_allocated());
    wasmPeakBytes = Math.max(wasmPeakBytes, module.HEAPU8.byteLength);
  }
  const pointer = module._probe_new(size);
  if (!pointer) throw new Error('Allocation failed');
  const string = (p) => p ? module.UTF8ToString(p) : '';
  const version = string(module._probe_version());
  const lzmaVersion = string(module._probe_lzma_version());
  function check(status, action) {
    sample();
    if (status !== ARCHIVE_OK) {
      const detail = sourceError ?? string(module._probe_error(pointer));
      throw new Error(`${action} (${status}): ${detail}`);
    }
  }
  function finish(completion) {
    phase = 'close';
    const freeStatus = module._probe_free(pointer);
    sample();
    return {
      version, lzmaVersion, phases, operations, completion, freeStatus, deliveredBytes, blocks,
      peakReadBytes, peakInputScratchBytes, peakOutputBlockBytes, allocatedStartBytes, allocPeakBytes,
      allocatedAfterFreeBytes: module._probe_allocated(), wasmStartBytes, wasmPeakBytes,
      elapsedMs: performance.now() - started,
    };
  }
  session = {
    finish,
    async pull() {
      phase = 'data';
      const status = await call('probe_block', pointer);
      if (status === ARCHIVE_EOF) {
        sample();
        session = undefined;
        return { report: finish('entry-eof') };
      }
      check(status, 'read block');
      const offset = module._probe_block_offset(pointer);
      const length = module._probe_block_size(pointer);
      if (offset !== deliveredBytes || !length) throw new Error('Unexpected 7z data block');
      const start = module._probe_block_pointer(pointer);
      const chunk = module.HEAPU8.slice(start, start + length);
      deliveredBytes += length;
      blocks++;
      peakOutputBlockBytes = Math.max(peakOutputBlockBytes, chunk.length);
      return { chunk };
    },
  };
  check(await call('probe_open', pointer), 'open');
  phase = 'headers';
  const entries = [];
  for (;;) {
    const status = await call('probe_next', pointer);
    if (status === ARCHIVE_EOF) {
      sample();
      if (target) throw new Error(`Entry not found: ${target}`);
      session = undefined;
      return { entries, report: finish('index-eof') };
    }
    check(status, 'next header');
    const name = string(module._probe_path(pointer));
    const entry = { name, size: module._probe_size(pointer) };
    if (name === target) return { entry };
    if (!target) entries.push(entry);
  }
}

self.onmessage = async ({ data }) => {
  try {
    let result;
    if (data.op === 'open') {
      result = await open(data.input);
    } else if (data.op === 'pull') {
      result = await session.pull();
    } else if (data.op === 'cancel') {
      result = { report: session.finish('cancelled') };
      session = undefined;
    } else {
      throw new Error(`Unknown operation: ${data.op}`);
    }
    self.postMessage(result, result.chunk ? [result.chunk.buffer] : []);
  } catch (error) {
    session?.finish('error');
    session = undefined;
    self.postMessage({ error: error.message });
  }
};
