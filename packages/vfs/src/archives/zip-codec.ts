import {
  ERR_ENCRYPTED, ERR_INVALID_PASSWORD, ERR_UNSUPPORTED_COMPRESSION,
  ERR_UNSUPPORTED_ENCRYPTION, Reader, configure, type CreateReadableOptions, type FileEntry,
} from '@zip.js/zip.js';
import { checkRange, type ByteSource } from './byte-source.js';

export { ZipReader } from '@zip.js/zip.js';

const CHUNK_BYTES = 64 * 1024;
const INDEX_BYTES = 8 * 1024 * 1024;
const PASSWORD_PROBE_BYTES = 64;
const WAITING_READS = 8;

configure({ chunkSize: CHUNK_BYTES });

export class RangeZipReader extends Reader<ByteSource> {
  private indexedBytes = 0;
  private indexing = true;
  private signal?: AbortSignal;
  private busy = false;
  private readonly queue: (() => void)[] = [];

  constructor(
    private readonly source: ByteSource,
    size: number,
    private readonly diskOffsets: readonly number[],
    signal?: AbortSignal,
  ) {
    super(source);
    this.size = size;
    this.signal = signal;
  }

  // zip.js SplitDataReader hooks: directory, Zip64 locator and member offsets
  // are disk-relative. All actual I/O stays on the same bounded virtual source.
  get lastDiskNumber() { return this.diskOffsets.length - 1; }

  getDiskOffset(diskNumber: number): number {
    const offset = this.diskOffsets[diskNumber];
    if (offset === undefined) throw new Error('invalid ZIP disk number');
    return offset;
  }

  diskSize(diskNumber: number): number {
    return (this.diskOffsets[diskNumber + 1] ?? this.size) - this.getDiskOffset(diskNumber);
  }

  finishIndex() {
    this.indexing = false;
    this.signal = undefined;
  }

  override createReadable(options?: CreateReadableOptions): ReadableStream<Uint8Array> {
    // Only checkPasswordOnly streams during open. Cap the whole probe, not
    // the chunk size: zip.js otherwise prefetches several chunks per header.
    if (this.indexing && options?.size !== undefined && options.size > PASSWORD_PROBE_BYTES) {
      return super.createReadable({ ...options, size: PASSWORD_PROBE_BYTES });
    }
    return super.createReadable(options);
  }

  override async readUint8Array(offset: number, length: number): Promise<Uint8Array> {
    const signal = this.signal;
    checkRange(offset, length);
    length = Math.min(length, Math.max(0, this.size - offset));
    if (this.indexing) this.chargeIndex(length);
    if (length <= CHUNK_BYTES) return this.source.readRange(offset, length, signal);
    const result = new Uint8Array(length);
    for (let start = 0; start < length; start += CHUNK_BYTES) {
      result.set(await this.source.readRange(offset + start, Math.min(CHUNK_BYTES, length - start), signal), start);
    }
    return result;
  }

  private chargeIndex(length: number) {
    this.indexedBytes += length;
    if (this.indexedBytes > INDEX_BYTES) throw new Error('ZIP index byte budget exceeded');
  }

  /** zip.js binds entry closures to this reader, so only one operation owns its signal. */
  async run<T>(signal: AbortSignal, read: () => Promise<T>): Promise<T> {
    signal.throwIfAborted();
    if (this.busy) {
      if (this.queue.length >= WAITING_READS) throw new Error('ZIP pending read budget exceeded');
      await new Promise<void>((resolve, reject) => {
        const next = () => {
          signal.removeEventListener('abort', abort);
          resolve();
        };
        const abort = () => {
          const at = this.queue.indexOf(next);
          if (at >= 0) this.queue.splice(at, 1);
          reject(signal.reason);
        };
        this.queue.push(next);
        signal.addEventListener('abort', abort, { once: true });
      });
    }
    this.busy = true;
    this.signal = signal;
    try {
      signal.throwIfAborted();
      return await read();
    } finally {
      this.signal = undefined;
      const next = this.queue.shift();
      if (next) next();
      else this.busy = false;
    }
  }
}

export async function checkZipPassword(entry: FileEntry, password?: string, signal?: AbortSignal): Promise<void> {
  signal?.throwIfAborted();
  if (!password) throw new Error('ZIP 压缩包已加密，请输入密码。 (ZIP requires a password)');
  try {
    await entry.getData(new WritableStream(), { password, signal, checkPasswordOnly: true, checkLocalDirectory: true });
  } catch (error) {
    signal?.throwIfAborted();
    if (error instanceof Error && error.message === ERR_INVALID_PASSWORD) {
      throw new Error('ZIP 密码错误，请重新输入。 (incorrect ZIP password)');
    }
    throw zipReadError(entry.filename, error);
  }
}

export function zipReadError(path: string, error: unknown): unknown {
  if (!(error instanceof Error)) return error;
  if (error.message === ERR_ENCRYPTED) return new Error(`ZIP member requires a password: ${path}`, { cause: error });
  if (error.message === ERR_INVALID_PASSWORD) return new Error(`incorrect ZIP password: ${path}`, { cause: error });
  if (error.message === ERR_UNSUPPORTED_ENCRYPTION || error.message === ERR_UNSUPPORTED_COMPRESSION) {
    return new Error(`unsupported ZIP member encoding: ${path}`, { cause: error });
  }
  return error;
}
