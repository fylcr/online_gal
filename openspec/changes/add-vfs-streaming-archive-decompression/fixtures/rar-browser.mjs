import { sha256 } from '@noble/hashes/sha2.js';
import createModule from '/rar-probe.mjs';

const OK = 0;
const EOF = 1;
const SEEK_OFFSET = 4 * 1024 ** 2 + 53;
const SEEK_LENGTH = 32 * 1024;
const hex = (value) => Array.from(value, (byte) => byte.toString(16).padStart(2, '0')).join('');

async function probe({ source, url, blob, archiveBytes, action, target }) {
  const operations = [];
  let sourceError;
  let peakInputBytes = 0;
  let phase = 'open';
  const blobReader = source === 'blob' ? new FileReaderSync() : null;
  const wasm = await createModule({
    probeRead(heap, offset, length, destination) {
      try {
        let buffer;
        if (blobReader) {
          buffer = blobReader.readAsArrayBuffer(blob.slice(offset, offset + length));
        } else {
          const end = offset + length - 1;
          const xhr = new XMLHttpRequest();
          xhr.open('GET', url, false);
          xhr.responseType = 'arraybuffer';
          xhr.setRequestHeader('Range', `bytes=${offset}-${end}`);
          xhr.send();
          if (xhr.status !== 206 || xhr.getResponseHeader('Content-Range') !== `bytes ${offset}-${end}/${archiveBytes}`) {
            throw new Error(`Invalid HTTP Range response (${xhr.status})`);
          }
          buffer = xhr.response;
        }
        if (buffer.byteLength !== length) throw new Error(`Short read (${buffer.byteLength} != ${length})`);
        peakInputBytes = Math.max(peakInputBytes, buffer.byteLength);
        heap.set(new Uint8Array(buffer), destination);
        operations.push({ phase, type: 'read', offset, length });
        return length;
      } catch (error) {
        sourceError = String(error);
        return -1;
      }
    },
    probeMove(skip, offset, delta, whence) {
      operations.push({ phase, type: skip ? 'skip' : 'seek', offset, delta, whence });
    },
  });

  const handle = wasm._probe_new(archiveBytes);
  if (!handle) throw new Error('Cannot allocate libarchive reader');
  const memory = { initial: wasm.HEAPU8.length, peak: 0, allocatedPeak: 0 };
  function sampleMemory(name) {
    const linear = wasm.HEAPU8.length;
    const allocated = wasm._probe_allocated();
    memory.peak = Math.max(memory.peak, linear);
    memory.allocatedPeak = Math.max(memory.allocatedPeak, allocated);
    if (name) memory[name] = { linear, allocated };
  }

  const started = performance.now();
  const entries = [];
  const output = { bytes: 0, blocks: 0, peakBlockBytes: 0, peakCopiedBytes: 0 };
  const result = { version: wasm.UTF8ToString(wasm._probe_version()), entries, output, memory, operations };
  const hash = sha256.create();
  function check(status) {
    sampleMemory();
    if (status === OK) return;
    const message = wasm.UTF8ToString(wasm._probe_error(handle));
    throw new Error(`${phase} (${status}): ${message || 'unexpected status'}${sourceError ? ` (${sourceError})` : ''}`);
  }

  try {
    check(wasm._probe_open(handle));
    sampleMemory('afterOpen');
    phase = 'index';
    for (;;) {
      const status = wasm._probe_next(handle);
      sampleMemory();
      if (status === EOF) break;
      check(status);
      const name = wasm.UTF8ToString(wasm._probe_path(handle));
      entries.push({ name, size: wasm._probe_size(handle) });
      if (name === target) break;
    }
    sampleMemory('afterIndex');
    result.indexMs = performance.now() - started;
    if (action === 'index') return result;
    if (entries.at(-1)?.name !== target) throw new Error(`Entry missing: ${target}`);

    phase = 'data';
    if (action === 'seek') {
      phase = 'seek';
      const position = wasm._probe_seek_entry(handle, SEEK_OFFSET);
      result.entrySeek = position;
      if (position !== SEEK_OFFSET) {
        if (position < OK) check(position);
        throw new Error(`Seek landed at ${position}`);
      }
      phase = 'data';
    }

    const dataStarted = performance.now();
    while (action !== 'seek' || output.bytes < SEEK_LENGTH) {
      const status = wasm._probe_block(handle);
      sampleMemory();
      if (status === EOF) break;
      check(status);
      const length = wasm._probe_block_size(handle);
      if (!length) continue;
      const offset = wasm._probe_block_offset(handle);
      if (output.blocks === 0) output.firstBlockOffset = offset;
      // libarchive 3.8.5's RAR4 reader resets block offsets to zero after archive_seek_data().
      const expectedOffset = output.bytes;
      if (offset !== expectedOffset) throw new Error(`Noncontiguous output (${offset} != ${expectedOffset})`);
      const pointer = wasm._probe_block_pointer(handle);
      const copyLength = action === 'seek' ? Math.min(length, SEEK_LENGTH - output.bytes) : length;
      const chunk = wasm.HEAPU8.slice(pointer, pointer + copyLength);
      output.blocks++;
      output.peakBlockBytes = Math.max(output.peakBlockBytes, length);
      output.peakCopiedBytes = Math.max(output.peakCopiedBytes, chunk.byteLength);
      if (output.blocks === 1) {
        output.firstBlockMs = performance.now() - started;
        output.decodeFirstBlockMs = performance.now() - dataStarted;
        // Hold the first copied block briefly. The consumer pulls the next block only after hashing this one.
        await new Promise((resolve) => setTimeout(resolve, 20));
      }
      hash.update(chunk);
      output.bytes += chunk.byteLength;
    }
    output.sha256 = hex(hash.digest());
  } catch (error) {
    result.error = error.message;
  } finally {
    sampleMemory('beforeFree');
    wasm._probe_free(handle);
    sampleMemory('afterFree');
    result.peakInputBytes = peakInputBytes;
    result.totalMs = performance.now() - started;
  }
  return result;
}

self.onmessage = async ({ data }) => {
  try {
    self.postMessage(await probe(data));
  } catch (error) {
    self.postMessage({ failure: String(error) });
  }
};
