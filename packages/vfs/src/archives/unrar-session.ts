import { checkRange, type ByteSource } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES, ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK } from './libarchive-messages.js';
import { acquireLibarchiveWorker } from './libarchive-session.js';
import type { Listing, Request, Response, Selection } from './unrar-worker.js';

export interface Volume { source: ByteSource; size: number }

/** Only the worker blocks. Acknowledging output on the next pull bounds the queue. */
export async function runUnrar(volumes: readonly Volume[], password: string, signal: AbortSignal,
  selection?: Selection, output?: (bytes: Uint8Array, resume: () => void) => void,
): Promise<Listing | undefined> {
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
    worker = new Worker(new URL('./unrar-worker.js', import.meta.url), { type: 'module' });
    const decoder = worker;
    return await new Promise<Listing | undefined>((resolve, reject) => {
      const wake = () => {
        Atomics.store(state, 0, 1);
        Atomics.notify(state, 0);
      };
      const watch = () => {
        timer = setTimeout(() => reject(new Error('RAR decoder time budget exceeded')), 30_000);
      };
      signal.addEventListener('abort', () => reject(signal.reason), { once: true, signal: stop.signal });
      decoder.onerror = event => reject(new Error(event.message || 'RAR decoder worker failed to load'));
      decoder.onmessageerror = () => reject(new Error('invalid RAR decoder message'));
      decoder.onmessage = async ({ data: message }: MessageEvent<Response>) => {
        try {
          if (message.type === 'error') throw new Error(message.message);
          if (message.type === 'done') return resolve(message.listing);
          const { length } = message;
          if (!Number.isInteger(length) || length < 1 || length > data.length) throw new Error('invalid RAR chunk');
          if (message.type === 'output') {
            if (!output) throw new Error('unexpected RAR output');
            clearTimeout(timer);
            output(Uint8Array.from(data.subarray(0, length)), () => { watch(); wake(); });
            return;
          }
          const { offset, part } = message;
          checkRange(offset, length);
          const volume = volumes[part];
          if (!volume || offset + length > volume.size || length > remaining || ++requests > 65_536) {
            throw new Error('RAR input budget exceeded');
          }
          remaining -= length;
          const bytes = await volume.source.readRange(offset, length, stop.signal);
          stop.signal.throwIfAborted();
          data.set(bytes);
          wake();
        } catch (error) { reject(error); }
      };
      watch();
      decoder.postMessage({ password, sizes: volumes.map(v => v.size), selection, buffer } satisfies Request);
    });
  } finally {
    clearTimeout(timer);
    stop.abort();
    worker?.terminate();
    release();
  }
}
