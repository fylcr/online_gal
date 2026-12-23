import assert from 'node:assert/strict';
import test from 'node:test';
import { DefaultProbeContext } from '../packages/engine-api/dist/registry.js';
import { GameLibrary } from '../packages/core/dist/library.js';
import { launchSession } from '../packages/core/dist/session.js';
import { FileListSource } from '../packages/vfs/dist/index.js';
import { renpyWebProvider, WebRoot } from '../packages/engine/core/web-html5/dist/index.js';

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

test('Ren\'Py desktop folders are recognized as unavailable', async () => {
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

test('Ren\'Py web root serves local runtime files through direct Blob URLs', async (t) => {
  const files = new Map([
    ['index.html', new Blob(['<html><head><script src="renpy.js"></script></head></html>'])],
    ['renpy.js', new Blob(['// large Ren\'Py runtime'])],
    ['renpy.wasm', new Blob([new Uint8Array([0, 97, 115, 109])])],
    ['game.zip', new Blob([new Uint8Array([1, 2, 3])])],
  ]);
  const reads = [];
  const gameSource = {
    async exists(path) { return files.has(path); },
    async isDirectory() { return false; },
    async readFile(path) {
      reads.push(path);
      const file = files.get(path);
      if (!file) throw new Error(`no such file: ${path}`);
      return new Uint8Array(await file.arrayBuffer());
    },
    async getBlob(path) { return files.get(path); },
  };
  const root = new WebRoot(gameSource, { entry: 'index.html', preserveLocalScripts: true });
  t.after(() => root.dispose());

  const html = await root.renderEntry();
  assert.match(html, /<script src="blob:/);
  assert.equal((await root.blobFor('renpy.wasm'))?.type, 'application/wasm');
  assert.equal((await root.blobUrlFor('renpy.wasm'))?.startsWith('blob:'), true);
  assert.equal((await root.blobUrlFor('game.zip'))?.startsWith('blob:'), true);
  assert.deepEqual(reads, ['index.html']);
  assert.equal((await root.blobUrlFor('game.zip?v=cache-bust'))?.startsWith('blob:'), true);
  assert.deepEqual(reads, ['index.html']);

  const noBlobSource = {
    async exists() { return true; },
    async isDirectory() { return false; },
    async readFile() {
      throw new Error('blob-only asset must not fall back to readFile');
    },
    async getBlob() { return undefined; },
  };
  const blobOnlyRoot = new WebRoot(noBlobSource, { blobOnlyPaths: ['game.zip'] });
  assert.equal(await blobOnlyRoot.blobFor('game.zip?v=cache-bust'), null);
  assert.equal(await blobOnlyRoot.resolve('game.zip'), null);
  blobOnlyRoot.dispose();
});

test('provider creation keeps Ren\'Py scripts and archives Blob-backed', () => {
  const originalWindow = globalThis.window;
  const added = [];
  const removed = [];
  globalThis.window = {
    addEventListener: (...args) => added.push(args),
    removeEventListener: (...args) => removed.push(args),
  };
  try {
    const runtime = renpyWebProvider.create({
      source: source([
        ['index.html', '<html><head><script src="renpy.js"></script></head></html>'],
        ['renpy.js', '// runtime'],
        ['renpy.wasm', new Uint8Array([0, 97, 115, 109])],
        ['game.zip', new Uint8Array([1, 2, 3])],
      ]),
      store: {},
      canvas: {},
      surface: { width: 800, height: 600 },
      requestFrame() {},
      log() {},
      now() { return 0; },
      notify() {},
      setting(_key, fallback) { return fallback; },
    }, {});
    assert.equal(runtime.root.preserveLocalScripts, true);
    assert.equal(runtime.root.blobOnlyPaths.has('game.zip'), true);
    assert.equal(runtime.root.blobOnlyPaths.has('renpy.wasm'), true);
    runtime.dispose();
    assert.equal(added.length, 1);
    assert.equal(removed.length, 1);
  } finally {
    globalThis.window = originalWindow;
  }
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
