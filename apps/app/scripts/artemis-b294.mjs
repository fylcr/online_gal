import { createHash } from 'node:crypto';
import { openAsBlob } from 'node:fs';
import { basename, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../../../', import.meta.url));
const mount = '/engines/artemis-b294/';
// Vite 8 replaces its built-in deny list when one is supplied. Keep those defaults
// and deny the private input via /@fs/ as well, even if verification fails.
const deny = ['.env', '.env.*', '*.{crt,pem,key,p12,pfx,cer,der}', '.npmrc', '.yarnrc.yml', '**/.git/**', 'Artemis-B294.zip'];
// The standalone ABI is distinct from both compat-worker and original-loader.
// Pin the complete set here, not to a manifest supplied by the archive itself.
const standalone = {
  'index.html': [3461, '101b17ca5ae21f3b1c6051b53c3647119bd00e3d11c6f95557de04abc531e71d', 'text/html; charset=utf-8'],
  'files.js': [6036, '6b6ee2acdf6b35ef5be88ab7a790bdbda4caefeff199c17b183349d0ad527c25', 'text/javascript'],
  'host.js': [8345, '22c07a85a4ff0f54fbdaadaf36738414ff12a7d16c0b4cb9c623cc622b985276', 'text/javascript'],
  'artemis.js': [371055, '8ed8d25aaeb0ed083954ddb6972890e0db9a5551855fabdfc1f330cb46790b4f', 'text/javascript'],
  'artemis.wasm': [9614211, '2e5af88453020baa0588d6e245534bb12efe69e92e2dbc09c91c4e7bce33aa40', 'application/wasm'],
};

export async function readB294Assets(path) {
  const { ZipArchiveReader, blobByteSource } = await import('@online-gal/vfs/archives');
  const zip = await ZipArchiveReader.open('Artemis-B294.zip', blobByteSource(await openAsBlob(resolve(root, path))));
  const assets = new Map();
  try {
    for (const [name, [size, hash, type]] of Object.entries(standalone)) {
      const entry = `Artemis-B294/dist/standalone/${name}`;
      if (zip.size(entry) !== size) throw new Error(`Missing or wrong size: ${entry}`);
      const bytes = await zip.readFile(entry);
      if (createHash('sha256').update(bytes).digest('hex') !== hash) throw new Error(`SHA-256 mismatch: ${entry}`);
      assets.set(name, { bytes, type });
    }
  } finally {
    await zip.close?.();
  }
  return assets;
}

// No build hook, no public/ copy, and no route to the ZIP, graph, tools or source tree.
export function artemisB294Dev(path = process.env.ONLINE_GAL_ARTEMIS_B294_ZIP) {
  let assets;
  return {
    name: 'online-gal:artemis-b294-local',
    apply: 'serve',
    async config(config, env) {
      assets = undefined;
      if (env.command !== 'serve' || env.isPreview) return;
      const server = { fs: { deny: path ? [...deny, basename(path)] : deny } };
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
