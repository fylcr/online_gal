interface SearchItem {
  title: string;
  details: string;
  indexText: string;
  href: string | null;
}

const normalize = (text: string): string => text.normalize('NFKC').toLowerCase();

/** The dialog lives in the persistent Astro shell, outside Swup's containers. */
export function wireSiteSearch(): (() => void) | undefined {
  const dialog = document.querySelector<HTMLDialogElement>('#site-search');
  const trigger = document.querySelector<HTMLButtonElement>('[data-site-search-trigger]');
  if (!dialog || !trigger) return;

  const input = dialog.querySelector<HTMLInputElement>('input')!;
  const list = dialog.querySelector<HTMLElement>('[role="listbox"]')!;
  const options = dialog.querySelector<HTMLElement>('[data-search-options]')!;
  const scroll = dialog.querySelector<HTMLElement>('[data-search-scroll]')!;
  const template = dialog.querySelector<HTMLTemplateElement>('[data-search-option]')!;
  const message = dialog.querySelector<HTMLElement>('[data-search-message]')!;
  const status = dialog.querySelector<HTMLElement>('[data-search-status]')!;

  if (/Macintosh|iPhone|iPad/.test(navigator.userAgent)) {
    dialog.querySelector<HTMLElement>('[data-search-modifier]')!.textContent = '⌘↵';
  }

  let items: SearchItem[] = [];
  let rows: HTMLAnchorElement[] = [];
  let active: HTMLAnchorElement | undefined;
  let state: 'loading' | 'ready' | 'error' = 'loading';
  let generation = 0;

  const select = (row?: HTMLAnchorElement, reveal = false): void => {
    active?.setAttribute('aria-selected', 'false');
    active = row;
    if (row) {
      row.setAttribute('aria-selected', 'true');
      input.setAttribute('aria-activedescendant', row.id);
      if (reveal) row.scrollIntoView({ block: 'nearest' });
    } else {
      input.removeAttribute('aria-activedescendant');
    }
  };

  const render = (): void => {
    const query = input.value.trim();
    const terms = normalize(query).split(/\s+/u);
    const matches = items.filter(({ indexText }) => terms.every((term) => indexText.includes(term)));
    select();
    rows = matches.map(({ title, details, href }, index) => {
      const row = template.content.firstElementChild!.cloneNode(true) as HTMLAnchorElement;
      row.id = `site-search-result-${index}`;
      row.setAttribute('aria-selected', 'false');
      if (href) row.href = href;
      else row.setAttribute('aria-disabled', 'true');
      row.querySelector<HTMLElement>('[data-result-title]')!.textContent = title;
      row.querySelector<HTMLElement>('[data-result-details]')!.textContent = details;
      return row;
    });
    options.replaceChildren(...rows);
    scroll.scrollTop = 0;
    list.hidden = rows.length === 0;
    input.setAttribute('aria-expanded', String(!list.hidden));
    message.hidden = !list.hidden;
    message.textContent = state === 'loading' ? '正在加载游戏库…'
      : state === 'error' ? '无法加载游戏库，请关闭后重试。'
      : items.length === 0 ? '暂无游戏。'
      : rows.length === 0 ? `未找到与「${query}」匹配的游戏。` : '';
    status.textContent = state === 'loading' ? '正在加载…'
      : state === 'error' ? '加载失败' : `${rows.length} 项结果`;
    select(rows[0]);
  };

  const open = async (): Promise<void> => {
    if (document.querySelector('dialog[open]')) return;
    const request = ++generation;
    state = 'loading';
    input.value = '';
    items = [];
    render();
    dialog.showModal();
    input.focus({ preventScroll: true });

    try {
      // Only load the browser-side library on demand, including from settings pages.
      const { getPlatform, playBlockReason } = await import('./platform');
      const games = await getPlatform().library.list();
      if (request !== generation || !dialog.open) return;
      items = games.map((game) => {
        const title = game.title || game.name;
        const blocked = playBlockReason(game);
        const details = [game.developer, game.title && game.title !== game.name ? game.name : null, ...game.tags, blocked]
          .filter(Boolean).join(' · ') || '本地游戏';
        return {
          title,
          details,
          indexText: normalize([title, game.name, game.developer, ...game.tags].join(' ')),
          href: blocked ? null : `/play?id=${encodeURIComponent(game.id)}`,
        };
      });
      state = 'ready';
    } catch {
      if (request !== generation || !dialog.open) return;
      state = 'error';
    }
    render();
  };

  const dismiss = (): void => { if (dialog.open) dialog.close(); };
  trigger.addEventListener('click', () => {
    trigger.focus({ preventScroll: true });
    void open();
  });
  document.addEventListener('keydown', (event) => {
    if (event.defaultPrevented || event.isComposing || event.altKey || event.shiftKey ||
        !(event.metaKey || event.ctrlKey) || event.key.toLowerCase() !== 'k') return;
    if (!dialog.open && document.querySelector('dialog[open]')) return;
    event.preventDefault();
    if (!event.repeat) void open();
  });

  input.addEventListener('input', render);
  input.addEventListener('keydown', (event) => {
    if (event.isComposing) return;
    if ((event.key === 'ArrowDown' || event.key === 'ArrowUp') && rows.length > 0) {
      event.preventDefault();
      const index = active ? rows.indexOf(active) : -1;
      const next = event.key === 'ArrowDown' ? index + 1 : index < 0 ? rows.length - 1 : index - 1;
      select(rows[(next + rows.length) % rows.length], true);
    } else if (event.key === 'Enter' && active?.href) {
      event.preventDefault();
      if (event.metaKey || event.ctrlKey) window.open(active.href, '_blank', 'noopener');
      else active.click();
    }
  });

  list.addEventListener('pointermove', (event) => {
    const row = event.target instanceof Element ? event.target.closest<HTMLAnchorElement>('a[role="option"]') : null;
    if (event.pointerType === 'mouse' && row && row !== active) select(row);
  });
  list.addEventListener('mousedown', (event) => {
    // Keep DOM focus on the combobox while a mouse user selects an option.
    if (event.button === 0 && event.target instanceof Element && event.target.closest('a[role="option"]')) event.preventDefault();
  });
  list.addEventListener('click', (event) => {
    if (!event.metaKey && !event.ctrlKey && !event.shiftKey && !event.altKey &&
        event.target instanceof Element && event.target.closest('a[href]')) dismiss();
  });

  return dismiss;
}
