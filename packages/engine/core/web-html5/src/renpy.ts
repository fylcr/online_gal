import type { GameSource } from '@online-gal/engine-api';
import { mountBytecodeSource, prepareBytecode } from './renpy-cache.js';

export const renpyAssets = ['renpy-pre.js', 'renpy.js', 'renpy.data', 'renpy.wasm'] as const;
export const renpyChannel = 'online-gal:renpy';

/** Desktop distributions rename renpy.py to match their platform launcher. */
export function renpyLauncher(entries: readonly string[]): string | undefined {
  const scripts = entries.filter((name) => /\.py$/i.test(name));
  return scripts.find((name) => name === 'renpy.py') ?? scripts.find((name) => {
    const stem = name.slice(0, -3);
    return ['.exe', '.sh', '.app/'].some((suffix) => entries.includes(stem + suffix));
  });
}

async function blobAt(source: GameSource, path: string): Promise<Blob> {
  const blob = await source.getBlob?.(path);
  if (!blob) throw new Error(`Ren'Py requires direct file access: ${path}`);
  return blob;
}

// Take references, never read the payload. Ignore native libraries, saves and platform caches.
async function collect(source: GameSource, roots: string[]): Promise<Map<string, Blob>> {
  const paths: string[] = [];
  const pending = [...roots];
  while (pending.length) {
    const dir = pending.pop()!;
    for (const entry of await source.list(dir)) {
      const name = entry.replace(/\/$/, '');
      if (!name || name === '.' || name === '..' || /[\\/\0]/.test(name)) throw new Error('Invalid Ren\'Py path');
      const path = dir + '/' + name;
      if (entry.endsWith('/')) {
        if (name !== '__pycache__' && path !== 'game/saves' && path !== 'game/cache') pending.push(path);
      } else if (!/\.(?:dll|so|dylib|exe|pyd|pyc)$/i.test(name)) paths.push(path);
    }
  }
  const result = new Map<string, Blob>();
  // Directory handles can involve an IPC roundtrip per file; bound outstanding operations.
  for (let i = 0; i < paths.length; i += 32) {
    await Promise.all(paths.slice(i, i + 32).map(async path => result.set(path, await blobAt(source, path))));
  }
  return result;
}

export async function prepareRenpy(source: GameSource, engineBase?: string, gameId?: string) {
  const entries = await source.list('');
  const desktop = !['game.zip', 'index.html', ...renpyAssets].every(name => entries.includes(name));
  const launcher = renpyLauncher(entries);
  if (desktop && (!engineBase || !launcher)) throw new Error("Ren'Py desktop folders require the Alpha Web engine and Python launcher");
  const asset = async (name: string) => {
    if (!desktop) return blobAt(source, name);
    // Only the pinned Alpha engine uses raw DEFLATE transport. Do not inflate
    // user-supplied exports or touch the game's RPA data here.
    const compressed = name === 'renpy.data' || name === 'renpy.wasm';
    const response = await fetch(new URL(compressed ? name + '.deflate' : name, engineBase));
    if (!response.ok || !response.body) throw new Error(`Ren'Py: ${name} (${response.status})`);
    if (!compressed) return response.blob();
    return new Response(response.body.pipeThrough(new DecompressionStream('deflate-raw'))).blob();
  };
  const [index, assets, files] = await Promise.all([
    asset('index.html'),
    Promise.all(renpyAssets.map(async name => [name, await asset(name)] as const)),
    collect(source, desktop ? ['renpy', 'game'] : entries.includes('game/') ? ['game'] : []),
  ]);
  if (desktop) {
    files.set('main.py', await blobAt(source, launcher!));
    // Desktop packages can strip the transparent tile used only by Web rendering.
    const tile = 'renpy/common/_transparent_tile.png';
    if (!files.has(tile)) {
      const png = atob('iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAC0lEQVR4nGNgQAcAABIAAXfx+gAAAAAASUVORK5CYII=');
      files.set(tile, new Blob([Uint8Array.from(png, c => c.charCodeAt(0))]));
    }
  } else files.set('game.zip', await blobAt(source, 'game.zip'));
  if (index.size > 1024 * 1024) throw new Error("Ren'Py template too large");
  // Preserve the official canvas, progress, input and save UI. The iframe owns all Blob URLs:
  // the parent's URLs cannot be loaded by a sandbox with an opaque origin.
  const template = (await index.text()).replace(/<script\b[^>]*>[\s\S]*?<\/script>/gi, '')
    .replace(/<link\b[^>]*>/gi, '').replace(/src=["']web-presplash\.jpg["']/g, '');
  // A local game has no reason to contact a server. Keep fonts, media, the WASM runtime
  // and XHR page reads local, including when a Web export has its own HTML template.
  const policy = "default-src 'none'; script-src 'unsafe-inline' 'unsafe-eval' blob:; " +
    "style-src 'unsafe-inline'; connect-src blob: data:; img-src blob: data:; " +
    "media-src blob: data:; font-src blob: data:; worker-src blob:; base-uri 'none'; form-action 'none'";
  const html = '<!doctype html><meta http-equiv="Content-Security-Policy" content="' + policy + '">' +
    template.replace(/<!doctype html>/i, '') + '<script>' + bootstrap + '</script>';
  const cache = desktop ? await prepareBytecode(source, files, gameId) : { cacheId: '', bytecode: undefined };
  return { html, payload: { channel: renpyChannel, kind: 'start', desktop, ...cache, assets: new Map(assets), files } };
}

// Ren'Py's Python file objects and Emscripten's FS.read are synchronous. A short *local*
// Blob slice is synchronously readable in a Window without a server, worker or shared memory.
// x-user-defined maps bytes 0x80..ff to U+F780..F7FF; truncating to Uint8 recovers them.
export const mountSource = String.raw`
${mountBytecodeSource}
function mountDesktop(fs, files, cacheId, bytecode) {
  const pageSize = 128 * 1024;
  const cache = new Map();
  function page(path, file, start) {
    const key = start + ':' + path;
    let bytes = cache.get(key);
    if (bytes) cache.delete(key);
    else {
      const chunk = file.slice(start, start + pageSize);
      // A leading sentinel prevents automatic BOM detection at arbitrary slice boundaries.
      const url = URL.createObjectURL(new Blob([new Uint8Array([1]), chunk]));
      try {
        const xhr = new XMLHttpRequest();
        xhr.open('GET', url, false);
        xhr.overrideMimeType('text/plain; charset=x-user-defined');
        xhr.send();
        const text = xhr.responseText;
        if (xhr.status !== 200 || text.length !== chunk.size + 1) throw new Error('Short local read: ' + path);
        bytes = new Uint8Array(chunk.size);
        for (let i = 0; i < bytes.length; ++i) bytes[i] = text.charCodeAt(i + 1);
      } finally { URL.revokeObjectURL(url); }
    }
    cache.set(key, bytes);
    if (cache.size > 64) cache.delete(cache.keys().next().value);
    return bytes;
  }
  mountBytecode(fs, cacheId, bytecode);
  for (const [path, file] of files) {
    const absolute = '/' + path;
    fs.mkdirTree(absolute.slice(0, absolute.lastIndexOf('/')) || '/');
    const node = fs.create(absolute, 0o444);
    node.usedBytes = file.size;
    node.stream_ops = {
      llseek: node.stream_ops.llseek,
      read(stream, buffer, offset, length, position) {
        const count = Math.max(0, Math.min(length, file.size - position));
        let copied = 0;
        while (copied < count) {
          const at = position + copied;
          const start = Math.floor(at / pageSize) * pageSize;
          const bytes = page(path, file, start);
          const n = Math.min(count - copied, bytes.length - (at - start));
          buffer.set(bytes.subarray(at - start, at - start + n), offset + copied);
          copied += n;
        }
        return copied;
      }
    };
  }
  // The official Python startup always opens this path, even with pre-mounted files.
  const emptyZip = new Uint8Array(22);
  emptyZip.set([80, 75, 5, 6]);
  fs.writeFile('/game.zip', emptyZip);
}
`;

const bootstrap = String.raw`
(() => {
  const channel = '${renpyChannel}';
  const send = (kind, message) => parent.postMessage({ channel, kind, message }, '*');
  const fail = error => send('error', error?.stack || String(error));
  addEventListener('error', event => fail(event.error || event.message));
  addEventListener('unhandledrejection', event => fail(event.reason));
  ${mountSource}
  async function start(event) {
    if (event.source !== parent || event.data?.channel !== channel || event.data.kind !== 'start') return;
    removeEventListener('message', start);
    const { assets, files, desktop, cacheId, bytecode } = event.data;
    const urls = new Map();
    const nativeFetch = window.fetch.bind(window);
    window.fetch = async (input, init) => {
      try { return await nativeFetch(input, init); }
      catch (error) {
        const target = typeof input === 'string' ? input : input?.url || String(input);
        throw new Error('RenPy iframe fetch failed: ' + target, { cause: error });
      }
    };
    function url(name) {
      if (!urls.has(name)) {
        const file = assets.get(name) || files.get(name);
        if (!file) throw new Error('Missing RenPy file: ' + name);
        const type = name.endsWith('.wasm') ? 'application/wasm' : name.endsWith('.js') ? 'text/javascript' : file.type;
        urls.set(name, URL.createObjectURL(file.slice(0, file.size, type)));
      }
      return urls.get(name);
    }
    const script = name => new Promise((resolve, reject) => {
      const tag = document.createElement('script');
      tag.onload = resolve;
      tag.onerror = () => reject(new Error('Cannot load ' + name));
      tag.src = url(name);
      document.body.append(tag);
    });
    try {
      await script('renpy-pre.js');
      const module = window.Module;
      // The sandbox has an opaque origin, so Emscripten cannot fetch its Blob URL.
      // Supply the already-downloaded binary directly and keep the iframe sandboxed.
      const wasm = assets.get('renpy.wasm');
      if (!wasm) throw new Error('Missing RenPy WASM binary');
      module.wasmBinary = await wasm.arrayBuffer();
      // Ren'Py's generated data loader fetches renpy.data before preRun. Feed the
      // already-fetched Blob through Emscripten's supported package hook instead.
      const engineData = assets.get('renpy.data');
      if (!engineData) throw new Error('Missing RenPy engine data');
      const engineDataBuffer = await engineData.arrayBuffer();
      module.getPreloadedPackage = (name, _size) => {
        if (name === url('renpy.data')) return engineDataBuffer;
        return undefined;
      };
      module.locateFile = name => url(name);
      // IDBFS is unavailable in an opaque sandbox. Keep saves in MEMFS; the upstream
      // import/export controls remain available without granting manager-origin privileges.
      const loadZip = module.preRun?.[1];
      if (!desktop && typeof loadZip !== 'function') throw new Error('Unsupported RenPy Web preloader');
      module.preRun = [() => {
        module.FS.mkdirTree('/home/web_user/.renpy');
        if (desktop) {
          mountDesktop(module.FS, files, cacheId, bytecode);
        }
      }];
      if (!desktop) {
        window.gameZipURL = url('game.zip');
        module.preRun.push(loadZip);
        const open = XMLHttpRequest.prototype.open;
        XMLHttpRequest.prototype.open = function(method, name, ...args) {
          const key = String(name).replace(/^\.\//, '');
          return open.call(this, method, files.has(key) ? url(key) : name, ...args);
        };
      }
      const abort = module.onAbort;
      module.onAbort = reason => { fail(reason || 'RenPy aborted'); abort?.(reason); };
      // Before WebAudio.init, Ren'Py can issue a stop-speech request while resetting state.
      window.renpyAudio = { tts() {} };
      await script('renpy.js');
    } catch (error) { fail(error); }
  }
  addEventListener('message', start);
  send('ready');
})();`;
