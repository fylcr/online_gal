// Sources are immutable for the lifetime of a player. C++ asks for exact slices;
// the MEMFS entries only expose their names to std::filesystem.
(function (global) {
  'use strict';
  const CHUNK = 1024 * 1024, MAX_CHUNKS = 16;
  const MAX_WHOLE = 128 * CHUNK;

  function bounds(size, offset, length) {
    if (!Number.isSafeInteger(offset) || !Number.isSafeInteger(length) ||
        offset < 0 || length < 0 || offset > size - length) {
      throw new RangeError(`读取范围超出文件：${offset}+${length} / ${size}`);
    }
  }

  async function setupServer(url, diag) {
    const chunks = new Map();
    let size, whole, etag;
    async function load(index) {
      if (chunks.has(index)) {
        const hit = chunks.get(index);
        chunks.delete(index);
        chunks.set(index, hit);
        return hit;
      }
      const start = index * CHUNK;
      const end = Math.min(start + CHUNK, size ?? CHUNK) - 1;
      const headers = {Range: `bytes=${start}-${end}`};
      if (etag) headers['If-Match'] = etag;
      const res = await fetch(url, {headers, cache: 'no-store', mode: 'same-origin'});
      const tag = res.headers.get('ETag');
      if (etag && tag && etag !== tag) {
        const error = new Error('读取期间服务器文件发生变化');
        try { await res.body?.cancel(); }
        catch (cause) { error.cause = cause; }
        throw error;
      }
      if (tag && !tag.startsWith('W/')) etag = tag;
      if (res.status === 200 && !start && size === undefined) {
        // Fallback only for explicitly bounded packages; never buffer a multi-GB file.
        const length = Number(res.headers.get('Content-Length'));
        if (!Number.isSafeInteger(length) || length < 11 || length > MAX_WHOLE ||
            (res.headers.get('Content-Encoding') || 'identity') !== 'identity') {
          await res.body?.cancel();
          throw new Error('服务器不支持 Range，整包大小未知、编码不兼容或超过 128 MiB');
        }
        whole = new Uint8Array(await res.arrayBuffer());
        if (whole.byteLength !== length) throw new Error('整包长度不匹配');
        size = length;
        return whole;
      }
      const range = /^bytes (\d+)-(\d+)\/(\d+)$/i.exec(res.headers.get('Content-Range') || '');
      const total = range && Number(range[3]);
      if (res.status !== 206 || !Number.isSafeInteger(total) || total < 11 ||
          (size !== undefined && size !== total) || Number(range[1]) !== start ||
          Number(range[2]) !== Math.min(end, total - 1)) {
        await res.body?.cancel();
        throw new Error(`无效的分段响应：HTTP ${res.status}，期望 ${headers.Range}`);
      }
      const data = new Uint8Array(await res.arrayBuffer());
      if (data.byteLength !== Number(range[2]) - start + 1) throw new Error('分段长度不匹配');
      size = total;
      if (chunks.size >= MAX_CHUNKS) chunks.delete(chunks.keys().next().value);
      chunks.set(index, data);
      return data;
    }
    await load(0);
    return {
      size, source: 'server', range: !whole,
      async read(offset, length) {
        bounds(size, offset, length);
        if (whole) {
          diag.recordRead(length);
          return whole.subarray(offset, offset + length);
        }
        const data = new Uint8Array(length);
        for (let pos = 0; pos < length;) {
          const cursor = offset + pos;
          const chunk = await load(Math.floor(cursor / CHUNK));
          const begin = cursor % CHUNK;
          const take = Math.min(length - pos, chunk.length - begin);
          data.set(chunk.subarray(begin, begin + take), pos);
          pos += take;
        }
        diag.recordRead(length);
        return data;
      }
    };
  }

  async function setupLocal(selected, diag) {
    const files = new Map(), packages = [];
    const paths = Array.from(selected, file => (file.webkitRelativePath || file.name).split('/'));
    const common = paths.every(parts => parts.length > 1 && parts[0] === paths[0][0]);
    for (const [i, parts] of paths.entries()) {
      if (parts.some(part => !part || part === '..' || part === '.' || /[\\\0]/.test(part))) {
        throw new Error('无效的本地路径');
      }
      const file = selected[i];
      const path = '/local/' + parts.slice(common ? 1 : 0).join('/');
      if (files.has(path)) throw new Error('重复的本地路径：' + path);
      const entry = {
        size: file.size, source: 'local',
        async read(offset, length) {
          bounds(file.size, offset, length);
          const data = new Uint8Array(await file.slice(offset, offset + length).arrayBuffer());
          if (data.length !== length) throw new Error('本地文件读取不完整：' + path);
          diag.recordRead(length);
          return data;
        }
      };
      files.set(path, entry);
      // A .pfs must be a valid pack. Do not mount arbitrary .dat/.bin files as
      // overlay roots or send every loose file via the limited argv stack.
      if (/\.pfs$/i.test(path) || /\/artemis\.data$/i.test(path)) packages.push(path);
      else if (/\.(data?|bin|pak|arc)$/i.test(path) && file.size >= 2) {
        const head = await entry.read(0, 2);
        if ((head[0] === 112 && head[1] === 102) || // pf8 / other PF variants
            (head[0] === 77 && head[1] === 90)) {   // MZ wrapper; C++ validates its embedded pack
          packages.push(path);
        }
      }
    }
    return {files, packages: packages.sort()};
  }

  function installPlaceholders(FS, files) {
    for (const path of files.keys()) {
      const parent = path.slice(0, path.lastIndexOf('/'));
      if (parent) FS.mkdirTree(parent);
      if (FS.analyzePath(path).exists) throw new Error('虚拟路径冲突：' + path);
      FS.writeFile(path, new Uint8Array(0));
    }
  }

  global.ArtemisFiles = {setupServer, setupLocal, installPlaceholders};
})(window);
