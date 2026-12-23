<script lang="ts">
  import { onMount } from 'svelte';
  import { ethornellPatch, saveEthornellPatch, type GameRecord } from '../../lib/platform';

  let { game, onClose }: {
    game: GameRecord;
    onClose: (saved: boolean, count: number) => void;
  } = $props();

  let dialog: HTMLDialogElement;
  let picker: HTMLInputElement;
  let files = $state.raw<readonly File[]>([]);
  let crossArchive = $state<string[]>([]);
  let gbk = $state(false);
  let error = $state('');
  let busy = $state(false);
  let saved = false;

  onMount(() => {
    const patch = ethornellPatch(game);
    files = patch?.files ?? [];
    crossArchive = [...(patch?.crossArchive ?? [])];
    gbk = patch?.gbk ?? false;
    dialog.showModal();
  });

  function addFiles(): void {
    const selected = Array.from(picker.files ?? []);
    picker.value = '';
    if (!selected.length) return;
    // Re-selecting an archive updates its contents and gives it highest priority.
    const names = new Set(selected.map(file => file.name.toLowerCase()));
    crossArchive = crossArchive.filter(name => !names.has(name.toLowerCase()));
    files = [...files.filter(file => !names.has(file.name.toLowerCase())), ...selected];
    error = '';
  }

  function remove(file: File): void {
    files = files.filter(item => item !== file);
    crossArchive = crossArchive.filter(name => name !== file.name);
    error = '';
  }

  function moveLast(index: number): void {
    const ordered = [...files];
    ordered.push(...ordered.splice(index, 1));
    files = ordered;
  }

  async function save(): Promise<void> {
    if (busy) return;
    busy = true;
    error = '';
    try {
      await saveEthornellPatch(game.id, { files, gbk, crossArchive });
      saved = true;
      dialog.close();
    } catch (cause) {
      error = `补丁未保存：${cause instanceof Error ? cause.message : String(cause)}`;
      busy = false;
    }
  }
</script>

<dialog bind:this={dialog} class="modal" aria-labelledby="patch-title"
  oncancel={(event) => { if (busy) event.preventDefault(); }} onclose={() => onClose(saved, files.length)}>
  <div class="modal-box">
    <h2 id="patch-title" class="text-xl font-semibold">管理补丁</h2>
    <p class="mt-1 break-words">{game.title || game.name} · Ethornell / BGI</p>
    <p class="mt-3 text-sm text-base-content/75">
      选择 BGI 原生 .arc 归档（BURIKO ARC20 或 PackFile）。默认只更新同名归档；没有同名归档时，覆盖各归档中的同名资源。
      不支持依赖 Windows EXE、DLL 的专用 CPK 补丁。
    </p>
    <input bind:this={picker} type="file" accept=".arc" multiple hidden disabled={busy} onchange={addFiles} />
    <button type="button" class="btn btn-sm mt-4" disabled={busy} onclick={() => picker.click()}>选择补丁文件</button>
    {#if files.length}
      <ol class="mt-3 space-y-1">
        {#each files as file, index (file)}
          <li class="flex items-center gap-2 rounded-lg bg-base-200 p-2 text-sm">
            <div class="min-w-0 flex-1">
              <span class="break-all">{index + 1}. {file.name}</span>
              <label class="mt-1 flex items-center gap-1 text-xs">
                <input type="checkbox" class="checkbox checkbox-xs" disabled={busy} value={file.name}
                  aria-label={`${file.name} 同名时也跨包覆盖`} bind:group={crossArchive} />
                同名时也跨包覆盖
              </label>
            </div>
            {#if index < files.length - 1}
              <button type="button" class="btn btn-ghost btn-xs" disabled={busy} aria-label={`将 ${file.name} 移至最后`}
                onclick={() => moveLast(index)}>移到最后</button>
            {/if}
            <button type="button" class="btn btn-ghost btn-xs" disabled={busy} aria-label={`移除 ${file.name}`}
              onclick={() => remove(file)}>移除</button>
          </li>
        {/each}
      </ol>
      <p class="mt-2 text-xs text-base-content/70">同一资源有多个补丁时，排在最后的生效。若独立补丁包已放入游戏目录，请为它勾选跨包覆盖。</p>
      <label class="mt-4 flex items-center gap-2 text-sm">
        <input type="checkbox" class="checkbox checkbox-sm" disabled={busy} bind:checked={gbk} />
        剧本文字备用编码使用 GBK（仅在补丁要求时勾选）
      </label>
    {:else}
      <p class="mt-3 text-sm">{ethornellPatch(game) ? '保存后将移除全部手动补丁。' : '尚未选择补丁。'}</p>
    {/if}
    <p class="mt-3 text-sm text-base-content/70">补丁只保存在此浏览器中，下次启动生效，不修改原游戏文件。</p>
    {#if error}<p role="alert" class="alert alert-error mt-3 break-all">{error}</p>{/if}
    <div class="modal-action">
      <form method="dialog"><button class="btn" disabled={busy}>取消</button></form>
      <button type="button" class="btn btn-primary" disabled={busy || (!files.length && !ethornellPatch(game))} onclick={save}>
        {busy ? '正在保存…' : '保存'}
      </button>
    </div>
  </div>
  <form method="dialog" class="modal-backdrop"><button tabindex="-1" aria-label="点击遮罩取消补丁设置" disabled={busy}></button></form>
</dialog>
