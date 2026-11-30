## 1. Implementation

- [x] 1.1 支持自动频道优先级（正式 > Beta > Alpha）、手动固定及恢复默认，覆盖更新和惰性恢复。
- [x] 1.2 锁定 Alpha 管理器、日志和引擎，支持独立 Beta 锁与正式发布日期控制；预发布根页由内核验签引导。
- [ ] 1.3 验证默认频道、切换、更新、坏锁失败，记录 Actions 与主站浏览器证据。
  - 本地 17 项频道与签名测试通过；用冻结归档成功装配 Alpha-only 注册表。Beta 用测试夹具覆盖，未发布 Beta。
  - BSK 在 `https://onlinegal.de5.net/__kernel/` 确认线上仍是旧内核，没有官方频道选择；这只是部署前基线，不是新版验收。

## 2. Production

- [x] 2.1 完成本轮 Alpha 验收、管理员签名和站点初始化门禁。通过后仅在主站 Pages 配置 `ONLINE_GAL_ALPHA_LOCK=packages/plugin-system/alpha-channel.lock.json`，保留上一部署；用 BSK 在 `onlinegal.de5.net` 验证首访 Alpha 和插件系统。不要创建 Beta 或正式版。
  - 主站仍未开放 Alpha，生产签名和主域验收保持待完成。
  - ONS：修复 Alpha 归档遗漏 Worker、本地大文件读取和画布尺寸问题，锁更新到 `manager-v0.0.1-alpha-r2`（源码 `a9d20e214511c32269894bbb3482b3de65e65c60`，[Actions 发布](https://github.com/fylcr/online_gal/actions/runs/46362517969)）。BSK 在本地装配候选中从游戏库启动用户提供的 ONS 游戏，看到可辨认的标题及菜单。按调整后的门槛没有要求存读档；此结果不是主站验收。
  - [r3 构建与制品回读](https://github.com/fylcr/online_gal/actions/runs/46368759785)通过。候选锁已切到 `manager-v0.0.1-alpha-r3`（源码 `bcdee5d73d2e0d03dc837aafb9090474982641d7`），把「设置 → 插件系统」入口装入管理器归档；ONS、KRKRSDL3 和诊断插件制品摘要均未变。[主线 Pages 装配校验](https://github.com/fylcr/online_gal/actions/runs/46369276306)在 `822286c110293138e7275c2488eb19f65a62bf73` 通过，使用正式 `build:pages` 入口在 CI 验证锁、Alpha 根页面和设置入口。Cloudflare 标记这些源码提交跳过部署，BSK 复核生产仍是旧版本；CI 装配通过不代表线上验收。
  - 主站现以生产签名启用 Alpha 锁：Git 集成部署 `9a84b018-b733-43a0-8826-dd364ea7b042` 在 `onlinegal.de5.net` 回读正确频道、管理器、诊断制品；BSK 已验证浏览器启动和 ONS、KRKRSDL3 真实游戏标题菜单。完整制品摘要、测试和回滚记录见 `prepare-internal-alpha/tasks.md`。上一部署可供回滚。
