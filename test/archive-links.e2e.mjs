// Exercise the same fixtures over a second origin; no mock fetch implementation.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';

export async function exerciseLinks(page, site, dir, fixtures) {
  const files = new Map(await Promise.all(fixtures.map(async ([f]) => [f, await readFile(join(dir, f))])));
  files.set('share', Buffer.from('<!doctype html><title>not an archive</title>'));
  const reads = [];
  const server = createServer((req, res) => {
    const uri = new URL(req.url, 'http://localhost');
    const path = uri.pathname.slice(1);
    const bytes = files.get(uri.searchParams.get('file') ?? path);
    const match = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range ?? '');
    reads.push({ path, range: req.headers.range, cookie: req.headers.cookie, referrer: req.headers.referer });
    if (path !== 'no-cors') res.setHeader('Access-Control-Allow-Origin', new URL(site).origin);
    if (path !== 'hidden') res.setHeader('Access-Control-Expose-Headers', 'Content-Range, ETag');
    if (path === 'whole') {
      res.writeHead(200, { 'Content-Length': 8000000 });
      res.flushHeaders(); // The client must refuse without waiting for the body.
      return;
    }
    if (path === 'slow') return;
    if (!bytes || !match || uri.searchParams.get('ticket') !== 'fixture-only') return res.writeHead(403).end();
    const start = Number(match[1]), end = Number(match[2]);
    if (start > end || end >= bytes.length) return res.writeHead(416).end();
    reads.at(-1).length = end - start + 1;
    res.writeHead(206, { 'Content-Range': 'bytes ' + start + '-' + end + '/' + bytes.length,
      'Content-Length': end - start + 1, ETag: '"fixture-v1"' });
    res.end(bytes.subarray(start, end + 1));
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  const origin = 'http://127.0.0.1:' + server.address().port;
  const dialog = page.getByRole('dialog', { name: '添加游戏' });
  const address = dialog.getByLabel('压缩包直链');
  const submit = dialog.getByRole('button', { name: '从直链添加' });
  const open = async () => {
    await page.getByRole('button', { name: '打开导航菜单' }).click();
    await page.locator('[data-site-menu]').getByRole('button', { name: '添加游戏', exact: true }).click();
    await address.waitFor();
  };
  const state = () => page.evaluate(async () => {
    const read = window.readRequest;
    const db = await read(indexedDB.open('online-gal'));
    try {
      const tx = db.transaction(['games', 'fileIndex']);
      const [games, count] = await Promise.all([read(tx.objectStore('games').getAll()), read(tx.objectStore('fileIndex').count())]);
      return { count, local: games.filter(g => g.source.kind === 'archive').map(g => g.id),
        remote: games.filter(g => g.source.kind === 'remote-archive').map(g => ({ id: g.id, name: g.name, link: g.source.remoteArchive })) };
    } finally { db.close(); }
  });
  try {
    const before = await state();
    await open();
    for (const [value, hint] of [['javascript:void(0)', /HTTP/], [origin + '/whole', /206/],
      [origin + '/hidden?file=sample-zip.zip&ticket=fixture-only', /Content-Range/], [origin + '/expired', /过期/],
      [origin + '/share?ticket=fixture-only', /分享页/], [origin + '/no-cors?file=sample-zip.zip&ticket=fixture-only', /CORS/]]) {
      await address.fill(value);
      await submit.click();
      await dialog.getByRole('alert').filter({ hasText: hint }).waitFor({ timeout: 5000 });
    }
    await address.fill(origin + '/slow');
    await submit.click();
    await dialog.getByRole('button', { name: '取消读取' }).click();
    await submit.waitFor();
    assert.deepEqual(await state(), before);
    for (const [i, [file]] of fixtures.entries()) {
      if (i) await open();
      const link = origin + '/' + (i === 1 ? 'download?file=' + file + '&' : file + '?') + 'ticket=fixture-only';
      reads.length = 0;
      await address.fill(link + '#ignored');
      await submit.click();
      await dialog.waitFor({ state: 'hidden' }).catch(async e => { throw Error(await dialog.innerText(), { cause: e }); });
      const result = await state();
      assert.equal(result.count, 0);
      assert.deepEqual(result.local, before.local);
      assert.equal(result.remote.length, i + 1);
      const record = result.remote.find(g => g.link.url === link);
      assert(record);
      assert.equal(record.link.size, files.get(file).length);
      assert.equal(record.link.validator, '"fixture-v1"');
      assert.equal(reads[0]?.range, 'bytes=0-0');
      const total = reads.reduce((n, r) => n + r.length, 0);
      assert(total > 0 && total < record.link.size);
      assert(!(await page.locator('body').innerText()).includes('fixture-only'));
      if (!i) {
        await open();
        await address.fill(link);
        await submit.click();
        await dialog.waitFor({ state: 'hidden' });
        assert.deepEqual(await state(), result);
      }
      await page.reload({ waitUntil: 'domcontentloaded' });
      reads.length = 0;
      const card = page.locator('a[href="/play?id=' + encodeURIComponent(record.id) + '"]').first();
      assert.match(await card.innerText(), /直链/);
      await card.click();
      await page.locator('canvas[aria-label="游戏画面"]').waitFor({ state: 'visible' });
      assert(reads.length > 1 && reads.every(r => r.length && !r.cookie && !r.referrer));
      console.log(file, 'remote import bytes', total, 'reopened with', reads.length, 'range requests');
      await page.goto(site, { waitUntil: 'domcontentloaded' });
      await page.locator('input[accept=".zip,.7z,.rar"]').waitFor({ state: 'attached' });
    }
  } finally {
    server.closeAllConnections();
    await new Promise(resolve => server.close(resolve));
  }
}
