// Run against a cross-origin isolated Alpha build. Same tool paths as archive-library-browser.e2e.mjs.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { copyFile, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

const tools = createRequire(resolve(process.env.ARCHIVE_PROBE_TOOLS ?? '.', 'package.json'));
const { path7za } = tools('7zip-bin');
const { chromium } = tools('playwright');
const { BlobWriter, SplitDataWriter, Uint8ArrayReader, ZipWriter } =
  createRequire(new URL('../packages/vfs/package.json', import.meta.url))('@zip.js/zip.js');
const site = process.env.ONLINE_GAL_LIBRARY_URL ?? 'http://127.0.0.1:4321';
const rar = process.env.RAR_PROBE_RAR;
assert(rar);
const dir = await mkdtemp(join(tmpdir(), 'archive-sets-'));
const password = 'only in this fixture';
const members = ['00.txt', 'default.ttf'];
const files = new Map();
const ranges = [];
const server = createServer((req, res) => {
  const name = new URL(req.url, 'http://localhost').pathname.slice(1);
  const data = files.get(name);
  const range = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range ?? '');
  if (!data || !range || req.headers.cookie || req.headers.referer) return res.writeHead(400).end();
  const start = Number(range[1]), end = Number(range[2]);
  if (start > end || end >= data.length) return res.writeHead(416).end();
  ranges.push({ name, length: end - start + 1 });
  res.writeHead(206, { 'Access-Control-Allow-Origin': new URL(site).origin,
    'Access-Control-Expose-Headers': 'Content-Range, ETag', ETag: '"sample"',
    'Content-Range': `bytes ${start}-${end}/${data.length}`, 'Content-Length': end - start + 1 });
  res.end(data.subarray(start, end + 1));
});

async function makeSamples() {
  await copyFile(process.env.ARCHIVE_TEST_FONT ?? 'apps/app/dist/engines/ethornell/pre-release/NotoSansJP-Variable.ttf', join(dir, 'default.ttf'));
  await writeFile(join(dir, '00.txt'), '*define\ngame\n*start\nbg "#2a92ce",1\nwait 30000\nend\n');
  const options = { cwd: dir, stdio: 'pipe', timeout: 60000 };
  const disks = [];
  async function* volumes() {
    while (true) {
      const disk = new BlobWriter();
      disks.push(disk);
      yield disk;
    }
  }
  const writer = new ZipWriter(new SplitDataWriter(volumes(), 2 * 1024 * 1024), { useWebWorkers: false });
  for (const name of members) {
    await writer.add(name, new Uint8ArrayReader(await readFile(join(dir, name))), { password, level: 0 });
  }
  await writer.close();
  for (const [i, disk] of disks.entries()) {
    const suffix = i === disks.length - 1 ? 'zip' : `z${String(i + 1).padStart(2, '0')}`;
    await writeFile(join(dir, `zip-game.${suffix}`), new Uint8Array(await (await disk.getData()).arrayBuffer()));
  }
  execFileSync(path7za, ['a', '-mhe=on', '-ms=off', '-mx=1', '-p' + password, '-v2m', 'seven-game.7z', ...members], options);
  for (const version of [4, 5]) {
    const args = ['a', `-ma${version}`, '-cfg-', '-idq', '-m1', '-v2m', '-hp' + password, `rar${version}-game.rar`, ...members];
    if (rar.startsWith('wsl:')) execFileSync('wsl.exe', ['--cd', dir, '--exec', rar.slice(4), ...args], options);
    else execFileSync(rar, args, options);
  }
  for (const name of await readdir(dir)) {
    if (!members.includes(name)) files.set(name, await readFile(join(dir, name)));
  }
}

let browser;
try {
  await makeSamples();
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  const origin = 'http://127.0.0.1:' + server.address().port;
  browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH,
    ...(process.env.BROWSER_PROXY ? { proxy: { server: process.env.BROWSER_PROXY } } : {}) });
  const page = await browser.newPage({ viewport: { width: 390, height: 844 } });
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.addInitScript(() => {
    window.showOpenFilePicker = async ({ multiple }) => {
      if (!multiple || !navigator.userActivation.isActive) throw Error('expected volume picker gesture');
      const dir = await navigator.storage.getDirectory();
      return Promise.all(window.names.map(name => dir.getFileHandle(name)));
    };
    FileSystemHandle.prototype.queryPermission = async () => 'granted';
  });
  await page.goto(site, { waitUntil: 'domcontentloaded' });
  await page.locator('#game-archive-password').waitFor({ state: 'attached' });
  assert(await page.evaluate(() => crossOriginIsolated));
  for (const remote of [false, true]) for (const game of ['zip-game', 'seven-game', 'rar4-game', 'rar5-game']) {
    const names = [...files.keys()].filter(name => name.startsWith(game + '.')).sort().reverse();
    assert(names.length > 1, game);
    await page.getByRole('button', { name: '打开导航菜单' }).click();
    await page.locator('[data-site-menu]').getByRole('button', { name: '添加游戏', exact: true }).click();
    const dialog = page.getByRole('dialog', { name: '添加游戏' });
    const submit = dialog.getByRole('button', { name: remote ? '从直链添加' : '本地分卷' });
    if (remote) {
      await dialog.getByLabel('压缩包直链').fill(names.map(name => `${origin}/${name}?sample=1`).join('\n'));
    } else {
      const input = await page.evaluateHandle(() => Object.assign(document.createElement('input'), { type: 'file', multiple: true }));
      await input.setInputFiles(names.map(name => join(dir, name)));
      await input.evaluate(async input => {
        const dir = await navigator.storage.getDirectory();
        window.names = [];
        for (const file of input.files) {
          const handle = await dir.getFileHandle(file.name, { create: true });
          const writer = await handle.createWritable();
          await writer.write(file);
          await writer.close();
          window.names.push(file.name);
        }
      });
      await input.dispose();
    }
    const secret = dialog.getByLabel('压缩包密码');
    const alert = dialog.getByRole('alert');
    await submit.click();
    await alert.waitFor();
    assert.match(await alert.innerText(), /密码|password/i);
    await secret.fill('intentionally wrong');
    await submit.click();
    await alert.waitFor();
    assert.match(await alert.innerText(), /密码|password/i);
    assert(!(await alert.innerText()).includes('intentionally wrong'));
    ranges.length = 0;
    await secret.fill(password);
    await submit.click();
    await dialog.waitFor({ state: 'hidden' }).catch(async error => { throw Error(await dialog.innerText(), { cause: error }); });
    const imported = ranges.reduce((n, r) => n + r.length, 0);
    if (remote) assert(imported > 0 && imported < names.reduce((n, file) => n + files.get(file).length, 0));
    const id = await page.evaluate(async ({ remote, game, password, names }) => {
      const read = req => new Promise((ok, fail) => { req.onsuccess = () => ok(req.result); req.onerror = () => fail(req.error); });
      const db = await read(indexedDB.open('online-gal'));
      try {
        const tx = db.transaction(['games', 'fileIndex']);
        const [games, count] = await Promise.all([read(tx.objectStore('games').getAll()), read(tx.objectStore('fileIndex').count())]);
        if (count || JSON.stringify([games, localStorage, sessionStorage]).includes(password)) throw Error('persisted archive or password');
        const record = games.find(g => g.name === game && g.source.kind === (remote ? 'remote-archive' : 'archive'));
        if (!record?.source.encrypted || !record.detection.runtimeId) throw Error('incorrect archive detection');
        const parts = remote ? record.source.remoteArchive.urls : record.source.archive.parts;
        if (parts.length !== names.length || (!remote && !parts.every(p => p.handle))) throw Error('incomplete set');
        return record.id;
      } finally { db.close(); }
    }, { remote, game, password, names });
    await page.reload({ waitUntil: 'domcontentloaded' });
    await page.locator(`a[href="/play?id=${encodeURIComponent(id)}"]`).first().click();
    const prompt = page.locator('#player-archive-password');
    assert.equal(await prompt.inputValue(), '');
    await prompt.fill(password);
    ranges.length = 0;
    await page.getByRole('button', { name: '启动游戏' }).click();
    await page.locator('canvas[aria-label="游戏画面"]').waitFor({ state: 'visible' }).catch(async error => {
      throw Error(`${game}: ${await page.locator('body').innerText()}`, { cause: error });
    });
    if (remote) assert(ranges.length > names.length && ranges.every(r => r.length <= 65536));
    console.log(game, remote ? 'HTTP' : 'local', names.length, 'volumes; launched', remote ? { imported, requests: ranges.length } : '');
    await page.goto(site, { waitUntil: 'domcontentloaded' });
  }
  assert.deepEqual(errors, []);
} finally {
  await browser?.close();
  server.closeAllConnections();
  server.close();
  await rm(dir, { recursive: true, force: true });
}
