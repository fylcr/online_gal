// Exercise the same fixtures over a second origin; no mock fetch implementation.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';

export async function exerciseLinks(page, site, dir, fixtures) {
  const files = new Map(await Promise.all(fixtures.map(async ([f]) => [f, await readFile(join(dir, f))])));
  files.set('collection.zip', await readFile(join(dir, 'collection.zip')));
  files.set('share', Buffer.from('<!doctype html><title>not an archive</title>'));
  const reads = [];
  let afterHead = false;
  const server = createServer((req, res) => {
    const uri = new URL(req.url, 'http://localhost');
    const path = uri.pathname.slice(1);
    const bytes = files.get(uri.searchParams.get('file') ?? path);
    const match = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range ?? '');
    const read = { path, method: req.method, range: req.headers.range, cookie: req.headers.cookie, referrer: req.headers.referer, length: 0 };
    reads.push(read);
    if (path !== 'no-cors') res.setHeader('Access-Control-Allow-Origin', new URL(site).origin);
    const filtered = path === 'sample-zip.zip';
    if (path !== 'hidden' && !filtered) res.setHeader('Access-Control-Expose-Headers', 'Content-Range, ETag');
    if (filtered && bytes && req.method === 'HEAD' && !match && uri.searchParams.get('ticket') === 'fixture-only') {
      afterHead = true;
      return res.writeHead(200, { 'Content-Length': bytes.length }).end();
    }
    if (path === 'whole' || (filtered && afterHead)) {
      afterHead = false;
      read.ignored = true;
      res.writeHead(200, { 'Content-Length': 8000000 });
      res.flushHeaders(); // The client must refuse without waiting for the body.
      return;
    }
    if (path === 'slow') return;
    if (!bytes || !match || uri.searchParams.get('ticket') !== 'fixture-only') return res.writeHead(403).end();
    const start = Number(match[1]), end = Math.min(Number(match[2]), bytes.length - 1);
    if (start > end) return res.writeHead(416).end();
    read.length = end - start + 1;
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
      assert.equal(record.link.validator, i === 0 ? undefined : '"fixture-v1"');
      assert.equal(reads[0]?.range, 'bytes=0-0');
      if (!i) {
        assert.equal(reads[1].method, 'HEAD');
        assert.equal(reads[2].ignored, true);
        assert.equal(reads[3].range, reads[2].range);
        assert.equal(reads[3].length, 1);
      }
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
      assert(reads.every(r => !r.cookie && !r.referrer && (r.length || r.ignored || r.method === 'HEAD')));
      const ranges = reads.filter(r => r.length);
      assert(ranges.length > 1);
      console.log(file, 'remote import bytes', total, 'reopened with', ranges.length, 'range requests');
      await page.goto(site, { waitUntil: 'domcontentloaded' });
      await page.locator('input[accept=".zip,.7z,.rar"]').waitFor({ state: 'attached' });
    }
    // An older version persisted an unknown root for this link. Retry
    // must reuse its ID, add the sibling, and not duplicate either on reimport.
    const link = origin + '/collection.zip?ticket=fixture-only';
    const oldId = await page.evaluate(async link => {
      const read = window.readRequest;
      const db = await read(indexedDB.open('online-gal'));
      try {
        const games = db.transaction('games', 'readwrite').objectStore('games');
        const old = (await read(games.getAll())).find(g => g.source.kind === 'remote-archive');
        old.id = 'g_legacy_collection';
        old.name = 'collection';
        old.source = { kind: 'remote-archive', remoteArchive: { url: link } };
        old.detection = { runtimeId: null, runtimeName: null, confidence: 'none', score: 0,
          availability: 'unknown', evidence: [], alternatives: [], detectedAt: 1 };
        await read(games.put(old, old.id));
        return old.id;
      } finally { db.close(); }
    }, link);
    await page.reload({ waitUntil: 'domcontentloaded' });
    const retry = page.getByRole('button', { name: '重新识别 collection', exact: true });
    await retry.click();
    await page.getByText(/发现 2 个游戏：First、Second/).waitFor();
    const result = await state();
    const games = result.remote.filter(g => g.link.url === link);
    assert.deepEqual(games.map(g => g.name).sort(), ['First', 'Second']);
    assert.equal(games.find(g => g.name === 'First').id, oldId);
    assert.equal(result.count, 0);
    await open();
    await address.fill(link);
    await submit.click();
    await dialog.waitFor({ state: 'hidden' });
    assert.deepEqual(await state(), result);
    for (const game of games) {
      await page.reload({ waitUntil: 'domcontentloaded' });
      await page.locator('a[href="/play?id=' + encodeURIComponent(game.id) + '"]').first().click();
      await page.locator('canvas[aria-label="游戏画面"]').waitFor({ state: 'visible' });
      await page.goto(site, { waitUntil: 'domcontentloaded' });
    }
    console.log('Retried one unrecognized link, reimported without duplicates, reopened and launched both games');
  } finally {
    server.closeAllConnections();
    await new Promise(resolve => server.close(resolve));
  }
}
