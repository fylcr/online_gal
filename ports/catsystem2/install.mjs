import { execFileSync } from "node:child_process";
import {
  mkdirSync,
  mkdtempSync,
  readFileSync,
  realpathSync,
  renameSync,
  rmSync,
} from "node:fs";
import { basename, dirname, join, resolve } from "node:path";
import {
  archiveHash,
  installed,
  port,
  readRelease,
  releaseUrl,
  sha256,
  version,
} from "./release.mjs";

async function download() {
  const response = await fetch(releaseUrl, {
    signal: AbortSignal.timeout(120_000),
  });
  if (!response.ok)
    throw new Error(`CatSystem2 download: HTTP ${response.status}`);
  return Buffer.from(await response.arrayBuffer());
}

async function install() {
  if (process.argv.length > 3)
    throw new Error("Usage: npm run fetch:catsystem2 -- [path-to-tar.gz]");
  if (readRelease()) return;
  const archive = process.argv[2]
    ? readFileSync(process.argv[2])
    : await download();
  if (archive.length !== 13_868_499 || sha256(archive) !== archiveHash) {
    throw new Error(
      `CatSystem2 ${version}: invalid release archive, refusing to extract`,
    );
  }

  const out = join(port, "out");
  mkdirSync(out, { recursive: true });
  if (realpathSync(out) !== resolve(port, "out"))
    throw new Error("Unsafe CatSystem2 output root");
  const stage = mkdtempSync(join(out, "install-"));
  if (
    dirname(realpathSync(stage)) !== out ||
    !basename(stage).startsWith("install-")
  ) {
    throw new Error("Unsafe CatSystem2 extraction directory");
  }
  try {
    // No caller-selected output or archive members. Only the exact pinned ustar goes to tar.
    execFileSync("tar", ["-xzf", "-"], { input: archive, cwd: stage });
    if (!readRelease(stage)) throw new Error("Missing CatSystem2 release");
    renameSync(stage, installed);
  } finally {
    rmSync(stage, { recursive: true, force: true });
  }
}

await install();
console.log(
  `CatSystem2 ${version} verified in ${installed}. Restart the app or rebuild to enable it.`,
);
