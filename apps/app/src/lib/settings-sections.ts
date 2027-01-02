/** Each category has a static page at /settings/<id>. */
export const SETTINGS_SECTIONS = [
  { id: 'engines', title: '引擎', description: '当前构建与浏览器的引擎支持情况' },
  { id: 'data', title: '数据', description: '游戏库存储与平台存档备份' },
  { id: 'plugins', title: '插件', description: '安装、更新插件与切换管理器' },
  { id: 'account', title: '账号', description: 'Cloudflare 账号与站点管理' },
  { id: 'advanced', title: '高级', description: '播放诊断与浏览器能力' },
] as const;

export type SettingsSection = (typeof SETTINGS_SECTIONS)[number];
