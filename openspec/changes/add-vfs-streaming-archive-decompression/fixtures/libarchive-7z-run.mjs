import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdtemp, open, readFile, rm, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const tools = resolve(process.env.ARCHIVE_PROBE_TOOLS ?? join(here, '../../../../../task212-tools'));
const buildDir = resolve(process.env.LIBARCHIVE_7Z_BUILD ?? join(tools, 'libarchive-7z'));
const vfsMode = process.argv.includes('--vfs');
const vfs = resolve(here, '../../../../packages/vfs');
const require = createRequire(join(tools, 'package.json'));
const { build } = require('esbuild');
const { chromium } = require('playwright');
const { path7za } = require('7zip-bin');
const MiB = 1024 ** 2;
const memberSize = 16 * MiB;
const prefixSize = MiB + 123;
const names = ['01-first.bin', '02-middle.bin', '03-late.bin'];
const fullTrace = process.env.ARCHIVE_PROBE_FULL_TRACE === '1';
const hash = (data) => createHash('sha256').update(data).digest('hex');
const print = (result) => console.log(JSON.stringify(result));
const archives = new Map();
const members = new Map();
const requests = [];
let ignoredRanges = 0;
const assets = new Map();

const [wasm, glue, worker, bundle] = vfsMode ? await Promise.all([
  readFile(join(vfs, 'vendor/libarchive-7z/sevenzip.wasm')),
  readFile(join(vfs, 'vendor/libarchive-7z/sevenzip.mjs')),
  build({
    entryPoints: { 'archive-vfs': join(here, 'rar-vfs-browser.mjs'), 'libarchive-worker': join(vfs, 'src/archives/libarchive-worker.ts') },
    outdir: 'browser-output', nodePaths: [join(tools, 'node_modules')], bundle: true, splitting: true, format: 'esm', write: false,
  }).then(({ outputFiles }) => {
    for (const file of outputFiles) assets.set(`/${file.path.split(/[\\/]/).at(-1)}`, ['text/javascript', file.contents]);
    return assets.get('/libarchive-worker.js')[1];
  }),
  Promise.resolve(new Uint8Array()),
]) : await Promise.all([
  readFile(join(buildDir, 'libarchive-7z-probe.wasm')),
  readFile(join(buildDir, 'libarchive-7z-probe.mjs')),
  readFile(join(here, 'libarchive-7z-worker.mjs')),
  build({ entryPoints: [join(here, 'libarchive-7z-browser.mjs')], nodePaths: [join(tools, 'node_modules')],
    format: 'esm', bundle: true, write: false }).then(({ outputFiles }) => outputFiles[0].contents),
]);
assets.set('/vendor/libarchive-7z/sevenzip.wasm', ['application/wasm', wasm]);
assets.set('/libarchive-7z-probe.wasm', ['application/wasm', wasm]);
assets.set('/libarchive-7z-probe.mjs', ['text/javascript', glue]);
assets.set('/libarchive-7z-worker.mjs', ['text/javascript', worker]);
assets.set('/libarchive-7z-browser.mjs', ['text/javascript', bundle]);
assets.set('/', ['text/html', '<!doctype html><title>libarchive 7z feasibility</title>']);

function fill(data, start, length, seed) {
  for (let i = start; i < start + length; i++) {
    seed ^= seed << 13;
    seed ^= seed >>> 17;
    seed ^= seed << 5;
    data[i] = seed & 255;
  }
}

async function fixtures(directory) {
  for (const [index, name] of names.entries()) {
    const data = Buffer.alloc(memberSize);
    for (let stripe = 0; stripe < memberSize / MiB; stripe++) {
      const at = stripe * MiB;
      fill(data, at, 128 * 1024, 0xf1181329 + stripe % 3);
      fill(data, at + 128 * 1024, 128 * 1024, 0xaffe1130 + index * 31 + stripe);
    }
    await writeFile(join(directory, name), data);
    members.set(name, { name, size: memberSize, fullHash: hash(data), prefixHash: hash(data.subarray(0, prefixSize)),
      partialHash: hash(data.subarray(prefixSize, prefixSize + 32768)) });
  }
  const run = (...args) => execFileSync(path7za, args, {
    cwd: directory, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], timeout: 45_000,
  });
  const version = run().match(/^7-Zip[^\r\n]+/m)?.[0];
  assert(version, '7za version not found');
  for (const solid of [false, true]) {
    const name = solid ? 'solid.7z' : 'non-solid.7z';
    run('a', '-t7z', '-m0=LZMA2:d=4m', '-mx=3', '-mmt=1', solid ? '-ms=on' : '-ms=off',
      '-mhc=on', '-mtc=off', '-mta=off', '-mtm=off', name, ...names);
    const listing = run('l', '-slt', name).replaceAll('\r', '');
    const blocks = solid ? 1 : names.length;
    assert.match(listing, /^Method = LZMA2:22$/m);
    assert.match(listing, new RegExp(`^Solid = ${solid ? '\\+' : '-'}$`, 'm'));
    assert.match(listing, new RegExp(`^Blocks = ${blocks}$`, 'm'));
    const blockIds = Array.from(listing.matchAll(/^Block = (\d+)$/gm), ([, id]) => Number(id));
    assert.deepEqual(blockIds, solid ? [0, 0, 0] : [0, 1, 2]);
    const bytes = await readFile(join(directory, name));
    const sha256 = hash(bytes);
    assert.equal(bytes.subarray(0, 6).toString('hex'), '377abcaf271c');
    archives.set(name, { solid, blocks, bytes, sha256, etag: `"${sha256}"` });
  }
  if (vfsMode) {
    const bytes = Buffer.alloc(72 * MiB);
    const name = 'large.bin';
    fill(bytes, 0, 128 * 1024, 0xf1181329);
    fill(bytes, 48 * MiB, 72 * MiB, 0x93471283);
    await writeFile(join(directory, name), bytes);
    members.set(name, { name, size: bytes.length, fullHash: hash(bytes), partialHash: hash(bytes.subarray(prefixSize, prefixSize + 32768)) });
    const additional = [
      ['large.7z', '-m0=LZMA2:d=4m'],
      ['dictionary.7z', '-m0=LZMA2:d=96m:mf=hc4'],
      ['encrypted.7z', '-psecret', '-mhe=on'],
    ];
    for (const [archive, ...args] of additional) {
      run('a', '-t7z', '-mmt=1', '-mtc=off', '-mta=off', '-mtm=off', ...args, archive, name);
      const data = await readFile(join(directory, archive));
      archives.set(archive, { bytes: data, sha256: hash(data), etag: `"${hash(data)}"`, extra: true });
    }
    const prefixName = '00-prefix.bin';
    const prefixFile = await open(join(directory, prefixName), 'w');
    try { await prefixFile.truncate(513 * MiB); }
    finally { await prefixFile.close(); }
    for (const solid of [false, true]) {
      const archive = solid ? 'budget-solid.7z' : 'budget-independent.7z';
      run('a', '-t7z', '-m0=LZMA2:d=4m:mf=hc4', '-mx=1', '-mmt=1', solid ? '-ms=on' : '-ms=off',
        '-mtc=off', '-mta=off', '-mtm=off', archive, prefixName, names[0]);
      const data = await readFile(join(directory, archive));
      const listing = run('l', '-slt', archive).replaceAll('\r', '');
      assert.deepEqual(Array.from(listing.matchAll(/^Block = (\d+)$/gm), ([, id]) => Number(id)), solid ? [0, 0] : [0, 1]);
      archives.set(archive, { bytes: data, sha256: hash(data), etag: `"${hash(data)}"`, extra: true });
    }
    // A multi-threaded LZMA2 encoder inserts dictionary resets in one solid folder.
    // The same distant member in budget-solid.7z has no usable reset.
    const reset = "reset-solid.7z";
    run("a", "-t7z", "-m0=LZMA2:d=4m:mf=hc4:c=8m", "-mx=1", "-mmt=2", "-ms=on",
      "-mtc=off", "-mta=off", "-mtm=off", reset, prefixName, names[0]);
    assert.match(run("l", "-slt", reset), /^Blocks = 1\r?$/m);
    const resetData = await readFile(join(directory, reset));
    archives.set(reset, { bytes: resetData, sha256: hash(resetData), etag: `"${hash(resetData)}"`, extra: true });
    const damaged = Buffer.from(archives.get('non-solid.7z').bytes);
    damaged[Math.floor(damaged.length / 6)] ^= 0xff;
    archives.set('damaged.7z', { bytes: damaged, sha256: hash(damaged), etag: `"${hash(damaged)}"`, extra: true });
  }
  return version;
}

function send(res, type, bytes) {
  res.writeHead(200, { 'Content-Type': type, 'Content-Length': Buffer.byteLength(bytes) }).end(bytes);
}

const origin = createServer((req, res) => {
  const asset = assets.get(req.url);
  if (asset) return send(res, ...asset);
  const archive = archives.get(req.url.slice(1));
  if (archive) return send(res, 'application/x-7z-compressed', archive.bytes);
  res.writeHead(404).end();
});

const remote = createServer((req, res) => {
  if (req.url === '/ignores-range.7z') {
    assert.match(req.headers.range, /^bytes=/);
    ignoredRanges++;
    res.writeHead(200, { 'Access-Control-Allow-Origin': '*', 'Content-Length': memberSize });
    res.flushHeaders(); // Hold the body back so the browser must reject the headers first.
    return;
  }
  const archive = archives.get(req.url.slice(1));
  if (!archive) return res.writeHead(404).end();
  const { bytes, etag } = archive;
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Expose-Headers', 'Content-Range, ETag');
  const match = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range ?? '');
  const [offset, end] = (match?.slice(1) ?? []).map(Number);
  if (!match || offset > end || end >= bytes.length) {
    requests.push({ status: 416 });
    return res.writeHead(416).end();
  }
  const length = end - offset + 1;
  requests.push({ status: 206, offset, length });
  res.writeHead(206, {
    'Content-Range': `bytes ${offset}-${end}/${bytes.length}`,
    'Content-Length': length, 'Cache-Control': 'no-store', ETag: etag,
  }).end(bytes.subarray(offset, end + 1));
});

async function listen(server) {
  await new Promise((resolveListen, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolveListen);
  });
  return `http://127.0.0.1:${server.address().port}`;
}

function sum(phases, metric) {
  return Object.values(phases).reduce((total, phase) => total + phase[metric], 0);
}

const directory = await mkdtemp(join(buildDir, 'fixtures-'));
let browser;
let cases = 0;
try {
  const generator = await fixtures(directory);
  const [originUrl, remoteUrl] = await Promise.all([listen(origin), listen(remote)]);
  const executablePath = process.env.CHROMIUM_PATH ?? (process.env.LOCALAPPDATA && join(process.env.LOCALAPPDATA,
    'ms-playwright/chromium_headless_shell-1248/chrome-headless-shell-win64/chrome-headless-shell.exe'));
  browser = await chromium.launch({ executablePath });
  const page = await browser.newPage();
  const resources = [];
  page.on('request', (request) => resources.push(new URL(request.url()).pathname));
  await page.goto(originUrl);
  if (vfsMode) {
    await page.evaluate(() => import('/archive-vfs.js').then(() => undefined));
    assert(!resources.some((path) => /libarchive-worker|\.wasm$/i.test(path)), 'archive decoder loaded before use');
  }
  print({ chromium: browser.version(), crossOriginIsolated: await page.evaluate(() => crossOriginIsolated),
    generator, wasmBytes: wasm.length, glueBytes: glue.length, workerBytes: worker.length, consumerBytes: bundle.length,
    prefixSize, members: [...members.values()],
    archives: [...archives].map(([name, { solid, blocks, bytes, sha256 }]) => ({ name, solid, blocks, bytes: bytes.length, sha256 })) });
  for (const [file, { bytes, etag, solid, extra }] of archives) {
    if (vfsMode) {
      const range = { offset: prefixSize, length: 32768 };
      const tests = extra ? {
        'large.7z': [['index'], ['buffer-limit', 'large.bin'], ['partial', 'large.bin'], ['extract', 'large.bin']],
        'dictionary.7z': [['extract', 'large.bin', /dictionary exceeds the 64 MiB limit/]],
        'encrypted.7z': [['index', undefined, /encrypted|password/i]],
        'budget-independent.7z': [['partial', names[0]]],
        "reset-solid.7z": [["pages", names[0]]],
        'budget-solid.7z': [['partial', names[0], /decode work budget exceeded/]],
        'damaged.7z': [['extract', names[0], /CRC|decompress|decoder|corrupt/i]],
      }[file] : [['index'], ...names.slice(1).flatMap((name) => [['extract', name], ['partial', name], ['cancel', name]])];
      for (const source of ['blob', 'http']) {
        if (source === 'blob') await page.evaluate(async (path) => {
          const bytes = await (await fetch(path)).blob();
          const padded = new Blob([new Uint8Array(131123), bytes, new Uint8Array(17)]);
          window.rarBlob = padded.slice(131123, 131123 + bytes.size);
        }, `/${file}`);
        for (const [action, target, expectedError] of tests) {
          requests.length = 0;
          const { operations, ...result } = await page.evaluate((input) => window.probeRarVfs(input),
            { source, name: 'without-extension', url: `${remoteUrl}/${file}`, action, target, range });
          const reads = operations.map(({ offset, length }) => ({ status: 206, offset, length }));
          // Packet batches may reach the server in a different order.
          const ordered = rows => [...rows].sort((a, b) => a.offset - b.offset || a.length - b.length);
          assert.deepEqual(ordered(requests), source === "http" ? ordered([{ status: 206, offset: 0, length: 1 }, ...reads]) : []);
          const readBytes = reads.reduce((total, { length }) => total + length, 0);
          print({ file, source, action, target, readBytes, reads: reads.length, ...result,
            operations: fullTrace ? operations : operations.slice(0, 5) });
          if (expectedError) assert.match(result.error, expectedError);
          else if (action === 'buffer-limit') assert.match(result.error, /archive member buffer budget exceeded/);
          else {
            assert.equal(result.error, undefined, `${file} ${source} ${action}`);
            if (action === 'index') {
              const expected = extra ? ['large.bin'] : names;
              assert.deepEqual(result.entries, expected.map((name) => ({ name, size: members.get(name).size })));
              if (!extra) assert(readBytes < bytes.length / 8);
            } else if (action === 'cancel') {
              assert(result.cancelled);
              assert.equal(result.reopened, members.get(target).partialHash);
            } else if (action === "pages") {
              const original = await readFile(join(directory, target));
              const expected = Buffer.concat(result.pages.map(([at, n]) => original.subarray(at, at + n)));
              assert.equal(result.output.bytes, expected.length);
              assert.equal(result.output.sha256, hash(expected));
              assert(result.cancelled && reads.every(r => r.length <= 65536));
            } else if (action === 'partial') {
              assert.equal(result.output.bytes, range.length);
              assert.equal(result.output.sha256, members.get(target).partialHash);
              if (file === 'large.7z') assert(readBytes < bytes.length / 8);
            } else {
              assert.equal(result.output.bytes, members.get(target).size);
              assert.equal(result.output.sha256, members.get(target).fullHash);
              assert(result.output.peakBlockBytes <= 1024 ** 2);
            }
          }
          cases++;
        }
        await page.evaluate(() => { delete window.rarBlob; });
      }
      continue;
    }
    let blobResults;
    for (const source of ['blob', 'http']) {
      if (source === 'blob') {
        blobResults = new Map();
        await page.evaluate(async (path) => {
          const raw = await (await fetch(path)).blob();
          const padded = new Blob([new Uint8Array(131123), raw, new Uint8Array(17)]);
          window.probeBlob = padded.slice(131123, 131123 + raw.size);
        }, `/${file}`);
      }
      let fullReadBytes;
      for (const [target, limit] of [[undefined, undefined], ...names.slice(1).flatMap((name) => [
        [name, undefined], [name, prefixSize],
      ])]) {
        requests.length = 0;
        const action = !target ? 'index' : limit ? 'partial' : 'full';
        const url = `${remoteUrl}/${file}`;
        const result = await page.evaluate(async ({ source, url, size, etag, target, limit, fullTrace }) => {
          const { runProbe } = await import('/libarchive-7z-browser.mjs');
          return runProbe({ blob: source === 'blob' ? window.probeBlob : undefined, url, size, etag, target, fullTrace }, limit);
        }, { source, url, size: bytes.length, etag, target, limit, fullTrace });
        const reads = sum(result.phases, 'reads');
        const readBytes = sum(result.phases, 'bytes');
        const serverBytes = requests.reduce((total, row) => total + row.length, 0);
        if (source === 'http') {
          assert.equal(requests.length, reads);
          assert.equal(serverBytes, readBytes);
          assert(requests.every(({ status }) => status === 206));
          if (fullTrace) {
            const callbackReads = result.operations.filter(({ type }) => type === 'read');
            assert.deepEqual(requests.map(({ offset, length }) => [offset, length]),
              callbackReads.map(({ offset, length }) => [offset, length]));
          }
          assert.deepEqual(result.phases, blobResults.get(`${target}/${action}`));
        } else {
          assert.equal(requests.length, 0);
          blobResults.set(`${target}/${action}`, result.phases);
        }
        assert.equal(result.version, 'libarchive 3.8.5');
        assert.equal(result.lzmaVersion, '5.8.1');
        assert.equal(result.freeStatus, 0);
        assert(result.peakReadBytes <= 64 * 1024);
        assert(result.peakInputScratchBytes <= 64 * 1024 + Number(source === 'http'));
        assert(result.allocPeakBytes < memberSize);
        if (!target) {
          assert.equal(result.completion, 'index-eof');
          assert.deepEqual(result.entries, names.map((name) => ({ name, size: memberSize })));
          assert.equal(result.deliveredBytes, 0);
          assert(readBytes < bytes.length / 10);
        } else {
          assert.deepEqual(result.entry, { name: target, size: memberSize });
          assert.equal(result.consumedBytes, limit ?? memberSize);
          assert(result.blocks > 1);
          assert(result.peakOutputBlockBytes <= 1024 ** 2);
          if (limit) {
            assert.equal(result.completion, 'cancelled');
            assert.equal(result.sha256, members.get(target).prefixHash);
            assert(result.deliveredBytes >= limit && result.deliveredBytes < limit + result.peakOutputBlockBytes);
            assert(readBytes < fullReadBytes);
          } else {
            assert.equal(result.completion, 'entry-eof');
            assert.equal(result.deliveredBytes, memberSize);
            assert.equal(result.sha256, members.get(target).fullHash);
            fullReadBytes = readBytes;
          }
          if (!solid) assert(readBytes < bytes.length / 2);
        }
        cases++;
        print({ file, source, action, target, reads, readBytes, serverReads: requests.length, serverBytes, ...result });
      }
      await page.evaluate(() => { delete window.probeBlob; });
    }
  }
  await assert.rejects(page.evaluate(async ({ url, size }) => {
    if (window.probeRarVfs) return window.probeRarVfs({ source: 'http', name: 'ignored.7z', url, action: 'index' });
    const { runProbe } = await import('/libarchive-7z-browser.mjs');
    return runProbe({ url, size });
  }, { url: remoteUrl + '/ignores-range.7z', size: archives.get('non-solid.7z').bytes.length }),
  vfsMode ? /HTTP.*200|Range.*200/i : /Invalid HTTP range response \(200\)/);
  assert.equal(ignoredRanges, 1);
  print({ passed: cases, rejectedHttp200BeforeBody: true });
} finally {
  await browser?.close();
  await Promise.all([origin, remote].map((server) => new Promise((resolveClose) => {
    server.close(resolveClose);
    server.closeAllConnections();
  })));
  await rm(directory, { recursive: true, force: true });
}
