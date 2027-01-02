<script lang="ts">
  import { onMount } from 'svelte';
  import { getPlatform, type GameRecord } from '../../lib/platform';

  let picker = $state<HTMLInputElement>();
  let games = $state.raw<readonly GameRecord[]>();
  let gameId = $state('');
  let game = $derived(games?.find((entry) => entry.id === gameId));
  let usage = $state<StorageEstimate>();
  let busy = $state(false);
  let message = $state('');
  let error = $state('');

  function size(bytes: number) {
    return bytes >= 1024 ** 3
      ? `${(bytes / 1024 ** 3).toFixed(1)} GiB`
      : `${(bytes / 1024 ** 2).toFixed(1)} MiB`;
  }

  async function estimate() {
    try {
      usage = await navigator.storage?.estimate?.();
    } catch {
      usage = undefined;
    }
  }

  onMount(() => {
    void estimate();
    void getPlatform().library.list().then((records) => {
      games = records;
      gameId = records[0]?.id ?? '';
    }).catch(() => { error = '无法读取本地游戏库，请检查本站存储权限。'; });
  });

  async function backup() {
    if (!game || busy) return;
    busy = true;
    message = error = '';
    try {
      const json = await getPlatform().saves.exportAll(game.id);
      const link = document.createElement('a');
      link.download = `${game.name}-存档.json`;
      link.href = URL.createObjectURL(new Blob([json], { type: 'application/json' }));
      link.click();
      setTimeout(() => URL.revokeObjectURL(link.href), 1000);
      message = '已生成平台存档备份。';
    } catch (cause) {
      error = cause instanceof Error ? cause.message : '存档导出失败，请检查本站存储权限。';
    } finally {
      busy = false;
    }
  }

  async function restore(event: Event) {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (!file || !game || busy) return;
    if (!confirm(`将「${file.name}」导入「${game.title || game.name}」？请确认是同一游戏的备份。同名文件和同编号存档将被覆盖。`)) return;
    busy = true;
    message = error = '';
    try {
      await getPlatform().saves.importAll(game.id, await file.text());
      message = '已合并平台存档。';
    } catch (cause) {
      error = cause instanceof SyntaxError ? '无法解析备份，请选择有效的 JSON 文件。' : `导入失败：${String(cause)}`;
    } finally {
      busy = false;
      void estimate();
    }
  }
</script>

<div class="space-y-5">
  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <h2 class="font-bold">本地存储</h2>
    <dl class="mt-3 space-y-2 text-sm">
      <div class="flex justify-between gap-3">
        <dt>游戏库</dt>
        <dd>{games ? `${games.length} 款游戏` : '—'}</dd>
      </div>
      <div class="flex flex-wrap justify-between gap-3">
        <dt>本站已用 / 配额</dt>
        <dd>{usage?.usage != null && usage.quota != null ? `${size(usage.usage)} / ${size(usage.quota)}` : '无法估算'}</dd>
      </div>
    </dl>
    <p class="mt-3 text-sm text-base-content/70">浏览器估算的用量包括游戏库、存档和缓存，不含原始游戏文件夹。清除站点数据前请先备份。</p>
    <a class="btn btn-sm mt-4" href="/library">管理游戏库</a>
  </section>

  <section class="rounded-2xl bg-base-200 px-6 py-5">
    <h2 class="font-bold">平台存档</h2>
    <p class="mt-2 text-sm text-base-content/70">仅备份平台存档槽和写入平台的游戏文件，不含游戏本体或引擎独立存储的数据。请先退出游戏，再导入或导出。仅导入可信的备份。</p>
    {#if games?.length}
      <label class="mt-4 block text-sm" for="save-game">选择游戏</label>
      <select class="select mt-2 w-full" id="save-game" bind:value={gameId} disabled={busy} onchange={() => { message = error = ''; }}>
        {#each games as entry (entry.id)}
          <option value={entry.id}>{entry.title || entry.name}</option>
        {/each}
      </select>
      <div class="mt-4 flex flex-wrap gap-3">
        <button class="btn btn-sm" disabled={busy || !game} onclick={backup}>导出存档</button>
        <input type="file" hidden accept=".json,application/json" bind:this={picker} onchange={restore} />
        <button class="btn btn-sm" disabled={busy || !game} onclick={() => picker?.click()}>导入存档</button>
      </div>
    {:else if games}
      <p class="mt-4 text-sm">游戏库为空，请先导入游戏。</p>
    {/if}
    {#if busy || message}<p role="status" class="mt-3 text-sm">{busy ? '正在处理…' : message}</p>{/if}
    {#if error}<p role="alert" class="mt-3 text-sm text-error break-words">{error}</p>{/if}
  </section>
</div>
