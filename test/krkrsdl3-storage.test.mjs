import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { runInNewContext } from 'node:vm';

const source = readFileSync(new URL('../ports/krkr/krkrsdl3/storage.js', import.meta.url), 'utf8');
const createStorage = runInNewContext(`${source}\ncreateKrkrStorage`, { URL, console });
const archiveSize = 2 ** 31 + 17;

function storage(browser) {
  return createStorage(new URLSearchParams({ xp3: '/game.xp3' }), {
    location: { href: 'http://localhost/index.html' },
    ...browser,
  });
}

test('KRKRSDL3 streams XP3 offsets past 2 GiB and reuses cached pages', async () => {
  const requests = [];
  const mount = storage({
    async fetch(url, options) {
      requests.push([url, options]);
      if (options.method === 'HEAD') {
        return new Response(null, { headers: { 'Content-Length': String(archiveSize) } });
      }
      assert.equal(options.headers.Range, `bytes=${2 ** 31}-${archiveSize - 1}`);
      return new Response(new Uint8Array(17).fill(0xab), {
        status: 206,
        headers: { 'Content-Range': `bytes ${2 ** 31}-${archiveSize - 1}/${archiveSize}` },
      });
    },
  });
  const module = { HEAPU8: new Uint8Array(32) };
  assert.equal(await mount.request(module, './patch.xp3', 0, -1, 0), -1);
  assert.equal(await mount.request(module, './data.xp3', 0, -1, 0), archiveSize);
  assert.equal(await mount.request(module, './data.xp3', archiveSize - 3, 12, 0), 3);
  assert.equal(await mount.request(module, './data.xp3', archiveSize - 2, 2, 3), 2);
  assert.deepEqual(module.HEAPU8.slice(0, 6), new Uint8Array([0xab, 0xab, 0xab, 0xab, 0xab, 0]));
  assert.deepEqual(requests.map(([url]) => url), ['http://localhost/game.xp3', 'http://localhost/game.xp3']);
  assert.equal(mount.stats.bytes, 17);
});

test('hosted XP3 reads sibling packs and loose scripts only inside the mounted game', async () => {
  const files = new Map([
    ['games/main.xp3', 1], ['games/patch.xp3', 2], ['games/system/patch.tjs', 3],
  ]);
  const stats = [], reads = [];
  const mount = createStorage(new URLSearchParams({ xp3: 'games/main.xp3' }), {
    frameElement: {
      __onlineGalKrkrGameSource: {},
      __onlineGalVfsSource: {
        async stat(key) {
          stats.push(key);
          return files.has(key) ? { size: 1 } : null;
        },
        async readRange(key, offset, length) {
          reads.push([key, offset, length]);
          return Uint8Array.of(files.get(key));
        },
      },
    },
    fetch() { assert.fail('hosted keys must not fall through to HTTP'); },
  });
  const module = { HEAPU8: new Uint8Array(3) };
  for (const [i, name] of ['data.xp3', 'patch.xp3', 'system/patch.tjs'].entries()) {
    assert.equal(await mount.request(module, './' + name, 0, -1, 0), 1);
    assert.equal(await mount.request(module, './' + name, 0, 1, i), 1);
  }
  assert.deepEqual([...module.HEAPU8], [1, 2, 3]);
  assert.equal(await mount.request(module, './missing.xp3', 0, -1, 0), -1);
  for (const path of ['../other', '/absolute', './', './/other', './a/../b', './..\\other',
    './%2e%2e/other', './a//b', './a/./b', './https://example.org/', './a?b', './a#b', './a\0b']) {
    assert.equal(await mount.request(module, path, 0, -1, 0), -1, path);
  }
  assert.deepEqual(stats, [...files.keys(), 'games/missing.xp3']);
  assert.deepEqual(reads, Array.from(files.keys(), key => [key, 0, 1]));
});

test('KRKR batches at most four pages and retains hot pages across a large unaligned read', async () => {
  const page = 512 * 1024;
  const requests = [];
  const size = 40 * page + 7;
  const module = { HEAPU8: new Uint8Array(size + 16).fill(0xff) };
  const mount = storage({
    frameElement: {
      __onlineGalVfsSource: {
        async stat() { return { size }; },
        async readRange(key, offset, length) {
          requests.push([offset, length]);
          const data = new Uint8Array(length);
          for (let i = 0; i < length; i += page) data.fill((offset + i) / page, i, i + page);
          return data;
        },
      },
    },
  });
  const read = (offset, length, ptr = 0) => mount.request(module, './data.xp3', offset, length, ptr);
  assert.equal(await read(2 * page + 4, 5), 5);
  assert.equal(await read(19, size, 8), size - 19);
  assert.equal(module.HEAPU8[7], 0xff);
  for (let i = 1; i <= 40; i++) {
    const at = 8 + i * page - 19;
    assert.equal(module.HEAPU8[at - 1], i - 1);
    assert.equal(module.HEAPU8[at], i);
  }
  assert.equal(module.HEAPU8[8 + size - 19], 0xff);
  assert.deepEqual(requests.slice(0, 3), [[2 * page, page], [0, 2 * page], [3 * page, 4 * page]]);
  assert.deepEqual(requests.at(-1), [40 * page, 7]);
  assert.ok(requests.every(([, length]) => length <= 4 * page));
  assert.equal(await read(2 * page, 1), 1);
  assert.equal(mount.stats.bytes, size);
});

test('KRKRSDL3 resolves a hosted XP3 with the frame byte source', async () => {
  const module = { HEAPU8: new Uint8Array(4) };
  let usedHttp = false;
  const mount = storage({
    fetch() { usedHttp = true; },
    frameElement: {
      __onlineGalVfsSource: {
        async stat(key) {
          assert.equal(key, '/game.xp3');
          return { size: 4 };
        },
        async readRange(key, offset, length) {
          assert.deepEqual([key, offset, length], ['/game.xp3', 0, 4]);
          return new Uint8Array([1, 2, 3, 4]);
        },
      },
    },
  });
  assert.equal(await mount.request(module, './absent.xp3', 0, -1, 0), -1);
  assert.equal(await mount.request(module, './data.xp3', 0, 4, 0), 4);
  assert.deepEqual(module.HEAPU8, new Uint8Array([1, 2, 3, 4]));
  assert.equal(usedHttp, false);
});
