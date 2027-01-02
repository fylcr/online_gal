/**
 * Page transitions between the shell pages (`/`, `/library`, `/settings`).
 *
 * - The content, page title and breadcrumbs are replaced; the rest of the
 *   header, the dock and the footer stay mounted.
 * - The player and VitePress docs each have their own document outside the shell.
 * - Head plugin merges each page's Astro-injected `<style>`/`<link>` tags.
 * - Scripts plugin re-runs body scripts so Astro islands in the new content
 *   hydrate. Astro's island bootstrap is idempotent; module scripts with the
 *   same `src` are not re-executed by the browser.
 * - Svelte islands that leave the DOM are unmounted by Astro's `astro-island`
 *   disconnect handling, so components must release resources in their
 *   teardown (`$effect` cleanup / `onDestroy`).
 */
import Swup from 'swup';
import SwupA11yPlugin from '@swup/a11y-plugin';
import SwupHeadPlugin from '@swup/head-plugin';
import SwupScriptsPlugin from '@swup/scripts-plugin';
import { refreshHome } from './home-dashboard';
import { IMPORT_OPENED_KEY, showGameImport } from './home-onboarding';
import { matchesSection } from './section-nav';
import { wireSiteSearch } from './site-search';
import { wireSiteTheme } from './site-theme';

declare global {
  interface Window {
    __swup?: Swup;
  }
}

const FULL_PAGE_PATH = /^\/(?:play|docs)(?:\/|$)/;

/**
 * Marks nav links (`a[data-nav]`, outside `#swup`) for `pathname` and moves
 * the dock highlight (`[data-dock]`, `--dock-i`) to the matching item.
 */
function matchesNav(link: HTMLAnchorElement, pathname: string): boolean {
  return matchesSection(new URL(link.href).pathname, pathname);
}

function markCurrentNav(pathname: string = location.pathname): void {
  for (const dock of document.querySelectorAll<HTMLElement>('[data-dock]')) {
    const links = [...dock.querySelectorAll<HTMLAnchorElement>('a[data-nav]')];
    const index = links.findIndex((link) => matchesNav(link, pathname));
    // Keep the last position when idle, so the highlight fades out in place.
    if (index >= 0) dock.style.setProperty('--dock-i', String(index));
    dock.toggleAttribute('data-idle', index < 0);
  }
  const importEntry = document.querySelector<HTMLElement>('[data-site-import-entry]');
  if (importEntry) importEntry.hidden = !matchesSection('/library', pathname);
  for (const link of document.querySelectorAll<HTMLAnchorElement>('a[data-nav]')) {
    if (matchesNav(link, pathname)) {
      link.setAttribute('aria-current', 'page');
    } else {
      link.removeAttribute('aria-current');
    }
  }
}

/**
 * Header heading of the page at `pathname`, taken from the matching dock link's label
 * (the heading is the dock section name: 游戏库 / 设置). `null` when no dock item matches.
 */
function headingFor(pathname: string): string | null {
  const link = [...document.querySelectorAll<HTMLAnchorElement>('[data-dock] a[data-nav]')].find((a) =>
    matchesNav(a, pathname),
  );
  return link?.getAttribute('aria-label') ?? null;
}

/**
 * Skip the header heading's fade when the visit keeps the same heading (e.g. `/settings` →
 * `/settings/plugins`). The flag sits on `<html>` so it survives `#page-title` being replaced;
 * `global.css` turns the fade off under it.
 */
function holdUnchangedHeading(pathname: string): void {
  const current = document.getElementById('page-title')?.textContent?.trim() ?? '';
  const next = headingFor(pathname);
  document.documentElement.toggleAttribute('data-static-title', next !== null && next === current);
}

/** Enhance daisyUI's focus dropdown with keyboard dismissal and visit cleanup. */
function wireNavDropdown(): (() => void) | undefined {
  const dropdown = document.querySelector<HTMLElement>('[data-site-nav-dropdown]');
  const toggle = dropdown?.querySelector<HTMLElement>('[data-site-nav-toggle]');
  if (!dropdown || !toggle) return;

  const syncExpanded = (): void => {
    const expanded = dropdown.matches(':focus-within') && !dropdown.classList.contains('dropdown-close');
    toggle.setAttribute('aria-expanded', String(expanded));
  };
  const activate = (): void => {
    dropdown.classList.remove('dropdown-close');
    toggle.focus({ preventScroll: true });
    syncExpanded();
  };
  const dismiss = (): void => {
    const active = document.activeElement;
    if (active instanceof HTMLElement && dropdown.contains(active)) active.blur();
  };

  syncExpanded();
  dropdown.addEventListener('focusin', syncExpanded);
  dropdown.addEventListener('focusout', (event) => {
    const target = event.relatedTarget;
    if (target instanceof Element && (dropdown.contains(target) || target.closest('#game-import[open]'))) return;
    dropdown.classList.remove('dropdown-close');
    toggle.setAttribute('aria-expanded', 'false');
  });
  toggle.addEventListener('click', activate);
  toggle.addEventListener('keydown', (event) => {
    if (event.key !== 'Enter' && event.key !== ' ') return;
    event.preventDefault();
    activate();
  });
  dropdown.addEventListener('keydown', (event) => {
    if (event.key !== 'Escape' || dropdown.classList.contains('dropdown-close')) return;
    event.preventDefault();
    // Restoring focus to the trigger would reopen a focus dropdown. Suppress it
    // until the trigger is activated again or focus leaves the dropdown.
    dropdown.classList.add('dropdown-close');
    toggle.focus({ preventScroll: true });
    syncExpanded();
  });
  dropdown.addEventListener('click', (event) => {
    if (event.target instanceof Element && event.target.closest('[data-site-import-trigger]')) {
      const dialog = document.querySelector<HTMLDialogElement>('#game-import');
      if (!dialog || dialog.open) return;
      // Native dialog focus restoration returns to the hamburger, not a hidden menu item.
      dropdown.classList.add('dropdown-close');
      toggle.focus({ preventScroll: true });
      syncExpanded();
      showGameImport(dialog);
    }
  });
  return dismiss;
}

/** Keep the pending/guide state on the swapped home, never on the persistent dock. */
function wireHome(swup: Swup): void {
  let revision = 0;
  function refresh(): void {
    if (location.pathname !== '/') return;
    const home = document.querySelector('#swup [data-home]');
    if (!home) return;
    // Swup replaces the node; bfcache can restore the same node during an earlier read.
    const current = ++revision;
    void refreshHome(home, () => current === revision && home.isConnected && location.pathname === '/');
  }

  const onPageShow = (event: PageTransitionEvent) => {
    if (event.persisted) refresh();
  };
  const onStorage = (event: StorageEvent) => {
    if (event.key === IMPORT_OPENED_KEY) refresh();
  };
  window.addEventListener('pageshow', onPageShow);
  window.addEventListener('storage', onStorage);
  swup.hooks.on('disable', () => {
    window.removeEventListener('pageshow', onPageShow);
    window.removeEventListener('storage', onStorage);
  });
  swup.hooks.on('page:view', refresh);
  refresh();
}

export function startSwup(): void {
  // The player page has no `#swup`; a re-run must not duplicate shell listeners.
  if (window.__swup || !document.getElementById('swup')) return;
  const dismissSearch = wireSiteSearch();
  const dismissNavDropdown = wireNavDropdown();
  wireSiteTheme();

  const swup = new Swup({
    // The header heading and the breadcrumbs sit outside `#swup` and are swapped alongside it.
    containers: ['#swup', '#page-title', '#breadcrumbs'],
    // Only the content fade gates the visit. swup's default `[class*="transition-"]` also matched
    // Tailwind's `transition-colors` / `transition-[translate,opacity]` on the dock, so each phase
    // waited out the dock's 300ms timeout on top of the 180ms fade.
    animationSelector: '.transition-fade',
    ignoreVisit: (url) => FULL_PAGE_PATH.test(new URL(url, location.href).pathname),
    plugins: [
      new SwupA11yPlugin(),
      new SwupHeadPlugin({ awaitAssets: true }),
      new SwupScriptsPlugin({ head: false, body: true }),
    ],
  });

  swup.hooks.on('visit:start', (visit) => {
    dismissSearch?.();
    dismissNavDropdown?.();
    document.querySelector<HTMLDialogElement>('[data-page-diagnostics][open]')?.close();
    const pathname = new URL(visit.to.url, location.href).pathname;
    holdUnchangedHeading(pathname);
    // Move the highlight as soon as the visit starts, so it slides while the content fades.
    markCurrentNav(pathname);
  });
  swup.hooks.on('visit:end', () => {
    document.documentElement.removeAttribute('data-static-title');
  });
  // Disconnected Astro islands wait for this event before destroying Svelte
  // components. Swup replaces Astro's router, so signal the completed swap here
  // too, releasing resources such as the VFS object session and player.
  swup.hooks.on('content:replace', () => {
    document.dispatchEvent(new Event('astro:after-swap'));
  });
  // Re-sync after the swap (covers redirects and aborted visits).
  swup.hooks.on('page:view', () => markCurrentNav());
  window.__swup = swup;
  wireHome(swup);
}
