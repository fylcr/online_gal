import type { GameSource } from '@online-gal/engine-api';
import { normalisePath } from '@online-gal/vfs';
import { openArchive, openHttpByteSource, openVolumeArchive, orderArchiveVolumes, type ByteSource } from '@online-gal/vfs/archives';
import type { GameSourceDescriptor } from './types.js';

/** Only a filename may become a game label. Never pass a signed URL to a decoder. */
export function parseArchiveLink(input: string) {
  if (/[\r\n]/.test(input.trim())) throw new Error('每行请填写一个 HTTP 或 HTTPS 直链。');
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
  const filename = /^[^\\/:?#\x00-\x1f]{1,180}\.(?:(?:zip|7z|rar)(?:\.\d{3})?|z\d{2,3}|r\d{2})$/i.test(leaf) ? leaf : undefined;
  const name = filename?.slice(0, filename.lastIndexOf('.')).trim() || parsed.hostname;
  return { url: parsed.href, name, filename };
}

/** Validate and order every URL before making even the first HTTP request. */
export function parseArchiveLinks(input: string | readonly string[]) {
  const lines = typeof input === 'string' ? input.split(/\r?\n/).map(line => line.trim()).filter(Boolean) : input;
  if (!lines.length || lines.length > 256) throw new Error('请提供 1 至 256 个文件直链，每行一个。');
  const links = lines.map(parseArchiveLink);
  if (links.length === 1) return { name: links[0]!.name, links };
  const volumes = links.map(link => {
    if (!link.filename) throw new Error('分卷直链的路径须包含原始分卷文件名。');
    return { name: link.filename, link };
  });
  const ordered = orderArchiveVolumes(volumes);
  return { name: ordered.name.replace(/\.[^.]+$/, ''), links: ordered.parts.map(part => part.link) };
}

/** Distinguish failed remote reads from invalid input, passwords and decoder errors. */
export class ArchiveConnectionError extends Error {}

function explain(error: unknown): never {
  const message = error instanceof Error ? error.message : '';
  if (message.includes('version changed')) throw new Error('远程压缩包已变化，请重新添加该直链。');
  if (message.includes('range rejected (200)')) throw new ArchiveConnectionError('分段请求重试后仍返回 HTTP 200 而非 206，已停止下载。请检查直链或稍后重试。');
  if (/range rejected \((401|403|404|410)\)/.test(message)) throw new ArchiveConnectionError('文件不可访问，请检查直链是否过期或需要登录。');
  if (message.includes('range rejected')) throw new ArchiveConnectionError('无法验证分段响应。请确认服务器返回 HTTP 206，并通过 CORS 暴露 Content-Range，或允许 HEAD 查询文件大小。');
  throw new ArchiveConnectionError('直链读取失败，请检查网络、链接有效期及服务器跨域设置（CORS）。');
}

export async function openArchiveLink(saved: GameSourceDescriptor['remoteArchive'], signal?: AbortSignal, password?: string) {
  const { links } = parseArchiveLinks(saved?.urls ?? saved?.url ?? '');
  const lifetime = new AbortController();
  const scope = (other?: AbortSignal) => AbortSignal.any([
    lifetime.signal, ...(signal ? [signal] : []), ...(other ? [other] : []), AbortSignal.timeout(30_000),
  ]);
  const multi = links.length > 1;
  async function connect({ url, filename }: typeof links[number], index: number) {
    const input = await openHttpByteSource(url, { anonymous: true, signal: scope() }).catch(error => {
      signal?.throwIfAborted();
      return explain(error);
    });
    const size = await input.size();
    const expected = multi ? saved?.sizes?.[index] : saved?.size;
    const validator = multi ? saved?.validators?.[index] : saved?.validator;
    if (saved?.size !== undefined && (size !== expected || validator !== input.validator)) {
      throw new Error('远程压缩包已变化，请重新添加该直链。');
    }
    const source: ByteSource = {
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
    return { url, name: filename ?? 'archive', size, validator: input.validator, source };
  }
  try {
    const parts: Awaited<ReturnType<typeof connect>>[] = [];
    // Keep parallel network probes bounded, including when there are hundreds of parts.
    for (let i = 0; i < links.length; i += 4) {
      parts.push(...await Promise.all(links.slice(i, i + 4).map((link, n) => connect(link, i + n))));
    }
    const size = parts.reduce((sum, part) => sum + part.size, 0);
    if (!Number.isSafeInteger(size) || (saved?.size !== undefined && saved.size !== size)) {
      throw new Error('远程压缩包大小无效或已变化，请重新添加该直链。');
    }
    const first = parts[0]!;
    const options = { password, signal, standaloneOnly: true };
    const reader = multi
      ? await openVolumeArchive(parts, options)
      : await openArchive(first.name, first.source, options);
    // Keep original files addressable for native mounts. Never expose a signed URL as a path.
    const key = first.name.toLowerCase().endsWith('.' + reader.format) ? first.name : 'archive.' + reader.format;
    const files = new Map(parts.map(part => [multi ? part.name : key, part]));
    const lookup = (path: string) => files.get(normalisePath(path));
    const isFile = (path: string) => !!lookup(path);
    const file: GameSource = {
      name: reader.name,
      capabilities: { list: true, randomAccess: true, writable: false },
      async list(dir = '') { return normalisePath(dir) ? [] : [...files.keys()]; },
      async exists(path) { return isFile(path); },
      async isDirectory(path) { return !normalisePath(path); },
      async size(path) { return lookup(path)?.size ?? -1; },
      supportsBoundedRangeRead: isFile,
      async openRange(path, owner) {
        owner?.throwIfAborted();
        const part = lookup(path);
        if (!part) throw new Error('no such remote archive');
        return { size: part.size, readRange: part.source.readRange };
      },
      async readRange(path, start, count, owner) {
        const part = lookup(path);
        if (!part) throw new Error('no such remote archive');
        return part.source.readRange(start, count, owner);
      },
      async readFile() { throw new Error('远程压缩包仅支持按范围读取原包。'); },
      async close() { lifetime.abort(); },
    };
    const remoteArchive = multi
      ? { url: first.url, size, urls: parts.map(p => p.url), sizes: parts.map(p => p.size), validators: parts.map(p => p.validator) }
      : { url: first.url, size, ...(first.validator ? { validator: first.validator } : {}) };
    return { reader, file, remoteArchive };
  } catch (error) {
    lifetime.abort();
    throw error;
  }
}
