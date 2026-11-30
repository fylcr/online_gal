import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { mkdir, mkdtemp, readFile, rm, stat, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import test from 'node:test';
import { Kernel, KernelError, kernelPage } from '../packages/plugin-system/dist/index.js';
import { isPrerelease, parseRegistry } from '../packages/plugin-system/dist/registry.js';

import { createArchive, fetchManagerArtifact } from '../packages/plugin-system/scripts/manager-artifact.mjs';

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
  const make = (override = {}) => new Kernel({ origin, caches, fetch, defaultManager: manager, kernelVersion: 'test', allowUnsignedPreviews: true, ...options, ...override });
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
  publish('stable', '1.0.0', 'stable');
  assert.equal(await (await open(kernel)).text(), 'stable');
  const bad = publish('stable', '2.0.0-beta.1', 'misfiled beta');
  assert.deepEqual((await kernel.checkUpdates()).updated, []);
  await assert.rejects(kernel.install(source, { channel: 'stable' }), { code: 'not-in-registry' });
  assert(!hits.some((hit) => hit.startsWith(`/registry/${bad.path}`)));
  const alpha = publish('alpha', '0.1.0+legacy-alpha', 'alpha');
  const beta = publish('beta', '9.0.0-beta.1', 'beta');
  publish('stable', '1.1.0+my-build', 'stable update');
  assert.deepEqual((await kernel.checkUpdates()).updated, [manager]);
  assert.equal(await (await open(kernel)).text(), 'stable update');
  assert.equal(isPrerelease('1.1.0+my-build'), false);
  for (const { path } of [alpha, beta]) assert(!hits.some((hit) => hit.startsWith('/registry/' + path)));
});

const pkgHit = (hits, { path }) => hits.some((hit) => hit.startsWith('/registry/' + path));
const managerInfo = async (kernel) => (await kernel.status()).plugins.find((p) => p.id === manager);

test('the automatic manager starts on Alpha, then follows Beta and finally stable', async () => {
  const { kernel, make, publish, registry, hits } = fixture();
  const alpha = publish('alpha', '0.0.1-alpha', 'alpha');
  assert.equal(await (await open(kernel)).text(), 'alpha');
  assert.equal((await managerInfo(kernel)).channelPinned, false);
  assert(pkgHit(hits, alpha));
  const alpha2 = publish('alpha', '0.0.2-alpha', 'updated alpha');
  assert.deepEqual((await kernel.checkUpdates()).updated, [manager]);
  assert(pkgHit(hits, alpha2));

  // An invalid stable entry is ineligible: Beta outranks Alpha, even by a lower version number.
  const invalid = publish('stable', '5.0.0-beta.1', 'invalid stable');
  const beta = publish('beta', '0.0.1-beta', 'beta');
  hits.length = 0;
  const nextVisit = make();
  assert.deepEqual((await nextVisit.checkUpdates()).updated, [manager]);
  assert.equal(await (await open(nextVisit)).text(), 'beta');
  assert(pkgHit(hits, beta));
  assert(!pkgHit(hits, alpha2));
  assert(!pkgHit(hits, invalid));

  const stable = publish('stable', '1.0.0', 'stable');
  hits.length = 0;
  assert.deepEqual((await nextVisit.checkUpdates()).updated, [manager]);
  assert.equal(await (await open(nextVisit)).text(), 'stable');
  assert(pkgHit(hits, stable));
  assert(!pkgHit(hits, beta));
  assert(!pkgHit(hits, alpha2));
  assert.equal(registry.plugins[manager].version, '1.0.0');
});

test('the first navigation on a new kernel checks for channel changes before the old interval expires', async () => {
  const { kernel, make, publish } = fixture({ now: () => 100 });
  publish('alpha', '0.0.1-alpha', 'alpha');
  await kernel.ensureManager();
  publish('beta', '0.0.1-beta', 'beta');
  const sameKernel = make();
  await sameKernel.maybeCheckUpdates();
  assert.equal((await managerInfo(sameKernel)).channel, 'alpha');
  const nextKernel = make({ kernelVersion: 'test-2' });
  await nextKernel.maybeCheckUpdates();
  assert.equal((await managerInfo(nextKernel)).channel, 'beta');
});

test('fresh Beta default never downloads Alpha, even if the Beta candidate fails', async () => {
  for (const shouldFail of [false, true]) {
    const { kernel, publish, data, hits } = fixture();
    const alpha = publish('alpha', '9.0.0-alpha', 'alpha');
    const beta = publish('beta', '0.0.1-beta', 'beta');
    if (shouldFail) data.delete('/registry/' + beta.path + 'plugin.json');
    const response = await open(kernel);
    assert.equal(response.status, shouldFail ? 503 : 200);
    if (!shouldFail) assert.equal(await response.text(), 'beta');
    assert(pkgHit(hits, beta));
    assert(!pkgHit(hits, alpha));
  }
});

test('automatic lazy recovery follows only the eligible default; a failed update leaves the previous manager', async () => {
  const { kernel, publish, data, hits } = fixture();
  const alpha = publish('alpha', '0.0.1-alpha', 'alpha');
  await kernel.ensureManager();
  const beta = publish('beta', '0.1.0-beta', 'beta');
  const broken = publish('stable', '1.0.0', 'stable');
  data.delete('/registry/' + broken.path + 'index.html');
  hits.length = 0;
  assert.equal((await kernel.checkUpdates()).failed.length, 1);
  assert.equal(await version(kernel), alpha.version);
  assert(!pkgHit(hits, beta));
  publish('stable', '1.0.1', 'repaired stable');
  data.delete('/registry/' + alpha.path + 'engines/lazy.wasm');
  assert.equal(await (await open(kernel, '/engines/lazy.wasm')).text(), 'engine-repaired stable');
  assert.equal((await managerInfo(kernel)).channel, 'stable');
  assert(!pkgHit(hits, beta));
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
  assert.equal((await managerInfo(reopened)).channelPinned, true);
  publish('alpha', '0.0.2-alpha', 'new alpha');
  publish('stable', '1.1.0', 'new stable');
  assert.deepEqual((await reopened.checkUpdates()).updated, []);
  assert.equal(await (await open(reopened)).text(), 'alpha');
  await reopened.install(source, { channel: 'beta', activate: true });
  assert.equal(await (await open(reopened)).text(), 'beta');
  await reopened.install(source, { activate: true });
  assert.equal((await managerInfo(reopened)).channelPinned, false);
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
  for (const options of [{ allowUnsignedPreviews: false }, { fetchTrustRecord: async () => { throw new KernelError('attestation-unavailable', 'offline DNS'); } }]) {
    const { kernel, publish } = fixture(options);
    publish('stable', '1.0.0', 'stable');
    publish('alpha', '0.0.1-alpha', 'alpha');
    await kernel.ensureManager();
    await assert.rejects(kernel.install(source, { channel: 'alpha', activate: true }), { code: 'attestation-unavailable' });
    assert.equal(await version(kernel), '1.0.0');
  }
});

test('channel API and registry validate external input; chooser labels use text nodes', async () => {
  const { kernel, registry } = fixture();
  const request = new Request(`${origin}/__kernel/api/install`, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ source, channel: 'canary' }) });
  assert.equal((await (await kernel.respond(request, kernel.route(request))).json()).error.code, 'request-invalid');
  registry.channels.canary = { label: 'canary', plugins: {} };
  assert.throws(() => parseRegistry(registry), { code: 'registry-invalid' });
  assert.match(kernelPage('test'), /跟随默认/);
  assert.match(kernelPage('test'), /检查更新/);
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

test('a locked Beta-only build has no stable registry entry or executable static manager', async (t) => {
  const tmp = await mkdtemp(join(tmpdir(), 'onlinegal-beta-lock-'));
  t.after(() => rm(tmp, { recursive: true, force: true }));
  const lockPath = join(tmp, 'beta.json');
  const appDir = join(tmp, 'app');
  const out = join(tmp, 'site');
  const archivePath = join(tmp, 'manager.tar.gz');
  const fixturePath = join(tmp, 'github.mjs');
  const asset = 'online-gal.manager-0.0.2-beta.1_fixture.tar.gz';
  const releaseTag = 'manager-v0.0.2-beta.1';
  const version = '0.0.2-beta.1+fixture';
  const page = 'fixture-beta-manager';
  const manifest = JSON.stringify({ format: 1,
    manifest: { id: manager, version, name: 'Beta manager', role: 'manager', provenance: 'official', apiVersion: 1 },
    files: [{ path: 'index.html', size: page.length, sha256: digest(page) }],
  });
  const archive = createArchive(new Map([['plugin.json', JSON.stringify({ format: 2, manifest: 'mf-manifest.json' })],
    ['mf-manifest.json', manifest], ['index.html', page]]));
  const lock = { format: 1, repository: 'alice/project', releaseTag, asset, version, sourceSha: '0'.repeat(40),
    archiveSha256: digest(archive), manifestSha256: digest(manifest) };
  await writeFile(archivePath, archive);
  await writeFile(lockPath, JSON.stringify(lock));
  await mkdir(appDir);
  await writeFile(join(appDir, 'index.html'), '<body>stable-root-fixture</body>');
  await writeFile(fixturePath, [
    'import { readFile } from "node:fs/promises";',
    'globalThis.fetch = async (url) => {',
    'if (url.endsWith("/tags/"+' + JSON.stringify(releaseTag) + ')) return Response.json(' + JSON.stringify({ tag_name: releaseTag, assets: [{ name: asset, id: 42 }] }) + ');',
    'if (url.endsWith("/assets/42")) return new Response(await readFile(' + JSON.stringify(archivePath) + '));',
    'throw new Error("unexpected URL"); };',
  ].join('\n'));
  const build = (extra = []) => spawnSync(process.execPath, ['--import', pathToFileURL(fixturePath).href, 'packages/plugin-system/scripts/build-site.mjs',
    '--app-dist', appDir, '--out', out, '--beta-lock', lockPath, ...extra], {
    encoding: 'utf8', timeout: 15_000, env: { ...process.env, CF_PAGES: '', ONLINE_GAL_CA_BUILD_TOKEN: '',
      ONLINE_GAL_ALPHA_LOCK: '', ONLINE_GAL_PUBLISH_STABLE: undefined, ONLINE_GAL_MANAGER_GITHUB_TOKEN: '' },
  });
  const result = build();
  assert.equal(result.status, 0, result.stderr);
  const getRegistry = async () => JSON.parse(await readFile(join(out, 'registry/index.json'), 'utf8'));
  const r = await getRegistry();
  assert.equal(r.plugins[manager], undefined);
  assert.equal(r.channels.beta.label, 'v0.0.2-beta.1');
  assert.equal(r.channels.beta.plugins[manager].digest, lock.manifestSha256);
  const root = await readFile(join(out, 'index.html'), 'utf8');
  assert.match(root, /正在启动插件系统/);
  assert(!root.includes('stable-root-fixture') && !root.includes(page));

  // Place the separate static app outside the build output and test the stable publication flag separately.
  const combined = build(['--publish-stable', '1']);
  assert.equal(combined.status, 0, combined.stderr);
  assert((await getRegistry()).plugins[manager]);
  assert.match(await readFile(join(out, 'index.html'), 'utf8'), /stable-root-fixture/);

  await writeFile(lockPath, JSON.stringify({ ...lock, manifestSha256: 'f'.repeat(64) }));
  const invalid = build();
  assert.equal(invalid.status, 1);
  assert.match(invalid.stderr, /the Beta manager manifest does not match the lock/);
  await assert.rejects(stat(join(out, 'registry/index.json')), { code: 'ENOENT' });
});

test('Pages production refuses to publish prerelease without signing', async (t) => {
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
