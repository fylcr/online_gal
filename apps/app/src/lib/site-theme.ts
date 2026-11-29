export const THEME_STORAGE_KEY = 'online-gal:theme';

const SITE_THEMES = [
  { value: 'light', label: '亮色主题', icon: 'M12 2v2m0 16v2M2 12h2m16 0h2M4.9 4.9l1.4 1.4m11.4 11.4 1.4 1.4M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4M16 12a4 4 0 1 1-8 0 4 4 0 0 1 8 0Z' },
  { value: 'dark', label: '暗色主题', icon: 'M20.9 13.35A9 9 0 1 1 10.65 3.1a7 7 0 0 0 10.25 10.25Z' },
  { value: 'system', label: '跟随系统', icon: 'M4 4h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2Zm8 14v3m-4 0h8' },
] as const;

type SiteTheme = (typeof SITE_THEMES)[number];
export const DEFAULT_SITE_THEME = SITE_THEMES[2];

function resolveTheme(value: string | null | undefined): SiteTheme {
  return SITE_THEMES.find((theme) => theme.value === value) ?? DEFAULT_SITE_THEME;
}

/** An absent override lets daisyUI follow prefers-color-scheme in CSS. */
export function wireSiteTheme(): void {
  const root = document.documentElement;
  const button = document.querySelector<HTMLButtonElement>('[data-site-theme]');
  if (!button) return;
  const label = button.querySelector<HTMLElement>('[data-site-theme-label]');
  const icon = button.querySelector<SVGPathElement>('[data-site-theme-icon]');
  let current = resolveTheme(root.dataset.theme);

  const apply = (theme: SiteTheme): void => {
    current = theme;
    if (theme.value === 'system') root.removeAttribute('data-theme');
    else root.dataset.theme = theme.value;
    button.dataset.siteTheme = theme.value;
    button.setAttribute('aria-label', `${theme.label}，切换主题`);
    if (label && label.textContent !== theme.label) label.textContent = theme.label;
    icon?.setAttribute('d', theme.icon);
  };

  apply(current);
  button.addEventListener('click', () => {
    const next = SITE_THEMES[(SITE_THEMES.indexOf(current) + 1) % SITE_THEMES.length] ?? DEFAULT_SITE_THEME;
    apply(next);
    try {
      if (next.value === 'system') localStorage.removeItem(THEME_STORAGE_KEY);
      else localStorage.setItem(THEME_STORAGE_KEY, next.value);
    } catch { /* Storage may be blocked; the selection still applies to this page. */ }
  });
  window.addEventListener('storage', (event) => {
    if (event.key !== THEME_STORAGE_KEY && event.key !== null) return;
    try { apply(resolveTheme(localStorage.getItem(THEME_STORAGE_KEY))); } catch { /* Storage is unavailable. */ }
  });
}
