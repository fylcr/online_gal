#!/usr/bin/env node
/**
 * Builds the deployable site (Cloudflare Pages output) from the plugin system
 * and the official plugins:
 *
 *   dist/site/
 *     index.html                      the default manager as static pages + /sw.js registration script
 *     sw.js                           the plugin system (Service Worker kernel)
 *     _headers                        Cloudflare Pages cache rules
 *     registry/index.json             official plugin registry
 *     registry/p/<id>/<hash>/         plugin.json + mf-manifest.json + the plugin's files
 *
 * There is deliberately no top-level 404.html: Cloudflare Pages then serves
 * index.html for every unknown path, so a deep link opened before the worker
 * is installed still lands on the manager.
 *
 *   node scripts/build-site.mjs [--app-dist <dir>] [--out <dir>] [--github-raw <url>]
 *
 * `--github-raw` replaces https://raw.githubusercontent.com/ for end-to-end
 * tests against a local fake; production builds never set it.
 *
 * Needs `tsc -b packages/plugin-system` and a built manager (`apps/app/dist`);
 * the root `build:site` script runs both first.
 */
import { createHash } from 'node:crypto';
import { copyFile, mkdir, mkdtemp, readdir, readFile, rename, rm, stat, writeFile } from 'node:fs/promises';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { build } from 'esbuild';

import { readCfRouteConfig } from '../../../functions/__cf/route-config.mjs';
import { BUNDLE_FILE, PACKAGE_FILE, microCaCommitment, microCaFingerprint, parseBundle, verifyBundle } from '../dist/index.js';
import { officialPackagePath } from '../dist/release-metadata.js';
import { parseRegistry } from '../dist/registry.js';
import { buildDiagnosticsArtifact, stageDiagnosticsArtifact } from './diagnostics-artifact.mjs';
import { DEFAULT_LAZY, fetchManagerArtifact, inspectManagerArtifact } from './manager-artifact.mjs';
import { fileListHash, packDirectory } from './pack-plugin.mjs';
import { signPlugin } from './sign-plugin.mjs';
import { siteSigning } from './site-signing.mjs';
import { manifestName, runtimeInventory } from '../../../ports/catsystem2/release.mjs';
import { ALPHA_DISPLAY, ALPHA_VERSION, ALPHA_ENGINES, alphaInputs, assertAlphaFiles } from '../../../ports/lib/alpha-build.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const pkgRoot = resolve(here, '..');
const repoRoot = resolve(pkgRoot, '../..');

const DEFAULT_MANAGER = 'online-gal.manager';

const MANAGER = {
  dir: (args) => resolve(args['app-dist'] ?? join(repoRoot, 'apps/app/dist')),
  manifest: join(repoRoot, 'apps/app/plugin.manifest.json'),
  packageJson: join(repoRoot, 'apps/app/package.json'),
};

function parseArgs(argv) {
  const args = {};
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    if (arg === '--manager-artifact') {
      args['manager-artifact'] = true;
      continue;
    }
    if (!arg.startsWith('--') || !argv[i + 1] || argv[i + 1].startsWith('--')) {
      throw new Error(`invalid argument "${arg}"`);
    }
    args[arg.slice(2)] = argv[++i];
  }
  return args;
}

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
const readJson = async (path) => JSON.parse(await readFile(path, 'utf8'));

async function bundleKernel(version, githubRaw, signing) {
  const result = await build({
    entryPoints: [join(pkgRoot, 'src/sw.ts')],
    bundle: true,
    write: false,
    // Classic script: module Service Workers are missing from older Firefox.
    format: 'iife',
    platform: 'browser',
    target: 'es2022',
    minify: true,
    sourcemap: false,
    outfile: 'sw.js',
    conditions: ['development'],
    define: {
      __KERNEL_VERSION__: JSON.stringify(version),
      __DEFAULT_MANAGER__: JSON.stringify(DEFAULT_MANAGER),
      __GITHUB_RAW__: JSON.stringify(githubRaw),
      // Compared instead of localhost by the site-admin check (openspec cf-account-admin design.md A6).
      __SITE_HOST__: JSON.stringify(process.env.SITE_HOST || 'onlinegal.de5.net'),
      __ATTESTATION_HOST__: JSON.stringify(signing.trust?.host ?? null),
      __ALLOW_LOCAL_UNSIGNED_PREVIEWS__: JSON.stringify(signing.mode === 'unsigned' && process.env.CF_PAGES !== '1'),
    },
    logLevel: 'warning',
  });
  const js = result.outputFiles.find((file) => file.path.endsWith('.js'));
  return { js: js.contents };
}

async function packLocalManager(dir, bundle) {
  try {
    await stat(join(dir, 'index.html'));
  } catch {
    throw new Error(`${dir} has no index.html; build the manager first (pnpm --filter @online-gal/app build)`);
  }
  const base = await readJson(MANAGER.manifest);
  const { version } = await readJson(MANAGER.packageJson);
  const probe = await packDirectory({ dir, manifest: { ...base, version }, lazy: DEFAULT_LAZY });
  const manifest = { ...base, version: `${version}+${fileListHash(probe.files).slice(0, 12)}` };
  return packDirectory({ dir, manifest, lazy: DEFAULT_LAZY, bundle });
}

async function stageManager(artifact, dir, bundle) {
  const files = [];
  for (const item of artifact.package.files) {
    const abs = join(dir, item.path);
    await mkdir(dirname(abs), { recursive: true });
    await writeFile(abs, artifact.entries.get(item.path));
    files.push({ ...item, abs });
  }
  const envelope = bundle
    ? Buffer.from(`${JSON.stringify({ ...artifact.envelope, bundle }, null, 1)}\n`)
    : artifact.entries.get(PACKAGE_FILE);
  console.log(`  manager artifact: ${artifact.archiveSha256}`);
  return { pkg: artifact.package, files, bytes: artifact.manifestBytes, digest: artifact.manifestSha256, envelope };
}

async function publishOfficialPlugin(packed, out, signing) {
  const { manifest } = packed.pkg;
  const { token, host, trust } = signing;
  const { bytes, envelope, digest, files } = packed;
  const bundle = token ? await signPlugin(bytes, { token, siteHost: host }) : null;
  if (bundle) {
    // S13 also binds the build to the configured CA commitment. Manual signing
    // self-checks the proof against the CA authenticated by the issuing endpoint.
    const salt = trust?.salt ?? 'build';
    const hash = trust?.hash ?? await microCaCommitment(await microCaFingerprint(bundle.ca), 'cf-pages', salt);
    await verifyBundle(parseBundle(bundle), bytes, { salt, hashes: [hash] }, manifest.id);
  }
  const pending = await mkdtemp(join(out, 'registry', '.pack-'));
  let path;
  try {
    for (const file of files) {
      const dest = join(pending, file.path);
      await mkdir(dirname(dest), { recursive: true });
      await copyFile(file.abs, dest);
    }
    // Format 2: registry digest is the SHA-256 of mf-manifest.json alone.
    await writeFile(join(pending, 'mf-manifest.json'), bytes);
    await writeFile(join(pending, 'plugin.json'), envelope);
    const bundleBytes = bundle ? Buffer.from(`${JSON.stringify(bundle, null, 1)}\n`) : undefined;
    if (bundleBytes) await writeFile(join(pending, BUNDLE_FILE), bundleBytes);
    path = await officialPackagePath(manifest.id, envelope, bytes, bundleBytes);
    const target = join(out, 'registry', path);
    await mkdir(dirname(target), { recursive: true });
    await rename(pending, target);
  } finally {
    await rm(pending, { recursive: true, force: true });
  }
  const total = files.reduce((sum, file) => sum + file.size, 0);
  const lazyFiles = files.filter((file) => file.lazy);
  const eager = total - lazyFiles.reduce((sum, file) => sum + file.size, 0);
  console.log(
    `  ${manifest.id} ${manifest.version}: ${files.length} files, ${(total / 1048576).toFixed(1)} MiB (${(eager / 1048576).toFixed(1)} MiB at install, ${lazyFiles.length} lazy)`,
  );
  return [
    manifest.id,
    {
      version: manifest.version,
      digest,
      path,
      name: manifest.name,
      ...(manifest.description === undefined ? {} : { description: manifest.description }),
      ...(manifest.role === undefined ? {} : { role: manifest.role }),
    },
  ];
}

async function packAlpha(lockPath, staging, out, signing, alphaOnly) {
  const lock = await readJson(lockPath);
  const isHash = (value) => typeof value === 'string' && /^[a-f0-9]{64}$/.test(value);
  if (!lock.releaseTag?.startsWith('manager-v' + ALPHA_VERSION + '-') ||
      !isHash(lock.manifestSha256) || !isHash(lock.diagnostics?.manifestSha256) ||
      !Array.isArray(lock.engines) || lock.engines.length !== Object.keys(ALPHA_ENGINES).length) {
    throw new Error('invalid Alpha channel lock');
  }
  for (const [id, expected] of Object.entries(ALPHA_ENGINES)) {
    const locked = lock.engines.find((entry) => entry?.id === id);
    if (!Array.isArray(locked?.files) || locked.files.length !== expected.files.length ||
        !expected.files.every((name) => locked.files.some((file) => file?.name === name))) {
      throw new Error('the Alpha lock does not describe the expected runtime files for ' + id);
    }
  }
  const options = { lockPath, token: process.env.ONLINE_GAL_MANAGER_GITHUB_TOKEN };
  const [archive, diagnosticsArchive] = await Promise.all([
    fetchManagerArtifact(options), fetchManagerArtifact({ ...options, companion: 'diagnostics' }),
  ]);
  const manager = inspectManagerArtifact(archive);
  if (manager.manifestSha256 !== lock.manifestSha256) throw new Error('the Alpha manager manifest does not match the lock');
  // The locked manifest authenticates the entire upstream tree, without
  // duplicating hundreds of hashes in the channel lock or installing a port on Pages.
  const cat = lock.engines.find(({ id }) => id === 'catsystem2');
  const inventory = runtimeInventory(manager.entries.get('engines/catsystem2/' + manifestName));
  if (cat.files[0].sha256 !== inventory[0].sha256 || cat.files[0].size !== inventory[0].size) {
    throw new Error('the CatSystem2 manifest does not match the Alpha lock');
  }
  assertAlphaFiles(manager.package.files, lock.engines.map(entry => entry === cat ? { ...entry, files: inventory } : entry), { requireLazyArchives: true });
  const worker = manager.package.files.find(({ path }) => path === 'ons-host/ons-worker.js');
  if (!worker || worker.lazy) throw new Error('the Alpha manager requires an eager ONS Worker');
  const bundle = signing.token ? BUNDLE_FILE : undefined;
  const diagnostics = await stageDiagnosticsArtifact(diagnosticsArchive, join(staging, 'alpha-diagnostics'), bundle);
  if (diagnostics.digest !== lock.diagnostics.manifestSha256) throw new Error('the Alpha diagnostics manifest does not match the lock');
  // Script managers fetch the install URL outside the page's service worker.
  // On an Alpha-only site the root contains just the bootstrap HTML.
  if (alphaOnly) {
    const script = 'onlinegal-script.user.js';
    const legacy = 'vfs-fuckcors.user.js';
    const installer = manager.entries.get(script);
    if (installer) await writeFile(join(out, script), installer);
    // Preserve the original install URL, including when rolling back the manager.
    const alias = installer ?? manager.entries.get(legacy);
    if (alias) await writeFile(join(out, legacy), alias);
  }
  return { label: ALPHA_DISPLAY, plugins: Object.fromEntries([
    await publishOfficialPlugin(await stageManager(manager, join(staging, 'alpha-manager'), bundle), out, signing),
    await publishOfficialPlugin(diagnostics, out, signing),
  ]) };
}

async function packBeta(lockPath, staging, out, signing) {
  const lock = await readJson(lockPath);
  const version = /^\d+\.\d+\.\d+-beta(?:\.[0-9A-Za-z-]+)*(?:\+[0-9A-Za-z.-]+)?$/;
  if (!version.test(lock?.version ?? '') || !/^[0-9a-f]{64}$/.test(lock.manifestSha256 ?? '') ||
      lock.releaseTag !== 'manager-v' + lock.version.split('+', 1)[0]) {
    throw new Error('invalid Beta channel lock');
  }
  const manager = inspectManagerArtifact(await fetchManagerArtifact({ lockPath, token: process.env.ONLINE_GAL_MANAGER_GITHUB_TOKEN }));
  if (manager.manifestSha256 !== lock.manifestSha256 || manager.package.manifest.version !== lock.version) {
    throw new Error('the Beta manager manifest does not match the lock');
  }
  const packed = await stageManager(manager, join(staging, 'beta-manager'), signing.token ? BUNDLE_FILE : undefined);
  return { label: 'v' + lock.version.split('+', 1)[0], plugins: Object.fromEntries([await publishOfficialPlugin(packed, out, signing)]) };
}

/**
 * Registers the plugin system after load and the first contentful paint. A page
 * without Paint Timing crosses a rendering opportunity before registering.
 * Once the worker controls the site, the same pages are answered from its cache.
 * A hard reload bypasses that cache, so reload once to restore the selected manager.
 */
const REGISTER_SCRIPT = `<script>(() => {
  if (window.__onlineGalPlugins || !('serviceWorker' in navigator)) return;
  window.__onlineGalPlugins = true;
  const reloadOnce = () => {
    try {
      const last = Number(sessionStorage.getItem('online-gal.reload') || 0);
      if (Date.now() - last < 10000) return;
      sessionStorage.setItem('online-gal.reload', String(Date.now()));
      location.reload();
    } catch {}
  };
  const start = () => navigator.serviceWorker
    .register('/sw.js', { scope: '/', updateViaCache: 'none' })
    .then((registration) => {
      if (!navigator.serviceWorker.controller && registration.active && !registration.installing && !registration.waiting) reloadOnce();
    })
    .catch((error) => console.warn('[plugin-system] could not register', error));
  const canObservePaint = typeof PerformanceObserver === 'function' && PerformanceObserver.supportedEntryTypes?.includes('paint');
  let started = false;
  let waitingForFrame = false;
  let framePassed = false;
  let observer;
  const afterLoad = () => {
    if (started || document.visibilityState !== 'visible') return;
    if (canObservePaint) {
      if (!performance.getEntriesByName('first-contentful-paint', 'paint').length) {
        if (!observer) {
          observer = new PerformanceObserver(() => afterLoad());
          observer.observe({ type: 'paint', buffered: true });
        }
        return;
      }
    } else if (!framePassed) {
      if (!waitingForFrame) {
        waitingForFrame = true;
        requestAnimationFrame(() => requestAnimationFrame(() => {
          framePassed = true;
          afterLoad();
        }));
      }
      return;
    }
    started = true;
    observer?.disconnect();
    document.removeEventListener('visibilitychange', afterLoad);
    start();
  };
  const loaded = () => {
    document.addEventListener('visibilitychange', afterLoad);
    afterLoad();
  };
  if (document.readyState === 'complete') loaded();
  else addEventListener('load', loaded, { once: true });
})();</script>`;

const bootstrapPage = (link, label) => `<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>插件系统</title><h1>插件系统</h1><p>正在启动插件系统。未能启动时，请先<a href="${link}">${label}</a>再试。</p><script>navigator.serviceWorker?.addEventListener('controllerchange',()=>location.reload(),{once:true});</script>${REGISTER_SCRIPT}</html>`;

/** Names the site root keeps for itself; the manager build must not use them. */
const RESERVED = new Set(['registry', '__kernel', '__plugins', '__ca', '__cf', 'sw.js', 'sw.js.map', '_headers', '_routes.json']);

/** Copies the default manager to the site root as plain static pages that register the worker. */
async function copyManagerToRoot(dir, out) {
  const clash = (await readdir(dir)).filter((name) => RESERVED.has(name));
  if (clash.length > 0) throw new Error(`the manager build uses names the site root keeps: ${clash.join(', ')}`);
  let pages = 0;
  for (const entry of await readdir(dir, { recursive: true, withFileTypes: true })) {
    if (!entry.isFile()) continue;
    const src = join(entry.parentPath ?? entry.path, entry.name);
    const dest = join(out, relative(dir, src));
    await mkdir(dirname(dest), { recursive: true });
    if (!entry.name.endsWith('.html') || relative(dir, src).replaceAll('\\', '/').startsWith('engines/')) {
      await copyFile(src, dest);
      continue;
    }
    const html = await readFile(src, 'utf8');
    const at = html.lastIndexOf('</body>');
    await writeFile(dest, at === -1 ? html + REGISTER_SCRIPT : html.slice(0, at) + REGISTER_SCRIPT + html.slice(at));
    pages++;
  }
  console.log(`  site root: the manager as static pages (${pages} html pages register /sw.js)`);
}


// Cloudflare joins values when several rules match one path, so the patterns
// here never set the same header twice. `/*` carries the isolation headers the
// kernel adds to everything it serves, so the first visit, before the worker
// exists, behaves the same.
const HEADERS = `/*
  Cross-Origin-Opener-Policy: same-origin
  Cross-Origin-Embedder-Policy: credentialless
  X-Content-Type-Options: nosniff
/sw.js
  Cache-Control: no-cache
/registry/index.json
  Cache-Control: no-cache
/registry/p/*
  Cache-Control: public, max-age=31536000, immutable
  Access-Control-Allow-Origin: *
`;

async function pagesRoutes(env) {
  const include = ['/__ca/*'];
  try {
    const cf = await readCfRouteConfig(env);
    if (cf !== null) include.push(`/__cf/${cf.segment}/*`);
  } catch {
    // Keep static delivery and CA signing available if relay configuration is invalid.
    console.warn('[plugin-system] Cloudflare admin relay configuration is invalid; relay disabled');
  }
  return { version: 1, include, exclude: [] };
}

async function buildSite(args, out, dir, packed, signing, diagnostics, staging, alphaLock, betaLock) {
  if (packed && packed.pkg.manifest.id !== DEFAULT_MANAGER) throw new Error(`the site root must serve ${DEFAULT_MANAGER}`);
  if (packed && (alphaLock || betaLock) && packed.pkg.manifest.version.split('+', 1)[0].includes('-')) {
    throw new Error('the default manager must be a stable version');
  }
  await rm(out, { recursive: true, force: true });
  await mkdir(join(out, 'registry'), { recursive: true });
  console.log(`building ${out}`);
  const log = {
    bootstrap: '生产引导构建，官方包未签名，启用 CA 路由',
    required: '生产签名构建，必须签名并自验所有官方包',
    preview: '预览构建，官方包未签名',
    manual: '手动签名构建，必须签名并自验所有官方包',
    unsigned: '未启用 ONLINE_GAL_CA_BUILD_TOKEN 签名，官方包未签名',
  };
  console.log(`[plugin-system] ${log[signing.mode]}`);
  const plugins = Object.fromEntries(packed ? [await publishOfficialPlugin(packed, out, signing)] : []);
  if (diagnostics) {
    const [id, entry] = await publishOfficialPlugin(diagnostics, out, signing);
    plugins[id] = entry;
  }
  const channels = {};
  if (alphaLock) channels.alpha = await packAlpha(resolve(repoRoot, alphaLock), staging, out, signing, !packed && !betaLock);
  if (betaLock) channels.beta = await packBeta(resolve(repoRoot, betaLock), staging, out, signing);
  const registry = parseRegistry({ format: 1, plugins, ...(alphaLock || betaLock ? { channels } : {}) });
  await writeFile(join(out, 'registry/index.json'), `${JSON.stringify(registry, null, 1)}\n`);

  // The version is stamped into the bundle, so hash a provisional build first.
  const { version } = await readJson(join(pkgRoot, 'package.json'));
  const githubRaw = args['github-raw'] ?? 'https://raw.githubusercontent.com/';
  if (!/^https?:\/\/[^/]+\/(?:.*\/)?$/.test(githubRaw)) throw new Error('--github-raw must be an http(s) URL ending in /');
  const provisional = await bundleKernel(version, githubRaw, signing);
  const kernelVersion = `${version}+${sha256(provisional.js).slice(0, 12)}`;
  const kernel = await bundleKernel(kernelVersion, githubRaw, signing);
  await writeFile(join(out, 'sw.js'), kernel.js);
  console.log(`  kernel ${kernelVersion}: sw.js ${(kernel.js.byteLength / 1024).toFixed(1)} KiB`);

  if (packed) await copyManagerToRoot(dir, out);
  else await writeFile(join(out, 'index.html'), bootstrapPage('/__kernel/', '打开插件系统'));
  await mkdir(join(out, '__kernel'), { recursive: true });
  await writeFile(join(out, '__kernel/index.html'), bootstrapPage('/', '回到首页'));
  await writeFile(join(out, '_headers'), HEADERS);
  // Pages consumes this manifest as deployment routing metadata. The kernel and static assets
  // receive neither the route segment nor its derivation inputs.
  await writeFile(join(out, '_routes.json'), `${JSON.stringify(await pagesRoutes(process.env), null, 1)}\n`);
}

async function main() {
  const args = parseArgs(process.argv.slice(2));
  const out = resolve(args.out ?? join(repoRoot, 'dist/site'));
  const signing = siteSigning(process.env);
  const bundle = signing.token ? BUNDLE_FILE : undefined;
  const archivePath = args['manager-archive'] ?? process.env.ONLINE_GAL_MANAGER_ARCHIVE;
  const lockPath = args['manager-lock'] ?? process.env.ONLINE_GAL_MANAGER_LOCK;
  const diagnosticsPath = args['diagnostics-archive'] ?? process.env.ONLINE_GAL_DIAGNOSTICS_ARCHIVE;
  const diagnosticsSha256 = args['diagnostics-sha256'] ?? process.env.ONLINE_GAL_DIAGNOSTICS_SHA256;
  const alphaLock = args['alpha-lock'] ?? process.env.ONLINE_GAL_ALPHA_LOCK;
  const betaLock = args['beta-lock'] ?? process.env.ONLINE_GAL_BETA_LOCK;
  const stableOverride = args['publish-stable'] ?? process.env.ONLINE_GAL_PUBLISH_STABLE;
  if (stableOverride !== undefined && stableOverride !== '0' && stableOverride !== '1') {
    throw new Error('ONLINE_GAL_PUBLISH_STABLE must be 0, 1, or unset');
  }
  const hasPreview = Boolean(alphaLock || betaLock);
  const publishStable = stableOverride === '1' || (stableOverride === undefined && !hasPreview);
  if (!publishStable && !hasPreview) throw new Error('cannot build a site without any published manager');
  if (hasPreview && process.env.CF_PAGES === '1' && signing.mode !== 'required') {
    throw new Error('publishing prerelease channels on Pages requires signed official packages');
  }
  const stagingRoot = join(repoRoot, '.test');
  await mkdir(stagingRoot, { recursive: true });
  const staging = await mkdtemp(join(stagingRoot, 'plugin-artifacts-'));
  try {
    const artifactMode = args['manager-artifact'] || archivePath !== undefined || lockPath !== undefined;
    let dir = MANAGER.dir(args);
    let packed;
    let diagnostics;
    if (!publishStable) {
      if (archivePath || lockPath || diagnosticsPath) {
        throw new Error('legacy manager inputs require a default manager');
      }
    } else if (artifactMode) {
      if (args['app-dist'] !== undefined) throw new Error('--app-dist cannot be used in artifact mode');
      const lockFile = lockPath ?? join(pkgRoot, 'manager-artifact.lock.json');
      const token = process.env.ONLINE_GAL_MANAGER_GITHUB_TOKEN;
      const lock = archivePath === undefined ? await readJson(lockFile) : undefined;
      const archive = await fetchManagerArtifact({
        archivePath,
        archiveSha256: args['manager-sha256'] ?? process.env.ONLINE_GAL_MANAGER_SHA256,
        lockPath: lockFile,
        token,
      });
      dir = join(staging, 'manager');
      packed = await stageManager(inspectManagerArtifact(archive), dir, bundle);
      if (lock?.diagnostics !== undefined || diagnosticsPath !== undefined) {
        const companion = await fetchManagerArtifact({
          archivePath: diagnosticsPath, archiveSha256: diagnosticsSha256,
          lockPath: lockFile, token, companion: 'diagnostics',
        });
        diagnostics = await stageDiagnosticsArtifact(companion, join(staging, 'diagnostics'), bundle);
      }
      if (lock?.releaseTag?.startsWith('manager-v' + ALPHA_VERSION + '-') || process.env.ONLINE_GAL_BUILD_PROFILE === 'alpha') {
        if (!diagnostics) throw new Error('Alpha artifact mode requires the locked diagnostics companion');
        assertAlphaFiles(packed.files, await alphaInputs(repoRoot), { requireLazyArchives: true });
      }
    } else {
      if (diagnosticsPath !== undefined) throw new Error('a local diagnostics archive requires manager artifact mode');
      packed = await packLocalManager(dir, bundle);
      const { archive } = await buildDiagnosticsArtifact();
      diagnostics = await stageDiagnosticsArtifact(archive, join(staging, 'diagnostics'), bundle);
    }
    await buildSite(args, out, dir, packed, signing, diagnostics, staging, alphaLock, betaLock);
  } finally {
    await rm(staging, { recursive: true, force: true });
  }
}

main().catch((error) => {
  console.error(error instanceof Error ? error.message : error);
  process.exit(1);
});
