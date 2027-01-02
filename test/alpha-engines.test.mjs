import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';
import { mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { dirname, join, relative } from 'node:path';
import test from 'node:test';
import { pathToFileURL } from 'node:url';
import { archiveNoticesIntegration } from '../apps/app/scripts/archive-notices.mjs';
import {
  ALPHA_DISPLAY, ALPHA_VERSION, ALPHA_ENGINES, KRKR_STORAGE, KRKR_STORAGE_ASSET, alphaInputs, alphaWorkerAssetFileNames,
  assertAlphaDist, assertAlphaFiles, assertAlphaStaging,
} from '../ports/lib/alpha-build.mjs';
import { archiveHash as renpyArchiveHash, releaseUrl as renpyReleaseUrl, runtimeInventory as renpyRuntimeInventory, sourceUrl as renpySourceUrl } from '../ports/renpy/release.mjs';

const digest = 'a'.repeat(64);
const commit = 'b'.repeat(40);
const repository = 'https://github.com/fylcr/online_gal';
const ethornellFiles = ALPHA_ENGINES.ethornell.files.map(name => ({ name, size: 1, sha256: digest }));

async function fixture(t) {
  const root = await mkdtemp(join(tmpdir(), 'online-gal-alpha-'));
  t.after(() => rm(root, { recursive: true, force: true }));
  const pins = {}, manifest = {};
  for (const { key, files, upstream } of Object.values(ALPHA_ENGINES)) {
    const source = 'https://github.com/' + upstream;
    pins[key] = { repository: source + '.git', commit };
    manifest[key] = { upstream: source + ' @ ' + commit, repository, releaseTag: 'engine-' + key + '-fixture',
      files: files.map((name) => ({ name, size: 1, sha256: digest })) };
  }
  const catSystem2Files = [{ name: 'v0.11.0/build.json', size: 1, sha256: digest },
    { name: 'v0.11.0/src/engine.mjs', size: 1, sha256: digest }];
  const write = async (path, data) => writeFile(join(root, path), JSON.stringify(data));
  await mkdir(join(root, 'ports/lib'), { recursive: true });
  await mkdir(join(root, '.github'));
  await mkdir(dirname(join(root, KRKR_STORAGE)), { recursive: true });
  await writeFile(join(root, KRKR_STORAGE), 'manager storage fixture');
  await write('.github/upstream-pins.json', { engines: pins });
  await write('ports/lib/engine-artifacts.json', manifest);
  return { root, manifest, write, catSystem2Files };
}

const decoders = [
  ['protected-7z/7zz.wasm', '_astro/7zz-e16c6997.wasm'],
  ['unrar/unrar.wasm', '_astro/unrar-32caa038.wasm'],
  ['libarchive/rar.wasm', '_astro/rar-3b96548e.wasm'],
  ['libarchive-7z/sevenzip.wasm', '_astro/sevenzip-4ee47643.wasm'],
];

async function archiveFixture(root) {
  const dir = join(root, 'dist');
  await mkdir(join(dir, '_astro'), { recursive: true });
  await archiveNoticesIntegration().hooks['astro:build:done']({ dir: pathToFileURL(dir + '/') });
  for (const [source, path] of decoders) {
    const bytes = await readFile(new URL('../packages/vfs/vendor/' + source, import.meta.url));
    assert.equal(alphaWorkerAssetFileNames({ names: [source.split('/')[1]] }), path);
    await writeFile(join(dir, path), bytes);
  }
  for (const chunk of ['zip-codec.', 'libarchive.', 'libarchive-worker-', 'libarchive-session.', 'rar-', 'sevenzip-', 'protected-7z.', 'protected-7z-worker-', 'unrar.', 'unrar-worker-']) {
    await writeFile(join(dir, '_astro', chunk + 'Ab_4-6cD.js'), 'export {};');
  }
  const files = [];
  for (const entry of await readdir(dir, { recursive: true, withFileTypes: true })) {
    if (!entry.isFile()) continue;
    const abs = join(entry.parentPath, entry.name);
    const bytes = await readFile(abs);
    files.push({ path: relative(dir, abs).replaceAll('\\', '/'), size: bytes.length,
      sha256: createHash('sha256').update(bytes).digest('hex'), lazy: true });
  }
  return { dir, files };
}

test('Alpha verifies the original KRKR release separately from the shipped VFS adapter', async t => {
  const { root, catSystem2Files } = await fixture(t);
  const options = { catSystem2Files, ethornellFiles };
  const staged = await alphaInputs(root, { ...options, staging: true });
  const built = await alphaInputs(root, options);
  const krkr = inputs => inputs.find(entry => entry.key === 'krkr');
  const file = inputs => krkr(inputs).files.find(file => file.name === KRKR_STORAGE_ASSET);
  assert.equal(file(staged).sha256, digest);
  assert.deepEqual(krkr(built).managerOverlay, { source: KRKR_STORAGE, original: file(staged) });
  const bytes = await readFile(join(root, KRKR_STORAGE));
  assert.deepEqual(file(built), { name: KRKR_STORAGE_ASSET, size: bytes.length,
    sha256: createHash('sha256').update(bytes).digest('hex') });
  const rest = inputs => inputs.flatMap(entry => entry.files.filter(item => item !== file(inputs)));
  assert.deepEqual(rest(built), rest(staged));
  await rm(join(root, KRKR_STORAGE));
  await assert.rejects(alphaInputs(root, options), { code: 'ENOENT' });
  assert.deepEqual(await alphaInputs(root, { ...options, staging: true }), staged);
});

test('Alpha registers every shipped engine in the game library, and no others', async () => {
  const ids = Object.keys(ALPHA_ENGINES);
  globalThis.__ALPHA_ENGINE_IDS__ = ids;
  try {
    const { BUILTIN_PROVIDERS } = await import('../packages/core/dist/platform.js?alpha');
    assert.deepEqual(BUILTIN_PROVIDERS.map(provider => provider.runtimeId).sort(), ids.slice().sort());
    const artemis = BUILTIN_PROVIDERS.find(provider => provider.runtimeId === 'artemis');
    const match = await artemis.probe({ has: async path => path === 'artemis.data' });
    assert.equal(match?.runtimeId, 'artemis');
    assert.equal(match?.displayName, 'artemis');
  } finally {
    delete globalThis.__ALPHA_ENGINE_IDS__;
  }
});

test('Alpha accepts exactly the six pinned runtime file sets', async (t) => {
  const { root, catSystem2Files } = await fixture(t);
  const inputs = await alphaInputs(root, { catSystem2Files, ethornellFiles });
  assert.deepEqual(inputs.map(({ id }) => id), ['ethornell', 'catsystem2', 'onscripter-wasm', 'krkr2-wasm', 'renpy', 'artemis']);
  const artemis = inputs.find(({ id }) => id === 'artemis');
  assert.equal(artemis.releaseTag, 'engine-artemis-r1');
  assert.equal(artemis.files.length, 19);
  assert.ok(artemis.files.some(file => file.name === 'licenses/THIRD_PARTY.md'));
  assert.equal(artemis.files.find(file => file.name === 'artemis.wasm').sha256,
    '5aa169f1a5d56df48cfc4913d681728b57addf5c821d0032cbd280b4e629a95e');
  const renpy = inputs.find(({ id }) => id === 'renpy');
  assert.equal(renpy.releaseTag, '8.6.2');
  assert.equal(renpy.repository, 'https://github.com/renpy/renpy');
  assert.equal(renpy.sourceUrl, renpySourceUrl);
  assert.equal(renpy.upstream, `${renpyReleaseUrl} @ SHA-256 ${renpyArchiveHash}`);
  assert.deepEqual(renpy.files, renpyRuntimeInventory());
  assert.deepEqual(renpy.files.map(({ name }) => name), ['LICENSE.txt', 'index.html', 'renpy-pre.js', 'renpy.data.deflate', 'renpy.js', 'renpy.wasm.deflate']);
  const files = inputs.flatMap(({ id, files }) => files.map(({ name, ...file }) => ({ ...file, path: 'engines/' + id + '/' + name })));
  files.push(...(await archiveFixture(root)).files);
  assert.doesNotThrow(() => assertAlphaFiles(files, inputs));
  const withRedirect = [...files, { path: 'engines/index.html', sha256: digest, size: 1 }];
  assert.doesNotThrow(() => assertAlphaFiles(withRedirect, inputs));
  assert.throws(() => assertAlphaFiles(withRedirect, inputs, { allowEnginesRedirect: false }), /unexpected Alpha runtime file/);
  assert.throws(() => assertAlphaFiles(files.slice(1), inputs), /missing Alpha runtime files/);
  for (const path of ['engines/artemis-compat/compat-worker.js', 'krkr2-web/index.html', '_astro/legacy.wasm']) {
    assert.throws(() => assertAlphaFiles([...files, { path, sha256: digest, size: 1 }], inputs), /unexpected Alpha runtime file/);
  }
  assert.throws(() => assertAlphaFiles([{ ...files[0], sha256: 'c'.repeat(64) }, ...files.slice(1)], inputs), /unexpected Alpha runtime file/);
});

test('Alpha pins each archive WASM to one exact output path, size and digest', async (t) => {
  assert.equal(ALPHA_DISPLAY, 'v0.0.8alpha');
  assert.equal(ALPHA_VERSION, '0.0.8-alpha');
  const { root } = await fixture(t);
  const { files } = await archiveFixture(root);
  const verify = (entries) => assertAlphaFiles(entries, [], { requireLazyArchives: true });
  assert.doesNotThrow(() => verify(files));
  for (const [, path] of decoders) {
    const file = files.find(entry => entry.path === path);
    const others = files.filter(entry => entry !== file);
    const swapped = others.find(entry => entry.path.endsWith('.wasm'));
    assert.throws(() => verify(others), /missing Alpha runtime files/);
    assert.throws(() => verify([...files, file]), /unexpected Alpha runtime file/);
    for (const change of [
      { sha256: digest }, { size: file.size + 1 }, { ...swapped, path },
      { path: path.replace(/-[\da-f]+\./, '-deadbeef.') }, { path: path.replace('_astro/', 'assets/') },
      { path: 'engines/' + path }, { path: 'krkr2-web/' + path }, { path: '_astro/extra.data' },
    ]) {
      assert.throws(() => verify([...others, { ...file, ...change }]), /unexpected Alpha runtime file/);
    }
  }
  for (const file of files) {
    assert.throws(() => verify(files.map(item => item === file ? { ...file, lazy: false } : item)), /eager Alpha archive asset/);
  }
});

test('Alpha checks the emitted dist including decoder scripts and notices, not just staging', async (t) => {
  const { root } = await fixture(t);
  const { dir } = await archiveFixture(root);
  await assert.doesNotReject(assertAlphaDist(dir, []));
  for (const path of ['_astro/libarchive-worker-Ab_4-6cD.js', 'archive-licenses/7z/XZ-COPYING.0BSD.txt', decoders[0][1]]) {
    const abs = join(dir, path);
    const bytes = await readFile(abs);
    await writeFile(abs, Buffer.alloc(bytes.length).subarray(0, path.endsWith('.wasm') ? bytes.length : 0));
    await assert.rejects(assertAlphaDist(dir, []), /Alpha (archive asset|runtime file)/);
    await writeFile(abs, bytes);
  }
  await rm(join(dir, '_astro/rar-Ab_4-6cD.js'));
  await assert.rejects(assertAlphaDist(dir, []), /missing Alpha archive script/);
});

test('Alpha verifies Ren\'Py runtime staging with the accompanying license', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'online-gal-alpha-engine-'));
  t.after(() => rm(directory, { recursive: true, force: true }));
  const content = Buffer.from('pinned Ren\'Py test asset');
  await mkdir(join(directory, 'renpy'));
  await writeFile(join(directory, 'renpy', 'renpy.wasm.deflate'), content);
  const input = { id: 'renpy', files: [{
    name: 'renpy.wasm.deflate', size: content.length, sha256: createHash('sha256').update(content).digest('hex'),
  }, renpyRuntimeInventory().find(file => file.name === 'LICENSE.txt')] };
  await assert.rejects(assertAlphaStaging(directory, [input]), /missing Alpha runtime files/);
  await writeFile(join(directory, 'renpy', 'LICENSE.txt'), await readFile(new URL('../ports/renpy/LICENSE.txt', import.meta.url)));
  await assert.doesNotReject(assertAlphaStaging(directory, [input]));
  await mkdir(join(directory, '_astro'));
  await writeFile(join(directory, decoders[0][1]), await readFile(new URL('../packages/vfs/vendor/libarchive/rar.wasm', import.meta.url)));
  await assert.rejects(assertAlphaStaging(directory, [input]), /unexpected Alpha runtime file/);
});

test('Alpha refuses the previous Kirikiroid2 executable source before downloading', async (t) => {
  const { root, manifest, write, catSystem2Files } = await fixture(t);
  manifest.krkr.upstream = 'https://github.com/fenghengzhi/kirikiroid2-web @ ' + commit;
  await write('ports/lib/engine-artifacts.json', manifest);
  await assert.rejects(alphaInputs(root, { catSystem2Files, ethornellFiles }), /pinned krkrsdl3/);
});
