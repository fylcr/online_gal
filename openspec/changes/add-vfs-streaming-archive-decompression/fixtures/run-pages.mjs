import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { createServer } from 'node:http';
import { copyFile, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { join, extname, resolve } from 'node:path';
import { constants } from 'node:fs';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2);
const fromHere = (path) => fileURLToPath(new URL(path, import.meta.url));
const root = fromHere('../../../../');
const dist = resolve(args.find((arg) => !arg.startsWith('--')) ?? join(root, 'dist/site'));
const tools = resolve(process.env.ARCHIVE_PROBE_TOOLS ?? '.');
const rar = process.env.RAR_PROBE_RAR;
assert(rar, 'Set RAR_PROBE_RAR to RAR 6.23 (native path or wsl:/path).');
const require = createRequire(join(tools, 'package.json'));
const { path7za } = require('7zip-bin');
const { chromium } = require('playwright');
const mime = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };
const caseFiles = ['sample.zip', 'sample.7z', 'sample4.rar', 'sample5.rar'];
const testData = Buffer.from('streamed archive smoke fixture\n'.repeat(8192));
const offset = 17123;
const length = 237;
const isDecoder = (path) => /\/(?:zip-codec[.-]|libarchive[.-]|rar[.-]|sevenzip[.-])/i.test(path);
const resp = new Map();
const server = createServer(async (request, response) => {
  const path = new URL(request.url, 'http://localhost').pathname;
  const file = resolve(dist, `.${path.endsWith('/') ? `${path}index.html` : path}`);
  try {
    const headers = { 'Content-Type': mime[extname(file)] ?? 'application/octet-stream', 'X-Content-Type-Options': 'nosniff' };
    response.writeHead(200, headers).end(await readFile(file));
  } catch {
    response.statusCode = 404;
    response.end();
  }
});

const directory = await mkdtemp(join(tmpdir(), 'archive-pages-'));
let browser;
try {
  if (args.includes('--build')) {
    const page = join(root, 'apps/app/src/pages/archive-smoke.astro');
    await copyFile(fromHere('./archive-smoke.astro'), page, constants.COPYFILE_EXCL);
    try {
      const { status, error } = spawnSync('npm run build:pages -- --phase=site', {
        cwd: root, stdio: 'inherit', shell: true,
      });
      if (error) throw error;
      assert.equal(status, 0, 'Pages candidate build failed');
    } finally {
      await rm(page);
    }
  }
  const registry = JSON.parse(await readFile(join(dist, 'registry/index.json'), 'utf8'));
  const packageDir = join(dist, 'registry', registry.plugins['online-gal.manager'].path);
  const manifest = JSON.parse(await readFile(join(packageDir, 'mf-manifest.json'), 'utf8'));
  const decoderEntries = manifest.files.filter(({ path }) => isDecoder(`/${path}`));
  assert(decoderEntries.some(({ path }) => path.includes('/zip-codec.')));
  assert(decoderEntries.some(({ path }) => path.includes('/libarchive-worker-')));
  assert(decoderEntries.some(({ path }) => path.includes('/rar-') && path.endsWith('.wasm')));
  assert(decoderEntries.some(({ path }) => path.includes('/sevenzip-') && path.endsWith('.wasm')));
  for (const { path, lazy } of decoderEntries) assert.equal(lazy, true, `${path} must be lazy`);
  for (const path of [
    'archive-licenses/zip-LICENSE.txt', 'archive-licenses/rar/libarchive-NOTICES.txt',
    'archive-licenses/7z/libarchive-NOTICES.txt', 'archive-licenses/7z/XZ-COPYING.0BSD.txt',
  ]) {
    assert((await readFile(join(dist, path))).length > 0, `${path} must ship at the site root`);
    assert(manifest.files.some((file) => file.path === path && file.lazy), `${path} must ship in the manager`);
  }
  await writeFile(join(directory, 'game.txt'), testData);
  const options = { cwd: directory, stdio: 'pipe', timeout: 30_000 };
  execFileSync(path7za, ['a', '-tzip', '-mx=5', caseFiles[0], 'game.txt'], options);
  execFileSync(path7za, ['a', '-t7z', '-m0=LZMA2:d=4m', caseFiles[1], 'game.txt'], options);
  for (const version of [4, 5]) {
    const args = ['a', `-ma${version}`, '-cfg-', '-ep', '-idq', '-m3', '-md4m', `sample${version}.rar`, 'game.txt'];
    if (rar.startsWith('wsl:')) execFileSync('wsl.exe', ['--cd', directory, '--exec', rar.slice(4), ...args], options);
    else execFileSync(rar, args, options);
  }
  await new Promise((done) => server.listen(0, '127.0.0.1', done));
  const origin = `http://127.0.0.1:${server.address().port}`;
  browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH, headless: true });
  const page = await browser.newPage({ serviceWorkers: 'block' });
  page.on('response', (response) => resp.set(new URL(response.url()).pathname,
    { status: response.status(), type: response.headers()['content-type'] }));
  await page.goto(`${origin}/archive-smoke/`);
  await page.waitForFunction(() => document.documentElement.dataset.archiveSmokeReady === 'true');
  assert(![...resp.keys()].some(isDecoder), 'decoder requested before opening an archive');
  for (const [index, file] of caseFiles.entries()) {
    const before = new Set(resp.keys());
    const result = await page.evaluate(({ input, offset, length }) => new Promise((resolve, reject) => {
      window.dispatchEvent(new CustomEvent('online-gal-archive-smoke', { detail: {
        blob: new Blob([Uint8Array.from(input)]), path: 'game.txt', offset, length,
        resolve: ({ format, bytes }) => resolve({ format, bytes: Array.from(bytes) }), reject,
      } }));
    }), { input: [...await readFile(join(directory, file))], offset, length });
    assert.equal(result.format, ['zip', '7z', 'rar', 'rar'][index]);
    assert.deepEqual(Buffer.from(result.bytes), testData.subarray(offset, offset + length));
    const assets = [...resp].filter(([path]) => !before.has(path) && isDecoder(path));
    assert(assets.every(([, { status, type }]) => status === 200 && type));
    console.log(JSON.stringify({ file, format: result.format, assets }));
  }
  for (const name of ['rar', 'sevenzip']) {
    assert([...resp].some(([path, { type }]) => path.includes(`/${name}-`) && path.endsWith('.wasm') && type === 'application/wasm'));
  }
  assert([...resp.keys()].some((path) => path.includes('/libarchive-worker-')));
  console.log(`Chromium ${browser.version()} passed ${caseFiles.length} archive decodes`);
} finally {
  await browser?.close();
  server.close();
  await rm(directory, { recursive: true, force: true });
}
