<script lang="ts">
  import { onMount, tick } from 'svelte';
  import { openRequestedImport } from '../../lib/home-onboarding';
  import GameCard from './GameCard.svelte';
  import OnlinegalScriptHint from '../OnlinegalScriptHint.svelte';
  import EthornellPatchDialog from './EthornellPatchDialog.svelte';
  import { FLOATING_MENU_CLASSES } from '../../lib/floating-menu';
  import { emitManagerDiagnostic } from '../../lib/manager-diagnostics';
  import { ArchiveConnectionError, getPlatform, hasArchiveHandles, isArchivePasswordError, isEthornell, pickGameArchive, pickGameDirectory, playBlockReason, type GameRecord } from '../../lib/platform';

  let games = $state<readonly GameRecord[] | null>(null);
  let loadError = $state('');
  let notice = $state('');
  let importError = $state('');
  let linkFailure = $state<'notice' | 'dialog'>();
  let importing = $state(false);
  let archiveUrl = $state('');
  let archivePassword = $state('');
  let retryGame = $state<GameRecord>();
  let linkRequest = $state<AbortController>();
  let deleteError = $state('');
  let deleting = $state(false);
  let importDialog: HTMLDialogElement;
  let folderInput: HTMLInputElement;
  let archiveInput: HTMLInputElement;
  let partsInput: HTMLInputElement;
  let archiveRetryId: string | undefined;
  let selected = $state<GameRecord | null>(null);
  let patchGame = $state<GameRecord | null>(null);
  let menu = $state<{ game: GameRecord; x: number; y: number } | null>(null);
  let menuPanel = $state<HTMLUListElement>();
  let menuButton = $state<HTMLButtonElement>();
  let deleteDialog: HTMLDialogElement;
  let deleteCancelButton: HTMLButtonElement;
  let librarySection: HTMLElement;
  let actionOrigin: HTMLElement | null = null;

  onMount(() => {
    void reload();
    openRequestedImport(importDialog);
  });

  async function reload(): Promise<void> {
    loadError = '';
    try {
      games = await getPlatform().library.list();
    } catch (error) {
      loadError = `无法读取游戏库：${String(error)}`;
    }
  }

  function retryArchive(game: GameRecord): void {
    if (game.source.encrypted) {
      retryGame = game;
      importDialog.showModal();
    } else if (game.source.kind === 'remote-archive') {
      void importGame('link', undefined, game.id);
    } else {
      void importGame(game.source.archive?.parts?.length ? 'parts' : 'archive', undefined, game.id);
    }
  }

  async function importGame(kind: 'folder' | 'archive' | 'parts' | 'link', files?: readonly File[], retryId = retryGame?.id): Promise<void> {
    if (importing) return;
    notice = '';
    importError = '';
    linkFailure = undefined;
    importing = true;
    try {
      const platform = getPlatform();
      let result;
      if (kind === 'link') {
        linkRequest = new AbortController();
        result = retryId
          ? await platform.library.retryLink(retryId, linkRequest.signal, archivePassword || undefined)
          : await platform.importArchiveUrl(archiveUrl, linkRequest.signal, archivePassword || undefined);
      } else if (kind === 'archive' || kind === 'parts') {
        // The input fallback delivers its selection in a separate change event.
        if (!files) archiveRetryId = retryId;
        const input = kind === 'parts' ? partsInput : archiveInput;
        const archive = files ? (input.multiple ? files : files[0]) : await pickGameArchive(input);
        if (!archive) return;
        archiveRetryId = undefined;
        result = retryId
          ? await platform.library.retryArchive(retryId, archive, archivePassword || undefined)
          : await platform.importArchive(archive, archivePassword || undefined);
      } else if (files) {
        result = await platform.importFileList(files);
      } else {
        const selection = pickGameDirectory();
        if (!selection) {
          folderInput.click();
          return;
        }
        result = await platform.importDirectory(await selection);
      }
      archivePassword = '';
      const { record, replaced } = result;
      const records = result.records ?? [record];
      const { runtimeName, confidence } = record.detection;
      const detection = runtimeName ? `识别为 ${runtimeName}${confidence === 'low' ? '（低置信度）' : ''}` : '未识别引擎';
      const blocked = runtimeName ? playBlockReason(record) : null;
      notice = records.length > 1
        ? `发现 ${records.length} 个游戏：${records.map(game => game.title || game.name).join('、')}。`
        : `${replaced ? '已更新' : '已添加'}「${record.title || record.name}」。${detection}${blocked ? ` · ${blocked}` : ''}。`;
      if (!runtimeName) {
        notice += '请检查游戏入口，或直接选择包含入口文件的游戏目录。';
      } else if (record.source.kind === 'archive' && !hasArchiveHandles(record)) {
        notice += record.source.archive?.parts?.length
          ? '此浏览器无法保留文件授权，启动时请重新选择原压缩包的全部分卷。'
          : '此浏览器无法保留文件授权，启动时请重新选择原压缩包。';
      }
      await reload();
      importDialog.close();
    } catch (error) {
      if (!(error instanceof DOMException && error.name === 'AbortError')) {
        emitManagerDiagnostic({ code: 'import-failed' });
        if (retryId && !retryGame && isArchivePasswordError(error)) {
          retryGame = games?.find(game => game.id === retryId);
          if (retryGame) importDialog.showModal();
        }
        const message = archivePassword && String(error).includes(archivePassword) ? '请检查压缩包和密码后重试。' : String(error);
        const outsideDialog = retryId && !retryGame;
        if (kind === 'link' && error instanceof ArchiveConnectionError) {
          linkFailure = outsideDialog ? 'notice' : 'dialog';
        }
        if (outsideDialog) notice = `重新识别失败：${message}`;
        else importError = `${retryId ? '重新识别' : '导入'}失败：${message}`;
      }
    } finally {
      linkRequest = undefined;
      importing = false;
    }
  }

  function onFiles(event: Event): void {
    const input = event.currentTarget as HTMLInputElement;
    const files = Array.from(input.files ?? []);
    input.value = '';
    if (!files.length) return;
    if (input === archiveInput || input === partsInput) void importGame(input === partsInput ? 'parts' : 'archive', files, archiveRetryId);
    else void importGame('folder', files);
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
      const buttons = menuPanel?.querySelectorAll('button');
      if (buttons && event.target === buttons[event.shiftKey ? 0 : buttons.length - 1]) closeMenu();
    }
  }

  function managePatches(game: GameRecord, origin?: HTMLElement): void {
    if (origin) actionOrigin = origin;
    menu = null;
    patchGame = game;
  }

  async function onPatchClose(saved: boolean, count: number): Promise<void> {
    const game = patchGame;
    patchGame = null;
    if (game && saved) {
      const name = game.title || game.name;
      linkFailure = undefined;
      notice = count ? `已为「${name}」保存 ${count} 个补丁，下次启动生效。` : `已移除「${name}」的手动补丁。`;
      await reload();
    }
    await tick();
    restoreFocus();
  }

  function confirmDelete(game: GameRecord): void {
    menu = null;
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
      linkFailure = undefined;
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

  function onDeleteClose(): void {
    selected = null;
    deleteError = '';
    restoreFocus();
  }

  function restoreFocus(): void {
    const focusTarget = actionOrigin?.isConnected ? actionOrigin : librarySection;
    actionOrigin = null;
    focusTarget?.focus({ preventScroll: true });
  }
</script>

<svelte:window onpagehide={() => { archivePassword = ''; }} onpageshow={(event) => { if (event.persisted) void reload(); }} onpointerdown={closeMenu} onkeydown={onKeydown} onresize={closeMenu} onscroll={closeMenu} />

<section bind:this={librarySection} aria-label="本地游戏" tabindex="-1" class="@container">
  <div role="status">{#if notice}<p class="alert alert-info mb-4">{notice}</p>{/if}</div>
  {#if linkFailure === 'notice'}<OnlinegalScriptHint />{/if}
  {#if loadError}
    <p role="alert" class="alert alert-error mb-4">{loadError}</p>
    <button class="btn" type="button" onclick={reload}>重试</button>
  {:else if games === null}
    <p class="text-base-content/65" role="status">正在读取游戏库…</p>
  {:else if games.length > 0}
    <ul class="grid grid-cols-2 gap-3 @lg:grid-cols-3 @2xl:grid-cols-4 @4xl:grid-cols-5 @5xl:grid-cols-6 @7xl:grid-cols-7">
      {#each games as game (game.id)}
        <GameCard {game} blocked={playBlockReason(game)} onMenu={(event) => openMenu(game, event)}
          onRetry={(game.source.kind === 'archive' || game.source.kind === 'remote-archive') && game.detection.runtimeId === null && !game.config.forcedRuntimeId
            ? () => retryArchive(game) : undefined} busy={importing}
          onPatch={isEthornell(game) ? (origin) => managePatches(game, origin) : undefined} />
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

{#if menu}
  <ul bind:this={menuPanel} data-card-context-menu aria-label="游戏操作" class={`${FLOATING_MENU_CLASSES} fixed z-40 w-52`} style:left="{menu.x}px" style:top="{menu.y}px">
    <li><button bind:this={menuButton} type="button" data-card-context-action onclick={() => menu && confirmDelete(menu.game)}>从游戏库删除</button></li>
    {#if isEthornell(menu.game)}
      <li><button type="button" onclick={() => menu && managePatches(menu.game)}>管理补丁</button></li>
    {/if}
  </ul>
{/if}

{#if patchGame}
  <EthornellPatchDialog game={patchGame} onClose={onPatchClose} />
{/if}

<dialog id="game-import" bind:this={importDialog} class="modal" aria-labelledby="game-import-heading"
  oncancel={(event) => { if (importing) { event.preventDefault(); linkRequest?.abort(); } }}
  onclose={() => { importError = ''; archiveUrl = ''; archivePassword = ''; retryGame = undefined; archiveRetryId = undefined; }}>
  <div class="modal-box">
    <h2 id="game-import-heading" class="text-xl font-semibold">{retryGame ? '重新识别' : '添加游戏'}</h2>
    {#if retryGame}
      <p class="mt-2 break-words">请输入「{retryGame.title || retryGame.name}」的密码{#if retryGame.source.kind === 'archive'}，再选择{retryGame.source.archive?.parts?.length ? '原压缩包的全部分卷' : '原压缩包'}{/if}。</p>
    {:else}
      <p class="mt-2 text-base-content/70">选择游戏根目录，或直接导入 ZIP、7z、RAR 压缩包。若入口不在当前目录，会在单一文件夹链中最多下钻 5 层，并在未识别时扫描一层子目录；找到多个游戏会分别添加。</p>
      {#if import.meta.env.ONLINE_GAL_ALPHA_DISPLAY}
        <p class="mt-2 text-sm text-base-content/70">支持 ONScripter、KiriKiri，以及实验性的 CatSystem2、Ethornell / BGI、Ren’Py 和 Artemis B294。CatSystem2 请选择包含游戏程序与 .int 文件的完整安装目录；BGI 请选择含 system.arc 的根目录，无需另选字体。</p>
        <p class="mt-2 text-sm text-base-content/70">Artemis B294 请选择含 root.pfs、artemis.data 或 system.ini 和脚本的游戏目录。仅支持游戏内存档，不支持平台快照。</p>
        <p class="mt-2 text-sm text-base-content/70">Ren’Py 请选择含 game、renpy 和启动器的完整目录，不用解包 .rpa。仅打开可信游戏；退出前请导出存档，本版不会自动保留。</p>
      {/if}
      <p class="mt-2 text-sm text-base-content/70">本地压缩包按需读取，不复制原包。使用「本地分卷」时，请一次选齐全部分卷。请保留原文件；浏览器无法保留授权时，启动游戏需重选原包。固实包跳读可能较慢，建议优先使用 ZIP。浏览器不支持目录授权时，文件夹中的文件仍会保存到本站。</p>
    {/if}
    <input bind:this={archiveInput} type="file" accept=".zip,.7z,.rar" hidden onchange={onFiles} />
    <input bind:this={partsInput} type="file" multiple hidden onchange={onFiles} />
    <input bind:this={folderInput} type="file" webkitdirectory multiple hidden onchange={onFiles} />
    <div class="mt-4 space-y-2 border-t border-base-300 pt-4">
      <label for="game-archive-password" class="font-medium">压缩包密码</label>
      <input id="game-archive-password" class="input w-full" type="password" autocomplete="off"
        aria-describedby="game-password-info" bind:value={archivePassword} disabled={importing} />
      <p id="game-password-info" class="text-sm text-base-content/70">{retryGame ? '' : '可选，适用于本地压缩包、分卷和直链。'}本站不保存密码，启动时需重新输入。</p>
    </div>
    {#if !retryGame}
      <form class="mt-4 space-y-2" novalidate onsubmit={(event) => { event.preventDefault(); void importGame('link'); }}>
        <label for="game-archive-url" class="font-medium">压缩包直链</label>
        <div class="flex flex-wrap items-start gap-2">
          <textarea id="game-archive-url" class="textarea min-w-0 flex-1 basis-44" rows="2"
            placeholder="https://example.com/game.zip" autocomplete="off" spellcheck="false" autocapitalize="off"
            aria-describedby="game-link-info" bind:value={archiveUrl} disabled={importing}></textarea>
          {#if linkRequest}
            <button type="button" class="btn" onclick={() => linkRequest?.abort()}>取消读取</button>
          {:else}
            <button type="submit" class="btn" disabled={importing || !archiveUrl.trim()}>从直链添加</button>
          {/if}
        </div>
        <p id="game-link-info" class="text-sm text-base-content/70">
          每行一个下载链接。分卷请填全，链接路径需保留原分卷文件名。仅使用可信直链，优先选 ZIP。服务器需支持分段读取（Range）并允许跨域访问。完整链接（含参数）会保存在本机浏览器，启动时需联网。
        </p>
      </form>
    {/if}
    {#if importError}
      <p role="alert" class="alert alert-error mt-4">{importError}</p>
      {#if linkFailure === 'dialog'}<OnlinegalScriptHint />{/if}
    {/if}
    <div class="modal-action flex-wrap gap-y-2">
      <form method="dialog"><button class="btn" disabled={importing}>关闭</button></form>
      {#if !retryGame || retryGame.source.archive?.parts?.length}
        <button type="button" class="btn" disabled={importing || (!!retryGame && !archivePassword)} onclick={() => void importGame('parts')}>本地分卷</button>
      {/if}
      {#if retryGame?.source.kind === 'remote-archive'}
        <button type="button" class="btn btn-primary" disabled={importing || !archivePassword} onclick={() => void importGame('link')}>重新识别直链</button>
      {:else if !retryGame?.source.archive?.parts?.length}
        <button type="button" class="btn" disabled={importing || (!!retryGame && !archivePassword)} onclick={() => void importGame('archive')}>本地压缩包</button>
      {/if}
      {#if !retryGame}
        <button type="button" class="btn btn-primary" disabled={importing} onclick={() => void importGame('folder')}>
          {importing && !linkRequest ? '正在导入…' : '本地文件夹'}
        </button>
      {/if}
    </div>
  </div>
  <form method="dialog" class="modal-backdrop"><button tabindex="-1" aria-label="点击遮罩关闭添加游戏" disabled={importing}></button></form>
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
