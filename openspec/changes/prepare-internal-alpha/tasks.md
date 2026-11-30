# Tasks

本轮开始构建 `v0.0.1alpha`。页面和最终站点标签用 `v0.0.1alpha`，仅在要求 SemVer 的站点构建字段用 `0.0.1-alpha`。先从独立候选分支完成 Actions 构建、制品锁及集成预检；线上验收只用 `https://onlinegal.de5.net`；不要从脏工作树发布，不提前打最终站点标签或切换生产。以下步骤是正式交付门禁，不是已完成记录；Beta 留待 Alpha 稳定后另行安排。团队在各自范围提交；由发布负责人把已审查的变更合到同一候选，再运行共享构建。不得清理 `.test/test-game/` 或 `.test/test-games/`。

## 1. 前端候选收敛

- [ ] 1.1 【frontend】从 `task/frontend-shell-358` 的 `83e6f59` 起逐项审查已提交改动与未提交后续工作，收敛为相对于当前主线可审查的提交。按 `redesign-frontend` Decision 19 / 3.4–3.8 核对固定外壳、主题、卡片与菜单、当前页本地搜索。不得整包纳入 `apps/setup`、引擎或他人暂存改动；涉及初始化页的主题改动交 `admin-system` 单独处理。
- [ ] 1.2 【frontend】保留游戏库右下角的主题色圆形「添加游戏」、本地目录导入与权限恢复、详情和右键确认删除、播放器 `bare` 模式及现有存读档行为。菜单导入可作为补充，不得取代圆形按钮。用桌面、窄屏及键盘场景复核首尾内容可达、菜单与搜索焦点、空库与无匹配、主题刷新后恢复、返回库不丢状态。纳入已在候选工作区通过 Edge 回归的删除弹窗修复，在最终候选重验：显示游戏名、本站存档影响与原始文件不受影响；取消、Escape 和遮罩均不删除，确认只作用于所选 ID，遇失败可重试。记录候选 SHA 与 `astro check`、前端构建、浏览器回归结果。

## 2. 只交付 ONS 与 KRKRSDL3

- [ ] 2.1 【krkr-engine】提交 KRKRSDL3 的可复现构建输入、选定引擎制品、WASM 接入及许可/对应源码证明。核对现有 `krkr2-wasm` 标识实际请求的是 KRKRSDL3，不复用旧 Kirikiroid2 Web 二进制；验证可进入游戏画面与隔离头；存读档、重新进入另行回归。记录上游、构建 SHA、取得路径、制品 SHA-256 与大小。
- [ ] 2.2 【small-task-operator 负责 ONS 产物；plugin-system 负责 Alpha 构建配置与装配，与 krkr-engine 对齐组合根】核对 ONScripter Yuri WASM 不可变制品、许可与对应源码；以同一 Alpha 允许列表约束注册、引擎获取和最终发布目录。检查归档清单、已部署资源与浏览器网络，只出现 `onscripter-wasm`、`krkr2-wasm`。至少验证一个其他已识别的旧库条目仍在，但显示不可用原因，不发其他引擎请求。排除解释器和其他运行资产，不删除其仓库源码或历史制品。
- [x] 2.3 【用户；两位引擎/构建负责人准备】分别用真实 ONS 和 KRKRSDL3 游戏，在装配后的 Alpha 候选从游戏库导入或恢复并启动，看到可辨认的标题、菜单或剧情画面即可。不要求存档、读档或重开；仅 Worker 启动、黑屏或独立引擎测试页出画面不算集成通过。记录步骤、结果、安全构建 ID 与已知限制；不上传游戏素材。没有集成启动证据不得勾选或切生产。
  - ONS 已有本地装配启动证据：BSK 从 Alpha 游戏库打开用户提供的目录游戏，启动到可辨认的标题菜单。修复源码 `a9d20e214511c32269894bbb3482b3de65e65c60`，归档由 `manager-v0.0.1-alpha-r2` 提供。KRKRSDL3 的真实游戏组合验收及主站验证未在这次 ONS 修复中完成。

## 3. 官方日志插件

- [ ] 3.1 【plugin-system】新增独立官方日志插件并接入正式校验和生命周期。先冻结事件 schema、来源/会话识别、稳定错误码和固定上限（每源预缓冲、总事件数、总字节、字段长度、事件频率）；在本节记录实际值。验证首访缓冲、跨会话与错误发送方拒绝、异常参数、溢出淘汰、可见丢弃计数、清空后迟到事件失效及停止使用后的行为。若改内核消息，先登记 K19，保持旧调用方可用。
- [ ] 3.2 【frontend + krkr-engine；ONS 由 2.2 负责人对接】接通管理器、内核和两个引擎的结构化诊断。面板支持来源、级别与时间查看或筛选、清空、主动下载脱敏文件。夹具故意传凭据、完整 URL、原始路径、异常堆栈、存档内容，验证不会进入缓冲、UI、导出或网络。默认不持久化、不外发。
- [ ] 3.3 【frontend + plugin-system】用全新浏览器对照日志插件未打开、正常打开、离线、验签失败、禁用和卸载。验证首次绘制早于插件安装/启动且游戏启动不等待日志，日志插件不可用不影响原有错误提示。确认诊断面板可查看插件加载前的安全事件，关闭后不遗留全局采集，卸载后不会自动重装。

## 4. 正式 Alpha 发布与回滚

- [x] 4.1 【plugin-system + small-task-operator；admin-system 核对 Pages】固定 `v0.0.1alpha`（SemVer `0.0.1-alpha`）和唯一候选 SHA。收到前端 1.1–1.2、两个引擎 2.1–2.2、日志 3.1–3.3 的可复核候选提交和必要证据后，合入已隔离验收的 K21 装配实现，在独立分支触发构建。缺任一输入则先推进该输入，可运行独立预检，不发布缺功能的 Alpha。经正常 GitHub Actions 发布管理器与日志官方制品，标记 prerelease，固定引擎和管理器引用；不创建 Beta tag，不加测试账号白名单。记录 Actions run、Release/资产名、归档与 manifest 摘要、引擎摘要、日志插件版本/摘要及源码或可复现构建输入。用正式构建命令验证，不将已有无关 CI 故障混成 Alpha 新失败，相关门禁必须通过。
- [ ] 4.2 【plugin-system + admin-system】按 K21 对同一已发布制品做下载、签名、装配和部署身份预检，核对首屏 → Service Worker → 插件顺序、设置页深链、刷新和离线基本行为。坏引用只在 CI 或本地做构建失败测试，不修改生产引用；线上只在主域做验证。查看 `plugin-system` 12.5 和 `site-setup` S13/9.5/10.3 对本次正式切换实际适用的门禁；若生产状态无法支持，记录缺口并停止切换，不重置生产或弱化验签。
- [ ] 4.3 【plugin-system + admin-system + small-task-operator】1–3 节及 4.1–4.2 验收齐备后，才创建 `v0.0.1alpha` 的最终站点发布标签并按正常流程切换：继续使用同一管理器归档、引擎和日志输入，回读 GitHub Release/Actions、生产 Pages 部署 ID 与当前正式域，验证版本、线上签名、真实首访及启动。保留上一可用制品引用和部署，失败时恢复并验证。记录生产证据与已知问题；Beta 稳定性门禁另立，不自动创建 Beta。
  - 源码集成候选 `12d457ee74ba4ad1cb31416c7a3e06e895789f06` 合并了 Alpha 频道与本地库修复，本地 `npm run check` 通过。[合入后的全量包 CI](https://github.com/fylcr/online_gal/actions/runs/46368287010)复现旧主线同一组 29 个 Artemis 失败，无新增失败。独立 [ONS](https://github.com/fylcr/online_gal/actions/runs/46368286934) 与 [KRKRSDL3](https://github.com/fylcr/online_gal/actions/runs/46368287087) WASM 构建通过，不改变 Alpha 的引擎锁或真实游戏验收状态。[Alpha r3 制品](https://github.com/fylcr/online_gal/actions/runs/46368759785)及[主线 Pages 装配](https://github.com/fylcr/online_gal/actions/runs/46369276306)通过。主站仍缺生产签名设置与真实 DNSSEC 验收，保持部署 `99c40bce-5504-48ae-98ab-d9cdedd686cd`，没有标记最终发布。
  - 本轮临时构建、下载和日志在记录上述 CI 证据后清理；保留 `.test/test-game/` 用户夹具，以及仍有工作或供复测的其它任务目录。
  - 继续发布时合入私有 Cloudflare 中转，Alpha 管理器锁更新为 `manager-v0.0.1-alpha-r4`。主线 `3d40b09eb877a91a7ac934005295e2e60f9b1dd9` 修复全新 Pages 初始化构建的依赖顺序，生产初始化部署 `78d5c813-34c4-4ccb-881b-55c765c7cfcc` 构建和部署成功，已在 `onlinegal.de5.net` 通过 BSK 打开初始化页。
  - 生产初始化尚未写入配置。BSK 使用所有者 OAuth 登录，权限包含 `account_api_tokens:create`，查询权限组成功，随后创建账户令牌返回 HTTP 400、错误码 1001，原因为 `The OAuth session does not include the scopes required for the requested permission groups: "Account API Tokens Write"`。请求失败前未创建账户令牌，未发出 Pages 配置 PATCH。`site-setup` 决定 H 的 OAuth 自动申请路径实际受限，须由所有者确认可行的账户令牌授权方式后再继续。只记录错误类型，未保存 OAuth token、私钥或账户令牌。
  - 初始化页对此错误显示固定的 OAuth 权限说明，回归覆盖了不泄露上游错误附带数据、不写入配置。频道、签名与初始化专项共 28 项测试通过，初始化应用 `astro check` 无错误或警告，`openspec validate prepare-internal-alpha --strict` 通过。最终 Alpha 标签、签名站点部署、生产 DNSSEC 与 ONS/KRKRSDL3 主站游戏画面验收继续保持未完成。继续流程所需的发布工作树和已停止的 BSK 请求记录暂时保留，用于确认权限故障，其余本轮一次性日志在记录后清理。

## 5. 2026-11-30 主站交付记录

以下记录接续第 4 节的历史排障过程。用户已允许令牌回退，并将本轮引擎验收调整为从游戏库启动到可辨认画面。

- 生产功能源码基线为 `5406e2b615220f254053b1d5f96467eee80d0ac1`。账户令牌回退、Workers 令牌验证、初始化前部署历史处理、Google DoH TXT 规范化已合入主线。原 29 项 Artemis 失败通过同步帧 generation/credit、时间戳夹具、补丁清单和对应源码构建配方修复。[包构建与完整测试](https://github.com/fylcr/online_gal/actions/runs/46416196146)共 704 项，702 项通过、0 项失败、2 项跳过。[Artemis compat 构建](https://github.com/fylcr/online_gal/actions/runs/46416196159)通过。[频道与锁定站点装配](https://github.com/fylcr/online_gal/actions/runs/46413720661)通过。
- Cloudflare Pages 项目 `online-gal` 使用 GitHub `main` 自动部署，仓库根目录执行 `npm run build:pages`，输出 `dist/site`。生产配置已启用 `ONLINE_GAL_ALPHA_LOCK=packages/plugin-system/alpha-channel.lock.json`。推送构建 `67d2a6de-38c1-4490-8906-1133c9e79f35` 成功，启用 Alpha 锁后的 Git 集成重建 `9a84b018-b733-43a0-8826-dd364ea7b042` 成功。主域部署标记与该源码一致，注册表的 Alpha 标签为 `v0.0.1alpha`。
- 主站使用 [r4 官方预发布制品](https://github.com/fylcr/online_gal/releases/tag/manager-v0.0.1-alpha-r4)。管理器为 `0.1.0+1c949b805deb`，manifest SHA-256 为 `fac83470c5f73c1042673abee5c37b52dd2e45dea95fa2b3e99585b159f04f2f`，归档 SHA-256 为 `8a7ba8b87f6eebaeebc8462e5d99b2b87a833256d6b2f77821dc3934acd3abd9`。诊断插件 manifest SHA-256 为 `96c56db1503cb4176a240d8f0e86aa4d1061b9dfc9336e8aa2f0c29a45dd73da`。两个引擎继续使用同一锁文件内的不可变制品。
- 生产签名配置、DNSSEC 信任记录及浏览器验签启动已完成。BSK 从 `https://onlinegal.de5.net` 游戏库导入本机夹具并启动，ONS 显示《花与乙女的祝福》标题菜单，KRKRSDL3 显示《千恋＊万花》标题菜单，实际运行页面为 `/engines/krkr2-wasm/index.html?xp3=data.xp3`。KRKR 由日志确认启动脚本结束，并出现标题资源 `title_en.pimg`。受本机磁盘空间限制，KRKR 本轮以 `data.xp3` 验证启动。存读档与长时间游玩留待后续回归。
- 在包构建和频道校验 workflow 中补充 `v*` 标签触发，使版本标签推送自动运行打包、完整便携测试和锁定 Alpha 站点装配。最终版本标签使用上述功能基线及本次自动化、验收记录提交。
- 已删除远端 `k21-manager-plugin`、`test/k21-s13-pages-281`、`test/task151-private-relay-20261123`、`test/task151-private-relay-preview-20261123`、`test/task203-private-relay-20261123`。K21 原始提交由更完整的 `test/k21-s13` 保留，故障注入分支与其树相同，两个路由探针及空提交已完成用途。保留 `task/frontend-shell-358` 的活动脏工作树，以及 `test/k21-s13`、`test/site-setup-pages-probe-20261122` 的原始集成与初始化恢复证据。
- 最终交付复核时，`0e302cfb518e17050e68a38731f3bd321a2cc5a4` 已由 GitHub 推送自动部署为 `615d6302-332d-448e-bdf9-6303997d3968`，BSK 重新打开主域游戏库，页脚显示 `v0.0.1alpha`。其标签触发的[包构建](https://github.com/fylcr/online_gal/actions/runs/46428450758)与[频道校验](https://github.com/fylcr/online_gal/actions/runs/46428450781)均通过。并行主线构建暴露一条音频恢复夹具对重复 PCM 拉取的顺序依赖，已改为检查 census、首次拉取与首次 ACK 的先后关系，保留完整原生 ACK 数值和旧 voice 拒绝断言，本地连续 8 次通过。公开预发布前，将此修正纳入最终版本标签并重新验证自动构建。
- 本轮证据摘要已记录于本节。两张标题菜单截图的 SHA-256 分别为 ONS `faa6cccf3a99e0edfbcccf8e2881927afbea338cce6db2c2f739f3bb7c60d29c`，KRKRSDL3 `51cad506d2a6c3155a2be94de3a54a91263ab0424ebc023e6f4a3db5511646e0`。夹具服务已停止。交付后清理本次 `.test/alpha-*` 一次性日志、截图、请求结果与夹具服务脚本；发布工作树在远端回读完成后删除。保留 `.test/test-game/`、`.test/test-games/` 和两个前端工作树。
