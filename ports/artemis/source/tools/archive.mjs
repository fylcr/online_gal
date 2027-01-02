import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

function tarExecutable() {
  if (process.platform === 'win32') {
    const systemRoot = process.env.SystemRoot || process.env.windir || 'C:\\Windows';
    const candidate = path.join(systemRoot, 'System32', 'tar.exe');
    if (fs.existsSync(candidate)) return candidate;
  }
  // On other systems GNU tar cannot read GitHub's .zip archives.
  return 'bsdtar';
}

function runTar(args) {
  const tar = tarExecutable();
  const result = spawnSync(tar, args, { encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });
  if (result.error) throw new Error(`Cannot run ${tar}: ${result.error.message}`);
  if (result.status !== 0) {
    throw new Error(`${tar} ${args.join(' ')} failed (${result.status}): ${(result.stderr || '').trim()}`);
  }
  return result.stdout || '';
}

function listLines(text) {
  return text.replace(/\r\n?/g, '\n').split('\n').filter((line) => line.length > 0);
}

function validateMemberName(name, archive) {
  if (name.length === 0 || name.includes('\0')) {
    throw new Error(`Unsafe archive member name in ${archive}`);
  }
  if (name.startsWith('/') || name.startsWith('\\') || /^[A-Za-z]:/.test(name)) {
    throw new Error(`Unsafe absolute archive member in ${archive}: ${name}`);
  }
  for (const part of name.split(/[\\/]+/)) {
    if (part === '..') throw new Error(`Unsafe parent traversal in ${archive}: ${name}`);
  }
}

export function extractArchive(archive, tree) {
  // Sources are a local git archive or digest-pinned dependencies. Use the
  // system bsdtar (Windows System32 tar.exe) for gzip, xz and zip archives; only
  // after checking every member name for absolute paths and ".." traversal,
  // and refusing links/special entries before extraction.
  const names = listLines(runTar(['-tf', archive]));
  if (names.length === 0) throw new Error(`Empty archive: ${archive}`);
  for (const name of names) validateMemberName(name, archive);
  const verbose = listLines(runTar(['-tvf', archive]));
  if (verbose.length !== names.length) throw new Error(`Unreadable archive listing: ${archive}`);
  for (const line of verbose) {
    const kind = line[0];
    if (kind === '-' || kind === 'd') continue;
    throw new Error(`Refusing links or special archive entries in ${archive}: ${line}`);
  }
  runTar(['-xf', archive, '-C', tree]);
  // Belt and braces: no symlink may remain in the unpacked tree.
  const pending = [tree];
  while (pending.length) {
    const dir = pending.pop();
    for (const name of fs.readdirSync(dir)) {
      const full = path.join(dir, name);
      const stat = fs.lstatSync(full);
      if (stat.isSymbolicLink()) throw new Error(`Refusing symlink from archive: ${full}`);
      if (stat.isDirectory()) pending.push(full);
    }
  }
}
