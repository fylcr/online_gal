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
  let hiddenRange = false;

  async function request(range: string | null, signal?: AbortSignal, retry = false): Promise<Response> {
    signal?.throwIfAborted();
    const requestHeaders = new Headers(headers);
    if (range === null) requestHeaders.delete('Range');
    else requestHeaders.set('Range', range);
    let response: Response;
    try {
      response = await fetch(url, {
        method: range === null ? 'HEAD' : 'GET', headers: requestHeaders, signal,
        cache: retry ? 'default' : 'no-store',
        ...(options.anonymous ? { credentials: 'omit', referrerPolicy: 'no-referrer' } as const : {}),
      });
    } catch (error) {
      signal?.throwIfAborted();
      throw new Error('archive HTTP range request failed, check the connection and CORS', { cause: error });
    }
    // Some CDNs ignore the first Range (especially after HEAD). Discard the
    // entire response and retry once without Chromium's forced no-cache headers.
    if (options.anonymous && range !== null && !retry && response.status === 200) {
      await response.body?.cancel();
      return request(range, signal, true);
    }
    return response;
  }

  async function load(offset: number, length: number, signal?: AbortSignal, checkEnd = false): Promise<Uint8Array> {
    const end = offset + length - 1;
    const response = await request(`bytes=${offset}-${checkEnd ? end + 1 : end}`, signal);
    const rangeHeader = response.headers.get('Content-Range');
    const range = /^bytes (\d+)-(\d+)\/(\d+)$/i.exec(rangeHeader ?? '');
    const total = Number(range?.[3]);
    const currentVersion = response.headers.get('ETag') ?? response.headers.get('Last-Modified') ?? undefined;
    const encoding = response.headers.get('Content-Encoding');
    const declaredLength = response.headers.get('Content-Length');
    // Only an initially CORS-filtered direct link can use the HEAD fallback.
    // Never reinterpret malformed or disappearing exposed headers as hidden.
    const matches = range
      ? Number(range[1]) === offset && Number(range[2]) === end && Number.isSafeInteger(total) && total > end
      : rangeHeader === null && options.anonymous && response.type === 'cors' &&
        (size === undefined || hiddenRange) && declaredLength === String(length);
    const valid = response.status === 206 && matches &&
      (!encoding || encoding === 'identity') && (declaredLength === null || Number(declaredLength) === length);
    if (size !== undefined && ((response.status === 206 && range && total !== size) ||
        (valid && version !== currentVersion) || response.status === 416 || response.status === 412)) {
      invalid = true;
      await response.body?.cancel();
      throw new Error('archive source version changed, reopen the archive');
    }
    if (!valid || !response.body) {
      await response.body?.cancel();
      throw new Error(`archive HTTP range rejected (${response.status}); expected 206 with exposed Content-Range or verified length`);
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
    if (size === undefined) {
      version = currentVersion;
      if (range) size = total;
      else hiddenRange = true;
    }
    return result;
  }

  await load(0, 1, options.signal);
  if (size === undefined) {
    // A 206 Content-Length describes only its slice, never the archive.
    const head = await request(null, options.signal);
    const length = head.headers.get('Content-Length') ?? '';
    const encoding = head.headers.get('Content-Encoding');
    const headVersion = head.headers.get('ETag') ?? head.headers.get('Last-Modified');
    await head.body?.cancel();
    if (head.status !== 200 || !/^\d+$/.test(length) || !Number.isSafeInteger(Number(length)) ||
        Number(length) < 1 || (encoding && encoding !== 'identity')) {
      throw new Error('archive HTTP range rejected (206); expected exposed Content-Range or HEAD Content-Length');
    }
    if (version && headVersion && version !== headVersion) throw new Error('archive source version changed, reopen the archive');
    size = Number(length);
    // Straddle the advertised EOF. A correct server clamps this two-byte
    // request to one byte; a stale HEAD or a fixed-size slice must not pass.
    await load(size - 1, 1, options.signal, true);
  }
  const pinnedSize = size;
  async function readRange(offset: number, length: number, signal?: AbortSignal): Promise<Uint8Array> {
    checkRange(offset, length);
    signal?.throwIfAborted();
    if (invalid) throw new Error('archive source version changed, reopen the archive');
    length = Math.min(length, Math.max(0, pinnedSize - offset));
    return length === 0 ? new Uint8Array() : load(offset, length, signal);
  }
  return { async size() { return pinnedSize; }, readRange, ...(version ? { validator: version } : {}) };
}
