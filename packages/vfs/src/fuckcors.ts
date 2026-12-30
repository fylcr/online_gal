import type { ByteSource } from './archives/byte-source.js';

/** Optional, single-object transport. Its peer is apps/app/public/onlinegal-script.user.js. */
const CHANNEL = 'onlinegal-script:vfs:1';
const CHUNK_BYTES = 1024 * 1024;
const MAX_PENDING_READS = 16;
export const MAX_S3_READ_BYTES = 32 * CHUNK_BYTES;

export interface S3ByteSource extends ByteSource {
  /** Aborts the current request and rejects queued reads. Safe to repeat. */
  close(): void;
}

function start(op: 'detect' | 'open'): MessagePort {
  const { port1, port2 } = new MessageChannel();
  window.postMessage({ channel: CHANNEL, op }, window.location.origin, [port2]);
  return port1;
}

// Each port has at most one outstanding request. A timeout invalidates the
// connection: a late reply must never be interpreted as a different range.
async function reply(port: MessagePort, timeout: number, signal?: AbortSignal): Promise<unknown> {
  signal?.throwIfAborted();
  let timer: ReturnType<typeof setTimeout>;
  let abort: () => void;
  try {
    return await new Promise<unknown>((resolve, reject) => {
      abort = () => reject(signal?.reason);
      signal?.addEventListener('abort', abort, { once: true });
      timer = setTimeout(() => reject(new Error('onlinegal-script 无响应，请检查脚本后重新连接。')), timeout);
      port.onmessageerror = () => reject(new Error('无法接收 onlinegal-script 数据。'));
      port.onmessage = ({ data }) => {
        if (data?.cancelled === true) reject(new DOMException('已取消连接。', 'AbortError'));
        else if (typeof data?.error === 'string') reject(new Error(data.error));
        else resolve(data);
      };
    });
  } finally {
    clearTimeout(timer!);
    signal?.removeEventListener('abort', abort!);
    port.onmessage = port.onmessageerror = null;
  }
}

/** Detection is local: no prompt, network request or object access. */
export async function detectVfsFuckcors(): Promise<boolean> {
  if (typeof window === 'undefined' || window !== window.top) return false;
  const port = start('detect');
  try {
    const result = await reply(port, 1500);
    return typeof result === 'object' && result !== null && 'ready' in result && result.ready === true;
  } catch {
    return false;
  } finally {
    port.close();
  }
}

/** Call from a user gesture. Only the userscript sees the public or presigned GET URL. */
export async function openS3Object(signal?: AbortSignal): Promise<S3ByteSource> {
  signal?.throwIfAborted();
  if (!(await detectVfsFuckcors())) throw new Error('未检测到 onlinegal-script，请安装并刷新页面。');
  signal?.throwIfAborted();
  const port = start('open');
  const lifetime = new AbortController();
  const alive = lifetime.signal;
  function close(): void {
    if (alive.aborted) return;
    lifetime.abort();
    port.postMessage({ op: 'close' });
    port.close();
    window.removeEventListener('pagehide', close);
    signal?.removeEventListener('abort', close);
  }
  window.addEventListener('pagehide', close);
  signal?.addEventListener('abort', close);

  let size: number;
  try {
    // Allow time for the user to paste a link and authorize the storage host.
    const result = await reply(port, 120_000, alive);
    if (!result || typeof result !== 'object' || !('size' in result) || typeof result.size !== 'number' ||
        !Number.isSafeInteger(result.size) || result.size < 0) throw new Error('无效的 S3 对象大小。');
    size = result.size;
  } catch (error) {
    close();
    throw error;
  }

  async function read(offset: number, length: number): Promise<Uint8Array> {
    alive.throwIfAborted();
    const bytes = new Uint8Array(length);
    for (let pos = 0; pos < length; pos += CHUNK_BYTES) {
      const count = Math.min(CHUNK_BYTES, length - pos);
      port.postMessage({ op: 'read', offset: offset + pos, length: count });
      const buffer = await reply(port, 35_000, alive);
      alive.throwIfAborted();
      if (!(buffer instanceof ArrayBuffer) || buffer.byteLength !== count) throw new Error('S3 区间长度不符。');
      bytes.set(new Uint8Array(buffer), pos);
    }
    return bytes;
  }

  // Allocate only once the read reaches the front of the queue.
  let tail = Promise.resolve();
  let pending = 0;
  return {
    close,
    async size() {
      alive.throwIfAborted();
      return size;
    },
    async readRange(offset, length) {
      alive.throwIfAborted();
      if (!Number.isSafeInteger(offset) || offset < 0 || !Number.isSafeInteger(length) || length < 0) {
        throw new RangeError('偏移和长度必须是非负安全整数。');
      }
      const count = Math.min(length, size - offset);
      if (count <= 0) return new Uint8Array(0);
      if (count > MAX_S3_READ_BYTES) throw new RangeError('每次最多读取 32 MiB。');
      if (pending >= MAX_PENDING_READS) throw new Error('S3 读取队列已满。');
      pending++;
      const current = tail.then(() => read(offset, count));
      tail = current.then(() => {}, close);
      try {
        return await current;
      } finally {
        pending--;
      }
    },
  };
}
