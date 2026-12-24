import type { FileEntry, ZipReader } from '@zip.js/zip.js';
import type { RangeZipReader } from './zip-codec.js';
import { dirname, normalisePath } from '../path.js';
import { checkRange, checkedByteSource, type ByteSource } from './byte-source.js';
import {
  BaseArchiveReader, readStreamRange, type ArchiveEntry, type ArchiveReadOptions,
} from './reader.js';

// A STORED slice maps directly to the input. Keep one engine page in a
// single range request; compressed streams and index reads still use 64 KiB.
const STORED_RANGE_BYTES = 512 * 1024;
const ENTRY_LIMIT = 32_768;
const DECODE_BYTES = 512 * 1024 * 1024;

export interface ZipOpenOptions extends ArchiveReadOptions {
  readonly password?: string;
}


function checkedPath(filename: string): string {
  const path = filename.replace(/\\/g, '/');
  if (/^(?:\/|[a-z]:)/i.test(path) || path.includes('\0') || path.split('/').includes('..')) {
    throw new Error(`unsafe ZIP member path: ${filename}`);
  }
  const normalized = normalisePath(path).normalize('NFC');
  if (!normalized) throw new Error('empty ZIP member path');
  return normalized;
}

function decodeFilename(bytes: Uint8Array, encoding: string, type: string): string | undefined {
  if (type !== 'filename' || encoding.toLowerCase() === 'utf-8') return undefined;
  // Keep support for older Japanese Windows-authored game archives.
  try { return new TextDecoder('utf-8', { fatal: true }).decode(bytes); }
  catch { return new TextDecoder('shift_jis').decode(bytes); }
}


export class ZipArchiveReader extends BaseArchiveReader {
  readonly format = 'zip';
  override readonly streaming = true;
  private readonly active = new Set<Promise<unknown>>();
  private readonly storedOffsets = new WeakMap<FileEntry, number>();

  private constructor(
    name: string,
    entries: readonly ArchiveEntry[],
    private readonly source: ByteSource,
    private readonly input: RangeZipReader,
    private readonly zip: ZipReader<ByteSource>,
    private readonly records: ReadonlyMap<string, FileEntry>,
    private readonly readError: (path: string, error: unknown) => unknown,
    private password?: string,
  ) {
    super(name, entries);
  }

  static async open(name: string, source: ByteSource, options: ZipOpenOptions = {}): Promise<ZipArchiveReader> {
    const { signal, password } = options;
    const checked = await checkedByteSource(source, signal);
    const size = await checked.size();
    const { RangeZipReader, ZipReader, zipReadError } = await import('./zip-codec.js');
    signal?.throwIfAborted();
    const input = new RangeZipReader(checked, size, signal);
    const zip = new ZipReader(input, { useWebWorkers: false, useCompressionStream: true });
    const entries: ArchiveEntry[] = [];
    const records = new Map<string, FileEntry>();
    const paths = new Map<string, { path: string; directory: boolean; explicit: boolean }>();
    try {
      for await (const entry of zip.getEntriesGenerator({ decodeText: decodeFilename })) {
        signal?.throwIfAborted();
        if (entries.length >= ENTRY_LIMIT) throw new Error('ZIP entry count budget exceeded');
        const path = checkedPath(entry.filename);
        // Unicode extra fields can override the original path. Both names must be safe.
        checkedPath(decodeFilename(entry.rawFilename, entry.filenameUTF8 ? 'utf-8' : 'cp437', 'filename') ??
          new TextDecoder().decode(entry.rawFilename));
        if (entry.symlink || (entry.unixMode != null && ![0, 0o040000, 0o100000].includes(entry.unixMode & 0o170000))) {
          throw new Error(`unsupported ZIP link or special file: ${path}`);
        }
        if (!Number.isSafeInteger(entry.uncompressedSize) || entry.uncompressedSize < 0 ||
            !Number.isSafeInteger(entry.compressedSize) || entry.compressedSize < 0 ||
            !Number.isSafeInteger(entry.offset) || entry.offset < 0 || entry.offset >= size) {
          throw new Error(`invalid ZIP member size or offset: ${path}`);
        }
        const key = path.toLowerCase();
        const existing = paths.get(key);
        if (existing && (existing.explicit || existing.path !== path || !entry.directory)) {
          throw new Error(`conflicting ZIP member path: ${path}`);
        }
        paths.set(key, { path, directory: entry.directory, explicit: true });
        let parent = dirname(path);
        while (parent) {
          const lowered = parent.toLowerCase();
          const prior = paths.get(lowered);
          if (prior) {
            if (prior.path !== parent || !prior.directory) throw new Error(`conflicting ZIP directory: ${parent}`);
            break;
          }
          if (paths.size >= ENTRY_LIMIT * 2) throw new Error('ZIP path count budget exceeded');
          paths.set(lowered, { path: parent, directory: true, explicit: false });
          parent = dirname(parent);
        }
        entries.push({ path, size: entry.uncompressedSize, isDirectory: entry.directory });
        if (!entry.directory) records.set(path, entry);
      }
      signal?.throwIfAborted();
      input.finishIndex();
      return new ZipArchiveReader(name, entries, checked, input, zip, records, zipReadError, password);
    } catch (error) {
      await zip.close();
      throw error;
    }
  }

  static async probe(source: ByteSource): Promise<boolean> {
    const magic = await source.readRange(0, 4);
    return magic.length === 4 && magic[0] === 0x50 && magic[1] === 0x4b &&
      ((magic[2] === 3 && magic[3] === 4) || (magic[2] === 5 && magic[3] === 6));
  }

  override async readFile(path: string, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    const { size } = this.requireEntry(path);
    this.checkBufferLength(size);
    return readStreamRange(this.openStream(path, options), 0, size, true);
  }

  override openStream(path: string, options: ArchiveReadOptions = {}): ReadableStream<Uint8Array> {
    const entry = this.record(path);
    if (entry.uncompressedSize > DECODE_BYTES) throw new Error('ZIP decode work budget exceeded');
    return this.decode(entry, options);
  }

  override async readRange(path: string, offset: number, length: number, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    checkRange(offset, length);
    const signal = this.readSignal(options);
    signal.throwIfAborted();
    const entry = this.record(path);
    const count = Math.min(length, Math.max(0, entry.uncompressedSize - offset));
    this.checkBufferLength(count);
    const complete = offset === 0 && count === entry.uncompressedSize;
    if (complete) return this.readFile(path, options);
    if (!count) return new Uint8Array();
    if (entry.compressionMethod === 0 && !entry.encrypted) {
      if (entry.compressedSize !== entry.uncompressedSize) throw new Error('invalid ZIP STORED member size');
      return this.track(this.input.run(signal, async () => {
        // The source is pinned for this reader's lifetime. Cache only the
        // validated offset, never the entry bytes or a failed/aborted probe.
        let dataOffset = this.storedOffsets.get(entry);
        if (dataOffset === undefined) {
          await entry.getData(new WritableStream(), { checkOverlappingEntryOnly: true, checkLocalDirectory: true, signal });
          signal.throwIfAborted();
          dataOffset = entry.localDirectory!.dataOffset;
          this.storedOffsets.set(entry, dataOffset);
        }
        const start = dataOffset + offset;
        if (count <= STORED_RANGE_BYTES) return this.source.readRange(start, count, signal);
        const result = new Uint8Array(count);
        for (let done = 0; done < count; done += STORED_RANGE_BYTES) {
          result.set(await this.source.readRange(start + done, Math.min(STORED_RANGE_BYTES, count - done), signal), done);
        }
        return result;
      }));
    }
    if (offset + count > DECODE_BYTES) throw new Error('ZIP decode work budget exceeded');
    return readStreamRange(this.decode(entry, options), offset, count, false);
  }

  override async close(): Promise<void> {
    await super.close();
    this.password = undefined;
    await Promise.allSettled(this.active);
    await this.zip.close();
  }

  protected async extract(entry: ArchiveEntry): Promise<Uint8Array> {
    return this.readFile(entry.path);
  }

  private record(path: string): FileEntry {
    return this.records.get(this.requireEntry(path).path)!;
  }

  private track<T>(promise: Promise<T>): Promise<T> {
    this.active.add(promise);
    return promise.finally(() => this.active.delete(promise));
  }

  private decode(entry: FileEntry, options: ArchiveReadOptions): ReadableStream<Uint8Array> {
    const cancel = new AbortController();
    const signal = AbortSignal.any([this.readSignal(options), cancel.signal]);
    let work: Promise<void> | undefined;
    let demand = false;
    let wake: (() => void) | undefined;
    let decoded = 0;
    const unblock = () => { wake?.(); wake = undefined; };
    return new ReadableStream<Uint8Array>({
      pull: (controller) => {
        demand = true;
        unblock();
        if (work) return;
        const abort = () => {
          unblock();
          controller.error(signal.reason);
        };
        signal.addEventListener('abort', abort, { once: true });
        const output = new WritableStream<Uint8Array>({
          async write(chunk) {
            decoded += chunk.byteLength;
            if (decoded > DECODE_BYTES || decoded > entry.uncompressedSize) {
              throw new Error('ZIP decode work budget or member size exceeded');
            }
            signal.throwIfAborted();
            if (!demand) await new Promise<void>((resolve) => { wake = resolve; });
            signal.throwIfAborted();
            demand = false;
            controller.enqueue(chunk);
          },
        }, { highWaterMark: 1 });
        work = this.track(this.input.run(signal, async () => {
          await entry.getData(output, {
            password: this.password, signal, checkCrc32: true, checkAuthenticationCode: true,
            checkLocalDirectory: true,
          });
        })).then(() => {
          if (!signal.aborted) controller.close();
        }, (error: unknown) => {
          if (!signal.aborted) controller.error(this.readError(entry.filename, error));
          else controller.error(signal.reason);
        }).finally(() => signal.removeEventListener('abort', abort));
      },
      async cancel(reason) {
        cancel.abort(reason);
        await work;
      },
    }, { highWaterMark: 0 });
  }
}
