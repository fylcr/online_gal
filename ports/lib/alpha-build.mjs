import { createHash } from 'node:crypto';
import { readFile, readdir, lstat } from 'node:fs/promises';
import { join } from 'node:path';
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

export const ALPHA_DISPLAY = 'v0.0.4alpha';
export const ALPHA_VERSION = '0.0.4-alpha';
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
});

export async function alphaInputs(root, { catSystem2Files, ethornellFiles } = {}) {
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
    results.push({ ...entry, id, key });
  }
  return results;
}

export function assertAlphaFiles(files, inputs, { allowEnginesRedirect = true } = {}) {
  const expected = new Map(inputs.flatMap(({ id, files }) => files.map((file) => ['engines/' + id + '/' + file.name, file])));
  for (const { path, size, sha256 } of files) {
    if (allowEnginesRedirect && path === 'engines/index.html') continue;
    if (!/^(engines|krkr2-web)\//i.test(path) && !/\.(wasm|data)$/i.test(path)) continue;
    const wanted = expected.get(path);
    if (!wanted || size !== wanted.size || sha256 !== wanted.sha256) throw new Error('unexpected Alpha runtime file: ' + path);
    expected.delete(path);
  }
  if (expected.size) throw new Error('missing Alpha runtime files: ' + [...expected.keys()].join(', '));
}

export async function assertAlphaStaging(dir, inputs) {
  const files = [];
  for (const name of await readdir(dir, { recursive: true })) {
    const abs = join(dir, name);
    const stat = await lstat(abs);
    if (stat.isDirectory()) continue;
    if (!stat.isFile()) throw new Error('Alpha staging contains a non-regular file');
    files.push({ path: 'engines/' + name.replaceAll('\\', '/'), size: stat.size,
      sha256: createHash('sha256').update(await readFile(abs)).digest('hex') });
  }
  assertAlphaFiles(files, inputs, { allowEnginesRedirect: false });
}
