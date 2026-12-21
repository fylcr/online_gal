import { createHash } from "node:crypto";
import { existsSync, lstatSync, readFileSync, realpathSync } from "node:fs";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

// retrom-project/catsystem2-web e7e02a95a630cb47a3ff76e79060b3304b88a004
export const version = "v0.11.0";
export const releaseUrl = `https://github.com/retrom-project/catsystem2-web/releases/download/${version}/catsystem2-web.tar.gz`;
export const archiveHash =
  "4c9ac868b81e8bc46b16be3cf7ebb6df81beceb86a700cd43d01e417addc894d";
const manifestHash =
  "233f45290634be52407f48015c81a40e26e32003ce4135744506679d217405ff";
export const port = fileURLToPath(new URL(".", import.meta.url));
export const installed = join(port, "out", version);
export const sha256 = (bytes) =>
  createHash("sha256").update(bytes).digest("hex");

// The channel lock only needs to list build.json. Verify its pin before using
// any of its filenames, both on the build host and in a downloaded manager.
export const manifestName = `${version}/build.json`;
export function runtimeInventory(manifest) {
  if (!manifest || sha256(manifest) !== manifestHash)
    throw new Error("CatSystem2: SHA-256 mismatch: build.json");
  const { format, files } = JSON.parse(manifest.toString("utf8"));
  if (format !== "catsystem2-web-standalone")
    throw new Error("Unexpected CatSystem2 ABI");
  return [
    { name: manifestName, size: manifest.length, sha256: manifestHash },
    ...files.map(({ path, size, sha256 }) => ({ name: `${version}/${path}`, size, sha256 })),
  ];
}

export function readRelease(directory = installed) {
  if (!existsSync(directory)) return null;
  function read(path, hash) {
    const file = join(directory, path);
    if (realpathSync(file) !== resolve(file) || !lstatSync(file).isFile()) {
      throw new Error(`CatSystem2: invalid release path: ${path}`);
    }
    const bytes = readFileSync(file);
    if (sha256(bytes) !== hash)
      throw new Error(`CatSystem2: SHA-256 mismatch: ${path}`);
    return bytes;
  }
  const inventory = runtimeInventory(read("build.json", manifestHash));
  for (const { name, size, sha256: hash } of inventory) {
    const path = name.slice(version.length + 1);
    const bytes = read(path, hash);
    if (bytes.length !== size)
      throw new Error(`CatSystem2: wrong size: ${path}`);
  }
  return inventory;
}
