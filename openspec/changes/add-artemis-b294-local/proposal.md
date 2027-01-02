## Why

artemis 的独立宿主与历史 Artemis 构建不共用 ABI。提供者已同意公开其处理的源码，并指定 `fylcr/artemis` 为更新来源。将独立播放器纳入主仓，避免历史 SDK、旧 worker 或不配套的加载器混入发布。

## What Changes

- 以 `ports/artemis/source/` 中的 C++ 源码构建唯一的 standalone 运行时。移除 compat、SDK 桥、旧 workflow、复制脚本与配置回退。
- Alpha 固定引擎发行包、逐文件摘要及第三方声明。本机开发使用同样的安装目录。Beta 仍限 ONS/KiriKiri。
- 使用既有游戏库、只读 VFS、可写存档和会话接口。研发包及附属工具单独归档，不随主站分发。

## Capabilities

### New Capabilities

- `artemis-b294-local`：artemis 的独立宿主、本机开发与 Alpha 发布门禁。

## Impact

涉及 ports、Artemis provider、应用构建、Alpha 管理器及频道锁；不新增后端、插件路由或前端框架。旧构建配置不再生效。
