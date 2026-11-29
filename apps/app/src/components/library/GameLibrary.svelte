<script lang="ts">
  import { onMount, tick } from 'svelte';
  import GameCard from './GameCard.svelte';
  import { FLOATING_MENU_CLASSES } from '../../lib/floating-menu';
  import { emitManagerDiagnostic } from '../../lib/manager-diagnostics';
  import { getPlatform, pickGameDirectory, playBlockReason, type GameRecord } from '../../lib/platform';

  let games = $state<readonly GameRecord[] | null>(null);
  let loadError = $state('');
  let notice = $state('');
  let importError = $state('');
  let importing = $state(false);
  let deleteError = $state('');
  let deleting = $state(false);
  let importDialog: HTMLDialogElement;
  let folderInput: HTMLInputElement;
  let selected = $state<GameRecord | null>(null);
  let menu = $state<{ game: GameRecord; x: number; y: number } | null>(null);
  let menuPanel = $state<HTMLUListElement>();
  let menuButton = $state<HTMLButtonElement>();
  let detailsDialog: HTMLDialogElement;
  let deleteDialog: HTMLDialogElement;
  let deleteCancelButton: HTMLButtonElement;
  let addButton: HTMLButtonElement;
  let actionOrigin: HTMLElement | null = null;

  onMount(() => {
    void reload();
  });

  async function reload(): Promise<void> {
    loadError = '';
    try {
      games = await getPlatform().library.list();
    } catch (error) {
      loadError = `无法读取游戏库：${String(error)}`;
    }
  }

  async function importFolder(files?: readonly File[]): Promise<void> {
    if (importing) return;
    notice = '';
    importError = '';
    importing = true;
    try {
      const platform = getPlatform();
      let result;
      if (files) {
        result = await platform.importFileList(files);
      } else {
        const selection = pickGameDirectory();
        if (!selection) {
          folderInput.click();
          return;
        }
        result = await platform.importDirectory(await selection);
      }
      const { record, replaced } = result;
      const { runtimeName, confidence } = record.detection;
      const detection = runtimeName ? `识别为 ${runtimeName}${confidence === 'low' ? '（低置信度）' : ''}` : '未识别引擎';
      const blocked = runtimeName ? playBlockReason(record) : null;
      notice = `${replaced ? '已更新' : '已添加'}「${record.title || record.name}」。${detection}${blocked ? ` · ${blocked}` : ''}。`;
      await reload();
      importDialog.close();
    } catch (error) {
      if (!(error instanceof DOMException && error.name === 'AbortError')) {
        emitManagerDiagnostic({ code: 'import-failed' });
        importError = `导入失败：${String(error)}`;
      }
    } finally {
      importing = false;
    }
  }

  function onFiles(event: Event): void {
    const input = event.currentTarget as HTMLInputElement;
    const files = Array.from(input.files ?? []);
    input.value = '';
    if (files.length) void importFolder(files);
  }

  function openImport(): void {
    if (!importDialog.open) importDialog.showModal();
  }

  async function openDetails(game: GameRecord, event: MouseEvent): Promise<void> {
    actionOrigin = event.currentTarget as HTMLElement;
    selected = game;
    await tick();
    if (!detailsDialog.open) detailsDialog.showModal();
  }

  async function openMenu(game: GameRecord, event: MouseEvent): Promise<void> {
    event.preventDefault();
    const card = event.currentTarget as HTMLElement;
    actionOrigin = event.target instanceof Element ? event.target.closest('a[href], button') : null;
    actionOrigin ??= card.querySelector('a[href], button');
    menu = { game, x: event.clientX, y: event.clientY };
    await tick();
    if (!menu || !menuPanel || !menuButton) return;
    const { width, height } = menuPanel.getBoundingClientRect();
    menu.x = Math.max(8, Math.min(menu.x, window.innerWidth - width - 8));
    menu.y = Math.max(8, Math.min(menu.y, window.innerHeight - height - 8));
    menuButton.focus({ preventScroll: true });
  }

  function closeMenu(event?: Event): void {
    if (!menu || (event?.type === 'pointerdown' && event.target instanceof Node && menuPanel?.contains(event.target))) return;
    menu = null;
  }

  function onKeydown(event: KeyboardEvent): void {
    if (!menu) return;
    if (event.key === 'Escape') {
      event.preventDefault();
      closeMenu();
      actionOrigin?.focus({ preventScroll: true });
    } else if (event.key === 'Tab') {
      closeMenu();
    }
  }

  function confirmDelete(game: GameRecord): void {
    menu = null;
    if (detailsDialog.open) detailsDialog.close();
    selected = game;
    deleteError = '';
    deleteDialog.showModal();
    deleteCancelButton.focus({ preventScroll: true });
  }

  async function deleteGame(): Promise<void> {
    if (!selected || deleting || !deleteDialog.open) return;
    const game = selected;
    deleting = true;
    deleteError = '';
    try {
      await getPlatform().library.remove(game.id);
      await reload();
      notice = `已从游戏库删除「${game.title || game.name}」。`;
      await tick();
      deleteDialog.close();
      return;
    } catch (error) {
      deleteError = `删除失败，请重试：${String(error)}`;
    } finally {
      deleting = false;
    }
    await tick();
    if (deleteDialog.open) deleteCancelButton.focus({ preventScroll: true });
  }

  function restoreActionFocus(): void {
    selected = null;
    const focusTarget = actionOrigin?.isConnected ? actionOrigin : addButton;
    actionOrigin = null;
    focusTarget?.focus({ preventScroll: true });
  }

  function onDeleteClose(): void {
    deleteError = '';
    restoreActionFocus();
  }
</script>

<svelte:window onpageshow={(event) => { if (event.persisted) void reload(); }} onpointerdown={closeMenu} onkeydown={onKeydown} onresize={closeMenu} onscroll={closeMenu} />

<section aria-label="本地游戏" class="@container">
  <div role="status">{#if notice}<p class="alert alert-info mb-4">{notice}</p>{/if}</div>
  {#if loadError}
    <p role="alert" class="alert alert-error mb-4">{loadError}</p>
    <button class="btn" type="button" onclick={reload}>重试</button>
  {:else if games === null}
    <p class="text-base-content/65" role="status">正在读取游戏库…</p>
  {:else if games.length > 0}
    <ul class="grid grid-cols-2 gap-3 @lg:grid-cols-3 @2xl:grid-cols-4 @4xl:grid-cols-5 @5xl:grid-cols-6 @7xl:grid-cols-7">
      {#each games as game (game.id)}
        <GameCard {game} blocked={playBlockReason(game)} onDetails={(event) => openDetails(game, event)} onMenu={(event) => openMenu(game, event)} />
      {/each}
    </ul>
  {/if}
</section>

<!--
  Empty notice centred on the browser viewport, not on its parent. It sits outside the
  `@container` section because container (layout) containment would become the fixed
  element's containing block.
-->
{#if !loadError && games?.length === 0}
  <div data-empty-library class="pointer-events-none fixed inset-0 grid place-items-center text-center">
    <div>
      <h2 class="text-xl font-semibold">暂无游戏</h2>
      <p class="mt-2 text-base-content/60">游戏库为空</p>
    </div>
  </div>
{/if}

<button bind:this={addButton} data-game-add type="button" aria-label="添加游戏" aria-haspopup="dialog" aria-controls="game-import" onclick={openImport}
  class="site-add-game btn btn-circle btn-primary fixed z-30 size-14 shadow-lg">
  <svg class="size-7" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true">
    <path d="M12 5v14M5 12h14" />
  </svg>
</button>

{#if menu}
  <ul bind:this={menuPanel} data-card-context-menu aria-label="游戏操作" class={`${FLOATING_MENU_CLASSES} fixed z-40 w-52`} style:left="{menu.x}px" style:top="{menu.y}px">
    <li><button bind:this={menuButton} type="button" data-card-context-action onclick={() => menu && confirmDelete(menu.game)}>从游戏库删除</button></li>
  </ul>
{/if}

<dialog id="game-import" bind:this={importDialog} class="modal" aria-labelledby="game-import-heading"
  oncancel={(event) => { if (importing) event.preventDefault(); }} onclose={() => { importError = ''; }}>
  <div class="modal-box">
    <h2 id="game-import-heading" class="text-xl font-semibold">添加游戏</h2>
    <p class="mt-2 text-base-content/70">选择已解压的游戏根目录。浏览器不支持目录授权时，文件将保存在本站的浏览器存储中。</p>
    <input bind:this={folderInput} type="file" webkitdirectory multiple hidden onchange={onFiles} />
    {#if importError}<p role="alert" class="alert alert-error mt-4">{importError}</p>{/if}
    <div class="modal-action">
      <form method="dialog"><button class="btn" disabled={importing}>关闭</button></form>
      <button type="button" class="btn btn-primary" disabled={importing} onclick={() => void importFolder()}>
        {importing ? '正在导入…' : '本地文件夹'}
      </button>
    </div>
  </div>
  <form method="dialog" class="modal-backdrop"><button tabindex="-1" aria-label="点击遮罩关闭添加游戏" disabled={importing}></button></form>
</dialog>

<dialog bind:this={detailsDialog} class="modal" aria-labelledby="details-heading" onclose={() => { if (!deleteDialog.open) restoreActionFocus(); }}>
  {#if selected}
    <div class="modal-box">
      <h2 id="details-heading" class="break-words text-xl font-semibold">{selected.title || selected.name}</h2>
      <p class="mt-2">{selected.detection.runtimeName ?? '未识别引擎'}</p>
      <p class="text-base-content/70">{playBlockReason(selected) ?? '可开始'}</p>
      <div class="modal-action">
        <form method="dialog"><button class="btn">关闭</button></form>
        <button class="btn btn-outline btn-error" type="button" onclick={() => selected && confirmDelete(selected)}>从游戏库删除</button>
      </div>
    </div>
    <form method="dialog" class="modal-backdrop"><button tabindex="-1" aria-label="点击遮罩关闭游戏详情"></button></form>
  {/if}
</dialog>

<dialog bind:this={deleteDialog} class="modal" aria-labelledby="delete-heading" aria-describedby="delete-description"
  oncancel={(event) => { if (deleting) event.preventDefault(); }} onclose={onDeleteClose}>
  <div class="modal-box">
    <h2 id="delete-heading" class="text-xl font-semibold">从游戏库删除</h2>
    <p id="delete-description" class="mt-2 break-words">将从游戏库移除「{selected?.title || selected?.name}」，并删除该游戏在本站的存档。原始游戏文件不会被删除。</p>
    {#if deleteError}<p role="alert" class="alert alert-error mt-4">{deleteError}</p>{/if}
    <div class="modal-action">
      <form method="dialog"><button bind:this={deleteCancelButton} class="btn" disabled={deleting}>取消</button></form>
      <button type="button" class="btn btn-error" disabled={deleting} onclick={deleteGame}>{deleting ? '正在删除…' : '确认删除'}</button>
    </div>
  </div>
  <form method="dialog" class="modal-backdrop"><button tabindex="-1" aria-label="点击遮罩关闭删除确认" disabled={deleting}></button></form>
</dialog>
