// Point ONLINE_GAL_LIBRARY_URL at a cross-origin isolated Alpha build or installed Pages site.
// Use ARCHIVE_PROBE_TOOLS, CHROMIUM_PATH and RAR_PROBE_RAR as in the OpenSpec fixtures.
import assert from 'node:assert/strict';
import { exerciseLinks } from './archive-links.e2e.mjs';
import { execFileSync } from 'node:child_process';
import { copyFile, mkdir, mkdtemp, rm, stat, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

const require = createRequire(resolve(process.env.ARCHIVE_PROBE_TOOLS ?? '.', 'package.json'));
const { path7za } = require('7zip-bin');
const { chromium } = require('playwright');
const rar = process.env.RAR_PROBE_RAR;
assert(rar, 'Set RAR_PROBE_RAR to RAR 6.23 or wsl:/path/to/rar');
const url = new URL('/library', process.env.ONLINE_GAL_LIBRARY_URL ?? 'http://127.0.0.1:4321').href;
const dir = await mkdtemp(join(tmpdir(), 'archive-library-'));
// Set ARCHIVE_TEST_WRAPPED=1 to exercise a single enclosing game directory.
const wrapped = process.env.ARCHIVE_TEST_WRAPPED === '1';
const root = wrapped ? join(dir, 'Sample') : dir;
const members = wrapped ? ['Sample'] : ['00.txt', 'default.ttf'];
const fixtures = [
  ['sample-zip.zip', 'handle'], ['sample-7z.7z', 'prompt'],
  ['sample-rar4.rar', 'input'], ['sample-rar5.rar', 'uncloneable'],
];
const decoder = /\/(?:zip-codec\.|libarchive[.-]|rar-|sevenzip-|protected-7z[.-]|7zz-|unrar[.-])/;
let browser;
try {
  const options = { cwd: dir, stdio: 'pipe', timeout: 60_000 };
  if (wrapped) await mkdir(root);
  await copyFile(process.env.ARCHIVE_TEST_FONT ?? 'apps/app/dist/engines/ethornell/pre-release/NotoSansJP-Variable.ttf',
    join(root, 'default.ttf'));
  await writeFile(join(root, '00.txt'), '*define\ngame\n*start\nbg "#2a92ce",1\nwait 30000\nend\n');
  for (const [file] of fixtures.slice(0, 2)) execFileSync(path7za, ['a', file, ...members], options);
  for (const version of [4, 5]) {
    const args = ['a', `-ma${version}`, '-cfg-', '-idq', `sample-rar${version}.rar`, ...members];
    if (rar.startsWith('wsl:')) execFileSync('wsl.exe', ['--cd', dir, '--exec', rar.slice(4), ...args], options);
    else execFileSync(rar, args, options);
  }
  browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH,
    ...(process.env.BROWSER_PROXY ? { proxy: { server: process.env.BROWSER_PROXY } } : {}) });
  const page = await browser.newPage({ viewport: { width: 390, height: 844 } });
  page.setDefaultTimeout(30_000);
  const decoders = new Set();
  page.on('request', (request) => {
    const path = new URL(request.url()).pathname;
    if (decoder.test(path)) decoders.add(path);
  });
  page.on('pageerror', (error) => console.error(error.message));
  await page.addInitScript(() => {
    // Only the fixture setup writes to OPFS: these real, cloneable handles stand in for the OS picker.
    Object.defineProperty(window, 'showOpenFilePicker', { configurable: true, get: () => {
      if (sessionStorage.mode === 'input') return undefined;
      return async ({ multiple }) => {
        if (multiple || !navigator.userActivation.isActive) throw new Error('expected single-file user gesture');
        const disk = await navigator.storage.getDirectory();
        return [await disk.getFileHandle(sessionStorage.file)];
      };
    } });
    FileSystemHandle.prototype.queryPermission = async ({ mode }) => {
      if (mode !== 'read') throw new Error('expected read-only permission');
      return sessionStorage.permission ?? 'granted';
    };
    FileSystemHandle.prototype.requestPermission = async ({ mode }) => {
      if (mode !== 'read' || !navigator.userActivation.isActive) throw new Error('expected read-only user gesture');
      return sessionStorage.permission = sessionStorage.decision;
    };
    const put = IDBObjectStore.prototype.put;
    IDBObjectStore.prototype.put = function (value, ...keys) {
      if (this.name === 'fileIndex' || value instanceof Blob) {
        throw new DOMException('Failed to write blobs (IOError)', 'DataError');
      }
      if (value?.source?.archive?.handle && sessionStorage.mode === 'uncloneable') {
        throw new DOMException('handle cannot be cloned', 'DataCloneError');
      }
      return put.call(this, value, ...keys);
    };
    window.readBytes = 0;
    window.readRequest = (request) => new Promise((ok, fail) => {
      request.onsuccess = () => ok(request.result);
      request.onerror = () => fail(request.error);
    });
    File.prototype.slice = function (...args) {
      const slice = Blob.prototype.slice.apply(this, args);
      if (this.name === sessionStorage.file) window.readBytes += slice.size;
      return slice;
    };
    for (const method of ['arrayBuffer', 'stream', 'text']) {
      File.prototype[method] = function (...args) {
        if (this.name === sessionStorage.file) throw new Error('whole-file read during archive access');
        return Blob.prototype[method].apply(this, args);
      };
    }
  });
  await page.goto(url, { waitUntil: 'domcontentloaded' });
  await page.locator('input[accept=".zip,.7z,.rar"]').waitFor({ state: 'attached' });
  assert.deepEqual([...decoders], [], 'no decoder should load before the first archive');
  const expected = new Map();
  for (const [file, mode] of fixtures) {
    const name = file.slice(0, file.lastIndexOf('.'));
    if (mode !== 'input') {
      const seed = await page.evaluateHandle(() => Object.assign(document.createElement('input'), { type: 'file' }));
      await seed.setInputFiles(join(dir, file));
      await seed.evaluate(async (input) => {
        const [file] = input.files;
        const disk = await navigator.storage.getDirectory();
        const handle = await disk.getFileHandle(file.name, { create: true });
        const writer = await handle.createWritable();
        await writer.write(file);
        await writer.close();
      });
      await seed.dispose();
    }
    await page.evaluate(({ file, mode }) => {
      Object.assign(sessionStorage, { file, mode });
      window.readBytes = 0;
    }, { file, mode });
    await page.getByRole('button', { name: '打开导航菜单' }).click();
    await page.locator('[data-site-menu]').getByRole('button', { name: '添加游戏', exact: true }).click();
    const dialog = page.getByRole('dialog', { name: '添加游戏' });
    const picker = mode === 'input' ? page.waitForEvent('filechooser') : null;
    await dialog.getByRole('button', { name: '本地压缩包' }).click();
    if (picker) {
      const chooser = await picker;
      assert.equal(chooser.isMultiple(), false);
      await chooser.setFiles(join(dir, file));
    }
    await page.getByText(`已添加「${name}」`, { exact: false }).or(dialog.getByRole('alert')).first().waitFor();
    if (await dialog.getByRole('alert').isVisible()) assert.fail(await dialog.getByRole('alert').innerText());
    const notice = await page.getByText(`已添加「${name}」`, { exact: false }).innerText();
    assert.match(notice, /识别为 ONScripter/);
    const linked = mode === 'handle' || mode === 'prompt';
    assert.equal(notice.includes('重新选择原压缩包'), !linked);
    const link = page.getByRole('link', { name: `开始 ${name}` });
    const id = new URL(await link.getAttribute('href'), url).searchParams.get('id');
    assert(id);
    const size = (await stat(join(dir, file))).size;
    const bytes = await page.evaluate(() => window.readBytes);
    console.log(file, mode, `import read ${bytes}/${size} bytes`);
    assert(bytes > 0 && bytes < size, 'detection must only read slices of the original archive');
    expected.set(file, { id, name, size, linked, mode });
  }
  if (wrapped) {
    // Simulate upgrading from a version that stored a negative engine detection.
    for (const [file, { id, name, mode }] of expected) {
      await page.evaluate(async ({ id, file, mode }) => {
        Object.assign(sessionStorage, { file, mode });
        const read = window.readRequest;
        const db = await read(indexedDB.open('online-gal'));
        try {
          const tx = db.transaction(['games', 'saves'], 'readwrite');
          const games = tx.objectStore('games');
          const game = await read(games.get(id));
          game.detection = { runtimeId: null, runtimeName: null, confidence: 'none', score: 0,
            availability: 'unknown', evidence: [], alternatives: [], detectedAt: 1 };
          await read(games.put(game, id));
          await read(tx.objectStore('saves').put({ gameId: id, slot: 0 }, `${id}\u00000000`));
        } finally { db.close(); }
      }, { id, file, mode });
      await page.reload({ waitUntil: 'domcontentloaded' });
      const retry = page.getByRole('button', { name: `重新识别 ${name}`, exact: true });
      await retry.waitFor();
      const link = page.getByRole('link', { name: `开始 ${name}` });
      assert.equal(await link.count(), 0);
      if (mode === 'input') {
        const pick = async (path) => {
          const event = page.waitForEvent('filechooser');
          await retry.click();
          await (await event).setFiles(join(dir, path));
        };
        await pick(fixtures[0][0]);
        await page.getByText(/重新识别失败.*请选择原压缩包/).waitFor();
        await pick(file);
      } else await retry.click();
      await link.waitFor();
      assert.equal(new URL(await link.getAttribute('href'), url).searchParams.get('id'), id);
      assert.equal(await retry.count(), 0);
    }
  }
  await page.reload({ waitUntil: 'domcontentloaded' });
  for (const [file, { id, name, size, linked, mode }] of expected) {
    const link = page.getByRole('link', { name: `开始 ${name}` });
    assert.equal(new URL(await link.getAttribute('href'), url).searchParams.get('id'), id);
    const result = await page.evaluate(async ({ id, file, mode }) => {
      Object.assign(sessionStorage, { file, mode, permission: mode === 'prompt' ? 'prompt' : 'granted' });
      const read = window.readRequest;
      const db = await read(indexedDB.open('online-gal'));
      try {
        const tx = db.transaction(['games', 'fileIndex', 'saves']);
        const [record, copies, count, save] = await Promise.all([
          read(tx.objectStore('games').get(id)), read(tx.objectStore('fileIndex').count()),
          read(tx.objectStore('games').count()), read(tx.objectStore('saves').get(`${id}\u00000000`)),
        ]);
        const { handle, ...meta } = record.source.archive;
        return { kind: record.source.kind, meta, linked: handle instanceof FileSystemFileHandle, copies, count, save };
      } finally { db.close(); }
    }, { id, file, mode });
    assert.deepEqual(result, { kind: 'archive', meta: { name: file, size }, linked, copies: 0,
      count: expected.size, save: wrapped ? { gameId: id, slot: 0 } : undefined });
    await link.click();
    await page.waitForURL((target) => target.searchParams.get('id') === id);
    const alert = page.getByRole('alert');
    if (mode === 'prompt') {
      const grant = page.getByRole('button', { name: '重新授权' });
      await page.evaluate(() => { sessionStorage.decision = 'denied'; });
      await grant.click();
      await alert.filter({ hasText: '未获得读取权限' }).waitFor();
      await page.evaluate(() => { sessionStorage.decision = 'granted'; });
      await grant.click();
    } else if (!linked) {
      await alert.filter({ hasText: file }).waitFor();
      const select = page.getByRole('button', { name: '重选压缩包' });
      if (mode === 'input') {
        const choose = async (path) => {
          const event = page.waitForEvent('filechooser');
          await select.click();
          await (await event).setFiles(join(dir, path));
        };
        await choose(fixtures[0][0]);
        await alert.filter({ hasText: '恢复压缩包失败' }).waitFor();
        await choose(file);
      } else await select.click();
    }
    const canvas = page.locator('canvas[aria-label="游戏画面"]');
    await canvas.or(alert.filter({ hasText: '启动失败' })).first().waitFor({ state: 'attached' });
    await canvas.waitFor({ state: 'visible' }).catch(async (error) => {
      throw new Error(`${file}: ${await page.locator('body').innerText()}`, { cause: error });
    });
    assert(await page.evaluate(() => window.readBytes > 0), 'player must reopen the selected archive');
    console.log(file, 'reopened and launched');
    await page.goto(url, { waitUntil: 'domcontentloaded' });
  }
  console.log(`Chromium ${browser.version()}: four archive imports and launches without storing archive Blobs`);
  if (process.env.ARCHIVE_TEST_LINKS === '1') {
    for (const title of ['First', 'Second']) {
      const folder = join(dir, 'Collection', 'Wrapped', title);
      await mkdir(folder, { recursive: true });
      for (const member of ['00.txt', 'default.ttf']) await copyFile(join(root, member), join(folder, member));
    }
    await writeFile(join(dir, 'Collection', 'Wrapped', 'readme.txt'), 'Two games');
    execFileSync(path7za, ['a', 'collection.zip', 'Collection'], options);
    await exerciseLinks(page, url, dir, fixtures);
  }
} finally {
  await browser?.close();
  await rm(dir, { recursive: true, force: true });
}
