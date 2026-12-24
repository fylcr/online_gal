import { checkRange, checkedByteSource, type ByteSource } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES, ARCHIVE_INDEX_BYTES } from './libarchive-messages.js';
import type { ProtectedMember } from './protected-7z-index.js';
import { runSevenZip } from './protected-7z-session.js';
import { BaseArchiveReader, readStreamRange, type ArchiveEntry, type ArchiveReader, type ArchiveReadOptions } from './reader.js';

export async function openProtected7z(name: string, source: ByteSource,
  options: { password?: string; signal?: AbortSignal } = {},
): Promise<ArchiveReader> {
  const { password, signal = new AbortController().signal } = options;
  signal.throwIfAborted();
  if (!password) throw new Error('encrypted 7z archive requires a password');
  if (password.length > 1024 || password.includes('\0')) throw new Error('invalid 7z password');
  if (typeof SharedArrayBuffer === 'undefined' || typeof Worker === 'undefined') {
    throw new Error('protected 7z requires a cross-origin isolated browser with SharedArrayBuffer and workers');
  }
  const checked = await checkedByteSource(source, signal);
  const listing = await runSevenZip(checked, password, signal);
  if (!listing) throw new Error('missing 7z index');
  const { entries, headerEncrypted } = listing;
  if (headerEncrypted) return new Protected7zReader(name, entries, checked, password, true);

  // A successful listing alone does not validate a password on clear-header
  // archives. Check the cheapest encrypted member if it fits the open budget.
  // Discard all its output in the worker and let 7zz verify the CRC at EOF.
  let probe: ProtectedMember | undefined;
  let cheapest = ARCHIVE_INDEX_BYTES;
  for (const entry of entries) {
    const work = entry.workBefore + entry.size;
    if (entry.encrypted && entry.size && work <= cheapest) {
      probe = entry;
      cheapest = work;
    }
  }
  if (probe) {
    await runSevenZip(checked, password, signal, {
      selector: probe.selector, size: probe.size, start: 0, end: 0, verify: true,
    });
  }
  signal.throwIfAborted();
  return new Protected7zReader(name, entries, checked, password, !!probe);
}

class Protected7zReader extends BaseArchiveReader {
  readonly format = '7z';
  override readonly streaming = true;
  readonly #source: ByteSource;
  #password: string;
  #verified: boolean;
  readonly encrypted: boolean;

  constructor(name: string, entries: ProtectedMember[], source: ByteSource, password: string, verified: boolean) {
    super(name, entries, 0);
    this.#source = source;
    this.#password = password;
    this.#verified = verified;
    this.encrypted = verified || entries.some(entry => entry.encrypted);
  }

  override async readFile(path: string, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    const { size } = this.requireEntry(path);
    this.checkBufferLength(size);
    return readStreamRange(this.openStream(path, options), 0, size, true);
  }

  override openStream(path: string, options: ArchiveReadOptions = {}): ReadableStream<Uint8Array> {
    const entry = this.requireEntry(path) as ProtectedMember;
    return this.decode(entry, 0, entry.size, options);
  }

  override async readRange(path: string, offset: number, length: number,
    options: ArchiveReadOptions = {},
  ): Promise<Uint8Array> {
    checkRange(offset, length);
    this.readSignal(options).throwIfAborted();
    const entry = this.requireEntry(path) as ProtectedMember;
    const count = Math.min(length, Math.max(0, entry.size - offset));
    this.checkBufferLength(count);
    if (!count) return new Uint8Array();
    return readStreamRange(this.decode(entry, offset, offset + count, options), 0, count, true);
  }

  protected async extract(entry: ArchiveEntry): Promise<Uint8Array> { return this.readFile(entry.path); }

  override async close(): Promise<void> {
    this.#password = '';
    await super.close();
  }

  private decode(entry: ProtectedMember, start: number, end: number, options: ArchiveReadOptions) {
    // Without a cheap open-time check a wrong password can produce arbitrary
    // bytes (notably Copy+AES). Don't complete the first range before CRC.
    const verify = end === entry.size || (entry.encrypted && !this.#verified);
    if (entry.workBefore + (verify ? entry.size : end) > ARCHIVE_DECODE_BYTES) {
      throw new Error('7z decode work budget exceeded');
    }
    const cancel = new AbortController();
    const signal = AbortSignal.any([this.readSignal(options), cancel.signal]);
    let resume: (() => void) | undefined;
    let yielded: () => void;
    return new ReadableStream<Uint8Array>({
      pull: (controller) => new Promise<void>((resolve) => {
        yielded = resolve;
        if (resume) return resume();
        const selection = { selector: entry.selector, size: entry.size, start, end, verify };
        void runSevenZip(this.#source, this.#password, signal, selection, (chunk, next) => {
          resume = next;
          controller.enqueue(chunk);
          yielded();
        }).then(() => {
          if (verify && entry.encrypted) this.#verified = true;
          if (!cancel.signal.aborted) controller.close();
        }, (error) => controller.error(error)).finally(() => yielded());
      }),
      cancel: (reason) => cancel.abort(reason),
    }, { highWaterMark: 0 });
  }
}
