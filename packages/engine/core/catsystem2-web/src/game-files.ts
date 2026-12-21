import type { GameSource } from "@online-gal/engine-api";
import type { FilesModule, GameFiles } from "./upstream.js";

// v0.11 opens KIF archives with an 8-byte header and a separate table read.
// Keep only the contiguous prefix, before the decoder can mutate its copy.
const HEADER_LIMIT = 256;

function captureHeader(
  headers: Map<string, Uint8Array>,
  path: string,
  offset: number,
  bytes: Uint8Array,
): void {
  const prefix = headers.get(path);
  const length = prefix?.length ?? 0;
  const end = Math.min(HEADER_LIMIT, offset + bytes.length);
  if (offset > length || end <= length) return;
  const next = new Uint8Array(end);
  if (prefix) next.set(prefix);
  next.set(bytes.subarray(0, end - offset), offset);
  headers.set(path, next);
}

// This is a host save namespace, not an integrity check. Hash metadata and
// bounded headers only; sequential sources get no identity-only file reads.
async function mountIdentity(
  files: ReadonlyMap<string, { size: number }>,
  headers: ReadonlyMap<string, Uint8Array>,
): Promise<string> {
  const entries = [...files.keys()]
    .sort()
    .map((path) => [
      path,
      files.get(path)!.size,
      Array.from(headers.get(path) ?? []),
    ]);
  const encoded = new TextEncoder().encode(
    JSON.stringify(["online-gal:catsystem2:mount-v1", entries]),
  );
  const digest = await crypto.subtle.digest("SHA-256", encoded);
  return Array.from(new Uint8Array(digest), (b) =>
    b.toString(16).padStart(2, "0"),
  ).join("");
}

/** Preserve the original tree: the upstream opener resolves roots, patches and loose resources. */
export async function openGame(
  source: GameSource,
  { GameFiles, RangeFile }: FilesModule,
  signal: AbortSignal,
): Promise<GameFiles> {
  const files = new Map<string, InstanceType<typeof RangeFile>>();
  const headers = new Map<string, Uint8Array>();
  const boundedPaths = new Set<string>();
  const headersToRead: Array<[string, number]> = [];
  const directories = [""];
  // A sequential source cannot slice. Keep only the last backing, not one
  // whole-file cache per archive.
  let last: { path: string; contents: Promise<Uint8Array> } | undefined;
  function whole(path: string) {
    if (last?.path !== path) last = { path, contents: source.readFile(path) };
    return last.contents;
  }

  for (const dir of directories) {
    signal.throwIfAborted();
    for (const entry of await source.list(dir)) {
      signal.throwIfAborted();
      const directory = entry.endsWith("/");
      const name = directory ? entry.slice(0, -1) : entry;
      if (!name || name === "." || name === ".." || /[\\/\0]/.test(name)) {
        throw new Error(`Invalid CatSystem2 directory entry: ${entry}`);
      }
      // No .retrom resource overlays are enabled on this mount.
      if (name.toLowerCase() === ".retrom") continue;
      const path = dir ? `${dir}/${name}` : name;
      if (directory) {
        directories.push(path);
        continue;
      }
      // Installation media is not mounted by GameFiles; never read a multi-GB
      // installer just to discover its size on a sequential source.
      if (/\.fwp$/i.test(name)) continue;
      const size = await source.size(path);
      const bounded =
        size !== -1 &&
        (await source.supportsBoundedRangeRead?.(path)) === true;
      const backing = size === -1 ? await whole(path) : undefined;
      const length = backing?.length ?? size;
      if (backing)
        captureHeader(headers, path, 0, backing.subarray(0, HEADER_LIMIT));
      else if (bounded && source.readRange && length > 0) {
        boundedPaths.add(path);
        headersToRead.push([path, Math.min(HEADER_LIMIT, length)]);
      }
      files.set(
        path,
        new RangeFile(length, async (offset, count, request) => {
          signal.throwIfAborted();
          const prefix = headers.get(path);
          const cached = prefix && offset + count <= prefix.length;
          let bytes: Uint8Array;
          if (cached) {
            bytes = prefix.subarray(offset, offset + count);
          } else if (boundedPaths.has(path) && source.readRange) {
            bytes = await source.readRange(path, offset, count);
          } else {
            const contents = await whole(path);
            captureHeader(headers, path, 0, contents.subarray(0, HEADER_LIMIT));
            bytes = contents.subarray(offset, offset + count);
          }
          signal.throwIfAborted();
          request?.throwIfAborted();
          // RangeFile validates length. VFS ranges may alias immutable game data;
          // decoders are allowed to modify or transfer the returned ArrayBuffer.
          return new Uint8Array(bytes);
        }),
      );
    }
  }
  if (headersToRead.length > 0) {
    let next = 0;
    const workers = Array.from(
      { length: Math.min(8, headersToRead.length) },
      async () => {
        for (;;) {
          const item = headersToRead[next++];
          if (item === undefined) return;
          signal.throwIfAborted();
          const [path, count] = item;
          const prefix = await source.readRange!(path, 0, count);
          if (prefix.length !== count)
            throw new Error(`Unable to read CatSystem2 file header: ${path}`);
          captureHeader(headers, path, 0, prefix);
        }
      },
    );
    await Promise.all(workers);
  }
  signal.throwIfAborted();
  const game = new GameFiles(files);
  await game.open();
  signal.throwIfAborted();
  // The pinned core consults GameFiles.identity at initialize(), after open().
  // Hash paths, sizes, and file headers before initialize(), without reading payloads.
  game.identity = await mountIdentity(files, headers);
  signal.throwIfAborted();
  return game;
}
