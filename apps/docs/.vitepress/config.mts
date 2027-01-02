import { defineConfig } from 'vitepress';
import { ALPHA_DISPLAY } from '../../../ports/lib/alpha-build.mjs';

const version = process.env.ONLINE_GAL_BUILD_PROFILE === 'alpha' ? ALPHA_DISPLAY : '';

export default defineConfig({
  lang: 'zh-CN',
  title: 'online gal 文档',
  themeConfig: {
    nav: [
      { text: '使用指南', link: '/guide/' },
      { text: '引擎支持', link: '/guide/engines/' },
      { text: '插件系统', link: '/plugins/' },
      { text: '常见问题', link: '/guide/faq' },
      // VitePress prepends /docs/ to internal links. Leave its router for the main site.
      { text: '返回主站', link: '/../', target: '_self' },
    ],
    sidebar: {
      '/plugins/': [
        {
          text: '插件系统',
          items: [
            { text: '概览与入口', link: '/plugins/' },
            { text: '安装、更新与恢复', link: '/plugins/usage' },
            { text: '开发第一个插件', link: '/plugins/quickstart' },
          ],
        },
        {
          text: '接口参考',
          items: [
            { text: '内核 API 与消息', link: '/plugins/api' },
            { text: '插件包与清单', link: '/plugins/package' },
            { text: '权限、钩子与服务', link: '/plugins/host' },
            { text: '诊断插件', link: '/plugins/diagnostics' },
            { text: '发布与验证', link: '/plugins/release' },
          ],
        },
      ],
      '/guide/': [
        {
          text: '使用指南',
          items: [
            { text: '快速开始', link: '/guide/' },
            { text: '添加与管理游戏', link: '/guide/library' },
            { text: '播放与操作', link: '/guide/playback' },
            { text: '存档与数据安全', link: '/guide/saves' },
            { text: '常见问题与反馈', link: '/guide/faq' },
          ],
        },
        {
          text: '引擎支持与兼容性',
          items: [
            { text: '总览', link: '/guide/engines/' },
            { text: 'ONScripter / NScripter', link: '/guide/engines/onscripter' },
            { text: 'KiriKiri / KAG', link: '/guide/engines/kirikiri' },
            { text: 'CatSystem2', link: '/guide/engines/catsystem2' },
            { text: 'Ethornell / BGI', link: '/guide/engines/ethornell' },
            { text: 'Ren’Py', link: '/guide/engines/renpy' },
            { text: '已知限制', link: '/guide/engines/limitations' },
          ],
        },
      ],
    },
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
  description: '在浏览器里玩视觉小说。查阅游戏导入、存档备份、插件使用指南和开发接口。',
  base: '/docs/',
  outDir: '../app/public/docs',
});
