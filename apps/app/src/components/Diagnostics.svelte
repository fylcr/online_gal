<script lang="ts">
  import { onDestroy } from 'svelte';
  import type { DiagnosticsPanel } from '../lib/diagnostics';
  import {
    diagnosticLevels, diagnosticSources, viewDiagnostics,
    type DiagnosticViewLevel, type DiagnosticViewSnapshot, type DiagnosticViewSource,
  } from '../lib/diagnostics-view';

  let { compact = false, class: className = '' }: { compact?: boolean; class?: string } = $props();
  let dialog: HTMLDialogElement;
  let snapshot = $state.raw<DiagnosticViewSnapshot>({ events: [], dropped: 0 });
  let source = $state<DiagnosticViewSource | ''>('');
  let level = $state<DiagnosticViewLevel | ''>('');
  let period = $state(0);
  let snapshotAt = $state(0);
  let status = $state<'idle' | 'opening' | 'ready' | 'unavailable' | 'disabled' | 'error'>('idle');
  let action = $state<'refresh' | 'clear' | null>(null);
  let feedback = $state('');

  let active: { controller: AbortController; panel?: DiagnosticsPanel } | undefined;
  const dateTime = new Intl.DateTimeFormat('zh-CN', { dateStyle: 'short', timeStyle: 'medium' });
  const sourceNames: Record<DiagnosticViewSource, string> = {
    manager: '管理器', kernel: '插件内核', 'onscripter-wasm': 'ONS', 'krkr2-wasm': 'KRKRSDL3',
  };
  const levelNames: Record<DiagnosticViewLevel, string> = { info: '信息', warn: '警告', error: '错误' };
  const failureCode = (error: unknown): unknown => error instanceof Error ? error.message : error;
  const visibleEvents = $derived(snapshot.events.filter((event) =>
    (!source || event.source === source) && (!level || event.level === level) &&
    (!period || event.at >= snapshotAt - period),
  ).sort((a, b) => b.at - a.at));

  function release(): void {
    const previous = active;
    active = undefined;
    previous?.controller.abort();
    try { previous?.panel?.close(); } catch { /* Clear the view even if the adapter has expired. */ }
    snapshot = { events: [], dropped: 0 };
    status = 'idle';
    action = null;
    feedback = '';
  }

  function dismiss(): void {
    release();
    if (dialog?.open) dialog.close();
  }

  onDestroy(dismiss);

  async function connect(install = false): Promise<void> {
    release();
    const request = { controller: new AbortController(), panel: undefined as DiagnosticsPanel | undefined };
    active = request;
    status = 'opening';
    try {
      // The adapter/worker is not required to render the shell or launch a game.
      const { openDiagnostics } = await import('../lib/diagnostics');
      if (active !== request) return;
      const panel = await openDiagnostics({ signal: request.controller.signal, install });
      if (active !== request) {
        panel.close();
        return;
      }
      request.panel = panel;
      const result = await panel.snapshot();
      if (active !== request) return;
      snapshot = viewDiagnostics(result);
      snapshotAt = Date.now();
      status = 'ready';
    } catch (error) {
      if (active !== request) return;
      release();
      // Allowlisted states only. Never render an exception or stack.
      const failure = failureCode(error);
      status = failure === 'diagnostics-disabled' ? 'disabled' :
        failure === 'diagnostics-unavailable' ? 'unavailable' : 'error';
    }
  }

  function open(): void {
    if (dialog.open) return;
    source = '';
    level = '';
    period = 0;
    dialog.showModal();
    void connect();
  }

  async function update(next: 'refresh' | 'clear'): Promise<void> {
    const request = active;
    if (!request?.panel || action) return;
    action = next;
    feedback = '';
    try {
      if (next === 'clear') {
        await request.panel.clear();
        if (active !== request) return;
        // Never keep a stale downloadable snapshot after clear, even if refresh fails.
        snapshot = { events: [], dropped: 0 };
      }
      const result = await request.panel.snapshot();
      if (active !== request) return;
      snapshot = viewDiagnostics(result);
      snapshotAt = Date.now();
      if (next === 'clear') feedback = '已清空本页诊断记录。';
    } catch (error) {
      if (active !== request) return;
      const failure = failureCode(error);
      if (failure === 'diagnostics-disabled' || failure === 'diagnostics-unavailable' || failure === 'diagnostics-expired') {
        release();
        status = failure === 'diagnostics-disabled' ? 'disabled' : failure === 'diagnostics-unavailable' ? 'unavailable' : 'error';
      } else {
        feedback = next === 'clear' ? '无法完成清空操作，请重试。' : '无法刷新诊断记录，请重试。';
      }
    } finally {
      if (active === request) action = null;
    }
  }

  function download(): void {
    if (status !== 'ready' || action) return;
    const { events, dropped } = viewDiagnostics(snapshot);
    const blob = new Blob([JSON.stringify({ v: 1, events, dropped }, null, 2)], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const link = document.createElement('a');
    link.href = url;
    link.download = 'online-gal-diagnostics.json';
    document.body.append(link);
    link.click();
    link.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }
</script>

<svelte:window onpagehide={dismiss} />

<button type="button" class={`btn btn-ghost ${compact ? 'btn-xs' : 'btn-sm'} ${className}`} aria-haspopup="dialog" aria-controls="page-diagnostics" onclick={open}>
  诊断
</button>

<dialog id="page-diagnostics" data-page-diagnostics aria-labelledby="diagnostics-title" class="modal text-base-content" onclose={() => { if (!dialog.open) release(); }} oncancel={(event) => { event.preventDefault(); dismiss(); }} bind:this={dialog}>
  <div class="modal-box w-[calc(100%_-_2rem)] max-w-3xl">
    <div class="flex items-center justify-between gap-4">
      <h2 id="diagnostics-title" class="text-lg font-bold">本页诊断</h2>
      <button type="button" class="btn btn-ghost btn-sm" aria-label="关闭诊断" onclick={dismiss}>关闭</button>
    </div>
    <p class="mt-2 text-sm text-base-content/70">只在此页面会话收集结构化事件，不自动保存或上传。下载包含本页全部脱敏记录。</p>
    {#if status === 'opening'}
      <p class="mt-4 text-sm" role="status">正在连接诊断插件…</p>
    {:else if status === 'ready'}
      <div class="mt-4 flex flex-wrap gap-2">
        <label class="flex flex-wrap items-center gap-2 text-sm">
          来源
          <select class="select select-sm w-auto" bind:value={source}>
            <option value="">全部来源</option>
            {#each diagnosticSources as item}<option value={item}>{sourceNames[item]}</option>{/each}
          </select>
        </label>
        <label class="flex flex-wrap items-center gap-2 text-sm">
          级别
          <select class="select select-sm w-auto" bind:value={level}>
            <option value="">全部级别</option>
            {#each diagnosticLevels as item}<option value={item}>{levelNames[item]}</option>{/each}
          </select>
        </label>
        <label class="flex flex-wrap items-center gap-2 text-sm">
          时间范围
          <select class="select select-sm w-auto" bind:value={period}>
            <option value={0}>全部时间</option>
            <option value={5 * 60_000}>最近 5 分钟</option>
            <option value={60 * 60_000}>最近 1 小时</option>
          </select>
        </label>
      </div>
      <div class="mt-4 flex flex-wrap gap-2">
        <button type="button" class="btn btn-sm" disabled={action !== null} onclick={() => void update('refresh')}>刷新</button>
        <button type="button" class="btn btn-sm" disabled={action !== null} onclick={() => void update('clear')}>清空记录</button>
        <button type="button" class="btn btn-primary btn-sm" disabled={action !== null} onclick={download}>下载脱敏 JSON</button>
      </div>
      <p class="mt-3 text-sm text-base-content/70" role="status">显示 {visibleEvents.length} / {snapshot.events.length} 条记录，已丢弃 {snapshot.dropped} 条。{feedback}</p>
      {#if visibleEvents.length === 0}
        <p class="mt-3 text-sm">没有匹配的诊断记录。</p>
      {:else}
        <ol class="mt-3 divide-y divide-base-300 rounded-box border border-base-300">
          {#each visibleEvents as entry}
            <li class="flex flex-col gap-1 p-3 text-sm">
              <div class="flex flex-wrap items-center gap-x-3 gap-y-1">
                <time datetime={new Date(entry.at).toISOString()}>{dateTime.format(entry.at)}</time>
                <span>{sourceNames[entry.source]}</span>
                <span class="badge badge-outline badge-sm">{levelNames[entry.level]}</span>
              </div>
              <code class="break-all">{entry.code}</code>
              <span class="text-xs text-base-content/70">
                {entry.phase} · {entry.version}{entry.count === undefined ? '' : ` · ${entry.count} 次`}{entry.durationMs === undefined ? '' : ` · ${entry.durationMs} ms`}
              </span>
            </li>
          {/each}
        </ol>
      {/if}
    {:else if status !== 'idle'}
      <p class="mt-4 text-sm" role="status">
        {status === 'disabled' ? '诊断插件已停用。' : '诊断插件当前不可用。'}游戏与原有错误提示不受影响。
      </p>
      {#if status !== 'disabled'}
        <div class="mt-3 flex flex-wrap gap-2">
          <button type="button" class="btn btn-sm" onclick={() => void connect()}>重试连接</button>
          {#if status === 'unavailable'}
            <button type="button" class="btn btn-sm" onclick={() => void connect(true)}>安装诊断插件</button>
          {/if}
        </div>
      {/if}
    {/if}
  </div>
  <form method="dialog" class="modal-backdrop">
    <button tabindex="-1" aria-label="关闭诊断背景" onclick={(event) => { event.preventDefault(); dismiss(); }}>关闭</button>
  </form>
</dialog>
