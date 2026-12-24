import type { GameSource } from '@online-gal/engine-api';
import { normalisePath } from '@online-gal/vfs';
import { openArchive, openHttpByteSource, type ByteSource } from '@online-gal/vfs/archives';
import type { GameSourceDescriptor } from './types.js';

/** Only a filename may become a game label. Never pass a signed URL to a decoder. */
export function parseArchiveLink(input: string) {
  let parsed: URL;
  try {
    parsed = new URL(input.trim());
  } catch {
    throw new Error('请输入完整的 HTTP 或 HTTPS 文件直链。');
  }
  if (!['http:', 'https:'].includes(parsed.protocol) || parsed.username || parsed.password) {
    throw new Error('仅支持不含用户名和密码的 HTTP 或 HTTPS 直链。');
  }
  if (globalThis.location?.protocol === 'https:' && parsed.protocol === 'http:') {
    throw new Error('当前页面使用 HTTPS，请提供 HTTPS 直链。');
  }
  parsed.hash = '';
  let leaf = parsed.pathname.split('/').pop() ?? '';
  try { leaf = decodeURIComponent(leaf); } catch { leaf = ''; }
  const filename = /^[^\\/:?#\x00-\x1f]{1,180}\.(?:zip|7z|rar)$/i.test(leaf) ? leaf : undefined;
  const name = filename?.slice(0, filename.lastIndexOf('.')).trim() || parsed.hostname;
  return { url: parsed.href, name, filename };
}

function explain(error: unknown): never {
  const message = error instanceof Error ? error.message : '';
  if (message.includes('version changed')) throw new Error('远程压缩包已变化，请重新添加该直链。');
  if (message.includes('range rejected (200)')) throw new Error('服务器未支持分段读取（HTTP 206），已停止下载。请检查是否为文件直链。');
  if (/range rejected \((401|403|404|410)\)/.test(message)) throw new Error('文件不可访问，请检查直链是否过期或需要登录。');
  if (message.includes('range rejected')) throw new Error('分段响应无效：请确认返回 HTTP 206，并通过 CORS 暴露 Content-Range。');
  throw new Error('直链读取失败，请检查网络、链接有效期及服务器跨域设置（CORS）。');
}

export async function openArchiveLink(saved: GameSourceDescriptor['remoteArchive'], signal?: AbortSignal) {
  const { url, filename } = parseArchiveLink(saved?.url ?? '');
  const lifetime = new AbortController();
  const scope = (other?: AbortSignal) => AbortSignal.any([
    lifetime.signal, ...(signal ? [signal] : []), ...(other ? [other] : []), AbortSignal.timeout(30_000),
  ]);
  const input = await openHttpByteSource(url, { anonymous: true, signal: scope() }).catch(error => {
    signal?.throwIfAborted();
    return explain(error);
  });
  const size = await input.size();
  if (saved?.size !== undefined && (size !== saved.size || saved.validator !== input.validator)) {
    throw new Error('远程压缩包已变化，请重新添加该直链。');
  }
  const bytes: ByteSource = {
    size: input.size,
    async readRange(start, count, owner) {
      try {
        return await input.readRange(start, count, scope(owner));
      } catch (error) {
        signal?.throwIfAborted();
        owner?.throwIfAborted();
        lifetime.signal.throwIfAborted();
        return explain(error);
      }
    },
  };
  const reader = await openArchive(filename ?? 'archive', bytes, { signal, standaloneOnly: true });
  const key = filename?.toLowerCase().endsWith('.' + reader.format) ? filename : 'archive.' + reader.format;
  const isFile = (path: string) => normalisePath(path) === key;
  const range = { size, readRange: bytes.readRange };
  // Keep the original file addressable for native mounts, without a whole-package fallback.
  const file: GameSource = {
    name: key,
    capabilities: { list: true, randomAccess: true, writable: false },
    async list(dir = '') { return normalisePath(dir) ? [] : [key]; },
    async exists(path) { return isFile(path); },
    async isDirectory(path) { return !normalisePath(path); },
    async size(path) { return isFile(path) ? size : -1; },
    supportsBoundedRangeRead: isFile,
    async openRange(path, owner) {
      owner?.throwIfAborted();
      if (!isFile(path)) throw new Error('no such remote archive');
      return range;
    },
    async readRange(path, start, count, owner) {
      if (!isFile(path)) throw new Error('no such remote archive');
      return bytes.readRange(start, count, owner);
    },
    async readFile() { throw new Error('远程压缩包仅支持按范围读取原包。'); },
    async close() { lifetime.abort(); },
  };
  return { reader, file, remoteArchive: { url, size, ...(input.validator ? { validator: input.validator } : {}) } };
}
