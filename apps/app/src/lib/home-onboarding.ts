export const IMPORT_OPENED_KEY = 'online-gal:import-dialog-opened';
const IMPORT_HASH = '#add-game';
// Use the directory URL: the plugin kernel's /library redirect loses Swup's fragment.
export const GUIDE_LINK = '/library/' + IMPORT_HASH;

let openedHere = false;

export function hasOpenedImport(): boolean {
  try {
    return openedHere || localStorage.getItem(IMPORT_OPENED_KEY) === '1';
  } catch {
    return openedHere;
  }
}

export function showGameImport(dialog: HTMLDialogElement): void {
  if (!dialog.isConnected || dialog.open) return;
  dialog.showModal();
  if (!dialog.open) return;
  openedHere = true;
  try {
    localStorage.setItem(IMPORT_OPENED_KEY, '1');
  } catch { /* The current Swup session still remembers the dialog. */ }
}

/** Consume the one-shot link after hydration, preserving Swup's history index. */
export function openRequestedImport(dialog: HTMLDialogElement): void {
  if (location.hash !== IMPORT_HASH || !dialog.isConnected) return;
  const url = location.pathname + location.search;
  history.replaceState({ ...history.state, url }, '', url);
  showGameImport(dialog);
}
