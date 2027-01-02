# Design

## Context

- `apps/app` 现状：Astro 7.3、`@astrojs/svelte` 9、Svelte 5.43，静态输出，部署在 Cloudflare Pages（`https://onlinegal.de5.net/`，2026-11-23 起为官方地址，旧地址 `onlinegal.cc.cd` 301 跳转；默认地址 `onlinegal.pages.dev`）。
- 重构基线为 `Library.svelte`、`Player.svelte`、`Settings.svelte` 与 `Engines.svelte`。早期原型使用占位数据与播放外壳；正式基线已接入真实游戏库、本地目录及播放，见 Decision 17 和 `tasks.md` 4.5–4.9。
- `src/lib/platform.ts` 是唯一组合根：`getPlatform()`、`browserSupport()`、`defaultSettings`、`formatPlayTime/formatDate/relativeTime`，并按编译期常量配置 KiriKiri 与 Artemis 引擎。
- 重构前组件使用的 API（不是当前播放页的功能清单）：`platform.importDirectory/importFileList/importDataTransfer`、`library.list/get/patch/remove/redetect/openSource`、`saves.list/get/put/remove/exportAll/importAll/fileStore`、`settings.save/patch`、`loadSettings`、`registry.list`、`probeFailures`；`Session` 的 `start/stop/pause/resume/isPaused/save/restore/captureThumbnail/applySettings`；`@online-gal/core` 的 `runtimeLabel`、`unsupportedReason`、`isPlayable`。
- 旧版播放器的设置字段：`mute`、`volumes`、`textSpeed`、`surface`、`showDiagnostics`。旧版的全屏（`requestFullscreen`）、键盘处理、存档导入/导出、缩略图是功能对等目标。当前播放页以 [Decision 20](#20-游戏界面基线) 为准。
- 用户习惯：纯 Astro + Tailwind；Svelte 不冲突即保留。游戏库 4.5–4.9 按 `tasks.md` 的分工由 `frontend` 和 `file-system` 实施。

## Goals / Non-Goals

**Goals**
- 统一的 Tailwind 设计体系，替换手写 CSS 变量。
- 展示与交互分离：非交互部分零 JS，交互岛粒度更小、单文件更短。
- 现有功能全部保留，可运行状态如实显示。

**Non-Goals**
- 沿用 core/VFS 的现有公开契约。本地目录兼容修正与游戏删除的存档清理由 `file-system` 负责。超出本节的 API 需求另开 change。
- 不改引擎加载、隔离头、产物挂载（属于 `first-public-beta-ons-kirikiri`）。
- 不引入 React/Vue、daisyUI 以外的组件库、全局状态库、CSS-in-JS。

## Decisions

1. **Tailwind v4 经 `@tailwindcss/vite`**：在 `astro.config.mjs` 的 `vite.plugins` 加入，`src/styles/global.css` 改为 `@import "tailwindcss";` 加 `@theme` 令牌。理由：v4 不需要 `tailwind.config.js`，`.astro` 与 `.svelte` 共用同一份令牌。备选 `@astrojs/tailwind` 集成已不用于 v4。
2. **设计令牌放 `@theme`**：颜色、圆角、阴影、字体等用 CSS 变量命名（如 `--color-surface`），组件只用 Tailwind 类，不再写组件内 `<style>`（第三方嵌入或 canvas 尺寸等确有需要的例外须加注释）。
3. **Astro 与 Svelte 分工**：布局、导航、页脚、引擎/限制说明、空状态等静态内容用 `.astro`。交互岛：游戏库（导入、列表、详情）、播放器、设置表单。每个岛拆成多个小组件，放 `src/components/<area>/`，单文件建议不超过约 300 行。
4. **状态与数据流**：仍经 `src/lib/platform.ts`；组件间共享状态用 Svelte 5 runes 的 `.svelte.ts` 模块（如 `src/lib/library.svelte.ts`），不用外部状态库。
5. **可运行状态来自 platform**：卡片的“开始/不支持/未识别”只由 `isPlayable`、`unsupportedReason`、`registry.list()` 的可用性决定，界面不维护引擎名单。beta 裁剪后的原因文本由 platform 提供，界面原样显示。
6. **daisyUI 5 作为唯一组件库**（用户批准）：`global.css` 中 `@plugin "daisyui" { themes: false; }` 关闭内置主题，初始基线使用自定义主题 `swiss`（`@plugin "daisyui/theme"`）。Alpha 候选的内置亮暗主题和相应令牌调整见 Decision 19。组件优先用 daisyUI 类，不够时补 Tailwind 工具类；语义色用 daisyUI 色名（`base-*`、`primary` 等），不写 `dark:`。
7. **视觉方向：瑞士主义 / 国际主义平面设计风格**（回答 (a)）：白底黑字、单一信号红 `#e30613` 作为 `primary`；圆角 0、无阴影（`--depth: 0`）、1px 细线分隔；无衬线字体（Helvetica Neue/Helvetica/Arial，中文回落 Noto Sans SC/微软雅黑）；靠网格、对齐、字号对比和留白建立层级，不用装饰性渐变、插画或卡片阴影；文字左对齐、不两端对齐。
8. **迁移方式**：按页面逐个重写，每完成一页即可构建、可用；旧组件在对应新页面完成后删除，避免两套并存过久。
   - 2026-10-30 用户改为整体重写：旧 `components/`、`layouts/`、`pages/` 与旧 CSS 变量已一次删除，保留 `src/lib/platform.ts`、`astro.config.mjs`。
9. **路由**（回答 (e)）：`/` 改为主页，游戏库移至 `/library`，`/play?id=`、`/settings` 不变。2026-10-30 用户把引擎页并入设置：`/engines` 改为静态重定向到 `/settings/engines`（`astro.config.mjs` 的 `redirects`），`info-pages` 的“Engine support page reflects the build”由设置页的“引擎”一栏承担。
13. **桌面网格**（用户 2026-10-30，取代 Decision 11 的 `px-3`）：外边距 24px；第 1 栏 48px 放 logo 与 dock（左缘对齐）；栏间距 48px；第 2 栏从 120px 起，页面标题、内容、页脚左缘对齐。头部高 96px，logo 48px，标题 `text-3xl`。
    **页面标题在头部**（用户 2026-10-30）：页面名从内容区移到头部 logo 右侧（`#page-title`），作为 swup 第二个 container 随访问替换并一起淡入淡出。
14. **设置页为层级菜单**（用户 2026-10-30，取代折叠方案）：`/settings` 是大项列表，每项进入独立子页 `/settings/<id>`（`src/pages/settings/[section].astro`，大项定义在 `src/lib/settings-sections.ts`）。依次为引擎、数据、插件、账号、高级和文档。移除播放、音频、VFS 设置子页，保留已存的播放及音频配置，将 S3 工具移到 `/tools/s3/`。插件页通过内核 API 管理插件和官方频道，`/__kernel/` 仍可独立恢复。设置内容居中，`max-w-2xl`。
16. **游戏库卡片**（用户 2026-10-30）：版式参考 KunGal（`KunMoe/kun-galgame-forum` 的 `components/galgame/card/`）：竖版 5:7 封面、左上引擎标签、封面右下角游玩时长（底部渐变遮罩，未玩过显示“未玩过”）、标题固定两行高、卡片左下角厂商（每张卡片等高）；**厂商字段 `GameRecord` 目前没有**，真实显示需另开 change 改 `packages/core`；网格按容器宽度分 2–7 列（container query）。该项目是 **AGPL-3.0**，与本仓库 GPL-3.0-or-later 不同，故只参考版式、自行实现，**不复制其代码或素材**。不可启动的卡片封面变灰并覆盖“本测试版不支持/未识别”标记，不是链接。现有 `src/components/library/GameCard.astro` 及网格可作版式基线，生产数据接入见 Decision 17。
15. **面包屑**（用户 2026-10-30）：页面标题 `<h1 id="page-title">` 留在导航栏 logo 右侧，设置及其子页一律显示“设置”。面包屑只在设置子页出现（`/settings` 列表页没有），在导航栏下方，左缘对齐第 2 栏（`lg:pl-30`），`text-sm`；路径式：根用 `>` 表示设置首页（链接到 `/settings`），每一级前加 `/`，符号与文字间留空（如 `> / 音频`、`> / 音频 / 子项`），末级为当前页。`#breadcrumbs` 容器每页都渲染（swup 要求两侧都有 container），无面包屑时为空。两者都是 swup container。标题不变的访问（如 `/settings` ↔ `/settings/<id>`）标题不做淡入淡出：`swup.ts` 在 `visit:start` 比较当前标题与目标 dock 项名称，相同则给 `<html>` 加 `data-static-title`，`global.css` 据此关闭 `#page-title` 的过渡，`visit:end` 移除。`/engines` 重定向改到 `/settings/engines`。dock 高亮对子页按前缀匹配（`/settings/*` 高亮“设置”）。
10. **页面切换用 swup 4**（用户 2026-10-30 指定）：`swup` 4.10.0 + `@swup/a11y-plugin`、`@swup/head-plugin`、`@swup/scripts-plugin`（只重跑 body 脚本，让新内容里的 Astro 岛水合）。只替换 `Layout.astro` 的 `#swup`、`#page-title` 与 `#breadcrumbs`，其余头部导航与页脚常驻；淡入淡出 180ms，尊重 `prefers-reduced-motion`。`/play` 不走 swup（`ignoreVisit`），进出播放器都是整页加载，保证引擎实例随文档销毁。初始化在 `src/lib/swup.ts`。swup 是导航库，不是 UI 框架/组件库/状态库，不违反技术栈约束。
11. **导航栏与 logo**（用户 2026-10-30）：无边框，左侧 logo、右侧按钮组，中间留白；两侧内边距 `px-3`，主内容不限宽。logo 是用户用 AI 生成的 `D:\atri\logo1.webp`，存为 `src/assets/logo.webp`，经 `astro:assets` + `sharp` 缩成 40px@1x/2x。**许可 CC BY-NC 4.0，不属于 GPL**，记录于 `src/assets/LICENSE.md` 与根 `THIRD_PARTY_NOTICES.md`。用户计划开 donations，认为与 NC 不冲突。
12. **桌面端竖向 dock**（用户 2026-10-30）：`src/components/Dock.astro`，固定在左侧垂直居中，`#swup` 之外常驻，零 JS；图标内联 SVG，hover 显示 daisyUI tooltip。圆角（dock `rounded-2xl`、按钮 `rounded-xl`），是对 Decision 7“圆角 0”的局部例外；当前页用加深底色（`base-content/12`）而不是换色，hover 为 `base-content/5`。加深底色是 dock 内唯一一块高亮元素，靠 `--dock-i` 平移到当前项（300ms，`prefers-reduced-motion` 下关闭）；`swup.ts` 在 `visit:start` 就移动，与内容淡出同时进行。`lg`（≥1024px）以下暂隐藏，移动端方案待 (b)。

17. **真实游戏库与本地目录**

    - 首页用 `getPlatform().library.list()` 投影真实记录。初始 HTML 保留 Astro 外壳和可绘制的静态内容，交互岛加载库数据。库为空时显示空状态，同时提供右下角「添加游戏」按钮。移除 `MOCK_GAMES` 和只供其使用的演示数据引用，已有游戏记录和存档随原库继续可用。
    - 圆形按钮位于游戏库视口右下角，使用现有 `primary` / `primary-content` 色令牌，是零圆角规则的局部例外。用 `+` 图标和「添加游戏」可访问名称，支持键盘、清晰焦点与触控。按安全区预留边距，避免遮挡末行卡片，并随游戏库导航生命周期挂载。按钮打开导入选项，优先提供「本地文件夹」，已有文件、压缩包及拖放入口沿用各自流程。
    - 「本地文件夹」在用户手势内调用 `showDirectoryPicker({ mode: "read" })`，得到句柄后经 `Platform.importDirectory` 交给 `FileSystemDirectorySource`。浏览器不提供可用的目录句柄时，从目录 input 的 `webkitRelativePath` 获得 `FileList`，经 `Platform.importFileList` 交给现有文件源。路径相对于所选根目录。同名文件按完整相对路径定位，保留原文件名和子目录。
    - 句柄路径持久化句柄及游戏记录，检测和游玩按需读取，`readRange` 只读取指定片段。目录 input 回退使用现有浏览器文件存储，选择前说明会占用本地站点存储。游戏文件一直由浏览器读取，源目录保持只读，运行时写入进入每个游戏的存档覆层。归档、WebDAV 等来源沿用各自流程。
    - 刷新后使用既有记录恢复挂载。权限未授予或目录移动时，在对应卡片、详情或播放器提供「重新授权」或「重新选择文件夹」。权限申请由用户手势触发。成功恢复该记录的来源后沿用原游戏 ID 和存档。取消选择、读不到文件和存储失败各有对应反馈，已有条目可以再次尝试。
    - 识别结果来自 platform。可启动游戏沿用 `/play?id=`，以持久化的游戏 ID 恢复源并进入现有会话。本地目录条目已通过 `library.openSource` 接入引擎会话。当前播放页见 Decision 20，其余重构按 `tasks.md` 第 6 节推进。
    - 右键卡片时，菜单操作绑定该卡片的游戏 ID。右键菜单和游戏详情共用删除确认流程。确认后经 `getPlatform().library.remove(id)` 按 ID 删除库记录、存档槽及运行时覆层文件。成功后刷新列表，失败时提示原因。源目录保持只读。

18. **固定导航栏、固定页脚与右上角操作**

    - `apps/app/src/layouts/Layout.astro` 的非 `bare` 布局把顶部导航栏固定到视口上沿、页脚固定到下沿。游戏库、设置和设置子页等普通页面都适用；`/play` 保持 `bare` 和现有整页进入/退出行为。保留 logo、页面标题、页脚内容与现有主题，滚动时两栏可读且不透出下方内容。
    - 内容上下空间和焦点滚动位置随两栏的实际高度和 safe-area 一起计算。面包屑在导航栏下方，不要求固定。保留现有横屏侧边、竖屏底部 dock；竖屏 dock 和游戏库右下角的「添加游戏」按钮相对页脚上沿留出空间。使用同一套偏移，避免各处写独立的固定高度。最后一行内容、可聚焦项以及窄屏的标题和操作都须完整可达。
    - 右侧按钮组依次为放大镜「搜索游戏」和三横线「打开导航菜单」。搜索在当前普通页打开并聚焦本地游戏搜索弹窗，详见 Decision 19。搜索只过滤本地库记录，不把搜词放入 URL 或发往网络。本节的基础筛选独立验收；增强检索由 `add-orama-search-plugin` 复用这一入口，插件未就绪时仍使用基础筛选。
    - 早期候选在汉堡菜单重复 dock 链接；Alpha 按 Decision 19 仅在 dock 保留这组站点导航与栏目高亮。菜单支持 Escape 或点击外部关闭，键盘关闭时焦点回到菜单按钮；复用 swup，不另加外壳岛或重复监听。

19. **Alpha 前端收敛（`prepare-internal-alpha`）**

    - 来源：`task/frontend-shell-358` 已推送的 `83e6f5905719d8468d7c5428fa421ef05b5f2e06`，以及原工作区后续候选。前者包括固定导航、页脚、dock/内容对齐、菜单和卡片；后续有亮色/暗色/跟随系统、当前页搜索弹窗与浮层样式统一。两部分均需从当前主线收敛、单独提交并重验；这些是设计与候选记录，不是已上线证据。
    - Alpha 使用 daisyUI 内置 `light` / `dark` 语义色与组件样式替代早期自定义 `swiss` 主题。保留原字号层级、网格、对齐与安全区。菜单主题项支持亮色、暗色、跟随系统；明确选择须在切页与刷新后保持，跟随系统时响应系统变化。未实现的语言项不得误显示可执行。
    - 搜索采用当前普通页打开的 daisyUI modal；按钮及 Ctrl/⌘+K 聚焦输入，在设置页也不跳转。按名称、标题、标签与已有的开发商字段做本地匹配，分清空库与无匹配，方向键、Enter、Escape、触控及焦点恢复可用。搜索词不进入 URL 或网络，基础筛选不依赖 Orama。普通弹窗与搜索内容样式独立，复用 daisyUI 结构，不引入新 UI 库。
    - 导航和卡片右键浮层沿用同一语义令牌；多次切页后仍能关闭并恢复焦点。卡片可展示游玩时长、最近游玩、可用的开发商元数据及真实可运行状态，不新增必填字段，也不以 UI 名单判定可玩。
    - 按发布后的用户要求，以 `http://127.0.0.1:4358/` 为前端基准，导入使用汉堡菜单，卡片使用右键删除确认，页脚仅显示许可证。普通页面、播放器操作栏及初始化页主题同步该参考。此决定更新 Decision 17、18 的控件安排，版本沿用 `v0.0.1alpha`。

### 20. 游戏界面基线

**范围**：`v0.0.2alpha` 管理器 r4 的 `/play?id=<游戏 ID>`。这里记录宿主页面如何展示游戏、接收输入和退出，不规定游戏内部的标题菜单、文本框或选项样式。后续专门设计游戏界面时，以此节为起点，按 [player-ui](specs/player-ui/spec.md) 和 [任务 6](tasks.md#6-播放器) 核对变更。

**页面与会话**

- [play.astro](../../../apps/app/src/pages/play.astro) 使用 `Layout bare` 和 `GamePlayer client:load`。进出播放页均整页导航，不走 swup，不渲染站点导航、dock 或页脚。播放时窗口不滚动。
- [GamePlayer.svelte](../../../apps/app/src/components/player/GamePlayer.svelte) 按 ID 读取库记录，由 [platform.ts](../../../apps/app/src/lib/platform.ts) 的 `playBlockReason` 判定能否启动。`startGame` 重开游戏源、读取已有设置，将画布和按游戏 ID 隔离的存档覆层交给会话。启动成功后记录最近游玩时间。
- 载入与启动期间，顶部保留返回入口，中央显示「正在载入…」或「正在启动…」。缺少记录、平台不支持、读取或启动失败分别显示原因。原目录不可读时提供「重新授权」和「重选文件夹」，成功后沿用原 ID 重试，不新建游戏。
- 正常点击「返回游戏库」时先停止会话、向仍存在的记录累计游玩时长，再回到 `/`。页面离开或组件卸载时清理计时器并停止会话；若启动结果晚于页面销毁，也要停止该实例。从往返缓存恢复时重新载入，不复用已停止的会话。

**显示与输入**

播放时以浏览器内容区的动态视口 `W × H` 为边界，不扣除控制栏高度；这不是调用浏览器全屏 API。对有效的引擎画布尺寸 `w × h`，按 CSS 像素计算：

```text
s = min(W / w, H / h)
显示尺寸 = (w × s, h × s)
左上偏移 = ((W - w × s) / 2, (H - h × s) / 2)
```

- 可以放大也可以缩小。完整画面居中，空余区域为黑色，不拉伸、不裁剪。窗口、横竖屏或游戏分辨率变化时重新适配。只改变显示尺寸，不重设引擎的画布缓冲区，也不重启会话。
- 画布和同级视频层共用显示矩形。鼠标及触控以实际画面左上角为原点，扣除偏移后按显示比例换算，不把黑边算作游戏画面。自带布局的 iframe 使用整个视口，由内部播放器负责比例，不套用占位画布的尺寸。
- 顶部控制栏浮在画面之上，避开顶部和左右安全区；左侧「返回游戏库」，右侧显示游戏标题（缺省用名称，超长截断）。播放开始时显示，2.5 秒后淡出。点击顶部居中的「显示播放控制栏」把手可再次显示；指针进入返回链接时重新计时。键盘聚焦返回链接时控制栏保持可见。除可操作控件外，浮层不拦截游戏输入。

**回归基准**：以 1024×576 画面为例，以下是 Edge 标题页的实测值（CSS 像素，四舍五入），不是固定断点或引擎分辨率要求。

| 可视窗口 | 显示画面 | 剩余空间 |
| --- | --- | --- |
| 1920×1080 | 1920×1080 | 无黑边 |
| 1536×824 | 1465×824 | 左右各约 36 px |
| 847×885 | 847×476 | 上下各约 204 px |

复测既有浏览器时，先核对已安装的管理器及页面实际加载的播放器，不能只看站点版本号。测试路径与证据见任务 6.5。浏览器全屏按钮、暂停/继续、快捷键、宿主存档面板和播放设置面板属于后续界面设计，不是本版浮栏已提供的功能。

21. **独立文档站 `/docs/`**

    - `apps/docs` 使用 VitePress 1.6.4，`base` 为 `/docs/`。`apps/app` 的 `dev` 和 `build` 先将文档构建到 `apps/app/public/docs/`，再由 Astro 提供静态文件。Vue 仅用于文档站，不进入主站页面；主站的 Astro 零 JS 和样式约束不适用于文档站。
    - 设置列表的「文档」是主站唯一入口，不是 `/settings/<id>` 子页，也不加入 Dock。Swup 跳过 `/docs/` 及其子路径，整页加载文档站，避免在主站外壳内挂载另一套路由。文档导航的「返回主站」直达 `/`。
    - 仅文档根页 `index.md` 使用自定义布局和局部样式，保留原介绍文案与列车插画。导航左侧以主站 Logo 配站名，右侧放「使用指南」「插件系统」和「返回主站」。窄屏保留 Logo 与导航链接，必要时隐藏站名。「插件系统」从 `/docs/plugins/` 进入，使用 VitePress 原生内页与独立侧栏，区分玩家操作、开发接入和发布验证。浏览器图标复用该 Logo。页脚与当前主站构建的版本及 `GPL-3.0-or-later` 许可展示规则一致；alpha 构建按 `ALPHA_DISPLAY` 展示版本。
    - 其余页面直接使用 `DefaultTheme.Layout`，保留 VitePress 原生导航、目录、锚点和外观切换，避免首页样式影响正文。

22. **主站 `/` 的首次添加游戏指引**

    - 未打开过「添加游戏」窗口且无游戏记录时，主页隐藏 Dock（包括键盘焦点）。点击「前往游戏库添加游戏」后直接进入 `/library/#add-game`（使用目录规范路径，避免插件内核重定向时 Swup 丢失片段）。游戏库组件挂载时消费一次性片段，替换当前历史记录为 `/library/`，打开原有对话框。不替用户选择来源或请求系统权限。普通游戏库入口、刷新及历史前进不重复弹窗。
    - 无论从主页还是游戏库手动打开，只有添加窗口实际打开后才记录完成状态（`localStorage` 中的 `online-gal:import-dialog-opened`）。关闭、取消、导入失败或清空游戏库均不重置。存储不可用时保留当前页面会话的状态。经 Swup、后退或重新打开主页时，常规版收起新手说明，显示 Dock 与「进入游戏库」。不自动离开游戏库。
    - 保留 Astro 静态输出。先看完成标记，无标记时利用 Decision 23 的同一次只读查询区分空库和已有记录，已有游戏记录的用户跳过指引。读取失败保留常规导航，不视为空库；不挂载游戏库岛、不取整库列表、不读游戏文件、不改 IndexedDB schema。
    - 主站 `/` 的页眉标题和浏览器标签标题始终为「主页」。仅新手指引使用 `/docs/` 首页的首屏版式，首屏标题为 `Online Gal`，`Gal`、主按钮和海岸列车插画用信号红 `#e30613`。正文在页眉和页脚之间居中，宽屏左文右图，窄屏先文字和按钮、后插画。此处保留原插画，是 Decision 7 的例外。
    - 仅对齐视觉，不复用文档导航或 VitePress 运行时。保留主站操作、页脚和上述游戏库入口；指引状态不影响文档页面或设置列表中唯一的「文档」入口。

23. **常规主页：最近游玩与推荐**

    - 用 `HomeDashboard.astro` 取代指引首屏，不在指引下方追加内容。「最近游玩」右侧保留「进入游戏库」，每张卡显示封面（缺失时显示标题首字）、名称和最后游玩时间。复用游戏库的启动检查，可用时链接到 `/play?id=`，不可用时说明原因。
    - 现有 `games` 表没有 `lastPlayedAt` 索引。`src/lib/platform/library-presence.ts` 用一次只读游标遍历，同时判断是否有记录，只保留有有效游玩时间的卡片字段，按 `lastPlayedAt` 从新到旧排列。不使用入库时间或累计时长代替，不建立第二份历史，不写库。无记录时不创建数据库，空历史不加载引擎注册表。
    - 进入主页、Swup 返回或从浏览器往返缓存恢复时刷新，忽略旧请求返回的结果；没有游玩记录、读取失败分别提示。「推荐」在下方仅显示「敬请期待」，不生成示例游戏、不调用推荐服务。

## Risks / Trade-offs

- 重写大组件可能丢功能 → `game-library-ui`、`player-ui` 列出功能对等清单，逐项验收。
- `client:only` 的播放器无 SSR 外壳，首屏空白 → 由 `.astro` 渲染静态外壳与加载提示。
- Tailwind 类过长影响可读性 → 重复组合抽成 Svelte/Astro 小组件，不用 `@apply` 堆样式。
- 与 beta change 并行修改 `Library.svelte` 等文件 → 规定 beta 的界面文案在本 change 的新组件里实现。

## Migration Plan

1. 接入 Tailwind 与令牌，旧样式暂存共存。
2. 依次重写：外壳与说明页 → 游戏库 → 设置 → 播放器。
3. 每页完成后删除对应旧组件与旧 CSS；最后删除 `global.css` 中不再使用的变量。
4. 回滚：每页一个提交，可单独 revert。

## Open Questions

见 `proposal.md`“待用户决定” (a)–(f)。其中 (a)(b)(e) 会改变要做的东西，在开始第 3 组任务前须有答案。
