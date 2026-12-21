import type { InputEvent } from "@online-gal/engine-api";

// Narrow boundary to catsystem2-web v0.11.0. The standalone distribution is
// browser ESM, not an npm dependency. Keep all its import.meta.url bases intact.
export type ReadAt = (
  offset: number,
  length: number,
  signal?: AbortSignal,
) => Promise<Uint8Array>;
interface RangeFile {
  readonly size: number;
  read: ReadAt;
}
export interface GameFiles {
  title: string;
  readonly input: Map<string, RangeFile>;
  identity?: string;
  fingerprint(): Promise<string>;
  open(): Promise<void>;
}
export interface FilesModule {
  RangeFile: new (size: number, readAt: ReadAt) => RangeFile;
  GameFiles: new (files: Map<string, RangeFile>) => GameFiles;
}

export interface PersistedSaveRecord {
  key: string;
  namespace: string;
  slot: string | number;
  date: number;
  [field: string]: unknown;
}

export interface PersistedSaveStore {
  namespace: string;
  records: Map<string | number, PersistedSaveRecord>;
}

export interface Engine {
  readonly game: GameFiles;
  readonly identity: string;
  readonly saves?: PersistedSaveStore;
  readonly nativeStorage?: {
    readonly store: PersistedSaveStore;
    readonly platformStore: PersistedSaveStore;
  };
  initialize(options: { signal: AbortSignal }): Promise<void>;
  beginFrameWait(): object | null;
  frameWaitTime(wait: object): number | null;
  suspendFramePacing(): void;
  step(count: number, wait: object | null, timer: number | null): Promise<void>;
  render(): Promise<void>;
  inputBindings: {
    keyboard(
      event: Extract<InputEvent, { type: "key-up" | "key-down" }>,
      down: boolean,
    ): void;
    wheel(up: boolean): void;
    releaseAll(): void;
  };
  hover(x: number, y: number): void;
  pointerButton(x: number, y: number, button: number, down: boolean): void;
  checkpointLimit: number;
  snapshot(): Promise<unknown>;
  restore(state: unknown, options: { preserveInput: boolean }): Promise<void>;
  cancelHostModal(): void;
  dispose(): Promise<void>;
  onError: (error: unknown) => void;
}

export interface Modules extends FilesModule {
  CatSystem2: new (options: {
    game: GameFiles;
    canvas: HTMLCanvasElement;
    video: HTMLVideoElement;
    audioContext: AudioContext;
    frameSource: { now(): number };
    storageNamespace: string;
    onClosed(): void;
  }) => Engine;
  serializeCheckpoint(state: unknown, limit: number): Promise<Uint8Array>;
  deserializeCheckpoint(bytes: Uint8Array, limit: number): Promise<unknown>;
}

export async function loadModules(base: string): Promise<Modules> {
  const [files, engine, checkpoint] = await Promise.all([
    import(/* @vite-ignore */ `${base}src/files.mjs`),
    import(/* @vite-ignore */ `${base}src/engine.mjs`),
    import(/* @vite-ignore */ `${base}src/checkpoint.mjs`),
  ]);
  return {
    RangeFile: files.RangeFile,
    GameFiles: files.GameFiles,
    CatSystem2: engine.CatSystem2,
    serializeCheckpoint: checkpoint.serializeCheckpoint,
    deserializeCheckpoint: checkpoint.deserializeCheckpoint,
  };
}
