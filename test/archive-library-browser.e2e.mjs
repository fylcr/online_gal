// Point ONLINE_GAL_LIBRARY_URL at an Alpha app build or the installed Pages site.
// Use the same ARCHIVE_PROBE_TOOLS, CHROMIUM_PATH and RAR_PROBE_RAR as the OpenSpec fixtures.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

const require = createRequire(resolve(process.env.ARCHIVE_PROBE_TOOLS ?? '.', 'package.json'));
const { path7za } = require('7zip-bin');
const { chromium } = require('playwright');
const rar = process.env.RAR_PROBE_RAR;
assert(rar, 'Set RAR_PROBE_RAR to RAR 6.23 or wsl:/path/to/rar');
const url = process.env.ONLINE_GAL_LIBRARY_URL ?? 'http://127.0.0.1:4321';
const dir = await mkdtemp(join(tmpdir(), 'archive-library-'));
const fixtures = ['sample-zip.zip', 'sample-7z.7z', 'sample-rar4.rar', 'sample-rar5.rar'];
const decoder = /\/(?:zip-codec\.|libarchive[.-]|rar-|sevenzip-)/;
let browser;
try {
  const options = { cwd: dir, stdio: 'pipe', timeout: 30_000 };
  await writeFile(join(dir, '00.txt'), '*define\ngame\n*start\nend\n');
  for (const file of fixtures.slice(0, 2)) execFileSync(path7za, ['a', file, '00.txt'], options);
  for (const version of [4, 5]) {
    const args = ['a', `-ma${version}`, '-cfg-', '-ep', '-idq', `sample-rar${version}.rar`, '00.txt'];
    if (rar.startsWith('wsl:')) execFileSync('wsl.exe', ['--cd', dir, '--exec', rar.slice(4), ...args], options);
    else execFileSync(rar, args, options);
  }
  browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH,
    ...(process.env.BROWSER_PROXY ? { proxy: { server: process.env.BROWSER_PROXY } } : {}) });
  const page = await browser.newPage({ viewport: { width: 390, height: 844 } });
  page.setDefaultTimeout(60_000);
  const decoders = new Set();
  page.on('request', (request) => {
    const path = new URL(request.url()).pathname;
    if (decoder.test(path)) decoders.add(path);
  });
  page.on('pageerror', (error) => console.error(error.message));
  await page.goto(url, { waitUntil: 'domcontentloaded' });
  await page.locator('input[accept=".zip,.7z,.rar"]').waitFor({ state: 'attached' });
  assert.deepEqual([...decoders], [], 'no decoder should load before the first archive');
  const expected = new Map();
  for (const file of fixtures) {
    const name = file.slice(0, file.lastIndexOf('.'));
    await page.getByRole('button', { name: '打开导航菜单' }).click();
    await page.locator('[data-site-menu]').getByRole('button', { name: '添加游戏', exact: true }).click();
    const dialog = page.getByRole('dialog', { name: '添加游戏' });
    const picker = page.waitForEvent('filechooser');
    await dialog.getByRole('button', { name: '本地压缩包' }).click();
    const chooser = await picker;
    assert.equal(chooser.isMultiple(), false);
    await chooser.setFiles(join(dir, file));
    await page.getByText(`已添加「${name}」`, { exact: false }).or(dialog.getByRole('alert')).first().waitFor();
    if (await dialog.getByRole('alert').isVisible()) assert.fail(await dialog.getByRole('alert').innerText());
    const notice = await page.getByText(`已添加「${name}」`, { exact: false }).innerText();
    assert.match(notice, /识别为 ONScripter/);
    const link = page.getByRole('link', { name: `开始 ${name}` });
    const id = new URL(await link.getAttribute('href'), url).searchParams.get('id');
    assert(id);
    expected.set(file, { id, name, hash: createHash('sha256').update(await readFile(join(dir, file))).digest('hex') });
    console.log(file, notice);
  }
  await page.reload({ waitUntil: 'domcontentloaded' });
  for (const [file, { id, name, hash }] of expected) {
    const link = page.getByRole('link', { name: `开始 ${name}` });
    assert.equal(new URL(await link.getAttribute('href'), url).searchParams.get('id'), id);
    const digest = await page.evaluate(async ({ id, file }) => {
      const read = (request) => new Promise((ok, fail) => {
        request.onsuccess = () => ok(request.result);
        request.onerror = () => fail(request.error);
      });
      const db = await read(indexedDB.open('online-gal'));
      try {
        const store = db.transaction('fileIndex').objectStore('fileIndex');
        const blob = await read(store.get(`files\0${id}/${file}`));
        if (!(blob instanceof Blob)) throw new Error('expected the original archive Blob');
        const bytes = await crypto.subtle.digest('SHA-256', await blob.arrayBuffer());
        return Array.from(new Uint8Array(bytes), b => b.toString(16).padStart(2, '0')).join('');
      } finally { db.close(); }
    }, { id, file });
    assert.equal(digest, hash);
  }
  console.log(`Chromium ${browser.version()}: all four archive imports and original Blobs survived reload`);
} finally {
  await browser?.close();
  await rm(dir, { recursive: true, force: true });
}
