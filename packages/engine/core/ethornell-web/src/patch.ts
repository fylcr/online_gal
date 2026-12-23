/** Files explicitly selected by the user, never inferred from the game folder. */
export interface EthornellPatch {
  readonly files: readonly File[];
  /** Explicitly use these packs across archives even if already present in the game folder. */
  readonly crossArchive?: readonly string[];
  readonly gbk: boolean;
}

export type WebEntry = { path: string; file: Blob };

interface Member {
  key: string;
  name: Uint8Array;
  file: Blob;
  offset: number;
  size: number;
}

interface Archive {
  file: File;
  entries: Member[];
  priority: number;
}

const arc20 = 'BURIKO ARC20';
const maxEntries = 262_144; // ResourceBudget::android(), used by the hosted build
const maxArchives = 1024;

// Compare ASCII names as the engine does. Keep other names byte-exact: folding
// an ASCII-looking trail byte in a CP932 or GBK character would corrupt it.
function resourceKey(name: Uint8Array): string {
  const raw = String.fromCharCode(...name);
  return name.every(byte => byte < 128) ? raw.replaceAll('\\', '/').toLowerCase() : raw;
}

/** Read only the native archive index. Payloads (including DSC) stay opaque. */
async function readIndex({ path, file }: WebEntry, budget: { remaining: number }): Promise<Member[] | null> {
  const header = await file.slice(0, 16).arrayBuffer();
  const magic = String.fromCharCode(...new Uint8Array(header.slice(0, 12)));
  const stride = magic === arc20 ? 128 : magic.startsWith('PackFile') ? 32 : 0;
  if (!stride) return null;
  if (header.byteLength !== 16) throw new Error(`${path}：归档头不完整。`);
  const count = new DataView(header).getUint32(12, true);
  const dataStart = 16 + count * stride;
  if (count > budget.remaining || dataStart > file.size) {
    throw new Error(`${path}：归档索引过大或不完整。`);
  }
  budget.remaining -= count;
  const nameSize = stride === 128 ? 96 : 16;
  const index = await file.slice(16, dataStart).arrayBuffer();
  if (index.byteLength !== dataStart - 16) throw new Error(`${path}：归档索引读取不完整。`);
  const view = new DataView(index);
  const entries: Member[] = [];
  for (let pos = 0; pos < index.byteLength; pos += stride) {
    const field = new Uint8Array(index, pos, nameSize);
    const end = field.indexOf(0);
    const name = end < 0 ? field : field.subarray(0, end);
    const offset = dataStart + view.getUint32(pos + nameSize, true);
    const size = view.getUint32(pos + nameSize + 4, true);
    if (!name.length || offset + size > file.size) {
      throw new Error(`${path}：归档条目无效或超出文件范围。`);
    }
    entries.push({ key: resourceKey(name), name, file, offset, size });
  }
  return entries;
}

async function readPatches(files: readonly File[], budget: { remaining: number }) {
  if (!files.length || files.length > maxArchives) throw new Error('请选择有效数量的补丁归档。');
  const archives = new Map<string, Archive>();
  for (const [priority, file] of files.entries()) {
    const path = file.name;
    const key = path.toLowerCase();
    if (!/^[^/\\:\0]+\.arc$/i.test(path)) {
      throw new Error(`${path}：仅支持 BGI 原生 .arc 归档，不能加载 Windows EXE、DLL 或专用 CPK 补丁。`);
    }
    if (archives.has(key)) throw new Error(`${path}：不能重复选择同名归档。`);
    const entries = await readIndex({ path, file }, budget);
    if (!entries) throw new Error(`${path}：不是 BURIKO ARC20 或 PackFile 归档。`);
    if (!entries.length) throw new Error(`${path}：补丁归档为空。`);
    archives.set(key, { file, entries, priority });
  }
  return archives;
}

export async function validateEthornellPatch(files: readonly File[]): Promise<void> {
  await readPatches(files, { remaining: maxEntries });
}

// A virtual ARC20 references slices of the original Blobs. The worker still
// performs random-access reads; no archive payload is decoded or copied to JS.
function compose(entries: Member[]): Blob {
  const index = new Uint8Array(16 + entries.length * 128);
  const view = new DataView(index.buffer);
  index.set(new TextEncoder().encode(arc20));
  view.setUint32(12, entries.length, true);
  const parts: BlobPart[] = [index];
  let offset = 0;
  for (const [i, entry] of entries.entries()) {
    if (offset > 0xffff_ffff) throw new Error('合并后的资源偏移超过 BGI 归档上限。');
    const pos = 16 + i * 128;
    index.set(entry.name, pos);
    view.setUint32(pos + 96, offset, true);
    view.setUint32(pos + 100, entry.size, true);
    parts.push(entry.file.slice(entry.offset, entry.offset + entry.size));
    offset += entry.size;
  }
  return new Blob(parts);
}

/**
 * Hosted Ethornell sorts paths and also looks up resources by archive (e.g.
 * system.arc:ipl._bp). Changing the order of the file list cannot override
 * those lookups. Rebuild only affected root archives under their real names.
 */
export async function mountEthornellPatch(
  base: WebEntry[],
  files: readonly File[],
  crossArchive: readonly string[] = [],
): Promise<WebEntry[]> {
  if (!files.length) return base;
  const budget = { remaining: maxEntries };
  const archives = await readPatches(files, budget);

  // A replacement system.arc must not overwrite autoload.arc:ipl._bp.
  // If the user selects a standalone pack already in the game folder, it
  // needs an explicit opt-in to override other archives rather than itself.
  const sharedPacks = new Set(crossArchive.map(name => name.toLowerCase()));
  const roots = new Set(base.map(entry => entry.path.toLowerCase()));
  const overrides = new Map<string, { member: Member; priority: number }>();
  for (const [path, archive] of archives) {
    if (roots.has(path) && !sharedPacks.has(path)) continue;
    for (const member of archive.entries) overrides.set(member.key, { member, priority: archive.priority });
  }
  const result: WebEntry[] = [];
  for (const entry of base) {
    const path = entry.path.toLowerCase();
    if (path.includes('/') || !path.endsWith('.arc')) {
      result.push(entry);
      continue;
    }
    const same = archives.get(path);
    if (!same && !overrides.size) {
      result.push(entry);
      continue;
    }
    const members = await readIndex(entry, budget);
    if (!members) {
      if (same) throw new Error(`${entry.path}：无法合并非 BGI 归档。`);
      result.push(entry);
      continue;
    }
    if (!same && !members.some(member => overrides.has(member.key))) {
      result.push(entry);
      continue;
    }
    const local = new Map(same?.entries.map(member => [member.key, member]));
    if (same) {
      const existing = new Set(members.map(member => member.key));
      for (const member of local.values()) {
        if (!existing.has(member.key)) members.push(member);
      }
      archives.delete(path);
    }
    const merged = members.map(member => {
      const shared = overrides.get(member.key);
      const specific = local.get(member.key);
      const chosen = same && specific && (!shared || same.priority > shared.priority) ? specific : shared?.member;
      return chosen ? { ...chosen, name: member.name } : member;
    });
    result.push({ path: entry.path, file: compose(merged) });
  }
  for (const { file, entries } of archives.values()) {
    // A later patch can also replace an entry added by an earlier patch.
    const merged = entries.map(member => overrides.get(member.key)?.member ?? member);
    const changed = merged.some((member, i) => member !== entries[i]);
    result.push({ path: file.name, file: changed ? compose(merged) : file });
  }
  return result;
}
