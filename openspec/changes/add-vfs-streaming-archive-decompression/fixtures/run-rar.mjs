// With the build documented in rar-probe.c and RAR 6.23, run from the checkout:
// ARCHIVE_PROBE_TOOLS=/path/to/tools RAR_PROBE_BUILD=/path/to/build RAR_PROBE_RAR=/path/to/rar node <this file>
// RAR_PROBE_RAR also accepts wsl:/path/to/rar on Windows. Install playwright, esbuild, and @noble/hashes in tools.
// CHROMIUM_PATH overrides the default task 212 headless shell. ARCHIVE_PROBE_FULL_TRACE=1 prints every callback.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdtemp, open, readFile, rm, utimes, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const tools = resolve(process.env.ARCHIVE_PROBE_TOOLS ?? '.');
const vfsMode = process.argv.includes('--vfs');
const buildDir = process.env.RAR_PROBE_BUILD;
const rar = process.env.RAR_PROBE_RAR;
assert((vfsMode || buildDir) && rar, 'Set RAR_PROBE_RAR and, for the standalone probe, RAR_PROBE_BUILD.');
const require = createRequire(join(tools, 'package.json'));
const { build } = require('esbuild');
const { chromium } = require('playwright');
const fromHere = (path) => fileURLToPath(new URL(path, import.meta.url));
const [glue, wasm, output] = vfsMode ? await Promise.all([
  readFile(fromHere('../../../../packages/vfs/vendor/libarchive/rar.mjs')),
  readFile(fromHere('../../../../packages/vfs/vendor/libarchive/rar.wasm')),
  build({
    entryPoints: {
      'rar-vfs': fromHere('./rar-vfs-browser.mjs'),
      'libarchive-worker': fromHere('../../../../packages/vfs/src/archives/libarchive-worker.ts'),
    },
    nodePaths: [join(tools, 'node_modules')], bundle: true, format: 'esm', splitting: true,
    outdir: 'browser-output', write: false,
  }),
]) : await Promise.all([
  readFile(join(buildDir, 'rar-probe.mjs')),
  readFile(join(buildDir, 'rar-probe.wasm')),
  build({
    entryPoints: [fromHere('./rar-browser.mjs')],
    nodePaths: [join(tools, 'node_modules')], external: ['/rar-probe.mjs'],
    bundle: true, format: 'esm', write: false,
  }),
]);
const scripts = new Map(vfsMode ? output.outputFiles.map((file) => [`/${file.path.split(/[\\/]/).at(-1)}`, file.contents]) : []);
const bundle = vfsMode ? scripts.get('/libarchive-worker.js') : output.outputFiles[0].contents;

const MiB = 1024 ** 2;
const seekOffset = (vfsMode ? 68 : 4) * MiB + 53;
const seekLength = 32 * 1024;
const stored = '00-stored.bin';
const compressed = ['01-first.bin', '02-middle.bin', '03-late.bin'];
const sha256 = (data) => createHash('sha256').update(data).digest('hex');
const archives = new Map();
const raw = new Map();
const requests = [];
const print = (result) => console.log(JSON.stringify(result));

function fill(bytes, seed) {
  for (let i = 0; i < bytes.length; i++) {
    seed ^= seed << 13;
    seed ^= seed >>> 17;
    seed ^= seed << 5;
    bytes[i] = seed & 255;
  }
}

async function generateFixtures(directory) {
  const binaries = new Map([[stored, Buffer.alloc((vfsMode ? 72 : 5) * MiB)]]);
  fill(binaries.get(stored), 0x93471283);
  for (const [index, name] of compressed.entries()) {
    const data = Buffer.alloc(9 * MiB);
    for (let offset = 0; offset < data.length; offset += MiB) {
      // Common bytes and entry-specific noise. A solid dictionary can reuse the common bytes across files.
      fill(data.subarray(offset, offset + 192 * 1024), 0xf1181329 + offset / MiB % 3);
      fill(data.subarray(offset + 192 * 1024, offset + 288 * 1024), 0xaffe1130 + index * 31 + offset / MiB);
    }
    binaries.set(name, data);
  }
  const timestamp = new Date('2020-01-01T00:00:00Z');
  for (const [name, data] of binaries) {
    const path = join(directory, name);
    await writeFile(path, data);
    await utimes(path, timestamp, timestamp);
    raw.set(name, { name, size: data.length, sha256: sha256(data), partialHash: sha256(data.subarray(MiB + 53, MiB + 53 + seekLength)) });
  }
  const storedData = binaries.get(stored);
  raw.get(stored).rangeHash = sha256(storedData.subarray(seekOffset, seekOffset + seekLength));

  function runRar(args) {
    const options = { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], timeout: 30_000 };
    return rar.startsWith('wsl:')
      ? execFileSync('wsl.exe', ['--cd', directory, '--exec', rar.slice(4), ...args], options)
      : execFileSync(rar, args, { ...options, cwd: directory });
  }
  const version = /^RAR [\d.]+/m.exec(runRar(['-?']))?.[0];
  assert.equal(version, 'RAR 6.23');
  for (const format of [4, 5]) {
    for (const solid of [false, true]) {
      const file = `rar${format}-${solid ? 'solid' : 'plain'}.rar`;
      const common = ['a', `-ma${format}`, '-cfg-', '-ep', '-ts-', '-idq', '-md4m', ...(format === 5 ? ['-qo-'] : [])];
      if (!solid) runRar([...common, '-m0', '-s-', file, stored]);
      runRar([...common, '-m3', solid ? '-s' : '-s-', ...(solid ? ['-ds'] : []), file, ...compressed]);
      const bytes = await readFile(join(directory, file));
      const magic = format === 4 ? '526172211a0700' : '526172211a070100';
      assert.equal(bytes.subarray(0, magic.length / 2).toString('hex'), magic);
      archives.set(file, { format, solid, bytes });
    }
  }
  if (vfsMode) {
    const prefix = '00-prefix.bin';
    const file = await open(join(directory, prefix), 'w');
    try { await file.truncate(513 * MiB); }
    finally { await file.close(); }
    for (const solid of [false, true]) {
      const name = solid ? 'budget-solid.rar' : 'budget-independent.rar';
      runRar(['a', '-ma5', '-cfg-', '-ep', '-ts-', '-idq', '-md4m', '-qo-', '-m1',
        solid ? '-s' : '-s-', '-ds', name, prefix, compressed[0]]);
      archives.set(name, { format: 5, solid, bytes: await readFile(join(directory, name)), budgetCase: true });
    }
  }
  return version;
}

function send(res, type, bytes) {
  res.writeHead(200, { 'Content-Type': type, 'Content-Length': bytes.length }).end(bytes);
}

const origin = createServer((req, res) => {
  if (req.url === '/') return send(res, 'text/html', '<!doctype html><title>RAR byte-range probe</title>');
  if (scripts.has(req.url)) return send(res, 'text/javascript', scripts.get(req.url));
  if (req.url === '/vendor/libarchive/rar.wasm' && vfsMode) return send(res, 'application/wasm', wasm);
  if (req.url === '/rar-worker.mjs') return send(res, 'text/javascript', bundle);
  if (req.url === '/rar-probe.mjs') return send(res, 'text/javascript', glue);
  if (req.url === '/rar-probe.wasm') return send(res, 'application/wasm', wasm);
  const archive = archives.get(req.url.slice(1));
  if (archive) return send(res, 'application/vnd.rar', archive.bytes);
  res.writeHead(404).end();
});

const remote = createServer((req, res) => {
  const archive = archives.get(req.url.slice(1));
  if (!archive) return res.writeHead(404).end();
  const { bytes } = archive;
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Expose-Headers', 'Content-Range');
  const match = /^bytes=(\d+)-(\d+)$/.exec(req.headers.range ?? '');
  const [offset, end] = (match?.slice(1) ?? []).map(Number);
  if (!match || offset > end || end >= bytes.length) {
    requests.push({ status: 416, range: req.headers.range });
    return res.writeHead(416).end();
  }
  const length = end - offset + 1;
  requests.push({ offset, length });
  res.writeHead(206, {
    'Content-Range': `bytes ${offset}-${end}/${bytes.length}`, 'Content-Length': length, 'Cache-Control': 'no-store',
  }).end(bytes.subarray(offset, end + 1));
});

async function start(server) {
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  return `http://127.0.0.1:${server.address().port}`;
}

function summarize(operations) {
  const phases = {};
  for (const { phase, type, length } of operations) {
    const metrics = phases[phase] ??= { reads: 0, bytes: 0, seeks: 0, skips: 0 };
    if (type === 'read') {
      metrics.reads++;
      metrics.bytes += length;
    } else {
      metrics[`${type}s`]++;
    }
  }
  return phases;
}

const summarizeTrace = (operations) => process.env.ARCHIVE_PROBE_FULL_TRACE === '1' ? operations : operations.slice(0, 4);
const directory = await mkdtemp(join(tools, 'rar-fixtures-'));
let browser;
try {
  const generator = await generateFixtures(directory);
  const [pageOrigin, remoteOrigin] = await Promise.all([start(origin), start(remote)]);
  const executablePath = process.env.CHROMIUM_PATH ?? (process.env.LOCALAPPDATA && join(process.env.LOCALAPPDATA,
    'ms-playwright/chromium_headless_shell-1248/chrome-headless-shell-win64/chrome-headless-shell.exe'));
  browser = await chromium.launch({ executablePath, args: ['--enable-precise-memory-info'] });
  const page = await browser.newPage();
  const resources = [];
  page.on('request', (request) => resources.push(new URL(request.url()).pathname));
  await page.goto(pageOrigin);
  if (vfsMode) {
    await page.evaluate(() => import('/rar-vfs.js').then(() => undefined));
    assert(!resources.some((path) => /libarchive-worker|\.wasm$/i.test(path)), 'RAR decoder loaded before use');
  }
  print({
    chromium: browser.version(), generator, glueBytes: glue.length, wasmBytes: wasm.length, workerBytes: bundle.length,
    raw: [...raw.values()], fixtures: [...archives].map(([name, { bytes }]) => ({ name, bytes: bytes.length, sha256: sha256(bytes) })),
  });
  for (const [file, { format, solid, bytes, budgetCase }] of archives) {
    const cases = budgetCase ? [['partial', compressed[0]]] : [
      ['index'], ['extract', compressed[1]], ['extract', compressed[2]], ...(!solid ? [['seek', stored]] : []),
      ...(vfsMode && (format !== 4 || !solid) ? [['partial', compressed[2]], ['cancel', compressed[2]],
        ...(!solid ? [['buffer-limit', stored]] : [])] : []),
    ];
    for (const source of ['blob', 'http']) {
      // The same-origin GET creates the local Blob. Only the subsequent slice callbacks are measured.
      if (source === 'blob') {
        await page.evaluate(async (url) => { window.rarBlob = await (await fetch(url)).blob(); }, `/${file}`);
      }
      for (const [action, target] of cases) {
        requests.length = 0;
        if (vfsMode) {
          const range = { offset: action === 'seek' ? seekOffset : MiB + 53, length: seekLength };
          const result = await page.evaluate((input) => window.probeRarVfs(input),
            { source, url: `${remoteOrigin}/${file}`, action, target, range });
          const { operations, ...summary } = result;
          assert.deepEqual(requests, source === 'http'
            ? [{ offset: 0, length: 1 }, ...operations.map(({ offset, length }) => ({ offset, length }))] : []);
          const { output, error } = summary;
          const trace = summarizeTrace(operations);
          print({ file, source, action, target, ...summary, phases: summarize(operations.map((item) => ({ type: 'read', ...item }))), trace });
          if (budgetCase) {
            if (solid) assert.match(error, /decode work budget exceeded/);
            else {
              assert.equal(error, undefined);
              assert.equal(output.bytes, seekLength);
              assert.equal(output.sha256, raw.get(target).partialHash);
            }
          } else if (format === 4 && solid) {
            assert.match(error, /solid RAR4 archives are unsupported/);
          } else if (action === 'buffer-limit') {
            assert.match(error, /archive member buffer budget exceeded/);
          } else {
            assert.equal(error, undefined, `${file} ${source} ${action}`);
            const expected = raw.get(target);
            assert.deepEqual(result.entries, (solid ? compressed : [stored, ...compressed]).map((name) => ({ name, size: raw.get(name).size })));
            if (action === 'index') {
              assert(operations.reduce((sum, { length }) => sum + length, 0) < bytes.length / 8);
            } else if (action === 'seek' || action === 'partial') {
              assert.equal(output.bytes, seekLength);
              assert.equal(output.sha256, action === 'seek' ? expected.rangeHash : expected.partialHash);
              if (action === 'seek') assert(operations.reduce((sum, { length }) => sum + length, 0) < bytes.length / 8);
            } else if (action === 'cancel') {
              assert(result.cancelled);
              assert.equal(result.reopened, expected.partialHash);
            } else {
              assert.equal(output.bytes, expected.size);
              assert.equal(output.sha256, expected.sha256);
              assert(output.peakBlockBytes < output.bytes);
            }
          }
          continue;
        }
        const result = await page.evaluate((input) => new Promise((resolve, reject) => {
          const worker = new Worker('/rar-worker.mjs', { type: 'module' });
          const finish = (callback, value) => {
            clearTimeout(timer);
            worker.terminate();
            callback(value);
          };
          const timer = setTimeout(() => finish(reject, new Error('RAR probe timed out')), 30_000);
          worker.onmessage = ({ data }) => finish(resolve, data);
          worker.onerror = ({ message }) => finish(reject, new Error(message));
          worker.postMessage({ ...input, blob: input.source === 'blob' ? window.rarBlob : undefined });
        }), { source, url: `${remoteOrigin}/${file}`, archiveBytes: bytes.length, action, target });
        const { operations, ...summary } = result;
        assert(!result.failure, result.failure);
        const reads = operations.filter(({ type }) => type === 'read');
        assert.deepEqual(requests, source === 'http' ? reads.map(({ offset, length }) => ({ offset, length })) : []);
        const movements = operations.filter(({ type }) => type !== 'read');
        const readSample = [...reads.slice(0, 3), ...(reads.length > 3 ? [reads.at(-1)] : [])];
        print({ file, source, action, target, ...summary, phases: summarize(operations),
          operations: process.env.ARCHIVE_PROBE_FULL_TRACE === '1' ? operations : [...readSample, ...movements] });
        assert.equal(result.version, 'libarchive 3.8.5');
        if (format === 4 && solid) {
          assert.match(result.error, /^index \(-30\): RAR solid archive support unavailable\.$/);
          assert.deepEqual(result.entries.map(({ name }) => name), [compressed[0]]);
          continue;
        }
        if (format === 5 && action === 'seek') {
          assert.match(result.error, /^seek \(-30\):/);
          assert.equal(result.entrySeek, -30);
          assert.equal(result.output.bytes, 0);
          assert(!movements.some(({ type }) => type === 'seek'));
          continue;
        }
        assert.equal(result.error, undefined, `${file} ${source} ${action}`);
        if (action === 'index') {
          const names = solid ? compressed : [stored, ...compressed];
          assert.deepEqual(result.entries, names.map((name) => ({ name, size: raw.get(name).size })));
          if (!solid) assert(reads.reduce((total, { length }) => total + length, 0) < bytes.length);
        } else if (action === 'seek') {
          assert.equal(result.output.bytes, seekLength);
          assert.equal(result.output.sha256, raw.get(stored).rangeHash);
          assert(movements.some(({ type, offset }) => type === 'seek' && offset >= seekOffset));
          assert(reads.reduce((total, { length }) => total + length, 0) < bytes.length);
        } else {
          assert.equal(result.output.bytes, raw.get(target).size);
          assert.equal(result.output.sha256, raw.get(target).sha256);
          assert(result.output.blocks > 1);
          assert(result.output.peakCopiedBytes < result.output.bytes);
        }
      }
    }
  }
} finally {
  await browser?.close();
  await Promise.all([origin, remote].map((server) => new Promise((resolve) => server.close(resolve))));
  await rm(directory, { recursive: true, force: true });
}
