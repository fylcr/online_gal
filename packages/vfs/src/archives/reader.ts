import type { GameSource } from '@online-gal/engine-api';
import { ArchiveGameSource } from '../sources.js';
import { dirname, normaliseDir, normalisePath } from '../path.js';
import { checkRange } from './byte-source.js';

export const ARCHIVE_BUFFER_LIMIT = 64 * 1024 * 1024;

export interface ArchiveReadOptions {
  readonly signal?: AbortSignal;
}

/** Collects a bounded range and cancels the producer once that range is available. */
export async function readStreamRange(
  stream: ReadableStream<Uint8Array>,
  offset: number,
  length: number,
  complete: boolean,
): Promise<Uint8Array> {
  const reader = stream.getReader();
  const result = new Uint8Array(length);
  let position = 0;
  let written = 0;
  try {
    while (complete || written < length) {
      const { done, value } = await reader.read();
      if (done) break;
      const start = Math.max(0, offset - position);
      const data = value.subarray(start, start + length - written);
      result.set(data, written);
      written += data.byteLength;
      position += value.byteLength;
    }
    if (written !== length || (complete && position !== length)) {
      throw new Error('archive member did not match its declared length');
    }
    return result;
  } finally {
    await reader.cancel().catch(() => undefined);
    reader.releaseLock();
  }
}

/** One entry inside an archive. */
export interface ArchiveEntry {
  /** Full path inside the archive, normalised, no leading slash. */
  readonly path: string;
  /** Uncompressed size in bytes, or -1 when unknown. */
  readonly size: number;
  /** True for explicit directory records. */
  readonly isDirectory: boolean;
}

/**
 * Read interface every archive format implements.
 *
 * Reads are lazy: constructing a reader parses only the index, never the
 * payload. For a multi-gigabyte XP3 that is the difference between instant and
 * unusable.
 */
export interface ArchiveReader {
  readonly name: string;
  readonly format: string;
  readonly encrypted?: boolean;
  list(dir?: string): readonly string[];
  has(path: string): boolean;
  isDirectory(path: string): boolean;
  readonly streaming: boolean;
  readFile(path: string, options?: ArchiveReadOptions): Promise<Uint8Array>;
  openStream(path: string, options?: ArchiveReadOptions): ReadableStream<Uint8Array>;
  readRange(path: string, offset: number, length: number, options?: ArchiveReadOptions): Promise<Uint8Array>;
  close(): Promise<void>;
  size(path: string): number;
  /** Sum of all uncompressed entry sizes. */
  totalSize(): number;
  entryCount(): number;
  /** Disable cross-directory basename aliases for a filesystem-style mount. */
  useStrictPaths(): void;
}

/** Builds an index from a flat entry list, modelling directories implicitly. */
export class ArchiveIndex {
  private readonly files = new Map<string, ArchiveEntry>();
  private readonly lower = new Map<string, string>();
  private readonly byBasename = new Map<string, string[]>();
  private readonly dirs = new Set<string>(['']);

  constructor(entries: readonly ArchiveEntry[]) {
    for (const entry of entries) {
      const path = normalisePath(entry.path);
      if (!path) continue;
      if (entry.isDirectory || path.endsWith('/')) {
        this.dirs.add(path.replace(/\/$/, ''));
        this.registerAncestors(path);
        continue;
      }
      const record: ArchiveEntry = { ...entry, path };
      this.files.set(path, record);
      this.lower.set(path.toLowerCase(), path);
      const base = path.slice(path.lastIndexOf('/') + 1).toLowerCase();
      const bucket = this.byBasename.get(base);
      if (bucket) bucket.push(path);
      else this.byBasename.set(base, [path]);
      this.registerAncestors(path);
    }
  }

  useStrictPaths(): void {
    // Keep exact and case-insensitive path indexes; basename aliases could
    // otherwise turn a sibling's unique script into this game's entry point.
    this.byBasename.clear();
  }

  private registerAncestors(path: string): void {
    let parent = dirname(path);
    while (parent) {
      if (this.dirs.has(parent)) break;
      this.dirs.add(parent);
      parent = dirname(parent);
    }
  }

  /**
   * Resolves a requested path to a stored one.
   *
   * Archives from the visual-novel world are routinely inconsistent about
   * case, so resolution falls back to a case-insensitive match and finally to
   * a unique basename match — the same leniency the native runtimes apply.
   */
  resolve(path: string): ArchiveEntry | undefined {
    const key = normalisePath(path);
    const exact = this.files.get(key);
    if (exact) return exact;
    const lowered = this.lower.get(key.toLowerCase());
    if (lowered) return this.files.get(lowered);
    const base = key.slice(key.lastIndexOf('/') + 1).toLowerCase();
    const candidates = this.byBasename.get(base);
    if (candidates && candidates.length === 1) {
      return this.files.get(candidates[0]!);
    }
    return undefined;
  }

  has(path: string): boolean {
    return this.resolve(path) !== undefined;
  }

  isDirectory(path: string): boolean {
    const key = normaliseDir(path);
    if (key === '') return true;
    if (this.files.has(key)) return false;
    return this.dirs.has(key);
  }

  list(dir = ''): readonly string[] {
    const key = normaliseDir(dir);
    const prefix = key ? `${key}/` : '';
    const out = new Set<string>();
    for (const path of this.files.keys()) {
      if (!path.startsWith(prefix)) continue;
      const rest = path.slice(prefix.length);
      if (!rest) continue;
      const slash = rest.indexOf('/');
      out.add(slash === -1 ? rest : `${rest.slice(0, slash)}/`);
    }
    for (const candidate of this.dirs) {
      if (!candidate || !candidate.startsWith(prefix)) continue;
      const rest = candidate.slice(prefix.length);
      if (!rest) continue;
      const slash = rest.indexOf('/');
      out.add(slash === -1 ? `${rest}/` : `${rest.slice(0, slash)}/`);
    }
    return [...out].sort();
  }

  get count(): number {
    return this.files.size;
  }

  sumSize(): number {
    let total = 0;
    for (const entry of this.files.values()) {
      if (entry.size > 0) total += entry.size;
    }
    return total;
  }

  paths(): readonly string[] {
    return [...this.files.keys()].sort();
  }
}

/**
 * Base class holding the shared index, the decompression cache and the
 * path-resolution policy.
 */
export abstract class BaseArchiveReader implements ArchiveReader {
  protected readonly index: ArchiveIndex;
  abstract readonly format: string;
  readonly streaming: boolean = false;
  protected readonly lifetime = new AbortController();
  private readonly cache = new Map<string, Uint8Array>();
  private cacheBytes = 0;

  constructor(
    readonly name: string,
    entries: readonly ArchiveEntry[],
    protected readonly cacheLimitBytes = 64 * 1024 * 1024,
  ) {
    this.index = new ArchiveIndex(entries);
  }

  useStrictPaths(): void {
    this.index.useStrictPaths();
  }

  list(dir = ''): readonly string[] {
    return this.index.list(dir);
  }

  has(path: string): boolean {
    return this.index.has(path);
  }

  isDirectory(path: string): boolean {
    return this.index.isDirectory(path);
  }

  size(path: string): number {
    return this.index.resolve(path)?.size ?? -1;
  }

  totalSize(): number {
    return this.index.sumSize();
  }

  entryCount(): number {
    return this.index.count;
  }

  paths(): readonly string[] {
    return this.index.paths();
  }

  async readFile(path: string, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    const signal = this.readSignal(options);
    signal.throwIfAborted();
    const entry = this.requireEntry(path);
    this.checkBufferLength(entry.size);
    const cached = this.cache.get(entry.path);
    if (cached) return cached;
    const data = await this.extract(entry);
    signal.throwIfAborted();
    this.checkBufferLength(data.byteLength);
    if (data.byteLength <= this.cacheLimitBytes) {
      if (this.cacheBytes + data.byteLength > this.cacheLimitBytes) {
        // Simple eviction: drop everything rather than track LRU order.
        this.cache.clear();
        this.cacheBytes = 0;
      }
      this.cache.set(entry.path, data);
      this.cacheBytes += data.byteLength;
    }
    return data;
  }

  openStream(path: string, options: ArchiveReadOptions = {}): ReadableStream<Uint8Array> {
    const signal = this.readSignal(options);
    let data: Uint8Array | undefined;
    let offset = 0;
    return new ReadableStream<Uint8Array>({
      pull: async (controller) => {
        signal.throwIfAborted();
        data ??= await this.readFile(path, options);
        signal.throwIfAborted();
        if (offset < data.byteLength) {
          const end = Math.min(data.byteLength, offset + 64 * 1024);
          controller.enqueue(data.subarray(offset, end));
          offset = end;
        }
        if (offset === data.byteLength) {
          data = undefined;
          controller.close();
        }
      },
      cancel() { data = undefined; },
    }, { highWaterMark: 0 });
  }

  async readRange(path: string, offset: number, length: number, options: ArchiveReadOptions = {}): Promise<Uint8Array> {
    checkRange(offset, length);
    const bytes = await this.readFile(path, options);
    return bytes.subarray(offset, offset + length);
  }

  async close(): Promise<void> {
    this.lifetime.abort(new DOMException('archive closed', 'AbortError'));
    this.cache.clear();
    this.cacheBytes = 0;
  }

  protected readSignal(options: ArchiveReadOptions): AbortSignal {
    return options.signal ? AbortSignal.any([options.signal, this.lifetime.signal]) : this.lifetime.signal;
  }

  protected requireEntry(path: string): ArchiveEntry {
    const entry = this.resolveEntry(path);
    if (!entry) throw new Error(`no such entry in ${this.format}: "${path}"`);
    return entry;
  }

  protected checkBufferLength(length: number): void {
    if (!Number.isSafeInteger(length) || length < 0 || length > ARCHIVE_BUFFER_LIMIT) {
      throw new Error(`archive member buffer budget exceeded (${ARCHIVE_BUFFER_LIMIT} bytes)`);
    }
  }

  /** Decompresses a single entry in a legacy format. */
  protected abstract extract(entry: ArchiveEntry): Promise<Uint8Array>;

  /** Exposes the resolved (real, case-correct) path of an entry. */
  protected resolveEntry(path: string): ArchiveEntry | undefined {
    return this.index.resolve(path);
  }

  asGameSource(): GameSource {
    return new ArchiveGameSource(this.name, this);
  }
}

/** Inflates a raw DEFLATE stream using the platform's `DecompressionStream`. */
export async function inflateRaw(data: Uint8Array): Promise<Uint8Array> {
  const stream = new Blob([data as BlobPart])
    .stream()
    .pipeThrough(new DecompressionStream('deflate-raw'));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

/** Inflates a zlib-wrapped stream. */
export async function inflateZlib(data: Uint8Array): Promise<Uint8Array> {
  const stream = new Blob([data as BlobPart])
    .stream()
    .pipeThrough(new DecompressionStream('deflate'));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}
