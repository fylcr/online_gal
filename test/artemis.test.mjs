import { existsSync } from 'node:fs';
import { installed, verify } from '../ports/artemis/release.mjs';
import assert from 'node:assert/strict';
import test from 'node:test';
import { runInNewContext } from 'node:vm';
import { artemisDev } from '../apps/app/scripts/artemis.mjs';
import { artemisProvider, configureArtemis } from '../packages/engine/core/artemis-compat/dist/index.js';
import { mountArtemis, artemisSaveBridge } from '../packages/engine/core/artemis-compat/dist/standalone/files.js';

function source(entries, reads = []) {
  return {
    capabilities: { list: true, randomAccess: true, writable: false },
    list: async dir => dir === 'system' ? ['first.iet'] : entries,
    size: async () => 5_000_000_000,
    readFile: async () => assert.fail('no whole-file fallback'),
    async readRange(path, offset, length) {
      reads.push([path, offset, length]);
      return new Uint8Array([0, 1, 2, 3]).subarray(1, 1 + length);
    },
  };
}

test('Artemis registers lazy files and only applies the selected root and numbered patches', async () => {
  const reads = [];
  const game = source(['system/', 'root.pfs.002', 'other.pfs', 'root.pfs', 'root.pfs.000'], reads);
  const controller = new AbortController();
  const FrameBytes = runInNewContext('Uint8Array');
  let total = 0;
  const { files, args } = await mountArtemis(game, controller.signal, FrameBytes, n => { total += n; });
  assert.deepEqual(args, ['--local', '/local', '/local/root.pfs', '/local/root.pfs.000', '/local/root.pfs.002']);
  assert.ok(files.has('/local/system/first.iet'));
  assert.deepEqual(reads, []);
  const pack = files.get('/local/root.pfs');
  const chunk = await pack.read(4_500_000_000, 2);
  assert.ok(chunk instanceof FrameBytes);
  assert.deepEqual([...chunk], [1, 2]);
  assert.deepEqual(reads, [['root.pfs', 4_500_000_000, 2]]);
  await assert.rejects(pack.read(-1, 1), RangeError);
  await assert.rejects(pack.read(pack.size, 1), RangeError);
  await assert.rejects(pack.read(0, 4), /Short read|returned 3 bytes, expected 4/);
  controller.abort();
  await assert.rejects(pack.read(0, 1), { name: 'AbortError' });
  assert.equal(total, 2);
});

test('Artemis supports loose and data roots, rejecting invalid paths and unsupported sources', async () => {
  const mount = game => mountArtemis(game, new AbortController().signal, Uint8Array, () => {});
  assert.deepEqual((await mount(source(['system.ini', 'system/']))).args, ['--local', '/local']);
  assert.deepEqual((await mount(source(['artemis.data']))).args, ['--local', '/local', '/local/artemis.data']);
  for (const name of ['../game', '..', '/abs', 'C:drive', 'a\\b', 'a\0b']) {
    await assert.rejects(mount(source(['root.pfs', name])), /invalid path/);
  }
  await assert.rejects(mount(source(['a.pfs', 'b.pfs'])), /多个候选包/);
  await assert.rejects(mount(source(['root.pfs', 'root.pfs'])), /duplicate path/);
  await assert.rejects(mount({ ...source(['root.pfs']), readRange: undefined }), /分段读取/);
});

test('Artemis Emscripten saves use the supplied store, with separate database and file keys', async () => {
  const files = new Map();
  const bridge = artemisSaveBridge({
    read: async k => files.get(k), write: async (k, data) => files.set(k, data), remove: async k => files.delete(k),
  });
  const call = (name, ...args) => new Promise((resolve, reject) => {
    bridge[name](...args, (error, value) => error ? reject(new Error(String(error))) : resolve(value));
  });
  files.set('artemis-b294/title%2F1/slot', new Uint8Array([3]));
  assert.equal(await call('existsFile', 'title/1', 'slot'), true);
  assert.deepEqual(await call('getFile', 'title/1', 'slot'), new Uint8Array([3]));
  const input = new Uint8Array([7]);
  await call('setFile', 'title/1', 'slot', input);
  input.fill(0);
  assert.deepEqual(files.get('artemis/title%2F1/slot'), new Uint8Array([7]));
  assert.equal(await call('existsFile', 'title', '1/slot'), false);
  assert.deepEqual(await call('getFile', 'title/1', 'slot'), new Uint8Array([7]));
  await call('deleteFile', 'title/1', 'slot');
  await assert.rejects(call('getFile', 'title/1', 'slot'), /not found/);
});

test('Artemis dev gate is closed by default, on public hosts, and for build/preview', async () => {
  const serve = { command: 'serve' };
  const disabled = artemisDev('');
  const config = await disabled.config({}, serve);
  assert.ok(config.server.fs.deny.includes('Artemis-*.zip'));
  assert.equal(config.define, undefined);
  const plugin = artemisDev('not-installed.zip');
  assert.equal(plugin.apply, 'serve');
  assert.equal(await plugin.config({}, { command: 'build' }), undefined);
  assert.equal(await plugin.config({}, { ...serve, isPreview: true }), undefined);
  assert.equal((await plugin.config({ server: { host: '0.0.0.0' } }, serve)).define, undefined);
  plugin.configureServer({ middlewares: { use: () => assert.fail('must not register middleware') } });
});

test('verified Artemis installation serves only standalone assets and notices', { skip: !existsSync(installed) }, async () => {
  await verify();
  const plugin = artemisDev();
  assert.equal((await plugin.config({ server: { host: true } }, { command: 'serve' })).define, undefined);
  const config = await plugin.config({ server: { host: '127.0.0.1' } }, { command: 'serve' });
  assert.equal(config.define?.__ARTEMIS_AVAILABLE__, 'true');
  let handle;
  plugin.configureServer({ middlewares: { use: fn => { handle = fn; } } });
  function request(file, method = 'GET', remoteAddress = '127.0.0.1') {
    const req = { url: '/engines/artemis/' + file, method, socket: { remoteAddress } };
    const result = {};
    handle(req, {
      writeHead(code, headers) { Object.assign(result, { code, headers }); return this; },
      end(body) { result.body = body; },
    }, () => assert.fail('unexpected fallthrough'));
    return result;
  }
  for (const name of ['index.html', 'files.js', 'host.js', 'artemis.js', 'artemis.wasm']) {
    assert.equal(request(name).code, 200);
  }
  const wasm = request('artemis.wasm', 'HEAD');
  assert.equal(wasm.headers['Content-Type'], 'application/wasm');
  assert.equal(wasm.headers['Content-Length'], 9931834);
  assert.equal(wasm.body, undefined);
  assert.equal(request('artemis.js', 'POST').code, 405);
  assert.equal(request('index.html', 'GET', '192.0.2.1').code, 403);
  for (const name of ['../graph/index.html', 'original-loader/artemis.wasm', 'Artemis-private.zip', 'source.tar']) {
    assert.equal(request(name).code, 404);
  }
});

test('Artemis recognises the extra artemis.data marker; no browser means unavailable', async () => {
  const name = artemisProvider.displayName;
  assert.equal(name, 'artemis');
  assert.throws(() => artemisProvider.create({}, {}), /未包含/);
  configureArtemis(true);
  assert.equal(artemisProvider.create({}, { gameConfig: { wasmUrl: 'legacy' } }).constructor.name, 'ArtemisRuntime');
  try {
    assert.equal(artemisProvider.availability, 'unavailable');
    assert.equal(artemisProvider.accepts.includes('artemis.data'), true);
    const result = await artemisProvider.probe({ has: async path => path === 'artemis.data' });
    assert.equal(result.displayName, 'artemis');
    assert.equal(result.runtimeId, 'artemis');
  } finally {
    configureArtemis(false);
  }
  assert.equal(artemisProvider.displayName, name);
});
