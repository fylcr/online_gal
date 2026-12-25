import { basename, extname } from '../path.js';
import { ArchiveGameSource } from '../sources.js';
import type { ArchiveReader } from './reader.js';
import { AsarArchiveReader } from './asar.js';
import { NsaArchiveReader } from './nsa.js';
import { Xp3ArchiveReader } from './xp3.js';
import { ZipArchiveReader, type ZipOpenOptions } from './zip.js';
import { blobByteSource, checkedByteSource, gameSourceByteSource, type ByteSource } from './byte-source.js';
import { joinArchiveVolumes, orderArchiveVolumes } from './volumes.js';

export type { ArchiveReader, ArchiveEntry, ArchiveReadOptions } from './reader.js';
export { ArchiveIndex, BaseArchiveReader, inflateRaw, inflateZlib } from './reader.js';
export { blobByteSource, gameSourceByteSource, openHttpByteSource } from './byte-source.js';
export { orderArchiveVolumes, joinArchiveVolumes } from './volumes.js';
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

export interface OpenArchiveOptions extends Pick<ZipOpenOptions, 'maxParallelReads'> {
  /** Download links must not fall through to engine-specific package readers. */
  readonly standaloneOnly?: boolean;
  /** XP3 decryption key, when the game's `startup.tjs` exposed one. */
  readonly xp3Key?: bigint;
  readonly password?: string;
  /** Original sources for standard .z01…zip multi-disk layout. */
  readonly zipDisks?: readonly ByteSource[];
  /** Validate ZIP encryption before a standalone import reaches detection. */
  readonly validatePassword?: boolean;
  readonly signal?: AbortSignal;
}

/** Native RAR volumes are separate containers; only byte splits and ZIP disks form one address space. */
export async function openVolumeArchive(
  volumes: readonly { name: string; source: ByteSource }[],
  options: OpenArchiveOptions = {},
): Promise<ArchiveReader> {
  const { name, parts, kind } = orderArchiveVolumes(volumes);
  if (kind === 'rar') {
    const { openUnrar } = await import('./unrar.js');
    return openUnrar(name, parts, options);
  }
  const disks = parts.map(part => part.source);
  const bytes = await joinArchiveVolumes(disks, options.signal);
  return openArchive(name, bytes, { ...options, standaloneOnly: true, zipDisks: kind === 'zip' ? disks : undefined });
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
        ((magic[2] === 3 && magic[3] === 4) || (magic[2] === 5 && magic[3] === 6) || (magic[2] === 7 && magic[3] === 8))) {
      return await ZipArchiveReader.open(name, scoped, {
        ...options, validatePassword: options.validatePassword ?? options.standaloneOnly,
      });
    }
    if ([0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c].every((byte, i) => magic[i] === byte)) {
      if (options.password) {
        const { openProtected7z } = await import('./protected-7z.js');
        return await openProtected7z(name, scoped, { password: options.password, signal: options.signal });
      }
      const { LibarchiveReader } = await import('./libarchive.js');
      return await LibarchiveReader.open(name, scoped, '7z', options);
    }
    if ([0x52, 0x61, 0x72, 0x21, 0x1a, 0x07].every((byte, i) => magic[i] === byte) &&
        (magic[6] === 0 || (magic[6] === 1 && magic[7] === 0))) {
      // RAR4 MAIN_HEAD follows the seven-byte signature. Its flags start at
      // byte 10; solid archives need the same dictionary replay as split RAR.
      const solidRar4 = magic[6] === 0 && magic[9] === 0x73 && (magic[10]! & 8) !== 0;
      if (options.password || (options.standaloneOnly && solidRar4)) {
        const { openUnrar } = await import('./unrar.js');
        return await openUnrar(name, [{ name: 'input.rar', source: scoped }], options);
      }
      const { LibarchiveReader } = await import('./libarchive.js');
      return await LibarchiveReader.open(name, scoped, magic[6] === 0 ? 'rar4' : 'rar5', options);
    }
    if (options.standaloneOnly) throw new Error('未识别 ZIP、7z 或 RAR 压缩包。请检查文件及分卷是否完整，直链应指向文件而非分享页。');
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
  } catch (error) {
    options.signal?.throwIfAborted();
    if (options.standaloneOnly && !options.password && error instanceof Error && /encrypted|passphrase|password/i.test(error.message)) {
      throw new Error('压缩包已加密，请输入密码。');
    }
    if (options.standaloneOnly && error instanceof Error && /multi-volume|split archive|split zip/i.test(error.message)) {
      throw new Error('请一次选齐压缩包的全部分卷。');
    }
    throw error;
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
