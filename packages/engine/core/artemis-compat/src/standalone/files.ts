import type { GameSource, WritableStore } from '@online-gal/engine-api';
import { gameSourceByteSource } from '@online-gal/vfs/archives';

interface LocalFile {
  size: number;
  source: 'local';
  read(offset: number, length: number): Promise<Uint8Array>;
}

/** Artemis's mappedRead checks instanceof in the iframe, not the caller's realm. */
export async function mountArtemis(
  source: GameSource,
  signal: AbortSignal,
  Bytes: Uint8ArrayConstructor,
  recordRead: (count: number) => void,
) {
  if (!source.capabilities.list || !source.capabilities.randomAccess || !source.readRange) {
    throw new Error('artemis 需要可枚举、支持分段读取的游戏目录。');
  }
  const files = new Map<string, LocalFile>();
  const dirs = [''];
  const seen = new Set<string>();
  const packs: string[] = [];
  const patches: string[] = [];
  for (const dir of dirs) {
    signal.throwIfAborted();
    for (const entry of await source.list(dir)) {
      signal.throwIfAborted();
      const folder = entry.endsWith('/');
      const name = folder ? entry.slice(0, -1) : entry;
      if (!name || name === '.' || name === '..' || /[\0/\\:]/.test(name)) {
        throw new Error(`artemis: invalid path component ${entry}`);
      }
      const path = dir ? `${dir}/${name}` : name;
      if (seen.has(path)) throw new Error(`artemis: duplicate path ${path}`);
      seen.add(path);
      if (folder) {
        dirs.push(path);
        continue;
      }
      const size = await source.size(path);
      if (!Number.isSafeInteger(size) || size < 0) throw new Error(`artemis: unknown size for ${path}`);
      const reader = gameSourceByteSource(source, path);
      const key = `/local/${path}`;
      files.set(key, {
        size, source: 'local',
        async read(offset, length) {
          signal.throwIfAborted();
          if (!Number.isSafeInteger(offset) || !Number.isSafeInteger(length) ||
              offset < 0 || length < 0 || offset > size - length) throw new RangeError(`Invalid range: ${path}`);
          const bytes = await reader.readRange(offset, length, signal);
          signal.throwIfAborted();
          if (bytes.byteLength !== length) throw new Error(`Short read: ${path}`);
          recordRead(length);
          return new Bytes(bytes.buffer, bytes.byteOffset, length);
        },
      });
      if (!dir && /^(?:.+\.pfs|artemis\.data)$/i.test(name)) packs.push(key);
      if (!dir && /^root\.pfs\.\d{3}$/i.test(name)) patches.push(key);
    }
  }
  signal.throwIfAborted();
  // Don't automatically activate every alternative translation alongside root.pfs.
  const base = packs.find(path => /\/root\.pfs$/i.test(path));
  const packages = base ? [base, ...patches.sort()] : packs;
  if (packages.length > 1 && !base) throw new Error('artemis: 多个候选包，请选择包含 root.pfs 的游戏根目录。');
  if (!packages.length && !files.has('/local/system.ini')) throw new Error('artemis: 缺少游戏包或 system.ini。');
  return { files, args: ['--local', '/local', ...packages] };
}

type Callback<T = void> = (error?: unknown, data?: T) => void;

/** Replace only this frame's four Emscripten save operations, never global indexedDB. */
export function artemisSaveBridge(store: WritableStore) {
  const component = (part: string) => encodeURIComponent(part).replaceAll('.', '%2E');
  const key = (db: string, id: string) => `artemis/${component(db)}/${component(id)}`;
  // Older libraries used a versioned directory. Prefer new writes without copying saves on read.
  const legacy = (path: string) => path.replace(/^artemis\//, 'artemis-b294/');
  const read = async (path: string) => (await store.read(path)) ?? store.read(legacy(path));
  return {
    getFile(db: string, id: string, done: Callback<Uint8Array>) {
      void read(key(db, id)).then(bytes => bytes ? done(null, bytes) : done('not found'), done);
    },
    existsFile(db: string, id: string, done: Callback<boolean>) {
      void read(key(db, id)).then(bytes => done(null, bytes !== undefined), done);
    },
    setFile(db: string, id: string, data: Uint8Array, done: Callback) {
      void store.write(key(db, id), new Uint8Array(data)).then(() => done(), done);
    },
    deleteFile(db: string, id: string, done: Callback) {
      const path = key(db, id);
      // Remove the fallback first so a deleted slot cannot reappear.
      void store.remove(legacy(path)).then(() => store.remove(path)).then(() => done(), done);
    },
  };
}
