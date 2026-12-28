## Why

B294 的独立宿主和已有的 Artemis compat worker 使用不同 ABI。直接替换 WASM 会把不配套的加载器和引擎放在一起，也会把仅供本地研发的材料带到站点。需要让开发者在真实游戏库和会话中测试 B294，而不改变用户的默认运行时。

## What Changes

- 单独允许显式启用的 B294 本机实验；不恢复 Artemis 常规适配，不扩大 Alpha、Beta 或 Pages 发布范围。
- 直接从研发 ZIP 校验并提供五个配套文件。沿用 `artemis` 标识，连接平台的目录、区间读取、游戏内存档与会话生命周期。
- 全量资料、分析工具和许可在独立的私有 Git 仓库留档，主项目不提交原始研发包、游戏、SDK 或外部二进制。

## Capabilities

### New Capabilities

- `artemis-b294-local`：本机开发模式的资源门禁和 Artemis 独立运行时。

## Impact

修改应用的开发入口、Artemis provider 和相关测试，沿用 VFS 与存档接口。无新依赖、服务端 API、Service Worker 路由或引擎发布流程。
