import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { execFile } from 'node:child_process';
import { mkdtemp, readFile, rm, stat, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { promisify } from 'node:util';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const tools = resolve(process.env.ARCHIVE_PROBE_TOOLS ?? 'D:/online_gal/.test/task212-tools');
const require = createRequire(resolve(tools, 'package.json'));
const { build } = require('esbuild');
const { chromium } = require('playwright');
const { path7za } = require('7zip-bin');
const sevenZipPackage = require('7z-wasm/package.json');
const execFileAsync = promisify(execFile);
const MiB = 1024 ** 2;
const payloadMiB = Number.parseInt(process.env.ARCHIVE_PROBE_MIB ?? '24', 10);
const prefixMiB = Math.min(8, Math.max(1, Math.floor(payloadMiB / 3)));
const sliceOffset = 131123;
const fullTrace = process.env.ARCHIVE_PROBE_FULL_TRACE === '1';

if (!Number.isInteger(payloadMiB) || payloadMiB < 4) throw new Error('ARCHIVE_PROBE_MIB must be an integer >= 4');

const sha256 = (data) => createHash('sha256').update(data).digest('hex');
const closeServer = async (server) => {
  server.closeAllConnections?.();
  await new Promise((resolveClose) => server.close(resolveClose));
};
const startServer = async (server) => {
  await new Promise((resolveListen) => server.listen(0, '127.0.0.1', resolveListen));
  return `http://127.0.0.1:${server.address().port}`;
};

const data = new Uint8Array(payloadMiB * MiB);
let seed = 0x93471283;
for (let start = 0; start < data.length; start += 256 * 1024) {
  for (let i = start; i < Math.min(start + 128 * 1024, data.length); i++) {
    seed ^= seed << 13;
    seed ^= seed >>> 17;
    seed ^= seed << 5;
    data[i] = seed & 255;
  }
}
const prefix = data.subarray(0, prefixMiB * MiB);
const sample = data.subarray(0, MiB);
const targetHash = sha256(data);
const sampleHash = sha256(sample);
const workDir = await mkdtemp(join(tmpdir(), 'task212-7z-'));
const archivePaths = {
  plain: join(workDir, 'plain.7z'),
  solid: join(workDir, 'solid.7z'),
};
let browser;
let origin;
let remote;
const remoteLogs = [];

try {
  await writeFile(join(workDir, 'context.bin'), prefix);
  await writeFile(join(workDir, 'target.bin'), data);
  await writeFile(join(workDir, 'sample.bin'), sample);
  for (const [variant, archivePath] of Object.entries(archivePaths)) {
    await execFileAsync(path7za, [
      'a', '-t7z', '-mx=1', '-mmt=1', variant === 'solid' ? '-ms=on' : '-ms=off',
      archivePath, 'context.bin', 'target.bin', 'sample.bin',
    ], { cwd: workDir, maxBuffer: 2 * MiB });
  }
  const archives = {
    plain: new Uint8Array(await readFile(archivePaths.plain)),
    solid: new Uint8Array(await readFile(archivePaths.solid)),
  };
  const archiveHashes = Object.fromEntries(Object.entries(archives).map(([variant, bytes]) => [variant, sha256(bytes)]));

  origin = createServer((request, response) => {
    const pathname = new URL(request.url, 'http://127.0.0.1').pathname;
    const variant = pathname === '/plain.7z' ? 'plain' : pathname === '/solid.7z' ? 'solid' : null;
    response.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
    response.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
    response.setHeader('Cross-Origin-Resource-Policy', 'same-origin');
    if (variant) {
      const bytes = archives[variant];
      response.writeHead(200, {
        'Content-Type': 'application/x-7z-compressed',
        'Content-Length': String(bytes.length),
      });
      response.end(bytes);
      return;
    }
    response.writeHead(200, { 'Content-Type': 'text/html' });
    response.end('<!doctype html><title>7z Chromium feasibility probe</title>');
  });

  remote = createServer((request, response) => {
    const pathname = new URL(request.url, 'http://127.0.0.1').pathname;
    const bytes = pathname === '/plain.7z' ? archives.plain : null;
    response.setHeader('Access-Control-Allow-Origin', '*');
    response.setHeader('Access-Control-Allow-Headers', 'Range');
    response.setHeader('Access-Control-Expose-Headers', 'Content-Range, Content-Length, ETag');
    response.setHeader('Cross-Origin-Resource-Policy', 'cross-origin');
    if (request.method === 'OPTIONS') {
      response.writeHead(204);
      response.end();
      return;
    }
    if (!bytes) {
      response.writeHead(404);
      response.end();
      return;
    }
    response.setHeader('Content-Type', 'application/x-7z-compressed');
    response.setHeader('ETag', '"task212-7z-v1"');
    const match = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? '');
    if (!match) {
      remoteLogs.push({ kind: 'full', offset: 0, length: bytes.length, status: 200 });
      response.writeHead(200, { 'Content-Length': String(bytes.length) });
      response.end(bytes);
      return;
    }
    const start = Number(match[1]);
    const end = Number(match[2]);
    if (start > end || end >= bytes.length) {
      remoteLogs.push({ kind: 'range-error', offset: start, length: end - start + 1, status: 416 });
      response.writeHead(416);
      response.end();
      return;
    }
    remoteLogs.push({ kind: 'range', offset: start, length: end - start + 1, status: 206 });
    response.writeHead(206, {
      'Content-Range': `bytes ${start}-${end}/${bytes.length}`,
      'Content-Length': String(end - start + 1),
    });
    response.end(bytes.subarray(start, end + 1));
  });

  const [originUrl, remoteUrl] = await Promise.all([startServer(origin), startServer(remote)]);
  const workerBundle = await build({
    entryPoints: [fileURLToPath(new URL('./7z-worker.mjs', import.meta.url))],
    nodePaths: [resolve(tools, 'node_modules')],
    bundle: true,
    format: 'esm',
    platform: 'browser',
    external: ['module'],
    loader: { '.wasm': 'base64' },
    write: false,
  });
  const workerCode = workerBundle.outputFiles[0].text;
  const wasmBytes = (await stat(resolve(tools, 'node_modules/7z-wasm/7zz.wasm'))).size;
  const executablePath = process.env.LOCALAPPDATA + '/ms-playwright/chromium_headless_shell-1248/chrome-headless-shell-win64/chrome-headless-shell.exe';

  browser = await chromium.launch({ executablePath, args: ['--enable-precise-memory-info'] });
  const page = await browser.newPage();
  await page.goto(originUrl);
  await page.evaluate((code) => {
    window.__task212SevenZipWorker = code;
    window.runTask212SevenZip = async (request) => {
      let sourceBlob;
      if (request.mode === 'local-blob' || request.mode === 'remote-full-blob') {
        const archive = await (await fetch(request.url, { cache: 'no-store' })).blob();
        const padding = new Uint8Array(request.sliceOffset).fill(0xa5);
        const wrapped = new Blob([padding, archive, new Uint8Array(17)]);
        sourceBlob = wrapped.slice(request.sliceOffset, request.sliceOffset + archive.size);
      }
      const workerBlob = new Blob([window.__task212SevenZipWorker], { type: 'text/javascript' });
      const workerUrl = URL.createObjectURL(workerBlob);
      const worker = new Worker(workerUrl, { type: 'module' });
      const bridgeRequests = [];
      const heap = () => performance.memory?.usedJSHeapSize ?? null;
      const pageHeapStart = heap();
      let pageHeapPeak = pageHeapStart;
      const heapTimer = setInterval(() => {
        const value = heap();
        if (value !== null) pageHeapPeak = Math.max(pageHeapPeak ?? 0, value);
      }, 10);
      let result;
      let pongAt;
      let pingSentAt;
      let resolveRun;
      let rejectRun;
      const runPromise = new Promise((resolveRunValue, rejectRunValue) => {
        resolveRun = resolveRunValue;
        rejectRun = rejectRunValue;
      });
      const maybeFinish = () => {
        if (result && (request.action !== 'stdout' || pongAt !== undefined)) resolveRun(result);
      };
      const handleRange = async (message) => {
        const { buffer, offset, length } = message;
        const status = new Int32Array(buffer, 0, 2);
        bridgeRequests.push({ offset, length });
        try {
          const end = offset + length - 1;
          const response = await fetch(message.url, {
            cache: 'no-store',
            headers: { Range: `bytes=${offset}-${end}` },
          });
          if (response.status !== 206 || response.headers.get('Content-Range') !== `bytes ${offset}-${end}/${request.archiveSize}`) {
            throw new Error(`range rejected: ${response.status}`);
          }
          const bytes = new Uint8Array(await response.arrayBuffer());
          if (bytes.byteLength !== length || response.headers.get('ETag') !== '"task212-7z-v1"') {
            throw new Error('remote range length or version mismatch');
          }
          new Uint8Array(buffer, 8, length).set(bytes);
          Atomics.store(status, 1, bytes.byteLength);
          Atomics.store(status, 0, 1);
        } catch {
          Atomics.store(status, 1, 0);
          Atomics.store(status, 0, 2);
        }
        Atomics.notify(status, 0);
      };
      worker.onmessage = (event) => {
        const message = event.data;
        if (message.type === 'range') {
          void handleRange(message);
          return;
        }
        if (message.type === 'aboutToCallMain') {
          pingSentAt = performance.now();
          worker.postMessage({ type: 'ping' });
          return;
        }
        if (message.type === 'pong') {
          pongAt = performance.now();
          maybeFinish();
          return;
        }
        if (message.type === 'result') {
          result = message.result;
          maybeFinish();
        }
      };
      worker.onerror = (event) => rejectRun(new Error(event.message || '7z worker failed'));
      const workerRequest = {
        ...request,
        mode: request.mode === 'remote-range' ? 'remote-range' : 'local-blob',
        blob: sourceBlob,
        fullTrace: request.fullTrace,
      };
      worker.postMessage({ type: 'run', ...workerRequest });
      let timeout;
      try {
        timeout = setTimeout(() => rejectRun(new Error('7z worker probe timed out')), request.timeoutMs ?? 180000);
        result = await runPromise;
      } finally {
        clearTimeout(timeout);
        clearInterval(heapTimer);
        worker.terminate();
        URL.revokeObjectURL(workerUrl);
        URL.revokeObjectURL(workerUrl);
      }
      const pageHeapEnd = heap();
      return {
        ...result,
        probeMode: request.mode,
        crossOriginIsolated,
        pageHeapStart,
        pageHeapPeak,
        pageHeapEnd,
        pageHeapDelta: pageHeapStart !== null && pageHeapPeak !== null ? pageHeapPeak - pageHeapStart : null,
        bridgeRequests,
        pingDelayMs: pingSentAt !== undefined && pongAt !== undefined ? pongAt - pingSentAt : null,
      };
    };
  }, workerCode);

  console.log(JSON.stringify({
    probe: 'task212-7z-wasm-chromium-feasibility',
    sevenZipWasm: sevenZipPackage.version,
    sevenZipCore: '24.09',
    chromiumExecutablePath: executablePath,
    chromium: browser.version(),
    workerBundleBytes: Buffer.byteLength(workerCode),
    wasmBytes,
    payloadBytes: data.length,
    prefixBytes: prefix.length,
    targetHash,
    sampleHash,
    archiveBytes: Object.fromEntries(Object.entries(archives).map(([variant, bytes]) => [variant, bytes.length])),
    archiveHashes,
    sliceOffset,
  }));

  const runCase = async (request, expectedHash, expectedBytes) => {
    const logStart = remoteLogs.length;
    const result = await page.evaluate((value) => window.runTask212SevenZip(value), request);
    const serverRequests = remoteLogs.slice(logStart);
    if (result.status !== 'ok') throw new Error(`${request.mode} ${request.action} failed: ${JSON.stringify(result.error)}`);
    assert.equal(result.outputHash, expectedHash);
    assert.equal(result.outputBytes, expectedBytes);
    if (request.mode === 'remote-range') {
      assert.deepEqual(serverRequests.map(({ offset, length }) => ({ offset, length })), result.bridgeRequests);
    }
    console.log(JSON.stringify({ ...result, serverRequests }));
    return result;
  };

  for (const variant of ['plain', 'solid']) {
    await runCase({
      mode: 'local-blob',
      url: `${originUrl}/${variant}.7z`,
      archiveSize: archives[variant].length,
      sliceOffset,
      entry: 'target.bin',
      action: 'extract',
      fullTrace,
    }, targetHash, data.length);
  }
  await runCase({
    mode: 'local-blob',
    url: `${originUrl}/plain.7z`,
    archiveSize: archives.plain.length,
    sliceOffset,
    entry: 'sample.bin',
    action: 'stdout',
    stdoutSize: sample.length,
    fullTrace,
  }, sampleHash, sample.length);
  await runCase({
    mode: 'remote-full-blob',
    url: `${remoteUrl}/plain.7z`,
    archiveSize: archives.plain.length,
    sliceOffset,
    entry: 'target.bin',
    action: 'extract',
    fullTrace,
  }, targetHash, data.length);
  if (await page.evaluate(() => crossOriginIsolated)) {
    await runCase({
      mode: 'remote-range',
      url: `${remoteUrl}/plain.7z`,
      archiveSize: archives.plain.length,
      entry: 'target.bin',
      action: 'extract',
      rangeTimeoutMs: 180000,
      fullTrace,
    }, targetHash, data.length);
  } else {
    console.log(JSON.stringify({ probeMode: 'remote-range', status: 'skipped', reason: 'crossOriginIsolated is false' }));
  }
} finally {
  await browser?.close();
  if (origin) await closeServer(origin);
  if (remote) await closeServer(remote);
  await rm(workDir, { recursive: true, force: true });
}
