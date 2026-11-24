import { checkedByteSource, type ByteSource } from './byte-source.js';
import { ARCHIVE_DECODE_BYTES } from './libarchive-messages.js';

export interface Rar5Record {
  readonly path: string;
  readonly size: number;
  readonly isDirectory: boolean;
  readonly ordinal: number;
  readonly dataOffset: number;
  readonly packedSize: number;
  readonly stored: boolean;
  readonly solid: boolean;
  readonly workBefore: number;
}

const SIGNATURE = [0x52, 0x61, 0x72, 0x21, 0x1a, 0x07, 0x01, 0x00];
const INDEX_BYTES = 8 * 1024 * 1024;
const ENTRY_LIMIT = 32_768;
const CHUNK_BYTES = 64 * 1024;
const HEADER_BYTES = 2 * 1024 * 1024;
const DICTIONARY_BYTES = 32 * 1024 * 1024;
const DECODER_SIZE_LIMIT = 0x7fff_ffff;
const DECODER_NAME_LIMIT = 2047;
const nameDecoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });

const crcTable = Uint32Array.from({ length: 256 }, (_, value) => {
  for (let bit = 0; bit < 8; bit += 1) {
    value = (value >>> 1) ^ ((value & 1) ? 0xedb88320 : 0);
  }
  return value;
});

function crc32(bytes: Uint8Array): number {
  let crc = 0xffff_ffff;
  for (const byte of bytes) crc = (crc >>> 8) ^ crcTable[(crc ^ byte) & 0xff]!;
  return (crc ^ 0xffff_ffff) >>> 0;
}

function invalid(offset: number, reason: string): never {
  throw new Error(`RAR5 at byte ${offset}: ${reason}`);
}

/** Each cursor is limited to one header area or one extra record. */
class Cursor {
  private position = 0;

  constructor(private readonly bytes: Uint8Array, private readonly offset: number) {}

  get remaining(): number { return this.bytes.length - this.position; }

  fail(reason: string): never { return invalid(this.offset, reason); }

  take(length: number, field: string): Uint8Array {
    if (length > this.remaining) this.fail(`truncated ${field}`);
    const start = this.position;
    this.position += length;
    return this.bytes.subarray(start, this.position);
  }

  vint(field: string): number {
    let value = 0;
    let factor = 1;
    // The format allows ten bytes, but libarchive 3.8.5 reads at most eight.
    for (let i = 0; i < 8; i += 1) {
      if (this.remaining === 0) this.fail(`truncated ${field} vint`);
      const byte = this.bytes[this.position++]!;
      value += (byte & 0x7f) * factor;
      if (!Number.isSafeInteger(value)) this.fail(`unsafe ${field} value`);
      if (byte < 0x80) return value;
      factor *= 128;
    }
    return this.fail(`unsupported ${field} vint longer than 8 bytes`);
  }

  end(area: string): void {
    if (this.remaining !== 0) this.fail(`unexpected bytes in ${area}`);
  }

  extraRecord(): Cursor {
    return new Cursor(this.take(this.vint('extra record size'), 'extra record'), this.offset);
  }
}

function readMainExtra(extra: Cursor): void {
  if (extra.remaining === 0) return;
  // libarchive 3.8.5 processes one Locator record and ignores its offsets.
  const locator = extra.extraRecord();
  const type = locator.vint('main extra type');
  if (type !== 1) locator.fail(`unsupported main extra type ${type}`);
  const flags = locator.vint('locator flags');
  if (flags > 3) locator.fail('unsupported locator flags');
  if (flags & 1) locator.vint('quick open offset');
  if (flags & 2) locator.vint('recovery offset');
  locator.end('locator record');
  extra.end('main extra area (only one locator is supported)');
}

function readFileExtra(extra: Cursor): void {
  while (extra.remaining > 0) {
    const record = extra.extraRecord();
    const type = record.vint('file extra type');
    switch (type) {
      case 1:
        return record.fail('password-protected file or service data is unsupported');
      case 2:
        if (record.vint('hash type') !== 0) record.fail('unsupported file hash type');
        record.take(32, 'BLAKE2sp hash');
        record.end('hash record');
        break;
      case 3: {
        const flags = record.vint('time flags');
        if (flags > 0x1f) record.fail('unsupported time flags');
        const unix = (flags & 1) !== 0;
        const timeBytes = unix ? ((flags & 0x10) ? 8 : 4) : 8;
        for (const flag of [2, 4, 8]) {
          if (flags & flag) record.take(timeBytes, 'extra timestamp');
        }
        record.end('time record');
        break;
      }
      case 4:
        // libarchive appends a version suffix to the raw name.
        return record.fail('versioned file names are unsupported');
      case 5:
        return record.fail('file links and filesystem redirection are unsupported');
      case 6: {
        const flags = record.vint('owner flags');
        if (flags > 0x0f) record.fail('unsupported owner flags');
        for (const flag of [1, 2]) {
          if (flags & flag) {
            const before = record.remaining;
            const length = record.vint('owner name length');
            // libarchive accounts for a one-byte length in owner records.
            if (before - record.remaining !== 1) record.fail('unsupported owner name length encoding');
            record.take(length, 'owner name');
          }
        }
        if (flags & 4) record.vint('user ID');
        if (flags & 8) record.vint('group ID');
        record.end('owner record');
        break;
      }
      // libarchive skips service data and unknown extras by their record size.
    }
  }
}

function readFileFields(fields: Cursor, service: boolean, hasData: boolean, packedSize: number) {
  const flags = fields.vint('file flags');
  if (flags > 0x0f) fields.fail('unsupported file flags');
  if (flags & 8) fields.fail('unknown unpacked size is unsupported');
  const isDirectory = (flags & 1) !== 0;
  const size = fields.vint('unpacked size');
  if (isDirectory ? service || size !== 0 || packedSize !== 0 : !hasData) {
    fields.fail('invalid file or service data size');
  }
  const attributes = fields.vint('file attributes');
  if (attributes > 0xffff_ffff) fields.fail('unsupported file attributes');
  if (flags & 2) fields.take(4, 'modification time');
  if (flags & 4) fields.take(4, 'data CRC32');

  const compression = fields.vint('compression information');
  if ((compression & 0x3f) !== 0 || compression > 0x7fff) {
    fields.fail('unsupported RAR compression version or dictionary encoding');
  }
  const solid = (compression & 0x40) !== 0;
  const method = (compression >>> 7) & 7;
  if (method > 5) fields.fail(`unsupported compression method ${method}`);
  const stored = method === 0;
  const dictionary = 128 * 1024 * 2 ** (compression >>> 10);
  if (dictionary > DICTIONARY_BYTES) fields.fail('dictionary exceeds 32 MiB limit');
  if ((isDirectory && !stored) || ((service || isDirectory) && solid)) {
    fields.fail('invalid compression flags for directory or service header');
  }
  if (stored ? size !== packedSize : packedSize === 0) fields.fail('inconsistent packed and unpacked sizes');

  const host = fields.vint('host OS');
  if (host !== 0 && host !== 1) fields.fail(`unsupported host OS ${host}`);
  if (!service) {
    if (host === 0) {
      // FILE_ATTRIBUTE_DEVICE and FILE_ATTRIBUTE_REPARSE_POINT.
      if (attributes & 0x0440) fields.fail('Windows links and special files are unsupported');
      if (((attributes & 0x10) !== 0) !== isDirectory) fields.fail('inconsistent Windows directory attributes');
    } else if ((attributes & 0xf000) !== (isDirectory ? 0x4000 : 0x8000)) {
      fields.fail('Unix links, special files or inconsistent directory modes are unsupported');
    }
  }
  const nameLength = fields.vint('name length');
  if (nameLength === 0 || nameLength > DECODER_NAME_LIMIT) fields.fail('invalid or unsupported name length');
  const name = fields.take(nameLength, 'UTF-8 name');
  fields.end('file or service header');
  if (name.includes(0)) fields.fail('NUL in file or service name');
  let path: string;
  try {
    path = nameDecoder.decode(name);
  } catch {
    return fields.fail('invalid UTF-8 file or service name');
  }
  return { path, size, isDirectory, stored, solid, dictionary };
}

/** Walk the original RAR5 headers, seeking over packed data and service payloads. */
export async function readRar5Index(source: ByteSource, signal?: AbortSignal): Promise<readonly Rar5Record[]> {
  const checked = await checkedByteSource(source, signal);
  const size = await checked.size();
  let indexedBytes = 0;

  function checkRead(offset: number, length: number): void {
    if (length > size - offset) invalid(offset, 'truncated header or missing end of archive');
    if (length > INDEX_BYTES - indexedBytes) invalid(offset, '8 MiB index byte budget exceeded');
  }

  async function read(offset: number, length: number): Promise<Uint8Array> {
    checkRead(offset, length);
    indexedBytes += length;
    return checked.readRange(offset, length, signal);
  }

  const signature = await read(0, SIGNATURE.length);
  if (!SIGNATURE.every((value, i) => value === signature[i])) {
    invalid(0, 'invalid RAR5 signature (RAR4 and self-extracting archives are unsupported)');
  }
  const records: Rar5Record[] = [];
  let offset = SIGNATURE.length;
  let mainSeen = false;
  let archiveSolid = false;
  let workBefore = 0;
  let previousDictionary: number | undefined;
  let solidDictionary: number | undefined;
  let oversizedDecoderBlock: number | undefined;

  for (;;) {
    // Any valid header has at least two bytes after its size vint. Reading
    // CRC32 plus three bytes can therefore only touch header bytes.
    const prefix = await read(offset, 7);
    const expectedCrc = new DataView(prefix.buffer, prefix.byteOffset, 4).getUint32(0, true);
    let length = 0;
    let sizeBytes = 0;
    for (let i = 0; i < 3; i += 1) {
      const byte = prefix[4 + i]!;
      length += (byte & 0x7f) << (i * 7);
      if (byte < 0x80) {
        sizeBytes = i + 1;
        break;
      }
    }
    const crcLength = sizeBytes + length;
    if (sizeBytes === 0 || length < 2 || crcLength > HEADER_BYTES) invalid(offset, 'invalid header size');
    const unread = crcLength - 3;
    checkRead(offset + prefix.length, unread);
    const header = new Uint8Array(crcLength);
    header.set(prefix.subarray(4));
    for (let i = 0; i < unread; i += CHUNK_BYTES) {
      const chunk = await read(offset + prefix.length + i, Math.min(CHUNK_BYTES, unread - i));
      header.set(chunk, 3 + i);
    }
    if (crc32(header) !== expectedCrc) invalid(offset, 'header CRC32 mismatch');

    const block = new Cursor(header.subarray(sizeBytes), offset);
    const type = block.vint('header type');
    const flags = block.vint('header flags');
    if (flags > 0x7f) block.fail('unsupported header flags');
    if (flags & 0x18) block.fail('multi-volume and split blocks are unsupported');
    if (type === 4) block.fail('password-protected archive headers are unsupported');
    if (!mainSeen && type !== 1) block.fail('missing initial main header');

    const extraSize = (flags & 1) ? block.vint('extra area size') : 0;
    const packedSize = (flags & 2) ? block.vint('packed size') : 0;
    if (extraSize > block.remaining) block.fail('invalid extra area size');
    const fields = new Cursor(block.take(block.remaining - extraSize, 'header fields'), offset);
    const extra = new Cursor(block.take(extraSize, 'extra area'), offset);
    const dataOffset = offset + 4 + crcLength;
    if (packedSize > size - dataOffset) block.fail('packed data extends beyond the archive');

    switch (type) {
      case 1: {
        if (mainSeen || (flags & ~(1 | 4))) block.fail('invalid main header');
        const archiveFlags = fields.vint('archive flags');
        if (archiveFlags > 0x1f) fields.fail('unsupported archive flags');
        if (archiveFlags & 3) fields.fail('multi-volume archives are unsupported');
        fields.end('main header');
        readMainExtra(extra);
        archiveSolid = (archiveFlags & 4) !== 0;
        mainSeen = true;
        break;
      }
      case 2:
      case 3: {
        const service = type === 3;
        if (!service && records.length >= ENTRY_LIMIT) block.fail('32768-record index budget exceeded');
        readFileExtra(extra);
        const { dictionary, ...file } = readFileFields(fields, service, (flags & 2) !== 0, packedSize);
        // The WASM decoder uses signed 32-bit sizes internally. Large STORED
        // files can still be read directly if the worker never traverses them.
        if (packedSize > DECODER_SIZE_LIMIT || file.size > DECODER_SIZE_LIMIT) oversizedDecoderBlock ??= offset;
        const priorWork = workBefore;
        if (archiveSolid) workBefore = Math.min(ARCHIVE_DECODE_BYTES + 1, workBefore + file.size);
        if (service) break;
        if (!file.stored && oversizedDecoderBlock !== undefined) {
          invalid(oversizedDecoderBlock, 'member size exceeds the libarchive WASM decoder limit');
        }
        if (file.solid) {
          if (!archiveSolid || previousDictionary === undefined) block.fail('solid file has no preceding dictionary');
          if (dictionary !== previousDictionary || (solidDictionary !== undefined && dictionary !== solidDictionary)) {
            block.fail('unsupported solid dictionary size change');
          }
          solidDictionary = dictionary;
        }
        if (!file.stored) previousDictionary = dictionary;
        records.push({ ...file, ordinal: records.length, dataOffset, packedSize, workBefore: priorWork });
        break;
      }
      case 5: {
        if (flags & ~4) block.fail('invalid end of archive header');
        const endFlags = fields.vint('end of archive flags');
        if (endFlags & 1) fields.fail('multi-volume continuation is unsupported');
        if (endFlags !== 0) fields.fail('unsupported end of archive flags');
        fields.end('end of archive header');
        signal?.throwIfAborted();
        return records;
      }
      default:
        // The decoder cannot safely advance past an unknown block's body.
        block.fail(`unsupported header type ${type}`);
    }
    offset = dataOffset + packedSize;
  }
}
