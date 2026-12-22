import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const cwd = fileURLToPath(new URL('../../../', import.meta.url));
const env = { ...process.env, ONLINE_GAL_BUILD_PROFILE: 'alpha' };
execFileSync(process.execPath, ['ports/ethornell/install.mjs'], { cwd, env, stdio: 'inherit' });
execFileSync(process.execPath, ['ports/catsystem2/install.mjs'], { cwd, env, stdio: 'inherit' });
execFileSync(process.execPath, ['apps/app/scripts/fetch-alpha-engines.mjs'], { cwd, env, stdio: 'inherit' });
execFileSync(process.execPath, [process.env.npm_execpath, 'run', 'build'], { cwd, env, stdio: 'inherit' });
