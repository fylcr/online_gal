import { Reader, ZipReader, configure } from '@zip.js/zip.js';
import { sha256 } from '@noble/hashes/sha2.js';

const MiB = 1024 ** 2;
configure({ chunkSize: 64 * 1024, maxWorkers: 1 });
const hex = (data) => Array.from(data, (n) => n.toString(16).padStart(2, '0')).join('');
const heap = () => performance.memory?.usedJSHeapSize ?? null;

window.probeZip = async (archive, size, expected, mode, action) => {
  const blob = mode === 'blob' ? window.localArchive : undefined;
  const abort = new AbortController();
  const reads = [];
  let maxRead = 0;
  let heapPeak = heap();
  let activeWrites = 0;
  let peakWriteBytes = 0;
  let peakWrites = 0;
  let outputBytes = 0;
  let firstMs = null;
  let chunks = 0;
  let result;
  let start;
  const sampleHeap = () => { heapPeak = Math.max(heapPeak, heap()); };
  class RangeReader extends Reader {
    constructor() {
      super(null);
      this.size = size;
    }

    async readUint8Array(offset, length) {
      length = Math.min(length, size - offset);
      abort.signal.throwIfAborted();
      const status = { offset, length, received: 0 };
      reads.push(status);
      maxRead = Math.max(maxRead, length);
      let bytes;
      if (blob) {
        bytes = await blob.slice(offset, offset + length).arrayBuffer();
      } else {
        const end = offset + length - 1;
        const response = await fetch(archive, {
          signal: abort.signal, cache: 'no-store',
          headers: { Range: `bytes=${offset}-${end}` },
        });
        if (response.status !== 206 || response.headers.get('Content-Range') !== `bytes ${offset}-${end}/${size}`) {
          await response.body?.cancel();
          throw new Error(`range rejected: ${response.status}`);
        }
        if (response.headers.get('ETag') !== '"zip-probe-v1"') throw new Error('archive version changed');
        bytes = await response.arrayBuffer();
      }
      status.received = bytes.byteLength;
      if (bytes.byteLength !== length) throw new Error('short range');
      abort.signal.throwIfAborted();
      sampleHeap();
      return new Uint8Array(bytes);
    }
  }

  const source = new RangeReader();
  const heapStart = heap();
  const zip = new ZipReader(source, { useWebWorkers: false, useCompressionStream: true });
  const indexStart = performance.now();
  const entries = await zip.getEntries();
  const indexMs = performance.now() - indexStart;
  const indexRequests = reads.length;
  const indexBytes = reads.reduce((sum, read) => sum + read.received, 0);
  const heapAfterIndex = heap();
  const entry = entries.find((record) => record.filename === expected.name);
  if (!entry || entry.uncompressedSize !== expected.size) throw new Error('wrong indexed member');
  start = performance.now();
  if (action === 'stored') {
    await entry.getData(undefined, { checkOverlappingEntryOnly: true, checkLocalDirectory: true });
    const begin = 48 * MiB + 53;
    const data = await source.readUint8Array(entry.localDirectory.dataOffset + begin, 96 * 1024);
    firstMs = performance.now() - start;
    result = hex(sha256(data));
    if (result !== expected.rangeHash) throw new Error('wrong stored range hash');
    outputBytes = data.byteLength;
    peakWriteBytes = data.byteLength;
  } else {
    const digest = sha256.create();
    try {
      await entry.getData(new WritableStream({
        async write(data) {
          activeWrites += 1;
          peakWrites = Math.max(peakWrites, activeWrites);
          peakWriteBytes = Math.max(peakWriteBytes, data.byteLength);
          outputBytes += data.byteLength;
          chunks++;
          if (firstMs === null) firstMs = performance.now() - start;
          digest.update(data);
          sampleHeap();
          if (action === 'cancel') {
            await new Promise((resolve) => setTimeout(resolve, 25));
            if (chunks === 3) abort.abort(new DOMException('probe cancelled', 'AbortError'));
          }
          activeWrites -= 1;
        },
      }), {
        password: action === 'wrong-password' ? 'wrong' : action === 'missing-password' ? undefined : expected.password,
        checkSignature: true,
        checkLocalDirectory: true,
        signal: abort.signal,
      });
      if (['cancel', 'wrong-password', 'missing-password'].includes(action)) throw new Error('expected rejection');
      result = hex(digest.digest());
      if (result !== expected.hash || outputBytes !== expected.size) throw new Error('wrong member hash or size');
    } catch (error) {
      if (action === 'cancel' && abort.signal.aborted && error.name === 'AbortError') result = error.name;
      else if (action === 'wrong-password' && /password/i.test(error.message)) result = error.message;
      else if (action === 'missing-password' && /password|encrypted/i.test(error.message)) result = error.message;
      else throw error;
    }
    if (action === 'cancel' && !(outputBytes > 0 && outputBytes < expected.size / 4)) throw new Error('cancel did not stop output');
  }
  await zip.close();
  const sourceBytes = reads.reduce((sum, read) => sum + read.received, 0);
  if (action === 'stored' && sourceBytes > 200 * 1024) throw new Error('stored range was not direct');
  if (action === 'cancel' && sourceBytes > 4 * MiB) throw new Error('cancel fetched excessive input');
  return {
    mode, action, entry: expected.name, zip64: Boolean(entry.zip64), result, indexMs, indexRequests, indexBytes,
    firstMs, outputBytes, chunks, peakWrites, peakWriteBytes, maxRead, requests: reads.length,
    sourceBytes, heapStart, heapAfterIndex, heapPeak, reads,
  };
};
