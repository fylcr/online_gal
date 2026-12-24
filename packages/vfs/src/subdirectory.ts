import type { GameSource } from '@online-gal/engine-api';
import { joinPath, normalisePath } from './path.js';

/**
 * Presents one subdirectory of a game source as its root without copying data.
 * `closeSource` is false while probing sibling candidates so closing one view
 * cannot invalidate the shared source used by the remaining probes.
 */
export class SubdirectoryGameSource implements GameSource {
  readonly name: string;
  readonly capabilities: GameSource['capabilities'];
  private readonly root: string;
  readonly readRange?: GameSource['readRange'];
  readonly getBlob?: GameSource['getBlob'];
  readonly supportsBoundedRangeRead?: GameSource['supportsBoundedRangeRead'];
  readonly openRange?: GameSource['openRange'];
  readonly openStream?: GameSource['openStream'];

  constructor(
    private readonly base: GameSource,
    root: string,
    private readonly closeSource = true,
  ) {
    this.root = normalisePath(root);
    this.name = this.root.split('/').at(-1) || base.name;
    this.capabilities = base.capabilities;
    // Callers use the presence of these methods to choose a fallback.
    if (base.readRange) this.readRange = (path, ...args) => base.readRange!(this.path(path), ...args);
    if (base.getBlob) this.getBlob = path => base.getBlob!(this.path(path));
    if (base.supportsBoundedRangeRead) {
      this.supportsBoundedRangeRead = path => base.supportsBoundedRangeRead!(this.path(path));
    }
    if (base.openRange) this.openRange = (path, signal) => base.openRange!(this.path(path), signal);
    if (base.openStream) this.openStream = (path, signal) => base.openStream!(this.path(path), signal);
  }

  private path(path: string): string {
    const key = normalisePath(path);
    return this.root ? joinPath(this.root, key) : key;
  }

  list(dir = ''): Promise<readonly string[]> {
    return this.base.list(this.path(dir));
  }

  readFile(path: string): Promise<Uint8Array> {
    return this.base.readFile(this.path(path));
  }

  size(path: string): Promise<number> {
    return this.base.size(this.path(path));
  }

  exists(path: string): Promise<boolean> {
    return this.base.exists(this.path(path));
  }

  isDirectory(path: string): Promise<boolean> {
    return this.base.isDirectory(this.path(path));
  }

  async close(): Promise<void> {
    if (this.closeSource) await this.base.close?.();
  }
}
