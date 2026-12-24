import { sha256 } from '@noble/hashes/sha2.js';
import { bytesToHex } from '@noble/hashes/utils.js';
import { openArchive, blobByteSource, openHttpByteSource } from '../../../../packages/vfs/src/archives/index.ts';

const MiB = 1024 ** 2;
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export async function probeArchiveVfs({ source, url, action, target, range, name = 'from-source.rar', blob = window.rarBlob }) {
  let phase = 'index';
  const operations = [];
  const input = source === 'blob' ? blobByteSource(blob) : await openHttpByteSource(url);
  const archiveSource = {
    size: input.size,
    async readRange(offset, length, signal) {
      const record = { offset, length, phase };
      operations.push(record);
      const bytes = await input.readRange(offset, length, signal);
      record.received = bytes.length;
      return bytes;
    },
  };
  const start = performance.now();
  const preHeap = performance.memory?.usedJSHeapSize;
  let peakHeap = preHeap;
  function sampleHeap() { peakHeap = Math.max(peakHeap ?? 0, performance.memory?.usedJSHeapSize ?? 0); }
  const result = { operations, output: { bytes: 0, blocks: 0, peakBlockBytes: 0 } };
  let reader;
  try {
    reader = await openArchive(name, archiveSource);
    result.indexMs = performance.now() - start;
    result.entries = reader.list().map((name) => ({ name, size: reader.size(name) }));
    sampleHeap();
    if (action === 'index') return result;
    phase = 'member';
    const started = performance.now();
    const digest = sha256.create();
    function consume(bytes) {
      if (result.output.blocks === 0) result.output.firstBlockMs = performance.now() - started;
      digest.update(bytes);
      result.output.bytes += bytes.length;
      result.output.blocks++;
      result.output.peakBlockBytes = Math.max(result.output.peakBlockBytes, bytes.length);
      sampleHeap();
    }
    if (action === "pages") {
      const cancel = new AbortController();
      const pending = reader.readRange(target, 128, 512 * 1024, { signal: cancel.signal });
      cancel.abort();
      try { await pending; } catch (error) { result.cancelled = error.name === "AbortError"; }
      // Cross the 520 MiB reset, continue forward, seek back, and truncate at EOF.
      result.pages = [[7 * MiB - 32768, 524288], [7 * MiB + 491520, 524288],
        [123, 524288], [7 * MiB - 32768, 524288], [16 * MiB - 23, 524288]];
      for (const [at, length] of result.pages) consume(await reader.readRange(target, at, length));
    } else if (action === 'seek' || action === 'partial') {
      consume(await reader.readRange(target, range.offset, range.length));
    } else if (action === 'buffer-limit') {
      await reader.readFile(target);
    } else {
      const stream = reader.openStream(target).getReader();
      for (;;) {
        const { value, done } = await stream.read();
        if (done) break;
        consume(value);
        if (action === 'cancel') {
          const received = operations.length;
          await delay(35);
          if (operations.length !== received) throw new Error('RAR decoder pulled source data while consumer was paused');
          await stream.cancel();
          await delay(35);
          if (operations.length !== received) throw new Error('RAR decoder continued reading after cancellation');
          result.cancelled = true;
          const reopened = await reader.readRange(target, range.offset ?? MiB + 53, range.length ?? 32 * 1024);
          result.reopened = bytesToHex(sha256(reopened));
          break;
        }
      }
      stream.releaseLock();
    }
    result.output.sha256 = bytesToHex(digest.digest());
  } catch (error) {
    result.error = error.message;
  } finally {
    await reader?.close();
    result.elapsedMs = performance.now() - start;
    if (preHeap != null) result.peakHeapGrowth = peakHeap - preHeap;
  }
  return result;
}

window.probeRarVfs = probeArchiveVfs;
