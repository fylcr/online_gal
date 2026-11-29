import assert from 'node:assert/strict';
import { readFile, stat } from 'node:fs/promises';
import { createServer } from 'node:http';
import { extname, join, resolve, sep } from 'node:path';
import test from 'node:test';
import { pathToFileURL } from 'node:url';

const { K21_PLAYWRIGHT, K21_CHROMIUM, ALPHA_DIAGNOSTICS_SITE } = process.env;
const plugin = 'online-gal.diagnostics';
const workerPath = `/__plugins/${plugin}/diagnostics-worker.js`;
const mime = { '.html': 'text/html', '.js': 'text/javascript', '.json': 'application/json', '.css': 'text/css', '.svg': 'image/svg+xml' };

async function startSite(site, corrupt = false) {
  const requests = [];
  const server = createServer(async (request, response) => {
    const path = new URL(request.url, 'http://localhost').pathname;
    requests.push(path);
    try {
      let file = resolve(site, decodeURIComponent(path).slice(1));
      if (file !== site && !file.startsWith(`${site}${sep}`)) return response.writeHead(404).end();
      if ((await stat(file)).isDirectory()) file = join(file, 'index.html');
      let bytes = await readFile(file);
      if (corrupt && path.startsWith(`/registry/p/${plugin}/`) && path.endsWith('/diagnostics-worker.js')) {
        bytes = Buffer.concat([bytes, Buffer.from('\n// corrupted test asset\n')]);
      }
      response.writeHead(200, {
        'content-type': mime[extname(file)] ?? 'application/octet-stream', 'cache-control': 'no-store',
        'cross-origin-opener-policy': 'same-origin', 'cross-origin-embedder-policy': 'credentialless',
      });
      response.end(bytes);
    } catch {
      response.writeHead(404).end();
    }
  });
  await new Promise((done, reject) => { server.once('error', reject); server.listen(0, '127.0.0.1', done); });
  return {
    requests, origin: `http://127.0.0.1:${server.address().port}`,
    async close() { server.closeAllConnections(); await new Promise((done) => server.close(done)); },
  };
}

test('real SW and diagnostics worker preserve first paint, early logging, and independent lifecycle', {
  skip: !(K21_PLAYWRIGHT && K21_CHROMIUM && ALPHA_DIAGNOSTICS_SITE) && 'set K21_PLAYWRIGHT, K21_CHROMIUM and ALPHA_DIAGNOSTICS_SITE',
  timeout: 50_000,
}, async (t) => {
  const dir = resolve(ALPHA_DIAGNOSTICS_SITE);
  const fixture = await startSite(dir);
  t.after(() => fixture.close());
  const { chromium } = await import(pathToFileURL(join(K21_PLAYWRIGHT, 'index.mjs')).href);
  const browser = await chromium.launch({ executablePath: K21_CHROMIUM });
  t.after(() => browser.close());
  const context = await browser.newContext({ acceptDownloads: true });
  const page = await context.newPage();
  page.setDefaultTimeout(7500);
  await page.addInitScript(() => {
    window.alphaTimeline = {};
    const register = ServiceWorkerContainer.prototype.register;
    ServiceWorkerContainer.prototype.register = function (...args) {
      window.alphaTimeline.register = performance.now();
      return register.apply(this, args);
    };
    class TimedWorker extends Worker {
      constructor(url, options) {
        if (String(url).endsWith('/diagnostics-worker.js')) window.alphaTimeline.worker = performance.now();
        super(url, options);
      }
    }
    window.Worker = TimedWorker;
  });
  assert.equal((await page.goto(fixture.origin)).fromServiceWorker(), false);
  const trigger = page.getByRole('button', { name: '\u8bca\u65ad', exact: true });
  const panel = page.locator('[data-page-diagnostics]');
  const install = panel.getByRole('button', { name: '\u5b89\u88c5\u8bca\u65ad\u63d2\u4ef6' });
  const exportButton = panel.getByRole('button', { name: '\u4e0b\u8f7d\u8131\u654f JSON' });
  await page.waitForFunction(() => Boolean(navigator.serviceWorker.controller));
  assert(!fixture.requests.some((path) => path.includes(`/p/${plugin}/`)));
  await trigger.click();
  await install.waitFor();
  assert(!fixture.requests.some((path) => path.includes(`/p/${plugin}/`)));
  const workerResponse = page.waitForResponse((response) => new URL(response.url()).pathname === workerPath);
  await install.click();
  const worker = await workerResponse;
  assert(worker.fromServiceWorker());
  assert.equal(worker.headers()['content-security-policy'], "default-src 'none'");
  await exportButton.waitFor();
  const downloaded = page.waitForEvent('download');
  await exportButton.click();
  const { events, dropped } = JSON.parse(await readFile(await (await downloaded).path(), 'utf8'));
  assert(events.some((event) => event.code === 'manager-ready'), 'the first page event predates plugin start');
  assert.equal(dropped, 0);
  const timeline = await page.evaluate(() => ({
    fcp: performance.getEntriesByName('first-contentful-paint')[0].startTime, ...window.alphaTimeline,
  }));
  assert(timeline.fcp <= timeline.register && timeline.register < timeline.worker, JSON.stringify(timeline));
  t.diagnostic(`Edge timeline (ms): ${JSON.stringify(timeline)}`);
  await panel.getByRole('button', { name: '\u6e05\u7a7a\u8bb0\u5f55' }).click();
  await panel.locator('[role=status]').filter({ hasText: /\u5df2\u6e05\u7a7a\u672c\u9875/ }).waitFor();
  const cleared = page.waitForEvent('download');
  await exportButton.click();
  assert.deepEqual(JSON.parse(await readFile(await (await cleared).path(), 'utf8')), { v: 1, events: [], dropped: 0 });
  await page.keyboard.press('Escape');
  await panel.waitFor({ state: 'hidden' });

  await context.setOffline(true);
  assert.equal((await page.reload()).fromServiceWorker(), true);
  await trigger.click();
  await exportButton.waitFor();
  await page.keyboard.press('Escape');
  await context.setOffline(false);
  await page.evaluate((id) => localStorage.setItem(`${id}.disabled`, '1'), plugin);
  await trigger.click();
  await panel.getByRole('status').filter({ hasText: /\u63d2\u4ef6\u5df2\u505c\u7528/ }).waitFor();
  assert.equal(await exportButton.count(), 0);
  await page.keyboard.press('Escape');
  await page.evaluate((id) => localStorage.removeItem(`${id}.disabled`), plugin);
  assert.equal(await page.evaluate(async (id) => (await fetch('/__kernel/api/uninstall', {
    method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ id }),
  })).status, plugin), 200);
  const before = fixture.requests.length;
  await trigger.click();
  await install.waitFor();
  assert(!fixture.requests.slice(before).some((path) => path.includes(`/p/${plugin}/`)));
  await page.keyboard.press('Escape');
  await page.goto(`${fixture.origin}/play/`);
  await page.getByText('\u6e38\u620f\u4e0d\u5b58\u5728', { exact: true }).waitFor();

  const broken = await startSite(dir, true);
  t.after(() => broken.close());
  const cleanContext = await browser.newContext();
  const brokenPage = await cleanContext.newPage();
  await brokenPage.goto(broken.origin);
  await brokenPage.waitForFunction(() => Boolean(navigator.serviceWorker.controller));
  const failedInstall = brokenPage.waitForResponse((response) => response.url().endsWith('/__kernel/api/install'));
  await brokenPage.getByRole('button', { name: '\u8bca\u65ad', exact: true }).click();
  await brokenPage.getByRole('button', { name: '\u5b89\u88c5\u8bca\u65ad\u63d2\u4ef6' }).click();
  assert(!(await failedInstall).ok(), 'kernel rejects an altered worker');
  await brokenPage.getByText(/\u8bca\u65ad\u63d2\u4ef6\u5f53\u524d\u4e0d\u53ef\u7528/).waitFor();
  assert(!broken.requests.includes(workerPath));
});
