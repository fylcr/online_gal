import type { GameSource, GameSourceRange, WritableStore } from './types.js';

function normalise(path: string): string {
  return path
    .replace(/\\/g, '/')
    .replace(/^\.?\//, '')
    .replace(/\/{2,}/g, '/')
    .replace(/\/$/, '');
}

/**
 * An in-memory `GameSource`. Used by tests, by decoding-only fixtures, and as
 * the fallback for archives that were expanded wholesale.
 */
export class MemoryGameSource implements GameSource {
  private readonly files = new Map<string, Uint8Array>();
  private readonly dirs = new Set<string>(['']);
  readonly capabilities = {
    list: true,
    randomAccess: true,
    writable: true,
  } as const;

  constructor(readonly name = 'memory') {}

  addFile(path: string, data: Uint8Array | string): this {
    const key = normalise(path);
    const bytes =
      typeof data === 'string' ? new TextEncoder().encode(data) : data;
    this.files.set(key, bytes);
    this.registerParents(key);
    return this;
  }

  addDirectory(path: string): this {
    const key = normalise(path);
    if (key) {
      this.dirs.add(key);
      this.registerParents(key);
    }
    return this;
  }

  get fileCount(): number {
    return this.files.size;
  }

  paths(): readonly string[] {
    return [...this.files.keys()].sort();
  }

  async list(dir = ''): Promise<readonly string[]> {
    const key = normalise(dir);
    const prefix = key ? `${key}/` : '';
    const out = new Set<string>();
    for (const file of this.files.keys()) {
      if (!file.startsWith(prefix)) continue;
      const rest = file.slice(prefix.length);
      if (!rest) continue;
      const slash = rest.indexOf('/');
      out.add(slash === -1 ? rest : `${rest.slice(0, slash)}/`);
    }
    for (const candidate of this.dirs) {
      if (!candidate.startsWith(prefix)) continue;
      const rest = candidate.slice(prefix.length);
      if (!rest) continue;
      const slash = rest.indexOf('/');
      out.add(slash === -1 ? `${rest}/` : `${rest.slice(0, slash)}/`);
    }
    return [...out].sort();
  }

  async readFile(path: string): Promise<Uint8Array> {
    const key = normalise(path);
    if (this.dirs.has(key) && !this.files.has(key)) {
      throw new Error(`"${path}" is a directory`);
    }
    const data = this.files.get(key);
    if (!data) throw new Error(`no such file: "${path}"`);
    return data;
  }

  async readRange(
    path: string,
    offset: number,
    length: number,
    signal?: AbortSignal,
  ): Promise<Uint8Array> {
    const file = await this.openRange(path, signal);
    return file.readRange(offset, length, signal);
  }

  async openRange(path: string, signal?: AbortSignal): Promise<GameSourceRange> {
    signal?.throwIfAborted();
    const data = this.files.get(normalise(path));
    if (!data) throw new Error(`no such file: "${path}"`);
    return {
      size: data.byteLength,
      async readRange(offset, length, readSignal) {
        readSignal?.throwIfAborted();
        return data.slice(offset, offset + length);
      },
    };
  }

  async getBlob(path: string): Promise<Blob | undefined> {
    const data = this.files.get(normalise(path));
    return data ? new Blob([data as BlobPart]) : undefined;
  }

  supportsBoundedRangeRead(path: string): boolean {
    return this.files.has(normalise(path));
  }

  async size(path: string): Promise<number> {
    const data = this.files.get(normalise(path));
    return data ? data.byteLength : -1;
  }

  async exists(path: string): Promise<boolean> {
    const key = normalise(path);
    return this.files.has(key) || this.dirs.has(key);
  }

  async isDirectory(path: string): Promise<boolean> {
    const key = normalise(path);
    if (!key) return true;
    if (this.files.has(key)) return false;
    return this.dirs.has(key);
  }

  private registerParents(path: string): void {
    let index = path.lastIndexOf('/');
    while (index > 0) {
      this.dirs.add(path.slice(0, index));
      index = path.lastIndexOf('/', index - 1);
    }
  }
}

/** In-memory `WritableStore`, the default when persistence is switched off. */
export class MemoryStore implements WritableStore {
  private readonly files = new Map<string, Uint8Array>();

  constructor(readonly name = 'memory') {}

  async read(path: string): Promise<Uint8Array | undefined> {
    return this.files.get(normalise(path));
  }

  async write(path: string, data: Uint8Array): Promise<void> {
    this.files.set(normalise(path), data);
  }

  async remove(path: string): Promise<void> {
    this.files.delete(normalise(path));
  }

  async list(prefix = ''): Promise<readonly string[]> {
    const key = normalise(prefix);
    return [...this.files.keys()].filter((entry) => entry.startsWith(key)).sort();
  }
}

/**
 * Overlays a writable store on top of a read-only source.
 *
 * This is how browser saves work: the imported game directory is never
 * modified, while `savedata/` and friends are redirected to IndexedDB — the
 * same split AetherKiri applies to its cloud Web build.
 */
export class OverlayGameSource implements GameSource {
  readonly name: string;
  readonly capabilities: GameSource['capabilities'];
  private readonly writePrefix: string;
  private storedPaths?: Promise<ReadonlySet<string>>;

  constructor(
    private readonly base: GameSource,
    private readonly store: WritableStore,
    options: { name?: string; writePrefix?: string } = {},
  ) {
    this.name = options.name ?? base.name;
    this.writePrefix = options.writePrefix
      ? `${normalise(options.writePrefix)}/`
      : '';
    this.capabilities = {
      list: base.capabilities.list,
      randomAccess: base.capabilities.randomAccess,
      writable: true,
    };
  }

  private storePath(path: string): string {
    return `${this.writePrefix}${normalise(path)}`;
  }

  async list(dir = ''): Promise<readonly string[]> {
    const entries = new Set(await this.base.list(dir));
    const prefix = normalise(dir) ? `${normalise(dir)}/` : '';
    for (const stored of await this.store.list(this.writePrefix)) {
      const relative = stored.slice(this.writePrefix.length);
      if (!relative.startsWith(prefix)) continue;
      const rest = relative.slice(prefix.length);
      if (!rest) continue;
      const slash = rest.indexOf('/');
      entries.add(slash === -1 ? rest : `${rest.slice(0, slash)}/`);
    }
    return [...entries].sort();
  }

  async readFile(path: string): Promise<Uint8Array> {
    const stored = await this.store.read(this.storePath(path));
    if (stored) return stored;
    return this.base.readFile(path);
  }

  async readRange(
    path: string,
    offset: number,
    length: number,
    signal?: AbortSignal,
  ): Promise<Uint8Array> {
    signal?.throwIfAborted();
    const stored = await this.store.read(this.storePath(path));
    signal?.throwIfAborted();
    if (stored) return stored.subarray(offset, offset + length);
    if (this.base.readRange) return this.base.readRange(path, offset, length, signal);
    const whole = await this.base.readFile(path);
    signal?.throwIfAborted();
    return whole.subarray(offset, offset + length);
  }

  async getBlob(path: string): Promise<Blob | undefined> {
    const stored = await this.store.read(this.storePath(path));
    return stored ? new Blob([stored as BlobPart]) : this.base.getBlob?.(path);
  }

  private async storedPathsSet(): Promise<ReadonlySet<string>> {
    this.storedPaths ??= this.store
      .list(this.writePrefix)
      .then((paths) => new Set(paths));
    return this.storedPaths;
  }

  async supportsBoundedRangeRead(path: string): Promise<boolean> {
    if (!(await this.base.supportsBoundedRangeRead?.(path))) return false;
    return !(await this.storedPathsSet()).has(this.storePath(path));
  }

  async openRange(path: string, signal?: AbortSignal): Promise<GameSourceRange> {
    signal?.throwIfAborted();
    const stored = await this.store.read(this.storePath(path));
    signal?.throwIfAborted();
    if (stored) {
      return {
        size: stored.byteLength,
        async readRange(offset, length, readSignal) {
          readSignal?.throwIfAborted();
          return stored.slice(offset, offset + length);
        },
      };
    }
    if (this.base.openRange) return this.base.openRange(path, signal);
    throw new Error(`file does not support opening a version-pinned range: ${path}`);
  }

  async close(): Promise<void> {
    await this.base.close?.();
  }

  async size(path: string): Promise<number> {
    const stored = await this.store.read(this.storePath(path));
    if (stored) return stored.byteLength;
    return this.base.size(path);
  }

  async exists(path: string): Promise<boolean> {
    if (await this.store.read(this.storePath(path))) return true;
    return this.base.exists(path);
  }

  async isDirectory(path: string): Promise<boolean> {
    const key = normalise(path);
    if (key) {
      if (await this.store.read(this.storePath(key))) return false;
      const stored = await this.store.list(this.storePath(key));
      if (stored.length > 0) return true;
    }
    return this.base.isDirectory(path);
  }

  /** Writes into the overlay layer only. */
  async writeGameFile(path: string, data: Uint8Array): Promise<void> {
    await this.store.write(this.storePath(path), data);
    this.storedPaths = undefined;
  }
}
