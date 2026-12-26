import { execFileSync } from 'node:child_process';
import {
  existsSync,
  mkdtempSync,
  mkdirSync,
  readFileSync,
  renameSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { inflateRawSync } from 'node:zlib';
import {
  archiveHash,
  archiveSize,
  expectedAssets,
  fontFile,
  fontUrl,
  readFont,
  installed,
  port,
  artifactApi,
  artifactHash,
  readRelease,
  sha256,
  sourceCommit,
  version,
  zipAssets,
} from './release.mjs';

function fail(message) {
  throw new Error(`Ethornell install: ${message}`);
}

function checkedPath(path) {
  if (
    !path ||
    path.startsWith('/') ||
    path.includes('\\') ||
    path.includes(':') ||
    path.split('/').some((part) => part === '' || part === '.' || part === '..')
  ) {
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
  if (
    zip.readUInt16LE(eocd + 4) !== 0 ||
    zip.readUInt16LE(eocd + 6) !== 0 ||
    zip.readUInt16LE(eocd + 8) !== zip.readUInt16LE(eocd + 10)
  ) {
    fail('multi-disk ZIP files are unsupported');
  }

  const count = zip.readUInt16LE(eocd + 10);
  const centralSize = zip.readUInt32LE(eocd + 12);
  const centralOffset = zip.readUInt32LE(eocd + 16);
  if (count === 0xffff || centralSize === 0xffffffff || centralOffset === 0xffffffff) {
    fail('ZIP64 releases are unsupported');
  }

  const entries = [];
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
    const name = zip
      .subarray(offset + 46, offset + 46 + nameSize)
      .toString('utf8');
    const directory = name.endsWith('/');
    const path = checkedPath(directory ? name.slice(0, -1) : name);
    const unixMode = madeBy >>> 8 === 3 ? externalAttributes >>> 16 : 0;
    if ((flags & 1) !== 0) fail(`encrypted file is unsupported: ${path}`);
    if (unixMode && (unixMode & 0o170000) === 0o120000) fail(`symlink is unsupported: ${path}`);
    if (!directory && method !== 0 && method !== 8) fail(`compression method is unsupported: ${path}`);
    entries.push({ path, directory, flags, method, compressedSize, size, localOffset });
    offset += 46 + nameSize + extraSize + commentSize;
  }
  if (offset !== centralOffset + centralSize) fail('invalid central directory length');
  return entries;
}

function fileBytes(zip, entry) {
  const { path, method, compressedSize, size, localOffset } = entry;
  if (zip.readUInt32LE(localOffset) !== 0x04034b50) fail(`invalid local header: ${path}`);
  const start = localOffset + 30 + zip.readUInt16LE(localOffset + 26) + zip.readUInt16LE(localOffset + 28);
  const compressed = zip.subarray(start, start + compressedSize);
  return method === 8 ? inflateRawSync(compressed, { maxOutputLength: size }) : compressed;
}

function upstreamArchive() {
  const wrapper = execFileSync('gh', ['api', artifactApi], { maxBuffer: 8 * 1024 * 1024 });
  if (sha256(wrapper) !== artifactHash) fail('unexpected upstream Actions artifact');
  const entries = centralEntries(wrapper);
  if (entries.length !== 1 || entries[0].path !== 'ethornell-web.zip' || entries[0].size !== archiveSize) {
    fail('expected one pinned ethornell-web.zip in the upstream artifact');
  }
  return fileBytes(wrapper, entries[0]);
}

function extractRelease(zip, destination) {
  if (zip.length !== archiveSize || sha256(zip) !== archiveHash) {
    fail('downloaded archive length or SHA-256 does not match the pinned release');
  }

  const entries = centralEntries(zip);
  const files = entries.filter((entry) => !entry.directory);
  const actual = files.map(({ path }) => path).sort();
  const expected = [...zipAssets].sort();
  if (actual.length !== expected.length || actual.some((path, index) => path !== expected[index])) {
    fail(`unexpected release contents: ${actual.join(', ')}`);
  }

  for (const entry of files) {
    const { path, size } = entry;
    const bytes = fileBytes(zip, entry);
    const expectedFile = expectedAssets[path];
    if (
      !expectedFile ||
      bytes.length !== size ||
      bytes.length !== expectedFile.size ||
      sha256(bytes) !== expectedFile.sha256
    ) {
      fail(`release file integrity mismatch: ${path}`);
    }
    const file = join(destination, path);
    mkdirSync(dirname(file), { recursive: true });
    writeFileSync(file, bytes, { flag: 'wx' });
  }

  const license = readFileSync(join(port, 'LICENSE'));
  if (
    license.length !== expectedAssets.LICENSE.size ||
    sha256(license) !== expectedAssets.LICENSE.sha256
  ) {
    fail('the tracked upstream MPL license does not match the pinned copy');
  }
  writeFileSync(join(destination, 'LICENSE'), license, { flag: 'wx' });
}

function download(file, url, accept = 'application/octet-stream') {
  execFileSync(
    'curl',
    [
      '--fail',
      '--location',
      '--retry',
      '8',
      '--retry-all-errors',
      '--retry-delay',
      '4',
      '--connect-timeout',
      '30',
      '--max-time',
      '900',
      '--header',
      `Accept: ${accept}`,
      '--output',
      file,
      url,
    ],
    { stdio: 'inherit' },
  );
}

// Cache the pinned font separately, so an existing engine install can be
// upgraded without modifying the verified upstream tree or downloading it again.
mkdirSync(dirname(installed), { recursive: true });
if (existsSync(fontFile)) {
  readFont();
} else {
  const stage = mkdtempSync(join(dirname(fontFile), 'font-stage-'));
  try {
    const candidate = join(stage, 'font.ttf');
    download(candidate, fontUrl, 'application/vnd.github.raw+json');
    readFont(candidate);
    renameSync(candidate, fontFile);
  } finally {
    rmSync(stage, { recursive: true, force: true });
  }
}

const suppliedArchive = process.argv[2] ? resolve(process.argv[2]) : null;
if (existsSync(installed)) {
  readRelease(installed);
  console.log(`Ethornell Web ${version} is already installed at ${installed}`);
  process.exit(0);
}

const stage = mkdtempSync(join(dirname(installed), `${version}-stage-`));
try {
  extractRelease(suppliedArchive ? readFileSync(suppliedArchive) : upstreamArchive(), stage);
  renameSync(stage, installed);
  console.log(
    `Installed Ethornell Web ${version} from ${sourceCommit} at ${installed}`,
  );
} catch (error) {
  rmSync(stage, { recursive: true, force: true });
  throw error;
}
