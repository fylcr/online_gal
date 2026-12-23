import { createHash } from 'node:crypto';
import { existsSync, lstatSync, readFileSync, readdirSync, realpathSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const version = '8.6.2';
export const releaseUrl = `https://www.renpy.org/dl/${version}/renpy-${version}-web.zip`;
export const archiveSize = 13_335_355;
export const archiveHash = 'b626dcc2aea42a0056c515bab73ea02a8aa020682310a3508baa23fe6e5da322';
export const sourceUrl = `https://www.renpy.org/dl/${version}/renpy-${version}-source.tar.bz2`;
export const port = fileURLToPath(new URL('.', import.meta.url));
export const installed = join(port, 'out', version);

export const expectedAssets = Object.freeze({
  'LICENSE.txt': { size: 147_023, sha256: 'a873faf7ec0096da7385c06985b7ee4a10c06fc4b6ea7c21f42236bafdf35cb0' },
  'index.html': { size: 6_080, sha256: 'b123414e9dcf348ec51fe358a892bad463ef8ac542e991d234b4fea522835706' },
  'renpy-pre.js': { size: 31_182, sha256: '2d41bb1a19df62a12fc9514e9c13edefe4a66222688b930588814cc331177440' },
  'renpy.data': { size: 13_992_445, sha256: '5877172904f1c73b25fcc7010babf1e2a030894b423f1c5fbdd4c0f837e4c363' },
  'renpy.js': { size: 381_147, sha256: '92d2c3a763bffbcd50cfab234d2d198933562fcc46694850fcd430817defe0cd' },
  'renpy.wasm': { size: 23_894_229, sha256: '704e9a9e5fea4183d4e090141133136a60d2724f2f58675a8a303906ce9c67bb' },
});

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
export function runtimeInventory() {
  return Object.entries(expectedAssets).map(([name, file]) => ({ name, ...file }));
}

function verifiedFile(file, expected) {
  if (realpathSync(file) !== resolve(file) || !lstatSync(file).isFile()) {
    throw new Error(`Ren'Py: invalid release file: ${file}`);
  }
  const bytes = readFileSync(file);
  if (bytes.length !== expected.size || sha256(bytes) !== expected.sha256) {
    throw new Error(`Ren'Py: release integrity mismatch: ${file}`);
  }
  return bytes;
}

// The source archive has many optional web assets; publish only this pinned runtime allow-list.
export function readRelease(directory = installed) {
  if (!existsSync(directory)) return null;
  if (realpathSync(directory) !== resolve(directory) || !lstatSync(directory).isDirectory()) {
    throw new Error(`Ren'Py: invalid release directory: ${directory}`);
  }
  const names = readdirSync(directory).sort();
  const expected = Object.keys(expectedAssets).sort();
  if (names.length !== expected.length || names.some((name, index) => name !== expected[index])) {
    throw new Error('Ren\'Py: release contains unexpected runtime files');
  }
  return new Map(expected.map((name) => [name, verifiedFile(join(directory, name), expectedAssets[name])]));
}

export { sha256 };
