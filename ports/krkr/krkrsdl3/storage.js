// Loaded by the KRKRSDL3 shell before Emscripten starts.
function createKrkrStorage(params, browser = window) {
  const frame = browser.frameElement;
  const host = frame?.__onlineGalVfsSource ?? browser.__onlineGalVfsSource;
  const gameSource = frame?.__onlineGalKrkrGameSource;
  const archive = params.get('xp3');
  const zip = params.get('game');
  const zipRoot = '/onlinegal-game';
  const statCache = new Map();
  const pages = new Map();
  const pageBytes = 512 * 1024;
  const maxPages = 32;
  // One 8 MiB batch can feed all 16 ZIP range workers. The reader may use fewer.
  const maxBatchPages = 16;
  const stats = { reads: 0, bytes: 0 };

  function sourceKey(path) {
    if (archive) {
      if (path === './data.xp3') return archive;
      // A hosted XP3 is an entry point, not the game's entire filesystem.
      // Keep companion packs and loose scripts inside its VFS directory. Never
      // turn an engine probe into a URL relative to a standalone HTTP mount.
      if (!host || !gameSource || !path.startsWith('./')) return null;
      const relative = path.slice(2);
      if (/[\\:%?#\0]/.test(relative) ||
          relative.split('/').some(part => !part || part === '.' || part === '..')) return null;
      return archive.slice(0, archive.lastIndexOf('/') + 1) + relative;
    }
    if (zip && gameSource) return null;
    return path;
  }

  function httpUrl(key) {
    return new URL(key, browser.location.href).href;
  }

  function sizeOf(key) {
    if (statCache.has(key)) return statCache.get(key);
    const pending = (async () => {
      // Hosted keys are virtual. Never send a VFS miss to the HTTP server.
      if (host) return (await host.stat?.(key))?.size ?? -1;
      const response = await browser.fetch(httpUrl(key), { method: 'HEAD' });
      const length = response.headers.get('Content-Length');
      if (!response.ok || length === null) return -1;
      const size = Number(length);
      return Number.isSafeInteger(size) && size >= 0 ? size : -1;
    })();
    statCache.set(key, pending);
    pending.catch(() => statCache.delete(key));
    return pending;
  }

  async function fetchRange(key, offset, length, size) {
    let bytes;
    if (host) {
      bytes = await host.readRange(key, offset, length);
    } else {
      const end = offset + length - 1;
      const response = await browser.fetch(httpUrl(key), {
        headers: { Range: `bytes=${offset}-${end}` },
      });
      if (response.status !== 206 ||
          response.headers.get('Content-Range') !== `bytes ${offset}-${end}/${size}`) {
        await response.body?.cancel();
        throw new Error('XP3 server did not return the requested HTTP byte range');
      }
      bytes = new Uint8Array(await response.arrayBuffer());
    }
    if (bytes.byteLength !== length) throw new Error('Incomplete KRKR byte range');
    stats.reads++;
    stats.bytes += bytes.byteLength;
    return bytes;
  }

  function readPages(key, start, size, end) {
    const id = JSON.stringify([key, start]);
    let pending = pages.get(id);
    pages.delete(id);
    if (!pending) {
      // Batch only full pages already requested by the engine. Stream bulk
      // reads straight into WASM instead of evicting hot index/script pages.
      if (host) {
        let next = start + pageBytes;
        const limit = Math.min(end, start + maxBatchPages * pageBytes);
        while (next + pageBytes <= limit && !pages.has(JSON.stringify([key, next]))) next += pageBytes;
        if (next > start + pageBytes) return fetchRange(key, start, next - start, size);
      }
      pending = fetchRange(key, start, Math.min(pageBytes, size - start), size);
      pending.catch(() => { if (pages.get(id) === pending) pages.delete(id); });
    }
    pages.set(id, pending);
    if (pages.size > maxPages) pages.delete(pages.keys().next().value);
    return pending;
  }

  async function request(module, path, offset, length, pointer) {
    try {
      const key = sourceKey(path);
      if (key === null) return -1;
      const size = await sizeOf(key);
      if (!Number.isSafeInteger(size) || size < 0) return -1;
      if (length === -1) return size;
      if (!Number.isSafeInteger(offset) || offset < 0 || length < 0) return -1;
      const total = Math.max(0, Math.min(length, size - offset));
      let copied = 0;
      while (copied < total) {
        const at = offset + copied;
        const start = Math.floor(at / pageBytes) * pageBytes;
        const page = await readPages(key, start, size, offset + total);
        const part = page.subarray(at - start, at - start + total - copied);
        module.HEAPU8.set(part, pointer + copied);
        copied += part.byteLength;
      }
      return copied;
    } catch (error) {
      console.error('[krkrsdl3] File read failed', path, error);
      return -1;
    }
  }

  // The VFS already expands imported ZIPs. Create their directory tree in MEMFS
  // for the TJS directory walker and materialize loose files only in ZIP mode.
  async function mountZip(fs, parent = '') {
    const dir = parent ? `${zipRoot}/${parent}` : zipRoot;
    fs.mkdirTree(dir);
    for (const name of await gameSource.list(parent)) {
      const entry = name.replace(/\/$/, '');
      if (!entry || entry === '.' || entry === '..' || /[\\/\0]/.test(entry)) continue;
      const key = parent ? `${parent}/${entry}` : entry;
      if (!parent && (key === zip || entry.toLowerCase() === 'savedata')) continue;
      if (name.endsWith('/')) {
        await mountZip(fs, key);
        continue;
      }
      fs.writeFile(`${dir}/${entry}`, await gameSource.readFile(key));
    }
  }

  const project = archive ? '/data.xp3' : zip && gameSource ? zipRoot : null;
  return {
    project,
    request,
    stats,
    async prepare(fs) {
      if (project === zipRoot) await mountZip(fs);
    },
  };
}
