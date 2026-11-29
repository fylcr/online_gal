<script lang="ts">
  import { formatPlayTime, relativeTime, type GameRecord } from '../../lib/platform';

  let { game, blocked, onMenu }: {
    game: GameRecord;
    blocked: string | null;
    onMenu: (event: MouseEvent) => void;
  } = $props();
  const name = $derived(game.title || game.name);

  // The top gap depends on how many lines the title actually takes, which CSS cannot
  // measure. The title is auto-height (20px per line) and line-clamped to two, so the
  // rendered height divided by the line height is the line count.
  let titleEl = $state<HTMLElement>();
  let oneLineTitle = $state(true);
  $effect(() => {
    const el = titleEl;
    void name;
    if (!el) return;
    const lineHeight = parseFloat(getComputedStyle(el).lineHeight) || 20;
    oneLineTitle = Math.round(el.clientHeight / lineHeight) <= 1;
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
    {#if game.detection.runtimeName}
      <span class="absolute top-2 left-2 rounded-full bg-base-100/90 px-2 py-0.5 text-xs font-medium">
        {game.detection.runtimeName}
      </span>
    {/if}
    {#if blocked}
      <div class="absolute inset-0 grid place-items-center bg-base-100/60 p-2">
        <span class="rounded-xl bg-base-content px-3 py-1 text-center text-xs text-base-100">{blocked}</span>
      </div>
    {:else}
      <div class="absolute inset-x-0 bottom-0 flex justify-end bg-gradient-to-t from-black/60 to-transparent px-2 pt-6 pb-2 text-xs text-white">
        {game.playTimeMs > 0 ? formatPlayTime(game.playTimeMs) : '未玩过'}
      </div>
    {/if}
  </figure>
  <!--
    Text box: fixed H = 4.2rem, so cqh is definite and every card has the same total height.
    A 2-line title already fills the box exactly: H/12 + 40 + 16 + H/12 = H (2.5rem + 1rem = 3.5rem
    content, H = 3.5rem * 12/10). A 1-line title would leave a void under it, so its top gap is H/6
    instead. Bottom gap stays H/12, left/right stay W/12. Font sizes and line heights are unchanged.
  -->
  <div class="h-[4.2rem] [container-type:size]">
    <div class="flex size-full flex-col justify-between" style={`padding: ${titleGap} calc(100cqw / 12) calc(100cqh / 12);`}>
      <h2 bind:this={titleEl} class="line-clamp-2 text-sm leading-5 font-medium">{name}</h2>
      <p class="text-xs text-base-content/65">{relativeTime(game.lastPlayedAt)}</p>
    </div>
  </div>
{/snippet}

<!-- Right-click opens the card menu (its redesign, incl. long-press, is deferred). -->
<li oncontextmenu={onMenu} class="card min-w-0 overflow-hidden rounded-2xl bg-base-200">
  {#if blocked}
    <div>{@render cover()}</div>
  {:else}
    <a href={`/play?id=${encodeURIComponent(game.id)}`} aria-label={`开始 ${name}`} class="block hover:text-primary focus-visible:outline-offset-[-2px]">
      {@render cover()}
    </a>
  {/if}
</li>
