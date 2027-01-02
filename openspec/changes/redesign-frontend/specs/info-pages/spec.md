# Spec Delta

## Purpose

定义设置页、引擎/支持说明页与已知限制页。

## ADDED Requirements

### Requirement: Settings sections and persistence
设置列表 MUST 提供引擎、数据、插件、账号、高级和文档入口，不再生成播放、音频、VFS 设置子页。高级页 MUST 展示浏览器能力，诊断开关修改后立即保存并在下次启动播放器时生效，不覆盖其他设置。

#### Scenario: Diagnostics persist
- **WHEN** 用户打开「显示播放诊断」后刷新高级页
- **THEN** 开关仍为开启状态，下次启动游戏时显示运行时、画布尺寸和运行时长

#### Scenario: Back up platform saves
- **WHEN** 用户在「数据」中选择游戏，导出平台存档后重新导入备份
- **THEN** 页面在导入前提示确认目标游戏和覆盖范围，合并该游戏的平台存档槽及文件，不删除其他存档
- **AND** 页面说明备份不包含原始游戏或引擎独立存储的数据

#### Scenario: Manage plugins from settings
- **WHEN** 用户在内核接管的站点打开「设置 → 插件」
- **THEN** 页面 MUST 通过内核 API 显示已安装插件、来源和官方频道，并提供安装、更新、切换管理器、卸载及确认重置操作
- **AND** 当前管理器不可直接卸载，独立控制页 `/__kernel/` 不依赖设置页

### Requirement: Engine support page reflects the build
「设置 → 引擎」 MUST 按当前构建实际注册的 provider 显示每个引擎是否可用，不可用时显示 platform 给出的原因。页面 MUST NOT 把仅识别的引擎描述为可运行。

#### Scenario: Beta build
- **WHEN** 在只开放 ONS 与 KiriKiri 的构建中打开该页
- **THEN** 只有 ONS 与 KiriKiri 显示为可用，其余显示不可用原因

### Requirement: Known limitations page
站点 MUST 提供已知限制说明，内容来自 `README.md` 的支持范围（例如编译后的 TJS2 `.ks` 不支持、不支持插件），并说明游戏文件只在浏览器本地处理、不会上传。

#### Scenario: Linked from library
- **WHEN** 用户在游戏库或不支持提示处点击“了解限制”
- **THEN** 打开已知限制页

### Requirement: 独立文档站与主站入口
文档站 MUST 在 `apps/docs` 用 VitePress 1.6.4 独立构建，`base` 为 `/docs/`。主站 MUST 仅在 `/settings` 列表提供「文档」入口，不在 Dock 增设入口。

#### Scenario: 随主站提供静态文档
- **WHEN** 构建常规前端后直接访问 `/docs/` 和 `/docs/guide/`
- **THEN** Astro 提供文档站的静态页面和资源，`/` 仍是独立的主站首页
- **AND** `apps/app/package.json` 不声明 Vue 或 VitePress 依赖，主站页面不加载文档站运行时

#### Scenario: 从设置进入文档
- **WHEN** 用户选择设置列表中的「文档」
- **THEN** 浏览器整页打开 `/docs/`，Swup 不接管 `/docs/` 及其子路径

### Requirement: 文档首页的内容与布局
`/docs/` MUST 保留原介绍文案和列车插画。主标题和可见的导航站名 MUST 显示 `online gal`（窄屏可仅保留带站名的可访问 Logo 链接），两词之间有一个空格，只有 `gal` 使用信号红 `#e30613`。导航布局 MUST 与主站相近，沿用主站 Logo 作为导航标识和浏览器图标。页脚 MUST 与主站显示相同的版本号和 `GPL-3.0-or-later` 许可。

#### Scenario: 在宽屏和窄屏查看文档首页
- **WHEN** 用户在 320–1920 px 宽的视口打开 `/docs/`
- **THEN** 页面显示「在浏览器里玩视觉小说」「选择本地游戏文件夹，自动识别引擎。」「游戏不上传，存档保存在当前浏览器。」和列车插画
- **AND** 主内容在固定导航与页脚之间上下留白均衡，窄屏下无横向溢出，导航和「进入文档」均可操作

### Requirement: 使用指南与文档内页
除 `/docs/` 首页外，所有文档页 MUST 使用 VitePress 原生默认主题的布局和交互，不受首页样式影响。使用指南 MUST 说明如何添加本地游戏、游戏文件只在本地读取且不上传，以及存档保存在当前浏览器、清除站点数据会删除存档。

#### Scenario: 查找插件使用和开发接口
- **WHEN** 用户从文档导航选择「插件系统」
- **THEN** 打开 `/docs/plugins/`，独立侧栏提供安装、更新和恢复步骤、开发示例、内核接口、插件包、规则层、诊断与发布验收文档
- **AND** 控制页链接指向同源 `/__kernel/`，不附加文档路径前缀

#### Scenario: 阅读指南并返回主站
- **WHEN** 用户在文档首页选择「进入文档」
- **THEN** 打开 `/docs/guide/`，移动端菜单、桌面目录、标题锚点和深色模式切换均可用
- **AND** 从文档首页或指南选择「返回主站」均回到 `/`
