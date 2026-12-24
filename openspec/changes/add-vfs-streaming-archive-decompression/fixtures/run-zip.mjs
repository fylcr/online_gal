import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const tools = resolve(process.env.ARCHIVE_PROBE_TOOLS ?? '.');
const require = createRequire(resolve(tools, 'package.json'));
const { build } = require('esbuild');
const { chromium } = require('playwright');
const { Uint8ArrayReader, Uint8ArrayWriter, ZipWriter } = await import(pathToFileURL(require.resolve('@zip.js/zip.js')));
const vfsMode = process.argv.includes('--vfs');
const bundle = await build({
  entryPoints: { probe: fileURLToPath(new URL(vfsMode ? './zip-vfs-browser.mjs' : './zip-browser.mjs', import.meta.url)) },
  nodePaths: [resolve(tools, 'node_modules')], bundle: true, format: 'esm', splitting: true,
  outdir: 'browser-output', write: false,
});
const scripts = new Map(bundle.outputFiles.map((file) => [`/${file.path.split(/[\\/]/).at(-1)}`, file]));
const sha256 = (data) => createHash('sha256').update(data).digest('hex');
const MiB = 1024 ** 2;
const data = new Uint8Array(72 * MiB);
let seed = 0x93471283;
for (let start = 0; start < data.length; start += 256 * 1024) {
  for (let i = start; i < start + 128 * 1024; i++) {
    seed ^= seed << 13;
    seed ^= seed >>> 17;
    seed ^= seed << 5;
    data[i] = seed & 255;
  }
}
const hash = sha256(data);
const zip = new ZipWriter(new Uint8ArrayWriter(), { useWebWorkers: false });
await zip.add('stored.bin', new Uint8ArrayReader(data), { level: 0 });
await zip.add('deflated.bin', new Uint8ArrayReader(data), { level: 6 });
const plain = await zip.close();
const zip64 = new ZipWriter(new Uint8ArrayWriter(), { zip64: true, useWebWorkers: false });
const password = 'zip-probe-password';
const secret = data.subarray(0, MiB);
await zip64.add('aes.bin', new Uint8ArrayReader(secret), {
  level: 6, zip64: true, password, encryptionStrength: 3,
});
const encrypted = await zip64.close();
const plainEntries = {
  stored: { name: 'stored.bin', size: data.length, rangeHash: sha256(data.subarray(48 * MiB + 53, 48 * MiB + 53 + 96 * 1024)) },
  deflate: { name: 'deflated.bin', size: data.length, hash, rangeHash: sha256(data.subarray(MiB + 53, MiB + 53 + 96 * 1024)) },
};
const aesEntry = { name: 'aes.bin', size: secret.length, hash: sha256(secret), password };
const logs = [];
const remote = createServer((req, res) => {
  const bytes = req.url === '/aes.zip' ? encrypted : plain;
  if (req.url !== '/cors.zip') res.setHeader('Access-Control-Allow-Origin', '*');
  if (req.url !== '/unexposed.zip') res.setHeader('Access-Control-Expose-Headers', 'Content-Range, ETag');
  const version = req.url === '/version.zip' && req.headers.range !== 'bytes=0-0' ? 'v2' : 'v1';
  res.setHeader('ETag', `"zip-probe-${version}"`);
  if (req.url === '/ignored.zip') { res.end('range ignored'); return; }
  const match = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range ?? '');
  if (!match) { res.end(bytes); return; }
  const start = Number(match[1]);
  const end = Number(match[2]);
  if (start > end || end >= bytes.length) { res.writeHead(416).end(); return; }
  logs.push({ offset: start, length: end - start + 1 });
  res.writeHead(206, {
    'Content-Range': `bytes ${start}-${end}/${bytes.length}`, 'Content-Length': String(end - start + 1),
  });
  res.end(bytes.subarray(start, end + 1));
});
const origin = createServer((req, res) => {
  const script = scripts.get(req.url);
  if (script) {
    res.setHeader('Content-Type', 'text/javascript');
    res.end(script.text);
  } else if (req.url === '/plain.zip' || req.url === '/aes.zip') {
    const bytes = req.url === '/plain.zip' ? plain : encrypted;
    res.setHeader('Content-Type', 'application/zip');
    res.end(bytes);
  } else {
    res.setHeader('Content-Type', 'text/html');
    res.end('<!doctype html><title>ZIP byte-range probe</title>');
  }
});
async function start(server) {
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  return `http://127.0.0.1:${server.address().port}`;
}
const [pageOrigin, remoteOrigin] = await Promise.all([start(origin), start(remote)]);
let browser;
try {
  browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH, args: ['--enable-precise-memory-info'] });
  const page = await browser.newPage();
  const requested = [];
  page.on('request', (request) => requested.push(new URL(request.url()).pathname));
  await page.goto(pageOrigin);
  await page.evaluate(() => import('/probe.js').then(() => undefined));
  if (vfsMode) assert.equal(requested.some((path) => /zip-.*\.js$/.test(path)), false, 'eager ZIP decoder request');
  console.log(JSON.stringify({ chromium: browser.version(), bundles: Object.fromEntries([...scripts].map(([key, file]) => [key, file.contents.length])),
    plainArchiveBytes: plain.length, zip64ArchiveBytes: encrypted.length, hashes: { hash, range: plainEntries.stored.rangeHash, aes: aesEntry.hash } }));
  for (const mode of ['blob', 'http']) {
    for (const [file, cases, bytes] of [
      ['plain.zip', [['stored', plainEntries.stored], ['full', plainEntries.deflate], ['cancel', plainEntries.deflate],
        ...(vfsMode ? [['partial', plainEntries.deflate]] : [])], plain],
      ['aes.zip', [['full', aesEntry], ['missing-password', aesEntry], ['wrong-password', aesEntry]], encrypted],
    ]) {
      if (mode === 'blob') await page.evaluate(async (url) => { window.localArchive = await (await fetch(url)).blob(); }, `/${file}`);
      for (const [action, expected] of cases) {
        logs.length = 0;
        const address = `${remoteOrigin}/${file}`;
        const result = await page.evaluate(({ address, size, expected, mode, action }) => window.probeZip(address, size, expected, mode, action),
          { address, size: bytes.length, expected, mode, action });
        const { reads, ...summary } = result;
        if (mode === 'http' && !['cancel', 'partial', 'wrong-password'].includes(action)) {
          assert.deepEqual(logs, reads.map(({ offset, length }) => ({ offset, length })));
        } else if (mode === 'http') {
          const completed = reads.filter(({ received }) => received > 0).map(({ offset, length }) => ({ offset, length }));
          assert.deepEqual(logs.slice(0, completed.length), completed);
        }
        if (file === 'aes.zip') assert.equal(result.zip64, true);
        const fullLog = process.env.ARCHIVE_PROBE_FULL_TRACE === '1';
        console.log(JSON.stringify({ ...summary, ranges: fullLog ? reads : [...reads.slice(0, 4), ...(reads.length > 4 ? [reads.at(-1)] : [])] }));
      }
    }
  }
  if (vfsMode) {
    assert.ok(requested.some((path) => /zip-.*\.js$/.test(path)), 'ZIP decoder chunk never requested');
    const errors = await page.evaluate((url) => window.probeZipErrors(url), remoteOrigin);
    await page.evaluate(async () => { window.localArchive = await (await fetch('/plain.zip')).blob(); });
    const library = await page.evaluate((hash) => window.probeLibrary(hash), plainEntries.stored.rangeHash);
    console.log(JSON.stringify({ errors, library, browserRequests: [...new Set(requested)] }));
  }
} finally {
  await browser?.close();
  origin.close();
  remote.close();
}
