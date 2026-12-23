import type { GameSource } from '@online-gal/engine-api';

// Class A, packaged with the desktop adapter. The parent never interprets bytecode.
export const cachePatch = 'renpy-desktop-bytecode-v1';
export const cacheVersion = '8.6.2';
export const cachePath = 'game/cache/bytecode-312.rpyb';
const limit = 32 * 1024 * 1024;
const store = 'bytecode';

function openCache(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open('online-gal-renpy-cache', 1);
    request.onupgradeneeded = () => request.result.createObjectStore(store);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
    request.onblocked = () => {
      request.onsuccess = () => request.result.close();
      reject(new Error('RenPy cache blocked'));
    };
  });
}

// Replace the previous revision in-place. Never enumerate other games' data.
async function cachedBody(gameId: string, identity: string, body?: ArrayBuffer): Promise<Blob | undefined> {
  let db: IDBDatabase | undefined;
  try {
    db = await openCache();
    const tx = db.transaction(store, body ? 'readwrite' : 'readonly');
    const entries = tx.objectStore(store);
    return await new Promise<Blob | undefined>((resolve, reject) => {
      const request = body ? entries.put({ identity, body: new Blob([body]) }, gameId) : entries.get(gameId);
      tx.oncomplete = () => {
        const value = request.result;
        resolve(!body && value?.identity === identity && value.body instanceof Blob ? value.body : undefined);
      };
      tx.onabort = () => reject(tx.error);
    });
  } catch { return undefined; }
  finally { db?.close(); }
}

async function identityFor(files: Map<string, Blob>, bundled?: Blob): Promise<string> {
  // File metadata, not archive contents: opening a game must not scan multi-GB RPAs.
  // Decline persistence for unusually large trees; a bundled cache still remains usable.
  if (files.size > 10_000) throw new Error('RenPy cache identity limit exceeded');
  const inputs = [...files];
  if (bundled) inputs.push([cachePath, bundled]);
  const metadata = inputs.map(([path, file]) =>
    JSON.stringify([path, file.size, typeof File !== 'undefined' && file instanceof File ? file.lastModified : null])).sort();
  const key = JSON.stringify([cachePatch, cacheVersion, metadata]);
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(key));
  return [...new Uint8Array(digest)].map(byte => byte.toString(16).padStart(2, '0')).join('');
}

export async function prepareBytecode(source: GameSource, files: Map<string, Blob>, gameId?: string) {
  let bundled: Blob | undefined;
  try { bundled = await source.getBlob?.(cachePath); } catch { /* Optional input. */ }
  let cacheId = '';
  if (gameId) {
    try { cacheId = await identityFor(files, bundled); } catch { /* No persistent identity. */ }
  }
  // A previously regenerated cache may contain repairs to an outdated bundled cache.
  const generated = gameId && cacheId ? await cachedBody(gameId, cacheId) : undefined;
  for (const file of [generated, bundled]) {
    if (!file || !file.size || file.size > limit) continue;
    try { return { cacheId, bytecode: await file.arrayBuffer() }; } catch { /* Try the next source. */ }
  }
  return { cacheId, bytecode: undefined };
}

export function validBytecode(path: unknown, body: unknown): body is ArrayBuffer {
  return path === cachePath && body instanceof ArrayBuffer && body.byteLength > 0 && body.byteLength <= limit;
}

export async function writeCachedFile(gameId: string, identity: string, path: string, body: ArrayBuffer): Promise<void> {
  if (gameId && identity && validBytecode(path, body)) await cachedBody(gameId, identity, body);
}

// Install after seeding MEMFS. Only a completed write to the compiled cache is exported.
export const mountBytecodeSource = String.raw`
function mountBytecode(fs, cacheId, bytecode) {
  const path = '/${cachePath}';
  fs.mkdirTree('/game/cache');
  if (bytecode) fs.writeFile(path, new Uint8Array(bytecode));
  if (!cacheId) return;
  const close = fs.close;
  fs.close = function(stream) {
    const result = close.call(this, stream);
    try {
      if (stream.isWrite && stream.path === path && stream.node.usedBytes > 0 && stream.node.usedBytes <= ${limit}) {
        const body = fs.readFile(path).buffer;
        parent.postMessage({ channel, kind: 'cache-write', cacheId, path: '${cachePath}', body }, '*', [body]);
      }
    } catch { /* Optional persistence must never interrupt file I/O. */ }
    return result;
  };
}
`;
