import { createHash } from 'node:crypto';
import { readFile, readdir, lstat } from 'node:fs/promises';
import { join } from 'node:path';
import * as artemis from '../artemis/release.mjs';
import { manifestName, readRelease, version } from '../catsystem2/release.mjs';

import { bundledAssets, expectedAssets, runtimeInventory, sourceCommit, version as ethornellVersion } from '../ethornell/release.mjs';
import {
  archiveHash as renpyArchiveHash,
  expectedAssets as renpyExpectedAssets,
  releaseUrl as renpyReleaseUrl,
  runtimeInventory as renpyRuntimeInventory,
  sourceUrl as renpySourceUrl,
  version as renpyVersion,
} from '../renpy/release.mjs';

export const ALPHA_DISPLAY = 'v0.0.8alpha';
export const ALPHA_VERSION = '0.0.8-alpha';
export const ALPHA_MANIFEST = 'ports/lib/engine-artifacts.json';
export const ALPHA_ENGINES = Object.freeze({
  'ethornell': {
    key: 'ethornell', upstream: 'xmoezzz/ethornell-rs',
    files: Object.keys({ ...expectedAssets, ...bundledAssets }).map((name) => ethornellVersion + '/' + name),
  },
  'catsystem2': { key: 'catsystem2', upstream: 'retrom-project/catsystem2-web', files: [manifestName] },
  'onscripter-wasm': { key: 'ons', upstream: 'YuriSizuku/OnscripterYuri', files: ['onsyuri.js', 'onsyuri.wasm', 'onsyuri.html'] },
  'krkr2-wasm': { key: 'krkr', upstream: 'krkrsdl3/krkrsdl3_build', files: ['index.html', 'index.js', 'index.wasm', 'index.data', 'onlinegal-storage.js', 'LICENSE'] },
  'renpy': { key: 'renpy', upstream: 'renpy/renpy', files: Object.keys(renpyExpectedAssets) },
  'artemis': { key: 'artemis', upstream: 'fylcr/online_gal', files: artemis.files.map(file => file.name) },
});

// The upstream KRKR release is immutable. The manager ships its own VFS
// adapter next to that release's shell; only the staging tree is pristine.
export const KRKR_STORAGE = 'ports/krkr/krkrsdl3/storage.js';
export const KRKR_STORAGE_ASSET = 'onlinegal-storage.js';

export async function alphaInputs(root, { catSystem2Files, ethornellFiles, staging = false } = {}) {
  const read = async (path) => JSON.parse(await readFile(join(root, path), 'utf8'));
  const manifest = await read(ALPHA_MANIFEST);
  const pins = (await read('.github/upstream-pins.json')).engines;
  const results = [];
  for (const [id, { key, upstream, files }] of Object.entries(ALPHA_ENGINES)) {
    if (id === 'ethornell') {
      const repository = 'https://github.com/' + upstream;
      results.push({
        id, key, repository, releaseTag: ethornellVersion,
        upstream: repository + ' @ ' + sourceCommit, files: ethornellFiles ?? runtimeInventory(),
      });
      continue;
    }
    if (id === 'catsystem2') {
      const releaseDir = join(root, 'ports/catsystem2/out', version);
      const expected = catSystem2Files ?? readRelease(releaseDir);
      if (!expected) throw new Error('Alpha requires the pinned CatSystem2 Web v0.11.0 release');
      results.push({
        id,
        key,
        repository: 'https://github.com/' + upstream,
        releaseTag: version,
        upstream: 'https://github.com/retrom-project/catsystem2-web @ e7e02a95a630cb47a3ff76e79060b3304b88a004',
        files: expected,
      });
      continue;
    }
    if (id === 'artemis') {
      results.push({
        id, key, repository: artemis.repository, releaseTag: artemis.releaseTag,
        sourceUrl: artemis.repository + '/tree/' + artemis.releaseTag + '/ports/artemis/source',
        upstream: artemis.archiveUrl + ' @ SHA-256 ' + artemis.archiveHash,
        files: artemis.files,
      });
      continue;
    }
    if (id === 'renpy') {
      results.push({
        id,
        key,
        repository: 'https://github.com/renpy/renpy',
        sourceUrl: renpySourceUrl,
        releaseTag: renpyVersion,
        upstream: renpyReleaseUrl + ' @ SHA-256 ' + renpyArchiveHash,
        files: renpyRuntimeInventory(),
      });
      continue;
    }
    const entry = manifest[key];
    const pin = pins[key];
    const source = 'https://github.com/' + upstream;
    if (!entry || pin?.repository !== source + '.git' || !/^[a-f0-9]{40}$/.test(pin.commit) ||
        entry.upstream !== source + ' @ ' + pin.commit || entry.repository !== 'https://github.com/fylcr/online_gal' ||
        typeof entry.releaseTag !== 'string' || !entry.releaseTag.startsWith('engine-' + key + '-') ||
        Object.hasOwn(entry, 'baseUrl') || !Array.isArray(entry.files) || entry.files.length !== files.length ||
        files.some((name) => !entry.files.some((file) => file?.name === name && /^[a-f0-9]{64}$/.test(file.sha256) &&
          Number.isSafeInteger(file.size) && file.size > 0 && !Object.hasOwn(file, 'url')))) {
      throw new Error('Alpha requires the pinned ' + upstream + ' release and exact runtime files for ' + id);
    }
    if (key === 'krkr' && !staging) {
      const adapter = await readFile(join(root, KRKR_STORAGE));
      if (!adapter.length) throw new Error('empty Alpha KRKR storage adapter');
      const index = entry.files.findIndex(file => file.name === KRKR_STORAGE_ASSET);
      const original = entry.files[index];
      entry.managerOverlay = { source: KRKR_STORAGE, original };
      entry.files[index] = {
        name: KRKR_STORAGE_ASSET, size: adapter.length,
        sha256: createHash('sha256').update(adapter).digest('hex'),
      };
    }
    results.push({ ...entry, id, key });
  }
  return results;
}

// Vite rewrites the worker's new URL() references. Pin the output names as well as the
// bytes so a matching binary under an arbitrary Vite-looking name is not an exception.
const archiveWasm = new Map([
  ['rar.wasm', { path: '_astro/rar-3b96548e.wasm', size: 174335,
    sha256: '3b96548e63baa62d0181942620eca7289d65f295e6ad860526de061060cb7daf' }],
  ['7zz.wasm', { path: '_astro/7zz-e16c6997.wasm', size: 1651931,
    sha256: 'e16c6997e2eaa89575c0dd1f305074be629c3f4d87246244d37fd19debc8a285' }],
  ['unrar.wasm', { path: '_astro/unrar-32caa038.wasm', size: 160124,
    sha256: '32caa038098f874f29a99768b4f3f7a360a1f2378db0a88e554ac37c97f1e6e9' }],
  ['sevenzip.wasm', { path: '_astro/sevenzip-4ee47643.wasm', size: 182864,
    sha256: '4ee47643f6538aee985b38fe451d99b012e83411fa1478fa9cb8a799b7f36f3b' }],
]);

export function alphaWorkerAssetFileNames({ names }) {
  return archiveWasm.get(names[0])?.path ?? '_astro/[name]-[hash].[ext]';
}

const archiveScripts = ['zip-codec.', 'libarchive.', 'libarchive-worker-', 'libarchive-session.', 'rar-', 'sevenzip-', 'protected-7z.', 'protected-7z-worker-', 'unrar.', 'unrar-worker-'];
const archiveNotices = [
  ...['7-Zip-License.txt', 'Emscripten-LICENSE.txt', 'LGPL-2.1.txt', 'License.txt', 'NOTICE.txt',
    'compiler-rt-LICENSE.txt', 'dlmalloc-NOTICE.txt', 'musl-COPYRIGHT.txt', 'unRarLicense.txt'].map(file => 'protected-7z/' + file),
  ...['acknow.txt', 'emscripten.txt', 'libcxx.txt', 'libcxxabi.txt', 'libunwind.txt', 'license.txt', 'musl.txt']
    .map(file => 'unrar/' + file),
  'zip-LICENSE.txt', 'rar/libarchive-COPYING.txt', 'rar/libarchive-NOTICES.txt',
  '7z/libarchive-COPYING.txt', '7z/libarchive-NOTICES.txt', '7z/XZ-COPYING.txt', '7z/XZ-COPYING.0BSD.txt',
  '7z/Emscripten-LICENSE.txt', '7z/compiler-rt-LICENSE.txt', '7z/dlmalloc-NOTICE.txt', '7z/musl-COPYRIGHT.txt',
];

const isRuntime = (path) => /^(engines|krkr2-web)\//i.test(path) || /\.(wasm|data)$/i.test(path);

function expectedEngines(inputs) {
  return new Map(inputs.flatMap(({ id, files }) => files.map((file) => ['engines/' + id + '/' + file.name, file])));
}

function assertRuntimeFiles(files, expected, allowEnginesRedirect) {
  for (const { path, size, sha256 } of files) {
    if (allowEnginesRedirect && path === 'engines/index.html') continue;
    if (!isRuntime(path)) continue;
    const wanted = expected.get(path);
    if (!wanted || size !== wanted.size || sha256 !== wanted.sha256) throw new Error('unexpected Alpha runtime file: ' + path);
    expected.delete(path);
  }
  if (expected.size) throw new Error('missing Alpha runtime files: ' + [...expected.keys()].join(', '));
}

export function assertAlphaFiles(files, inputs, { allowEnginesRedirect = true, requireLazyArchives = false } = {}) {
  const expected = expectedEngines(inputs);
  for (const pin of archiveWasm.values()) expected.set(pin.path, pin);
  assertRuntimeFiles(files, expected, allowEnginesRedirect);

  // A raw Astro dist has no lazy flags yet; both the release and Pages manifests must have them.
  const byPath = new Map(files.map(file => [file.path, file]));
  const check = (path) => {
    const file = byPath.get(path);
    if (!file?.size || (requireLazyArchives && file.lazy !== true)) {
      throw new Error('missing, empty or eager Alpha archive asset: ' + path);
    }
  };
  for (const pin of archiveWasm.values()) check(pin.path);
  for (const notice of archiveNotices) check('archive-licenses/' + notice);
  for (const name of archiveScripts) {
    const prefix = '_astro/' + name;
    const chunks = files.filter(({ path }) => path.startsWith(prefix) && /^[\w-]+\.js$/.test(path.slice(prefix.length)));
    if (!chunks.length) throw new Error('missing Alpha archive script: ' + prefix);
    for (const chunk of chunks) check(chunk.path);
  }
}

async function readAlphaFiles(dir, prefix) {
  const files = [];
  for (const name of await readdir(dir, { recursive: true })) {
    const abs = join(dir, name);
    const stat = await lstat(abs);
    if (stat.isDirectory()) continue;
    if (!stat.isFile()) throw new Error('Alpha ' + (prefix ? 'staging' : 'dist') + ' contains a non-regular file');
    const path = prefix + name.replaceAll('\\', '/');
    files.push({ path, size: stat.size,
      sha256: isRuntime(path) ? createHash('sha256').update(await readFile(abs)).digest('hex') : undefined });
  }
  return files;
}

export async function assertAlphaStaging(dir, inputs) {
  assertRuntimeFiles(await readAlphaFiles(dir, 'engines/'), expectedEngines(inputs), false);
}

export async function assertAlphaDist(dir, inputs) {
  assertAlphaFiles(await readAlphaFiles(dir, ''), inputs);
}
