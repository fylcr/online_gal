import createSevenZip from '../../vendor/protected-7z/7zz.mjs';
import { ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK } from './libarchive-messages.js';
import { parseListing, type ProtectedMember } from './protected-7z-index.js';

export interface Selection {
  selector: string;
  size: number;
  start: number;
  end: number;
  verify: boolean;
}

export interface Request {
  buffer: SharedArrayBuffer;
  size: number;
  password: string;
  selection?: Selection;
}

export interface Listing {
  entries: ProtectedMember[];
  headerEncrypted: boolean;
}

export type Response =
  | { type: 'range'; offset: number; length: number }
  | { type: 'output'; length: number }
  | { type: 'done'; listing?: Listing }
  | { type: 'error'; message: string };

const worker = self as unknown as {
  onmessage: (event: MessageEvent<Request>) => void;
  postMessage(message: Response): void;
};

async function run({ buffer, size, password, selection }: Request): Promise<void> {
  const state = new Int32Array(buffer, 0, 1);
  const data = new Uint8Array(buffer, 4);
  // Exactly one request can be outstanding. Reset before posting so even a
  // reply that arrives before Atomics.wait is observed. Only this worker waits.
  function exchange(message: Response): void {
    Atomics.store(state, 0, 0);
    worker.postMessage(message);
    if (Atomics.wait(state, 0, 0, 120_000) === 'timed-out') throw new Error('7z bridge timed out');
  }

  // In list mode 7zz requests stdin only when the header is encrypted. A
  // successful listing then verifies the password without reading any member.
  // Use argv for passwords that can't be passed as a single line.
  const input = !selection && !/[\r\n]/.test(password) ? new TextEncoder().encode(password + '\n') : undefined;
  let consumed = 0;
  const module = await createSevenZip({
    locateFile: () => new URL('../../vendor/protected-7z/7zz.wasm', import.meta.url).href,
    stdin: () => input?.[consumed++] ?? null,
    print() {},
    printErr() {},
  });
  const { FS, WORKERFS } = module;
  // Replace the Blob reader, not seek/stat. Even a large native read goes
  // directly into the decoder's heap in bounded slices, without a staging file.
  WORKERFS.stream_ops.read = (_, heap, start, length, position) => {
    const count = Math.max(0, Math.min(length, size - position));
    for (let i = 0; i < count; i += ARCHIVE_INPUT_CHUNK) {
      const n = Math.min(ARCHIVE_INPUT_CHUNK, count - i);
      exchange({ type: 'range', offset: position + i, length: n });
      heap.set(data.subarray(0, n), start + i);
    }
    return count;
  };
  FS.mkdir('/vfs');
  FS.mount(WORKERFS, { blobs: [{ name: 'input.7z', data: { size } }] }, '/vfs');

  const listing = selection ? undefined : new Uint8Array(ARCHIVE_INDEX_BYTES);
  const rangeComplete = Symbol();
  let position = 0;
  // -so writes binary stdout. Do not use MEMFS extraction or the per-character
  // stdout callback; pause inside write() until the consumer requests more.
  FS.write = ({ fd }, heap, start, length) => {
    if (fd === 2) return length; // Never forward command diagnostics or arguments.
    if (fd !== 1) throw new Error('unexpected 7z file write');
    const bytes = new Uint8Array(heap.buffer, heap.byteOffset + start, length);
    const next = position + length;
    if (selection) {
      if (next > selection.size) throw new Error('7z member exceeds its declared size');
      const last = Math.min(length, selection.end - position);
      for (let i = Math.max(0, selection.start - position); i < last; i += data.length) {
        const n = Math.min(data.length, last - i);
        data.set(bytes.subarray(i, i + n));
        exchange({ type: 'output', length: n });
      }
      if (!selection.verify && next >= selection.end) throw rangeComplete;
    } else {
      if (next > ARCHIVE_INDEX_BYTES) throw new Error('7z listing budget exceeded');
      listing!.set(bytes, position);
    }
    position = next;
    return length;
  };

  const args = selection ? ['x', '-so'] : ['l', '-ba', '-slt'];
  // No wildcard, recursive, listfile or switch interpretation of a member name.
  args.push('-t7z', '-bd', '-sccUTF-8', '-spd', '-ssc', '-r-');
  if (!input) args.push('-p' + password);
  args.push('--', '/vfs/input.7z');
  if (selection) args.push(selection.selector);
  try {
    const status = module.callMain(args);
    if (status === 8) throw new Error('7z decoder memory budget exceeded');
    if (status !== 0) throw new Error('incorrect 7z password or damaged archive');
    if (selection && position !== selection.size) throw new Error('incorrect 7z password or member length mismatch');
  } catch (error) {
    // Some invalid encrypted headers raise an opaque C++ exception rather
    // than returning a CLI exit code. Never expose its value or native argv.
    if (error !== rangeComplete) {
      if (error instanceof Error && !(error instanceof WebAssembly.RuntimeError)) throw error;
      throw new Error('incorrect 7z password or damaged archive');
    }
  }
  if (!listing) return worker.postMessage({ type: 'done' });
  const headerEncrypted = consumed > 0;
  const prompt = headerEncrypted ? '\nEnter password:\n' : '';
  if (new TextDecoder().decode(listing.subarray(0, prompt.length)) !== prompt) {
    throw new Error('unexpected 7z password prompt');
  }
  const entries = parseListing(listing.subarray(prompt.length, position));
  worker.postMessage({ type: 'done', listing: { entries, headerEncrypted } });
}

worker.onmessage = ({ data }) => {
  void run(data).catch((error) => {
    worker.postMessage({ type: 'error', message: error instanceof Error ? error.message : '7z decoder failed' });
  });
};
