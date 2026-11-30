import type { GameSource } from '@online-gal/engine-api';

/** The Worker can see names and sizes, but only the window holds the game source. */
export async function describeOnsSource(source: GameSource) {
  const files: { path: string; size: number }[] = [];
  const seen = new Set<string>();
  const dirs = [''];
  for (const dir of dirs) {
    for (const entry of await source.list(dir)) {
      const isDir = entry.endsWith('/');
      const name = isDir ? entry.slice(0, -1) : entry;
      if (!name || name === '.' || name === '..' || /[/\\\0]/.test(name)) {
        throw new Error('invalid entry in the ONS game directory');
      }
      const path = dir ? `${dir}/${name}` : name;
      if (isDir) {
        dirs.push(path);
      } else {
        const size = await source.size(path);
        if (seen.has(path.toLowerCase())) throw new Error('case-ambiguous file in the ONS game directory');
        if (!Number.isSafeInteger(size) || size < 0) throw new Error('could not determine the size of an ONS game file');
        seen.add(path.toLowerCase());
        files.push({ path, size });
      }
    }
  }
  // Do not fall back to readFile(): imported game archives can exceed a gigabyte.
  const readRange = source.readRange?.bind(source);
  if (!readRange) throw new Error('the ONS game source must support random access');
  return { files, readRange };
}
