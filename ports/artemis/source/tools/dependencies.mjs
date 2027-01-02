#!/usr/bin/env node
// Prepare the source-only dependency directory. Never download the game or an SDK.
import { parseArgs } from 'node:util';
import { extractArchive } from './archive.mjs';
import { createHash } from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { Readable } from 'node:stream';
import { pipeline } from 'node:stream/promises';

const STB = 'https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/';
const ARCHIVES = new Map([
  ['https://www.ijg.org/files/jpegsrc.v9f.tar.gz',
    '04705c110cb2469caa79fb71fba3d7bf834914706e9641a4589485c1f832565b'],
  ['https://github.com/freetype/freetype/archive/VER-2-14-3.zip',
    '3f624983444f9e9149707853a792dc5a897f3afc9f23a9b8669c03ac564779d1'],
  ['https://www.lua.org/ftp/lua-5.1.5.tar.gz',
    '2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333'],
  ['https://zlib.net/fossils/zlib-1.3.1.tar.gz',
    '9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23'],
  ['https://downloads.xiph.org/releases/ogg/libogg-1.3.5.tar.xz',
    'c4d91be36fc8e54deae7575241e03f4211eb102afb3fc0775fbbc1b740016705'],
  ['https://downloads.xiph.org/releases/theora/libtheora-1.1.1.tar.xz',
    'f36da409947aa2b3dcc6af0a8c2e3144bc19db2ed547d64e9171c59c66561c61'],
]);
const HEADERS = new Map([
  [STB + 'stb_image.h', 'dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020'],
  [STB + 'stb_vorbis.c', '97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764'],
  [STB + 'LICENSE', 'eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7'],
]);

const USAGE =
  'usage: dependencies.mjs [-h] --cache CACHE --dest DEST [--offline]';

function fail(message) { throw Error(message); }

function verify(file, digest) {
  const hash = createHash('sha256');
  const fd = fs.openSync(file, 'r');
  try {
    const buffer = Buffer.allocUnsafe(1024 * 1024);
    for (;;) {
      const count = fs.readSync(fd, buffer, 0, buffer.length, null);
      if (count === 0) break;
      hash.update(buffer.subarray(0, count));
    }
  } finally {
    fs.closeSync(fd);
  }
  const actual = hash.digest('hex');
  if (actual !== digest) fail(`${file}: SHA256 ${actual} != ${digest}`);
}

async function obtain(url, digest, cache, offline) {
  const dest = path.join(cache, url.slice(url.lastIndexOf('/') + 1));
  if (!fs.existsSync(dest)) {
    if (offline) fail(`Not in offline cache: ${dest}`);
    const tmp = fs.mkdtempSync(path.join(cache, 'dl-'));
    try {
      const incoming = path.join(tmp, path.basename(dest));
      let response;
      try {
        let next = new URL(url);
        const signal = AbortSignal.timeout(240000);
        for (let hop = 0; hop <= 6; ++hop) {
          if (next.protocol !== 'https:') fail('Non-HTTPS download redirect');
          response = await fetch(next, { redirect: 'manual', signal });
          if (![301, 302, 303, 307, 308].includes(response.status)) break;
          await response.body?.cancel();
          const location = response.headers.get('location');
          if (!location) fail('Missing redirect location');
          next = new URL(location, next);
        }
      } catch (error) {
        fail(`Download failed for ${url}: ${error.message}`);
      }
      if (!response.url.startsWith('https://')) fail(`Refusing non-HTTPS redirect: ${response.url}`);
      if (!response.ok || !response.body) fail(`Download failed for ${url}: HTTP ${response.status}`);
      await pipeline(Readable.fromWeb(response.body), fs.createWriteStream(incoming));
      verify(incoming, digest);
      fs.renameSync(incoming, dest);
    } finally {
      fs.rmSync(tmp, { recursive: true, force: true });
    }
  }
  verify(dest, digest);
  return dest;
}

async function main() {
  const { values: args } = parseArgs({ options: {
    cache: { type: 'string' }, dest: { type: 'string' }, offline: { type: 'boolean' },
    help: { type: 'boolean', short: 'h' },
  } });
  if (args.help) return console.log(USAGE);
  if (!args.cache || !args.dest) fail(USAGE);
  if (fs.lstatSync(args.dest, { throwIfNoEntry: false })) fail('Use a new destination');
  const cache = path.resolve(args.cache);
  const dest = path.resolve(args.dest);
  if (!args.offline) fs.mkdirSync(cache, { recursive: true });
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  const tmp = fs.mkdtempSync(path.join(path.dirname(dest), 'tmp-'));
  try {
    const tree = path.join(tmp, 'deps');
    fs.mkdirSync(path.join(tree, 'stb'), { recursive: true });
    const entries = [...ARCHIVES.entries(), ...HEADERS.entries()];
    for (const [url, digest] of entries) {
      const file = await obtain(url, digest, cache, args.offline);
      if (ARCHIVES.has(url)) {
        extractArchive(file, tree);
      } else {
        fs.copyFileSync(file, path.join(tree, 'stb', path.basename(file)));
      }
      console.log(digest, path.basename(file));
    }
    fs.renameSync(tree, dest);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}

await main();
