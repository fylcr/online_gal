<script lang="ts">
  import { formatPlayTime, relativeTime, type GameRecord } from '../../lib/platform';

  let { game, blocked, onMenu }: {
    game: GameRecord;
    blocked: string | null;
    onMenu: (event: MouseEvent) => void;
  } = $props();
  const name = $derived(game.title || game.name);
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
    Text box: fixed 5:3 so its height H is definite (H = 0.6 W). Unit u = H/12 (cqh of this box).
    Padding: top/bottom = u, left/right = W/12, so the first and last lines sit u from the box edges
    and u from the sides is W/12. Line heights are counted in u: title <= 2 lines x 2.5u, time 2u,
    in total <= 7u, never above 10u.
  -->
  <div class="aspect-[5/3] [container-type:size]">
    <div class="flex size-full flex-col justify-between" style="--u: calc(100cqh / 12); padding: var(--u) calc(100cqw / 12);">
      <h2 class="line-clamp-2 font-medium" style="font-size: calc(var(--u) * 1.5); line-height: calc(var(--u) * 2.5);">{name}</h2>
      <p class="text-base-content/65" style="font-size: calc(var(--u) * 1.2); line-height: calc(var(--u) * 2);">{relativeTime(game.lastPlayedAt)}</p>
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
