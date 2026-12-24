import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import test from 'node:test';
import { GameLibrary } from '../packages/core/dist/library.js';
import { Platform } from '../packages/core/dist/platform.js';
import { DefaultProbeContext } from '../packages/engine-api/dist/registry.js';
import { findKiriMount } from '../packages/engine/core/kirikiroid2-web/dist/wasm-config.js';
import { probeKirikiri } from '../packages/engine/interpreter/kirikiri-kag3/dist/runtime.js';
import { archiveToGameSource, openBlobArchive } from '../packages/vfs/dist/archives/index.js';

const { ZipWriter, BlobWriter, TextReader } =
  createRequire(new URL('../packages/vfs/package.json', import.meta.url))('@zip.js/zip.js');

async function zip(entries) {
  const writer = new ZipWriter(new BlobWriter(), { useWebWorkers: false, level: 0 });
  for (const [path, text] of Object.entries(entries)) {
    if (path.endsWith('/')) await writer.add(path, undefined, { directory: true });
    else await writer.add(path, new TextReader(text));
  }
  return writer.close();
}

async function mount(t, entries, loose = []) {
  const file = await zip(entries);
  const library = Object.create(GameLibrary.prototype);
  const source = await library.fromImportedFiles('Game', [{ path: 'Game.zip', file }, ...loose]);
  t.after(() => source.close());
  assert.equal(await source.size('Game.zip'), file.size);
  return source;
}

test('a standalone ZIP uses its one implicit directory for listing and lazy reads', async t => {
  // Duplicate basenames prevent the legacy unique-basename fallback masking a bad mount.
  const source = await mount(t, {
    '作品/00.txt': 'start', '作品/cg/a.bin': 'picture', '作品/voice/a.bin': 'voice',
  });
  assert.deepEqual(await source.list(), ['00.txt', 'Game.zip', 'cg/', 'voice/']);
  assert.deepEqual(await source.list('cg'), ['a.bin']);
  assert.equal(await source.isDirectory('voice'), true);
  assert.equal(await source.exists('cg/a.bin'), true);
  assert.equal(await source.size('voice/a.bin'), 5);
  assert.equal(new TextDecoder().decode(await source.readFile('cg/a.bin')), 'picture');
  assert.equal(await source.supportsBoundedRangeRead('voice/a.bin'), true);
  const range = await source.openRange('voice/a.bin');
  assert.equal(range.size, 5);
  assert.equal(new TextDecoder().decode(await range.readRange(1, 3)), 'oic');
  assert.equal(new TextDecoder().decode(await source.readRange('../cg/a.bin', 1, 3)), 'ict');
});

test('KiriKiri detects wrapped XP3 packages and prefers data.xp3 to the outer archive', async t => {
  const source = await mount(t, {
    'Game/audio.xp3': '', 'Game/data.xp3': '', 'Game/video.xp3': '',
  });
  const context = new DefaultProbeContext(source);
  const probe = await probeKirikiri(context);
  assert.ok(probe.score > 0);
  assert.deepEqual(await findKiriMount(context), { param: 'xp3', key: 'data.xp3' });
});

test('legacy stored archives keep their one-level implicit root', async t => {
  const source = await mount(t, { 'Outer/': '', 'Outer/Inner/00.txt': 'start' });
  assert.deepEqual(await source.list(), ['Game.zip', 'Inner/']);
  assert.deepEqual(await source.list('Inner'), ['00.txt']);
});

test('legacy stored archives with mixed entries keep their original roots', async t => {
  const game = { 'Folder/00.txt': 'start' };
  for (const [entries, expected] of [
    [{ ...game, '.DS_Store': '' }, ['.DS_Store', 'Folder/', 'Game.zip']],
    [{ ...game, 'Extra/': '' }, ['Extra/', 'Folder/', 'Game.zip']],
    [{ '00.txt': 'start' }, ['00.txt', 'Game.zip']],
    [{}, ['Game.zip']],
  ]) {
    const source = await mount(t, entries);
    assert.deepEqual(await source.list(), expected);
  }
  const mixed = await mount(t, game, [{ path: 'info.txt', file: new Blob(['info']) }]);
  assert.deepEqual(await mixed.list(), ['Folder/', 'Game.zip', 'info.txt']);
});

test('scoping the game view leaves the archive index intact and streams the right member', async t => {
  const reader = await openBlobArchive(await zip({ 'Game/a/x': 'first', 'Game/b/x': 'second' }), 'Game.zip');
  const view = archiveToGameSource(reader, 'Game');
  t.after(() => view.close());
  assert.deepEqual(reader.list(), ['Game/']);
  assert.deepEqual(await archiveToGameSource(reader).list(), ['Game/']);
  assert.deepEqual(await view.list(), ['a/', 'b/']);
  assert.equal(await new Response(view.openStream('b/x')).text(), 'second');
});

// Exercise the same candidate selection the public import path uses, without
// substituting an in-memory implementation of IndexedDB for the browser tests.
async function discover(paths, archive) {
  const { library } = new Platform();
  const entries = Object.fromEntries(paths.map(path => [path, 'fixture']));
  const input = archive
    ? { source: { kind: 'archive' }, archive: new File([await zip(entries)], 'collection.zip') }
    : { source: { kind: 'files' }, files: paths.map(path => ({ path, file: new Blob(['fixture']) })) };
  const selected = await library.materialise({ name: 'collection', ...input });
  try {
    const candidates = await library.detectImportRoots(selected);
    return candidates.map(({ path, detection }) => [path, detection.runtimeId !== null]);
  } finally {
    await selected.source.close?.();
    await selected.original?.close?.();
  }
}

for (const archive of [false, true]) {
  const kind = archive ? 'ZIP' : 'file collection';
  test(kind + ': probe current root first and stop at five sole folders', async () => {
    assert.deepEqual(await discover(['00.txt', 'Bonus/00.txt'], archive), [['', true]]);
    assert.deepEqual(await discover(['Wrap/js/rmmz_core.js'], archive), [['Wrap', true]]);
    assert.deepEqual(await discover(['a/b/c/d/e/00.txt'], archive), [['a/b/c/d/e', true]]);
    assert.deepEqual(await discover(['a/b/c/d/e/f/00.txt'], archive), [['a/b/c/d/e', false]]);
  });

  test(kind + ': mixed folders scan direct children once, not a new wrapper chain', async () => {
    assert.deepEqual(await discover(['README', 'A/B/00.txt'], archive), [['', false]]);
    assert.deepEqual(await discover([
      'Outer/Inner/help.txt', 'Outer/Inner/Guide/cover.png', 'Outer/Inner/Senrenbanka/data.xp3',
    ], archive), [['Outer/Inner/Senrenbanka', true]]);
    assert.deepEqual(await discover([
      'Outer/Inner/A/00.txt', 'Outer/Inner/B/nscript.dat', 'Outer/Inner/C/scenario.ks',
      'Outer/Inner/.git/00.txt', 'Outer/Inner/Other/D/00.txt',
    ], archive), [['Outer/Inner/A', true], ['Outer/Inner/B', true], ['Outer/Inner/C', true]]);
  });
}

test('packages inside a collection are mounted only for the containing game', async () => {
  const { library } = new Platform();
  const selected = await library.materialise({
    name: 'collection', source: { kind: 'files' },
    files: [{ path: 'A/game.zip', file: await zip({ '00.txt': 'first' }) },
      { path: 'B/00.txt', file: new Blob(['second']) }],
  });
  const found = await library.detectImportRoots(selected);
  assert.deepEqual(found.map(game => game.path), ['A', 'B']);
});
