import { basename, extname } from '../path.js';
import { ArchiveGameSource } from '../sources.js';
import type { ArchiveReader } from './reader.js';
import { AsarArchiveReader } from './asar.js';
import { NsaArchiveReader } from './nsa.js';
import { Xp3ArchiveReader } from './xp3.js';
import { ZipArchiveReader } from './zip.js';
import { blobByteSource, checkedByteSource, gameSourceByteSource, type ByteSource } from './byte-source.js';

export type { ArchiveReader, ArchiveEntry, ArchiveReadOptions } from './reader.js';
export { ArchiveIndex, BaseArchiveReader, inflateRaw, inflateZlib } from './reader.js';
export { blobByteSource, gameSourceByteSource, openHttpByteSource } from './byte-source.js';
export type { ByteSource } from './byte-source.js';
export { ZipArchiveReader } from './zip.js';
export type { ZipOpenOptions } from './zip.js';
export { Xp3ArchiveReader } from './xp3.js';
export type { Xp3OpenOptions } from './xp3.js';
export { NsaArchiveReader } from './nsa.js';
export { AsarArchiveReader } from './asar.js';

/** Archive extensions the importer should treat as packages, not files. */
export const ARCHIVE_EXTENSIONS = [
  '.xp3',
  '.zip',
  '.7z',
  '.rar',
  '.nsa',
  '.ns2',
  '.sar',
  '.asar',
] as const;

export interface OpenArchiveOptions {
  /** Download links must not fall through to engine-specific package readers. */
  readonly standaloneOnly?: boolean;
  /** XP3 decryption key, when the game's `startup.tjs` exposed one. */
  readonly xp3Key?: bigint;
  readonly password?: string;
  readonly signal?: AbortSignal;
}

/** Opens an archive by sniffing its magic number, then falling back to its extension. */
export async function openArchive(
  name: string,
  source: ByteSource,
  options: OpenArchiveOptions = {},
): Promise<ArchiveReader> {
  const extension = extname(name);

  const input = await checkedByteSource(source, options.signal);
  let openSignal = options.signal;
  const scoped: ByteSource = {
    size: input.size,
    readRange: (offset, length, signal) => input.readRange(offset, length, signal ?? openSignal),
  };
  try {
    // Sniff before loading format-specific decoders.
    const magic = await scoped.readRange(0, 11);
    if (magic[0] === 0x50 && magic[1] === 0x4b &&
        ((magic[2] === 3 && magic[3] === 4) || (magic[2] === 5 && magic[3] === 6))) {
      return await ZipArchiveReader.open(name, scoped, options);
    }
    if ([0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c].every((byte, i) => magic[i] === byte)) {
      const { LibarchiveReader } = await import('./libarchive.js');
      return await LibarchiveReader.open(name, scoped, '7z', options);
    }
    if ([0x52, 0x61, 0x72, 0x21, 0x1a, 0x07].every((byte, i) => magic[i] === byte) &&
        (magic[6] === 0 || (magic[6] === 1 && magic[7] === 0))) {
      const { LibarchiveReader } = await import('./libarchive.js');
      return await LibarchiveReader.open(name, scoped, magic[6] === 0 ? 'rar4' : 'rar5', options);
    }
    if (options.standaloneOnly) throw new Error('链接内容不是单卷 ZIP、7z 或 RAR 压缩包，请使用文件直链而非分享页。');
    if (await Xp3ArchiveReader.probe(scoped)) {
      return await Xp3ArchiveReader.open(name, scoped, { key: options.xp3Key });
    }
    if (extension === '.asar') {
      return await AsarArchiveReader.open(name, scoped);
    }
    if (extension === '.nsa' || extension === '.ns2' || extension === '.sar') {
      return await NsaArchiveReader.open(name, scoped, extension.slice(1) as 'nsa' | 'ns2' | 'sar');
    }
    throw new Error(
      `unsupported archive format for "${basename(name)}" (${extension || 'no extension'})`,
    );
  } finally {
    openSignal = undefined;
  }
}

/** Convenience wrapper for a `Blob`/`File`. */
export async function openBlobArchive(
  blob: Blob,
  name = 'archive',
  options: OpenArchiveOptions = {},
): Promise<ArchiveReader> {
  return openArchive(name, blobByteSource(blob), options);
}

/** Convenience wrapper for a file inside a `GameSource`. */
export async function openGameSourceArchive(
  gameSource: import('@online-gal/engine-api').GameSource,
  path: string,
  options: OpenArchiveOptions = {},
): Promise<ArchiveReader> {
  return openArchive(
    basename(path),
    gameSourceByteSource(gameSource, path),
    options,
  );
}

/** Wraps a reader as a `GameSource` for the runtime layer. */
export function archiveToGameSource(reader: ArchiveReader, root = '') {
  return new ArchiveGameSource(reader.name, reader, root);
}
