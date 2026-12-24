import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import test from 'node:test';
import { openArchiveLink, parseArchiveLink } from '../packages/core/dist/archive-url.js';

const { ZipWriter, BlobWriter, TextReader } =
  createRequire(new URL('../packages/vfs/package.json', import.meta.url))('@zip.js/zip.js');
const url = 'https://downloads.example.org/data?ticket=fixture-only';
const pageSize = 512 * 1024;

async function endpoint(t) {
  const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false, level: 0 });
  await writer.add('Game/data.xp3', new TextReader('0123456789'.repeat(150_000)));
  const bytes = new Uint8Array(await (await writer.close()).arrayBuffer());
  const state = { tag: '"v1"', reads: [] };
  const realFetch = globalThis.fetch;
  t.after(() => { globalThis.fetch = realFetch; });
  globalThis.fetch = async (link, options) => {
    assert.equal(link, url);
    assert.equal(options.credentials, 'omit');
    assert.equal(options.referrerPolicy, 'no-referrer');
    const [, lo, hi] = /^bytes=(\d+)-(\d+)$/.exec(options.headers.get('Range'));
    const data = bytes.slice(Number(lo), Number(hi) + 1);
    assert(data.length > 0 && data.length < bytes.length);
    state.reads.push([Number(lo), data.byteLength]);
    return new Response(data, { status: 206, headers: {
      'Content-Range': `bytes ${lo}-${hi}/${bytes.length}`, ETag: state.tag,
    } });
  };
  return state;
}

test('a link retains the signed query but displays neither that query nor any fragment', () => {
  assert.deepEqual(parseArchiveLink(`  ${url}#fragment  `), { url, name: 'downloads.example.org', filename: undefined });
  assert.equal(parseArchiveLink('https://example.org/%E6%B8%B8%E6%88%8F.ZIP?x=1').name, '游戏');
  assert.equal(parseArchiveLink('https://example.org/folder%2Fgame.7z').filename, undefined);
  for (const value of ['file:///archive.zip', 'data:,example', '/relative', 'https://user@example.org/a.zip']) {
    assert.throws(() => parseArchiveLink(value), /HTTP/);
  }
});

test('ZIP STORED pages use exactly the requested bytes and reuse only the validated data offset', async t => {
  const state = await endpoint(t);
  const { reader, file } = await openArchiveLink({ url });
  t.after(() => Promise.all([reader.close(), file.close()]));
  assert.deepEqual(await file.list(), ['archive.zip']);
  await assert.rejects(file.readFile('archive.zip'), /范围/);
  const raw = await file.openRange('archive.zip');
  assert.deepEqual([...(await raw.readRange(0, 2))], [80, 75]);
  const path = 'Game/data.xp3';
  assert.equal(new TextDecoder().decode(await reader.readRange(path, 0, 4)), '0123');
  const [start] = state.reads.at(-1);
  state.reads.length = 0;
  const page = await reader.readRange(path, 101, pageSize);
  assert.equal(new TextDecoder().decode(page.slice(0, 7)), '1234567');
  assert.equal(page.byteLength, pageSize);
  assert.deepEqual(state.reads, [[start + 101, pageSize]]);
  state.reads.length = 0;
  const larger = await reader.readRange(path, 103, pageSize + 3);
  assert.equal(new TextDecoder().decode(larger.slice(-3)), '123');
  assert.deepEqual(state.reads, [[start + 103, pageSize], [start + 103 + pageSize, 3]]);
  await file.close();
  await assert.rejects(raw.readRange(0, 1), { name: 'AbortError' });
});

test('same-size remote updates invalidate both an open archive and a saved link', async t => {
  const state = await endpoint(t);
  const { reader, file, remoteArchive } = await openArchiveLink({ url });
  t.after(() => Promise.all([reader.close(), file.close()]));
  await reader.readRange('Game/data.xp3', 0, 2);
  state.tag = '"v2"';
  await assert.rejects(reader.readRange('Game/data.xp3', 1000, 2), /已变化/);
  const count = state.reads.length;
  await assert.rejects(file.readRange('archive.zip', 0, 1), /已变化/);
  assert.equal(state.reads.length, count);
  await assert.rejects(openArchiveLink(remoteArchive), /已变化/);
  assert.equal(state.reads.length, count + 1);
});
