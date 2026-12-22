import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test from 'node:test';

import { Kernel } from '../packages/plugin-system/dist/index.js';

const origin = 'https://example.test';
const manager = 'online-gal.manager';
const digest = (text) => createHash('sha256').update(text).digest('hex');

function fixture() {
  const data = new Map();
  const storage = new Map();
  let windows = [];
  const registry = { format: 1, plugins: {}, channels: { alpha: { label: 'Alpha', plugins: {} }, beta: { label: 'Beta', plugins: {} } } };
  const fetch = async (url) => {
    const path = new URL(url).pathname;
    return path === '/registry/index.json' ? Response.json(registry) :
      data.has(path) ? new Response(data.get(path)) : new Response('', { status: 404 });
  };
  const caches = {
    async keys() { return [...storage.keys()]; },
    async delete(key) { return storage.delete(key); },
    async open(key) {
      if (!storage.has(key)) storage.set(key, new Map());
      const responses = storage.get(key);
      const toKey = (key) => typeof key === 'string' ? key : key.url;
      return {
        async match(key) { return responses.get(toKey(key))?.clone(); },
        async put(key, response) { responses.set(toKey(key), response.clone()); },
      };
    },
  };
  const make = (override = {}) => new Kernel({
    origin,
    caches,
    fetch,
    defaultManager: manager,
    kernelVersion: 'test',
    allowUnsignedPreviews: true,
    windowClients: async () => [...windows],
    log: () => {},
    ...override,
  });
  const publish = (version, page, extra = {}) => {
    const assets = {
      'index.html': page,
      'engines/lazy.wasm': `engine-${page}`,
      ...extra,
    };
    const manifest = JSON.stringify({
      format: 1,
      manifest: { id: manager, name: manager, apiVersion: 1, provenance: 'official', version, role: 'manager' },
      files: Object.entries(assets).map(([path, text]) => ({
        path,
        size: Buffer.byteLength(text),
        sha256: digest(text),
        ...(path.endsWith('.wasm') ? { lazy: true } : {}),
      })),
    });
    const path = `p/${manager}/${digest(manifest).slice(0, 16)}/`;
    const dir = `/registry/${path}`;
    for (const [name, text] of Object.entries({
      ...assets,
      'mf-manifest.json': manifest,
      'plugin.json': JSON.stringify({ format: 2, manifest: 'mf-manifest.json' }),
    })) {
      data.set(`${dir}${name}`, text);
    }
    registry.plugins[manager] = { path, version, digest: digest(manifest) };
    return { path, version, digest: digest(manifest) };
  };
  const setWindows = (next) => { windows = [...next]; };
  const pluginCaches = () => [...storage.keys()].filter((name) => name.startsWith('og-plugin:'));
  return { make, publish, setWindows, pluginCaches, fetch };
}

const open = (kernel, path = '/', clientId = '', resultingClientId = '') => {
  const request = { url: origin + path, method: 'GET', mode: 'navigate', headers: new Headers() };
  return kernel.respond(request, kernel.route(request), clientId, resultingClientId);
};

test('refresh and new window load published updates and retain occupied old generations', async () => {
  const { make, publish, setWindows, pluginCaches } = fixture();
  const kernel = make();
  publish('1.0.0', 'v1', { 'legacy-1.txt': 'legacy one' });
  setWindows(['w1']);
  assert.equal(await (await open(kernel, '/', '', 'w1')).text(), 'v1');

  publish('2.0.0', 'v2', { 'legacy-2.txt': 'legacy two' });
  setWindows(['w1', 'w2']);
  assert.equal(await (await open(kernel, '/', '', 'w2')).text(), 'v2');
  assert.equal(pluginCaches().length, 2, 'the window on v1 keeps the old generation');
  assert.equal(await (await open(kernel, '/legacy-1.txt')).text(), 'legacy one');

  publish('3.0.0', 'v3');
  setWindows(['w1', 'w2', 'w3']);
  assert.equal(await (await open(kernel, '/', '', 'w3')).text(), 'v3');
  assert.equal(pluginCaches().length, 3, 'both older occupied generations are retained');
  assert.equal(await (await open(kernel, '/legacy-1.txt')).text(), 'legacy one');
  assert.equal(await (await open(kernel, '/legacy-2.txt')).text(), 'legacy two');

  // Refresh w1: its new client is on v3, so the unoccupied v1 cache is removed.
  setWindows(['w2', 'w3', 'w1b']);
  assert.equal(await (await open(kernel, '/', 'w1', 'w1b')).text(), 'v3');
  assert.equal(pluginCaches().length, 2);
  assert.equal((await open(kernel, '/legacy-1.txt')).status, 404);
  assert.equal(await (await open(kernel, '/legacy-2.txt')).text(), 'legacy two');

  // Refresh w2: both old generations are now unoccupied and removed.
  setWindows(['w3', 'w1b', 'w2b']);
  assert.equal(await (await open(kernel, '/', 'w2', 'w2b')).text(), 'v3');
  assert.equal(pluginCaches().length, 1);
  assert.equal((await open(kernel, '/legacy-2.txt')).status, 404);
});

test('closing an old window lets the next new window clean its generation', async () => {
  const { make, publish, setWindows, pluginCaches } = fixture();
  const kernel = make();
  publish('1.0.0', 'v1');
  setWindows(['w1']);
  assert.equal(await (await open(kernel, '/', '', 'w1')).text(), 'v1');

  publish('2.0.0', 'v2');
  setWindows(['w1', 'w2']);
  assert.equal(await (await open(kernel, '/', '', 'w2')).text(), 'v2');
  assert.equal(pluginCaches().length, 2);

  setWindows(['w2', 'w3']);
  assert.equal(await (await open(kernel, '/', '', 'w3')).text(), 'v2');
  assert.equal(pluginCaches().length, 1);
});

test('a window without a lease is kept conservative until it refreshes', async () => {
  const { make, publish, setWindows, pluginCaches } = fixture();
  const kernel = make();
  publish('1.0.0', 'v1');
  setWindows(['pre-existing']);
  assert.equal(await (await open(kernel, '/', '', 'w1')).text(), 'v1');

  publish('2.0.0', 'v2');
  setWindows(['pre-existing', 'w1', 'w2']);
  assert.equal(await (await open(kernel, '/', '', 'w2')).text(), 'v2');
  assert.equal(pluginCaches().length, 2, 'an unleased old window is treated as possibly occupied');

  setWindows(['w1', 'w2', 'pre-existing-refreshed']);
  assert.equal(await (await open(kernel, '/', 'pre-existing', 'pre-existing-refreshed')).text(), 'v2');
  assert.equal(pluginCaches().length, 2, 'the v1 window still keeps v1');

  setWindows(['w2', 'pre-existing-refreshed', 'w1b']);
  assert.equal(await (await open(kernel, '/', 'w1', 'w1b')).text(), 'v2');
  assert.equal(pluginCaches().length, 1);
});

test('registry failure while serving a navigation keeps the last working manager', async () => {
  const { make, publish, setWindows, fetch } = fixture();
  let offline = false;
  const kernel = make({
    fetch: async (url, init) => {
      if (offline) throw new Error('offline');
      return fetch(url, init);
    },
  });
  publish('1.0.0', 'v1');
  setWindows(['w1']);
  assert.equal(await (await open(kernel, '/', '', 'w1')).text(), 'v1');
  offline = true;
  setWindows(['w1', 'w2']);
  assert.equal(await (await open(kernel, '/', '', 'w2')).text(), 'v1');
});
