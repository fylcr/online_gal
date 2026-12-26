# Spec Delta

## Purpose

约束 `apps/app` 前端重构的技术栈、样式体系、Astro/Svelte 分工与数据访问边界。

## ADDED Requirements

### Requirement: Fixed frontend stack
前端 MUST 只使用 Astro、Svelte 5、Tailwind CSS v4（经 `@tailwindcss/vite`）与 daisyUI 5。MUST NOT 引入其他 UI 框架、组件库、全局状态库或 CSS-in-JS。站点 MUST 保持静态输出。

#### Scenario: Dependency audit
- **WHEN** 检查 `apps/app/package.json` 的 dependencies 与 devDependencies
- **THEN** 新增的前端依赖只有 `tailwindcss`、`@tailwindcss/vite` 与 `daisyui`
- **AND** `astro build` 的输出是静态文件

### Requirement: Single design token source
Alpha 的颜色、圆角、边框与深度 MUST 使用 daisyUI 内置 `light` / `dark` 的语义令牌，不重复定义自有配色。项目字体等其余令牌 MUST 集中放在 `src/styles/global.css` 的 Tailwind `@theme`。组件 SHALL 优先使用 daisyUI 与 Tailwind 类；确有必要的组件内 `<style>` MUST 附注释说明原因。

#### Scenario: No stray component styles
- **WHEN** 在 `apps/app/src` 中搜索 `<style`
- **THEN** 每一处都带有说明原因的注释

### Requirement: Static shell renders without JavaScript
布局、导航、页脚、说明类页面与静态空状态 MUST 用 `.astro` 渲染，静态外壳 MUST NOT 依赖客户端 JS 才能显示。Svelte 岛 SHALL 只用于游戏库、播放器与设置等交互区域。导航增强仅可复用现有切页逻辑及轻量原生脚本，不新增外壳岛。

#### Scenario: Static shell and information pages do not depend on hydration
- **WHEN** 用户在客户端脚本尚未运行时打开普通页面
- **THEN** 导航栏、页脚与静态内容已经可见
- **AND** 说明页不会为了外壳加载 Svelte 运行时脚本

### Requirement: Navigation bar and footer remain fixed

在采用普通外壳的页面，导航栏 MUST 固定在视口顶部、页脚 MUST 固定在视口底部；两者在内容滚动时保持可见。内容布局 MUST 为两栏、安全区及现有悬浮控件预留空间，不遮挡可滚动内容或键盘焦点。全屏播放器 SHALL 继续使用不含两栏的 `bare` 布局。

#### Scenario: Scroll a long page in desktop and portrait views
- **WHEN** 用户在横屏或窄屏竖屏滚动普通页面并以键盘导航至末尾
- **THEN** 导航栏和页脚仍留在视口边缘，首尾内容和聚焦项不被遮挡
- **AND** 竖屏 dock 与末行内容留出页脚和安全区空间

#### Scenario: Enter and leave the full-screen player
- **WHEN** 用户从游戏库进入 `/play` 再返回
- **THEN** 播放器内不显示两栏，返回后恢复普通外壳与原有导航

### Requirement: Navbar search and hamburger menu

普通外壳 MUST 在导航栏右上角依次显示「搜索游戏」和汉堡菜单控制。控制必须有可访问名称、可见焦点和触控目标。除新手指引页外，站点导航与当前栏目 MUST 保留在 dock 内；汉堡菜单提供主题等操作，不重复站点导航。

#### Scenario: Open and dismiss the navigation menu
- **WHEN** 用户通过键盘或触控打开汉堡菜单
- **THEN** 用户可打开菜单中的主题操作；游戏库和设置链接通过 dock 访问，设置子页仍标记「设置」为当前栏目
- **AND** 切页、按 Escape 或点击外部可以关闭菜单；用 Escape 关闭时焦点回到菜单按钮
- **AND** swup 切页后不会保留过期菜单或重复绑定交互

#### Scenario: Use the search control
- **WHEN** 用户在普通页面激活「搜索游戏」或按 Ctrl/⌘+K
- **THEN** 当前页面打开本地搜索弹窗并聚焦输入；可用键盘操作结果，Escape 或点击遮罩可关闭，关闭后恢复合理焦点
- **AND** 只在用户主动选择结果后导航，查询不进入网络或 URL

### Requirement: Appearance and action surfaces in Alpha

普通页面 MUST 可通过菜单选择亮色、暗色及跟随系统，并使用共享主题令牌渲染导航和卡片浮层。游戏库导入 MUST 使用汉堡菜单入口，外观遵循 `http://127.0.0.1:4358/`。

#### Scenario: Change theme and revisit the library
- **WHEN** 用户切换亮色、暗色或跟随系统，再切页、刷新或更改系统外观
- **THEN** 显式偏好跨切页与刷新保留，跟随系统时响应系统变化
- **AND** 导航及卡片右键菜单仍可操作、可退出，游戏库可从汉堡菜单打开导入

### Requirement: Standalone home and library navigation
根 `/` MUST 是独立于游戏库 `/library` 和文档站 `/docs/` 的主页，保留 Astro 静态输出和进入 `/library` 的链接。新手指引和常规主页的页眉标题与浏览器标签标题 MUST 均为「主页」。除新手指引首页隐藏 Dock 外，Dock MUST 提供主页、游戏库和设置三个入口，Logo MUST 链接回主页；`/play?id=` 的返回入口 MUST 指向 `/library`。

#### Scenario: 主站新手指引与文档首页使用相同的首屏设计
- **WHEN** 新用户在同一设备分别打开 `/` 的新手指引和 `/docs/`
- **THEN** 主站首屏标题显示 `Online Gal`，文档首页保留 `online gal`；两页的第二个单词、按钮与列车插画使用相同的信号红；宽屏左文右图，窄屏单列
- **AND** 主站保留自己的导航与指引状态，主按钮进入 `/library`，文档首页的「进入文档」仍进入 `/docs/guide/`

#### Scenario: Enter the library from the standalone home
- **WHEN** 用户在常规主页选择「进入游戏库」
- **THEN** 页面导航到 `/library`，不自动打开「添加游戏」窗口
- **AND** 主页不挂载游戏库岛，不获取整库列表

#### Scenario: Navigate between the three shell pages
- **WHEN** 用户使用 Logo 或 Dock 在主页、`/library` 和 `/settings` 之间切换
- **THEN** Logo 返回 `/`，Dock 分别提供三个对应入口
- **AND** Swup 正常切换三个页面的外壳；从 `/play?id=` 返回时进入 `/library`

### Requirement: 主站主页在首次打开添加游戏窗口后结束指引
主站 `/` MUST 向无游戏记录且从未打开过「添加游戏」窗口的用户显示非强制指引。首次实际打开该窗口即完成指引，无需导入成功。已有游戏记录的用户 MUST 跳过指引。主页 MUST NOT 强制跳转或阻断其他导航。指引状态 MUST NOT 影响文档页面或设置列表中的唯一「文档」入口。

#### Scenario: 查看新手指引
- **WHEN** 无游戏记录且未打开过「添加游戏」窗口的用户打开 `/`
- **THEN** 主页不显示 Dock，其链接不参与键盘导航；主按钮显示「前往游戏库添加游戏」
- **AND** 主页不复制游戏库界面、发起导入或弹出权限请求

#### Scenario: 从新手指引进入游戏库
- **WHEN** 用户选择「前往游戏库添加游戏」
- **THEN** 导航到游戏库并自动打开已有的「添加游戏」窗口一次，不触发系统文件选择或权限申请
- **AND** 刷新游戏库或通过历史前进再次进入该页不会重复弹窗；游戏库和设置页的 Dock 不受影响

#### Scenario: 仅访问游戏库不完成指引
- **WHEN** 新用户仅浏览页面或在窗口实际打开前中断导航
- **THEN** 返回、刷新或重开 `/` 仍显示指引

#### Scenario: 首次打开添加游戏窗口后返回主页
- **WHEN** 从新手指引或在游戏库手动首次打开「添加游戏」窗口
- **THEN** 保持在游戏库；用户经 Swup 导航或浏览器后退回到 `/` 时看到常规主页，收起新手说明并恢复 Dock 和「进入游戏库」按钮
- **AND** 即使直接关闭、取消、导入失败或之后删除全部游戏，刷新或重开主页仍显示常规主页

#### Scenario: 无法写入指引完成标记
- **WHEN** 浏览器禁用本地存储，用户打开「添加游戏」窗口
- **THEN** 添加操作仍可使用，当前 Swup 会话中返回主页时显示常规主页

#### Scenario: 既有用户首次打开新版主页
- **WHEN** 用户在启用指引前已有游戏记录，首次打开新版 `/`
- **THEN** 直接显示常规主页，无需再次添加游戏

### Requirement: 主页轻量判断指引状态
主页 MUST 先检查添加窗口是否已打开过。无完成标记时，MUST 在读取最近游玩的同一次只读查询中判断是否存在任意游戏记录。主页 MUST NOT 挂载游戏库岛、获取整库列表、读取游戏文件或修改 IndexedDB schema。

#### Scenario: 入库状态读取失败
- **WHEN** 主页没有完成标记且无法读取游戏库状态
- **THEN** 不将读取失败判为空库或据此显示新手指引，用户仍可进入 `/library`

### Requirement: 常规主页显示最近游玩与推荐
常规主页 MUST 以「最近游玩」取代指引首屏，并在下方预留「推荐」。最近游玩 MUST 只显示当前游戏库中有有效 `lastPlayedAt` 的游戏，按最后游玩时间从新到旧排列。主页 MUST 通过 platform 只读查询卡片数据，不维护独立历史。

#### Scenario: 返回主页查看最近游玩
- **WHEN** 用户玩过多部游戏，之后又添加了尚未游玩的游戏并返回主页
- **THEN** 最新游玩的游戏排在最前，未玩过和已移除的游戏不显示
- **AND** 卡片显示封面或首字、游戏名和最后游玩时间；可用游戏进入对应的 `/play?id=`，不可用游戏显示原因而不提供启动链接

#### Scenario: 完成指引但没有游玩记录
- **WHEN** 用户打开过添加窗口，但尚未玩过任何游戏
- **THEN** 最近游玩显示「暂无游玩记录」，保留 Dock 和「进入游戏库」
- **AND** 查询失败时另行提示，不能误报没有游玩记录

#### Scenario: 预留推荐
- **WHEN** 用户查看常规主页
- **THEN** 「推荐」显示「敬请期待」，不展示虚构游戏或发起推荐请求

### Requirement: Platform access through the composition root
组件 MUST 只通过 `src/lib/platform.ts`（或其导出的 `.svelte.ts` 状态模块）访问 `@online-gal/core` 与引擎包。本重构 MUST NOT 修改 `packages/` 下任何包的行为、IndexedDB schema 或 `astro.config.mjs` 中的隔离头与引擎挂载逻辑。

#### Scenario: No direct engine imports in components
- **WHEN** 在 `apps/app/src/components` 中搜索 `@online-gal/engine-`
- **THEN** 没有匹配

### Requirement: Build and check stay green
重构的每个阶段 MUST 保持 `pnpm --filter @online-gal/app build` 与 `pnpm --filter @online-gal/app check` 通过。

#### Scenario: Per-page milestone
- **WHEN** 任意一个页面重写完成
- **THEN** 上述两条命令 exit 0，且 `astro check` 报告 0 error
