import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

// Test the frontend boundary against a v1 adapter contract fixture. The test uses Astro dev,
// where Playwright can replace the client module, not the built worker. Real worker, SW
// lifecycle, signature and producer checks belong to the integrated plugin suite.
const origin = new URL(process.env.ONLINE_GAL_DIAGNOSTICS_URL ?? 'http://127.0.0.1:4358').origin;
const root = fileURLToPath(new URL('../', import.meta.url));
const require = createRequire(resolve(process.env.LIBRARY_BROWSER_TOOLS ?? root, 'package.json'));
const { chromium } = require('playwright');
const browser = await chromium.launch(process.env.CHROMIUM_PATH ? { executablePath: process.env.CHROMIUM_PATH } : {});
const context = await browser.newContext({ viewport: { width: 320, height: 640 }, acceptDownloads: true });
const page = await context.newPage();
page.setDefaultTimeout(10_000);

const fixture = `
  const state = window.__diagFixture = { emit: [], open: [], close: 0, abortPending: 0, clear: 0, mode: 'available' };
  const now = Date.now();
  const event = (source, level, code, at, phase) => ({ v: 1, source, level, code, at, phase, version: '0.0.1-alpha' });
  let events = [
    event('manager', 'info', 'manager-ready', now, 'startup'),
    event('kernel', 'info', 'worker-ready', now - 3000, 'startup'),
    event('krkr2-wasm', 'error', 'engine-start-failed', now - 600000, 'launch'),
    event('onscripter-wasm', 'info', 'engine-started', now - 4000, 'runtime'),
    ...Object.entries({
      token: 'fixture-private-token', url: 'https://example.invalid/?code=fixture-private',
      path: '/fixture-private/game', stack: 'fixture-private stack', save: [1, 'fixture-private-save'],
    }).map(([key, value]) => ({ ...event('manager', 'warn', 'import-failed', now, 'library'), [key]: value })),
    { ...event('kernel', 'error', 'worker-ready', now, 'startup'), code: 'fixture-private error' },
  ];
  export function recordManagerDiagnostic(event) { state.emit.push(event); }
  export function recordManagerReady() { recordManagerDiagnostic({ code: 'manager-ready' }); }
  export function beginEngineDiagnostics() { throw new Error('this frontend fixture does not launch an engine'); }
  export async function openDiagnostics(options = {}) {
    state.open.push(options.install === true);
    if (state.mode === 'disabled') throw new Error('diagnostics-disabled');
    if (state.mode === 'missing' && !options.install) throw new Error('diagnostics-unavailable');
    if (state.mode === 'bad') throw new Error('fixture-private signature exception');
    if (state.mode === 'pending') await new Promise((resolve, reject) => {
      options.signal?.addEventListener('abort', () => { state.abortPending++; reject(new Error('diagnostics-expired')); }, { once: true });
    });
    return {
      snapshot: async () => ({ events, dropped: 0, token: 'fixture-private-token' }),
      clear: async () => { state.clear++; events = []; },
      close: () => { state.close++; },
    };
  }
`;
await context.route('**/src/lib/diagnostics.ts*', (route) => route.fulfill({ contentType: 'text/javascript', body: fixture }));
// Mount the diagnostics component explicitly. The reference frontend has no diagnostics control.
await context.route('**/*', async (route) => {
  if (route.request().resourceType() !== 'document') return route.fallback();
  const response = await route.fetch();
  const body = (await response.text()).replace('</body>', `<script type="module">
    import { mount } from '/@id/svelte';
    import Diagnostics from '/src/components/Diagnostics.svelte';
    const target = document.createElement('div');
    target.style.cssText = 'position:fixed;top:96px;right:16px;z-index:30';
    document.body.append(target);
    mount(Diagnostics, { target });
  </script></body>`);
  await route.fulfill({ response, body });
});
const requests = [];
context.on('request', (request) => requests.push(`${request.method()} ${request.url()} ${request.postData() ?? ''}`));

try {
  await page.goto(`${origin}/`);
  await page.addStyleTag({ content: 'astro-dev-toolbar { display: none !important }' });
  await page.waitForFunction(() => window.__diagFixture?.emit.some(({ code }) => code === 'manager-ready'));
  assert.deepEqual(await page.evaluate(() => window.__diagFixture.open), [], 'no open/install before user action');
  const trigger = page.getByRole('button', { name: '诊断', exact: true });
  const dialog = page.getByRole('dialog', { name: '本页诊断' });
  await trigger.click();
  await dialog.getByText('显示 4 / 4 条记录，已丢弃 6 条。').waitFor();
  assert(await dialog.evaluate((element) => element.matches(':modal')));
  assert.equal(await dialog.locator('li').count(), 4);
  assert.equal(await dialog.locator('time[datetime]').count(), 4);
  assert.doesNotMatch(await dialog.innerText(), /fixture-private/);
  const box = await dialog.locator('.modal-box').boundingBox();
  assert(box && box.x >= 0 && box.x + box.width <= 320 && box.y >= 0 && box.y + box.height <= 640);

  await dialog.getByLabel('来源').selectOption('krkr2-wasm');
  await dialog.getByLabel('级别').selectOption('error');
  await dialog.getByText('显示 1 / 4 条记录，已丢弃 6 条。').waitFor();
  await dialog.getByLabel('时间范围').selectOption(String(5 * 60_000));
  await dialog.getByText('显示 0 / 4 条记录，已丢弃 6 条。').waitFor();
  const downloadPromise = page.waitForEvent('download');
  await dialog.getByRole('button', { name: '下载脱敏 JSON' }).click();
  const download = await downloadPromise;
  assert.equal(download.suggestedFilename(), 'online-gal-diagnostics.json');
  const exported = await readFile(await download.path(), 'utf8');
  assert.doesNotMatch(exported, /fixture-private/);
  const result = JSON.parse(exported);
  assert.deepEqual(Object.keys(result), ['v', 'events', 'dropped']);
  assert.equal(result.v, 1);
  assert.equal(result.events.length, 4, 'export includes all safe events even while filters hide them');
  assert.equal(result.dropped, 6);

  await dialog.getByRole('button', { name: '清空记录' }).click();
  await dialog.getByText(/显示 0 \/ 0 条记录.*已清空/).waitFor();
  await dialog.getByRole('button', { name: '刷新' }).click();
  await dialog.getByText('显示 0 / 0 条记录，已丢弃 0 条。').waitFor();
  await page.keyboard.press('Escape');
  await dialog.waitFor({ state: 'hidden' });
  await page.waitForFunction(() => window.__diagFixture.close === 1);
  assert(await trigger.evaluate((button) => button === document.activeElement));

  const changeMode = (mode) => page.evaluate((mode) => { window.__diagFixture.mode = mode; }, mode);
  await changeMode('pending');
  await trigger.click();
  await page.waitForFunction(() => window.__diagFixture.open.length === 2);
  await dialog.getByRole('button', { name: '关闭诊断', exact: true }).click();
  await page.waitForFunction(() => window.__diagFixture.abortPending === 1);

  await changeMode('disabled');
  await trigger.click();
  await dialog.getByText(/诊断插件已停用/).waitFor();
  assert.equal(await dialog.getByRole('button', { name: '安装诊断插件' }).count(), 0);
  await page.keyboard.press('Escape');

  await changeMode('missing');
  await trigger.click();
  await dialog.getByText(/诊断插件当前不可用/).waitFor();
  assert.deepEqual(await page.evaluate(() => window.__diagFixture.open), [false, false, false, false]);
  await dialog.getByRole('button', { name: '安装诊断插件' }).click();
  await dialog.getByText('显示 0 / 0 条记录，已丢弃 0 条。').waitFor();
  assert.deepEqual(await page.evaluate(() => window.__diagFixture.open), [false, false, false, false, true]);
  await page.keyboard.press('Escape');

  await changeMode('bad');
  await trigger.click();
  await dialog.getByText(/诊断插件当前不可用/).waitFor();
  assert.doesNotMatch(await dialog.innerText(), /fixture-private/);
  await page.keyboard.press('Escape');
  await page.getByRole('heading', { name: '暂无游戏' }).waitFor();

  await page.evaluate(() => {
    Object.defineProperty(window, 'showDirectoryPicker', {
      configurable: true,
      value: async () => { throw new Error('fixture-private picker failure'); },
    });
  });
  await page.getByRole('button', { name: '打开导航菜单' }).click();
  await page.locator('[data-site-menu]').getByRole('button', { name: '添加游戏', exact: true }).click();
  const add = page.getByRole('dialog', { name: '添加游戏' });
  await add.getByRole('button', { name: '本地文件夹' }).click();
  await add.getByRole('alert').getByText(/导入失败.*fixture-private picker failure/).waitFor();
  await page.waitForFunction(() => window.__diagFixture.emit.some(({ code }) => code === 'import-failed'));
  assert.deepEqual(await page.evaluate(() => window.__diagFixture.emit), [{ code: 'manager-ready' }, { code: 'import-failed' }]);
  await add.getByRole('button', { name: '关闭', exact: true }).click();

  await page.goto(`${origin}/play`);
  await page.getByText('游戏不存在').waitFor();
  await trigger.click();
  await dialog.getByText('显示 4 / 4 条记录，已丢弃 6 条。').waitFor();
  assert.equal(await page.locator('[data-site-footer]').count(), 0, 'player still uses its bare shell');

  const id = await page.evaluate(async () => {
    const { getPlatform } = await import('/src/lib/platform.ts');
    const { record } = await getPlatform().importFileList([new File(['not a game'], 'fixture.txt')]);
    return record.id;
  });
  await page.goto(`${origin}/play?id=${encodeURIComponent(id)}`);
  await page.getByText('未识别', { exact: true }).waitFor();
  await page.waitForFunction(() => window.__diagFixture?.emit.length === 3);
  assert.deepEqual(await page.evaluate(() => window.__diagFixture.emit), [
    { code: 'manager-ready' }, { code: 'launch-requested' }, { code: 'launch-failed' },
  ]);
  assert(!requests.some((request) => /fixture-private|\/__plugins\/online-gal\.diagnostics\//.test(request)), 'fixture events are never sent on the network');
  console.log('PASS: diagnostics v1 frontend contract (mobile, filtering, sanitized export, clear, abort/close and unavailable states)');
} finally {
  await browser.close();
}
