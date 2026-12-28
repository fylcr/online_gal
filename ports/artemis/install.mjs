import { execFileSync } from 'node:child_process';
import { mkdir, mkdtemp, readFile, rm } from 'node:fs/promises';
import { join } from 'node:path';
import { archive, archiveHash, archiveUrl, out, prepareOutput, publish, sha256, verify } from './release.mjs';

await prepareOutput();
if (await verify().then(() => true, () => false)) {
  console.log('Reusing verified Artemis B294 standalone');
} else {
  const work = await mkdtemp(join(out, 'install-'));
  try {
    const path = join(work, archive);
    const stage = join(work, 'standalone');
    await mkdir(stage);
    execFileSync('curl', ['--proto', '=https', '-fsSL', '--retry', '3', '--max-time', '180',
      '-o', path, archiveUrl], { stdio: 'inherit' });
    if (sha256(await readFile(path)) !== archiveHash) throw new Error('Invalid B294 release digest');
    // The digest covers the complete tar, including all member paths and types.
    execFileSync('tar', ['-xzf', archive, '-C', 'standalone'], { cwd: work, stdio: 'inherit' });
    await publish(stage);
  } finally {
    await rm(work, { recursive: true, force: true });
  }
}
