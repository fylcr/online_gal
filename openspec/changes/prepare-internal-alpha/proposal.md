# Proposal

## Why

当前启动 `v0.0.1alpha` 候选构建，按公开版本的标准构建、验收和发布；稳定后再单独启动 Beta。Alpha 需要整合现有前端候选、限制发布的引擎，并让玩家能在浏览器内查看和主动分享诊断信息。

## What Changes

- 本轮按正式版本的 GitHub Actions → GitHub Release → Cloudflare Pages 链路构建和部署，页面与发布记录标明 `Alpha`，不使用 Beta 编号。不新增内测账户、访问白名单或专用生产旁路。稳定后另行构建 Beta，本轮不提前创建 Beta tag。
- 盘点、收敛 `redesign-frontend` 的候选改动，在同一个已提交的 Alpha 候选版本上核对外壳、主题、游戏库、搜索和本地导入。候选中撤掉的已验收功能不能静默算作替换。
- 本轮只提供 ONScripter Yuri WASM 和 KRKRSDL3 WASM。引擎实机验收以从 Alpha 游戏库启动真实游戏并出现可辨认的游戏画面为准；存读档等深度回归不作为本轮引擎门禁。不随包提供旧 Kirikiroid2 Web、ONS/KAG3 解释器或其他引擎，也不删除它们的源码。
- 通过官方日志插件提供管理器、内核和两个引擎的本地诊断，支持查看、清空和主动导出。插件延迟启动；下载失败、被禁用或卸载时，不阻塞首屏、游戏启动或现有错误提示。

## Capabilities

### New Capabilities

- `internal-test-build`：Alpha 版本身份、精确的引擎范围、候选前端功能回归和正式交付验收。
- `local-diagnostics-plugin`：受控结构化事件、有限的本地留存、查看与主动导出、插件故障降级。

### Modified Capabilities

- 无已归档基线规格被修改。公开 Beta 的计划保留，但不作为此次执行入口。前端与插件系统的边界沿用 `redesign-frontend` 和 `plugin-system`。

## Impact

- `frontend` 负责前端候选收敛、诊断面板与相关浏览器回归；`krkr-engine` 负责 KRKRSDL3 产物、适配和运行日志；`small-task-operator` 核对 ONS 产物；`plugin-system` 与 `krkr-engine` 协调构建配置和引擎注册。
- `plugin-system` 负责官方日志插件、受控日志协议及 K21 官方管理器构建与装配；`admin-system` 核对 Pages 现有部署阶段和签名先决条件。继续复用已有站点，包括现有的管理权限边界；本次不扩展 Pages Functions 或服务端日志。
- 实施范围与验收顺序见 `tasks.md`。各负责人分别提交，再从同一个已审查的提交构建。先完成候选制品和集成启动预检，通过后按正式流程切换；线上只在 `https://onlinegal.de5.net` 验证，保留上一已验签的可用制品用于回滚。
