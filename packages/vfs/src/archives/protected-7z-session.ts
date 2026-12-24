import { checkRange, type ByteSource } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES, ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK } from './libarchive-messages.js';
import { acquireLibarchiveWorker } from './libarchive-session.js';
import type { Listing, Request, Response, Selection } from './protected-7z-worker.js';

/** A single 7zz invocation. The main thread only notifies; it never waits on an atomic. */
export async function runSevenZip(source: ByteSource, password: string, signal: AbortSignal,
  selection?: Selection, output?: (bytes: Uint8Array, resume: () => void) => void,
): Promise<Listing | undefined> {
  const size = await source.size(signal);
  const release = await acquireLibarchiveWorker(signal);
  const stop = new AbortController();
  let worker: Worker | undefined;
  let timer: ReturnType<typeof setTimeout> | undefined;
  try {
    signal.throwIfAborted();
    const buffer = new SharedArrayBuffer(4 + ARCHIVE_INPUT_CHUNK);
    const state = new Int32Array(buffer, 0, 1);
    const data = new Uint8Array(buffer, 4);
    let remaining = selection ? ARCHIVE_DECODE_BYTES : ARCHIVE_INDEX_BYTES;
    let requests = 0;
    worker = new Worker(new URL('./protected-7z-worker.js', import.meta.url), { type: 'module' });
    const decoder = worker;
    return await new Promise<Listing | undefined>((resolve, reject) => {
      const wake = () => {
        Atomics.store(state, 0, 1);
        Atomics.notify(state, 0);
      };
      const resume = () => {
        timer = setTimeout(() => reject(new Error('7z decoder time budget exceeded')), 30_000);
        wake();
      };
      signal.addEventListener('abort', () => reject(signal.reason), { once: true, signal: stop.signal });
      decoder.onerror = (event) => reject(new Error(event.message || '7z decoder worker failed to load'));
      decoder.onmessageerror = () => reject(new Error('invalid 7z decoder message'));
      decoder.onmessage = async ({ data: message }: MessageEvent<Response>) => {
        try {
          if (message.type === 'error') throw new Error(message.message);
          if (message.type === 'done') return resolve(message.listing);
          const { length } = message;
          if (!Number.isInteger(length) || length < 1 || length > data.length) throw new Error('invalid 7z chunk');
          if (message.type === 'output') {
            if (!output) throw new Error('unexpected 7z output');
            clearTimeout(timer);
            output(Uint8Array.from(data.subarray(0, length)), resume);
            return;
          }
          const { offset } = message;
          checkRange(offset, length);
          if (offset + length > size || length > remaining || ++requests > 16_384) {
            throw new Error('7z input budget exceeded');
          }
          remaining -= length;
          const bytes = await source.readRange(offset, length, stop.signal);
          stop.signal.throwIfAborted();
          data.set(bytes);
          wake();
        } catch (error) { reject(error); }
      };
      timer = setTimeout(() => reject(new Error('7z decoder time budget exceeded')), 30_000);
      decoder.postMessage({ password, size, selection, buffer } satisfies Request);
    });
  } finally {
    clearTimeout(timer);
    stop.abort();
    worker?.terminate();
    release();
  }
}
