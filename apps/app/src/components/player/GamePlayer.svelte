<script lang="ts">
  import { onMount } from 'svelte';
  import { emitManagerDiagnostic } from '../../lib/manager-diagnostics';
  import { ArchivePermissionError, DirectoryPermissionError, getPlatform, pickGameArchive, pickGameDirectory, playBlockReason, startGame, type GameRecord, type Session } from '../../lib/platform';

  let canvas: HTMLCanvasElement;
  let aspect = $state(2);
  let controlsVisible = $state(true);
  let hideControls: number | undefined;
  let record = $state<GameRecord | null>(null);
  let status = $state('正在载入…');
  let error = $state('');
  let playing = $state(false);
  let leaving = $state(false);
  let needsDirectory = $state(false);
  let needsArchive = $state(false);
  let archiveInput: HTMLInputElement;
  let recovering = $state(false);
  let session: Session | null = null;
  let disposed = false;

  onMount(() => {
    // Engines own the backing buffer (including transferred OffscreenCanvas).
    // Only change the display size, never reset the buffer on a window resize.
    const syncAspect = () => {
      if (canvas.width && canvas.height) aspect = canvas.width / canvas.height;
    };
    const observer = new MutationObserver(syncAspect);
    observer.observe(canvas, { attributeFilter: ['width', 'height'] });
    syncAspect();
    void load();
    return () => {
      observer.disconnect();
      dispose();
    };
  });

  function showControls(): void {
    if (!playing) return;
    controlsVisible = true;
    window.clearTimeout(hideControls);
    hideControls = window.setTimeout(() => { controlsVisible = false; }, 2500);
  }

  async function load(): Promise<void> {
    try {
      const id = new URLSearchParams(location.search).get('id');
      record = id ? await getPlatform().library.get(id) : null;
      if (!record) {
        error = '游戏不存在';
        return;
      }
      await play(record);
    } catch (cause) {
      error = `无法读取游戏：${String(cause)}`;
    }
  }

  async function play(game: GameRecord): Promise<void> {
    if (disposed) return;
    error = '';
    needsDirectory = false;
    needsArchive = false;
    status = '正在启动…';
    emitManagerDiagnostic({ code: 'launch-requested' });
    const blocked = playBlockReason(game);
    if (blocked) {
      emitManagerDiagnostic({ code: 'launch-failed' });
      error = blocked;
      return;
    }
    try {
      const instance = await startGame(game, canvas);
      if (disposed) {
        await instance.stop();
        return;
      }
      session = instance;
      playing = true;
      showControls();
      void getPlatform().library.patch(game.id, { lastPlayedAt: Date.now() }).catch(console.error);
    } catch (cause) {
      if (disposed) return;
      emitManagerDiagnostic({ code: 'launch-failed' });
      if (cause instanceof ArchivePermissionError) {
        needsArchive = true;
        const archive = game.source.archive;
        error = archive?.handle
          ? `无法读取压缩包「${archive.name}」。请重新授权或重选原压缩包。`
          : `请选择原压缩包「${archive?.name ?? game.name}」继续。本站没有保存原包副本。`;
        return;
      }
      needsDirectory = cause instanceof DirectoryPermissionError;
      error = needsDirectory ? '无法读取原游戏文件夹。请重新授权或重选游戏根目录。' : `启动失败：${String(cause)}`;
    }
  }

  async function recoverDirectory(reselect: boolean): Promise<void> {
    if (!record || recovering) return;
    recovering = true;
    const game = record;
    try {
      const platform = getPlatform();
      if (reselect) {
        const selection = pickGameDirectory();
        if (!selection) {
          error = '此浏览器无法重选目录句柄。请在支持目录选择的浏览器中恢复授权。';
          return;
        }
        record = await platform.reselectDirectory(game.id, await selection);
      } else if (!(await platform.requestDirectoryPermission(game))) {
        error = '未获得读取权限。你可以重试或重选游戏根目录。';
        return;
      }
      await play(record);
    } catch (cause) {
      if (!(cause instanceof DOMException && cause.name === 'AbortError')) {
        error = `恢复目录失败：${String(cause)}`;
      }
    } finally {
      recovering = false;
    }
  }

  async function recoverArchive(action: 'permission' | 'reselect' | File): Promise<void> {
    if (!record || recovering) return;
    recovering = true;
    const game = record;
    try {
      const platform = getPlatform();
      if (action === 'permission') {
        if (!(await platform.requestArchivePermission(game))) {
          error = '未获得读取权限。你可以重试或重选原压缩包。';
          return;
        }
      } else {
        const selection = action === 'reselect' ? await pickGameArchive(archiveInput) : action;
        if (!selection) return;
        record = await platform.reselectArchive(game.id, selection);
      }
      await play(record);
    } catch (cause) {
      if (!(cause instanceof DOMException && cause.name === 'AbortError')) {
        error = `恢复压缩包失败：${cause instanceof Error ? cause.message : String(cause)}`;
      }
    } finally {
      recovering = false;
    }
  }

  function onArchive(event: Event): void {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (file) void recoverArchive(file);
  }

  function dispose(): void {
    disposed = true;
    window.clearTimeout(hideControls);
    const instance = session;
    session = null;
    void instance?.stop().catch(console.error);
  }

  async function leave(event: MouseEvent): Promise<void> {
    if (event.button !== 0 || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    if (!session) return;
    event.preventDefault();
    if (leaving) return;
    leaving = true;
    const instance = session;
    session = null;
    try {
      await instance.stop();
      const library = getPlatform().library;
      const current = await library.get(instance.gameRecord.id);
      if (current) await library.patch(current.id, { playTimeMs: current.playTimeMs + instance.elapsedMs });
    } catch (cause) {
      console.error(cause);
    } finally {
      location.assign('/');
    }
  }
</script>

<svelte:window onpagehide={dispose} onpageshow={(event) => { if (event.persisted) location.reload(); }} />

<div class="relative flex h-dvh flex-col overflow-hidden bg-neutral text-neutral-content">
  <header
    class="pointer-events-none z-10 flex items-center justify-between gap-4 bg-neutral/80 pt-[calc(env(safe-area-inset-top)+0.5rem)] pr-[max(env(safe-area-inset-right),1rem)] pb-2 pl-[max(env(safe-area-inset-left),1rem)] transition-opacity focus-within:opacity-100 motion-reduce:transition-none"
    class:absolute={playing}
    class:inset-x-0={playing}
    class:opacity-0={!controlsVisible}
  >
    <a
      href="/" class="btn btn-sm shrink-0 focus:pointer-events-auto" class:pointer-events-auto={controlsVisible}
      onpointerenter={showControls} onclick={leave} aria-disabled={leaving}
    >返回游戏库</a>
    {#if record}<h1 class="truncate text-sm font-medium">{record.title || record.name}</h1>{/if}
  </header>
  {#if !controlsVisible}
    <button
      type="button" aria-label="显示播放控制栏" onclick={showControls}
      class="absolute top-[env(safe-area-inset-top)] left-1/2 z-10 grid h-6 w-12 -translate-x-1/2 place-items-center rounded-b-lg bg-black/40 text-white/70 hover:bg-black/70 hover:text-white"
    >
      <span class="h-1 w-6 rounded-full bg-current"></span>
    </button>
  {/if}
  <main class="relative isolate grid min-h-0 flex-1 place-items-center overflow-hidden bg-black text-white">
    <!-- The wrapper also sizes sibling movie layers. Embedded players own their
         own aspect ratio and must not be constrained by the unused canvas. -->
    <div class="relative has-[iframe]:size-full">
      <canvas bind:this={canvas} tabindex="0" aria-label="游戏画面" class="block h-auto touch-none"
        style:width="min(100dvw, {100 * aspect}dvh)" class:invisible={!playing}></canvas>
    </div>
    {#if !playing}
      <div class="absolute inset-0 grid place-items-center px-4 text-center">
        {#if error}
          <div class="max-w-prose break-words">
            <p role="alert">{error}</p>
            {#if needsArchive}
              <input bind:this={archiveInput} type="file" accept=".zip,.7z,.rar" hidden onchange={onArchive} />
              <div class="mt-4 flex flex-wrap justify-center gap-2">
                {#if record?.source.archive?.handle}
                  <button type="button" class="btn btn-primary" disabled={recovering} onclick={() => recoverArchive('permission')}>重新授权</button>
                {/if}
                <button type="button" class="btn" disabled={recovering} onclick={() => recoverArchive('reselect')}>重选压缩包</button>
              </div>
            {:else if needsDirectory}
              <div class="mt-4 flex flex-wrap justify-center gap-2">
                <button type="button" class="btn btn-primary" disabled={recovering} onclick={() => recoverDirectory(false)}>重新授权</button>
                <button type="button" class="btn" disabled={recovering} onclick={() => recoverDirectory(true)}>重选文件夹</button>
              </div>
            {/if}
          </div>
        {:else}
          <p role="status">{status}</p>
        {/if}
      </div>
    {/if}
  </main>
</div>
