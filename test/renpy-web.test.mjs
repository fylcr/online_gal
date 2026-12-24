import assert from 'node:assert/strict';
import test from 'node:test';
import { DefaultProbeContext } from '../packages/engine-api/dist/registry.js';
import { GameLibrary } from '../packages/core/dist/library.js';
import { launchSession } from '../packages/core/dist/session.js';
import { FileListSource, FileSystemDirectorySource } from '../packages/vfs/dist/index.js';
import { runInNewContext } from 'node:vm';
import { deflateRawSync } from 'node:zlib';
import { renpyWebProvider } from '../packages/engine/core/web-html5/dist/index.js';
import { mountSource, prepareRenpy, renpyAssets } from '../packages/engine/core/web-html5/dist/renpy.js';
import { prepareBytecode, validBytecode } from '../packages/engine/core/web-html5/dist/renpy-cache.js';

function source(entries) {
  return new FileListSource('renpy-fixture', entries.map(([path, data]) => ({
    path,
    file: new Blob([data]),
  })));
}

test('Ren\'Py Web provider requires its Web export loader and game archive', async () => {
  const complete = source([
    ['index.html', '<script>window.gameZipURL = "game.zip";</script>'],
    ['renpy-pre.js', '// Ren\'Py preloader'],
    ['renpy.js', '// Ren\'Py runtime'],
    ['renpy.data', 'engine data'],
    ['renpy.wasm', new Uint8Array([0, 97, 115, 109])],
    ['game.zip', new Uint8Array([1, 2, 3])],
  ]);
  const match = await renpyWebProvider.probe(new DefaultProbeContext(complete));
  assert.equal(match?.runtimeId, 'renpy');
  assert.equal(match?.availability, 'runnable');
  assert.equal(match?.score, 98);
  assert(match?.evidence.some(({ path }) => path === 'game.zip'));

  const incomplete = source([
    ['index.html', '<h1>Ren\'Py</h1>'],
    ['renpy.js', '// runtime without gameZipURL or game.zip'],
  ]);
  assert.equal(await renpyWebProvider.probe(new DefaultProbeContext(incomplete)), null);
});

test('Ren\'Py desktop folders missing the Python launcher are unavailable', async () => {
  const desktop = source([
    ['totsulover.exe', new Uint8Array([0])],
    ['game/scripts.rpa', new Uint8Array([1])],
    ['renpy/loader.py', 'desktop runtime'],
  ]);
  const match = await renpyWebProvider.probe(new DefaultProbeContext(desktop));
  assert.equal(match?.runtimeId, 'renpy');
  assert.equal(match?.availability, 'unavailable');
  assert.equal(match?.score, 92);
});

test('unavailable desktop Ren\'Py records cannot start a runtime session', async () => {
  for (const config of [{}, { forcedRuntimeId: 'renpy' }]) {
    await assert.rejects(launchSession({
      record: { config, detection: { runtimeId: 'renpy', availability: 'unavailable' } },
    }), /detected Ren'Py runtime is unavailable for this game/);
  }
});

test("Ren'Py desktop detection and preparation take file references, not RPA bytes", async t => {
  const desktop = source([
    ['sample.exe', 'native'], ['sample.py', 'launcher'], ['renpy/bootstrap.py', ''],
    ['renpy/__init__.py', ''], ['renpy/common/main.rpy', ''], ['lib/windows/native.dll', ''],
    ['game/audio.rpa', 'audio'], ['game/scripts.rpa', 'scripts'],
    ['game/cache/bytecode-312.rpyb', 'cache'], ['game/cache/unrelated.bin', 'ignored'], ['game/saves/auto.save', 'private'],
  ]);
  desktop.readFile = desktop.readRange = () => assert.fail('unexpected payload read');
  const probe = await renpyWebProvider.probe(new DefaultProbeContext(desktop));
  assert.equal(probe?.startup, 'renpy-desktop');
  assert.equal(probe?.availability, 'runnable');
  await assert.rejects(prepareRenpy(desktop), /Alpha Web engine/);
  const requested = [];
  t.mock.method(globalThis, 'fetch', async url => {
    requested.push(url.pathname);
    if (url.pathname.endsWith('.deflate')) return new Response(deflateRawSync(Buffer.from(url.pathname)));
    return new Response('<html><body><script src="original.js"></script></body></html>');
  });
  const { html, payload } = await prepareRenpy(desktop, 'https://example.org/engines/renpy/', 'fixture-game');
  assert.deepEqual(requested.sort(), ['index.html', 'renpy-pre.js', 'renpy.data.deflate', 'renpy.js', 'renpy.wasm.deflate']
    .map(k => '/engines/renpy/' + k).sort());
  for (const name of ['renpy.data', 'renpy.wasm']) {
    assert.equal(await payload.assets.get(name).text(), '/engines/renpy/' + name + '.deflate');
  }
  assert.doesNotMatch(html, /original\.js/);
  assert.equal(payload.desktop, true);
  assert.equal(payload.cacheId.length, 64);
  assert.equal(new TextDecoder().decode(payload.bytecode), 'cache');
  assert.equal(payload.files.has('game/cache/bytecode-312.rpyb'), false);
  assert.equal(payload.files.has('game/cache/unrelated.bin'), false);
  assert.equal(payload.files.get('main.py'), await desktop.getBlob('sample.py'));
  assert.equal(payload.files.get('game/audio.rpa'), await desktop.getBlob('game/audio.rpa'));
  assert.deepEqual([...payload.files.keys()].sort(), [
    'game/audio.rpa', 'game/scripts.rpa', 'main.py', 'renpy/__init__.py', 'renpy/bootstrap.py',
    'renpy/common/_transparent_tile.png', 'renpy/common/main.rpy',
  ]);
});

test('desktop engine unpack avoids Blob conversion on transformed responses and identifies truncated input', async t => {
  const desktop = source([['test.exe', ''], ['test.py', ''], ['game/scripts.rpa', ''], ['renpy/bootstrap.py', '']]);
  let corrupt = false;
  const binary = Buffer.alloc(1024 * 1024, 0x61);
  const deflated = deflateRawSync(binary);
  t.mock.method(globalThis, 'fetch', async url => {
    if (!url.pathname.endsWith('.deflate')) return new Response('engine');
    return new Response(corrupt && url.pathname.endsWith('data.deflate') ? deflated.subarray(0, -4) : deflated);
  });
  const blob = Response.prototype.blob;
  t.mock.method(Response.prototype, 'blob', function () {
    if (this.headers.get('content-type') === null) throw new TypeError('Failed to fetch');
    return blob.call(this);
  });
  const prepare = () => prepareRenpy(desktop, 'https://example.org/engines/renpy/');
  const { payload } = await prepare();
  for (const name of ['renpy.data', 'renpy.wasm']) {
    assert.deepEqual(Buffer.from(await payload.assets.get(name).arrayBuffer()), binary);
  }
  corrupt = true;
  await assert.rejects(prepare(), /failed to unpack renpy\.data\.deflate/);
});

test('local movie URLs use only the resolved archive range or loose file inside the sandbox', async () => {
  const window = {};
  const slices = [];
  const mount = runInNewContext(mountSource + '\nmountMovies', {
    window, URL: { createObjectURL(blob) { slices.push(blob); return `blob:movie-${slices.length}`; } },
  });
  const files = new Map([
    ['renpy/audio/audio.py', new Blob()], ['renpy/audio/webaudio.py', new Blob()], ['renpy/common/_audio.js', new Blob()],
    ['game/story.rpy', new Blob()], ['renpy/common/other.webm', new Blob()],
  ]);
  const hook = 'renpy/common/00online_gal_movies.rpy';
  const writes = [];
  const fs = { writeFile(...args) { writes.push(args); } };
  mount(fs, files);
  assert.equal(writes.length, 0);
  files.set('game/archives.rpa', new Blob(['before', 'clip', 'after']));
  files.set('game/intro.mp4', new Blob(['intro']));
  files.set(hook + 'c', new Blob());
  mount(fs, files);
  assert.equal(writes.length, 0);
  files.delete(hook + 'c');
  mount(fs, files);
  assert.equal(writes.length, 1);
  assert.equal(writes[0][0], '/' + hook);
  assert.equal(files.has(hook), false);
  const movie = window.onlineGalMovie;
  assert.equal(slices.length, 0);
  for (const [start, length] of [[-1, 1], [0, 0], [null, 1], [1, 2.5], [1, 15], [12, 4]]) {
    assert.equal(movie('logo.webm', '//game/archives.rpa', start, length), '');
  }
  assert.equal(movie('logo.webm', '/renpy/common/other.webm'), '');
  assert.equal(movie('music.ogg', '/game/archives.rpa', 0, 4), '');
  assert.equal(movie('logo.webm', '/game/story.rpy'), '');
  assert.equal(movie('logo.webm', '//game/archives.rpa', 6, 4), 'blob:movie-1');
  assert.equal(movie('logo.webm', 'game/archives.rpa', 6, 4), 'blob:movie-1');
  assert.equal(movie('intro.mp4', '/game/intro.mp4'), 'blob:movie-2');
  assert.deepEqual(slices.map(blob => blob.type), ['video/webm', 'video/mp4']);
  assert.deepEqual(await Promise.all(slices.map(blob => blob.text())), ['clip', 'intro']);
});

test('desktop bytecode cache is isolated, bounded, and optional when browser storage is unavailable', async () => {
  const bundled = new Blob(['compiled']);
  const game = source([['game/cache/bytecode-312.rpyb', bundled]]);
  const prepared = await prepareBytecode(game, new Map([['game/scripts.rpa', new Blob(['archive'])]]), 'fixture-game');
  assert.equal(new TextDecoder().decode(prepared.bytecode), 'compiled');
  assert.match(prepared.cacheId, /^[a-f0-9]{64}$/);
  assert.equal(validBytecode('game/cache/bytecode-312.rpyb', new ArrayBuffer(1)), true);
  assert.equal(validBytecode('game/cache/unrelated.bin', new ArrayBuffer(1)), false);
  assert.equal(validBytecode('game/cache/bytecode-312.rpyb', new ArrayBuffer(0)), false);
  assert.equal(validBytecode('game/cache/bytecode-312.rpyb', new ArrayBuffer(32 * 1024 * 1024 + 1)), false);
  const oversizedTree = new Map(Array.from({ length: 10_001 }, (_, index) => [String(index), bundled]));
  const noPersistence = await prepareBytecode(game, oversizedTree, 'fixture-game');
  assert.equal(new TextDecoder().decode(noPersistence.bytecode), 'compiled');
  assert.equal(noPersistence.cacheId, '');
});

test("Ren'Py folder handles retain lazy RPA access when reopening the library", async () => {
  const rpa = new Blob(['data']);
  const tree = {
    'demo.sh': new Blob(), 'demo.py': new Blob(), 'extra.zip': new Blob(),
    renpy: { '__init__.py': new Blob(), 'bootstrap.py': new Blob() },
    game: { 'images.rpa': rpa },
  };
  function directory(files) {
    return {
      kind: 'directory', name: 'demo', async queryPermission() { return 'granted'; },
      async *entries() {
        for (const [name, value] of Object.entries(files)) {
          yield [name, { kind: value instanceof Blob ? 'file' : 'directory' }];
        }
      },
      async getDirectoryHandle(name) { return directory(files[name]); },
      async getFileHandle(name) {
        assert.notEqual(name, 'extra.zip');
        assert(files[name] instanceof Blob);
        return { async getFile() { return files[name]; } };
      },
    };
  }
  const handle = directory(tree);
  const library = Object.create(GameLibrary.prototype);
  const reopened = await library.openBaseSource({
    source: { kind: 'directory', handle }, name: 'demo', detection: { runtimeId: 'renpy' },
  });
  assert(reopened instanceof FileSystemDirectorySource);
  const result = await renpyWebProvider.probe(new DefaultProbeContext(reopened));
  assert.equal(result?.startup, 'renpy-desktop');
  assert.equal(await reopened.getBlob('game/images.rpa'), rpa);
});

test('desktop mount supports sparse seeks above 4 GiB, exact cross-page reads, EOF, LRU and cleanup', () => {
  const page = 128 * 1024;
  const size = 32769 * page + 3;
  const starts = [];
  const byte = pos => (pos % page < 3 ? [239, 187, 191][pos % page] : pos % 256);
  const archive = {
    size,
    slice(start, end) {
      starts.push(start);
      assert.equal(end - start, page);
      const count = Math.min(size, end) - start;
      const bytes = Uint8Array.from({ length: count }, (_, i) => byte(start + i));
      return { size: count, text: Buffer.from(bytes).toString('latin1') };
    },
  };
  let outstanding = 0;
  let fail = false;
  const mount = runInNewContext(mountSource + '\nmountDesktop', {
    Blob: class { constructor([prefix, chunk]) { this.text = String.fromCharCode(prefix[0]) + chunk.text; } },
    URL: {
      createObjectURL(blob) { outstanding++; return blob; },
      revokeObjectURL() { outstanding--; },
    },
    XMLHttpRequest: class {
      open(method, blob, async) { assert.equal(async, false); this.blob = blob; }
      overrideMimeType(type) { assert.match(type, /x-user-defined/); }
      send() { this.status = fail ? 500 : 200; this.responseText = this.blob.text; }
    },
  });
  const node = { stream_ops: { llseek: () => 123 } };
  mount({
    mkdirTree() {},
    create(path, mode) { assert.equal(path, '/game/test.rpa'); assert.equal(mode, 0o444); return node; },
    writeFile(path, data) { assert.equal(path, '/game.zip'); assert.equal(data.length, 22); },
  }, new Map([['game/test.rpa', archive]]), '', undefined);
  assert.equal(node.usedBytes, size);
  assert.equal(node.stream_ops.llseek(), 123);
  assert.equal(starts.length, 0);
  function read(position, len) {
    const buffer = new Uint8Array(len + 2);
    const n = node.stream_ops.read(null, buffer, 1, len, position);
    assert.equal(n, Math.max(0, Math.min(len, size - position)));
    assert.deepEqual(buffer, Uint8Array.from({ length: len + 2 },
      (_, i) => i && i <= n ? byte(position + i - 1) : 0));
    assert.equal(outstanding, 0);
  }
  read(page - 3, 257);
  read(page + 17, 20);
  read(size - 6, 20);
  read(size, 16);
  assert.deepEqual(starts, [0, page, 32768 * page, 32769 * page]);
  for (let i = 2; i < 66; i++) read(i * page, 1);
  read(0, 1);
  assert.equal(starts.at(-1), 0);
  fail = true;
  assert.throws(() => read(67 * page, 1), /Short local read/);
  assert.equal(outstanding, 0);
});

test("Ren'Py Web hands Blobs only to its own opaque-origin iframe once", async t => {
  const web = source([
    ['index.html', '<html><body></body></html>'], ['game.zip', 'game'],
    ...renpyAssets.map(name => [name, name]), ['game/track.ogg', 'stream'],
  ]);
  web.readFile = () => assert.fail('unexpected whole-file read');
  const messages = [];
  const frame = {
    contentWindow: { postMessage: data => messages.push(data) },
    setAttribute(key, value) { this[key] = value; }, style: {}, addEventListener() {},
  };
  const listeners = new Set();
  const globals = {
    window: {
      addEventListener: (_, listener) => listeners.add(listener),
      removeEventListener: (_, listener) => listeners.delete(listener),
    },
    getComputedStyle: () => ({ position: 'relative' }),
    document: { createElement: () => frame, body: { appendChild() {} } },
  };
  for (const [key, value] of Object.entries(globals)) {
    const previous = Object.getOwnPropertyDescriptor(globalThis, key);
    t.after(() => previous ? Object.defineProperty(globalThis, key, previous) : delete globalThis[key]);
    globalThis[key] = value;
  }
  const runtime = renpyWebProvider.create({ source: web, canvas: {}, log() {} }, {});
  await runtime.load();
  assert.doesNotMatch(frame.sandbox, /allow-same-origin/);
  const [listener] = listeners;
  const data = { channel: 'online-gal:renpy', kind: 'ready' };
  listener({ source: {}, data });
  assert.equal(messages.length, 0);
  for (let i = 0; i < 2; i++) listener({ source: frame.contentWindow, data });
  assert.equal(messages.length, 1);
  assert.equal(messages[0].desktop, false);
  assert.equal(messages[0].files.get('game.zip'), await web.getBlob('game.zip'));
  assert.equal(messages[0].files.get('game/track.ogg'), await web.getBlob('game/track.ogg'));
  runtime.dispose();
  assert.equal(listeners.size, 0);
});

test('Ren\'Py folder file imports keep game.zip out of generic archive probing', async () => {
  class CountedBlob extends Blob {
    slices = 0;
    slice(start, end, type) {
      this.slices += 1;
      return super.slice(start, end, type);
    }
  }
  const archive = new CountedBlob([new Uint8Array([1, 2, 3, 4])]);
  const library = Object.create(GameLibrary.prototype);
  const result = await library.materialise({
    name: 'renpy-fixture',
    source: { kind: 'files' },
    files: [
      { path: 'index.html', file: new Blob(['<script>gameZipURL="game.zip"</script>']) },
      { path: 'renpy.js', file: new Blob(['// runtime']) },
      { path: 'game.zip', file: archive },
    ],
  });
  assert.equal(archive.slices, 0);
  assert.equal(await result.source.getBlob('game.zip'), archive);
});

test('Ren\'Py stored sources keep game.zip as a direct Blob without mounting it', async () => {
  const archive = new Blob([new Uint8Array([1, 2, 3, 4])]);
  const reads = [];
  const store = {
    async list(prefix) { return [`${prefix}index.html`, `${prefix}game.zip`]; },
    async readBlob(path) {
      reads.push(path);
      return path.endsWith('game.zip') ? archive : new Blob(['<script>gameZipURL="game.zip"</script>']);
    },
  };
  const library = Object.create(GameLibrary.prototype);
  const game = await library.openStoredSource('game-id', store, 'renpy-fixture', 'renpy');
  assert.deepEqual([...(await game.list(''))].sort(), ['game.zip', 'index.html']);
  assert.equal(await game.getBlob('game.zip'), archive);
  assert.deepEqual(reads, ['game-id/index.html', 'game-id/game.zip']);
});

test('nested Ren\'Py markers do not satisfy the root export probe', async () => {
  const nested = source([
    ['nested/index.html', '<script>gameZipURL = "game.zip";</script>'],
    ['nested/renpy.js', '// runtime'],
    ['nested/game.zip', new Uint8Array([1])],
  ]);
  assert.equal(await renpyWebProvider.probe(new DefaultProbeContext(nested)), null);
});
