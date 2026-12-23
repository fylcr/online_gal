import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const cwd = fileURLToPath(new URL('../../../', import.meta.url));
const env = { ...process.env, ONLINE_GAL_BUILD_PROFILE: 'alpha' };
execFileSync(process.execPath, ['ports/ethornell/install.mjs'], { cwd, env, stdio: 'inherit' });
execFileSync(process.execPath, ['ports/catsystem2/install.mjs'], { cwd, env, stdio: 'inherit' });
execFileSync(process.execPath, ['apps/app/scripts/fetch-alpha-engines.mjs'], { cwd, env, stdio: 'inherit' });
const packageManager = process.env.npm_execpath;
if (!packageManager) throw new Error('the package manager executable path is unavailable');
const packageManagerIsScript = /\.(?:c?js|mjs)$/i.test(packageManager);
execFileSync(
  packageManagerIsScript ? process.execPath : packageManager,
  packageManagerIsScript ? [packageManager, 'run', 'build'] : ['run', 'build'],
  { cwd, env, stdio: 'inherit' },
);
