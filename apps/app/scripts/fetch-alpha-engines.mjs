import { execFileSync } from 'node:child_process';
import { cp, mkdir, mkdtemp, rename, rm, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { runtimeAssets, version as ethornellVersion } from '../../../ports/ethornell/release.mjs';
import { fileURLToPath } from 'node:url';
import { installed, version } from '../../../ports/catsystem2/release.mjs';
import { installed as artemisInstalled } from '../../../ports/artemis/release.mjs';
import { installed as renpyInstalled } from '../../../ports/renpy/release.mjs';
import { ALPHA_MANIFEST, alphaInputs, assertAlphaStaging } from '../../../ports/lib/alpha-build.mjs';

const root = fileURLToPath(new URL('../../../', import.meta.url));
const dist = join(root, 'dist');
const inputs = await alphaInputs(root, { staging: true });
const dest = join(dist, 'alpha-engines');
const reusable = await assertAlphaStaging(dest, inputs).then(() => true, () => false);
if (reusable) {
  console.log('Reusing the verified Alpha engine staging directory');
} else {
  await fetchIntoStaging();
}

async function fetchIntoStaging() {
  await mkdir(dist, { recursive: true });
  const staging = await mkdtemp(join(dist, 'alpha-engines-'));
  // Only migrate an exact, verified staging tree without Artemis.
  const previous = inputs.filter(({ id }) => id !== 'artemis');
  const migrate = await assertAlphaStaging(dest, previous).then(() => true, () => false);
  try {
    for (const { key, id } of inputs) {
      const target = join(staging, id);
      if (migrate && id !== 'artemis') {
        await cp(join(dest, id), target, { recursive: true });
      } else if (id === 'ethornell') {
        for (const [path, data] of runtimeAssets()) {
          const file = join(target, ethornellVersion, path);
          await mkdir(dirname(file), { recursive: true });
          await writeFile(file, data);
        }
      } else if (id === 'catsystem2') {
        await cp(installed, join(target, version), { recursive: true });
      } else if (id === 'artemis') {
        execFileSync(process.execPath, ['ports/artemis/install.mjs'], { cwd: root, stdio: 'inherit' });
        await cp(artemisInstalled, target, { recursive: true });
      } else if (id === 'renpy') {
        execFileSync(process.execPath, ['ports/renpy/install.mjs'], { cwd: root, stdio: 'inherit' });
        await cp(renpyInstalled, target, { recursive: true });
      } else {
        execFileSync(process.execPath, ['ports/lib/fetch-engine.mjs', key, '--manifest', ALPHA_MANIFEST,
          '--out', target], { cwd: root, stdio: 'inherit' });
      }
    }
    await assertAlphaStaging(staging, inputs);
    await rm(dest, { recursive: true, force: true });
    await rename(staging, dest);
  } finally {
    await rm(staging, { recursive: true, force: true });
  }
}
