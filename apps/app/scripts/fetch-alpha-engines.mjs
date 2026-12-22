import { execFileSync } from 'node:child_process';
import { cp, mkdir, mkdtemp, rename, rm, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { runtimeAssets, version as ethornellVersion } from '../../../ports/ethornell/release.mjs';
import { fileURLToPath } from 'node:url';
import { installed, version } from '../../../ports/catsystem2/release.mjs';
import { ALPHA_MANIFEST, alphaInputs, assertAlphaStaging } from '../../../ports/lib/alpha-build.mjs';

const root = fileURLToPath(new URL('../../../', import.meta.url));
const dist = join(root, 'dist');
const inputs = await alphaInputs(root);
const dest = join(dist, 'alpha-engines');
// An exact local copy can be reused, including on builders without GitHub connectivity.
// Recheck the full pinned file set before accepting it; never reuse partial or modified inputs.
const reusable = await assertAlphaStaging(dest, inputs).then(() => true, () => false);
if (reusable) {
  console.log('Reusing the verified Alpha engine staging directory');
} else {
  await fetchIntoStaging();
}

async function fetchIntoStaging() {
  await mkdir(dist, { recursive: true });
  const staging = await mkdtemp(join(dist, 'alpha-engines-'));
  try {
    for (const { key, id } of inputs) {
      const target = join(staging, id);
      if (id === 'ethornell') {
        for (const [path, data] of runtimeAssets()) {
          const file = join(target, ethornellVersion, path);
          await mkdir(dirname(file), { recursive: true });
          await writeFile(file, data);
        }
      } else if (id === 'catsystem2') {
        await cp(installed, join(target, version), { recursive: true });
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
