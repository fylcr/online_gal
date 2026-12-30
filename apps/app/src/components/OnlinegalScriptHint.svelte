<script lang="ts">
  import { onMount } from 'svelte';
  import { detectVfsFuckcors } from '@online-gal/vfs/fuckcors';

  let { inVfs = false }: { inVfs?: boolean } = $props();
  let ready = $state<boolean>();
  onMount(() => {
    void detectVfsFuckcors().then(value => { ready = value; });
  });
</script>

<p class="mt-2 text-sm" role="status">
  {#if ready === undefined}
    正在检测 onlinegal-script…
  {:else if !ready}
    未检测到脚本。请用脚本猫或油猴
    <a class="link whitespace-nowrap" href="/onlinegal-script.user.js" target="_blank" rel="noopener noreferrer" data-no-swup>安装 onlinegal-script</a>
    并刷新页面。
  {:else if inVfs}
    onlinegal-script 已就绪，请检查脚本管理器对存储域名的授权。
  {/if}
  {#if !inVfs && ready !== undefined}
    若受跨域限制，可前往 <a class="link whitespace-nowrap" href="/settings/vfs/" data-no-swup>设置 → VFS</a> 单独连接 HTTPS 对象。
  {/if}
</p>
