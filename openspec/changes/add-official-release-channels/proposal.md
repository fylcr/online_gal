## Why

在主站提供 v0.0.1alpha，并把版本选择交给插件系统。首个正式版发布前，自动频道有 Beta 用 Beta，否则用 Alpha；正式发布后自动频道只用正式版。用户仍可手动选择可用频道。

## What Changes

- 注册表分别发布正式、Beta 与 Alpha；默认优先级为正式 > Beta > Alpha，不按制品内部版本号猜测。
- 自动频道随发布切换；手动选定的 Alpha/Beta 不自动升级或跨频道，用户可恢复「跟随默认」。各版本沿用同一游戏库和存档。
- 为预发布配置不可变制品锁并执行现有签名门禁。生产和线上验收只用 `https://onlinegal.de5.net`，不使用隔离 Pages。

## Capabilities

### Modified Capabilities

- `plugin-system`: 官方发布频道、默认版本和签名制品装配。

## Impact

涉及插件内核、注册表和 Pages 构建。不换主站域名、不迁移游戏数据、不在本轮发布 Beta 或正式版。
