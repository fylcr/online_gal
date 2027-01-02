<script lang="ts">
  import { onMount } from 'svelte';
  import { browserSupport, getPlatform, type BrowserSupport } from '../../lib/platform';

  const features: [keyof BrowserSupport, string][] = [
    ['indexedDb', 'IndexedDB'],
    ['fileSystemAccess', '目录访问'],
    ['createImageBitmap', '图像解码'],
    ['decompressionStream', '流式解压'],
    ['audioContext', 'Web Audio'],
    ['offscreenCanvas', '离屏画布'],
    ['webAssembly', 'WebAssembly'],
  ];
  let support = $state<BrowserSupport>();
  let diagnostics = $state<boolean>();
  let saving = $state(false);
  let error = $state('');

  onMount(() => {
    support = browserSupport();
    void getPlatform().loadSettings().then(
      (settings) => { diagnostics = settings.showDiagnostics; },
      () => { error = '无法读取设置，请检查浏览器是否允许本站存储数据。'; },
    );
  });

  async function toggle(event: Event) {
    const input = event.currentTarget as HTMLInputElement;
    saving = true;
    error = '';
    try {
      const saved = await getPlatform().settings.patch({ showDiagnostics: input.checked });
      diagnostics = saved.showDiagnostics;
    } catch {
      input.checked = !!diagnostics;
      error = '诊断设置保存失败，请检查浏览器存储空间和权限。';
    } finally {
      saving = false;
    }
  }
</script>

<div class="space-y-5">
  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <label class="flex cursor-pointer items-center justify-between gap-4 font-bold">
      显示播放诊断
      <input type="checkbox" class="toggle" checked={diagnostics ?? false} disabled={diagnostics === undefined || saving} onchange={toggle} />
    </label>
    <p class="mt-2 text-sm text-base-content/70">下次启动游戏时，在播放器中显示运行时、画面尺寸和运行时长。</p>
    {#if error}<p class="mt-2 text-sm text-error" role="alert">{error}</p>{/if}
  </section>

  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <h2 class="font-bold">浏览器能力</h2>
    {#if support}
      <dl class="mt-2 divide-y divide-base-300 text-sm">
        {#each features as [key, label]}
          <div class="flex justify-between gap-2 py-3 last:pb-0">
            <dt>{label}</dt>
            <dd>{support[key] ? '支持' : '不支持'}</dd>
          </div>
        {/each}
      </dl>
    {/if}
  </section>
</div>
