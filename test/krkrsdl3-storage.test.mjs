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
  assert.equal(await mount.request(module, './data.xp3', 0, -1, 0), archiveSize);
  assert.equal(await mount.request(module, './data.xp3', archiveSize - 3, 12, 0), 3);
  assert.equal(await mount.request(module, './data.xp3', archiveSize - 2, 2, 3), 2);
  assert.deepEqual(module.HEAPU8.slice(0, 6), new Uint8Array([0xab, 0xab, 0xab, 0xab, 0xab, 0]));
  assert.deepEqual(requests.map(([url]) => url), ['http://localhost/game.xp3', 'http://localhost/game.xp3']);
  assert.equal(mount.stats.bytes, 17);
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
