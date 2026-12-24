import { sha256 } from '@noble/hashes/sha2.js';
import { bytesToHex } from '@noble/hashes/utils.js';
import { FileListSource, IndexedDbStore } from '../../../../packages/vfs/src/sources.ts';
import { openArchive, openGameSourceArchive, openHttpByteSource, blobByteSource } from '../../../../packages/vfs/src/archives/index.ts';
import { GameLibrary } from '../../../../packages/core/src/library.ts';
import { RuntimeRegistry } from '../../../../packages/engine-api/src/registry.ts';
import { createRuntimeHost, Presenter } from '../../../../packages/player-host/src/presenter.ts';
import { hostByteSourceFromGameSource } from '../../../../packages/vfs/src/host-source.ts';

const MiB = 1024 ** 2;
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const assert = (condition, message) => { if (!condition) throw new Error(message); };
const checkHash = (bytes, expected) => assert(bytesToHex(sha256(bytes)) === expected, 'unexpected SHA-256');
async function rejects(run, expected) {
  try { await run(); }
  catch (error) {
    if (expected.test(String(error))) return String(error);
    throw error;
  }
  throw new Error(`expected ${expected}`);
}

globalThis.probeZip = async (url, size, expected, mode, action) => {
  const reads = [];
  const initialHeap = performance.memory?.usedJSHeapSize ?? 0;
  let heapPeak = initialHeap;
  const sample = () => { heapPeak = Math.max(heapPeak, performance.memory?.usedJSHeapSize ?? 0); };
  const indexStart = performance.now();
  const raw = mode === 'blob' ? blobByteSource(window.localArchive) : await openHttpByteSource(url);
  if (mode === 'http') reads.push({ offset: 0, length: 1, received: 1 });
  const source = {
    size: raw.size,
    async readRange(offset, length, signal) {
      const log = { offset, length, received: 0 };
      reads.push(log);
      const result = await raw.readRange(offset, length, signal);
      log.received = result.byteLength;
      sample();
      return result;
    },
  };
  const password = action === 'missing-password' ? undefined :
    action === 'wrong-password' ? 'invalid-fixture-password' : expected.password;
  const zip = await openArchive('fixture.zip', source, { password });
  const indexMs = performance.now() - indexStart;
  const index = reads.length;
  const indexBytes = reads.reduce((sum, { received }) => sum + received, 0);
  const indexHeap = Math.max(0, heapPeak - initialHeap);
  const start = performance.now();
  let firstMs = 0, delivered = 0, maxChunk = 0, diagnostic;
  try {
    assert(zip.size(expected.name) === expected.size, 'invalid member size');
    if (action === 'stored') {
      const bytes = await zip.readRange(expected.name, 48 * MiB + 53, 96 * 1024);
      firstMs = performance.now() - start;
      checkHash(bytes, expected.rangeHash);
      delivered = maxChunk = bytes.length;
      assert(reads.slice(index).reduce((sum, { received }) => sum + received, 0) < 100 * 1024, 'STORED read fetched unrelated data');
      await rejects(() => zip.readFile(expected.name), /buffer budget/);
    } else if (action === 'partial') {
      const bytes = await zip.readRange(expected.name, MiB + 53, 96 * 1024);
      firstMs = performance.now() - start;
      checkHash(bytes, expected.rangeHash);
      delivered = maxChunk = bytes.length;
      assert(reads.slice(index).reduce((sum, { received }) => sum + received, 0) < 3 * MiB, 'partial DEFLATE read continued beyond the prefix');
    } else if (action.endsWith('password')) {
      diagnostic = await rejects(() => zip.readFile(expected.name), /ZIP (member requires a password|password)|incorrect ZIP password/);
    } else {
      const abort = new AbortController();
      const reader = zip.openStream(expected.name, { signal: abort.signal }).getReader();
      const hash = sha256.create();
      let chunks = 0;
      for (;;) {
        const result = await reader.read();
        if (result.done) break;
        if (chunks++ === 0) {
          firstMs = performance.now() - start;
          assert(result.value.length < expected.size, 'first chunk arrived with the entire member');
        }
        sample();
        delivered += result.value.length;
        maxChunk = Math.max(maxChunk, result.value.length);
        hash.update(result.value);
        if (action === 'cancel') {
          await delay(25);
          if (chunks === 3) {
            abort.abort();
            diagnostic = await rejects(() => reader.read(), /AbortError/);
            break;
          }
        }
      }
      reader.releaseLock();
      if (action === 'full') {
        assert(delivered === expected.size, 'incomplete member');
        assert(bytesToHex(hash.digest()) === expected.hash, 'unexpected full SHA-256');
      } else {
        assert(delivered < expected.size, 'cancellation followed complete delivery');
      }
    }
  } finally {
    await zip.close();
  }
  await rejects(() => zip.readRange(expected.name, 0, 1), /closed|AbortError/);
  return { action, mode, size, index, indexBytes, indexMs, indexHeap, firstMs, delivered, maxChunk,
    heapGrowth: Math.max(0, heapPeak - initialHeap), totalRead: reads.reduce((sum, { received }) => sum + received, 0),
    diagnostic, reads, zip64: Boolean(expected.password) };
};

globalThis.probeZipErrors = async (origin) => {
  const errors = {};
  for (const [path, expected] of [['ignored.zip', /range rejected \(200\)/], ['unexposed.zip', /exposed Content-Range/],
    ['cors.zip', /CORS/], ['version.zip', /version changed/]]) {
    errors[path] = await rejects(async () => openArchive(path, await openHttpByteSource(`${origin}/${path}`)), expected);
  }
  const mock = { name: 'non-seekable', capabilities: { randomAccess: false }, readFile: () => { throw new Error('whole file read'); } };
  errors.nonseekable = await rejects(() => openGameSourceArchive(mock, 'game.zip'), /does not support byte ranges/);
  const short = { size: async () => 100, readRange: async () => new Uint8Array(1) };
  errors.short = await rejects(() => openArchive('game.zip', short), /returned 1 bytes, expected 11/);
  const abort = new AbortController();
  abort.abort();
  errors.aborted = await rejects(() => openHttpByteSource(`${origin}/plain.zip`, { signal: abort.signal }), /AbortError/);
  return errors;
};

globalThis.probeLibrary = async (expected) => {
  const raw = window.localArchive;
  const files = new FileListSource('fixture', [{ path: 'game.zip', file: raw }]);
  files.readFile = () => { throw new Error('whole archive read'); };
  const archive = await openGameSourceArchive(files, 'game.zip');
  checkHash(await archive.readRange('stored.bin', 48 * MiB + 53, 96 * 1024), expected);
  await archive.close();
  const library = new GameLibrary({ registry: new RuntimeRegistry(), dbName: 'archive-fixture' });
  const { record } = await library.import({ name: 'fixture', source: { kind: 'files' }, files: [{ path: 'game.zip', file: raw }] });
  const source = await library.openSource(record);
  assert(await source.size('game.zip') === raw.size, 'missing original archive path');
  assert(await source.size('stored.bin') === 72 * MiB, 'missing archive member');
  const canvas = document.createElement('canvas');
  const host = createRuntimeHost({ canvas, presenter: new Presenter(canvas), source, runtimeId: 'fixture' });
  const ranges = hostByteSourceFromGameSource(host.source);
  checkHash(await ranges.readRange('/stored.bin', 48 * MiB + 53, 96 * 1024), expected);
  await host.source.writeGameFile('savedata/slot1', Uint8Array.of(1, 2, 3));
  await source.close();
  const reopened = await library.openSource(record);
  try {
    assert(String(await reopened.readFile('savedata/slot1')) === '1,2,3', 'missing local save');
    checkHash(await reopened.readRange('stored.bin', 48 * MiB + 53, 96 * 1024), expected);
  } finally { await reopened.close(); }
  // Simulate replacing a legacy persisted package with a fresh file selection.
  const index = new IndexedDbStore('files', 'archive-fixture', 'fileIndex');
  assert((await index.list()).length === 1, 'legacy fixture did not store its copy');
  const file = new File([raw], 'game.zip');
  const linked = await library.import({ name: 'fixture', source: { kind: 'archive' }, archive: file });
  assert(linked.replaced && linked.record.id === record.id, 'reimport lost the original ID');
  assert((await index.list()).length === 0, 'reimport left a package copy');
  const fresh = new GameLibrary({ registry: new RuntimeRegistry(), dbName: 'archive-fixture' });
  await rejects(() => fresh.openSource(linked.record), /ArchivePermissionError/);
  const rebound = await fresh.reselectArchive(record.id, file);
  const direct = await fresh.openSource(rebound);
  try {
    assert(String(await direct.readFile('savedata/slot1')) === '1,2,3', 'relink lost the save');
    checkHash(await direct.readRange('stored.bin', 48 * MiB + 53, 96 * 1024), expected);
    assert((await index.list()).length === 0, 'reselect copied the package');
  } finally { await direct.close(); }
  await fresh.remove(record.id);
  await rejects(() => fresh.openSource(rebound), /ArchivePermissionError/);
  return { originalSize: raw.size, range: 'sha256 verified', save: 'persisted across reopen and relink', copies: 0 };
};
