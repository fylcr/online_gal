import { copyFile, cp, mkdir } from 'node:fs/promises';

const vfs = new URL('../../../packages/vfs/', import.meta.url);

export function archiveNoticesIntegration() {
  return {
    name: 'online-gal:archive-notices',
    hooks: {
      async 'astro:build:done'({ dir }) {
        const out = new URL('archive-licenses/', dir);
        await mkdir(out, { recursive: true });
        await Promise.all([
          cp(new URL('vendor/protected-7z/licenses/', vfs), new URL('protected-7z/', out), { recursive: true }),
          cp(new URL('vendor/unrar/licenses/', vfs), new URL('unrar/', out), { recursive: true }),
          cp(new URL('vendor/libarchive/licenses/', vfs), new URL('rar/', out), { recursive: true }),
          cp(new URL('vendor/libarchive-7z/licenses/', vfs), new URL('7z/', out), { recursive: true }),
          copyFile(new URL('node_modules/@zip.js/zip.js/LICENSE', vfs), new URL('zip-LICENSE.txt', out)),
        ]);
      },
    },
  };
}
