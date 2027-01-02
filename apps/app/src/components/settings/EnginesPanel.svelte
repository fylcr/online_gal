<script lang="ts">
  import { onMount } from 'svelte';
  import { engineSupport } from '../../lib/platform';

  let engines = $state<ReturnType<typeof engineSupport>>();
  onMount(() => { engines = engineSupport(); });
</script>

<section class="rounded-2xl bg-base-200 px-6 py-5">
  <h2 class="font-bold">引擎支持</h2>
  <p class="mt-2 text-sm text-base-content/70">可用表示当前浏览器具备启动条件，不保证每款游戏都能运行。</p>
  {#if engines}
    <ul class="mt-2 divide-y divide-base-300">
      {#each engines as engine (engine.runtimeId)}
        <li class="py-4 last:pb-0">
          <div class="flex items-center justify-between gap-3">
            <span class="min-w-0 font-medium [overflow-wrap:anywhere]">{engine.displayName}</span>
            <span class="badge shrink-0" class:badge-neutral={!engine.reason}>{engine.reason ? '不可用' : '可用'}</span>
          </div>
          {#if engine.reason}<p class="mt-1 text-sm text-base-content/70">{engine.reason}</p>{/if}
        </li>
      {/each}
    </ul>
  {:else}
    <p class="mt-4 text-sm" role="status">正在检测引擎…</p>
  {/if}
</section>
