import { ARCHIVE_ENTRIES, ARCHIVE_INDEX_BYTES } from './libarchive-messages.js';
import type { ArchiveEntry } from './reader.js';

export interface ProtectedMember extends ArchiveEntry {
  readonly selector: string;
  readonly encrypted: boolean;
  readonly workBefore: number;
}

// The pinned 7zz emits one blank-line-delimited record per item with -ba -slt.
// Keep the literal selector separate from the NFC path used by ArchiveIndex.
export function parseListing(bytes: Uint8Array): ProtectedMember[] {
  const text = new TextDecoder('utf-8', { fatal: true }).decode(bytes);
  const entries: ProtectedMember[] = [];
  const blocks = new Map<number, number>();
  const paths = new Map<string, { path: string; directory: boolean; explicit: boolean }>();
  let pathBytes = 0;
  let total = 0;

  function register(selector: string, directory: boolean): string {
    if (selector.length > 4096) throw new Error('7z member path budget exceeded');
    const path = selector.replace(/\\/g, '/').normalize('NFC');
    const parts = path.split('/');
    if (parts.length > 64 || /[:\x00-\x1f\x7f]/.test(path) ||
        parts.some((part) => !part || part === '.' || part === '..')) {
      throw new Error('unsafe 7z member path');
    }
    let prefix = '';
    for (const [i, part] of parts.entries()) {
      prefix = prefix ? prefix + '/' + part : part;
      const explicit = i === parts.length - 1;
      const key = prefix.toLowerCase();
      const prior = paths.get(key);
      if (prior) {
        if (!prior.directory || prior.path !== prefix || (explicit && (prior.explicit || !directory))) {
          throw new Error('conflicting 7z member paths');
        }
        if (explicit) prior.explicit = true;
      } else {
        pathBytes += prefix.length * 2;
        if (paths.size >= 2 * ARCHIVE_ENTRIES || pathBytes > ARCHIVE_INDEX_BYTES) {
          throw new Error('7z path budget exceeded');
        }
        paths.set(key, { path: prefix, directory: !explicit || directory, explicit });
      }
    }
    return path;
  }

  if (!text) return entries;
  if (!text.endsWith('\n\n')) throw new Error('incomplete 7z listing');
  const records = text.slice(0, -2).split('\n\n', ARCHIVE_ENTRIES + 1);
  if (records.length > ARCHIVE_ENTRIES) throw new Error('7z entry budget exceeded');
  for (const record of records) {
    const fields = new Map<string, string>();
    for (const line of record.split('\n', 65)) {
      const equals = line.indexOf(' = ');
      const key = line.slice(0, equals);
      if (equals <= 0 || fields.has(key) || fields.size >= 64) throw new Error('invalid 7z listing');
      fields.set(key, line.slice(equals + 3));
    }
    const selector = fields.get('Path');
    const length = fields.get('Size') ?? '';
    const size = Number(length);
    const block = fields.get('Block') ?? '';
    const attributes = fields.get('Attributes') ?? '';
    const isDirectory = fields.get('Folder') === '+' || /^D|\sd[rwx-]/.test(attributes);
    if (!selector || !/^\d+$/.test(length) || !Number.isSafeInteger(total += size) ||
        (size && (isDirectory || !/^\d+$/.test(block) || !Number.isSafeInteger(Number(block))))) {
      throw new Error('invalid 7z member metadata');
    }
    if (/(?:^|\s)[lbcps][rwx-]{3}/.test(attributes) || fields.get('Anti') === '+' ||
        fields.get('Symbolic Link') || fields.get('Hard Link')) {
      throw new Error('unsupported 7z link or special file');
    }
    const workBefore = blocks.get(Number(block)) ?? 0;
    if (size) blocks.set(Number(block), workBefore + size);
    entries.push({ selector, path: register(selector, isDirectory), size, isDirectory,
      encrypted: fields.get('Encrypted') === '+', workBefore });
  }
  return entries;
}
