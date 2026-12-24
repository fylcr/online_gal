import type { ProbeEvidence, RuntimeAvailability, RuntimeId } from '@online-gal/engine-api';

/** How a game's files are obtained. */
export type SourceKind = 'directory' | 'archive' | 'remote-archive' | 'files' | 'local';

/**
 * Progress a player has made in a game. Absent on older records; the library
 * card then falls back to the accumulated play time.
 */
export type PlayStatus = 'unplayed' | 'playing' | 'completed';

/**
 * Pointer to where a game's content lives.
 *
 * Directory and archive sources refer to the user's original files. Handles
 * may require re-authorisation. Without a file picker handle, the archive
 * must be selected again on a subsequent page. Legacy files stay in IndexedDB.
 */
export interface GameSourceDescriptor {
  readonly kind: SourceKind;
  /** `FileSystemDirectoryHandle` for `directory` sources. */
  readonly handle?: FileSystemDirectoryHandle;
  /** Never persist the actual File here, even when the browser has no handle API. */
  readonly archive?: {
    readonly name: string;
    /** Sum of the selected source files; `parts` preserves their individual boundaries. */
    readonly size: number;
    readonly handle?: FileSystemFileHandle;
    readonly parts?: readonly {
      readonly name: string;
      readonly size: number;
      readonly handle?: FileSystemFileHandle;
    }[];
  };
  /** Original direct link, never the redirect target or downloaded bytes. */
  readonly remoteArchive?: {
    readonly url: string;
    readonly urls?: readonly string[];
    readonly size?: number;
    readonly sizes?: readonly number[];
    readonly validator?: string;
    readonly validators?: readonly (string | undefined)[];
  };
  /** Set only after the decoder has confirmed archive encryption; the password is never persisted. */
  readonly encrypted?: boolean;
  /** Root-relative directory discovered for this game inside its selected source. */
  readonly gameRoot?: string;
  /** Selected collection name, independent of a discovered child's display name. */
  readonly collectionName?: string;
  /** Number of files, for `files` sources. */
  readonly fileCount?: number;
  /** Developer shortcut: a same-origin path served by the dev server. */
  readonly localPath?: string;
}

/** Detection outcome recorded on the library entry. */
export interface DetectionRecord {
  readonly runtimeId: RuntimeId | null;
  readonly runtimeName: string | null;
  readonly confidence: 'high' | 'medium' | 'low' | 'none';
  readonly score: number;
  readonly availability: RuntimeAvailability;
  readonly evidence: readonly ProbeEvidence[];
  /** Alternative engines that also matched, to offer as an override. */
  readonly alternatives: readonly { runtimeId: RuntimeId; displayName: string; score: number }[];
  readonly detectedAt: number;
}

/** Per-game settings overrides. */
export interface GameConfig {
  /** Force a runtime instead of the detected one. */
  readonly forcedRuntimeId?: RuntimeId;
  readonly surface?: { width: number; height: number };
  /** XP3 decryption key as a decimal string, when the game needs one. */
  readonly xp3Key?: string;
  /** Entry document for embedded web runtimes. */
  readonly entry?: string;
  /** Free-form runtime options surfaced in the settings drawer. */
  readonly options?: Record<string, unknown>;
}

export interface GameRecord {
  readonly id: string;
  readonly name: string;
  /** Title reported by the game itself, when it differs from the folder name. */
  readonly title?: string;
  readonly source: GameSourceDescriptor;
  readonly detection: DetectionRecord;
  readonly config: GameConfig;
  /** Cover art as a data URL. */
  readonly cover?: string;
  readonly addedAt: number;
  readonly lastPlayedAt: number | null;
  /** Accumulated play time in milliseconds. */
  readonly playTimeMs: number;
  /** How far the player has got, when known. */
  readonly playStatus?: PlayStatus;
  /** Developer or publisher shown on the card, when known. */
  readonly developer?: string;
  readonly favorite: boolean;
  readonly tags: readonly string[];
}

/** A save slot stored alongside the library. */
export interface SaveSlotRecord {
  readonly gameId: string;
  readonly slot: number;
  readonly createdAt: number;
  readonly caption: string;
  /** Runtime-specific serialised state. */
  readonly state: unknown;
  /** Small PNG data URL captured at save time. */
  readonly thumbnail?: string;
  /** Total play time when the slot was written. */
  readonly playTimeMs: number;
}

/** Global application settings. */
export interface AppSettings {
  readonly textSpeed: number;
  readonly volumes: { readonly bgm: number; readonly se: number; readonly voice: number };
  readonly mute: boolean;
  readonly showDiagnostics: boolean;
  /** Default surface for runtimes that accept a resize. */
  readonly surface: { readonly width: number; readonly height: number };
  readonly theme: 'dark' | 'light';
}

export const DEFAULT_SETTINGS: AppSettings = {
  textSpeed: 45,
  volumes: { bgm: 0.8, se: 0.9, voice: 1 },
  mute: false,
  showDiagnostics: false,
  surface: { width: 1280, height: 720 },
  theme: 'dark',
};

/** Game IDs are single key components for imported files, save slots, and overlays. */
export function assertGameId(id: string): void {
  if (typeof id !== 'string' || !id || /[^a-z0-9_-]/i.test(id)) {
    throw new Error(`invalid game ID: ${JSON.stringify(id)}`);
  }
}

/** Creates a stable id without depending on `crypto.randomUUID` support. */
export function createId(prefix = 'g'): string {
  if (typeof crypto !== 'undefined' && 'randomUUID' in crypto) {
    return `${prefix}_${crypto.randomUUID()}`;
  }
  return `${prefix}_${Date.now().toString(36)}_${Math.random().toString(36).slice(2, 10)}`;
}

/** Human-readable play time. */
export function formatPlayTime(milliseconds: number): string {
  if (!Number.isFinite(milliseconds) || milliseconds <= 0) return '—';
  const totalMinutes = Math.floor(milliseconds / 60000);
  if (totalMinutes < 60) return `${totalMinutes} 分钟`;
  const hours = Math.floor(totalMinutes / 60);
  const minutes = totalMinutes % 60;
  return `${hours} 小时 ${minutes} 分`;
}

export function relativeTime(timestamp: number | null): string {
  if (!timestamp) return '从未运行';
  const delta = Date.now() - timestamp;
  if (delta < 60_000) return '刚刚';
  if (delta < 3_600_000) return `${Math.floor(delta / 60_000)} 分钟前`;
  if (delta < 86_400_000) return `${Math.floor(delta / 3_600_000)} 小时前`;
  if (delta < 2_592_000_000) return `${Math.floor(delta / 86_400_000)} 天前`;
  return new Date(timestamp).toLocaleDateString();
}
