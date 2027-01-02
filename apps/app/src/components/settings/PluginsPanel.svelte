<script lang="ts">
  import { onMount } from 'svelte';
  import { plugins, channelLabels, type Channel, type InstalledPlugin, type KernelStatus } from '../../lib/plugins';

  const attestations = { verified: '已验证', unverified: '未验证', revoked: '已吊销' };
  let kernel = $state.raw<KernelStatus>();
  let choices = $state.raw<Awaited<ReturnType<typeof plugins.managerChoices>>>();
  let source = $state('');
  let busy = $state(false);
  let message = $state('');
  let error = $state('');

  onMount(() => {
    const refresh = () => void run();
    refresh();
    // The first static visit can render before the worker claims this page.
    navigator.serviceWorker?.addEventListener('controllerchange', refresh);
    return () => navigator.serviceWorker?.removeEventListener('controllerchange', refresh);
  });

  async function run(action?: () => Promise<string | void>) {
    if (busy) return;
    busy = true;
    message = '';
    error = '';
    try {
      if (action) {
        const result = await action();
        // Reset unregisters the worker and navigates away. Do not query it again.
        if (result === undefined) return;
        message = result;
      }
      kernel = await plugins.state();
      if (!action) {
        // The installed list and recovery controls must also work offline.
        void plugins.managerChoices(kernel.defaultManager).then(
          (options) => { choices = options; },
          () => { choices = []; },
        );
      }
    } catch (cause) {
      error = cause instanceof Error ? cause.message : String(cause);
    } finally {
      busy = false;
    }
  }

  function install(event: SubmitEvent) {
    event.preventDefault();
    const ref = source.trim();
    if (!ref || (ref.startsWith('github:') && !confirm(`第三方插件可在本站运行代码，并读写游戏库和存档。仅安装你信任的来源：\n${ref}\n继续安装？`))) return;
    void run(async () => {
      const { plugin } = await plugins.install(ref);
      source = '';
      return `已安装 ${plugin.name} ${plugin.version}`;
    });
  }

  function uninstall(plugin: InstalledPlugin) {
    if (!confirm(`确定卸载 ${plugin.name}（${plugin.id}）？`)) return;
    void run(async () => {
      await plugins.uninstall(plugin.id);
      return `已卸载 ${plugin.name}`;
    });
  }

  function activate(plugin: InstalledPlugin) {
    if (!confirm(`将由 ${plugin.name}（${plugin.source}）接管本站页面。确定切换？`)) return;
    void run(async () => {
      await plugins.activate(plugin.id);
      return `已切换到 ${plugin.name}，打开管理器后生效。`;
    });
  }

  async function update() {
    const { updated, failed } = await plugins.update();
    error = failed.map(({ id, code, message }) => `${id}（${code}）：${message}`).join('\n');
    return updated.length ? `已更新：${updated.join('、')}` : failed.length ? '部分插件检查失败。' : '没有可自动安装的更新。';
  }

  function selectManager(channel?: Channel) {
    const id = kernel?.defaultManager;
    if (!id || !confirm('请先保存并退出游戏。确定安装并启用选定的官方管理器？')) return;
    void run(async () => {
      const { plugin } = await plugins.install(`official:${id}`, true, channel);
      return `已启用 ${plugin.name} ${plugin.version}，打开管理器后生效。`;
    });
  }

  function reset() {
    if (!confirm('确定清除全部已安装的插件（包括管理器）并注销插件系统？完成后将返回首页。')) return;
    void run(plugins.reset);
  }
</script>

<div class="space-y-5 [overflow-wrap:anywhere]" aria-busy={busy}>
  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <div class="flex flex-wrap items-center justify-between gap-3">
      <h2 class="font-bold">插件系统{#if kernel} · {kernel.kernelVersion}{/if}</h2>
      <button class="btn btn-sm" disabled={busy} onclick={() => run()}>刷新</button>
    </div>
    {#if kernel}
      <p class="mt-2 text-sm">当前管理器：{kernel.activeManager ?? '无'}</p>
      <p class="mt-1 text-sm text-base-content/70">上次检查：{kernel.lastUpdateCheck ? new Date(kernel.lastUpdateCheck).toLocaleString('zh-CN') : '尚未检查'}</p>
      <div class="mt-4 flex flex-wrap gap-3">
        <button class="btn btn-sm" disabled={busy} onclick={() => run(update)}>检查官方更新</button>
        <a class="btn btn-sm" href="/" target="_blank" rel="noopener" data-no-swup>打开管理器</a>
      </div>
    {/if}
    <p class="mt-2 text-sm" role="status">{busy ? '正在处理…' : message}</p>
    {#if error}<p class="mt-2 whitespace-pre-line text-sm text-error" role="alert">{error}</p>{/if}
  </section>

  {#if kernel}
    <section class="rounded-2xl bg-base-200 px-6 py-5">
      <h2 class="font-bold">已安装（{kernel.plugins.length}）</h2>
      <ul class="divide-y divide-base-300">
        {#each kernel.plugins as plugin (plugin.id)}
          <li class="flex flex-wrap items-center justify-between gap-3 py-4 last:pb-0">
            <div class="min-w-0">
              <p class="font-medium">{plugin.name} <span class="text-sm">{plugin.version}</span></p>
              <p class="text-sm text-base-content/70">{plugin.id} · {plugin.source}</p>
              {#if plugin.channel}<p class="text-sm">频道：{channelLabels[plugin.channel]}{plugin.channelPinned ? '（手动）' : ''}</p>{/if}
              {#if plugin.attestation}<p class="text-sm">来源证明：{attestations[plugin.attestation]}</p>{/if}
            </div>
            {#if plugin.active}
              <span class="badge badge-neutral">当前管理器</span>
            {:else}
              <div class="flex flex-wrap gap-2">
                {#if plugin.role === 'manager'}
                  <button class="btn btn-sm" disabled={busy} onclick={() => activate(plugin)}>设为管理器</button>
                {/if}
                <button class="btn btn-sm" disabled={busy} onclick={() => uninstall(plugin)}>卸载</button>
              </div>
            {/if}
          </li>
        {:else}
          <li class="mt-2 text-sm">尚未安装插件。</li>
        {/each}
      </ul>
    </section>

    <section class="rounded-2xl bg-base-200 px-6 py-5">
      <h2 class="font-bold">官方版本</h2>
      <p class="mt-2 text-sm text-base-content/70">默认优先使用正式版，其次是 Beta、Alpha。手动选择的预览版本不会自动更新，需要再次选择该频道才能升级。</p>
      {#if choices?.length}
        <div class="mt-4 flex flex-wrap gap-3">
          {#each choices as choice}
            <button class="btn btn-sm h-auto min-h-8 whitespace-normal" disabled={busy} onclick={() => selectManager(choice.channel)}>{choice.label}</button>
          {/each}
        </div>
      {:else}
        <p class="mt-2 text-sm">{choices ? '暂时无法读取可选版本，请联网后刷新。' : '正在读取可选版本…'}</p>
      {/if}
    </section>

    <form class="rounded-2xl bg-base-200 px-6 py-5" onsubmit={install}>
      <label for="plugin-source" class="font-bold">安装插件</label>
      <p class="mt-2 text-sm text-base-content/70">输入 official:插件ID 或 github:所有者/仓库@标签。第三方插件需手动更新。</p>
      <div class="mt-4 flex flex-wrap items-center gap-2">
        <input id="plugin-source" class="input min-w-0 flex-1" placeholder="github:owner/repo@tag" bind:value={source} disabled={busy} required spellcheck="false" />
        <button class="btn btn-primary" disabled={busy || !source.trim()}>安装</button>
      </div>
    </form>

    <section class="rounded-2xl bg-base-200 px-6 py-5">
      <h2 class="font-bold">恢复与重置</h2>
      <p class="mt-2 text-sm text-base-content/70">管理器无法打开时，可直接访问 <a href="/__kernel/" class="link" data-no-swup>/__kernel/</a> 恢复。</p>
      <div class="mt-4 flex flex-wrap gap-3">
        <button class="btn btn-sm btn-outline btn-error" disabled={busy} onclick={reset}>清除全部插件并重置</button>
      </div>
    </section>
  {/if}
</div>
