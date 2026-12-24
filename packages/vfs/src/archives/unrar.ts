import { checkRange, checkedByteSource, type ByteSource } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES, ARCHIVE_INDEX_BYTES } from './libarchive-messages.js';
import { BaseArchiveReader, readStreamRange, type ArchiveEntry, type ArchiveReader, type ArchiveReadOptions } from './reader.js';
import { runUnrar, type Volume } from './unrar-session.js';
import type { Member } from './unrar-worker.js';
import { orderArchiveVolumes } from './volumes.js';

export async function openUnrar(name: string, parts: readonly { name: string; source: ByteSource }[],
  options: { password?: string; signal?: AbortSignal } = {},
): Promise<ArchiveReader> {
  const { password = '', signal = new AbortController().signal } = options;
  signal.throwIfAborted();
  if (password.length > 127 || password.includes('\0')) throw new Error('invalid RAR password');
  if (typeof SharedArrayBuffer === 'undefined' || typeof Worker === 'undefined') {
    throw new Error('UnRAR requires a cross-origin isolated browser with SharedArrayBuffer and workers');
  }
  if (!parts.length) throw new Error('missing RAR volume');
  const ordered = parts.length > 1 ? orderArchiveVolumes(parts) : undefined;
  if (ordered && ordered.kind !== 'rar') throw new Error('invalid native RAR volume names');
  const volumes: Volume[] = [];
  for (const part of ordered?.parts ?? parts) {
    const source = await checkedByteSource(part.source, signal);
    const size = await source.size(signal);
    if (!size) throw new Error('empty RAR volume');
    volumes.push({ source, size });
  }
  const listing = await runUnrar(volumes, password, signal);
  if (!listing) throw new Error('missing RAR index');
  const { entries } = listing;
  // A listing with clear filenames may succeed without a password, even
  // when every member is too large for the open-time verification budget.
  if (!password && entries.some(entry => entry.encrypted)) throw new Error('RAR archive requires a password');
  // RAR4 with visible names does not check passwords while listing. Verify
  // the cheapest nonempty encrypted member if its solid group fits the budget.
  if (!listing.verified) {
    let probe = -1;
    let cheapest = ARCHIVE_INDEX_BYTES;
    let packed = 0;
    for (const [i, entry] of entries.entries()) {
      if (entry.group === i) packed = 0;
      packed += entry.packed;
      const cost = Math.max(packed, entry.workBefore + entry.size);
      if (entry.encrypted && entry.size && cost <= cheapest) {
        probe = i;
        cheapest = cost;
      }
    }
    if (probe !== -1) {
      await runUnrar(volumes, password, signal, {
        members: group(entries, probe), start: 0, end: 0, verify: true,
      });
      listing.verified = true;
    }
  }
  signal.throwIfAborted();
  return new UnrarReader(name, entries, volumes, password, listing.verified);
}

function group(entries: Member[], index: number): Member[] {
  return entries.slice(entries[index]!.group, index + 1).filter(e => !e.isDirectory);
}

class UnrarReader extends BaseArchiveReader {
  readonly format = 'rar';
  readonly encrypted: boolean;
  override readonly streaming = true;
  readonly #positions = new Map<string, number>();
  #password: string;
  #verified: boolean;

  constructor(name: string, private readonly entries: Member[], private readonly volumes: Volume[],
    password: string, verified: boolean,
  ) {
    super(name, entries, 0);
    this.#password = password;
    this.#verified = verified;
    this.encrypted = verified || entries.some(entry => entry.encrypted);
    entries.forEach((entry, i) => this.#positions.set(entry.path, i));
  }

  override async readFile(path: string, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    this.readSignal(options).throwIfAborted();
    const { size } = this.requireEntry(path);
    this.checkBufferLength(size);
    return readStreamRange(this.openStream(path, options), 0, size, true);
  }

  override openStream(path: string, options: ArchiveReadOptions = {}): ReadableStream<Uint8Array> {
    const entry = this.requireEntry(path);
    return this.decode(entry, 0, entry.size, options);
  }

  override async readRange(path: string, offset: number, length: number,
    options: ArchiveReadOptions = {},
  ): Promise<Uint8Array> {
    checkRange(offset, length);
    this.readSignal(options).throwIfAborted();
    const entry = this.requireEntry(path);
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

  private decode(entry: ArchiveEntry, start: number, end: number, options: ArchiveReadOptions) {
    const index = this.#positions.get(entry.path)!;
    const { encrypted, workBefore } = this.entries[index]!;
    const verify = end === entry.size || (encrypted && !this.#verified);
    if (workBefore + (verify ? entry.size : end) > ARCHIVE_DECODE_BYTES) {
      throw new Error('RAR decode work budget exceeded');
    }
    const cancel = new AbortController();
    const signal = AbortSignal.any([this.readSignal(options), cancel.signal]);
    let resume: (() => void) | undefined;
    let yielded: () => void;
    return new ReadableStream<Uint8Array>({
      pull: controller => new Promise<void>(resolve => {
        yielded = resolve;
        if (resume) return resume();
        const selection = { members: group(this.entries, index), start, end, verify };
        void runUnrar(this.volumes, this.#password, signal, selection, (bytes, next) => {
          resume = next;
          controller.enqueue(bytes);
          yielded();
        }).then(() => {
          if (verify && encrypted && entry.size) this.#verified = true;
          if (!cancel.signal.aborted) controller.close();
        }, error => controller.error(error)).finally(() => yielded());
      }),
      cancel: reason => cancel.abort(reason),
    }, { highWaterMark: 0 });
  }
}
