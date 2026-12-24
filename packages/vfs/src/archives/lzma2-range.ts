import { checkRange, type ByteSource } from "./byte-source.js";
import { ARCHIVE_DECODE_BYTES, ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK, type Lzma2Folder, type Lzma2Packet } from "./libarchive-messages.js";
import { acquireLibarchiveWorker, LibarchiveSession } from "./libarchive-session.js";

const CACHE_BYTES = 64 * 1024 * 1024;
const PAGE = 4096;
const BATCH = 8 * ARCHIVE_INPUT_CHUNK;
type ReadInput = (offset: number, length: number) => Promise<Uint8Array>;

interface Cursor {
  session: LibarchiveSession;
  next: number;
  release(): void;
  timer?: ReturnType<typeof setTimeout>;
}

// A folder is a single LZMA2 stream, possibly spanning several solid members.
// Store absolute positions as doubles: neither axis is limited to 32 bits.
export class Lzma2Ranges {
  private readonly pages: Float64Array[] = [];
  private readonly cache = new Map<number, Uint8Array>();
  private cached = 0;
  private count = 0;
  private packed: number;
  private unpacked = 0;
  private properties = false;
  private idle?: Cursor;
  private retired = false;

  constructor(readonly folder: Lzma2Folder, private readonly source: ByteSource, private readonly size: number) {
    checkRange(folder.offset, folder.packed);
    checkRange(0, folder.unpacked);
    if (folder.offset + folder.packed > size) throw new Error("7z LZMA2 folder outside archive");
    if (!Number.isInteger(folder.property) || folder.property < 0 || folder.property > 28) {
      throw new Error("7z LZMA dictionary exceeds the 64 MiB limit");
    }
    this.packed = folder.offset;
  }

  private field(i: number, column: number): number {
    return this.pages[Math.floor(i / PAGE)]![(i % PAGE) * 3 + column]!;
  }
  private input(i: number) { return i === this.count ? this.packed : this.field(i, 0); }
  private output(i: number) { return i === this.count ? this.unpacked : this.field(i, 1); }
  private control(i: number) { return this.field(i, 2); }
  private reset(i: number) { return this.control(i) === 1 || this.control(i) >= 0xe0; }

  private async extend(end: number, read: ReadInput) {
    const limit = this.folder.offset + this.folder.packed;
    while (this.unpacked < end) {
      const at = this.packed;
      if (this.count >= ARCHIVE_INDEX_BYTES / 32) throw new Error("7z LZMA2 packet index budget exceeded");
      if (limit - at < 5) throw new Error("truncated 7z LZMA2 stream");
      const h = await read(at, Math.min(6, limit - at));
      // Concurrent ranges can extend the same index while the read is pending.
      if (at !== this.packed) continue;
      const c = h[0]!;
      const copy = c === 1 || c === 2;
      const reset = c === 1 || c >= 0xe0;
      if ((!copy && c < 0x80) || (!this.count && !reset) ||
          (!copy && c < 0xc0 && !this.properties) || (c >= 0xc0 && h[5]! > 224)) {
        throw new Error("invalid 7z LZMA2 packet header");
      }
      const n = 1 + (h[1]! << 8) + h[2]! + (copy ? 0 : (c & 31) << 16);
      const bytes = copy ? 3 + n : (c >= 0xc0 ? 7 : 6) + (h[3]! << 8) + h[4]!;
      if (bytes >= limit - at || n > this.folder.unpacked - this.unpacked) {
        throw new Error("7z LZMA2 packet exceeds folder bounds");
      }
      if (this.count % PAGE === 0) this.pages.push(new Float64Array(PAGE * 3));
      this.pages.at(-1)!.set([at, this.unpacked, c], (this.count % PAGE) * 3);
      this.count++;
      this.properties = c >= 0xc0 || (c !== 1 && this.properties);
      this.packed += bytes;
      this.unpacked += n;
    }
  }

  private find(position: number) {
    let lo = 0, hi = this.count;
    while (hi - lo > 1) {
      const mid = Math.floor((lo + hi) / 2);
      if (this.output(mid) <= position) lo = mid;
      else hi = mid;
    }
    return lo;
  }

  private remember(i: number, data: Uint8Array) {
    if (this.cache.has(i)) return;
    while (this.cached + data.length > CACHE_BYTES || this.cache.size >= 8192) {
      const oldest = this.cache.keys().next().value!;
      this.cached -= this.cache.get(oldest)!.length;
      this.cache.delete(oldest);
    }
    this.cache.set(i, data);
    this.cached += data.length;
  }

  private take(): Cursor | undefined {
    const cursor = this.idle;
    this.idle = undefined;
    if (cursor) clearTimeout(cursor.timer);
    return cursor;
  }

  private discard() {
    const cursor = this.take();
    cursor?.session.close();
    cursor?.release();
  }

  close() {
    this.retired = true;
    this.discard();
    this.cache.clear();
    this.cached = 0;
  }

  private async batch(at: number, length: number, read: ReadInput) {
    const input = new Uint8Array(length);
    const reads = [];
    for (let i = 0; i < length; i += ARCHIVE_INPUT_CHUNK) {
      const n = Math.min(ARCHIVE_INPUT_CHUNK, length - i);
      reads.push(read(at + i, n).then(bytes => input.set(bytes, i)));
    }
    await Promise.all(reads);
    return input;
  }

  async read(offset: number, length: number, owner: AbortSignal): Promise<Uint8Array> {
    checkRange(offset, length);
    const end = offset + length;
    if (end > this.folder.unpacked) throw new Error("7z member exceeds LZMA2 folder");
    owner.throwIfAborted();
    if (!length) return new Uint8Array();
    const request = new AbortController();
    const signal = AbortSignal.any([owner, request.signal]);
    // Count headers and copy packets too, even when no decoder is needed.
    let remaining = ARCHIVE_DECODE_BYTES;
    const read: ReadInput = async (at, bytes) => {
      if (bytes > remaining) throw new Error("archive decoder input byte budget exceeded");
      remaining -= bytes;
      return this.source.readRange(at, bytes, signal);
    };
    const cursor = this.take();
    const release = cursor?.release ?? await acquireLibarchiveWorker(signal);
    let session = cursor?.session;
    let next = cursor?.next ?? -1;
    let retained = false;
    const abort = () => session?.close(signal.reason);
    signal.addEventListener("abort", abort, { once: true });
    try {
      signal.throwIfAborted();
      await this.extend(end, read);
      const result = new Uint8Array(length);
      const first = this.find(offset), last = this.find(end - 1);
      let start = -1, stop = -1;
      const copy = (i: number, data: Uint8Array) => {
        const pos = this.output(i);
        result.set(data.subarray(Math.max(0, offset - pos), end - pos), Math.max(0, pos - offset));
      };
      for (let i = first; i <= last; i++) {
        const cached = this.cache.get(i);
        if (cached) copy(i, cached);
        else if (this.control(i) >= 0x80) {
          if (start < 0) start = i;
          stop = i;
        }
      }
      if (start >= 0) {
        while (start !== next && !this.reset(start)) start--;
        if (this.output(stop + 1) - this.output(start) > ARCHIVE_DECODE_BYTES ||
            this.input(stop + 1) - this.input(start) > ARCHIVE_DECODE_BYTES) {
          throw new Error("7z decode work budget exceeded");
        }
        session ??= new LibarchiveSession(this.source, this.size, new AbortController().signal, 0);
      }
      for (let i = start < 0 ? first : Math.min(first, start); i <= last;) {
        const at = this.input(i), pos = this.output(i);
        const n = this.output(i + 1) - pos;
        if (i >= start && i <= stop) {
          // Keep copy packets in the decoder history. Batch complete packets only,
          // never crossing a dictionary reset or reading beyond the last dependency.
          const packets: Lzma2Packet[] = [];
          let j = i;
          while (j <= stop && packets.length < 64 && (j === i || !this.reset(j)) &&
              this.input(j + 1) - at <= BATCH && this.output(j + 1) - pos <= 2 ** 21) {
            packets.push({ length: this.input(j + 1) - this.input(j), expected: this.output(j + 1) - this.output(j),
              emit: j >= first || this.control(j) >= 0x80 });
            j++;
          }
          const input = await this.batch(at, this.input(j) - at, read);
          const output = await session!.packets(input, packets, this.reset(i) ? this.folder.property : undefined);
          let written = 0;
          for (const packet of packets) {
            if (packet.emit) {
              const bytes = output.subarray(written, written + packet.expected);
              if (this.control(i) >= 0x80) this.remember(i, bytes.slice());
              if (i >= first) copy(i, bytes);
              written += packet.expected;
            }
            i++;
          }
          next = i;
          continue;
        } else if (this.control(i) < 0x80) {
          const from = Math.max(0, offset - pos), to = Math.min(n, end - pos);
          result.set(await read(at + 3 + from, to - from), pos + from - offset);
        }
        i++;
      }
      signal.throwIfAborted();
      // The next engine page usually continues the same dictionary. Keep its
      // worker permit until reuse, eviction, reader close, or a short idle timeout.
      if (session && !this.retired) {
        this.discard();
        this.idle = { session, next, release, timer: setTimeout(() => this.discard(), 750) };
        retained = true;
      }
      return result;
    } finally {
      signal.removeEventListener("abort", abort);
      if (!retained) {
        request.abort();
        session?.close();
        release();
      }
    }
  }
}
