import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import { files, installed, sha256 } from '../../../ports/artemis/release.mjs';

const mount = '/engines/artemis/';
// Vite 8 replaces its built-in deny list when one is supplied. Keep those defaults
// and deny the private input via /@fs/ as well, even if verification fails.
const deny = ['.env', '.env.*', '*.{crt,pem,key,p12,pfx,cer,der}', '.npmrc', '.yarnrc.yml', '**/.git/**', 'Artemis-B294.zip'];

async function readB294Assets(dir) {
  const assets = new Map();
  for (const { name, size, sha256: hash } of files) {
    const bytes = await readFile(join(dir, name));
    if (bytes.length !== size || sha256(bytes) !== hash) throw new Error('Invalid B294 file: ' + name);
    const type = name.endsWith('.wasm') ? 'application/wasm' : name.endsWith('.html') ?
      'text/html; charset=utf-8' : name.endsWith('.js') ? 'text/javascript' : 'text/plain; charset=utf-8';
    assets.set(name, { bytes, type });
  }
  return assets;
}

// No build hook, no public/ copy, and no route to the ZIP, graph, tools or source tree.
export function artemisB294Dev(path = installed) {
  let assets;
  return {
    name: 'online-gal:artemis-b294-local',
    apply: 'serve',
    async config(config, env) {
      assets = undefined;
      if (env.command !== 'serve' || env.isPreview) return;
      const server = { fs: { deny: deny } };
      const host = config.server?.host ?? 'localhost';
      if (!path || !['localhost', '127.0.0.1', '::1'].includes(host) || process.env.ONLINE_GAL_BUILD_PROFILE ||
          process.env.ONLINE_GAL_BETA === '1' || process.env.CF_PAGES === '1') return { server };
      try {
        assets = await readB294Assets(path);
        return { server, define: { __ARTEMIS_B294_AVAILABLE__: 'true' } };
      } catch (error) {
        console.warn(`[artemis-b294] disabled: ${error.message}`);
        return { server };
      }
    },
    configureServer(server) {
      if (!assets) return;
      server.middlewares.use((req, res, next) => {
        const [url] = (req.url ?? '').split('?', 1);
        if (!url.startsWith(mount)) return next();
        if (!['127.0.0.1', '::1', '::ffff:127.0.0.1'].includes(req.socket.remoteAddress)) {
          return res.writeHead(403).end();
        }
        const asset = assets.get(url.slice(mount.length));
        if (!asset) return res.writeHead(404).end();
        if (req.method !== 'GET' && req.method !== 'HEAD') return res.writeHead(405).end();
        res.writeHead(200, {
          'Content-Type': asset.type,
          'Content-Length': asset.bytes.length,
          'Cache-Control': 'no-store',
          'Cross-Origin-Embedder-Policy': 'require-corp',
          'Cross-Origin-Resource-Policy': 'same-origin',
          'Content-Security-Policy': "frame-ancestors 'self'",
          'X-Content-Type-Options': 'nosniff',
        });
        res.end(req.method === 'HEAD' ? undefined : asset.bytes);
      });
    },
  };
}
