// Build only the source tree next to this script. No precompiled engine input.
import { execFileSync } from 'node:child_process';
import { cp, mkdir, mkdtemp, rm } from 'node:fs/promises';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { files, out, port, prepareOutput, publish } from './release.mjs';

const { values } = parseArgs({ options: {
  cache: { type: 'string' }, offline: { type: 'boolean' }, jobs: { type: 'string', default: '4' },
} });
if (!/^[1-9]\d*$/.test(values.jobs)) throw new Error('Invalid --jobs');
const cache = values.cache ? resolve(values.cache) : join(out, 'downloads');
await prepareOutput();
const work = await mkdtemp(join(out, 'build-'));
try {
  const src = join(port, 'b294');
  const deps = join(work, 'deps');
  const wasm = join(work, 'wasm');
  const stage = join(work, 'standalone');
  const run = (tool, args) => execFileSync(tool, args, { stdio: 'inherit', cwd: work });
  run(process.execPath, [join(src, 'tools/dependencies.mjs'), '--cache', cache, '--dest', deps,
    ...(values.offline ? ['--offline'] : [])]);
  run('emcmake', ['cmake', '-S', src, '-B', wasm, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    '-DARTEMIS_DEPS=' + deps.replaceAll('\\', '/')]);
  run('cmake', ['--build', wasm, '--target', 'artemis', '--parallel', values.jobs]);
  await mkdir(join(stage, 'licenses'), { recursive: true });
  for (const { name } of files) await cp(join(wasm, name), join(stage, name));
  await publish(stage);
  console.log('Verified Artemis B294 standalone build');
} finally {
  await rm(work, { recursive: true, force: true });
}
