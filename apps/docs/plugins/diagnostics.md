# 官方诊断插件

`online-gal.diagnostics` 是一个可以卸载的 **Worker 插件**，不是管理器。它提供 `/__plugins/online-gal.diagnostics/diagnostics-worker.js`，没有供玩家打开的首页。安装只会准备脚本，不会启动后台记录服务，也不会自动增加菜单。

## 查看本页诊断

先在[控制页](./usage.md)确认站点提供诊断插件。当前官方 Alpha 管理器已接入部分事件采集，源码有 `Diagnostics.svelte` 面板组件，但主界面没有挂载常驻的「诊断」按钮。设置中写有「诊断信息」也不表示能在这里导出记录。

**在接入了面板的管理器中**，点「诊断」读取当前页面的快照。若提示不可用，确认联网和频道后点「安装诊断插件」或「重试连接」。可按来源、级别、时间筛选，点「刷新」读取新快照。诊断不可用时，仍应保留原有的导入、启动和错误提示。

- 「下载脱敏 JSON」保存 `online-gal-diagnostics.json`，包含本页快照的**全部**事件和丢弃计数，不只当前筛选出的行。分享前请自行检查内容。
- 「清空记录」清掉当前会话记录，不删除已下载的文件。关闭面板或离开页面会结束会话。事件不自动写入磁盘或上传；停用偏好可保存在浏览器中。
- 没有面板时，反馈插件问题可直接提供[内核错误码、版本和操作步骤](./api.md)，不必收集游戏资源或浏览器完整日志。

## 在管理器中接入

以下是**仓库内管理器**的用法，假定代码位于 `apps/app/src/components/`。`../lib/diagnostics` 转出 `packages/plugin-system/src/diagnostics/client.ts` 的接口，不是浏览器全局变量或独立发布的 npm SDK。

```ts
import { DiagnosticsError, openDiagnostics } from '../lib/diagnostics'

// 只在用户明确点击「安装」时传入 true。读取一次后就释放资源。
async function readOnce(install = false) {
  try {
    const panel = await openDiagnostics({ install })
    try {
      return await panel.snapshot()
    } finally {
      panel.close()
    }
  } catch (error) {
    if (error instanceof DiagnosticsError) return { error: error.code }
    throw error
  }
}
```

长期开着面板时只调用一次 `openDiagnostics`。保留返回对象，在用户刷新时重新取快照，在组件销毁、页面离开时 `close()`。不要不断开关来轮询。

| 接口 | 行为 |
| --- | --- |
| `openDiagnostics({ signal?, install? } = {})` | 返回 `Promise<DiagnosticsPanel>`。默认仅连接已安装的官方包；`install: true` 才允许按需安装。等待 SW 控制、检查来源和证明状态、与 Worker 握手，打开阶段限时 8 秒。已有面板时返回它，正在连接时重复打开会失败。 |
| `panel.snapshot()` | 返回 `Promise<DiagnosticsSnapshot>`，包含只读 `events` 数组和 `dropped` 计数。 |
| `panel.clear()` | 返回 `Promise<void>`。令在途请求过期，切换记录批次并清空缓冲；旧引擎回调也会失效。 |
| `panel.close()` | 同步关闭端口、终止 Worker、丢弃缓存。传给 `openDiagnostics` 的 `AbortSignal` 也可结束会话。 |
| `recordManagerReady()` | 管理器挂载时调用；记录启动，以及当时是否已受 SW 控制。 |
| `recordManagerDiagnostic(input)` | 记录一条管理器事件，例如 `{ code: 'import-failed', count: 1 }`。 |
| `beginEngineDiagnostics(source)` | 绑定一个引擎实例，返回 `{ onDiagnostic(input), end() }`。把回调交给适配器，退出时调用 `end()`；后一次绑定会使旧实例失效。 |
| `stopDiagnostics()` / `setDiagnosticsEnabled(enabled)` | 前者结束采集并清空本页状态；后者设置停用偏好。重新允许后仍需打开面板才能建立新会话。 |

客户端先读 `state`，只使用来源为 `official:online-gal.diagnostics` 且未标记 `revoked`、`unverified` 的同 ID 插件。连接使用独立的 `MessageChannel`。切换管理器、卸载此插件或更换 SW 控制器会中止连接。这是该插件的内部协议，不是所有插件通用的消息总线。

## 事件格式和限制

输入只接受 `code`、可选的 `count`（0–1,000,000）和 `durationMs`（0–3,600,000），数值必须是整数。不要传路径、文件名、URL、报错正文、堆栈或任意扩展字段。客户端根据来源和事件码填写 `v: 1`、`source`、`level`、`phase`、`at`（毫秒时间戳）和 `version`（诊断协议实现版本，不是管理器版本）。

| 来源 | 允许的事件码 |
| --- | --- |
| `manager` | `manager-ready`、`import-failed`、`launch-requested`、`launch-failed`、`plugin-install-failed` |
| `kernel` | `manager-install-failed`、`worker-ready`，由客户端根据内核状态记录 |
| `onscripter-wasm`、`krkr2-wasm` | `engine-started`、`engine-start-failed`、`engine-runtime-failed`、`engine-stopped` |

首次连接前，每个来源最多暂存 24 条。每个来源 5 秒内最多接受 16 条。Worker 最多保留 256 条且事件数组不超过 48 KiB，越界时淘汰较早记录。无效输入、限流和容量淘汰都可能增加 `dropped`，所以空列表不能证明没有发生错误。

错误码 `diagnostics-disabled` 表示已停用，`diagnostics-unavailable` 表示暂时无法连接或安装，`diagnostics-expired` 表示请求或会话已失效，`diagnostics-invalid` 表示快照格式不合法。协议还定义了 `diagnostics-rate-limited`；当前事件超频通常只计入 `dropped`。不要用重复安装来处理限流或停用。
