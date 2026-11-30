## ADDED Requirements

### Requirement: Official release channels follow publication priority

注册表 MUST 保留 `plugins` 作为正式频道，Alpha/Beta MUST 只列在独立 `channels` 内。对默认管理器，内核 MUST 优先使用合格的正式条目，否则仅使用 Beta（若存在），否则使用 Alpha。正式条目误填 SemVer 预发布时 MUST NOT 安装。正式版存在时，默认加载、日常更新和惰性恢复 MUST NOT 请求预发布制品。选定的候选校验失败 MUST NOT 自动回落到其他频道。

内核 MUST 支持显式选择已发布的频道与恢复跟随默认。手动选择 Alpha/Beta MUST 固定到本浏览器已安装的制品；用户可手动更新，驱逐缓存时只能按相同摘要恢复。更换管理器不得清空游戏数据。已冻结的 Alpha 管理器主动安装官方诊断插件时沿用 Alpha 频道，第三方插件规则不变。

#### Scenario: Only Alpha is released

- **WHEN** 注册表只有 Alpha 默认管理器
- **THEN** 首访内核只装载 Alpha；自动频道检查更新时跟进 Alpha

#### Scenario: Beta supersedes Alpha before stable

- **WHEN** 正式版未发布且注册表有 Beta 与 Alpha
- **THEN** 自动频道只安装 Beta；手动固定的 Alpha 不变

#### Scenario: Stable supersedes prerelease

- **WHEN** 正式版发布且仍提供预发布版本
- **THEN** 跟随默认的用户安装并更新正式版，不下载 Alpha/Beta；手动固定的预发布不会自动改变

### Requirement: Pages assembles previews from verified immutable artifacts

生产 Pages MUST 仅在完成正式签名配置且显式提供相应制品锁的情况下发布预发布频道。构建 MUST 校验归档和 manifest，冻结 Alpha 还须校验锁定的引擎制品。签名或锁失败 MUST 令构建失败。配置预发布制品锁且未明确发布正式版时，构建 MUST 以中性引导页作为静态根，由内核验签后装载对应版本。

生产及线上验收 MUST 使用 `https://onlinegal.de5.net`，不再使用隔离 Pages。正式开放前仍 MUST 完成 prepare-internal-alpha 2.3 与 4 节、plugin-system 12.5、site-setup 9.5/10.3/7.6/9.6 适用的验收。

#### Scenario: Missing production signing configuration

- **WHEN** 生产 Pages 配置了预发布制品锁但未完成签名配置
- **THEN** 构建失败，当前线上部署不变
