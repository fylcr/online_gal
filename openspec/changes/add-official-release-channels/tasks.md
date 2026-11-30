## 1. Implementation

- [x] 1.1 在主站稳定构建上接入独立官方频道、插件系统入口和安全更新策略。
- [x] 1.2 从 GitHub Actions 锁定 Alpha 管理器、日志和引擎，装配不改变静态根页。
- [ ] 1.3 验证频道切换、自动更新、坏锁失败与浏览器行为，记录 Actions / Pages 证据。

## 2. Production

- [ ] 2.1 完成原 Alpha 验收、管理员签名与站点初始化门禁；仅在通过后才在主站 Pages 配置 `ONLINE_GAL_ALPHA_LOCK=packages/plugin-system/alpha-channel.lock.json` 并部署。确认首访正式版、手动选 Alpha、手动切回正式版，并保留上一部署；不创建 Beta。
