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
const MAX_STORED_PARALLEL_READS = 16;
const ENTRY_LIMIT = 32_768;
const DECODE_BYTES = 512 * 1024 * 1024;

export interface ZipOpenOptions extends ArchiveReadOptions {
  /** Per-reader concurrency for unencrypted STORED ranges (1–16, default 16). */
  readonly maxParallelReads?: number;
  readonly password?: string;
  /** Reject entries that would require decoding to reach a distant byte. */
  readonly storedOnly?: boolean;
  /** Ordered sizes of native split ZIP disks (.z01, ..., .zip) in the concatenated source. */
  readonly diskSizes?: readonly number[];
  /** Check the first encrypted file before returning the index to standalone game detection. */
  readonly validatePassword?: boolean;
  /** Alternative for callers that still have the individual disk sources. */
  readonly zipDisks?: readonly ByteSource[];
}

async function zipDiskOffsets(size: number, { diskSizes, zipDisks, signal }: ZipOpenOptions): Promise<number[]> {
  const disks = diskSizes ?? zipDisks;
  if (!disks) return [0];
  if (disks.length < 2 || disks.length > 256) throw new Error('invalid ZIP disk count');
  const offsets: number[] = [];
  let total = 0;
  for (let i = 0; i < disks.length; i++) {
    signal?.throwIfAborted();
    const length = diskSizes ? diskSizes[i]! : await zipDisks![i]!.size(signal);
    if (!Number.isSafeInteger(length) || length <= 0 || length > size - total) throw new Error('invalid ZIP disk size');
    offsets.push(total);
    total += length;
  }
  if (total !== size) throw new Error('ZIP disk sizes do not match source');
  return offsets;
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
  #password?: string;
  get encrypted(): boolean { return !!this.#password; }

  private constructor(
    name: string,
    entries: readonly ArchiveEntry[],
    private readonly source: ByteSource,
    private readonly input: RangeZipReader,
    private readonly zip: ZipReader<ByteSource>,
    private readonly records: ReadonlyMap<string, FileEntry>,
    private readonly readError: (path: string, error: unknown) => unknown,
    private readonly maxParallelReads: number,
    password?: string,
  ) {
    super(name, entries);
    this.#password = password;
  }

  static async open(name: string, source: ByteSource, options: ZipOpenOptions = {}): Promise<ZipArchiveReader> {
    const { signal, password, maxParallelReads = MAX_STORED_PARALLEL_READS } = options;
    if (!Number.isInteger(maxParallelReads) || maxParallelReads < 1 || maxParallelReads > MAX_STORED_PARALLEL_READS) {
      throw new RangeError(`maxParallelReads must be an integer from 1 to ${MAX_STORED_PARALLEL_READS}`);
    }
    const checked = await checkedByteSource(source, signal);
    const size = await checked.size();
    const offsets = await zipDiskOffsets(size, options);
    const { RangeZipReader, ZipReader, checkZipPassword, zipReadError } = await import('./zip-codec.js');
    signal?.throwIfAborted();
    const input = new RangeZipReader(checked, size, offsets, signal);
    const zip = new ZipReader(input, { useWebWorkers: false, useCompressionStream: true });
    const entries: ArchiveEntry[] = [];
    const records = new Map<string, FileEntry>();
    let encrypted: FileEntry | undefined;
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
            !Number.isSafeInteger(entry.offset) || entry.offset < 0 || entry.offset >= input.diskSize(entry.diskNumberStart)) {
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
        if (!entry.directory) {
          if (options.storedOnly && (entry.encrypted || entry.compressionMethod !== 0 ||
              entry.compressedSize !== entry.uncompressedSize)) {
            throw new Error('仅支持未加密、未压缩（STORE）的 ZIP。');
          }
          records.set(path, entry);
          if (entry.encrypted) encrypted ??= entry;
        }
      }
      if (options.validatePassword && encrypted) {
        await checkZipPassword(encrypted, password, signal);
      }
      signal?.throwIfAborted();
      input.finishIndex();
      return new ZipArchiveReader(
        name, entries, checked, input, zip, records, zipReadError, maxParallelReads, encrypted ? password : undefined,
      );
    } catch (error) {
      await zip.close();
      throw error;
    }
  }

  static async probe(source: ByteSource): Promise<boolean> {
    const magic = await source.readRange(0, 4);
    return magic.length === 4 && magic[0] === 0x50 && magic[1] === 0x4b &&
      ((magic[2] === 3 && magic[3] === 4) || (magic[2] === 5 && magic[3] === 6) || (magic[2] === 7 && magic[3] === 8));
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
          // zip.js has already added getDiskOffset() to this local header's position.
          dataOffset = entry.localDirectory!.dataOffset;
          this.storedOffsets.set(entry, dataOffset);
        }
        const start = dataOffset + offset;
        if (count <= STORED_RANGE_BYTES) return this.source.readRange(start, count, signal);
        // Only unencrypted STORED input is directly addressable. Keep the
        // decoder lock until every bounded range settles, even on failure.
        const result = new Uint8Array(count);
        const cancel = new AbortController();
        const owner = AbortSignal.any([signal, cancel.signal]);
        let next = 0;
        const copy = async () => {
          while (next < count) {
            owner.throwIfAborted();
            const at = next;
            next += STORED_RANGE_BYTES;
            const length = Math.min(STORED_RANGE_BYTES, count - at);
            result.set(await this.source.readRange(start + at, length, owner), at);
          }
        };
        const workers = Array.from({ length: Math.min(this.maxParallelReads, Math.ceil(count / STORED_RANGE_BYTES)) }, copy);
        try {
          await Promise.all(workers);
        } catch (error) {
          cancel.abort(error);
          await Promise.allSettled(workers);
          throw error;
        }
        return result;
      }));
    }
    // zip.js verifies AES authentication and ZipCrypto CRC only at EOF. Keep
    // just the requested window but wait for verification before returning it.
    const end = offset + count;
    if ((entry.encrypted ? entry.uncompressedSize : end) > DECODE_BYTES) throw new Error('ZIP decode work budget exceeded');
    return readStreamRange(this.decode(entry, options, offset, end), 0, count, entry.encrypted);
  }

  override async close(): Promise<void> {
    await super.close();
    this.#password = undefined;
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

  private decode(entry: FileEntry, options: ArchiveReadOptions, start = 0, end = entry.uncompressedSize): ReadableStream<Uint8Array> {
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
            const position = decoded;
            decoded += chunk.byteLength;
            if (decoded > DECODE_BYTES || decoded > entry.uncompressedSize) {
              throw new Error('ZIP decode work budget or member size exceeded');
            }
            signal.throwIfAborted();
            if (decoded <= start || position >= end) return;
            if (!demand) await new Promise<void>((resolve) => { wake = resolve; });
            signal.throwIfAborted();
            demand = false;
            controller.enqueue(chunk.subarray(Math.max(0, start - position), end - position));
          },
        }, { highWaterMark: 1 });
        work = this.track(this.input.run(signal, async () => {
          await entry.getData(output, {
            password: entry.encrypted ? this.#password : undefined, signal, checkCrc32: true, checkAuthenticationCode: true,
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
