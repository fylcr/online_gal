import assert from 'node:assert/strict';
import test from 'node:test';
import { existsSync, readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import { fontName, installed, runtimeAssets, sha256, bundledAssets } from '../ports/ethornell/release.mjs';
import { unsupportedReason } from '../packages/core/dist/capabilities.js';
import { DefaultProbeContext, MemoryStore, OverlayGameSource } from '../packages/engine-api/dist/index.js';
import { CompositeGameSource, FileListSource } from '../packages/vfs/dist/index.js';
import { configureEthornell, ethornellProvider } from '../packages/engine/core/ethornell-web/dist/index.js';

// Exercise the production bridge without a game, a browser or a network install.
// These are the bindings provided by the pinned upstream main.js.
function bridge({ storedFont = null, fetchFont } = {}) {
  const messages = [];
  const starts = [];
  const controls = { gbk: {}, 'hidpi-text': {}, silent: {}, stage: {}, 'host-notice': {} };
  const origin = 'https://example.test';
  const parent = { postMessage(message, target) {
    assert.equal(target, origin);
    messages.push(message);
  } };
  const listeners = {};
  const context = {
    window: { parent, location: { origin }, addEventListener: (type, fn) => { listeners[type] = fn; } },
    document: { baseURI: origin + '/engines/ethornell/pre-release/index.html?online-gal=1' },
    URL, $: id => controls[id], worker: null, audio: null,
    restoreHidpiText: Promise.resolve(), storedFont, showFont() {},
    onWorkerMessage() {}, fail() {},
    fetch: fetchFont ?? (() => assert.fail('unnecessary font request')),
    start: (...args) => starts.push(args),
  };
  runInNewContext(readFileSync(new URL('../ports/ethornell/onlinegal-bridge.js', import.meta.url), 'utf8'), context);
  const send = (entries, overrides = {}) => listeners.message({
    source: parent, origin, ...overrides,
    data: { type: 'start', channel: 'online-gal:ethornell', gameId: 'g_saved', entries,
      options: { gbk: true, hidpiText: false, silent: true } },
  });
  return { send, starts, messages, controls, context };
}

const idle = () => new Promise(resolve => setImmediate(resolve));

test('hosted BGI starts the saved game once, without a font prompt or a second selection', async () => {
  const bytes = new ArrayBuffer(4);
  const { send, starts, messages, controls, context } = bridge({ fetchFont: async url => {
    assert.equal(url.href, 'https://example.test/engines/ethornell/pre-release/' + fontName);
    return { ok: true, arrayBuffer: async () => bytes };
  } });
  assert.deepEqual(messages.map(m => m.type), ['ready']);
  const entries = [{ path: 'SYSTEM.ARC', file: new Blob(['BURIKO ARC20']) }];
  send(entries, { source: {} });
  send(entries, { origin: 'https://other.test' });
  await idle();
  assert.equal(starts.length, 0);
  send(entries);
  send(entries);
  await idle();
  assert.equal(starts.length, 1);
  const [id, files, font] = starts[0];
  assert.equal(id, 'g_saved');
  assert.equal(files, entries);
  assert.equal(font.bytes, bytes);
  assert.equal(controls.gbk.checked, true);
  assert.equal(controls.silent.checked, true);
  for (const type of ['started', 'closed']) context.onWorkerMessage({ data: { type } });
  assert.deepEqual(messages.map(m => m.type), ['ready', 'started', 'closed']);
  assert.equal(controls.stage.hidden, true);
});

test('saved font and game root font take precedence over the bundled font', async () => {
  const entries = [{ path: 'GAME.TTC', file: new Blob(['font']) }];
  for (const storedFont of [null, { name: 'saved', bytes: new ArrayBuffer(2) }]) {
    const { send, starts } = bridge({ storedFont });
    send(entries);
    await idle();
    assert.equal(starts[0][2].name, storedFont?.name ?? 'GAME.TTC');
  }
});

test('missing fallback font reports an error rather than hanging on the launcher', async () => {
  const { send, messages, starts } = bridge({ fetchFont: async () => ({ ok: false, status: 404 }) });
  send([{ path: 'system.arc' }]);
  await idle();
  assert.equal(starts.length, 0);
  assert.deepEqual(messages.map(m => m.type), ['ready', 'error']);
  assert.match(messages[1].message, /HTTP 404/);
});

test('Alpha packages the verified font and license and hides the launcher from first paint',
  { skip: !existsSync(installed) && 'requires npm run fetch:ethornell' }, () => {
    const assets = runtimeAssets();
    for (const [name, expected] of Object.entries(bundledAssets)) {
      assert.equal(sha256(assets.get(name)), expected.sha256);
    }
    assert.match(assets.get('index.html').toString(), /<main id="launcher" hidden inert>/);
  });

test('BGI requires WebAssembly and a transferable canvas before launch', () => {
  const support = { indexedDb: true, webAssembly: true, offscreenCanvas: true };
  assert.equal(unsupportedReason('ethornell', support), null);
  assert.match(unsupportedReason('ethornell', { ...support, webAssembly: false }), /WebAssembly/);
  assert.match(unsupportedReason('ethornell', { ...support, offscreenCanvas: false }), /OffscreenCanvas/);
});

test('BGI probe reads only the signature and preserves the original Blob through VFS layers', async () => {
  const file = new Blob(['BURIKO ARC20', 'not needed to detect the game']);
  file.arrayBuffer = () => assert.fail('full read');
  const loose = new FileListSource('game', [{ path: 'SYSTEM.ARC', file }]);
  const source = new OverlayGameSource(new CompositeGameSource('game', [loose]), new MemoryStore());
  assert.equal(await source.getBlob('SYSTEM.ARC'), file);
  source.readRange = () => assert.fail('a Blob slice is sufficient');
  const probe = () => ethornellProvider.probe(new DefaultProbeContext(source));
  assert.equal((await probe()).runtimeId, 'ethornell');
  await source.writeGameFile('SYSTEM.ARC', new Uint8Array(12));
  assert.equal(await probe(), null, 'a wrong signature in the overlay must take precedence');
});

test('BGI provider requires an installed same-origin runtime', () => {
  assert.equal(ethornellProvider.availability, 'unavailable');
  assert.throws(() => configureEthornell('//example.com/'), TypeError);
  configureEthornell('/engines/ethornell/pre-release/');
  try {
    assert.equal(ethornellProvider.availability, 'runnable');
  } finally {
    configureEthornell(null);
  }
});
