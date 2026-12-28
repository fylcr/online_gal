import { createReadStream, existsSync, statSync } from 'node:fs';
import { cp, mkdir } from 'node:fs/promises';
import {
  ALPHA_DISPLAY, ALPHA_ENGINES, KRKR_STORAGE, KRKR_STORAGE_ASSET,
  alphaInputs, alphaWorkerAssetFileNames, assertAlphaDist, assertAlphaStaging,
} from '../../ports/lib/alpha-build.mjs';
import { extname, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';

import { defineConfig } from 'astro/config';
import svelte from '@astrojs/svelte';
import tailwindcss from '@tailwindcss/vite';

import { artemisB294Dev } from './scripts/artemis-b294.mjs';
import { archiveNoticesIntegration } from './scripts/archive-notices.mjs';
import {
  artemisAssetPlugin,
  artemisAssetsIntegration,
  inspectArtemisAssets,
} from './scripts/artemis-assets.mjs';

/**
 * The launcher is a fully client-side application: every engine runs in the
 * browser and the library lives in IndexedDB. Astro's static output is
 * therefore the only mode that makes sense — there is no server to render on.
 *
 * The COOP/COEP headers are served for parity with the cross-origin-isolated
 * requirements of threaded WebAssembly engines (AetherKiri needs them for its
 * Web build). The browsers this platform targets do not require them, but
 * setting them keeps a WebAssembly runtime working if one is added later, and
 * they also make `SharedArrayBuffer` available for future audio or decode
 * workers.
 */
const ISOLATION_HEADERS = {
  'Cross-Origin-Opener-Policy': 'same-origin',
  'Cross-Origin-Embedder-Policy': 'credentialless',
  // The engine files are served with a fixed MIME and must never be sniffed into a script or a
  // different binary. A static host sets this per file; on `astro preview` this map is the only
  // lever that reaches them, because preview builds Vite with `configFile: false` and a fixed
  // plugin list, so the `vite.plugins` middleware below never runs there.
  'X-Content-Type-Options': 'nosniff',
};

// In dev, Vite serves public files by exact path without resolving VitePress directory indexes.
const docsIndex = {
  name: 'online-gal:docs-index',
  configureServer(server) {
    server.middlewares.use((req, _res, next) => {
      if (req.method !== 'GET' && req.method !== 'HEAD') return next();
      const [path] = req.url.split('?', 1);
      const dir = path === '/docs' ? '/docs/' : path;
      if (/^\/docs\/(?:[\w-]+\/)*$/.test(dir)) {
        req.url = `${dir}index.html${req.url.slice(path.length)}`;
      }
      next();
    });
  },
};

/* ------------------------------------------------------------------ */
/* The KiriKiri WebAssembly build                                      */
/* ------------------------------------------------------------------ */
//
// The real KiriKiri engine is a build, not a package: `ports/krkr/kirikiroid2/run-build.sh`
// produces `out/web/release/` inside the reference checkout, and the launcher has to
// serve that page from *its own origin* for two reasons. The framed page needs the same
// cross-origin isolation the app has (the engine uses `SharedArrayBuffer` through JSPI),
// and the host byte-source seam is installed into a same-origin frame's window — a
// cross-origin frame's window is opaque to us.
//
// Serving it through middleware rather than copying ~30 MB into `public/` keeps the
// build output the single source of truth, so a rebuild is picked up on reload with no
// sync step. The mount path is `/krkr2-web/`, which is the URL the app publishes to the
// provider (`apps/app/src/lib/platform.ts`).
//
// Not covered here: a *production* `astro build` emits only what is in `public/`, so the
// served build below is a development/preview arrangement. Bundling the artifacts into a
// production build is a separate packaging step.
const REPO_ROOT = resolve(fileURLToPath(import.meta.url), '../../..');
const KIRIKIRI_MOUNT = '/krkr2-web/';
const KIRIKIRI_BUILD_DIR = resolve(REPO_ROOT, '.ref/kirikiroid2-web/out/web/release');

const CONTENT_TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.json': 'application/json; charset=utf-8',
  '.webmanifest': 'application/manifest+json',
  '.css': 'text/css; charset=utf-8',
  '.zip': 'application/zip',
  '.ttf': 'font/ttf',
  '.png': 'image/png',
  '.svg': 'image/svg+xml',
};

/**
 * Streams one file out of the build directory, refusing anything outside it.
 *
 * `resolve` plus a prefix check is what keeps a traversal (`/krkr2-web/../../etc/passwd`)
 * from escaping the mount, since the path arrives from the request.
 */
function serveBuildFile(request, response, next) {
  // Vite's post-hook walks the stack with no request during middlewareMode startup.
  if (!request || typeof request.url !== 'string') return typeof next === 'function' ? next() : undefined;
  const url = request.url ?? '';
  if (!url.startsWith(KIRIKIRI_MOUNT)) {
    next();
    return;
  }
  if (!existsSync(KIRIKIRI_BUILD_DIR)) {
    response.statusCode = 503;
    response.setHeader('Content-Type', 'text/plain; charset=utf-8');
    response.end(
      'The KiriKiri WebAssembly build is not present. Run ' +
        'ports/krkr/kirikiroid2/run-build.sh to produce it.',
    );
    return;
  }
  const requested = decodeURIComponent(url.slice(KIRIKIRI_MOUNT.length).split('?')[0]);
  const file = resolve(KIRIKIRI_BUILD_DIR, requested === '' ? 'index.html' : requested);
  if (file !== KIRIKIRI_BUILD_DIR && !file.startsWith(KIRIKIRI_BUILD_DIR + sep)) {
    response.statusCode = 403;
    response.end('forbidden');
    return;
  }
  if (!existsSync(file) || !statSync(file).isFile()) {
    response.statusCode = 404;
    response.end('not found');
    return;
  }

  // The framed page is isolated in its own right: without these it would load but
  // fail to start a threaded engine, and the failure looks like a hang.
  for (const [name, value] of Object.entries(ISOLATION_HEADERS)) {
    response.setHeader(name, value);
  }
  response.setHeader(
    'Content-Type',
    CONTENT_TYPES[extname(file).toLowerCase()] ?? 'application/octet-stream',
  );
  // A 22 MB wasm and a 7 MB asset zip are streamed rather than buffered.
  createReadStream(file).pipe(response);
}

/** Mounts the build directory on the dev and preview servers alike. */
function kirikiriBuild() {
  return {
    name: 'online-gal:kirikiri-build',
    configureServer(server) {
      server.middlewares.use(serveBuildFile);
    },
    configurePreviewServer(server) {
      server.middlewares.use(serveBuildFile);
    },
  };
}

/* ------------------------------------------------------------------ */
/* The Artemis compat WebAssembly build                                */
/* ------------------------------------------------------------------ */
//
// `artemis-assets.mjs` is the single gate over `dist/artemis-compat/`. Its snapshot is taken once,
// here, and the *same* object feeds the compile-time flag, the dev middleware and the production
// copy below — three readers of one fact, so a build cannot advertise an engine it did not ship, or
// ship bytes it withdrew. A withdrawn engine is a log line, not a failed build: the other engines
// are unaffected, and a stub would turn "not built here" into a hang in the browser.
const alpha = process.env.ONLINE_GAL_BUILD_PROFILE === 'alpha';
// The ONS Worker uses importScripts for Emscripten, so keep it a classic same-origin script.
const onsWorkerFile = resolve(REPO_ROOT, 'packages/engine/core/onscripter-yuri/src/wasm/ons-worker.js');
const onsWorker = {
  name: 'online-gal:ons-worker',
  hooks: {
    'astro:server:setup'({ server }) {
      server.middlewares.use('/ons-host/ons-worker.js', (_req, res) => {
        res.setHeader('Content-Type', CONTENT_TYPES['.js']);
        for (const [name, value] of Object.entries(ISOLATION_HEADERS)) res.setHeader(name, value);
        createReadStream(onsWorkerFile).pipe(res);
      });
    },
    async 'astro:build:done'({ dir }) {
      const target = new URL('ons-host/', dir);
      await mkdir(target, { recursive: true });
      await cp(onsWorkerFile, new URL('ons-worker.js', target));
    },
  },
};
const stagedEngines = resolve(REPO_ROOT, 'dist/alpha-engines');
const alphaAssets = {
  name: 'online-gal:alpha-engines',
  hooks: {
    async 'astro:build:done'({ dir }) {
      await assertAlphaStaging(stagedEngines, await alphaInputs(REPO_ROOT, { staging: true }));
      const output = fileURLToPath(new URL('engines/', dir));
      await cp(stagedEngines, output, { recursive: true });
      await cp(resolve(REPO_ROOT, KRKR_STORAGE), resolve(output, 'krkr2-wasm', KRKR_STORAGE_ASSET));
      await assertAlphaDist(fileURLToPath(dir), await alphaInputs(REPO_ROOT));
    },
  },
};
const ARTEMIS = alpha ? { available: false, reason: 'Alpha build' } : inspectArtemisAssets();
if (!ARTEMIS.available) {
  console.warn(`[artemis] withdrawn, the rest of the app builds unchanged: ${ARTEMIS.reason}`);
} else {
  // ponytail: one warn line. This gate matches a manifest to the bytes beside it; it is not a release.
  console.warn('[artemis] candidate static gate, not a released body');
}

export default defineConfig({
  output: 'static',
  // The engine page was folded into settings; keep old links working.
  redirects: { '/engines': '/settings/engines' },
  // Alpha checks the final tree after the worker and archive notices have been copied.
  integrations: [svelte(), onsWorker, archiveNoticesIntegration(), alpha ? alphaAssets : artemisAssetsIntegration(ARTEMIS)],
  server: {
    host: '127.0.0.1',
    port: 4321,
    headers: ISOLATION_HEADERS,
  },
  vite: {
    // A compile-time boolean: the page either publishes a working engine URL or never mentions one.
    define: {
      __ARTEMIS_ASSETS_AVAILABLE__: JSON.stringify(ARTEMIS.available),
      __ALPHA_ENGINE_IDS__: JSON.stringify(alpha ? Object.keys(ALPHA_ENGINES) : null),
      'import.meta.env.ONLINE_GAL_ALPHA_DISPLAY': JSON.stringify(alpha ? ALPHA_DISPLAY : ''),
    },
    build: {
      target: 'es2022',
      // No sourcemaps in production output: the cf command groups alone made ~27 MiB of maps.
      sourcemap: false,
    },
    worker: {
      format: 'es',
      ...(alpha ? { rolldownOptions: { output: { assetFileNames: alphaWorkerAssetFileNames } } } : {}),
    },
    environments: {
      client: {
        build: {
          rolldownOptions: {
            output: {
              // Astro's own client naming (`_astro/<name>.<hash>.js`, unsafe characters as `_`), except
              // that chunks made only of the browser cf CLI go to `_astro/cf/`. The cf command groups
              // are ~7.5 MiB and only load when the admin console runs a command, so the official
              // manager package marks `_astro/cf/**` lazy (packages/plugin-system/scripts/build-site.mjs);
              // without a directory of their own every install would download all of them.
              chunkFileNames(chunk) {
                const ids = chunk.moduleIds.map((id) => id.replaceAll('\\', '/'));
                const cf = ids.length > 0 && ids.every((id) => id.includes('/packages/cf-browser/dist/'));
                return `_astro/${cf ? 'cf/' : ''}${chunk.name.replace(/[^\w.\-/]/g, '_')}.[hash].js`;
              },
            },
          },
        },
      },
    },
    plugins: [tailwindcss(), docsIndex, artemisB294Dev(), ...(alpha ? [] : [kirikiriBuild(), artemisAssetPlugin(ARTEMIS)])],
  },
});
