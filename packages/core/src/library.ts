import {
  DefaultProbeContext,
  MemoryGameSource,
  OverlayGameSource,
  RuntimeRegistry,
  type GameSource,
  type RuntimeProvider,
} from '@online-gal/engine-api';
import {
  CompositeGameSource,
  FileListSource,
  FileSystemDirectorySource,
  IndexedDbStore,
  basename,
  joinPath,
  normaliseImportedFiles,
  SubdirectoryGameSource,
  type FileSystemHandlePermission,
  type ImportedFile,
} from '@online-gal/vfs';
import {
  ARCHIVE_EXTENSIONS,
  archiveToGameSource,
  blobByteSource,
  openVolumeArchive,
  openArchive,
  openGameSourceArchive,
  orderArchiveVolumes,
  type ArchiveReader,
} from '@online-gal/vfs/archives';
import { openArchiveLink } from './archive-url.js';
import { Database, keyPrefixRange, request } from './db.js';
import { saveOverlayNamespace, saveSlotPrefix } from './storage.js';
import {
  assertGameId,
  createId,
  type DetectionRecord,
  type GameRecord,
  type GameSourceDescriptor,
} from './types.js';

const DB_NAME = 'online-gal';
const DB_VERSION = 1;
const STORE_GAMES = 'games';
const STORE_FILE_INDEX = 'fileIndex';
const IMPORTED_FILES_NAMESPACE = 'files';

/** The saved directory cannot be read without granting access or picking it again. */
export class DirectoryPermissionError extends Error {
  readonly code = 'directory-permission-required';

  constructor(readonly gameId: string) {
    super('the game folder is unavailable; restore read access or select it again');
    this.name = 'DirectoryPermissionError';
  }
}

/** File inputs do not survive navigation; persisted handles can lose permission. */
export class ArchivePermissionError extends Error {
  readonly code = 'archive-permission-required';

  constructor(readonly gameId: string) {
    super('the original archive is unavailable; restore read access or select it again');
    this.name = 'ArchivePermissionError';
  }
}

export type ArchiveInput = FileSystemFileHandle | File;
export type ArchiveSelection = ArchiveInput | readonly ArchiveInput[];

export function isStandaloneArchive(name: string): boolean {
  return /\.(?:zip|7z|rar)$/i.test(name);
}

/** Extensions that are archives rather than regular game files. */
export function isArchivePath(path: string): boolean {
  const lower = path.toLowerCase();
  return ARCHIVE_EXTENSIONS.some((extension) => lower.endsWith(extension));
}

export interface ImportRequest {
  readonly name: string;
  readonly source: GameSourceDescriptor;
  /** Cancel a pending link probe or detection before the import transaction. */
  readonly signal?: AbortSignal;
  /** Original selection, never passed to IndexedDB as a File. */
  readonly archive?: ArchiveSelection;
  /** Used for this import and current page session only; never written to IndexedDB. */
  readonly password?: string;
  readonly files?: readonly ImportedFile[];
  /** Overrides the derived display name. */
  readonly title?: string;
}

export interface ImportResult {
  readonly record: GameRecord;
  /** True when a matching local game or the same remote URL was updated. */
  readonly replaced: boolean;
  /** All records when the selected source contains multiple games. */
  readonly records?: readonly GameRecord[];
}

export interface GameLibraryOptions {
  readonly registry: RuntimeRegistry;
  readonly dbName?: string;
}

interface ImportSource {
  /** Unmodified tree, without mounted packages or the synthetic outer filename. */
  source: GameSource;
  original?: GameSource;
  descriptor: GameSourceDescriptor;
  files?: readonly ImportedFile[];
  selection?: readonly File[];
}

interface Candidate {
  path: string;
  detection: DetectionRecord;
}

const MAX_WRAPPERS = 5;

function sameSelection(previous: GameRecord, descriptor: GameSourceDescriptor, name: string): boolean {
  const source = previous.source;
  if (source.kind !== descriptor.kind) return false;
  switch (source.kind) {
    case 'remote-archive':
      return source.remoteArchive?.url === descriptor.remoteArchive?.url &&
        JSON.stringify(source.remoteArchive?.urls) === JSON.stringify(descriptor.remoteArchive?.urls);
    case 'archive': return source.archive?.name === descriptor.archive?.name &&
      source.archive?.size === descriptor.archive?.size;
    case 'directory': return source.handle?.name === descriptor.handle?.name;
    case 'local': return source.localPath === descriptor.localPath;
    case 'files': return (source.collectionName ?? previous.name) === name;
  }
}

function selectionHandle(source: GameSourceDescriptor): FileSystemHandle | undefined {
  return source.handle ?? source.archive?.handle ?? source.archive?.parts?.[0]?.handle;
}

function childDirectory(entry: string): boolean {
  return entry.endsWith('/') && !entry.startsWith('.') && !entry.includes('\\');
}

/**
 * Owns the game library: persisted records, per-game file storage, the
 * detection result, and the save slots.
 *
 * File storage lives in the same IndexedDB database as the records, under a
 * per-game prefix, so deleting an entry reclaims its content in one pass. That
 * is the browser counterpart of AetherKiri staging an imported game into a
 * writable application-owned location.
 */
export class GameLibrary {
  private readonly db: Database;
  private readonly selectedArchives = new Map<string, readonly File[]>();

  constructor(private readonly options: GameLibraryOptions) {
    this.db = new Database({
      name: options.dbName ?? DB_NAME,
      version: DB_VERSION,
      stores: [STORE_GAMES, 'saves', 'settings', STORE_FILE_INDEX],
    });
  }

  /* ---------------------------------------------------------------- */
  /* Records                                                          */
  /* ---------------------------------------------------------------- */

  async list(): Promise<readonly GameRecord[]> {
    return this.db.transaction([STORE_GAMES], 'readonly', (transaction) =>
      request<GameRecord[]>(
        transaction.objectStore(STORE_GAMES).getAll() as IDBRequest<GameRecord[]>,
      ),
    );
  }

  async get(id: string): Promise<GameRecord | null> {
    const record = await this.db.transaction([STORE_GAMES], 'readonly', (transaction) =>
      request<GameRecord | undefined>(
        transaction.objectStore(STORE_GAMES).get(id) as IDBRequest<GameRecord | undefined>,
      ),
    );
    return record ?? null;
  }

  async put(record: GameRecord): Promise<void> {
    assertGameId(record.id);
    await this.db.transaction([STORE_GAMES], 'readwrite', (transaction) =>
      request(transaction.objectStore(STORE_GAMES).put(record, record.id)),
    );
  }

  async patch(id: string, patch: Partial<GameRecord>): Promise<GameRecord | null> {
    assertGameId(id);
    return this.db.transaction([STORE_GAMES], 'readwrite', async (transaction) => {
      const games = transaction.objectStore(STORE_GAMES);
      const existing = await request<GameRecord | undefined>(games.get(id));
      if (!existing) return null;
      const updated: GameRecord = { ...existing, ...patch, id };
      await request(games.put(updated, id));
      return updated;
    });
  }

  /** Removes a game and its application-owned files and saves in one transaction. */
  async remove(id: string): Promise<void> {
    assertGameId(id);
    await this.db.transaction([STORE_GAMES, 'saves', STORE_FILE_INDEX], 'readwrite', async (transaction) => {
      const saves = transaction.objectStore('saves');
      const files = transaction.objectStore(STORE_FILE_INDEX);
      await Promise.all([
        request(transaction.objectStore(STORE_GAMES).delete(id)),
        request(saves.delete(keyPrefixRange(saveSlotPrefix(id)))),
        request(saves.delete(keyPrefixRange(`${saveOverlayNamespace(id)}\u0000`))),
        request(files.delete(keyPrefixRange(importedFilePrefix(id)))),
      ]);
    });
    this.selectedArchives.delete(id);
  }
  /* ---------------------------------------------------------------- */

  /** Finish all probing and blob reads before opening the shared write transaction. */
  async import(input: ImportRequest): Promise<ImportResult> {
    return this.importSource(input, await this.materialise(input));
  }

  private async importSource(input: ImportRequest, selected: ImportSource, retry?: GameRecord): Promise<ImportResult> {
    const { source, original, descriptor, selection, files = [] } = selected;
    let candidates: Candidate[];
    try {
      candidates = await this.detectImportRoots(selected, input.signal);
    } finally {
      await Promise.all([source.close?.(), original?.close?.()]);
    }
    input.signal?.throwIfAborted();
    const pending = await Promise.all(candidates.map(async ({ path, detection }) => {
      const name = candidates.length > 1 ? basename(path) : input.name;
      const members = path ? files.filter(file => file.path.startsWith(path + '/')) : files;
      const saved: GameSourceDescriptor = {
        ...descriptor,
        // Explicit '' keeps new root records distinct from legacy records
        // that did not store a root (and implicitly unwrapped one archive level).
        gameRoot: path,
        ...(descriptor.kind === 'files' ? { fileCount: members.length, collectionName: input.name } : {}),
      };
      const keepBlobs = detection.runtimeId === 'ethornell' || detection.runtimeId === 'renpy';
      const contents = await Promise.all(members.map(async ({ path, file }) => ({
        path, bytes: keepBlobs || isArchivePath(path) ? file : await blobToBytes(file),
      })));
      return { name, detection, saved, contents };
    }));

    // Handle comparison is asynchronous and would auto-close an IndexedDB
    // write transaction. Only reuse a binding verified before the transaction.
    const handle = selectionHandle(descriptor);
    const verified = new Map<string, number>();
    if (handle) {
      for (const record of await this.list()) {
        if (!sameSelection(record, descriptor, input.name)) continue;
        const old = selectionHandle(record.source);
        if (old && await handle.isSameEntry(old).catch(() => false)) {
          verified.set(record.id, record.detection.detectedAt);
        }
      }
    }
    input.signal?.throwIfAborted();
    const imported = await this.db.transaction([STORE_GAMES, STORE_FILE_INDEX], 'readwrite', async transaction => {
      const games = transaction.objectStore(STORE_GAMES);
      const storedFiles = transaction.objectStore(STORE_FILE_INDEX);
      const records = await request<GameRecord[]>(games.getAll());
      const previous = records.filter(record => {
        if (!sameSelection(record, descriptor, input.name)) return false;
        if (retry?.id === record.id) return true;
        if (!handle && !selectionHandle(record.source)) return true;
        return verified.get(record.id) === record.detection.detectedAt;
      });
      if (retry && !previous.some(record => record.id === retry.id &&
          record.detection.detectedAt === retry.detection.detectedAt)) {
        throw new Error('游戏记录已更改，请返回游戏库重试。');
      }
      const results: ImportResult[] = [];
      for (const { name, detection, saved, contents } of pending) {
        input.signal?.throwIfAborted();
        const index = previous.findIndex(record => record.source.gameRoot === saved.gameRoot &&
          (descriptor.kind === 'remote-archive' || retry?.id === record.id || handle ||
           !record.detection.runtimeId || record.detection.runtimeId === detection.runtimeId));
        // Upgrade a pre-discovery record in place, once. Never give siblings
        // the same ID or transfer saves from a different selected collection.
        const match = index >= 0 ? index : previous.findIndex(record =>
          retry ? record.id === retry.id : record.source.gameRoot === undefined &&
            (record.detection.runtimeId === null || (pending.length === 1 &&
              (descriptor.kind === 'remote-archive' || record.detection.runtimeId === detection.runtimeId))));
        const existing = match < 0 ? undefined : previous.splice(match, 1)[0];
        const record: GameRecord = existing
          ? { ...existing, name, source: saved, detection }
          : {
            id: createId(), name,
            ...(input.title && pending.length === 1 ? { title: input.title } : {}),
            source: saved, detection, config: {}, addedAt: Date.now(),
            lastPlayedAt: null, playTimeMs: 0, favorite: false, tags: [],
          };
        const prefix = importedFilePrefix(record.id);
        await request(storedFiles.delete(keyPrefixRange(prefix)));
        await Promise.all(contents.map(({ path, bytes }) => request(storedFiles.put(bytes, prefix + path))));
        results.push({ record: await putImportedRecord(games, record), replaced: !!existing });
      }
      input.signal?.throwIfAborted();
      return results;
    });
    for (const { record } of imported) this.rememberSelection(record, selection);
    const first = imported[0]!;
    return imported.length > 1 ? { ...first, records: imported.map(({ record }) => record) } : first;
  }

  private async detectImportRoots(selected: ImportSource, signal?: AbortSignal): Promise<Candidate[]> {
    let path = '';
    for (let depth = 0; ; depth++) {
      signal?.throwIfAborted();
      const entries = await selected.source.list(path);
      const candidate = await this.probeAtRoot(selected, path, entries);
      if (candidate.detection.runtimeId !== null) return [candidate];
      if (entries.length === 1 && childDirectory(entries[0]!)) {
        if (depth >= MAX_WRAPPERS) return [candidate];
        path = joinPath(path, entries[0]!);
        continue;
      }
      // A mixed directory gets exactly one pass. Do not start a new wrapper
      // budget inside each child, and do not descend into an identified game.
      const found: Candidate[] = [];
      for (const entry of entries) {
        if (!childDirectory(entry)) continue;
        signal?.throwIfAborted();
        const child = await this.probeAtRoot(selected, joinPath(path, entry));
        if (child.detection.runtimeId !== null) found.push(child);
      }
      return found.length ? found : [candidate];
    }
  }

  private async probeAtRoot(selected: ImportSource, path: string, entries?: readonly string[]): Promise<Candidate> {
    const view = new SubdirectoryGameSource(selected.source, path, false);
    // Outer files are for native mounts only, never for deciding which folders
    // to traverse. Do not decompress nested XP3s just to identify their names.
    if (selected.original) {
      const source = new CompositeGameSource(view.name, [view, selected.original]);
      return { path, detection: await this.detect(source, false) };
    }
    const mounted = await this.withArchives(view, view.name, entries);
    try {
      return { path, detection: await this.detect(mounted, false) };
    } finally {
      await mounted.close?.();
    }
  }

  private rememberSelection(record: GameRecord, files?: readonly File[]): void {
    const archive = record.source.archive;
    if (files?.length && archive && !(archive.parts ?? [archive]).every(part => part.handle)) {
      this.selectedArchives.set(record.id, [...files]);
    }
    else this.selectedArchives.delete(record.id);
  }

  private async prepareArchive(input: ArchiveSelection, name: string, password?: string,
    expected?: GameSourceDescriptor['archive']) {
    const selected = 'name' in input ? [input] : input;
    if (!selected.length) throw new Error('请选择压缩包及全部分卷。');
    const volumes = selected.length > 1 ? orderArchiveVolumes(selected) : undefined;
    const archiveName = volumes?.name ?? selected[0]!.name;
    if (!isStandaloneArchive(archiveName)) throw new Error('请选择 ZIP、7z 或 RAR 压缩包及其全部分卷。');
    const ordered = await Promise.all((volumes?.parts ?? selected).map(async item => {
      const file = 'getFile' in item ? await item.getFile() : item;
      if (item.name !== file.name) throw new Error('分卷文件已变更，请重新选择。');
      return { file, handle: 'getFile' in item ? item : undefined };
    }));
    if (expected) {
      const expectedParts = expected.parts;
      if (expectedParts) {
        if (expectedParts.length !== ordered.length || expectedParts.some((part, index) =>
          part.name !== ordered[index]!.file.name || part.size !== ordered[index]!.file.size)) {
          throw new Error(`请选择原压缩包「${expected.name}」的全部分卷。如需更换版本，请从游戏库重新添加。`);
        }
      } else if (ordered.length !== 1 || ordered[0]!.file.name !== expected.name || ordered[0]!.file.size !== expected.size) {
        throw new Error(`请选择原压缩包「${expected.name}」。如需更换版本，请从游戏库重新添加。`);
      }
    }
    const totalSize = ordered.reduce((total, part) => total + part.file.size, 0);
    if (!Number.isSafeInteger(totalSize)) throw new Error('压缩包分卷总大小无效。');
    const parts = ordered.map(({ file }) => ({ name: file.name, source: blobByteSource(file) }));
    const options = { password, standaloneOnly: true };
    const reader = volumes ? await openVolumeArchive(parts, options) : await openArchive(archiveName, parts[0]!.source, options);
    const descriptor: GameSourceDescriptor = {
      kind: 'archive',
      ...((reader.encrypted ?? !!password) ? { encrypted: true } : {}),
      archive: {
        name: archiveName,
        size: totalSize,
        ...(ordered.length === 1 && ordered[0]!.handle ? { handle: ordered[0]!.handle } : {}),
        ...(ordered.length > 1 ? { parts: ordered.map(({ file, handle }) => ({ name: file.name, size: file.size, ...(handle ? { handle } : {}) })) } : {}),
      },
    };
    const inputFiles = ordered.map(({ file }) => ({ path: file.name, file }));
    reader.useStrictPaths();
    return {
      source: archiveToGameSource(reader), original: new FileListSource(name, inputFiles),
      descriptor, selection: ordered.map(({ file }) => file),
    };
  }

  /** Builds a source for detection before persisting the import. */
  private async materialise(
    request_: ImportRequest,
  ): Promise<ImportSource> {
    switch (request_.source.kind) {
      case 'remote-archive':
        return this.mountLink(request_.source, request_.name, request_.signal, request_.password);
      case 'archive': {
        if (!request_.archive) throw new Error('an archive import needs a file selection');
        return this.prepareArchive(request_.archive, request_.name, request_.password);
      }
      case 'directory': {
        const handle = request_.source.handle;
        if (!handle) throw new Error('a directory import needs a directory handle');
        const source = new FileSystemDirectorySource(handle.name, handle);
        return { source, descriptor: { kind: 'directory', handle } };
      }
      case 'files': {
        const files = normaliseImportedFiles(request_.files ?? []);
        if (files.length === 0) throw new Error('a file import needs at least one file');
        const source = new FileListSource(request_.name, files);
        return {
          source,
          files,
          descriptor: { kind: 'files', fileCount: files.length },
        };
      }
      case 'local': {
        const path = request_.source.localPath ?? '';
        const source = await this.openLocalSource(path, request_.name);
        return { source, descriptor: request_.source };
      }
      default:
        throw new Error(`unsupported source kind: ${String(request_.source.kind)}`);
    }
  }

  /**
   * Opens a game served from the dev server's configured game root.
   *
   * This is a developer convenience only: it lets a local folder be played
   * without importing, and it is never used by the deployed product path.
   */
  private async openLocalSource(basePath: string, name: string): Promise<GameSource> {
    const base = basePath.replace(/\/+$/, '');
    const index = await fetch(`${base}/__index.json`)
      .then((response) => (response.ok ? (response.json() as Promise<string[]>) : null))
      .catch(() => null);
    if (!index) {
      throw new Error(
        `the dev server exposed no file index at "${base}/__index.json"; ` +
          'import the game directory instead',
      );
    }
    const memory = new MemoryGameSource(name);
    await Promise.all(
      index.map(async (path) => {
        const response = await fetch(`${base}/${path}`);
        if (!response.ok) return;
        memory.addFile(path, new Uint8Array(await response.arrayBuffer()));
      }),
    );
    return memory;
  }

  private fileStore(): IndexedDbStore {
    return new IndexedDbStore(IMPORTED_FILES_NAMESPACE, this.options.dbName ?? DB_NAME, STORE_FILE_INDEX);
  }

  /**
   * Opens a stored game, merging any archives it contains into the view.
   *
   * A KiriKiri title distributed as `data.xp3` has no loose files to probe, so
   * the archive is mounted as an additional layer. Missing or unreadable
   * archives degrade to the loose files instead of failing the import.
   */
  private async openStoredSource(
    id: string,
    store: IndexedDbStore,
    name: string,
    runtimeId: string | null,
    gameRoot?: string,
  ): Promise<GameSource> {
    const prefix = `${id}/`;
    const paths = (await store.list(prefix)).filter((path) => path.startsWith(prefix));
    if (paths.length === 0) throw new Error('the stored files for this game are missing; re-import it');
    const entries: ImportedFile[] = [];
    for (const fullPath of paths) {
      const file = await store.readBlob(fullPath);
      if (file) entries.push({ path: fullPath.slice(prefix.length), file });
    }
    if (gameRoot !== undefined) {
      return this.withArchives(this.atGameRoot(new FileListSource(name, entries), gameRoot), name);
    }
    return this.fromImportedFiles(name, entries, runtimeId);
  }

  private async mountLink(descriptor: GameSourceDescriptor, name: string, signal?: AbortSignal, password?: string) {
    const { reader, file, remoteArchive } = await openArchiveLink(descriptor.remoteArchive, signal, password);
    reader.useStrictPaths();
    return {
      source: archiveToGameSource(reader), original: file,
      descriptor: { kind: 'remote-archive' as const, remoteArchive, ...((reader.encrypted ?? !!password) ? { encrypted: true } : {}) },
    };
  }

  /** Pre-discovery records used one implicit wrapper; new roots are absolute within the member tree. */
  private async archiveView(selected: ImportSource, record: GameRecord): Promise<GameSource> {
    const { source, original } = selected;
    const top = record.source.gameRoot === undefined ? await source.list() : [];
    const path = record.source.gameRoot ?? (top.length === 1 && top[0]!.endsWith('/') ? top[0]! : '');
    const view = path ? new SubdirectoryGameSource(source, path) : source;
    return new CompositeGameSource(record.name, [view, original!]);
  }

  private contents(reader: ArchiveReader, standalone: boolean): GameSource {
    // The index lists implicit directories too. Never unwrap an engine's asset pack.
    const top = standalone ? reader.list() : [];
    return archiveToGameSource(reader, top.length === 1 && top[0]?.endsWith('/') ? top[0] : '');
  }

  private async fromImportedFiles(name: string, files: readonly ImportedFile[], runtimeId?: string | null): Promise<GameSource> {
    // A loose Ren'Py export owns its game.zip. A single outer package still
    // needs mounting even if the game inside was detected as Ren'Py.
    if (files.length > 1 && (runtimeId === 'renpy' || looksLikeRenpyDirectory(files))) {
      return new FileListSource(name, files);
    }
    const isPackage = ({ path }: ImportedFile) => !path.includes('/') && isArchivePath(path);
    const loose = new FileListSource(name, files.filter(file => !isPackage(file)));
    const packages = files.filter(isPackage);
    if (!packages.length) return loose;
    const paths = packages.map(({ path }) => path).sort();
    return this.combine(loose, name, paths, new FileListSource(name, packages), files.length === 1);
  }

  /**
   * Mounts archives on top of a loose-file view.
   *
   * An archive is mounted twice over, and both halves are load-bearing:
   *
   *  - its **contents** become a layer, because that is how the interpreted runtimes
   *    read a packaged game at all; and
   *  - the archive **file itself** stays reachable by path, in a last layer, because
   *    the framed KiriKiri WebAssembly shell mounts one archive and parses it itself.
   *    Without this second half a `.zip`/`.xp3` imported as a file is expanded out of
   *    existence: the engine's mount probe finds no archive and declines the game,
   *    even though the bytes are right there in the same source.
   *
   * The contents layer comes first so an inner path wins; the archive-file layer is
   * last, so it only answers for the archive's own path.
   */
  private async combine(
    loose: GameSource,
    name: string,
    archives: readonly string[],
    packages = loose,
    standalone = false,
  ): Promise<GameSource> {
    if (!archives.length) return loose;
    const layers: GameSource[] = [loose];
    for (const archivePath of archives) {
      const standalonePackage = standalone && isStandaloneArchive(archivePath);
      try {
        const reader = await openGameSourceArchive(packages, archivePath, { validatePassword: standalonePackage });
        if (isStandaloneArchive(archivePath)) reader.useStrictPaths();
        layers.push(this.contents(reader, standalonePackage));
      } catch (error) {
        // Native engines may still consume their own opaque packages. But a
        // failed standalone streaming import must not look like a valid game.
        if (standalonePackage) throw error;
      }
    }
    if (packages !== loose) layers.push(packages);
    return layers.length === 1 ? loose : new CompositeGameSource(name, layers);
  }

  private async withArchives(source: GameSource, name: string, entries?: readonly string[]): Promise<GameSource> {
    const root = entries ?? await source.list('');
    if (root.includes('index.html') && root.includes('game.zip') &&
        ['renpy-pre.js', 'renpy.js', 'renpy.wasm'].some((path) => root.includes(path))) return source;
    return this.combine(source, name, root.filter(isArchivePath));
  }

  private async detectAndClose(source: GameSource): Promise<DetectionRecord> {
    try {
      return await this.detect(source, false);
    } finally {
      await source.close?.();
    }
  }

  /* ---------------------------------------------------------------- */
  /* Runtime access                                                   */
  /* ---------------------------------------------------------------- */

  /**
   * Reopens a library entry for play.
   *
   * The writable overlay keeps the imported content read-only while giving the
   * engine a place to write saves and configuration, which is what makes a
   * browser session behave like a real install.
   */
  async openSource(record: GameRecord, password?: string): Promise<GameSource> {
    const base = await this.openBaseSource(record, password);
    const store = new IndexedDbStore(saveOverlayNamespace(record.id), this.options.dbName ?? DB_NAME, 'saves');
    return new OverlayGameSource(base, store, { name: record.name, writePrefix: 'userfs' });
  }

  /** Updates an existing directory binding only after the selected folder can be read. */
  async reselectDirectory(id: string, handle: FileSystemDirectoryHandle): Promise<GameRecord> {
    assertGameId(id);
    const original = await this.get(id);
    if (!original || original.source.kind !== 'directory') throw new Error('the directory game no longer exists');
    if (!(await hasPermission(handle))) throw new DirectoryPermissionError(id);
    const directory = new FileSystemDirectorySource(handle.name, handle);
    const view = this.atGameRoot(directory, original.source.gameRoot);
    if (original.source.gameRoot && !(await view.isDirectory(''))) throw new Error('所选文件夹中找不到原游戏目录。');
    if (!(await hasFiles(view))) throw new Error('the selected game folder is empty');
    const detection = await this.detectAndClose(await this.withArchives(view, original.name));

    return this.db.transaction([STORE_GAMES], 'readwrite', async (transaction) => {
      const games = transaction.objectStore(STORE_GAMES);
      const current = await request<GameRecord | undefined>(games.get(id));
      if (current?.source.kind !== 'directory') throw new Error('the directory game no longer exists');
      const updated: GameRecord = { ...current, source: { ...current.source, handle }, detection };
      await request(games.put(updated, id));
      return updated;
    });
  }

  /** Restore a moved archive without replacing another game's record or saves. */
  async reselectArchive(id: string, input: ArchiveSelection, password?: string): Promise<GameRecord> {
    return (await this.retryArchive(id, input, password)).record;
  }

  /** A previous failed import may now resolve to several games. */
  async retryArchive(id: string, input: ArchiveSelection, password?: string): Promise<ImportResult> {
    assertGameId(id);
    const original = await this.get(id);
    const expected = original?.source.archive;
    if (!original || original.source.kind !== 'archive' || !expected) throw new Error('压缩包记录已删除。');
    const selected = await this.prepareArchive(input, original.name, password, expected);
    if (original.detection.runtimeId === null) {
      return this.importSource({ name: original.name, source: original.source }, selected, original);
    }
    const { descriptor, selection } = selected;
    const detection = await this.detectAndClose(await this.archiveView(selected, original));
    if (detection.runtimeId !== original.detection.runtimeId) {
      throw new Error('所选压缩包与原游戏的引擎不符。');
    }
    const record = await this.db.transaction([STORE_GAMES], 'readwrite', async (transaction) => {
      const games = transaction.objectStore(STORE_GAMES);
      const current = await request<GameRecord | undefined>(games.get(id));
      if (current?.source.kind !== 'archive' || current.source.archive?.name !== expected.name ||
          current.source.archive.size !== expected.size || current.detection.detectedAt !== original.detection.detectedAt) {
        throw new Error('游戏记录已更改，请返回游戏库重试。');
      }
      return putImportedRecord(games, {
        ...current,
        source: { ...descriptor, gameRoot: original.source.gameRoot },
        detection,
      });
    });
    this.rememberSelection(record, selection);
    return { record, replaced: true };
  }

  private async openArchiveSource(record: GameRecord, password?: string): Promise<GameSource> {
    const archive = record.source.archive;
    if (!archive) throw new ArchivePermissionError(record.id);
    try {
      const descriptors = archive.parts ?? [archive];
      const files = await Promise.all(descriptors.map(async (part, index) => {
        if (part.handle && !(await hasPermission(part.handle))) throw new ArchivePermissionError(record.id);
        const file = part.handle ? await part.handle.getFile() : this.selectedArchives.get(record.id)?.[index];
        if (!file || file.name !== part.name || file.size !== part.size) throw new ArchivePermissionError(record.id);
        return file;
      }));
      const selected = await this.prepareArchive(files, record.name, password, archive);
      return this.archiveView(selected, record);
    } catch (error) {
      if (error instanceof DOMException &&
          ['NotAllowedError', 'NotFoundError', 'NotReadableError', 'SecurityError'].includes(error.name)) {
        throw new ArchivePermissionError(record.id);
      }
      throw error;
    }
  }

  private async openBaseSource(record: GameRecord, password?: string): Promise<GameSource> {
    const { source } = record;
    switch (source.kind) {
      case 'remote-archive': {
        const linked = await this.mountLink(source, record.name, undefined, password);
        return this.archiveView(linked, record);
      }
      case 'archive':
        return this.openArchiveSource(record, password);
      case 'directory': {
        if (!source.handle || !(await hasPermission(source.handle))) {
          throw new DirectoryPermissionError(record.id);
        }
        const directory = this.atGameRoot(new FileSystemDirectorySource(record.name, source.handle), source.gameRoot);
        let entries: readonly string[];
        try {
          entries = await directory.list('');
        } catch (error) {
          if (error instanceof DOMException &&
              ['NotAllowedError', 'NotFoundError', 'SecurityError'].includes(error.name)) {
            throw new DirectoryPermissionError(record.id);
          }
          throw error;
        }
        return this.withArchives(directory, record.name, entries);
      }
      case 'files':
        return this.openStoredSource(record.id, this.fileStore(), record.name, record.detection.runtimeId, source.gameRoot);
      case 'local': {
        const local = await this.openLocalSource(source.localPath ?? '', record.name);
        return this.withArchives(this.atGameRoot(local, source.gameRoot), record.name);
      }
      default:
        throw new Error(`unsupported source kind: ${String(source.kind)}`);
    }
  }

  private atGameRoot(source: GameSource, gameRoot?: string): GameSource {
    return gameRoot ? new SubdirectoryGameSource(source, gameRoot) : source;
  }

  /** Runs every registered provider's probe and records the outcome. */
  async detect(source: GameSource, recursiveSuffixSearch = true): Promise<DetectionRecord> {
    const outcome = await this.options.registry.discover(source, { recursiveSuffixSearch });
    const selected = outcome.selected;

    const availability = ((): DetectionRecord['availability'] => {
      if (!selected) return 'unknown';
      const provider = this.options.registry.get(selected.runtimeId);
      if (!provider) return 'unavailable';
      if (selected.availability === 'unavailable') return 'unavailable';
      // A provider that knows it has no working backend outranks the probe's
      // own confidence: identifying an engine is not the same as running it.
      if (provider.availability === 'unavailable') return 'unavailable';
      return selected.confidence === 'low' ? 'uncertain' : 'runnable';
    })();

    return {
      runtimeId: selected?.runtimeId ?? null,
      runtimeName: selected?.displayName ?? null,
      confidence: selected?.confidence ?? 'none',
      score: selected?.score ?? 0,
      availability,
      evidence: selected?.evidence ?? [],
      alternatives: outcome.matches.slice(1, 5).map((match) => ({
        runtimeId: match.runtimeId,
        displayName: match.displayName,
        score: match.score,
      })),
      detectedAt: Date.now(),
    };
  }

  /** Retry the original link without putting its URL back into the form. */
  async retryLink(id: string, signal?: AbortSignal, password?: string): Promise<ImportResult> {
    const record = await this.get(id);
    if (record?.source.kind !== 'remote-archive' || !record.source.remoteArchive) throw new Error('直链记录已删除。');
    const input = { name: record.name, source: record.source, signal, password };
    return this.importSource(input, await this.materialise(input), record);
  }

  /** Re-detects a stored game, e.g. after an engine was added to the platform. */
  async redetect(id: string): Promise<GameRecord | null> {
    const record = await this.get(id);
    if (!record) return null;
    if (record.source.kind === 'remote-archive' && !record.detection.runtimeId) return (await this.retryLink(id)).record;
    const source = await this.openSource(record);
    const detection = await this.detectAndClose(source);
    return this.patch(id, { detection });
  }

  /** Counts a provider against a source without touching the library. */
  async probeWith(runtimeId: string, source: GameSource) {
    return this.options.registry.probeRuntime(runtimeId, source);
  }
}

/** Some browsers expose a picker but cannot clone its handle into IndexedDB.
 * Structured clone errors are synchronous, so the transaction is still usable. */
async function putImportedRecord(games: IDBObjectStore, record: GameRecord): Promise<GameRecord> {
  let write: IDBRequest<IDBValidKey>;
  try {
    write = games.put(record, record.id);
  } catch (error) {
    const archive = record.source.archive;
    if (!archive || !(archive.handle || archive.parts?.some(part => part.handle)) ||
        !(error instanceof DOMException && error.name === 'DataCloneError')) throw error;
    const { name, size } = archive;
    const parts = archive.parts?.map(({ name, size }) => ({ name, size }));
    record = { ...record, source: { ...record.source, archive: { name, size, ...(parts ? { parts } : {}) } } };
    write = games.put(record, record.id);
  }
  await request(write);
  return record;
}

function importedFilePrefix(id: string): string {
  assertGameId(id);
  return `${IMPORTED_FILES_NAMESPACE}\u0000${id}/`;
}

function looksLikeRenpyDirectory(files: readonly ImportedFile[]): boolean {
  const paths = new Set(files.map(({ path }) => path));
  const rootNames = new Set(files.map(({ path }) => path.split('/', 1)[0]!));
  const webExport = paths.has('index.html') && paths.has('game.zip') &&
    ['renpy-pre.js', 'renpy.js', 'renpy.wasm'].some((path) => paths.has(path));
  const desktopExport = [...rootNames].some((path) => /\.(?:exe|sh|app)$/i.test(path)) &&
    files.some(({ path }) => path.startsWith('game/')) &&
    files.some(({ path }) => path.startsWith('renpy/'));
  return webExport || desktopExport;
}

async function hasFiles(directory: GameSource): Promise<boolean> {
  const pending = [''];
  while (pending.length > 0) {
    const path = pending.pop()!;
    for (const entry of await directory.list(path)) {
      if (!entry.endsWith('/')) return true;
      if (childDirectory(entry)) pending.push(joinPath(path, entry));
    }
  }
  return false;
}

async function blobToBytes(blob: Blob): Promise<Uint8Array> {
  return new Uint8Array(await blob.arrayBuffer());
}

/** Permission mode accepted by the File System Access API. */
export type FsPermissionMode = 'read' | 'readwrite';

async function hasPermission(handle: FileSystemHandle, mode: FsPermissionMode = 'read'): Promise<boolean> {
  const permissions = handle as FileSystemHandle & FileSystemHandlePermission;
  try {
    return !permissions.queryPermission || (await permissions.queryPermission({ mode })) === 'granted';
  } catch {
    return false;
  }
}

/** Call from a user gesture to request permission on a previously picked handle. */
export async function ensurePermission(handle: FileSystemHandle, mode: FsPermissionMode = 'read'): Promise<boolean> {
  const permissions = handle as FileSystemHandle & FileSystemHandlePermission;
  if (!permissions.requestPermission) return hasPermission(handle, mode);
  try {
    return (await permissions.requestPermission({ mode })) === 'granted';
  } catch {
    return false;
  }
}

export { DefaultProbeContext, openGameSourceArchive };
