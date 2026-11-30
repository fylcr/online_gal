import { execFileSync } from 'node:child_process';
import { mkdir, mkdtemp, rename, rm } from 'node:fs/promises';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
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
      execFileSync(process.execPath, ['ports/lib/fetch-engine.mjs', key, '--manifest', ALPHA_MANIFEST,
        '--out', join(staging, id)], { cwd: root, stdio: 'inherit' });
    }
    await assertAlphaStaging(staging, inputs);
    await rm(dest, { recursive: true, force: true });
    await rename(staging, dest);
  } finally {
    await rm(staging, { recursive: true, force: true });
  }
}
