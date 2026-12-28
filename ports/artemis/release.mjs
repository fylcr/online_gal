import { createHash } from 'node:crypto';
import { lstat, mkdir, readFile, readdir, realpath, rename, rm } from 'node:fs/promises';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const port = fileURLToPath(new URL('.', import.meta.url));
export const out = join(port, 'out');
export const installed = join(out, 'standalone');
export const releaseTag = 'engine-artemis-b294-r1';
export const repository = 'https://github.com/fylcr/online_gal';
export const archiveHash = '5475ffa867e6b150a1d959e23d8f94a45093b98c1678b611e448a9fdc0b4ddc3';
export const archive = 'artemis-b294.tar.gz';
export const archiveUrl = repository + '/releases/download/' + releaseTag + '/' + archive;
export const sha256 = data => createHash('sha256').update(data).digest('hex');

// The app accepts only this source build, not a manifest from the downloaded archive.
export const files = [
  { name: 'artemis.js', size: 371055, sha256: '8ed8d25aaeb0ed083954ddb6972890e0db9a5551855fabdfc1f330cb46790b4f' },
  { name: 'artemis.wasm', size: 9614211, sha256: '2e5af88453020baa0588d6e245534bb12efe69e92e2dbc09c91c4e7bce33aa40' },
  { name: 'files.js', size: 6036, sha256: '6b6ee2acdf6b35ef5be88ab7a790bdbda4caefeff199c17b183349d0ad527c25' },
  { name: 'host.js', size: 8345, sha256: '22c07a85a4ff0f54fbdaadaf36738414ff12a7d16c0b4cb9c623cc622b985276' },
  { name: 'index.html', size: 3461, sha256: '101b17ca5ae21f3b1c6051b53c3647119bd00e3d11c6f95557de04abc531e71d' },
  { name: 'licenses/FreeType-FTL.txt', size: 6743, sha256: '5a5ee54c5001bbad1cdc1a57cc3dd4c42199b2da09d39c7ee41fab002d02967f' },
  { name: 'licenses/IJG-README.txt', size: 18719, sha256: '7c25493a9f64fed34d01445467341bda77bc1cdbeccbe33558659ef173fb9ff2' },
  { name: 'licenses/THIRD_PARTY.md', size: 15808, sha256: '0ee99812a5cd3b250c3e3bd67dbc5d835bf0602f0f4da663b6b27c487b0cf58b' },
  { name: 'licenses/compiler-rt.txt', size: 16708, sha256: '1a8f1058753f1ba890de984e48f0242a3a5c29a6a8f2ed9fd813f36985387e8d' },
  { name: 'licenses/emscripten.txt', size: 5093, sha256: '620a78084fc7ca97c0b5dea9abf891f3ffcadfdbf305276f099c9c4e12fc1d86' },
  { name: 'licenses/libcxx.txt', size: 16703, sha256: '539dd7aed86e8a4f12cbdd0e6c50c189c7d74847e4fecc64ce2c6ee3a01da38b' },
  { name: 'licenses/libcxxabi.txt', size: 16706, sha256: 'e2b35be49f7284a45b7baca8fc7b3ab7440e7902392b2528a457816b5bb2a15c' },
  { name: 'licenses/libogg-1.3.5-COPYING.txt', size: 1466, sha256: 'd2ab5758336489da61c12cc5bb757da5339c4ae9001f9bb0562b4370249af814' },
  { name: 'licenses/libtheora-1.1.1-COPYING.txt', size: 1470, sha256: '8417fad7da775735564e209484a2e011e0fa201e94f01fdbee6e4977e478e6fc' },
  { name: 'licenses/libtheora-1.1.1-LICENSE.txt', size: 964, sha256: '654a0238f789f4435c4818f50005b141d013c5a09a31d861efc1d0d67ba975a4' },
  { name: 'licenses/lua-5.1.5-COPYRIGHT.txt', size: 1528, sha256: 'ee5e3e82af1e1b543c4f216e399d7c8cfee797711913f349e385101c4ae60a79' },
  { name: 'licenses/musl.txt', size: 6196, sha256: 'b870108ec5e7790e9f9919064f1b9421d62d5f9b0e6c230c6adf7ea2da62e97b' },
  { name: 'licenses/stb-LICENSE.txt', size: 2588, sha256: 'eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7' },
  { name: 'licenses/zlib-1.3.1-LICENSE.txt', size: 1002, sha256: '845efc77857d485d91fb3e0b884aaa929368c717ae8186b66fe1ed2495753243' },
];

export async function prepareOutput() {
  await mkdir(out, { recursive: true });
  if ((await lstat(out)).isSymbolicLink() || await realpath(out) !== join(await realpath(port), 'out')) {
    throw new Error('Unsafe Artemis output directory');
  }
}

export async function verify(directory = installed) {
  if (!(await lstat(directory)).isDirectory()) throw new Error('Invalid Artemis directory');
  const expected = new Map(files.map(file => [file.name, file]));
  for (const relative of await readdir(directory, { recursive: true })) {
    const name = relative.replaceAll('\\', '/');
    const path = join(directory, name);
    const stat = await lstat(path);
    if (name === 'licenses' && stat.isDirectory()) continue;
    const item = expected.get(name);
    if (!stat.isFile() || !item || stat.size !== item.size || sha256(await readFile(path)) !== item.sha256) {
      throw new Error('Unexpected or modified B294 file: ' + name);
    }
    expected.delete(name);
  }
  if (expected.size) throw new Error('Missing B294 files: ' + [...expected.keys()].join(', '));
}

export async function publish(directory) {
  if (resolve(directory, '..', '..') !== out) throw new Error('Unsafe Artemis staging path');
  await verify(directory);
  await rm(installed, { recursive: true, force: true });
  await rename(directory, installed);
}
