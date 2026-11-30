import assert from 'node:assert/strict';
import test from 'node:test';
import { startOnsHost } from '../packages/engine/core/onscripter-yuri/src/wasm/host.mjs';
import { describeOnsSource } from '../packages/engine/core/onscripter-yuri/src/wasm-source.ts';

const origin = 'http://localhost';

function browser(t, isolated) {
  class FakeWorker extends EventTarget {
    constructor(url) { super(); this.url = url; this.messages = []; }
    postMessage(data, transfer) { this.messages.push({ data, transfer }); }
    deliver(data) { this.dispatchEvent(new MessageEvent('message', { data })); }
    terminate() {}
  }
  const globals = {
    window: Object.assign(new EventTarget(), { screen: { width: 3840, height: 2160 }, devicePixelRatio: 2 }),
    location: new URL(`${origin}/play/`),
    crossOriginIsolated: isolated,
    Worker: FakeWorker,
  };
  for (const [key, value] of Object.entries(globals)) {
    const descriptor = Object.getOwnPropertyDescriptor(globalThis, key);
    Object.defineProperty(globalThis, key, { value, configurable: true });
    t.after(() => descriptor ? Object.defineProperty(globalThis, key, descriptor) : delete globalThis[key]);
  }
  const offscreen = { width: 1280, height: 720 };
  const canvas = Object.assign(new EventTarget(), { transferControlToOffscreen: () => offscreen });
  return { canvas, offscreen, wasmJsUrl: '/engines/onscripter-wasm/onsyuri.js', engineBase: '/engines/onscripter-wasm/' };
}

function source(entries = { '': ['data/', 'arc.nsa'], data: ['00.txt'] }) {
  return {
    list: async (dir) => entries[dir] ?? [],
    size: async (path) => path === 'arc.nsa' ? 2_000_000_000 : 4,
    readFile: () => assert.fail('do not copy the entire file'),
    async readRange(path, offset, length) {
      assert.equal(this, input);
      assert.equal(path, 'data/00.txt');
      assert.equal(offset, 1);
      assert.equal(length, 2);
      return new Uint8Array([7, 9]);
    },
  };
}
const input = source();

test('ONS keeps the transferred backing size and serves only requested local file bytes', async (t) => {
  const { offscreen, ...options } = browser(t, true);
  const host = startOnsHost({ ...options, source: await describeOnsSource(input), workerUrl: '/ons-host/ons-worker.js' });
  t.after(() => host.terminate());
  const { data, transfer } = host.worker.messages[0];
  assert.equal(host.worker.url, '/ons-host/ons-worker.js');
  assert.equal(data.canvas, offscreen);
  assert.deepEqual(transfer, [offscreen]);
  assert.deepEqual(data.display, { width: 1280, height: 720, devicePixelRatio: 1, trace: false });
  assert.deepEqual(data.localFiles, [{ path: 'arc.nsa', size: 2_000_000_000 }, { path: 'data/00.txt', size: 4 }]);
  assert.equal(data.indexUrl, undefined);

  const buffer = new SharedArrayBuffer(6);
  host.worker.deliver({ kind: 'readGameBytes', path: 'data/00.txt', offset: 1, length: 2, buffer });
  await new Promise(setImmediate);
  assert.equal(Atomics.load(new Int32Array(buffer, 0, 1), 0), 2);
  assert.deepEqual([...new Uint8Array(buffer, 4)], [7, 9]);

  for (const [path, offset] of [['not-in-the-index', 1], ['data/00.txt', 3]]) {
    const denied = new SharedArrayBuffer(6);
    host.worker.deliver({ kind: 'readGameBytes', path, offset, length: 2, buffer: denied });
    assert.equal(Atomics.load(new Int32Array(denied, 0, 1), 0), -1);
  }
});

test('ONS rejects ambiguous local names and requires isolation only for local range reads', async (t) => {
  const options = browser(t, false);
  await assert.rejects(describeOnsSource(source({ '': ['ARC.NSA', 'arc.nsa'] })), /case-ambiguous/);
  await assert.rejects(describeOnsSource(source({ '': ['../'] })), /invalid entry/);
  assert.throws(() => startOnsHost({ ...options, source: { files: [] } }), /cross-origin isolated/);
  const host = startOnsHost({ ...options, indexUrl: '/onsyuri_index.json' });
  t.after(() => host.terminate());
  assert.equal(host.worker.messages[0].data.indexUrl, `${origin}/onsyuri_index.json`);
});
