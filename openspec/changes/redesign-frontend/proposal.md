# Proposal

## Why

现有前端 `apps/app`（Astro 7 + Svelte 5）设计与可用性都差：样式是 `src/styles/global.css` 的手写 CSS 变量加组件内样式，没有统一的设计体系；四个页面都是整页 Svelte 岛（`Library.svelte` 800 行、`Player.svelte` 830 行），展示与交互混在一起，难以修改。公开测试版（change `first-public-beta-ons-kirikiri`）需要一个能对外的界面。用户计划进入 `apps/` 亲自重构整个前端，本 change 为该重构提供范围、契约与验收标准。

## What Changes

- 技术栈固定为 **Astro + Svelte 5 + Tailwind CSS v4**（经 `@tailwindcss/vite` 接入）**+ daisyUI 5**（Tailwind 插件，用户 2026-10-29 批准）。不引入其他 UI 框架、组件库或状态库。
- 页面结构：外壳、导航、说明类页面用 `.astro` 渲染，外壳不新增 Svelte 岛。游戏库、播放器、设置表单等交互区域保留 Svelte 岛。
- 普通页面的顶部导航栏和底部页脚固定在视口，内容独立于两栏滚动。导航栏右上角依次提供「搜索游戏」和汉堡菜单：前者在当前普通页打开本地游戏搜索，后者提供现有站点导航及主题等操作。全屏播放器保持独立外壳。
- 重新设计游戏库、播放器、设置、引擎/支持说明页的布局与交互，并新增“已知限制”说明。
- 新增独立主页 `/`，提供首次添加指引、最近游玩和推荐占位。游戏库移到 `/library`；设置页是独立 VitePress 文档站 `/docs/` 的唯一站内入口。
- 游戏库用真实游戏记录取代原首页的占位卡片。右下角提供与现有主题一致的圆形「添加游戏」按钮，用户可通过浏览器选择已解压的本地游戏文件夹。
- `apps/app/src/lib/platform.ts` 仍是唯一客户端组合根。组件通过它访问 `@online-gal/core`。本地目录复用 core 的导入、来源重开与存档覆层，以及 VFS 的现有目录源。`file-system` 负责这一链路所需的兼容修正。
- 现有功能 MUST 保持可用（见 `game-library-ui`、`player-ui` 的功能对等要求），重构不得静默删除功能。
- 可启动与不可启动的判断由 platform 提供，界面不硬编码引擎名单，从而兼容 beta 只开放 ONS/KiriKiri 的裁剪。

## 待用户决定

- (a) ~~视觉方向~~ 初始方向见 `design.md` Decision 7；Alpha 的亮暗主题、对齐和组件行为收敛到 Decision 19。
- (b) 是否支持手机/平板（触屏、竖屏），还是首版只保证桌面浏览器。
- (c) 是否保留只有深色主题，还是加浅色/跟随系统。
- (d) 界面语言：只中文，还是预留多语言。
- (e) ~~路由是否变动~~ 已定（2026-10-30）：`/`、`/play?id=`、`/settings` 不变；`/engines` 并入设置并重定向到 `/settings/engines`；设置子页为 `/settings/<id>`，见 `design.md` Decision 9。
- (f) 现有用户反馈的具体问题（哪些操作难用），用于排序任务优先级。

## Capabilities

### New Capabilities

- `frontend-foundation`：技术栈、Tailwind 设计令牌、Astro/Svelte 分工、组合根与构建约束。
- `game-library-ui`：游戏库的导入、展示、筛选、详情与可运行状态呈现。
- [`player-ui`](specs/player-ui/spec.md)：播放器外壳、控制、存档与错误呈现。单独设计游戏界面前，先读[当前播放页基线](design.md#20-游戏界面基线)与[任务 6](tasks.md#6-播放器)。
- `info-pages`：设置、引擎/支持说明、已知限制页。

### Modified Capabilities

无（`openspec/specs/` 目前为空）。

## Impact

- 界面改动落在 `apps/app/`（`src/`、`astro.config.mjs`、`package.json`）。`pnpm-lock.yaml` 随 Tailwind 相关依赖更新。
- 依赖：依赖包重命名已落地（`@online-gal/engine-core-*` / `@online-gal/engine-interpreter-*`）。与 `first-public-beta-ons-kirikiri` 的 2.4 任务（“本测试版不支持”文案）重叠：该文案的界面实现以本 change 为准，beta change 只提供不可用原因。
- 本地目录链路涉及 `packages/core` 与 `packages/vfs` 的现有源接口。目录句柄、回退文件和存档继续使用现有 IndexedDB 记录格式。引擎与 WASM 交付由各自 change 管理。
