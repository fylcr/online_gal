import type { GameSource } from "@online-gal/engine-api";
import type { FilesModule, GameFiles } from "./upstream.js";

/** Preserve the original tree: the upstream opener resolves roots, patches and loose resources. */
export async function openGame(
  source: GameSource,
  { GameFiles, RangeFile }: FilesModule,
  signal: AbortSignal,
): Promise<GameFiles> {
  const files = new Map<string, InstanceType<typeof RangeFile>>();
  const directories = [""];
  // A sequential source cannot slice. Keep only the last backing, not one
  // whole-file cache per archive, while the core fingerprints it in chunks.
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
      const path = dir ? `${dir}/${name}` : name;
      if (directory) {
        directories.push(path);
        continue;
      }
      // Installation media is not mounted by GameFiles; never read a multi-GB
      // installer just to discover its size on a sequential source.
      if (/\.fwp$/i.test(name)) continue;
      const size = await source.size(path);
      const length = size === -1 ? (await whole(path)).length : size;
      files.set(
        path,
        new RangeFile(length, async (offset, count, request) => {
          signal.throwIfAborted();
          const bytes =
            source.capabilities.randomAccess && source.readRange
              ? await source.readRange(path, offset, count)
              : (await whole(path)).subarray(offset, offset + count);
          signal.throwIfAborted();
          request?.throwIfAborted();
          // RangeFile validates length. VFS ranges may alias immutable game data;
          // decoders are allowed to modify or transfer the returned ArrayBuffer.
          return new Uint8Array(bytes);
        }),
      );
    }
  }
  signal.throwIfAborted();
  const game = new GameFiles(files);
  await game.open();
  signal.throwIfAborted();
  return game;
}
