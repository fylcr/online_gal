import assert from 'node:assert/strict';
import { mkdtemp, mkdir, rm, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const origin = new URL(process.env.ONLINE_GAL_SHELL_URL ?? 'http://127.0.0.1:4358').origin;
const root = fileURLToPath(new URL('../', import.meta.url));
const require = createRequire(resolve(process.env.LIBRARY_BROWSER_TOOLS ?? root, 'package.json'));
const { chromium } = require('playwright');
const browser = await chromium.launch(process.env.CHROMIUM_PATH ? { executablePath: process.env.CHROMIUM_PATH } : {});
const context = await browser.newContext({ viewport: { width: 1280, height: 800 }, colorScheme: 'light' });
const page = await context.newPage();
page.setDefaultTimeout(10_000);

async function hideDevToolbar() {
  await page.addStyleTag({ content: 'astro-dev-toolbar { display: none !important }' });
}

async function assertShell() {
  const geometry = await page.evaluate(() => {
    const rect = (selector) => {
      const { x, y, width, height } = document.querySelector(selector).getBoundingClientRect();
      return { x, y, width, height };
    };
    return {
      headerPosition: getComputedStyle(document.querySelector('[data-site-header]')).position,
      footerPosition: getComputedStyle(document.querySelector('[data-site-footer]')).position,
      header: rect('[data-site-header]'),
      footer: rect('[data-site-footer]'),
    };
  });
  assert.equal(geometry.headerPosition, 'fixed');
  assert.equal(geometry.footerPosition, 'fixed');
  assert.equal(geometry.header.y, 0);
  assert.equal(geometry.footer.y + geometry.footer.height, page.viewportSize().height);
}

async function seedGames() {
  await page.evaluate(async () => {
    const { getPlatform } = await import('/src/lib/platform.ts');
    const platform = getPlatform();
    for (const [folder, title, tag] of [
      ['Alpha Sakura', 'Evening Blossom', 'visual novel'],
      ['Beta Moon', 'Moonlit Story', 'mystery'],
    ]) {
      const file = new File(['*define\ngame\n*start\nend\n'], '00.txt');
      Object.defineProperty(file, 'webkitRelativePath', { value: `${folder}/00.txt` });
      const { record } = await platform.importFileList([file]);
      await platform.library.patch(record.id, { title, tags: [tag] });
    }
  });
  await page.reload();
  await page.getByRole('link', { name: '开始 Evening Blossom' }).waitFor();
}

// The empty notice is centred on the browser viewport, not on its parent.
async function assertEmptyCentered(target) {
  const box = await target.getByRole('heading', { name: '暂无游戏' }).locator('xpath=..').boundingBox();
  const { width, height } = target.viewportSize();
  assert(box);
  assert(Math.abs(box.x + box.width / 2 - width / 2) <= 1, `horizontal centre ${box.x + box.width / 2} vs ${width / 2}`);
  assert(Math.abs(box.y + box.height / 2 - height / 2) <= 1, `vertical centre ${box.y + box.height / 2} vs ${height / 2}`);
}

function menuAppearance(panel, itemSelector) {
  return panel.evaluate((element, selector) => {
    const read = (el, props) => {
      const style = getComputedStyle(el);
      return props.map((prop) => style.getPropertyValue(prop));
    };
    return {
      panel: read(element, ['background-color', 'border-radius', 'padding', 'box-shadow']),
      item: read(element.querySelector(selector), ['border-radius', 'padding', 'height', 'font-size', 'font-weight', 'line-height', 'color']),
    };
  }, itemSelector);
}

async function hoveredMenuItemAppearance(item) {
  await item.hover();
  return item.evaluate(async (element) => {
    const style = getComputedStyle(element);
    // Flush the :hover style, then wait out daisyUI's item transition.
    void style.backgroundColor;
    await Promise.allSettled(element.getAnimations().map((animation) => animation.finished));
    return { backgroundColor: style.backgroundColor, boxShadow: style.boxShadow };
  });
}

// Check keyboard activation separately from the CSS-focus navigation dropdown.
async function openDialog(name) {
  const trigger = page.getByRole('button', { name });
  await trigger.focus();
  await page.keyboard.press('Enter');
  const dialog = page.getByRole('dialog', { name });
  await dialog.waitFor();
  return { trigger, dialog };
}

try {
  console.log(`Chromium ${browser.version()}`);
  const staticContext = await browser.newContext({ javaScriptEnabled: false, viewport: { width: 1280, height: 800 }, colorScheme: 'dark' });
  const staticPage = await staticContext.newPage();
  await staticPage.goto(`${origin}/library`, { waitUntil: 'domcontentloaded' });
  await staticPage.locator('[data-site-header]').waitFor();
  await staticPage.getByRole('heading', { name: '游戏库', exact: true }).waitFor();
  await staticPage.locator('[data-site-footer]').waitFor();
  const scheme = (target) => target.locator('html').evaluate((el) => getComputedStyle(el).colorScheme);
  assert.equal(await scheme(staticPage), 'dark');
  await staticContext.close();

  await page.goto(origin);
  const guide = page.getByRole('link', { name: '前往游戏库添加游戏' });
  await guide.waitFor();
  assert.equal(await page.title(), '主页');
  assert.equal(await page.locator('#page-title').innerText(), '主页');
  assert.equal(await page.locator('#site-name').innerText(), 'Online Gal');
  assert.equal(await page.locator('[data-dock]').isVisible(), false);
  assert.equal(await guide.getAttribute('href'), '/library/#add-game');
  await guide.click();
  const firstImport = page.getByRole('dialog', { name: '添加游戏', exact: true });
  await firstImport.waitFor();
  await page.waitForURL(`${origin}/library/`);
  await page.keyboard.press('Escape');
  await firstImport.waitFor({ state: 'hidden' });
  await page.getByRole('link', { name: '主页', exact: true }).click();
  await page.getByText('暂无游玩记录', { exact: true }).waitFor();
  assert.equal(await page.title(), '主页');
  assert.equal(await page.locator('#page-title').innerText(), '主页');
  await page.getByRole('heading', { name: '推荐' }).waitFor();
  await page.getByRole('link', { name: '进入游戏库', exact: true }).click();
  await page.waitForURL(`${origin}/library`);
  await page.locator('html:not(.is-changing) [data-empty-library]').waitFor();
  assert.equal(await firstImport.isVisible(), false);
  await hideDevToolbar();
  // Empty library: centered, frameless notice with no button.
  await page.getByRole('heading', { name: '暂无游戏' }).waitFor();
  await assertEmptyCentered(page);
  assert.equal(await page.getByRole('button', { name: '导入游戏' }).count(), 0);
  await assertShell();
  const emptySearch = await openDialog('搜索游戏');
  await emptySearch.dialog.getByText('暂无游戏。', { exact: true }).waitFor();
  await page.keyboard.press('Escape');
  await emptySearch.dialog.waitFor({ state: 'hidden' });

  // The library page exposes its import action through the navigation menu.
  const pageButtons = await page.evaluate(() => {
    const outside = (element) =>
      !element.closest('[data-site-header], [data-site-footer], [data-dock], dialog');
    return [...document.querySelectorAll('button, .btn, [role="button"]')]
      .filter(outside)
      .filter((element) => element.getClientRects().length > 0)
      .map((element) => element.getAttribute('aria-label') || element.textContent.trim());
  });
  assert.deepEqual(pageButtons, []);

  await seedGames();
  await hideDevToolbar();
  assert.equal(await page.locator('#game-search').count(), 0);
  assert.equal(await page.locator('[data-game-add]').count(), 0);
  assert.equal(await page.getByRole('button', { name: '游戏详情', exact: false }).count(), 0);

  const toggle = page.getByRole('button', { name: '打开导航菜单' });
  const dropdown = page.locator('[data-site-menu]');
  const theme = dropdown.locator('[data-site-theme]');
  const language = dropdown.getByRole('button', { name: '语言 待开放' });
  const add = dropdown.getByRole('button', { name: '添加游戏', exact: true });
  const dock = page.getByRole('navigation', { name: '主导航' });
  const libraryLink = dock.getByRole('link', { name: '游戏库', exact: true });
  const settingsLink = dock.getByRole('link', { name: '设置', exact: true });
  await toggle.click();
  assert.equal(await theme.count(), 1);
  assert.equal(await dropdown.getByRole('link').count(), 0);
  assert.equal(await language.isDisabled(), true);
  assert.equal(await theme.getAttribute('data-site-theme'), 'system');
  const themeIcons = [await theme.locator('path').getAttribute('d')];
  for (const [mode, label] of [['light', '亮色主题'], ['dark', '暗色主题']]) {
    await theme.press('Enter');
    assert.equal(await theme.getAttribute('data-site-theme'), mode);
    assert.equal((await theme.textContent()).trim(), label);
    assert.equal(await scheme(page), mode);
    assert.equal(await theme.evaluate((el) => el === document.activeElement), true);
    themeIcons.push(await theme.locator('path').getAttribute('d'));
  }
  assert.equal(new Set(themeIcons).size, 3);
  await page.reload();
  await hideDevToolbar();
  assert.equal(await scheme(page), 'dark');
  await toggle.click();
  assert.equal(await theme.getAttribute('data-site-theme'), 'dark');
  await theme.click();
  assert.equal(await theme.getAttribute('data-site-theme'), 'system');
  assert.equal(await page.locator('html').getAttribute('data-theme'), null);
  await page.emulateMedia({ colorScheme: 'dark' });
  assert.equal(await scheme(page), 'dark');
  await page.emulateMedia({ colorScheme: 'light' });
  assert.equal(await scheme(page), 'light');
  await theme.click();
  assert.equal(await theme.getAttribute('data-site-theme'), 'light');
  assert.equal(await scheme(page), 'light');

  for (const item of [theme, language, add]) {
    const [icon, label] = await Promise.all([
      item.locator(':scope > svg').boundingBox(), item.locator(':scope > span').boundingBox(),
    ]);
    assert(icon && label && icon.width === 16 && label.x - (icon.x + icon.width) === 8);
  }

  await add.press('Enter');
  const importDialog = page.getByRole('dialog', { name: '添加游戏' });
  await importDialog.waitFor();
  assert.equal(await importDialog.evaluate((el) => el.matches('.modal:modal')), true);
  await page.keyboard.press('Escape');
  await importDialog.waitFor({ state: 'hidden' });
  await dropdown.waitFor({ state: 'hidden' });
  assert.equal(await toggle.evaluate((el) => el === document.activeElement), true);

  const search = await openDialog('搜索游戏');
  assert.equal(await search.dialog.evaluate((element) => element.matches('.modal:modal')), true);
  assert.equal(await search.dialog.locator(':scope > form.modal-backdrop[method="dialog"] button').count(), 1);
  const searchPanel = search.dialog.locator(':scope > .modal-box');
  const query = search.dialog.getByRole('combobox', { name: '搜索本地游戏' });
  const results = search.dialog.getByRole('option');
  const resultCount = search.dialog.getByRole('status');
  await resultCount.getByText('2 项结果').waitFor();
  assert.equal(await query.evaluate((element) => element === document.activeElement), true);
  assert.equal(await results.count(), 2);
  const box = await searchPanel.boundingBox();
  assert(box && Math.abs(box.y - 80) <= 1 && Math.abs(box.x - 304) <= 1 && Math.abs(box.width - 672) <= 1);
  const searchRequests = [];
  const recordSearchRequest = (request) => searchRequests.push(request.url());
  page.on('request', recordSearchRequest);
  try {
    for (const [term, match] of [
      ['BETA', 'Moonlit Story'], ['evening blossom', 'Evening Blossom'], ['visual novel', 'Evening Blossom'],
    ]) {
      await query.fill(term);
      assert.equal(await results.count(), 1);
      assert.match(await results.first().textContent(), new RegExp(match));
    }
    await query.fill('zz-no-match');
    await search.dialog.getByText('未找到与「zz-no-match」匹配的游戏。').waitFor();
    assert.equal(await query.getAttribute('aria-activedescendant'), null);
    await query.clear();
    assert.equal(await results.count(), 2);
    await query.press('ArrowDown');
    assert.equal(await query.getAttribute('aria-activedescendant'), await results.nth(1).getAttribute('id'));
    await query.press('ArrowUp');
    assert.equal(await query.getAttribute('aria-activedescendant'), await results.first().getAttribute('id'));
    assert.equal(page.url(), `${origin}/library`);
    assert.deepEqual(searchRequests, []);
  } finally {
    page.off('request', recordSearchRequest);
  }
  await page.keyboard.press('Escape');
  await search.dialog.waitFor({ state: 'hidden' });
  assert.equal(await search.trigger.evaluate((element) => element === document.activeElement), true);
  await search.trigger.click();
  await search.dialog.waitFor();
  await page.mouse.click(10, 10);
  await search.dialog.waitFor({ state: 'hidden' });

  // Use the daisyUI navbar's CSS-focus dropdown, not a modal or a details element.
  assert.equal(await page.getByRole('dialog', { name: '打开导航菜单' }).count(), 0);
  await dropdown.waitFor({ state: 'hidden' });
  await toggle.click();
  await dropdown.waitFor();
  assert.equal(await toggle.getAttribute('aria-expanded'), 'true');
  assert.equal(await scheme(page), 'light');
  // Test computed radii: the class can be present while the theme token is zero.
  assert.deepEqual(await dropdown.evaluate((element) => {
    const style = getComputedStyle(element);
    return [style.borderTopLeftRadius, style.borderTopRightRadius, style.borderBottomRightRadius, style.borderBottomLeftRadius];
  }), ['8px', '8px', '8px', '8px']);
  assert.equal(await theme.evaluate((element) => getComputedStyle(element).borderRadius), '4px');
  const navAppearance = await menuAppearance(dropdown, '[data-site-theme]');
  const navRestingBackground = await theme.evaluate((element) => getComputedStyle(element).backgroundColor);
  const navHover = await hoveredMenuItemAppearance(theme);
  assert.notEqual(navHover.backgroundColor, navRestingBackground);
  const toggleBox = await toggle.boundingBox();
  const dropdownBox = await dropdown.boundingBox();
  assert(toggleBox && dropdownBox && dropdownBox.width === 156 && dropdownBox.y >= toggleBox.y + toggleBox.height);
  await page.keyboard.press('Tab');
  assert.equal(await theme.evaluate((el) => el === document.activeElement), true);
  await page.keyboard.press('Escape');
  await dropdown.waitFor({ state: 'hidden' });
  assert.equal(await toggle.evaluate((el) => el === document.activeElement), true);
  assert.equal(await toggle.getAttribute('aria-expanded'), 'false');
  await page.keyboard.press('Enter');
  await dropdown.waitFor();
  await page.locator('#swup').click({ position: { x: 8, y: 8 } });
  await dropdown.waitFor({ state: 'hidden' });
  await toggle.click();
  await dropdown.waitFor();
  await page.emulateMedia({ colorScheme: 'dark' });
  await settingsLink.click();
  await page.waitForURL(/\/settings\/?$/);
  await dropdown.waitFor({ state: 'hidden' });
  assert.equal(await scheme(page), 'light');
  const settingsUrl = page.url();
  await page.keyboard.press('Control+k');
  await resultCount.getByText('2 项结果').waitFor();
  assert.equal(page.url(), settingsUrl);
  assert.equal(await query.inputValue(), '');
  await query.fill('moonlit');
  const gamePath = await results.first().getAttribute('href');
  assert(gamePath?.startsWith('/play?id='));
  const [playerTab] = await Promise.all([context.waitForEvent('page'), query.press('Control+Enter')]);
  await playerTab.waitForURL(`${origin}${gamePath}`);
  assert.equal(await playerTab.locator('#site-search').count(), 0);
  await playerTab.close();
  assert.equal(page.url(), settingsUrl);
  await page.keyboard.press('Escape');
  await search.dialog.waitFor({ state: 'hidden' });
  await toggle.click();
  assert.equal(await settingsLink.getAttribute('aria-current'), 'page');
  assert.equal(await theme.getAttribute('data-site-theme'), 'light');
  assert.equal(await add.count(), 0);
  assert.equal(await page.locator('[data-game-add]').count(), 0);
  await libraryLink.click();
  await page.waitForURL((url) => url.pathname === '/library');

  // Swup can still restore scroll after changing the URL. Wait for the visit
  // before opening a context menu, which intentionally dismisses on scroll.
  await page.waitForFunction(() => !document.documentElement.classList.contains('is-changing'));
  await page.getByRole('link', { name: '开始 Evening Blossom' }).waitFor();
  const cardLink = page.getByRole('link', { name: '开始 Evening Blossom' });
  const contextMenu = page.locator('[data-card-context-menu]');
  const remove = contextMenu.getByRole('button', { name: '从游戏库删除' });
  await cardLink.click({ button: 'right' });
  await contextMenu.waitFor();
  assert.equal(await remove.evaluate((element) => element === document.activeElement), true);
  assert.equal((await contextMenu.boundingBox())?.width, 208);
  assert.deepEqual(await menuAppearance(contextMenu, 'button'), navAppearance);
  assert.deepEqual(await hoveredMenuItemAppearance(remove), navHover);
  await contextMenu.click({ position: { x: 2, y: 2 } });
  assert.equal(await contextMenu.isVisible(), true);
  await page.keyboard.press('Escape');
  await contextMenu.waitFor({ state: 'hidden' });
  assert.equal(await cardLink.evaluate((element) => element === document.activeElement), true);

  // Exercise the clamping with the context menu's full width and height.
  await cardLink.evaluate((element) => element.dispatchEvent(new MouseEvent('contextmenu', {
    bubbles: true, cancelable: true, clientX: innerWidth - 1, clientY: innerHeight - 1,
  })));
  await contextMenu.waitFor();
  await page.waitForFunction(() => {
    const { right, bottom } = document.querySelector('[data-card-context-menu]').getBoundingClientRect();
    return right <= innerWidth - 8 && bottom <= innerHeight - 8;
  });
  await page.getByRole('heading', { name: '游戏库', exact: true }).click();
  await contextMenu.waitFor({ state: 'hidden' });

  const deleteDialog = page.getByRole('dialog', { name: '从游戏库删除' });
  const cancelDelete = deleteDialog.getByRole('button', { name: '取消', exact: true });
  const confirmDelete = deleteDialog.getByRole('button', { name: '确认删除', exact: true });
  async function openDelete() {
    await cardLink.click({ button: 'right' });
    await remove.click();
    await deleteDialog.waitFor();
    await contextMenu.waitFor({ state: 'hidden' });
    assert.equal(await cancelDelete.evaluate((element) => element === document.activeElement), true);
  }

  const deleteId = new URL(await cardLink.getAttribute('href'), origin).searchParams.get('id');
  await page.evaluate(async () => {
    const { getPlatform } = await import('/src/lib/platform.ts');
    const { library } = getPlatform();
    const removeRecord = library.remove.bind(library);
    const calls = [];
    const { promise, reject } = Promise.withResolvers();
    window.deleteFixture = { calls, fail: () => reject(new Error('fixture delete failure')) };
    library.remove = (id) => {
      calls.push(id);
      return calls.length === 1 ? promise : removeRecord(id);
    };
  });
  const deleteCalls = () => page.evaluate(() => window.deleteFixture.calls);
  await openDelete();
  assert.equal(await deleteDialog.evaluate((element) => element.matches('.modal:modal')), true);
  assert.equal(await deleteDialog.locator('.modal-box .modal-action .btn-error').count(), 1);
  assert.equal(await deleteDialog.locator(':scope > form.modal-backdrop[method="dialog"]').count(), 1);
  assert.match(await deleteDialog.locator('#delete-description').textContent(), /Evening Blossom.*在本站的存档.*原始游戏文件不会被删除/);
  for (const dismiss of [() => cancelDelete.press('Enter'), () => page.keyboard.press('Escape'), () => page.mouse.click(10, 10)]) {
    await dismiss();
    await deleteDialog.waitFor({ state: 'hidden' });
    assert.equal(await cardLink.evaluate((element) => element === document.activeElement), true);
    assert.deepEqual(await deleteCalls(), []);
    await openDelete();
  }

  await confirmDelete.evaluate((button) => { button.click(); button.click(); });
  const pendingDelete = deleteDialog.getByRole('button', { name: '正在删除…' });
  await pendingDelete.waitFor();
  assert.equal(await pendingDelete.isDisabled(), true);
  assert.equal(await cancelDelete.isDisabled(), true);
  await page.keyboard.press('Escape');
  await page.mouse.click(10, 10);
  assert.equal(await deleteDialog.isVisible(), true);
  assert.deepEqual(await deleteCalls(), [deleteId]);
  await page.evaluate(() => window.deleteFixture.fail());
  await deleteDialog.getByRole('alert').getByText(/删除失败，请重试.*fixture delete failure/).waitFor();
  assert.match(await deleteDialog.locator('#delete-description').textContent(), /Evening Blossom/);
  // An open native modal makes background controls inert; inspect the underlying link.
  assert.equal(await page.locator(`a[href="/play?id=${encodeURIComponent(deleteId)}"]`).count(), 1);

  await confirmDelete.click();
  await deleteDialog.waitFor({ state: 'hidden' });
  assert.deepEqual(await deleteCalls(), [deleteId, deleteId]);
  await cardLink.waitFor({ state: 'detached' });
  assert.equal(await page.locator('section[aria-label="本地游戏"]').evaluate((element) => element === document.activeElement), true);
  await page.reload();
  await hideDevToolbar();
  await page.getByRole('link', { name: '开始 Moonlit Story' }).waitFor();
  assert.equal(await cardLink.count(), 0);
  console.log('delete modal: safe dismissal, guarded confirmation, failed removal and retry, focus and persisted removal passed');

  for (let index = 0; index < 3; index += 1) {
    await page.getByRole('link', { name: '设置', exact: true }).first().click();
    await page.waitForURL(/\/settings\/?$/);
    await page.getByRole('link', { name: '游戏库', exact: true }).first().click();
    await page.waitForURL((url) => url.pathname === '/library');
    await assertShell();
  }

  // The breadcrumb starts at the same offset below the fixed navbar as the settings index.
  await page.goto(`${origin}/settings`);
  await hideDevToolbar();
  const gapBelowNavbar = (locator) => locator.evaluate((element) =>
    element.getBoundingClientRect().top - document.querySelector('[data-site-header]').getBoundingClientRect().bottom);
  const settingsNav = page.getByRole('navigation', { name: '设置分类' });
  const settingsGap = await gapBelowNavbar(settingsNav);
  for (const removed of ['playback', 'audio', 'vfs']) {
    assert.equal(await settingsNav.locator(`a[href="/settings/${removed}"]`).count(), 0);
  }
  await settingsNav.locator('a[href="/settings/plugins"]').click();
  await page.waitForURL(/\/settings\/plugins\/?$/);
  await page.getByRole('heading', { name: /插件系统/ }).waitFor();
  const breadcrumbGap = await gapBelowNavbar(page.getByRole('navigation', { name: '面包屑' }));
  assert(settingsGap > 0 && Math.abs(breadcrumbGap - settingsGap) <= 1,
    `breadcrumb gap ${breadcrumbGap}px vs settings index gap ${settingsGap}px`);
  await page.locator('#swup').evaluate((main) => {
    const spacer = document.createElement('div');
    spacer.style.height = '140vh';
    const tail = document.createElement('button');
    tail.id = 'shell-scroll-tail';
    tail.textContent = 'tail';
    main.append(spacer, tail);
  });
  await page.evaluate(() => window.scrollTo(0, document.body.scrollHeight));
  await assertShell();
  const tail = page.locator('#shell-scroll-tail');
  await tail.focus();
  const focusBounds = await tail.boundingBox();
  const footerBounds = await page.locator('[data-site-footer]').boundingBox();
  assert(focusBounds && footerBounds && focusBounds.y + focusBounds.height <= footerBounds.y);

  const mobile = await browser.newPage({ viewport: { width: 320, height: 640 }, hasTouch: true });
  await mobile.goto(`${origin}/library`);
  await mobile.addStyleTag({ content: 'astro-dev-toolbar { display: none !important }' });
  await mobile.evaluate(() => window.scrollTo(0, 0));
  const cdp = await mobile.context().newCDPSession(mobile);
  await cdp.send('Emulation.setSafeAreaInsetsOverride', { insets: { top: 12, right: 12, bottom: 20, left: 8 } });
  const menuToggle = mobile.getByRole('button', { name: '打开导航菜单' });
  const menuToggleBounds = await menuToggle.boundingBox();
  const searchBounds = await mobile.getByRole('button', { name: '搜索游戏' }).boundingBox();
  const dockBounds = await mobile.getByRole('navigation', { name: '主导航' }).boundingBox();
  const footerBoundsMobile = await mobile.locator('[data-site-footer]').boundingBox();
  assert.equal(await mobile.locator('[data-game-add]').count(), 0);
  assert(menuToggleBounds && searchBounds && dockBounds && footerBoundsMobile);
  assert(searchBounds.x + searchBounds.width <= menuToggleBounds.x);
  assert(searchBounds.y + searchBounds.height <= footerBoundsMobile.y);
  assert(footerBoundsMobile.y >= dockBounds.y + dockBounds.height);
  assert.equal(await mobile.locator('[data-site-header]').evaluate((element) => getComputedStyle(element).position), 'fixed');
  await mobile.getByRole('button', { name: '打开导航菜单' }).tap();
  const mobileMenu = mobile.locator('[data-site-menu]');
  await mobileMenu.waitFor();
  const mobileMenuBox = await mobileMenu.boundingBox();
  assert(mobileMenuBox && mobileMenuBox.width === 156 && mobileMenuBox.x >= 0 && mobileMenuBox.x + mobileMenuBox.width <= 320);
  await mobile.locator('#swup').tap({ position: { x: 4, y: 8 } });
  await mobileMenu.waitFor({ state: 'hidden' });
  await assertEmptyCentered(mobile);

  await mobile.getByRole('button', { name: '搜索游戏' }).tap();
  const mobileSearch = mobile.getByRole('dialog', { name: '搜索游戏' });
  await mobileSearch.getByText('暂无游戏。', { exact: true }).waitFor();
  const mobileSearchBox = await mobileSearch.locator(':scope > .modal-box').boundingBox();
  assert(mobileSearchBox && mobileSearchBox.x >= 8 && mobileSearchBox.x + mobileSearchBox.width <= 320 - 12);
  await mobileSearch.getByRole('button', { name: '关闭', exact: true }).tap();
  await mobileSearch.waitFor({ state: 'hidden' });

  // Import from the navigation menu with a physical folder input selection.
  const fixturesDir = await mkdtemp(join(tmpdir(), 'online-gal-import-'));
  try {
    const folder = join(fixturesDir, 'Imported Novel');
    await mkdir(folder);
    await writeFile(join(folder, '00.txt'), '*define\ngame\n*start\nend\n');
    await mobile.evaluate(() => {
      Object.defineProperty(window, 'showDirectoryPicker', { configurable: true, value: undefined });
    });
    await menuToggle.tap();
    await mobileMenu.getByRole('button', { name: '添加游戏' }).tap();
    const picker = mobile.getByRole('dialog', { name: '添加游戏' });
    const [chooser] = await Promise.all([
      mobile.waitForEvent('filechooser'), picker.getByRole('button', { name: '本地文件夹' }).tap(),
    ]);
    await chooser.setFiles(folder);
    await picker.waitFor({ state: 'hidden' });
    await mobile.getByRole('status').getByText(/已添加「Imported Novel」/).waitFor();
    await mobile.getByRole('link', { name: '开始 Imported Novel' }).waitFor();
  } finally {
    await rm(fixturesDir, { recursive: true, force: true });
  }

  // Simulate only the native picker UI; use an actual directory handle and stored files.
  await mobile.evaluate(async () => {
    const root = await navigator.storage.getDirectory();
    const handle = await root.getDirectoryHandle('Handle Novel', { create: true });
    const file = await handle.getFileHandle('00.txt', { create: true });
    const stream = await file.createWritable();
    await stream.write('*define\ngame\n*start\nend\n');
    await stream.close();
    let attempts = 0;
    Object.defineProperty(window, 'showDirectoryPicker', {
      configurable: true,
      value: async ({ mode }) => {
        if (mode !== 'read' || !navigator.userActivation.isActive) throw new Error('expected read-only user gesture');
        if (++attempts === 1) throw new DOMException('cancelled', 'AbortError');
        if (attempts === 2) throw new DOMException('cannot read directory', 'NotReadableError');
        return handle;
      },
    });
  });
  await menuToggle.tap();
  await mobileMenu.getByRole('button', { name: '添加游戏' }).tap();
  const nativeDialog = mobile.getByRole('dialog', { name: '添加游戏' });
  const nativePicker = nativeDialog.getByRole('button', { name: '本地文件夹' });
  await nativePicker.tap();
  await nativePicker.waitFor();
  assert.equal(await nativeDialog.getByRole('alert').count(), 0);
  await nativePicker.tap();
  await nativeDialog.getByRole('alert').getByText(/cannot read directory/).waitFor();
  await nativePicker.tap();
  await nativeDialog.waitFor({ state: 'hidden' });
  await mobile.getByRole('status').getByText(/已添加「Handle Novel」/).waitFor();
  await mobile.getByRole('link', { name: '开始 Handle Novel' }).waitFor();

  await mobile.locator('#swup').evaluate((main) => {
    const spacer = document.createElement('div');
    spacer.style.height = '140vh';
    const tail = document.createElement('button');
    tail.id = 'mobile-library-tail';
    tail.textContent = '末尾操作';
    main.append(spacer, tail);
  });
  const mobileTail = mobile.locator('#mobile-library-tail');
  await mobileTail.focus();
  await mobile.evaluate(() => window.scrollTo(0, document.body.scrollHeight));
  const [mobileTailBounds, mobileDockAfterScroll] = await Promise.all([mobileTail.boundingBox(), mobile.getByRole('navigation', { name: '主导航' }).boundingBox()]);
  assert(mobileTailBounds && mobileDockAfterScroll && mobileTailBounds.y + mobileTailBounds.height <= mobileDockAfterScroll.y);

  await page.keyboard.press('Control+k');
  await resultCount.getByText('1 项结果').waitFor();
  await query.fill('moonlit');
  await query.press('Enter');
  await page.waitForURL(`${origin}${gamePath}`);

  await mobile.goto(`${origin}/play`);
  assert.equal(await mobile.locator('[data-site-header]').count(), 0);
  assert.equal(await mobile.locator('[data-site-footer]').count(), 0);
  console.log('shell: fixed header/footer, frameless empty state, Kumo-style local search, matching daisyUI menus, theme persistence and live system theme, library-only folder import, safe-area portrait layout, Swup and bare player passed');
} finally {
  await context.close();
  await browser.close();
}
