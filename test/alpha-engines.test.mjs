import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { ALPHA_ENGINES, alphaInputs, assertAlphaFiles, assertAlphaStaging } from '../ports/lib/alpha-build.mjs';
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
  await write('.github/upstream-pins.json', { engines: pins });
  await write('ports/lib/engine-artifacts.json', manifest);
  return { root, manifest, write, catSystem2Files };
}

test('Alpha accepts exactly the five pinned runtime file sets', async (t) => {
  const { root, catSystem2Files } = await fixture(t);
  const inputs = await alphaInputs(root, { catSystem2Files, ethornellFiles });
  assert.deepEqual(inputs.map(({ id }) => id), ['ethornell', 'catsystem2', 'onscripter-wasm', 'krkr2-wasm', 'renpy']);
  const renpy = inputs.find(({ id }) => id === 'renpy');
  assert.equal(renpy.releaseTag, '8.6.2');
  assert.equal(renpy.repository, 'https://github.com/renpy/renpy');
  assert.equal(renpy.sourceUrl, renpySourceUrl);
  assert.equal(renpy.upstream, `${renpyReleaseUrl} @ SHA-256 ${renpyArchiveHash}`);
  assert.deepEqual(renpy.files, renpyRuntimeInventory());
  assert.deepEqual(renpy.files.map(({ name }) => name), ['LICENSE.txt', 'index.html', 'renpy-pre.js', 'renpy.data.deflate', 'renpy.js', 'renpy.wasm.deflate']);
  const files = inputs.flatMap(({ id, files }) => files.map(({ name, ...file }) => ({ ...file, path: 'engines/' + id + '/' + name })));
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
});

test('Alpha refuses the previous Kirikiroid2 executable source before downloading', async (t) => {
  const { root, manifest, write, catSystem2Files } = await fixture(t);
  manifest.krkr.upstream = 'https://github.com/fenghengzhi/kirikiroid2-web @ ' + commit;
  await write('ports/lib/engine-artifacts.json', manifest);
  await assert.rejects(alphaInputs(root, { catSystem2Files, ethornellFiles }), /pinned krkrsdl3/);
});
