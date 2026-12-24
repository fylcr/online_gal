<script lang="ts">
  import { ethornellPatch, formatPlayTime, relativeTime, type GameRecord } from '../../lib/platform';

  let { game, blocked, onMenu, onPatch, onRetry, busy }: {
    game: GameRecord;
    blocked: string | null;
    onMenu: (event: MouseEvent) => void;
    onPatch?: (origin: HTMLElement) => void;
    onRetry?: () => void;
    busy?: boolean;
  } = $props();
  const name = $derived(game.title || game.name);
  const patchCount = $derived(ethornellPatch(game)?.files.length ?? 0);

  // No editor for these yet, so absent values fall back: duration from play time (a dash
  // when never played), status from whether the game has been played at all.
  const duration = $derived(formatPlayTime(game.playTimeMs));
  const lastPlayed = $derived(relativeTime(game.lastPlayedAt));
  const status = $derived(
    ({ unplayed: '未玩', playing: '在玩', completed: '完成' } as const)[
      game.playStatus ?? (game.playTimeMs > 0 ? 'playing' : 'unplayed')
    ],
  );

  // The top gap depends on how many lines the title actually takes, which CSS cannot
  // measure. The title is auto-height (20px per line) and line-clamped to two, so the
  // rendered height divided by the line height is the line count.
  let titleEl = $state<HTMLElement>();
  let oneLineTitle = $state(true);
  $effect(() => {
    const el = titleEl;
    if (!el) return;
    const measure = () => {
      const lineHeight = parseFloat(getComputedStyle(el).lineHeight) || 20;
      oneLineTitle = Math.round(el.clientHeight / lineHeight) <= 1;
    };
    measure();
    const observer = new ResizeObserver(measure);
    observer.observe(el);
    return () => observer.disconnect();
  });
  const titleGap = $derived(oneLineTitle ? 'calc(100cqh / 6)' : 'calc(100cqh / 12)');
</script>

{#snippet cover()}
  <figure class="relative aspect-[5/7] overflow-hidden bg-base-300">
    {#if game.cover}
      <img src={game.cover} alt="" loading="lazy" class="absolute inset-0 size-full object-cover" />
    {:else}
      <span aria-hidden="true" class="text-6xl font-bold text-base-content/25">{Array.from(name)[0]}</span>
    {/if}
    {#if blocked}
      <div class="absolute inset-0 flex flex-col items-center justify-center gap-2 bg-base-100/60 p-2">
        <span class="rounded-xl bg-base-content px-3 py-1 text-center text-xs text-base-100">{blocked}</span>
        {#if onRetry}
          <button type="button" class="btn btn-sm" disabled={busy} aria-label={`重新识别 ${name}`}
            title={game.source.kind === 'remote-archive' ? '从原直链重新识别' : '选择原压缩包重新识别'} onclick={onRetry}>重新识别</button>
        {/if}
      </div>
    {:else}
      <span class="absolute top-2 left-2 rounded-full bg-base-100/90 px-2 py-0.5 text-xs font-medium tabular-nums">
        {duration}
      </span>
      <span class="absolute right-2 bottom-2 rounded-full bg-base-100/90 px-2 py-0.5 text-xs tabular-nums">
        {lastPlayed}
      </span>
    {/if}
  </figure>
  <!--
    Text box: fixed H = 4.2rem, so cqh is definite and every card has the same total height.
    A 2-line title already fills the box exactly: H/12 + 40 + 16 + H/12 = H (title 2.5rem + the
    1rem bottom row, H = 3.5rem * 12/10). A 1-line title would leave a void under it, so its top
    gap is H/6 instead. Bottom gap stays H/12, left/right stay W/12. Font sizes and line heights are
    unchanged. The bottom row holds developer (left) and play status (right).
  -->
  <div class="h-[4.2rem] [container-type:size]">
    <div class="flex size-full flex-col justify-between" style={`padding: ${titleGap} calc(100cqw / 12) calc(100cqh / 12);`}>
      <h2 bind:this={titleEl} class="line-clamp-2 shrink-0 text-sm leading-5 font-medium">{name}</h2>
      <div class="flex items-center justify-between gap-2">
        <p class="min-w-0 truncate text-xs leading-4 text-base-content/65">{game.developer ?? ''}</p>
        <span class="shrink-0 text-xs leading-4 text-base-content/65">{game.source.kind === 'remote-archive' ? '直链 · ' : ''}{status}</span>
      </div>
    </div>
  </div>
{/snippet}

<!-- Right-click opens the card menu; touch long-press is not implemented. -->
<li oncontextmenu={onMenu} class="card relative min-w-0 overflow-hidden rounded-2xl bg-base-200">
  {#if blocked}
    <div>{@render cover()}</div>
  {:else}
    <a href={`/play?id=${encodeURIComponent(game.id)}`} aria-label={`开始 ${name}`} class="block hover:text-primary focus-visible:outline-offset-[-2px]">
      {@render cover()}
    </a>
  {/if}
  {#if onPatch}
    <button class="btn btn-xs absolute top-2 right-2 rounded-full" class:btn-primary={patchCount > 0}
      type="button" aria-label={`管理 ${name} 的补丁`} onclick={(event) => onPatch?.(event.currentTarget)}>
      补丁{patchCount ? ` · ${patchCount}` : ''}
    </button>
  {/if}
</li>
