import assert from 'node:assert/strict';
import test from 'node:test';
import { JSDOM } from 'jsdom';
import { KiriWasmRuntime } from '../packages/engine/core/kirikiroid2-web/dist/wasm-runtime.js';

const origin = 'https://online-gal.test';
const pageUrl = '/krkr2-web/index.html';

function fixture(t, overrides = {}, onEvent) {
  const { window } = new JSDOM('<div><canvas></canvas></div>', { url: origin });
  t.after(() => window.close());
  const events = [];
  const logs = [];
  const source = { name: "private.xp3", capabilities: { randomAccess: true } };
  const runtime = new KiriWasmRuntime({
    canvas: window.document.querySelector('canvas'),
    source,
    log(level, message) { if (level === "error") logs.push(message); },
  }, {
    runtimeId: 'krkr2-wasm', surface: { width: 640, height: 480 }, mode: 'new',
    pageUrl, gameKey: 'private.xp3', onDiagnostic: event => {
      events.push(event);
      onEvent?.();
    },
    ...overrides,
  });
  t.after(() => runtime.dispose());
  const frame = () => window.document.querySelector('iframe');
  const signal = (data, options) => window.dispatchEvent(new window.MessageEvent('message', {
    source: frame()?.contentWindow, origin, data, ...options,
  }));
  async function load() {
    const loading = runtime.load();
    frame().dispatchEvent(new window.Event('load'));
    await loading;
  }
  return { window, runtime, events, frame, signal, load, logs, source };
}

test("KRKR preserves a VFS range error and logs the failing page locally", async t => {
  const { frame, load, source, logs, events } = fixture(t);
  const failure = new Error("7z decode work budget exceeded");
  source.exists = async () => true;
  source.readRange = async () => { throw failure; };
  await load();
  const host = frame().__onlineGalVfsSource;
  await assert.rejects(host.readRange("/folder/data.xp3?token=private", 2311585792, 524288), e => e === failure);
  assert.deepEqual(logs, ["KiriKiri VFS: data.xp3 offset=2311585792 length=524288: 7z decode work budget exceeded"]);
  source.exists = async () => false;
  await assert.rejects(host.readRange("/folder/missing.xp3?token=private", 0, 12), /no such file/);
  assert.equal(logs[1], "KiriKiri VFS: missing.xp3 offset=0 length=12: file not found");
  failure.message = "https://example.test/game?token=private";
  await assert.rejects(host.readRange("/folder/data.xp3", 1, 12), e => e === failure);
  assert.equal(logs[2], "KiriKiri VFS: data.xp3 offset=1 length=12: range read failed");
  assert.deepEqual(events, []);
});

test('KRKR diagnostics bind to the live iframe and never copy message data', async t => {
  const { window, runtime, events, frame, signal, load } = fixture(t);
  await load();
  const frameWindow = frame().contentWindow;
  assert.deepEqual(events, [], 'iframe load alone is not engine startup');
  signal('onlinegal:krkr:started', { source: window });
  signal('onlinegal:krkr:started', { origin: 'https://other.test' });
  signal('onlinegal:krkr:started', { source: null });
  signal({ code: 'onlinegal:krkr:started', url: 'https://secret.test/' });
  signal('onlinegal:krkr:failed:private.xp3');
  assert.deepEqual(events, []);
  signal('onlinegal:krkr:started');
  signal('onlinegal:krkr:started');
  signal('onlinegal:krkr:failed');
  signal('onlinegal:krkr:failed');
  runtime.dispose();
  runtime.dispose();
  signal('onlinegal:krkr:started', { source: frameWindow });
  assert.equal(frame(), null);
  assert.deepEqual(events, [
    { code: 'engine-started' }, { code: 'engine-runtime-failed' }, { code: 'engine-stopped' },
  ]);
});

test('KRKR ignores messages after the iframe leaves its mounted URL', async t => {
  const { events, frame, signal, load } = fixture(t);
  await load();
  frame().src = '/not-the-runtime.html';
  signal('onlinegal:krkr:started');
  assert.deepEqual(events, []);
});

test('KRKR shell failure before native startup is a start failure', async t => {
  const { events, signal, load } = fixture(t);
  await load();
  signal('onlinegal:krkr:failed');
  signal('onlinegal:krkr:started');
  assert.deepEqual(events, [{ code: 'engine-start-failed' }]);
});

test('KRKR mount errors propagate even when the diagnostic callback throws', async t => {
  const { runtime, events, frame } = fixture(t, { pageUrl: '' }, () => {
    throw new Error('diagnostics not available');
  });
  await assert.rejects(runtime.load(), /needs "pageUrl"/);
  assert.equal(frame(), null);
  assert.deepEqual(events, [{ code: 'engine-start-failed' }]);
});

test('KRKR native exit and host dispose report a single stop', async t => {
  const { runtime, events, signal, load } = fixture(t);
  await load();
  signal('onlinegal:krkr:started');
  signal('onlinegal:krkr:stopped');
  signal('onlinegal:krkr:failed');
  runtime.dispose();
  assert.deepEqual(events, [{ code: 'engine-started' }, { code: 'engine-stopped' }]);
});
