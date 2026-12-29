import { createKiriPage } from '@online-gal/engine-core-kirikiroid2-web';
import { archiveEntries, LazyFileSystem } from '@online-gal/vfs';
import { ZipArchiveReader, type ByteSource } from '@online-gal/vfs/archives';

/** Read-only, single-session mount. Never pass the original URL or the whole ZIP to the shell. */
export async function openKiriZip(
  source: ByteSource,
  pageUrl: string,
  container: HTMLElement,
  signal: AbortSignal,
  status: (message: string) => void,
  fail: (reason: unknown) => void,
) {
  signal.throwIfAborted();
  if (!window.crossOriginIsolated) throw new Error('启动 KRKR 需要浏览器和站点支持跨源隔离。');
  const zip = await ZipArchiveReader.open('S3 ZIP', source, { signal, storedOnly: true, maxParallelReads: 1 });
  if (signal.aborted) {
    await zip.close();
    signal.throwIfAborted();
  }
  signal.addEventListener('abort', () => { void zip.close(); }, { once: true });
  zip.useStrictPaths();
  const files = archiveEntries(zip);
  const roots = files.filter(({ path }) => /(^|\/)data\.xp3$/i.test(path));
  if (roots.length !== 1) throw new Error('ZIP 中需要有且仅有一个 data.xp3。');
  const prefix = roots[0]!.path.slice(0, -'data.xp3'.length);
  const entries = files.filter(({ path }) => path.startsWith(prefix))
    .map(({ path, file }) => ({ path: path.slice(prefix.length).toLowerCase(), file }))
    .filter(({ path }) => path !== 'savedata' && !path.startsWith('savedata/'));
  const fs = new LazyFileSystem('S3 ZIP');
  fs.mount('', entries);
  status(`已挂载 ${entries.length} 个文件，等待 KRKR 启动…`);
  const page = createKiriPage({
    document, container, source: fs,
    pageUrl, gameKey: 'data.xp3', param: 'xp3',
    resolveUrl: key => key.toLowerCase(),
    onRangeError(_key, _offset, _length, reason) {
      if (!signal.aborted) fail(reason);
    },
    onLifecycle(event) {
      clearTimeout(timer);
      if (event === 'started') status('KRKR 已启动，正在按需读取游戏文件。');
      else if (event === 'failed') fail(new Error('KRKR 运行失败，请检查浏览器控制台中的引擎日志。'));
      else fail(new Error('KRKR 已退出，连接已关闭。'));
    },
  });
  page.frame.title = 'KRKR 游戏';
  page.frame.allowFullscreen = true;
  page.frame.className = 'block w-full aspect-video border-0';
  const timer = setTimeout(() => fail(new Error('等待 KRKR 启动超时。')), 180_000);
  signal.addEventListener('abort', () => {
    clearTimeout(timer);
    page.dispose();
  }, { once: true });
  await page.ready(); // The seam is installed, not necessarily a successful start.
}
