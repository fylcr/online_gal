/**
 * The single client-side composition root.
 *
 * Everything that touches IndexedDB, the runtime registry or a running session
 * goes through here, so Svelte components stay presentation-only. Engine
 * discovery is entirely browser-side, which is why the platform is built once
 * per page load rather than per component.
 */
import { Platform, checkBrowserSupport, type BrowserSupport } from '@online-gal/core';
import { DEFAULT_SETTINGS, ArchivePermissionError, DirectoryPermissionError, launchSession, unsupportedReason, type Session } from '@online-gal/core';
import type { AppSettings, GameRecord, SaveSlotRecord } from '@online-gal/core';
import { configureKirikiriWasm } from '@online-gal/engine-core-kirikiroid2-web';
import { configureArtemisB294, configureArtemisCompat } from '@online-gal/engine-core-artemis-compat';
import { configureEthornell, validateEthornellPatch, type EthornellPatch } from '@online-gal/engine-core-ethornell-web';
import { configureCatSystem2 } from '@online-gal/engine-core-catsystem2-web';
import { beginEngineDiagnostics, recordManagerReady } from './diagnostics';

export type { AppSettings, GameRecord, SaveSlotRecord, BrowserSupport, Session };
export { ArchivePermissionError, DirectoryPermissionError };

/**
 * Where this deployment serves the KiriKiri WebAssembly build.
 *
 * `astro.config.mjs` mounts the reference build's `out/web/release/` at this path in
 * development and preview, with the same COOP/COEP headers the app itself uses, so the
 * framed page is cross-origin isolated and same-origin with the seam that feeds it bytes.
 *
 * The engine is only *published* in development: a production `astro build` emits
 * `public/` alone and does not carry those artifacts yet, and publishing a URL that is
 * not really served would make the provider claim KiriKiri games it cannot start —
 * turning games the interpreter can run into failures. Until the artifacts are packaged
 * into the build, production keeps the engine withdrawn and the interpreter handles them.
 */
const KIRIKIRI_PAGE_URL = '/krkr2-web/index.html';

/**
 * Where this deployment serves the Artemis compat engine: three static files under one mount.
 *
 * `__ARTEMIS_ASSETS_AVAILABLE__` is a compile-time boolean decided once in `astro.config.mjs`.
 * `true` means a candidate directory passed the static gate (the five files are present and match
 * the sha256 manifest beside them). That is not a released body and not a claim that the manifest
 * names any particular built commit. `false` means the engine is withdrawn: the deployment has no
 * engine, and the provider must report Artemis as unavailable rather than publishing URLs that
 * 404 into a hang.
 *
 * The glue and the binary come from the mount directory; the RPC worker is named explicitly, so the
 * three URLs are distinct by construction. They are plain paths on this origin — no `new URL`, no
 * bundler blob, nothing that moves the bytes into the bundle or out of version control.
 */
declare const __ARTEMIS_ASSETS_AVAILABLE__: boolean;
declare const __ARTEMIS_B294_AVAILABLE__: boolean;

const ARTEMIS_COMPAT_BASE = '/engines/artemis-compat/';

const b294 = import.meta.env.DEV && typeof __ARTEMIS_B294_AVAILABLE__ !== 'undefined' && __ARTEMIS_B294_AVAILABLE__;
if (b294) {
  configureArtemisB294(true);
} else if (__ARTEMIS_ASSETS_AVAILABLE__) {
  configureArtemisCompat({
    engineBase: ARTEMIS_COMPAT_BASE,
    workerUrl: `${ARTEMIS_COMPAT_BASE}compat-worker.js`,
  });
}

declare const __ALPHA_ENGINE_IDS__: readonly string[] | null;
const alphaEngines = __ALPHA_ENGINE_IDS__;
const engineMount = (id: string) => '/engines/' + id + '/';
if (alphaEngines?.includes('krkr2-wasm')) {
  configureKirikiriWasm({ pageUrl: engineMount('krkr2-wasm') + 'index.html' });
} else if (import.meta.env.DEV) {
  configureKirikiriWasm({ pageUrl: KIRIKIRI_PAGE_URL });
}

if (alphaEngines?.includes('ethornell')) {
  configureEthornell('/engines/ethornell/pre-release/');
}

if (alphaEngines?.includes('catsystem2')) {
  configureCatSystem2('/engines/catsystem2/v0.11.0/');
}

let platform: Platform | null = null;

/** The shared platform instance, created on first use. */
export function getPlatform(): Platform {
  if (!platform) {
    platform = new Platform();
    recordManagerReady();
  }
  return platform;
}

/** Feature-detects the APIs the runtimes depend on. */
export function browserSupport(): BrowserSupport {
  return checkBrowserSupport();
}

export const defaultSettings = DEFAULT_SETTINGS;

/** null means this browser needs the directory-input fallback. */
export function pickGameDirectory(): Promise<FileSystemDirectoryHandle> | null {
  const picker = window as Window & {
    showDirectoryPicker?: (options: { mode: 'read' }) => Promise<FileSystemDirectoryHandle>;
  };
  return picker.showDirectoryPicker?.({ mode: 'read' }) ?? null;
}

/** Invoke from the click handler. A plain file input must never imply a persistent copy. */
export async function pickGameArchive(fallback: HTMLInputElement): Promise<FileSystemFileHandle | FileSystemFileHandle[] | null> {
  const picker = window as Window & {
    showOpenFilePicker?: (options: {
      multiple: boolean;
      types?: { description: string; accept: Record<string, string[]> }[];
    }) => Promise<FileSystemFileHandle[]>;
  };
  if (picker.showOpenFilePicker) {
    try {
      // Volume suffixes (e.g. .001 or .r00) must not be filtered out.
      const files = await picker.showOpenFilePicker(fallback.multiple ? { multiple: true } : {
        multiple: false,
        types: [{ description: '游戏压缩包', accept: { 'application/octet-stream': ['.zip', '.7z', '.rar'] } }],
      });
      if (!files[0]) return null;
      return fallback.multiple ? files : files[0];
    } catch (error) {
      // A sandboxed browser can expose the API but forbid picker handles.
      if (!(error instanceof DOMException && error.name === 'SecurityError')) throw error;
    }
  }
  fallback.click();
  return null;
}

/** A linked volume set is only usable when every handle survived persistence. */
export function hasArchiveHandles(game: GameRecord): boolean {
  const archive = game.source.archive;
  return !!archive && (archive.parts ?? [archive]).every(part => !!part.handle);
}

/** Decoder errors may be wrapped by the runtime during startup. */
export function isArchivePasswordError(error: unknown): boolean {
  const seen = new Set<unknown>();
  while (error && !seen.has(error)) {
    if (/密码|口令|passphrase|password/i.test(String(error))) return true;
    seen.add(error);
    error = error instanceof Error ? error.cause : undefined;
  }
  return false;
}

export function isEthornell(record: GameRecord): boolean {
  return (record.config.forcedRuntimeId ?? record.detection.runtimeId) === 'ethornell';
}

export function ethornellPatch(record: GameRecord): EthornellPatch | undefined {
  return record.config.options?.['ethornell.patch'] as EthornellPatch | undefined;
}

export async function saveEthornellPatch(id: string, patch: EthornellPatch): Promise<void> {
  const { files, gbk, crossArchive = [] } = patch;
  if (files.length) await validateEthornellPatch(files);
  const { library } = getPlatform();
  const current = await library.get(id);
  if (!current || !isEthornell(current)) throw new Error('游戏已移除或引擎已更换，请刷新游戏库。');
  // Use the fresh record, not a Svelte proxy. IndexedDB stores Files directly
  // with this game, so clearing the option or deleting the record removes them.
  const options = { ...current.config.options };
  if (files.length) {
    options['ethornell.patch'] = { files: [...files], gbk, crossArchive: [...crossArchive] } satisfies EthornellPatch;
  } else {
    delete options['ethornell.patch'];
  }
  if (!await library.patch(id, { config: { ...current.config, options } })) {
    throw new Error('游戏已从游戏库移除。');
  }
}

export function playBlockReason(record: Pick<GameRecord, 'config' | 'detection'>): string | null {
  const runtimeId = record.config.forcedRuntimeId ?? record.detection.runtimeId;
  if (!runtimeId) return '未识别';
  if (runtimeId === 'renpy' && record.detection.runtimeId === 'renpy' && record.detection.availability === 'unavailable') {
    return '此 Ren’Py 目录不支持浏览器运行';
  }
  if (runtimeId === 'renpy' && !alphaEngines?.includes('renpy') &&
      record.detection.evidence.some(item => item.path === 'renpy/')) {
    return '桌面版 Ren’Py 游戏需要 Alpha 版内置的 Web 引擎';
  }
  const provider = getPlatform().registry.get(runtimeId);
  if (!provider || provider.availability === 'unavailable' ||
      (!record.config.forcedRuntimeId && record.detection.availability === 'unavailable' && !(b294 && runtimeId === 'artemis'))) {
    return alphaEngines && !alphaEngines.includes(runtimeId) ? '此引擎未包含在 Alpha 中' : '本测试版不支持';
  }
  return unsupportedReason(runtimeId);
}

export async function startGame(record: GameRecord, canvas: HTMLCanvasElement, password?: string): Promise<Session> {
  const runtimeId = record.config.forcedRuntimeId ?? record.detection.runtimeId;
  if (alphaEngines && runtimeId && !alphaEngines.includes(runtimeId)) throw new Error('此引擎未包含在 Alpha 中');
  const platform = getPlatform();
  const [source, settings] = await Promise.all([
    platform.library.openSource(record, password),
    platform.loadSettings(),
  ]);
  return launchSession({
    registry: platform.registry, record, canvas, source, settings, store: platform.saves.fileStore(record.id),
    runtimeSetup(id) {
      if (id === 'renpy' && alphaEngines?.includes(id)) {
        return { engineBase: new URL(engineMount(id), location.origin).href };
      }
      if (id !== 'onscripter-wasm' && id !== 'krkr2-wasm') return {};
      return {
        diagnostics: beginEngineDiagnostics(id),
        ...(id === 'onscripter-wasm' ? {
          workerUrl: '/ons-host/ons-worker.js',
          ...(alphaEngines?.includes(id) ? { engineBase: new URL(engineMount(id), location.origin).href } : {}),
        } : {}),
      };
    },
  });
}

/** Formats milliseconds as a compact play-time string. */
export function formatPlayTime(milliseconds: number): string {
  if (!Number.isFinite(milliseconds) || milliseconds <= 0) return '—';
  const totalMinutes = Math.floor(milliseconds / 60_000);
  if (totalMinutes < 60) return `${totalMinutes} 分钟`;
  const hours = Math.floor(totalMinutes / 60);
  return `${hours} 小时 ${totalMinutes % 60} 分`;
}

/** Formats a save timestamp. */
export function formatDate(timestamp: number): string {
  return new Date(timestamp).toLocaleString('zh-CN', {
    month: '2-digit',
    day: '2-digit',
    hour: '2-digit',
    minute: '2-digit',
  });
}

export function relativeTime(timestamp: number | null): string {
  if (!timestamp) return '从未运行';
  const delta = Date.now() - timestamp;
  if (delta < 60_000) return '刚刚';
  if (delta < 3_600_000) return `${Math.floor(delta / 60_000)} 分钟前`;
  if (delta < 86_400_000) return `${Math.floor(delta / 3_600_000)} 小时前`;
  if (delta < 2_592_000_000) return `${Math.floor(delta / 86_400_000)} 天前`;
  return new Date(timestamp).toLocaleDateString('zh-CN');
}
