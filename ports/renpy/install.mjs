import { execFileSync } from 'node:child_process';
import { inflateRawSync } from 'node:zlib';
import {
  mkdtempSync,
  mkdirSync,
  lstatSync,
  readFileSync,
  realpathSync,
  renameSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { join, resolve } from 'node:path';
import {
  archiveHash,
  archiveSize,
  upstreamAssets,
  installed,
  port,
  readRelease,
  releaseUrl,
  sha256,
  version,
} from './release.mjs';

function fail(message) {
  throw new Error(`Ren'Py install: ${message}`);
}

function checkedPath(path) {
  if (!path || path.startsWith('/') || path.includes('\\') || path.includes(':') ||
      path.split('/').some((part) => part === '' || part === '.' || part === '..')) {
    fail(`unsafe ZIP path: ${path}`);
  }
  return path;
}

function centralEntries(zip) {
  const minimum = Math.max(0, zip.length - 65_557);
  let eocd = -1;
  for (let offset = zip.length - 22; offset >= minimum; offset -= 1) {
    if (zip.readUInt32LE(offset) === 0x06054b50) {
      eocd = offset;
      break;
    }
  }
  if (eocd < 0) fail('ZIP end record is missing');
  if (zip.readUInt16LE(eocd + 4) !== 0 || zip.readUInt16LE(eocd + 6) !== 0 ||
      zip.readUInt16LE(eocd + 8) !== zip.readUInt16LE(eocd + 10)) {
    fail('multi-disk ZIP files are unsupported');
  }

  const count = zip.readUInt16LE(eocd + 10);
  const centralSize = zip.readUInt32LE(eocd + 12);
  const centralOffset = zip.readUInt32LE(eocd + 16);
  if (count === 0xffff || centralSize === 0xffffffff || centralOffset === 0xffffffff) {
    fail('ZIP64 releases are unsupported');
  }

  const entries = new Map();
  let offset = centralOffset;
  for (let index = 0; index < count; index += 1) {
    if (zip.readUInt32LE(offset) !== 0x02014b50) fail('invalid central directory');
    const madeBy = zip.readUInt16LE(offset + 4);
    const flags = zip.readUInt16LE(offset + 8);
    const method = zip.readUInt16LE(offset + 10);
    const compressedSize = zip.readUInt32LE(offset + 20);
    const size = zip.readUInt32LE(offset + 24);
    const nameSize = zip.readUInt16LE(offset + 28);
    const extraSize = zip.readUInt16LE(offset + 30);
    const commentSize = zip.readUInt16LE(offset + 32);
    const externalAttributes = zip.readUInt32LE(offset + 38);
    const localOffset = zip.readUInt32LE(offset + 42);
    const rawName = zip.subarray(offset + 46, offset + 46 + nameSize).toString('utf8');
    const directory = rawName.endsWith('/');
    const path = checkedPath(directory ? rawName.slice(0, -1) : rawName);
    const unixMode = madeBy >>> 8 === 3 ? externalAttributes >>> 16 : 0;
    if ((flags & 1) !== 0) fail(`encrypted file is unsupported: ${path}`);
    if ((flags & 8) !== 0) fail(`ZIP data descriptors are unsupported: ${path}`);
    if (unixMode && (unixMode & 0o170000) === 0o120000) fail(`symlink is unsupported: ${path}`);
    if (!directory && method !== 0 && method !== 8) fail(`compression method is unsupported: ${path}`);
    if (entries.has(path)) fail(`duplicate ZIP entry: ${path}`);
    entries.set(path, { path, directory, flags, method, compressedSize, size, localOffset });
    offset += 46 + nameSize + extraSize + commentSize;
  }
  if (offset !== centralOffset + centralSize) fail('invalid central directory length');
  return entries;
}

function extractRelease(archive, destination) {
  if (archive.length !== archiveSize || sha256(archive) !== archiveHash) {
    fail('archive length or SHA-256 does not match the pinned release');
  }
  const entries = centralEntries(archive);
  for (const [path, expected] of Object.entries(upstreamAssets)) {
    if (path === 'LICENSE.txt') {
      writeFileSync(join(destination, path), readFileSync(join(port, path)), { flag: 'wx' });
      continue;
    }
    const entry = entries.get('web/' + path);
    if (!entry || entry.directory || entry.size !== expected.size) {
      fail(`missing or wrong-sized runtime file: web/${path}`);
    }
    const { localOffset } = entry;
    if (archive.readUInt32LE(localOffset) !== 0x04034b50) fail(`invalid local header: web/${path}`);
    const localFlags = archive.readUInt16LE(localOffset + 6);
    const localMethod = archive.readUInt16LE(localOffset + 8);
    const localNameSize = archive.readUInt16LE(localOffset + 26);
    const localExtraSize = archive.readUInt16LE(localOffset + 28);
    const localName = archive.subarray(localOffset + 30, localOffset + 30 + localNameSize).toString('utf8');
    if (localName !== entry.path || localFlags !== entry.flags || localMethod !== entry.method) {
      fail(`local header mismatch: web/${path}`);
    }
    const start = localOffset + 30 + localNameSize + localExtraSize;
    const end = start + entry.compressedSize;
    if (end > archive.length) fail(`truncated runtime file: web/${path}`);
    const compressed = archive.subarray(start, end);
    const bytes = entry.method === 8 ? inflateRawSync(compressed, { maxOutputLength: expected.size }) : compressed;
    if (bytes.length !== expected.size || sha256(bytes) !== expected.sha256) {
      fail(`runtime file integrity mismatch: web/${path}`);
    }
    if (expected.deflate && entry.method !== 8) fail(`expected a DEFLATE stream: web/${path}`);
    const target = expected.deflate ? path + '.deflate' : path;
    writeFileSync(join(destination, target), expected.deflate ? compressed : bytes, { flag: 'wx' });
  }
}

function readPinnedArchive(file) {
  const stat = lstatSync(file);
  if (!stat.isFile() || stat.size !== archiveSize) {
    fail('archive is not a regular file of the pinned size');
  }
  const archive = readFileSync(file);
  if (sha256(archive) !== archiveHash) fail('archive SHA-256 does not match the pinned release');
  return archive;
}

function download(file) {
  execFileSync('curl', [
    '--fail', '--location', '--retry', '8', '--retry-all-errors', '--retry-delay', '4',
    '--connect-timeout', '30', '--max-time', '900', '--max-filesize', String(archiveSize),
    '--output', file, releaseUrl,
  ], { stdio: 'inherit' });
}

function install() {
  if (process.argv.length > 3) fail('usage: node ports/renpy/install.mjs [path-to-web.zip]');
  const archivePath = process.argv[2];
  const archive = archivePath ? readPinnedArchive(archivePath) : undefined;
  if (readRelease()) return;
  const out = resolve(port, 'out');
  mkdirSync(out, { recursive: true });
  if (realpathSync(out) !== out) fail('unsafe output root');
  const stage = mkdtempSync(join(out, 'install-'));
  try {
    if (archive) {
      extractRelease(archive, stage);
    } else {
      const downloaded = join(stage, 'renpy-web.zip');
      download(downloaded);
      const downloadedArchive = readPinnedArchive(downloaded);
      rmSync(downloaded);
      extractRelease(downloadedArchive, stage);
    }
    if (!readRelease(stage)) fail('staged runtime is missing');
    try {
      renameSync(stage, installed);
    } catch (error) {
      // A concurrent installer may already have published the same release.
      if (!readRelease()) throw error;
    }
  } finally {
    rmSync(stage, { recursive: true, force: true });
  }
}

install();
console.log(`Ren'Py Web ${version} verified in ${installed}.`);
