import { defineConfig } from 'vitepress';
import { ALPHA_DISPLAY } from '../../../ports/lib/alpha-build.mjs';

const version = process.env.ONLINE_GAL_BUILD_PROFILE === 'alpha' ? ALPHA_DISPLAY : '';

export default defineConfig({
  lang: 'zh-CN',
  title: 'online gal 文档',
  themeConfig: {
    nav: [
      { text: '使用指南', link: '/guide/' },
      // VitePress prepends /docs/ to internal links. Leave its router for the main site.
      { text: '返回主站', link: '/../', target: '_self' },
    ],
    outline: { label: '本页目录' },
    darkModeSwitchLabel: '外观',
    returnToTopLabel: '返回顶部',
    footer: { message: [version, 'GPL-3.0-or-later'].filter(Boolean).join(' · ') },
  },
  head: [['meta', { name: 'viewport', content: 'width=device-width,initial-scale=1,viewport-fit=cover' }]],
  // Reuse the hashed navigation logo as the browser icon.
  transformHead({ assets }) {
    const logo = assets.find((url) => /\/logo\.[^/]+\.webp$/.test(url));
    if (logo) return [['link', { rel: 'icon', type: 'image/webp', href: logo }]];
  },
  description: '在浏览器里玩视觉小说。了解如何添加本地游戏和保存进度。',
  base: '/docs/',
  outDir: '../app/public/docs',
});
