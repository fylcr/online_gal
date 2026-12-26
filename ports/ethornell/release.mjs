import { createHash } from 'node:crypto';
import { existsSync, lstatSync, readFileSync, realpathSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const version = 'pre-release';
export const sourceCommit = '28c5294b80d554e6c7e6d49f6d16d9994b6bc66d';
// The rolling pre-release replaced asset 918825412. This is the original
// release job's wrapper, containing the exact same pinned ethornell-web.zip.
export const artifactApi = 'repos/xmoezzz/ethornell-rs/actions/artifacts/17498185318/zip';
export const artifactHash = '04f69a20711a1ce72bc6c3c129b7128df650126faf63faa3219c93db3db685e6';
export const archiveSize = 7_681_104;
export const archiveHash =
  '9f19090cb81304b0e63eab590f9fbf17cec98fe496df90be0fd1948e03202cab';
export const port = fileURLToPath(new URL('.', import.meta.url));
export const installed = join(port, 'out', version);
const fontSourceCommit = 'ba5b6e57f9ba58c967fbe54dafb5eaa12fcc77c9';
export const fontUrl = `https://api.github.com/repos/google/fonts/contents/ofl/notosansjp/NotoSansJP%5Bwght%5D.ttf?ref=${fontSourceCommit}`;
export const fontName = 'NotoSansJP-Variable.ttf';
export const fontFile = join(port, 'out', fontName);

export const bundledAssets = Object.freeze({
  [fontName]: {
    size: 9_589_900,
    sha256: 'c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f',
  },
  'NotoSansJP-OFL.txt': {
    size: 4_388,
    sha256: '1c05c68c34f9708415aada51f17e1b0092d2cea709bf4a94cd38114f9e73d7d9',
  },
});

export const expectedAssets = Object.freeze({
  'index.html': {
    size: 1_590,
    sha256: '45922c81d02fab86311d70be678d74db56da70d15996498deeca889be573378b',
  },
  'main.js': {
    size: 13_487,
    sha256: '42e7c72d66dc8bb3f94c31f6e771621a170556392ab1a45b2428ae294e5bf7c7',
  },
  'worker.js': {
    size: 5_586,
    sha256: '61d82490a8bae08602980d32db51a4000b9c5ded3e0e5af25703649ec6d09989',
  },
  'audio-worklet.js': {
    size: 1_545,
    sha256: 'fbddeac9b96851a4ab64c47e7e6aaa2a8da843b15fec6897065e125ed708e57c',
  },
  'style.css': {
    size: 2_439,
    sha256: '98070cffb114fbe9a6a7802f194c70d8cd1645186d9ba8a7413c8ca3b045022a',
  },
  'pkg/ethornell_web.js': {
    size: 137_380,
    sha256: '8144d1c454e56f29517d9192b11b3ad0b94d8c938ac9e41e30f4988f3853bcbc',
  },
  'pkg/ethornell_web_bg.wasm': {
    size: 24_123_776,
    sha256: '44600cd84bade968f9ac6de8bd2d5a72aba1f48650e6d165641d7541baafd3f0',
  },
  LICENSE: {
    size: 16_726,
    sha256: '3f3d9e0024b1921b067d6f7f88deb4a60cbe7a78e76c64e3f1d7fc3b779b9d04',
  },
});

export const zipAssets = Object.freeze(
  Object.keys(expectedAssets).filter((path) => path !== 'LICENSE'),
);

export const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

function safePath(path) {
  if (
    !path ||
    path.startsWith('/') ||
    path.includes('\\') ||
    path.includes(':') ||
    path.split('/').some((part) => part === '' || part === '.' || part === '..')
  ) {
    throw new Error(`Ethornell: invalid release path: ${path}`);
  }
}

function verifiedFile(file, expected) {
  if (!existsSync(file)) throw new Error(`Ethornell: missing release file: ${file}`);
  if (realpathSync(file) !== resolve(file) || !lstatSync(file).isFile()) {
    throw new Error(`Ethornell: invalid release file: ${file}`);
  }
  const bytes = readFileSync(file);
  if (bytes.length !== expected.size || sha256(bytes) !== expected.sha256) {
    throw new Error(`Ethornell: release integrity mismatch: ${file}`);
  }
  return bytes;
}

// The app serves exactly this allow-list, never a recursive walk of out/.
export function readRelease(directory = installed) {
  if (!existsSync(directory)) return null;
  const assets = new Map();
  for (const [path, expected] of Object.entries(expectedAssets)) {
    safePath(path);
    assets.set(path, verifiedFile(join(directory, path), expected));
  }
  return assets;
}

export function readFont(file = fontFile) {
  return verifiedFile(file, bundledAssets[fontName]);
}

function patchIndex(html) {
  // Preserve the elements that main.js binds to, but never paint a standalone
  // launcher, even before the module loads or when font/worker startup fails.
  const launcher = '<main id="launcher">';
  if (!html.includes(launcher)) throw new Error('Ethornell: missing upstream launcher');
  return html.toString('utf8')
    .replace('<html lang="en">', '<html lang="zh-CN">')
    .replace('<body>', '<body style="background:#000;color:#fff">')
    .replace(launcher, '<p id="host-notice" role="status" hidden></p><main id="launcher" hidden inert>');
}

// Produce the exact bytes that will be hashed, staged and signed by the manager.
export function runtimeAssets() {
  const assets = readRelease();
  if (!assets) throw new Error('Alpha requires the pinned Ethornell Web release');
  assets.set(fontName, readFont());
  const license = 'NotoSansJP-OFL.txt';
  assets.set(license, verifiedFile(join(port, license), bundledAssets[license]));
  const bridge = readFileSync(join(port, 'onlinegal-bridge.js'), 'utf8');
  assets.set('index.html', Buffer.from(patchIndex(assets.get('index.html'))));
  assets.set('main.js', Buffer.concat([assets.get('main.js'), Buffer.from(`\n${bridge}\n`)]));
  return assets;
}

export function runtimeInventory() {
  return [...runtimeAssets()].map(([path, data]) => ({
    name: version + '/' + path, size: data.length, sha256: sha256(data),
  }));
}
