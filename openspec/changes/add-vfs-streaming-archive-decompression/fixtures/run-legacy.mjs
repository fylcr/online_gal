import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { openBlobArchive } from '../../../../packages/vfs/dist/archives/index.js';

const path = 'game.txt';
const bytes = Buffer.from('synthetic visual novel fixture\n', 'utf8');
const join = (...parts) => Buffer.concat(parts);
const text = (value) => Buffer.from(value);
const u32 = (value, endian = 'BE') => {
  const result = Buffer.alloc(4);
  result[`writeUInt32${endian}`](value);
  return result;
};
const u64 = (value) => {
  const result = Buffer.alloc(8);
  result.writeBigUInt64LE(BigInt(value));
  return result;
};

function nsArchive(format) {
  if (format === 'ns2') {
    const record = join(text(`"${path}\0`), u32(bytes.length));
    return join(u32(record.length), record, bytes);
  }
  const name = text(`${path}\0`);
  const lengths = join(u32(0), u32(bytes.length));
  const record = format === 'nsa' ? join(name, Buffer.of(0), lengths, u32(bytes.length)) : join(name, lengths);
  return join(Buffer.of(0, 1), u32(6 + record.length), record, bytes);
}

function asarArchive() {
  const index = text(JSON.stringify({ files: { [path]: { size: bytes.length, offset: '0' } } }));
  const padding = Buffer.alloc((4 - index.length % 4) % 4);
  const payloadSize = 4 + index.length + padding.length;
  return join(u32(4, 'LE'), u32(payloadSize + 4, 'LE'), u32(payloadSize, 'LE'), u32(index.length, 'LE'), index, padding, bytes);
}

function xp3Archive() {
  const signature = Buffer.from('5850330d0a200a1a8b6701', 'hex');
  const start = signature.length + 8;
  const varint = (value) => {
    assert(value >= 0 && value < 64);
    return Buffer.of(value * 4);
  };
  const info = join(varint(0), varint(path.length), Buffer.from(path, 'utf16le'), u64(bytes.length));
  const segment = join(varint(0), varint(start), varint(bytes.length), varint(bytes.length));
  const body = join(text('info'), varint(info.length), info,
    text('segm'), varint(segment.length + 1), varint(1), segment);
  return join(signature, u64(start + bytes.length), bytes, text('File'), u64(body.length), body);
}

for (const [format, payload] of [
  ['xp3', xp3Archive()], ['nsa', nsArchive('nsa')], ['ns2', nsArchive('ns2')],
  ['sar', nsArchive('sar')], ['asar', asarArchive()],
]) {
  const prefix = Buffer.alloc(53);
  const archive = await openBlobArchive(new Blob([prefix, payload]).slice(prefix.length), `fixture.${format}`);
  try {
    assert.equal(archive.format, format);
    assert.deepEqual(archive.list(), [path]);
    assert.deepEqual(Buffer.from(await archive.readFile(path)), bytes);
    assert.deepEqual(Buffer.from(await archive.readRange(path, 3, 9)), bytes.subarray(3, 12));
    console.log(format, createHash('sha256').update(bytes).digest('hex'));
  } finally {
    await archive.close();
  }
}
