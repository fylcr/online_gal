import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';
import { createRequire } from 'node:module';
import test from 'node:test';
import { inspect } from 'node:util';
import { blobByteSource } from '../packages/vfs/dist/archives/byte-source.js';
import { ZipArchiveReader, openArchive } from '../packages/vfs/dist/archives/index.js';

const { BlobWriter, SplitDataWriter, Uint8ArrayReader, ZipWriter, ERR_INVALID_AUTHENTICATION_CODE, ERR_INVALID_CRC32 } =
  createRequire(new URL('../packages/vfs/package.json', import.meta.url))('@zip.js/zip.js');

for (const zip64 of [false, true]) {
  test(`split ${zip64 ? 'Zip64 AES' : 'ZIP ZipCrypto'}: bounded password probe, STORED seek and DEFLATE stream`, async t => {
    const writers = [];
    async function* disks() {
      while (true) {
        const disk = new BlobWriter();
        writers.push(disk);
        yield disk;
      }
    }
    const writer = new ZipWriter(new SplitDataWriter(disks(), 128 * 1024), { useWebWorkers: false, zip64 });
    const stored = new Uint8Array(randomBytes(222222));
    const secret = new Uint8Array(randomBytes(640 * 1024));
    const password = 'test-only-' + Number(zip64);
    await writer.add('first', new Uint8ArrayReader(new Uint8Array(160000)), { level: 0 });
    const entry = await writer.add('stored', new Uint8ArrayReader(stored), { level: 0 });
    assert.equal(entry.diskNumberStart, 1);
    await writer.add('secret', new Uint8ArrayReader(secret), { level: 6, password, zipCrypto: !zip64 });
    // Force the end record onto a separate, short .zip disk after the directory.
    await writer.close(new Uint8Array(16 * 1024));
    const parts = await Promise.all(writers.map(disk => disk.getData()));
    assert.ok(parts.at(-1).size < 17 * 1024);
    const diskSizes = parts.map(part => part.size);
    const joined = blobByteSource(new Blob(parts));
    const reads = [];
    const source = {
      size: joined.size,
      readRange(offset, length, signal) {
        reads.push(length);
        return joined.readRange(offset, length, signal);
      },
    };
    assert.ok(await ZipArchiveReader.probe(source));
    const options = { diskSizes, validatePassword: true };
    reads.length = 0;
    await assert.rejects(ZipArchiveReader.open('game.zip', source, options), /password/);
    const indexBytes = reads.reduce((sum, length) => sum + length, 0);
    assert.ok(indexBytes < 84 * 1024); // 64 KiB tail, directory and 16 KiB comment
    reads.length = 0;
    const zip = await ZipArchiveReader.open('game.zip', source, { ...options, password });
    t.after(() => zip.close());
    assert.ok(!inspect(zip).includes(password));
    assert.ok(reads.reduce((sum, length) => sum + length, 0) < indexBytes + 1024);

    reads.length = 0;
    // The member starts on .z02 and this slice crosses into .z03.
    assert.deepEqual(await zip.readRange('stored', 98000, 16000), stored.slice(98000, 114000));
    assert.ok(reads.reduce((sum, length) => sum + length, 0) < 17000);
    reads.length = 0;
    assert.deepEqual(await zip.readRange('stored', 170000, 8), stored.slice(170000, 170008));
    assert.deepEqual(reads, [8]);

    const stream = zip.openStream('secret').getReader();
    let at = 0;
    for (;;) {
      const { done, value } = await stream.read();
      if (done) break;
      assert.ok(value.length < secret.length);
      assert.deepEqual(value, secret.subarray(at, at + value.length));
      at += value.length;
    }
    assert.equal(at, secret.length);
    assert.deepEqual(await zip.readRange('secret', 65000, 17000), secret.slice(65000, 82000));
    assert.ok(reads.every(length => length <= 64 * 1024));
    await assert.rejects(ZipArchiveReader.open('game.zip', source, { diskSizes: diskSizes.slice(1) }), /disk sizes/);
    await assert.rejects(ZipArchiveReader.open('game.zip', source, { diskSizes: [0, ...diskSizes] }), /disk size/);
    await assert.rejects(ZipArchiveReader.open('game.zip', source, {
      zipDisks: parts.map(blobByteSource), validatePassword: true,
    }), /请输入密码/);
  });
}

test('joined raw ZIP: wrong password is private and validation is opt-in', async t => {
  // Fixed zip.js AES fixture (code.txt) so the negative check is deterministic.
  const bytes = Buffer.from('UEsDBDMAAQBjADCQmF0AAAAAIAAAAAQAAAAIAAsAY29kZS50eHQBmQcAAgBBRQMAAKsM7XQdyCp42bcNfzI7TzxoG/mE' +
    'UipDRigck4rvuxW2UEsBAgADMwABAGMAMJCYXQAAAAAgAAAABAAAAAgACwAAAAAAAAAAAKSBAAAAAGNvZGUudHh0AZkHAAIAQUUDAABQSwUGAAAAAAEAAQBBAAAAUQAAAAAA', 'base64');
  const source = blobByteSource(new Blob([bytes.subarray(0, 64), bytes.subarray(64)]));
  const wrong = 'not-the-fixture-password';
  await assert.rejects(ZipArchiveReader.open('game.zip', source, { validatePassword: true }), /requires a password/);
  await assert.rejects(ZipArchiveReader.open('game.zip', source, { validatePassword: true, password: wrong }), error => {
    assert.match(error.message, /incorrect ZIP password/);
    assert.ok(!inspect(error).includes(wrong));
    return true;
  });
  for (const options of [{}, { password: wrong, validatePassword: false }]) {
    const zip = await ZipArchiveReader.open('game.zip', source, options);
    t.after(() => zip.close());
    assert.equal(zip.size('code.txt'), 4);
    await assert.rejects(zip.readFile('code.txt'), options.password ? /incorrect ZIP password/ : /requires a password/);
  }
});

test('encrypted ranges charge the entire declared decode before reading even a small prefix', async t => {
  const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false });
  await writer.add('startup.tjs', new Uint8ArrayReader(new Uint8Array(64)), { password: 'test-only' });
  const bytes = new Uint8Array(await (await writer.close()).arrayBuffer());
  // Declare a large uncompressed size in the central directory without allocating the payload.
  const view = new DataView(bytes.buffer);
  const central = view.getUint32(bytes.length - 22 + 16, true);
  view.setUint32(central + 24, 512 * 1024 * 1024 + 1, true);
  const zip = await ZipArchiveReader.open('game.zip', blobByteSource(new Blob([bytes])));
  t.after(() => zip.close());
  await assert.rejects(zip.readRange('startup.tjs', 0, 4), /ZIP decode work budget/);
});

test('STORED bulk reads preserve order, limit concurrency and drain failed ranges before unlocking', async t => {
  const page = 512 * 1024;
  const data = new Uint8Array(randomBytes(18 * page));
  const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false });
  await writer.add('pack.xp3', new Uint8ArrayReader(data), { level: 0 });
  const source = blobByteSource(await writer.close());
  for (const value of [0, -1, 1.5, 17, NaN, Infinity]) {
    await assert.rejects(ZipArchiveReader.open('game.zip', source, { maxParallelReads: value }), /maxParallelReads/);
  }

  for (const options of [{}, { maxParallelReads: 3 }, { maxParallelReads: 1 }]) {
    const limit = options.maxParallelReads ?? 16;
    await t.test(`peak ${limit}`, async t => {
      let phase = 'open', active = 0, peak = 0, aborted = 0;
      const requests = [];
      const failure = new Error('failed range');
      const zip = await openArchive('game.zip', {
        size: source.size,
        async readRange(offset, length, signal) {
          if (phase === 'open') return source.readRange(offset, length, signal);
          const i = requests.push([offset, length]);
          if (phase === 'fail' && length === 1) assert.equal(active, 0, 'next read ran before cancellation drained');
          peak = Math.max(peak, ++active);
          try {
            if (phase === 'fail' && length > 1) {
              if (i === Math.min(2, limit)) {
                await Promise.resolve(); // let all workers start before one fails
                throw failure;
              }
              await new Promise(resolve => signal.addEventListener('abort', resolve, { once: true }));
              await new Promise(resolve => setImmediate(resolve));
              aborted++;
              signal.throwIfAborted();
            }
            if (i === 1) await new Promise(resolve => setImmediate(resolve));
            return await source.readRange(offset, length, signal);
          } finally {
            active--;
          }
        },
      }, options);
      t.after(() => zip.close());
      await zip.readRange('pack.xp3', 0, 1); // validate the local header once
      phase = 'read';
      assert.deepEqual(await zip.readRange('pack.xp3', 19, 17 * page + 7), data.subarray(19, 19 + 17 * page + 7));
      assert.equal(peak, limit);
      const first = requests[0][0];
      assert.deepEqual(requests, Array.from({ length: 18 }, (_, i) => [first + i * page, i === 17 ? 7 : page]));
      requests.length = 0;
      peak = 0;
      phase = 'fail';
      const failed = zip.readRange('pack.xp3', 19, 17 * page);
      const next = zip.readRange('pack.xp3', 20, 1);
      await assert.rejects(failed, error => error === failure);
      assert.equal(aborted, limit - 1);
      assert.deepEqual(await next, data.slice(20, 21));
      assert.equal(requests.length, limit + 1);
      assert.equal(peak, limit);
      assert.equal(active, 0);
    });
  }
});

test('unencrypted DEFLATE ranges still stop early with validation enabled', async t => {
  const payload = new Uint8Array(randomBytes(1024 * 1024));
  const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false });
  await writer.add('plain', new Uint8ArrayReader(payload), { level: 6 });
  const source = blobByteSource(await writer.close());
  let fetched = 0;
  const zip = await ZipArchiveReader.open('game.zip', {
    size: source.size,
    readRange(offset, length, signal) {
      fetched += length;
      return source.readRange(offset, length, signal);
    },
  }, { validatePassword: true });
  t.after(() => zip.close());
  fetched = 0;
  assert.deepEqual(await zip.readRange('plain', 65530, 32), payload.slice(65530, 65562));
  assert.ok(fetched < payload.length);
});

for (const zipCrypto of [false, true]) {
  test(`encrypted STORED range waits for ${zipCrypto ? 'CRC' : 'AES authentication'} at EOF`, async t => {
    const password = 'test-only';
    const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false });
    const entry = await writer.add('startup.tjs', new Uint8ArrayReader(new Uint8Array(512 * 1024)), {
      level: 0, password, zipCrypto,
    });
    const bytes = new Uint8Array(await (await writer.close()).arrayBuffer());
    const header = new DataView(bytes.buffer);
    const dataOffset = 30 + header.getUint16(26, true) + header.getUint16(28, true);
    // Damage only the last byte, well beyond the requested prefix and any read-ahead.
    bytes[dataOffset + entry.compressedSize - 1] ^= 1;
    const source = blobByteSource(new Blob([bytes]));
    const zip = await ZipArchiveReader.open('game.zip', source, { password, validatePassword: true });
    t.after(() => zip.close());
    const message = zipCrypto ? ERR_INVALID_CRC32 : ERR_INVALID_AUTHENTICATION_CODE;
    await assert.rejects(zip.readRange('startup.tjs', 2, 4), { message });
    await assert.rejects(zip.readFile('startup.tjs'), { message });
  });
}
