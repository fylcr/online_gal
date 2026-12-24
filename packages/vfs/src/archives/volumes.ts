import { checkRange, checkSourceSize, exactRange, type ByteSource } from './byte-source.js';

function checkCount(count: number): void {
  if (count < 2 || count > 256) throw new RangeError('expected 2 to 256 archive volumes');
}

interface VolumeName {
  name: string;
  format: 'split' | 'zip' | 'part' | 'rar';
  number: number | null; // Only the final .zip has no number.
}

function parseVolume(name: string): VolumeName {
  if (typeof name !== 'string' || name !== name.trim() || name.startsWith('.') ||
      /[\x00-\x1f\x7f/\\:*?"<>|]/.test(name) || /^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])\./i.test(name)) {
    throw new Error('unsafe archive volume name');
  }
  const split = /^(.+)\.(7z|zip|rar)\.(\d{3})$/i.exec(name);
  if (split) return { name: `${split[1]}.${split[2]!.toLowerCase()}`, format: 'split', number: Number(split[3]) };

  const zip = /^(.+)\.(?:z(\d{2,3})|zip)$/i.exec(name);
  if (zip) return { name: `${zip[1]}.zip`, format: 'zip', number: zip[2] ? Number(zip[2]) : null };

  const part = /^(.+)\.part(\d+)\.rar$/i.exec(name);
  if (part) return { name: `${part[1]}.rar`, format: 'part', number: Number(part[2]) };

  const rar = /^(.+)\.(?:rar|r(\d{2}))$/i.exec(name);
  if (rar) return { name: `${rar[1]}.rar`, format: 'rar', number: rar[2] ? Number(rar[2]) + 2 : 1 };
  throw new Error('unsupported archive volume name');
}

/** Order a complete set without changing the caller's array or its part objects. */
export function orderArchiveVolumes<T extends { readonly name: string }>(
  parts: readonly T[],
): { parts: T[]; name: string; kind: 'split' | 'zip' | 'rar' } {
  checkCount(parts.length);
  const volumes = parts.map(part => ({ part, ...parseVolume(part.name) }));
  volumes.sort((a, b) => (a.number ?? Infinity) - (b.number ?? Infinity));
  const { name, format } = volumes[0]!;
  const key = name.toLowerCase();
  for (const [i, volume] of volumes.entries()) {
    if (volume.format !== format || volume.name.toLowerCase() !== key) {
      throw new Error('mixed archive volume names or formats');
    }
    const expected = format === 'zip' && i === volumes.length - 1 ? null : i + 1;
    if (volume.number !== expected) throw new Error('missing or duplicate archive volume');
  }
  return { parts: volumes.map(volume => volume.part), name, kind: format === 'part' ? 'rar' : format };
}

/** Pin the volume boundaries once; only fetch the portions intersecting each read. */
export async function joinArchiveVolumes(parts: readonly ByteSource[], signal?: AbortSignal): Promise<ByteSource> {
  signal?.throwIfAborted();
  checkCount(parts.length);
  const spans: { source: ByteSource; start: number; end: number }[] = [];
  let size = 0;
  for (const source of parts.slice()) {
    const length = checkSourceSize(await source.size(signal));
    signal?.throwIfAborted();
    if (length > Number.MAX_SAFE_INTEGER - size) throw new RangeError('archive volume size overflow');
    if (length) spans.push({ source, start: size, end: size + length });
    size += length;
  }

  return {
    async size(readSignal) {
      readSignal?.throwIfAborted();
      return size;
    },
    async readRange(offset, length, readSignal) {
      checkRange(offset, length);
      readSignal?.throwIfAborted();
      const end = Math.min(offset + length, size);
      if (offset >= end) return new Uint8Array();
      const count = end - offset;
      if (count > 0x7fff_ffff) throw new RangeError('archive volume read too large');

      let result: Uint8Array | undefined;
      for (const span of spans) {
        if (span.end <= offset) continue;
        if (span.start >= end) break;
        const start = Math.max(offset, span.start);
        const needed = Math.min(end, span.end) - start;
        const bytes = await span.source.readRange(start - span.start, needed, readSignal);
        readSignal?.throwIfAborted();
        exactRange(bytes, needed);
        if (needed === count) return bytes;
        result ??= new Uint8Array(count);
        result.set(bytes, start - offset);
      }
      return result!;
    },
  };
}
