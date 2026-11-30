import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { build } from 'esbuild';

import { MANIFEST_FILE, PACKAGE_FILE, parseEnvelope, parsePackage } from '../dist/index.js';
import { DIAGNOSTICS_ID, DIAGNOSTICS_VERSION } from '../dist/diagnostics/protocol.js';
import { createArchive, readArchive } from './manager-artifact.mjs';

const ENTRY = 'diagnostics-worker.js';
const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
const json = (value) => Buffer.from(`${JSON.stringify(value, null, 1)}\n`);

export function inspectDiagnosticsArtifact(archive) {
  if (archive.byteLength > 64 * 1024) throw new Error('diagnostics archive exceeds 64 KiB');
  const entries = readArchive(archive, 128 * 1024);
  if (entries.size !== 3 || !entries.has(ENTRY) || !entries.has(PACKAGE_FILE) || !entries.has(MANIFEST_FILE)) {
    throw new Error('diagnostics archive must contain exactly the worker, envelope and manifest');
  }
  const envelope = parseEnvelope(JSON.parse(entries.get(PACKAGE_FILE)));
  if (envelope.manifest !== MANIFEST_FILE || envelope.bundle !== undefined) throw new Error('invalid diagnostics envelope');
  const bytes = entries.get(MANIFEST_FILE);
  const pkg = parsePackage(JSON.parse(bytes));
  const worker = entries.get(ENTRY);
  const digest = sha256(worker);
  if (pkg.manifest.id !== DIAGNOSTICS_ID || pkg.manifest.role !== undefined || pkg.manifest.provenance !== 'official' ||
      pkg.manifest.version !== `${DIAGNOSTICS_VERSION}+${digest.slice(0, 12)}` ||
      pkg.files.length !== 1 || pkg.files[0].path !== ENTRY || pkg.files[0].lazy ||
      pkg.files[0].size !== worker.byteLength || worker.byteLength === 0 || pkg.files[0].sha256 !== digest) {
    throw new Error('diagnostics manifest does not describe the official worker');
  }
  return { entries, envelope, bytes, digest: sha256(bytes), pkg, archiveSha256: sha256(archive) };
}

export async function buildDiagnosticsArtifact() {
  const output = await build({
    entryPoints: [join(root, 'src/diagnostics/worker.ts')], bundle: true, write: false,
    format: 'iife', platform: 'browser', target: 'es2022', minify: true, sourcemap: false,
  });
  const worker = Buffer.from(output.outputFiles[0].contents);
  const digest = sha256(worker);
  const base = JSON.parse(await readFile(join(root, 'diagnostics.manifest.json'), 'utf8'));
  const version = `${DIAGNOSTICS_VERSION}+${digest.slice(0, 12)}`;
  const bytes = json({ format: 1, manifest: { ...base, version }, files: [{ path: ENTRY, size: worker.byteLength, sha256: digest }] });
  const envelope = json({ format: 2, manifest: MANIFEST_FILE });
  const archive = createArchive(new Map([[MANIFEST_FILE, bytes], [PACKAGE_FILE, envelope], [ENTRY, worker]]));
  const verified = inspectDiagnosticsArtifact(archive);
  return { archive, ...verified };
}

export async function stageDiagnosticsArtifact(archive, dir, bundle) {
  const artifact = inspectDiagnosticsArtifact(archive);
  const abs = join(dir, ENTRY);
  await mkdir(dir, { recursive: true });
  await writeFile(abs, artifact.entries.get(ENTRY));
  return {
    pkg: artifact.pkg,
    files: [{ ...artifact.pkg.files[0], abs }],
    bytes: artifact.bytes,
    digest: artifact.digest,
    envelope: bundle ? json({ ...artifact.envelope, bundle }) : artifact.entries.get(PACKAGE_FILE),
  };
}

async function main() {
  const [out, sourceSha, releaseTag, extra] = process.argv.slice(2);
  if (!out || !/^[0-9a-f]{40}$/.test(sourceSha ?? '') || !/^manager-v[\w.-]+$/.test(releaseTag ?? '') || extra !== undefined) {
    throw new Error('usage: diagnostics-artifact.mjs <output-dir> <source-sha> <release-tag>');
  }
  const artifact = await buildDiagnosticsArtifact();
  const version = artifact.pkg.manifest.version;
  const asset = `${DIAGNOSTICS_ID}-${version.replace('+', '_')}.tar.gz`;
  const metadata = { format: 1, id: DIAGNOSTICS_ID, sourceSha, releaseTag, asset, version,
    archiveSha256: artifact.archiveSha256, manifestSha256: artifact.digest };
  await mkdir(out, { recursive: true });
  await writeFile(join(out, asset), artifact.archive);
  await writeFile(join(out, `${asset}.json`), `${JSON.stringify(metadata, null, 2)}\n`);
  console.log(JSON.stringify(metadata));
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) {
  main().catch((error) => {
    console.error(error instanceof Error ? error.message : error);
    process.exitCode = 1;
  });
}
