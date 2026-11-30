import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { mkdtemp, rm, stat, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { Kernel, KernelError, kernelPage } from '../packages/plugin-system/dist/index.js';
import { isPrerelease, parseRegistry } from '../packages/plugin-system/dist/registry.js';

import { fetchManagerArtifact } from '../packages/plugin-system/scripts/manager-artifact.mjs';

const origin = 'https://example.test';
const manager = 'online-gal.manager';
const diagnostics = 'online-gal.diagnostics';
const digest = (text) => createHash('sha256').update(text).digest('hex');

function fixture(options = {}) {
  const data = new Map();
  const hits = [];
  const storage = new Map();
  const registry = { format: 1, plugins: {}, channels: { alpha: { label: 'v0.0.1alpha', plugins: {} }, beta: { label: 'Beta', plugins: {} } } };
  const fetch = async (url) => {
    const path = new URL(url).pathname;
    hits.push(path);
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
  const make = () => new Kernel({ origin, caches, fetch, defaultManager: manager, kernelVersion: 'test', ...options });
  const publish = (channel, version, page, id = manager) => {
    const assets = {
      [id === manager ? 'index.html' : 'diagnostics-worker.js']: page,
      ...(id === manager ? { 'engines/lazy.wasm': `engine-${page}` } : {}),
    };
    const manifest = JSON.stringify({
      format: 1,
      manifest: { id, name: id, apiVersion: 1, provenance: 'official', version, ...(id === manager ? { role: 'manager' } : {}) },
      files: Object.entries(assets).map(([path, text]) => ({ path, size: Buffer.byteLength(text), sha256: digest(text), ...(path.endsWith('.wasm') ? { lazy: true } : {}) })),
    });
    const path = `p/${id}/${digest(manifest).slice(0, 16)}/`;
    const dir = `/registry/${path}`;
    for (const [name, text] of Object.entries({ ...assets, 'mf-manifest.json': manifest, 'plugin.json': JSON.stringify({ format: 2, manifest: 'mf-manifest.json' }) })) {
      data.set(`${dir}${name}`, text);
    }
    const entry = { path, version, digest: digest(manifest) };
    (channel === 'stable' ? registry : registry.channels[channel]).plugins[id] = entry;
    return entry;
  };
  return { kernel: make(), make, publish, hits, registry, data, storage };
}

const open = (kernel, path = '/') => {
  const req = { url: origin + path, method: 'GET', mode: 'navigate', headers: new Headers() };
  return kernel.respond(req, kernel.route(req));
};
const version = async (kernel) => (await kernel.status()).plugins.find((p) => p.id === manager).version;
const source = `official:${manager}`;

test('first visit and stable update do not read any prerelease package', async () => {
  const { kernel, publish, hits } = fixture();
  const alpha = publish('alpha', '0.1.0+legacy-alpha', 'alpha');
  const beta = publish('beta', '9.0.0-beta.1', 'beta');
  publish('stable', '1.0.0', 'stable');
  assert.equal(await (await open(kernel)).text(), 'stable');
  const bad = publish('stable', '2.0.0-beta.1', 'misfiled beta');
  assert.deepEqual((await kernel.checkUpdates()).updated, []);
  await assert.rejects(kernel.install(source), { code: 'not-in-registry' });
  for (const { path } of [alpha, beta, bad]) assert(!hits.some((hit) => hit.startsWith(`/registry/${path}`)));
  publish('stable', '1.1.0+my-build', 'stable update');
  assert.deepEqual((await kernel.checkUpdates()).updated, [manager]);
  assert.equal(await (await open(kernel)).text(), 'stable update');
  assert.equal(isPrerelease('1.1.0+my-build'), false);
});

test('manual selection persists, stays pinned on ordinary updates and returns to stable', async () => {
  const { kernel, make, publish } = fixture();
  publish('stable', '1.0.0', 'stable');
  publish('alpha', '0.1.0+archived-artifact', 'alpha');
  publish('alpha', '0.0.1-alpha+diag', 'diag', diagnostics);
  publish('beta', '2.0.0-beta.1', 'beta');
  await kernel.ensureManager();
  await assert.rejects(kernel.install(`official:${diagnostics}`), { code: 'not-in-registry' });
  await assert.rejects(kernel.install('github:alice/manager@v1', { channel: 'alpha' }), { code: 'source-invalid' });
  assert.equal((await kernel.install(source, { channel: 'alpha', activate: true })).channel, 'alpha');
  assert.equal((await kernel.install(`official:${diagnostics}`)).channel, 'alpha');
  const worker = await open(kernel, `/__plugins/${diagnostics}/diagnostics-worker.js`);
  assert.equal(worker.headers.get('content-security-policy'), "default-src 'none'");
  assert.equal(await worker.text(), 'diag');
  const reopened = make();
  publish('alpha', '0.0.2-alpha', 'new alpha');
  publish('stable', '1.1.0', 'new stable');
  assert.deepEqual((await reopened.checkUpdates()).updated, []);
  assert.equal(await (await open(reopened)).text(), 'alpha');
  await reopened.install(source, { channel: 'beta', activate: true });
  assert.equal(await (await open(reopened)).text(), 'beta');
  await reopened.install(source, { channel: 'stable', activate: true });
  assert.equal(await (await open(reopened)).text(), 'new stable');
  assert.equal(await version(reopened), '1.1.0');
});

test('missing prerelease lazy bytes and evicted caches do not switch channel or version', async () => {
  const { kernel, publish, data, hits, storage } = fixture();
  publish('stable', '1.0.0', 'stable');
  const first = publish('alpha', '0.0.1-alpha', 'alpha');
  await kernel.install(source, { channel: 'alpha', activate: true });
  const next = publish('alpha', '0.0.2-alpha', 'new alpha');
  data.delete(`/registry/${first.path}engines/lazy.wasm`);
  assert.equal((await open(kernel, '/engines/lazy.wasm')).status, 503);
  assert.equal(await version(kernel), first.version);
  for (const cache of storage.values()) cache.delete(`${origin}/__kernel/file/index.html`);
  assert.equal((await open(kernel)).status, 503);
  assert.equal(await version(kernel), first.version);
  assert(!hits.some((p) => p.startsWith(`/registry/${next.path}`)));
});

test('preview install fails closed when configured trust cannot verify it', async () => {
  const { kernel, publish } = fixture({ fetchTrustRecord: async () => { throw new KernelError('attestation-unavailable', 'offline DNS'); } });
  publish('stable', '1.0.0', 'stable');
  publish('alpha', '0.0.1-alpha', 'alpha');
  await kernel.ensureManager();
  await assert.rejects(kernel.install(source, { channel: 'alpha', activate: true }), { code: 'attestation-unavailable' });
  assert.equal(await version(kernel), '1.0.0');
});

test('channel API and registry validate external input; chooser labels use text nodes', async () => {
  const { kernel, registry } = fixture();
  const request = new Request(`${origin}/__kernel/api/install`, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ source, channel: 'canary' }) });
  assert.equal((await (await kernel.respond(request, kernel.route(request))).json()).error.code, 'request-invalid');
  registry.channels.canary = { label: 'canary', plugins: {} };
  assert.throws(() => parseRegistry(registry), { code: 'registry-invalid' });
  assert.match(kernelPage('test'), /textContent='选择 '/);
  assert.match(kernelPage('test'), /检查正式更新/);
  assert.ok(kernelPage('test').includes('<a href="/" target="_blank" rel="noopener">在新标签页打开管理器</a>'));
});

test('anonymous Release download can recover from a forbidden API asset without weakening the lock', async (t) => {
  const tmp = await mkdtemp(join(tmpdir(), 'onlinegal-asset-download-'));
  t.after(() => rm(tmp, { recursive: true, force: true }));
  const lockPath = join(tmp, 'lock.json');
  const asset = 'online-gal.manager-fixture.tar.gz';
  const releaseTag = 'manager-v0.0.1-alpha-fixture';
  const bytes = 'fixture bytes';
  await writeFile(lockPath, JSON.stringify({ format: 1, repository: 'alice/project', releaseTag, asset,
    archiveSha256: digest(bytes), sourceSha: '0'.repeat(40) }));
  const url = 'https://github.com/alice/project/releases/download/' + releaseTag + '/' + asset;
  const signed = 'https://release-assets.githubusercontent.com/fixture';
  for (const failure of ['api quota', 'asset quota', 'expired redirect']) {
    const fetcher = async (input, options) => {
      const u = new URL(input);
      if (u.pathname.includes('/tags/')) return failure === 'api quota' ? new Response('', { status: 429 }) : Response.json({ tag_name: releaseTag, assets: [{ name: asset, id: 42 }] });
      if (u.pathname.includes('/assets/')) return failure === 'asset quota' ? new Response('', { status: 403 }) : Response.redirect(signed + '-old', 302);
      if (String(u) === signed + '-old') return new Response('', { status: 403 });
      if (String(u) === url) {
        assert.equal(options.headers, undefined);
        assert.equal(options.redirect, 'manual');
        return Response.redirect(signed, 302);
      }
      assert.equal(String(u), signed);
      return new Response(bytes);
    };
    assert.equal(String(await fetchManagerArtifact({ lockPath, fetcher })), bytes);
    await assert.rejects(fetchManagerArtifact({ lockPath, token: 'fixture', fetcher }), /HTTP (403|429)/);
    await assert.rejects(fetchManagerArtifact({ lockPath, fetcher: (u, o) => String(u) === signed ? new Response('bad bytes') : fetcher(u, o) }), /locked SHA-256/);
    await assert.rejects(fetchManagerArtifact({ lockPath, fetcher: (u, o) => String(u) === url ? Response.redirect('https://example.test/asset') : fetcher(u, o) }), /outside the allowed download hosts/);
  }
});

test('a bad Alpha lock fails before a registry can be published', async (t) => {
  const tmp = await mkdtemp(join(tmpdir(), 'onlinegal-asset-lock-'));
  t.after(() => rm(tmp, { recursive: true, force: true }));
  const lockPath = join(tmp, 'bad-lock.json');
  await writeFile(join(tmp, 'index.html'), '<body>stable</body>');
  await writeFile(lockPath, '{}');
  const result = spawnSync(process.execPath, ['packages/plugin-system/scripts/build-site.mjs', '--app-dist', tmp,
    '--out', join(tmp, 'site'), '--alpha-lock', lockPath], {
    encoding: 'utf8', timeout: 15_000, env: { ...process.env, CF_PAGES: '', ONLINE_GAL_CA_BUILD_TOKEN: '' },
  });
  assert.equal(result.status, 1);
  assert.match(result.stderr, /invalid Alpha channel lock/);
  await assert.rejects(stat(join(tmp, 'site', 'registry', 'index.json')), { code: 'ENOENT' });
});

test('Pages production refuses to publish Alpha without signing', async (t) => {
  const tmp = await mkdtemp(join(tmpdir(), 'onlinegal-release-channel-'));
  t.after(() => rm(tmp, { recursive: true, force: true }));
  await writeFile(join(tmp, 'index.html'), '<body>stable</body>');
  const result = spawnSync(process.execPath, ['packages/plugin-system/scripts/build-site.mjs', '--app-dist', tmp,
    '--out', join(tmp, 'site'), '--alpha-lock', 'unreadable-lock.json'], {
    encoding: 'utf8', timeout: 15_000, env: { ...process.env, CF_PAGES: '1', CF_PAGES_BRANCH: 'main',
      ONLINE_GAL_CA_BOOTSTRAP: '', ONLINE_GAL_CA_BUILD_TOKEN: '', ONLINE_GAL_SITE: '{"v":1,"productionBranch":"main"}' },
  });
  assert.equal(result.status, 1);
  assert.match(result.stderr, /requires signed official packages/);
});
