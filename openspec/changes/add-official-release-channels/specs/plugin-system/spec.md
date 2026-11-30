## ADDED Requirements

### Requirement: Official release channels are opt-in

注册表 MUST 保留原有 `plugins` 作为正式频道，Alpha/Beta MUST 仅位于独立的 `channels` 条目。内核 MUST 接受官方安装参数 `channel: stable | alpha | beta`，默认正式频道。首访、后台更新、手动检查正式更新及惰性资源恢复 MUST NOT 安装 Alpha/Beta；正式条目误填 SemVer 预发布版本时 MUST NOT 安装。预发布版本 MUST 仅在用户明确选择时安装或更新，缓存驱逐时只能恢复同一 manifest 摘要。已选频道及版本 MUST 按浏览器独立保存，允许手动回到正式频道，切换 MUST NOT 清空游戏数据。第三方插件来源规则不变。已冻结的 v0.0.1alpha 管理器在用户主动安装官方诊断插件时沿用 Alpha 频道。

#### Scenario: First visit and routine updates stay stable

- **WHEN** 访客首次访问或检查正式更新且注册表列出 Alpha 与 Beta
- **THEN** 只查询正式条目，不下载任何预发布插件制品

#### Scenario: Explicit preview selection and return

- **WHEN** 访客在插件系统中手动选择 v0.0.1alpha
- **THEN** 内核原子替换并启用该浏览器的官方管理器；另一个浏览器仍默认正式版
- **AND** 新的 Alpha 或 Beta 不会自动替换已选择的版本；用户可以手动切回正式频道

### Requirement: Pages assembles previews from verified immutable artifacts

生产 Pages MUST 仅在已有正式签名配置且显式提供制品锁的情况下提供 Alpha。构建 MUST 验证归档、manifest 与允许的引擎文件，再发布经签名自验的管理器及诊断制品。签名或锁失败 MUST 令构建失败。静态根页 MUST 来自正式频道。冻结的 v0.0.1alpha 管理器制品保留原 manifest、字节与摘要；展示版本从明确的频道标签读取，不依赖旧制品 manifest 的版本编号。正式开放前仍 MUST 完成 prepare-internal-alpha 2.3 与 4 节、plugin-system 12.5、site-setup 9.5/10.3/7.6/9.6 适用的验收，不因改为可选频道而跳过。

#### Scenario: No preview on unsigned production

- **WHEN** 生产 Pages 配置了 Alpha 制品锁但未完成签名配置
- **THEN** 构建失败，当前线上部署不变
