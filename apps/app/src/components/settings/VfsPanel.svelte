<script module lang="ts">
  declare const __ALPHA_ENGINE_IDS__: readonly string[] | null;
</script>

<script lang="ts">
  import { onMount } from 'svelte';
  import { detectVfsFuckcors, MAX_S3_READ_BYTES, openS3Object, type S3ByteSource } from '@online-gal/vfs/fuckcors';

  const pageUrl = __ALPHA_ENGINE_IDS__?.includes('krkr2-wasm')
    ? '/engines/krkr2-wasm/index.html'
    : import.meta.env.DEV ? '/krkr2-web/index.html?siblings=1' : null;
  let player = $state<HTMLDivElement>();
  let playing = $state(false);
  let available = $state<boolean>();
  let source = $state.raw<S3ByteSource>();
  let session = $state.raw<AbortController>();
  let size = $state(0);
  let offset = $state(0);
  let length = $state(65536);
  let reading = $state(false);
  let message = $state('');
  let error = $state('');

  function disconnect() {
    session?.abort();
    session = undefined;
    source = undefined;
    playing = false;
    reading = false;
    message = error = '';
  }

  onMount(() => {
    void detectVfsFuckcors().then(ready => { available = ready; });
    window.addEventListener('pagehide', disconnect);
    return () => {
      window.removeEventListener('pagehide', disconnect);
      disconnect();
    };
  });

  function fail(reason: unknown) {
    disconnect();
    error = reason instanceof Error ? reason.message : '无法读取 S3 对象，请重新连接。';
  }

  async function connect() {
    const controller = new AbortController();
    session = controller;
    message = '等待选择对象和验证首字节…';
    error = '';
    try {
      const object = await openS3Object(controller.signal);
      const total = await object.size();
      if (controller.signal.aborted) return;
      source = object;
      size = total;
      offset = 0;
      length = Math.min(65536, size);
      message = size ? '' : '这是一个空对象。';
    } catch (reason) {
      if (!controller.signal.aborted) fail(reason);
    }
  }

  async function play() {
    if (!pageUrl || !player || !session || !source || reading || playing) return;
    const { signal } = session;
    const object = source;
    playing = true;
    message = '正在读取 ZIP 目录…';
    try {
      const { openKiriZip } = await import('../../lib/vfs-kiri-zip');
      await openKiriZip(object, pageUrl, player, signal, text => { message = text; }, fail);
    } catch (reason) {
      if (!signal.aborted) fail(reason);
    }
  }

  async function download(event: SubmitEvent) {
    event.preventDefault();
    if (!source || reading || playing) return;
    const object = source;
    const start = offset;
    reading = true;
    message = '正在读取指定区间…';
    try {
      const bytes = await object.readRange(start, length);
      if (source !== object) return;
      const link = document.createElement('a');
      link.href = URL.createObjectURL(new Blob([bytes as BlobPart], { type: 'application/octet-stream' }));
      link.download = `s3-${start}-${start + bytes.length - 1}.bin`;
      link.click();
      setTimeout(() => URL.revokeObjectURL(link.href), 1000);
      message = `已读取 ${bytes.length.toLocaleString('zh-CN')} 字节，已交给浏览器下载。`;
      reading = false;
    } catch (reason) {
      if (source === object) fail(reason);
    }
  }
</script>

<div class="space-y-5">
  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <div class="flex flex-wrap items-center justify-between gap-2">
      <h2 class="font-bold">vfs-fuckcors</h2>
      <span class="text-sm" role="status">
        {available === undefined ? '正在检测脚本…' : available ? '脚本已就绪' : '未检测到脚本'}
      </span>
    </div>
    <p class="mt-2 text-sm text-base-content/70">
      使用 ScriptCat（脚本猫）或油猴安装脚本，允许在当前网站运行后刷新本页。浏览器直连对象存储，无需配置 CORS 或代理。
    </p>
    <div class="mt-4 flex flex-wrap items-center gap-4">
      <a class="btn btn-sm" href="/vfs-fuckcors.user.js" target="_blank" rel="noopener noreferrer" data-no-swup>安装 vfs-fuckcors</a>
      <a class="link text-sm" href="/docs/guide/#vfs-fuckcors" data-no-swup>使用说明</a>
    </div>
  </section>

  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <h2 class="font-bold">S3 对象</h2>
    <p class="mt-2 text-sm text-base-content/70">
      核对脚本弹窗中的网站地址，再粘贴公开地址或预签名 GET 链接，不要输入密钥。连接后本页可读取该对象的全部内容，离开时断开。
    </p>
    {#if source}
      <p class="mt-4 text-sm">对象大小：<strong>{size.toLocaleString('zh-CN')}</strong> 字节</p>
    {/if}
    <form class="mt-4 space-y-4" onsubmit={download}>
      {#if source && size > 0 && !playing}
        <fieldset class="grid gap-4 sm:grid-cols-2" disabled={reading}>
          <label class="text-sm">起始偏移（字节，从 0 开始）
            <input class="input mt-2 w-full" type="number" min="0" max={size - 1} step="1" required bind:value={offset} />
          </label>
          <label class="text-sm">长度（字节，最多 32 MiB）
            <input class="input mt-2 w-full" type="number" min="1" max={MAX_S3_READ_BYTES} step="1" required bind:value={length} />
          </label>
        </fieldset>
      {/if}
      <div class="flex flex-wrap gap-3">
        {#if session}
          {#if source && size > 0 && !playing}
            <button class="btn btn-primary btn-sm" type="submit" disabled={reading}>下载指定区间</button>
            {#if pageUrl}
              <button class="btn btn-sm" type="button" disabled={reading} onclick={play}>打开 KRKR 游戏（ZIP）</button>
            {/if}
          {/if}
          <button class="btn btn-sm" type="button" onclick={disconnect}>{playing ? '停止并关闭连接' : '关闭连接'}</button>
        {:else}
          <button class="btn btn-primary btn-sm" type="button" disabled={!available} onclick={connect}>连接 S3 对象</button>
        {/if}
      </div>
    </form>
    {#if message}<p class="mt-3 text-sm" role="status">{message}</p>{/if}
    {#if error}<p class="mt-3 text-sm text-error" role="alert">{error}</p>{/if}
    {#if pageUrl}
      <div class="mt-4" hidden={!playing} bind:this={player}></div>
    {/if}
  </section>
</div>
