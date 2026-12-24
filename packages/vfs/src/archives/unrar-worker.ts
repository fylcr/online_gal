import createUnrar from '../../vendor/unrar/unrar.mjs';
import { checkRange } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES, ARCHIVE_ENTRIES, ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK } from './libarchive-messages.js';
import type { ArchiveEntry } from './reader.js';

export interface Member extends ArchiveEntry {
  part: number;
  offset: number;
  packed: number;
  encrypted: boolean;
  group: number;
  workBefore: number;
}

export interface Selection {
  members: Member[];
  start: number;
  end: number;
  verify: boolean;
}

export interface Request {
  buffer: SharedArrayBuffer;
  sizes: number[];
  password: string;
  selection?: Selection;
}

export interface Listing { entries: Member[]; verified: boolean }
export type Response =
  | { type: 'range'; part: number; offset: number; length: number }
  | { type: 'output'; length: number }
  | { type: 'done'; listing?: Listing }
  | { type: 'error'; message: string };

const worker = self as unknown as {
  onmessage(event: MessageEvent<Request>): void;
  postMessage(message: Response): void;
};

// Reject aliases before BaseArchiveReader normalises paths or resolves basenames.
// An explicit directory may follow its children, but cannot replace a file.
class Index {
  readonly entries: Member[] = [];
  private readonly paths = new Map<string, { path: string; directory: boolean; explicit: boolean }>();
  private pathBytes = 0;
  private total = 0;
  private group = 0;
  private work = 0;
  private continuation = -1;

  add(entry: Member, flags: number) {
    const { path, isDirectory, size, part } = entry;
    if (flags & 1) {
      const first = this.entries.at(-1);
      if (this.continuation !== part || !first || first.path !== path || first.size !== size ||
          first.encrypted !== entry.encrypted || isDirectory) throw new Error('invalid RAR volume continuation');
      checkRange(first.packed, entry.packed);
      first.packed += entry.packed;
    } else {
      if (this.continuation !== -1) throw new Error('missing RAR volume continuation');
      if (this.entries.length >= ARCHIVE_ENTRIES) throw new Error('RAR entry budget exceeded');
      const segments = path.split('/');
      if (path.length > 4096 || segments.length > 64) throw new Error('RAR path budget exceeded');
      if (/[\x00-\x1f\x7f:]/.test(path) || segments.some(s => !s || s === '..' || s === '.')) {
        throw new Error('unsafe RAR member path');
      }
      let prefix = '';
      for (const segment of segments) {
        prefix = prefix ? prefix + '/' + segment : segment;
        const key = prefix.toLowerCase();
        const explicit = prefix === path;
        const directory = !explicit || isDirectory;
        const prior = this.paths.get(key);
        if (prior && (prior.path !== prefix || !prior.directory || !directory || (explicit && prior.explicit))) {
          throw new Error('conflicting RAR member path');
        }
        if (!prior) {
          this.pathBytes += prefix.length * 2;
          if (this.paths.size >= ARCHIVE_ENTRIES * 2 || this.pathBytes > ARCHIVE_INDEX_BYTES) {
            throw new Error('RAR path budget exceeded');
          }
          this.paths.set(key, { path: prefix, directory, explicit });
        } else if (explicit) prior.explicit = true;
      }
      checkRange(this.total, size);
      this.total += size;
      if (!isDirectory && !(flags & 16)) {
        this.group = this.entries.length;
        this.work = 0;
      }
      entry.group = this.group;
      entry.workBefore = this.work;
      this.work += size;
      this.entries.push(entry);
    }
    this.continuation = flags & 2 ? part + 1 : -1;
  }

  finish(verified: boolean) {
    if (this.continuation !== -1) throw new Error('missing RAR volume');
    return { entries: this.entries, verified };
  }
}

function checkStatus(code: number, encrypted = false): void {
  if (!code) return;
  if (code === 15) throw new Error('missing or invalid RAR volume');
  if (code === 11) throw new Error('RAR decoder memory budget exceeded');
  if (code === 24 || encrypted) throw new Error('missing or incorrect RAR password, or damaged encrypted data');
  throw new Error('invalid RAR archive or checksum');
}

async function run({ buffer, password, sizes, selection }: Request): Promise<Listing | undefined> {
  const state = new Int32Array(buffer, 0, 1);
  const data = new Uint8Array(buffer, 4);
  // One outstanding request. The same bytes are reused only after acknowledgement.
  function exchange(message: Response) {
    Atomics.store(state, 0, 0);
    worker.postMessage(message);
    if (Atomics.wait(state, 0, 0, 120_000) === 'timed-out') throw new Error('RAR bridge timed out');
  }

  const index = new Index();
  let current: Member | undefined;
  let position = 0;
  let work = 0;
  const rangeComplete = new Error('RAR range complete');
  const module = await createUnrar({
    locateFile: () => new URL('../../vendor/unrar/unrar.wasm', import.meta.url).href,
    sizes,
    readBytes(part, offset, heap, dest, length) {
      for (let i = 0; i < length; i += ARCHIVE_INPUT_CHUNK) {
        const n = Math.min(ARCHIVE_INPUT_CHUNK, length - i);
        exchange({ type: 'range', part, offset: offset + i, length: n });
        heap.set(data.subarray(0, n), dest + i);
      }
    },
    member(name, size, packed, flags, part, offset) {
      checkRange(0, size);
      checkRange(offset, packed);
      const path = name.replace(/\\/g, '/').normalize('NFC');
      const encrypted = !!(flags & 4);
      const isDirectory = !!(flags & 32);
      if (!selection) {
        index.add({ path, size, packed, part, offset, encrypted, isDirectory, group: 0, workBefore: 0 }, flags);
      } else if (!current || current.path !== path || current.size !== size || current.encrypted !== encrypted ||
                 current.part !== part || current.offset !== offset || isDirectory || (flags & 1)) {
        throw new Error('RAR member does not match the index');
      }
    },
    outputBytes(heap, ptr, length) {
      if (!selection || !current || length < 0 || position + length > current.size) {
        throw new Error('RAR member exceeds declared size');
      }
      work += length;
      if (work > ARCHIVE_DECODE_BYTES) throw new Error('RAR decode work budget exceeded');
      const base = position;
      position += length;
      if (current !== selection.members.at(-1)) return; // Replay solid prefix without posting it.
      const end = Math.min(position, selection.end);
      for (let i = Math.max(base, selection.start); i < end; i += data.length) {
        const n = Math.min(data.length, end - i);
        data.set(heap.subarray(ptr + i - base, ptr + i - base + n));
        exchange({ type: 'output', length: n });
      }
      // A partial range may end inside a native decoder callback. This WASM
      // instance is disposable; never resume it after unwinding here.
      if (!selection.verify && position >= selection.end) throw rangeComplete;
    },
  });
  checkStatus(module.ccall('start', 'number', ['string', 'number'], [password, selection ? 0 : sizes.length]));
  if (!selection) return index.finish(!!module.verified);
  try {
    for (const entry of selection.members) {
      current = entry;
      position = 0;
      checkStatus(module._unpack(entry.part, entry.offset), entry.encrypted);
      if (position !== entry.size) throw new Error('RAR member did not match its declared length');
    }
  } catch (error) {
    if (error !== rangeComplete) throw error;
  }
}

worker.onmessage = ({ data }) => {
  void run(data).then(
    listing => worker.postMessage({ type: 'done', listing }),
    error => worker.postMessage({ type: 'error', message: error instanceof Error ? error.message : 'RAR decoder failed' }),
  );
};
