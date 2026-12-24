import type { GameSource } from '@online-gal/engine-api';

/** A single version of a seekable archive. Reads may be short only at EOF. */
export interface ByteSource {
  size(signal?: AbortSignal): Promise<number>;
  readRange(offset: number, length: number, signal?: AbortSignal): Promise<Uint8Array>;
}

export function checkRange(offset: number, length: number): void {
  if (!Number.isSafeInteger(offset) || !Number.isSafeInteger(length) ||
      offset < 0 || length < 0 || !Number.isSafeInteger(offset + length)) {
    throw new RangeError('invalid archive byte range');
  }
}

export function checkSourceSize(size: number): number {
  if (!Number.isSafeInteger(size) || size < 0) {
    throw new Error('archive source must report its size without reading the file');
  }
  return size;
}

export function exactRange(bytes: Uint8Array, expected: number): Uint8Array {
  if (bytes.byteLength !== expected) {
    throw new Error(`archive range returned ${bytes.byteLength} bytes, expected ${expected}`);
  }
  return bytes;
}

/** Pins the declared size and validates third-party range responses. */
export async function checkedByteSource(source: ByteSource, signal?: AbortSignal): Promise<ByteSource> {
  signal?.throwIfAborted();
  const size = checkSourceSize(await source.size(signal));
  signal?.throwIfAborted();
  return {
    async size() { return size; },
    async readRange(offset, length, readSignal) {
      checkRange(offset, length);
      readSignal?.throwIfAborted();
      const expected = Math.min(length, Math.max(0, size - offset));
      if (!expected) return new Uint8Array();
      const bytes = await source.readRange(offset, expected, readSignal);
      readSignal?.throwIfAborted();
      return exactRange(bytes, expected);
    },
  };
}

/** Adapt an explicitly seekable file. Opening a source never calls readFile. */
export function gameSourceByteSource(source: GameSource, path: string): ByteSource {
  let opened: Promise<ByteSource> | undefined;
  let invalid = false;
  function get(signal?: AbortSignal): Promise<ByteSource> {
    signal?.throwIfAborted();
    return opened ??= (async () => {
      if (source.openRange) {
        const file = await source.openRange(path, signal);
        return checkedByteSource({ async size() { return file.size; }, readRange: file.readRange.bind(file) }, signal);
      }
      if (!source.capabilities.randomAccess || !source.readRange) {
        throw new Error('archive source does not support byte ranges');
      }
      const size = checkSourceSize(await source.size(path));
      signal?.throwIfAborted();
      async function checkVersion() {
        if (invalid || await source.size(path) !== size) {
          invalid = true;
          throw new Error('archive source size changed, reopen the archive');
        }
      }
      return checkedByteSource({
        async size() { return size; },
        async readRange(offset, length, readSignal) {
          await checkVersion();
          readSignal?.throwIfAborted();
          const bytes = await source.readRange!(path, offset, length, readSignal);
          await checkVersion();
          return bytes;
        },
      }, signal);
    })().catch((error: unknown) => {
      opened = undefined;
      throw error;
    });
  }
  return {
    async size(signal) { return (await get(signal)).size(signal); },
    async readRange(offset, length, signal) {
      return (await get(signal)).readRange(offset, length, signal);
    },
  };
}

export function blobByteSource(blob: Blob): ByteSource {
  return {
    async size(signal) { signal?.throwIfAborted(); return blob.size; },
    async readRange(offset, length, signal) {
      checkRange(offset, length);
      signal?.throwIfAborted();
      const bytes = await blob.slice(offset, offset + length).arrayBuffer();
      signal?.throwIfAborted();
      return new Uint8Array(bytes);
    },
  };
}

/** Opens a single HTTP file with a real range probe and pins its exposed validators. */
export async function openHttpByteSource(
  url: string,
  options: { readonly headers?: HeadersInit; readonly signal?: AbortSignal; readonly anonymous?: boolean } = {},
): Promise<ByteSource & { readonly validator?: string }> {
  const headers = new Headers(options.headers);
  let size: number | undefined;
  let version: string | undefined;
  let invalid = false;

  async function readRange(offset: number, length: number, signal?: AbortSignal): Promise<Uint8Array> {
    checkRange(offset, length);
    signal?.throwIfAborted();
    if (invalid) throw new Error('archive source version changed, reopen the archive');
    if (size !== undefined) length = Math.min(length, Math.max(0, size - offset));
    if (length === 0) return new Uint8Array();
    const end = offset + length - 1;
    const requestHeaders = new Headers(headers);
    requestHeaders.set('Range', `bytes=${offset}-${end}`);
    let response: Response;
    try {
      response = await fetch(url, {
        headers: requestHeaders, signal, cache: 'no-store',
        ...(options.anonymous ? { credentials: 'omit', referrerPolicy: 'no-referrer' } as const : {}),
      });
    } catch (error) {
      signal?.throwIfAborted();
      throw new Error('archive HTTP range request failed, check the connection and CORS', { cause: error });
    }
    const range = /^bytes (\d+)-(\d+)\/(\d+)$/.exec(response.headers.get('Content-Range') ?? '');
    const total = Number(range?.[3]);
    const currentVersion = response.headers.get('ETag') ?? response.headers.get('Last-Modified') ?? undefined;
    const encoding = response.headers.get('Content-Encoding');
    const declaredLength = response.headers.get('Content-Length');
    const valid = response.status === 206 && range && Number(range[1]) === offset &&
      Number(range[2]) === end && Number.isSafeInteger(total) && total > end &&
      (!encoding || encoding === 'identity') && (declaredLength === null || Number(declaredLength) === length);
    if (size !== undefined && ((response.status === 206 && range && total !== size) ||
        (valid && version !== currentVersion) || response.status === 416 || response.status === 412)) {
      invalid = true;
      await response.body?.cancel();
      throw new Error('archive source version changed, reopen the archive');
    }
    if (!valid || !response.body) {
      await response.body?.cancel();
      throw new Error(`archive HTTP range rejected (${response.status}); expected 206 with exposed Content-Range`);
    }
    const reader = response.body.getReader();
    const result = new Uint8Array(length);
    let received = 0;
    try {
      for (;;) {
        const { done, value } = await reader.read();
        if (done) break;
        if (received + value.byteLength > length) throw new Error('archive HTTP range exceeded its declared length');
        result.set(value, received);
        received += value.byteLength;
      }
    } finally {
      await reader.cancel().catch(() => undefined);
      reader.releaseLock();
    }
    signal?.throwIfAborted();
    if (received !== length) throw new Error(`archive HTTP range returned ${received} bytes, expected ${length}`);
    if (invalid) throw new Error('archive source version changed, reopen the archive');
    size = total;
    version = currentVersion;
    return result;
  }

  await readRange(0, 1, options.signal);
  const pinnedSize = size!;
  return { async size() { return pinnedSize; }, readRange, ...(version ? { validator: version } : {}) };
}
