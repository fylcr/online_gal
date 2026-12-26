import type { GameRecord } from '../platform';

// Match GameLibrary in packages/core/src/library.ts without loading the engine bundle.
const DB_NAME = 'online-gal';
const STORE_GAMES = 'games';

export interface RecentGame {
  id: string;
  name: string;
  cover: string | undefined;
  lastPlayedAt: number;
  config: GameRecord['config'];
  detection: GameRecord['detection'];
}

interface HomeLibrary {
  hasGames: boolean;
  recent: RecentGame[];
}

export async function readHomeLibrary(): Promise<HomeLibrary> {
  const home: HomeLibrary = { hasGames: false, recent: [] };
  if (typeof indexedDB.databases === 'function') {
    const databases = await indexedDB.databases();
    if (!databases.some(({ name }) => name === DB_NAME)) return home;
  }

  return new Promise<HomeLibrary>((resolve, reject) => {
    const open = indexedDB.open(DB_NAME);
    let missing = false;
    open.onupgradeneeded = ({ oldVersion }) => {
      // The database may have been deleted since enumeration, or enumeration may be unavailable.
      open.transaction!.abort();
      missing = oldVersion === 0;
    };
    open.onerror = () => {
      if (missing && open.error?.name === 'AbortError') resolve(home);
      else reject(open.error);
    };
    open.onblocked = () => {
      open.onsuccess = () => open.result.close();
      reject(new Error('opening the game library is blocked'));
    };
    open.onsuccess = () => {
      const db = open.result;
      try {
        const tx = db.transaction(STORE_GAMES, 'readonly');
        // There is no lastPlayedAt index. Keep only played card metadata, never
        // the directory handles, patch files or the full collection of records.
        const request = tx.objectStore(STORE_GAMES).openCursor();
        request.onsuccess = () => {
          const cursor = request.result;
          if (!cursor) return;
          home.hasGames = true;
          const game: GameRecord = cursor.value;
          const { id, cover, lastPlayedAt, detection } = game;
          if (typeof lastPlayedAt === 'number' && lastPlayedAt > 0 && Number.isFinite(new Date(lastPlayedAt).getTime())) {
            const forcedRuntimeId = game.config?.forcedRuntimeId;
            home.recent.push({
              id, name: game.title || game.name, cover, lastPlayedAt, detection,
              config: forcedRuntimeId ? { forcedRuntimeId } : {},
            });
          }
          cursor.continue();
        };
        tx.onabort = () => reject(tx.error ?? new Error('game library query aborted'));
        tx.oncomplete = () => {
          home.recent.sort((a, b) => b.lastPlayedAt - a.lastPlayedAt);
          resolve(home);
        };
      } catch (error) {
        reject(error);
      } finally {
        // close() lets the pending transaction finish without keeping the connection open.
        db.close();
      }
    };
  });
}
