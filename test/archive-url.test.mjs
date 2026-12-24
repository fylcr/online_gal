import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import test from 'node:test';
import { openArchiveLink, parseArchiveLink } from '../packages/core/dist/archive-url.js';
import { openHttpByteSource } from '../packages/vfs/dist/archives/byte-source.js';

const { ZipWriter, BlobWriter, TextReader } =
  createRequire(new URL('../packages/vfs/package.json', import.meta.url))('@zip.js/zip.js');
const url = 'https://downloads.example.org/data?ticket=fixture-only';
const pageSize = 512 * 1024;

async function endpoint(t) {
  const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false, level: 0 });
  await writer.add('Game/data.xp3', new TextReader('0123456789'.repeat(150_000)));
  const bytes = new Uint8Array(await (await writer.close()).arrayBuffer());
  const state = { tag: '"v1"', reads: [], size: bytes.byteLength, hideContentRange: false, headRequests: 0 };
  const realFetch = globalThis.fetch;
  t.after(() => { globalThis.fetch = realFetch; });
  globalThis.fetch = async (link, options) => {
    assert.equal(link, url);
    assert.equal(options.credentials, 'omit');
    assert.equal(options.referrerPolicy, 'no-referrer');
    assert.equal(options.cache, 'no-store');
    if (options.method === 'HEAD') {
      assert.equal(options.headers.has('Range'), false);
      state.headRequests++;
      return new Response(null, { status: 200, headers: {
        'Content-Length': String(state.size), ETag: state.tag,
      } });
    }
    const [, lo, hi] = /^bytes=(\d+)-(\d+)$/.exec(options.headers.get('Range'));
    const data = bytes.slice(Number(lo), Number(hi) + 1);
    assert(data.length > 0 && data.length < bytes.length);
    state.reads.push([Number(lo), data.byteLength]);
    const responseHeaders = { 'Content-Length': String(data.byteLength), ETag: state.tag };
    if (!state.hideContentRange) responseHeaders['Content-Range'] = `bytes ${lo}-${hi}/${bytes.length}`;
    const response = new Response(data, { status: 206, headers: responseHeaders });
    if (state.hideContentRange) Object.defineProperty(response, 'type', { value: 'cors' });
    return response;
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
  assert.equal(state.headRequests, 0);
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

test('CORS-hidden Content-Range uses HEAD size and still reads exact byte ranges', async t => {
  const state = await endpoint(t);
  state.hideContentRange = true;
  const { reader, file } = await openArchiveLink({ url });
  t.after(() => Promise.all([reader.close(), file.close()]));
  assert.equal(state.headRequests, 1);
  assert.equal(state.reads.filter(([offset, length]) => offset === 0 && length === 1).length, 1);
  assert.deepEqual(await file.list(), ['archive.zip']);
  const path = 'Game/data.xp3';
  assert.equal(new TextDecoder().decode(await reader.readRange(path, 0, 4)), '0123');
  const start = state.reads.at(-1)[0];
  state.reads.length = 0;
  const page = await reader.readRange(path, 101, pageSize);
  assert.equal(new TextDecoder().decode(page.slice(0, 7)), '1234567');
  assert.deepEqual(state.reads, [[start + 101, pageSize]]);
  assert.equal(state.headRequests, 1);
  state.tag = '"v2"';
  await assert.rejects(file.readRange('archive.zip', 100, 4), /已变化/);
});

function mockRanges(t, ...responses) {
  const calls = [];
  const realFetch = globalThis.fetch;
  t.after(() => { globalThis.fetch = realFetch; });
  globalThis.fetch = async (link, options) => {
    assert.equal(link, url);
    assert.equal(options.credentials, 'omit');
    assert.equal(options.referrerPolicy, 'no-referrer');
    calls.push([options.method, options.headers.get('Range'), options.cache]);
    const next = responses.shift();
    assert(next, 'unexpected network request');
    return next;
  };
  return calls;
}

function partial(data, headers = {}) {
  const response = new Response(Uint8Array.from(data), { status: 206, headers: { 'Content-Length': String(data.length), ...headers } });
  return Object.defineProperty(response, 'type', { value: 'cors' });
}

test('an ignored probe is cancelled before retrying the same signed URL and range once', async t => {
  let cancelled = 0;
  const whole = () => new Response(new ReadableStream({ cancel() { cancelled++; } }), { status: 200 });
  const calls = mockRanges(t, whole(), partial([80], { 'Content-Range': 'bytes 0-0/10' }), whole(), whole());
  const source = await openHttpByteSource(url, { anonymous: true });
  assert.equal(cancelled, 1);
  assert.equal(await source.size(), 10);
  await assert.rejects(source.readRange(4, 3), /range rejected \(200\)/);
  assert.equal(cancelled, 3);
  assert.deepEqual(calls, [
    ['GET', 'bytes=0-0', 'no-store'], ['GET', 'bytes=0-0', 'default'],
    ['GET', 'bytes=4-6', 'no-store'], ['GET', 'bytes=4-6', 'default'],
  ]);
});

test('abort during full response cancellation prevents a retry', async t => {
  const controller = new AbortController();
  const calls = mockRanges(t, new Response(new ReadableStream({ cancel() { controller.abort(); } })));
  await assert.rejects(openHttpByteSource(url, { anonymous: true, signal: controller.signal }), { name: 'AbortError' });
  assert.equal(calls.length, 1);
});

test('HEAD fallback rejects missing size, wrong EOF, wrong declared length and short bodies', async t => {
  const head = () => new Response(null, { headers: { 'Content-Length': '100' } });
  const calls = mockRanges(t, partial([1]), new Response(null), partial([1]), head(), partial([1, 2]),
    partial([1]), head(), partial([1]), partial([1], { 'Content-Length': '3' }), partial([1], { 'Content-Length': '2' }));
  const open = () => openHttpByteSource(url, { anonymous: true });
  await assert.rejects(open(), /HEAD Content-Length/);
  await assert.rejects(open(), /range rejected/);
  assert.deepEqual(calls.at(-1), ['GET', 'bytes=99-100', 'no-store']);
  const source = await open();
  await assert.rejects(source.readRange(10, 2), /range rejected/);
  await assert.rejects(source.readRange(10, 2), /returned 1 bytes, expected 2/);
});

test('malformed or disappearing visible ranges cannot trigger the CORS fallback', async t => {
  const calls = mockRanges(t, partial([1], { 'Content-Range': 'invalid' }),
    partial([1], { 'Content-Range': 'bytes 0-0/30' }), partial([2]));
  await assert.rejects(openHttpByteSource(url, { anonymous: true }), /range rejected/);
  const source = await openHttpByteSource(url, { anonymous: true });
  await assert.rejects(source.readRange(10, 1), /range rejected/);
  assert.equal(calls.some(([method]) => method === 'HEAD'), false);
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
