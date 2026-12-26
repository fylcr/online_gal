import { hasOpenedImport } from './home-onboarding';
import { readHomeLibrary, type RecentGame } from './platform/library-presence';

async function recentCards(template: HTMLTemplateElement, games: RecentGame[]): Promise<DocumentFragment> {
  const cards = document.createDocumentFragment();
  if (!games.length) return cards;

  // No engine registry is needed for the guide or an empty history.
  const { playBlockReason, relativeTime } = await import('./platform');
  for (const game of games) {
    const card = template.content.cloneNode(true) as DocumentFragment;
    const link = card.querySelector('a')!;
    const blocked = game.detection ? playBlockReason(game) : '未识别';
    if (blocked) {
      card.querySelector('[data-blocked]')!.textContent = blocked;
    } else {
      link.href = `/play?id=${encodeURIComponent(game.id)}`;
      link.setAttribute('aria-label', `开始 ${game.name}`);
    }
    card.querySelector('h3')!.textContent = game.name;
    const cover = card.querySelector('[data-cover]')!;
    const image = cover.querySelector('img')!;
    const fallback = () => { cover.textContent = Array.from(game.name)[0] ?? ''; };
    if (game.cover?.startsWith('data:image/')) {
      image.onerror = fallback;
      image.src = game.cover;
    } else {
      fallback();
    }

    const time = card.querySelector('time')!;
    const played = new Date(game.lastPlayedAt);
    time.dateTime = played.toISOString();
    time.title = played.toLocaleString('zh-CN');
    time.textContent = relativeTime(game.lastPlayedAt);
    cards.append(card);
  }
  return cards;
}

export async function refreshHome(home: Element, isCurrent: () => boolean): Promise<void> {
  const list = home.querySelector('[data-recent-games]')!;
  const status = home.querySelector<HTMLElement>('[data-recent-status]')!;
  const template = home.querySelector<HTMLTemplateElement>('[data-recent-card]')!;
  const completed = hasOpenedImport();
  if (completed) home.removeAttribute('data-hide-dock');

  try {
    const { hasGames, recent } = await readHomeLibrary();
    if (!isCurrent()) return;
    // An existing library can predate the dialog flag, including unplayed imports.
    const guide = !completed && !hasGames;
    home.toggleAttribute('data-hide-dock', guide);
    if (guide) return;

    const cards = await recentCards(template, recent);
    if (!isCurrent()) return;
    list.replaceChildren(cards);
    status.hidden = recent.length > 0;
    status.textContent = recent.length ? '' : '暂无游玩记录';
  } catch {
    if (!isCurrent()) return;
    // Failed reads are not an empty library. Keep the normal navigation available.
    home.removeAttribute('data-hide-dock');
    list.replaceChildren();
    status.hidden = false;
    status.textContent = '暂时无法读取游玩记录，请稍后重试。';
  }
}
