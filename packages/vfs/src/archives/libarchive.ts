import { dirname, normalisePath } from '../path.js';
import { checkRange, checkedByteSource, type ByteSource } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES, ARCHIVE_ENTRIES, ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK,
  type LibarchiveFormat, type LibarchiveHeader } from './libarchive-messages.js';
import { LibarchiveSession, acquireLibarchiveWorker } from './libarchive-session.js';
import { Lzma2Ranges } from './lzma2-range.js';
import { readRar5Index, type Rar5Record } from './rar5-index.js';
import { BaseArchiveReader, readStreamRange, type ArchiveEntry, type ArchiveReadOptions } from './reader.js';

type Member = (LibarchiveHeader | Rar5Record) & { readonly workBefore: number };
type ArchiveFormat = 'rar' | '7z';

function checkedPath(path: string, format: ArchiveFormat): string {
  const slashed = path.replace(/\\/g, '/');
  const segments = slashed.split('/');
  if (path.length > 4096 || segments.length > 64) throw new Error(`${format} member path budget exceeded`);
  if (/^(?:\/|[a-z]:)/i.test(slashed) || slashed.includes('\0') || segments.includes('..')) {
    throw new Error(`unsafe ${format} member path: ${path}`);
  }
  const normalized = normalisePath(slashed).normalize('NFC');
  if (!normalized) throw new Error(`empty ${format} member path`);
  return normalized;
}

function checkedIndex(entries: readonly (LibarchiveHeader | Rar5Record)[], version: LibarchiveFormat): readonly Member[] {
  const paths = new Map<string, { path: string; directory: boolean; explicit: boolean }>();
  const format = version === '7z' ? '7z' : 'rar';
  let pathBytes = 0;
  const register = (key: string, path: string, directory: boolean, explicit: boolean) => {
    if (!paths.has(key)) pathBytes += path.length * 2;
    if (paths.size >= 2 * ARCHIVE_ENTRIES || pathBytes > ARCHIVE_INDEX_BYTES) {
      throw new Error(`${format} path budget exceeded`);
    }
    paths.set(key, { path, directory, explicit });
  };
  return entries.map((entry) => {
    const path = checkedPath(entry.path, format);
    const key = path.toLowerCase();
    const existing = paths.get(key);
    if (existing && (existing.explicit || existing.path !== path || !entry.isDirectory)) {
      throw new Error(`conflicting ${format} member path: ${path}`);
    }
    register(key, path, entry.isDirectory, true);
    for (let parent = dirname(path); parent; parent = dirname(parent)) {
      const parentKey = parent.toLowerCase();
      const prior = paths.get(parentKey);
      if (prior) {
        if (prior.path !== parent || !prior.directory) throw new Error(`conflicting ${format} directory: ${parent}`);
        break;
      }
      register(parentKey, parent, true, false);
    }
    return { ...entry, path, workBefore: entry.workBefore ?? 0 };
  });
}

export class LibarchiveReader extends BaseArchiveReader {
  readonly format: ArchiveFormat;
  override readonly streaming = true;
  private readonly records: ReadonlyMap<string, Member>;
  private ranges?: Lzma2Ranges;

  private constructor(name: string, entries: readonly Member[], private readonly version: LibarchiveFormat,
    private readonly source: ByteSource, private readonly sourceSize: number) {
    super(name, entries);
    this.format = version === '7z' ? '7z' : 'rar';
    this.records = new Map(entries.filter((entry) => !entry.isDirectory).map((entry) => [entry.path, entry]));
  }

  static async open(name: string, source: ByteSource, version: LibarchiveFormat,
    options: ArchiveReadOptions = {}): Promise<LibarchiveReader> {
    const signal = options.signal ?? new AbortController().signal;
    const checked = await checkedByteSource(source, signal);
    const size = await checked.size();
    let entries: readonly (LibarchiveHeader | Rar5Record)[];
    if (version === 'rar5') {
      entries = await readRar5Index(checked, signal);
    } else {
      if (version === 'rar4') {
        const header = await checked.readRange(7, 6, signal);
        if (header.length < 6 || header[2] !== 0x73) throw new Error('RAR4 main header missing');
        const flags = new DataView(header.buffer, header.byteOffset, header.byteLength).getUint16(3, true);
        if (flags & 1) throw new Error('multi-volume RAR4 archives are unsupported');
        if (flags & 8) throw new Error('solid RAR4 archives are unsupported by the browser decoder');
        if (flags & 0x80) throw new Error('encrypted RAR4 headers are unsupported');
      }
      const release = await acquireLibarchiveWorker(signal);
      let session: LibarchiveSession | undefined;
      try {
        session = new LibarchiveSession(checked, size, signal, ARCHIVE_INDEX_BYTES);
        await session.open(version);
        entries = await session.index();
      } finally {
        session?.close();
        release();
      }
    }
    signal.throwIfAborted();
    return new LibarchiveReader(name, checkedIndex(entries, version), version, checked, size);
  }

  override async readFile(path: string, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    const { size } = this.requireEntry(path);
    this.checkBufferLength(size);
    return readStreamRange(this.openStream(path, options), 0, size, true);
  }

  override openStream(path: string, options: ArchiveReadOptions = {}): ReadableStream<Uint8Array> {
    const entry = this.record(path);
    this.checkWork(entry.workBefore + entry.size);
    return this.decode(entry, 0, entry.size, true, options);
  }

  override async readRange(path: string, offset: number, length: number, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    checkRange(offset, length);
    const signal = this.readSignal(options);
    signal.throwIfAborted();
    const entry = this.record(path);
    const count = Math.min(length, Math.max(0, entry.size - offset));
    this.checkBufferLength(count);
    // Full-member reads must still reach libarchive EOF for CRC validation.
    if (offset === 0 && count === entry.size) return this.readFile(path, options);
    if (!count) return new Uint8Array();
    if ('lzma2' in entry && entry.lzma2 && entry.lzma2.unpacked > ARCHIVE_DECODE_BYTES) {
      const folder = entry.lzma2;
      if (this.ranges?.folder.offset !== folder.offset) {
        this.ranges?.close();
        this.ranges = new Lzma2Ranges(folder, this.source, this.sourceSize);
      }
      return this.ranges.read(entry.workBefore + offset, count, signal);
    }
    if ('stored' in entry && entry.stored) {
      const output = new Uint8Array(count);
      for (let i = 0; i < count; i += ARCHIVE_INPUT_CHUNK) {
        output.set(await this.source.readRange(entry.dataOffset + offset + i, Math.min(ARCHIVE_INPUT_CHUNK, count - i), signal), i);
      }
      return output;
    }
    if (this.version !== 'rar4') this.checkWork(entry.workBefore + offset + count);
    return readStreamRange(this.decode(entry, offset, count, false, options), 0, count, false);
  }

  protected async extract(entry: ArchiveEntry): Promise<Uint8Array> { return this.readFile(entry.path); }

  override async close(): Promise<void> {
    this.ranges?.close();
    this.ranges = undefined;
    await super.close();
  }

  private record(path: string): Member { return this.records.get(this.requireEntry(path).path)!; }

  private checkWork(bytes: number): void {
    if (!Number.isSafeInteger(bytes) || bytes > ARCHIVE_DECODE_BYTES) throw new Error(`${this.format} decode work budget exceeded`);
  }

  private decode(entry: Member, offset: number, length: number, complete: boolean, options: ArchiveReadOptions) {
    const cancellation = new AbortController();
    const signal = AbortSignal.any([this.readSignal(options), cancellation.signal]);
    const end = offset + length;
    let position = 0;
    let origin = 0;
    let workBefore = entry.workBefore;
    let session: LibarchiveSession | undefined;
    let release: (() => void) | undefined;
    let cleanup: (() => void) | undefined;
    const finish = () => {
      session?.close();
      release?.();
      release = undefined;
      cleanup?.();
    };
    return new ReadableStream<Uint8Array>({
      pull: async (controller) => {
        try {
          signal.throwIfAborted();
          if (!session) {
            const abort = () => { finish(); controller.error(signal.reason); };
            signal.addEventListener('abort', abort, { once: true });
            cleanup = () => signal.removeEventListener('abort', abort);
            release = await acquireLibarchiveWorker(signal);
            signal.throwIfAborted();
            session = new LibarchiveSession(this.source, this.sourceSize, signal, ARCHIVE_DECODE_BYTES);
            await session.open(this.version);
            const header = await session.select(entry.ordinal);
            if (checkedPath(header.path, this.format) !== entry.path || header.size !== entry.size || header.isDirectory) {
              throw new Error(`${this.format} member does not match the index`);
            }
            // The 7z reader resolves the exact replay prefix once it selects the member's folder.
            workBefore = header.workBefore ?? workBefore;
            if (this.version === 'rar4' && offset > 0 && await session.seek(offset)) origin = offset;
            else this.checkWork(workBefore + end);
          }
          for (;;) {
            const value = await session.block();
            signal.throwIfAborted();
            if (!value) {
              if (!complete || position !== entry.size) throw new Error(`${this.format} member ended before its declared length`);
              finish();
              controller.close();
              return;
            }
            const { bytes, offset: blockOffset } = value;
            const start = origin + blockOffset;
            if (blockOffset !== position || bytes.length > entry.size - start) {
              throw new Error(`${this.format} output block does not match the member bounds`);
            }
            position += bytes.length;
            this.checkWork(workBefore + position);
            const first = Math.max(0, offset - start);
            const last = Math.min(bytes.length, end - start);
            if (last > first) {
              controller.enqueue(bytes.subarray(first, last));
              if (!complete && start + last === end) {
                finish();
                controller.close();
              }
              return;
            }
          }
        } catch (error) {
          finish();
          controller.error(error);
        }
      },
      cancel(reason) {
        cancellation.abort(reason);
        finish();
      },
    }, { highWaterMark: 0 });
  }
}
