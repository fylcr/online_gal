## Why

在主站的插件系统内提供可手动选择的 v0.0.1alpha，不让每个访问者自动切换到 Alpha。为正式版保留独立的更新来源，Beta 不随本轮发布。

## What Changes

- 注册表可单独列出 Alpha、Beta 制品；原有默认条目保持正式频道。
- 用户可在插件系统切换官方管理器版本或返回正式频道，沿用同一游戏库和存档。
- Pages 只在显式配置并满足现有签名和发布门禁后提供 Alpha；使用原 GitHub Actions 已验证的不可变制品。

## Capabilities

### Modified Capabilities

- `plugin-system`: 选择官方发布频道、自动更新隔离和制品发布。

## Impact

插件内核、注册表、Pages 构建及设置入口。不会更换主站域名、游戏数据或默认管理器，也不会创建 Beta 标签。
