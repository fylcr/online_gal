# 插件规则层（plugin-host）

`@online-gal/plugin-host` 是仓库内的 TypeScript 包。宿主显式创建 `PluginHost`，传入插件代码的加载函数，决定何时启动、授予哪些权限、派发哪些事件以及何时停止。

::: warning 安装不等于启动
Service Worker（SW）复用 `parseManifest` 和 `assertApiCompatible` 校验清单，安装后提供静态文件（如 `/__plugins/<id>/`），**不会执行插件代码或自动调用 `boot`**。页面可以自行加载文件，但站点尚未统一接入这套生命周期、服务图和游戏会话钩子。下文的钩子名和服务名都是示例，不是站点内置事件。

规则层只约束经宿主接口进行的操作，不隔离同一 JavaScript 环境中的代码，也不是同源页面的安全沙箱。直接调用 `boot` 时，宿主须先核实来源，不能仅凭清单自称 `official` 就信任代码。
:::

相关文档：[插件系统概览](./index.md) · [插件包与 manifest 字段](./package.md) · [SW 内核 API](./api.md)

## 最小示例

在能解析工作区包的 TypeScript 模块中运行。第三方插件先声明 `ui.notify`，宿主在启动成功后授权，再派发一次自定义钩子。无需挂载游戏或配置存储。

```ts
import { PluginHost, type PluginEntry, type PluginModule } from '@online-gal/plugin-host';

const host = new PluginHost({
  notify: (message, level) => console.info(level, message),
});
const entry: PluginEntry = {
  manifest: {
    id: 'demo.notice', name: '通知示例', version: '1.0.0',
    apiVersion: 1, provenance: 'third-party',
    capabilities: ['ui.notify'], hooks: ['demo.ready'],
  },
  load: (): PluginModule => ({
    setup() {},
    hooks: {
      'demo.ready'(_payload, ctx) {
        ctx.notify('已就绪');
      },
    },
  }),
};

try {
  const [registration] = await host.boot([entry]);
  if (registration?.status === 'active') {
    host.grant(registration.pluginId, 'ui.notify');
    const [result] = await host.dispatch('demo.ready');
    if (!result?.ok) console.error(result?.failure?.code);
  } else {
    console.error(registration?.failure?.code);
  }
} finally {
  await host.dispose();
}
```

正常输出 `info 已就绪`。去掉 `host.grant` 会得到 `capability-denied`；保留授权但不传 `notify` 则是 `capability-unavailable`。若在 `setup` 中就要通知，改在构造时传入 `grants: { 'demo.notice': ['ui.notify'] }`，启动后授权来不及。

## 启动与钩子

`new PluginHost(options?)` 的 `PluginHostOptions` 全部可选。`PluginEntry` 把 `manifest: unknown` 与 `load()` 分开：后者同步或异步返回 `PluginModule`。拆成独立模块时，可用 `load: () => import('./notice.js')` 延迟加载，模块须具名导出 `setup`，不要提前导入并执行插件。

1. `await host.boot(entries)` 串行处理各批次。先校验清单、精确匹配 `PLUGIN_API_VERSION`（当前为 `1`）、检查重复 ID、建立会话授权和预算，再检查服务冲突与依赖。未通过的条目不会调用 `load()`。`loaded` 表示已有记录，**不代表代码已加载**。
2. 同一依赖层并行调用 `load()`，再按计算出的依赖顺序逐个执行 `setup(ctx)`，不按下载完成顺序。服务发布成功后才转为 `active`。消费者等提供者激活后才开始加载。
3. `boot` 按**输入顺序**返回每项的 `PluginRegistration`：`pluginId`、`status`（`active` 或 `failed`）、`capabilities`、可选的 `failure`。单项失败不影响整批返回。`await host.register(entry)` 等同于取 `boot([entry])` 的唯一结果，依赖须已激活。
4. `await host.dispatch(hook, payload?)` 按激活顺序逐个调用活动插件的 `hooks[hook](payload, ctx)`，支持异步处理。清单的 `hooks` 仅声明意向，实际按模块上的处理函数派发，没有处理函数就跳过。返回的只读数组中，每个 `PluginHookResult` 含 `pluginId`、`ok`，以及成功时的 `value` 或失败时的 `failure`。

## 权限与 Host API

`capabilities` 是可授权范围，不是已获授权。`official` 默认只获声明过的 `vfs.read` 和 `ui.notify`，`third-party` 默认无授权。宿主用 `options.grants[id]` 预批，或在会话中调用 `host.grant(id, capability)` / `host.revoke(id, capability)`。授予未声明的权限会报 `capability-not-requested`。受权限控制的方法每次调用都检查授权，撤销对下一次调用生效，不回滚已完成的操作。

`HostApi` 构造冻结的 `PluginContext`（下表的 `ctx`）。**授权和提供实现是两件事**：已授权但缺少对应的游戏源、可写层、代理或通知回调时，调用报 `capability-unavailable`。

| 插件调用 | 所需权限 | 宿主选项与行为 |
| --- | --- | --- |
| `ctx.pluginId`、`ctx.now()` | 无 | 当前 ID；`clock()` 提供毫秒时间，默认 `Date.now()` |
| `ctx.log(...args)` | 无 | 向 `logger(record)` 写入 `pluginId`、`level: 'info'`、`message`、`at`；未配置则不输出 |
| `ctx.notify(message, level?)` | `ui.notify` | 调用 `notify(message, level)`；级别为 `debug`、`info`（默认）、`warn`、`error` |
| `ctx.vfs` | `vfs.read` | `source: GameSource`；只读游戏文件，支持 `list(dir?)`、`readFile(path)`、`readRange(path, offset, length)`、`size(path)`、`exists(path)`、`isDirectory(path)` |
| `ctx.store` | `vfs.write` | `store: WritableStore`；`read(path)`、`write(path, data)`、`remove(path)`、`list(prefix?)`，**读私有数据也需要此权限** |
| `ctx.net.request(request)` | `net.request` | `net: HostNetworkProxy`；只经宿主代理，不回退到 `fetch` |
| `ctx.use<T>(name)` | 需在 `requires` 声明 | 取得活动提供者的服务方法，见下节 |
| `ctx.plugins` | `plugins.manage` | 管理本宿主的运行会话，不操作 SW 安装记录 |

- **文件**：`vfs`、`store` 方法均异步，文件字节为 `Uint8Array`，读取返回副本。路径在规范化前检查，只接受不超过 4096 个字符的相对路径，拒绝盘符、UNC、前导斜杠或反斜杠、NUL 和任何 `..` 路径段（`path-outside-root`）。仅 `list` 可省略路径或传空串。区间偏移和长度须为非负整数；游戏源不支持区间读取时报 `capability-unavailable`，不会改读整文件。
- **私有存储**：路径相对于 `plugins/<pluginId>/`，不写游戏目录。`read` 未命中返回 `undefined`，`list(prefix)` 按目录边界过滤并返回相对该前缀的名称。
- **网络**：`HostNetworkRequest` 为 `{ url, method?, headers?, body? }`，异步返回 `HostNetworkResponse`（`{ status, headers, body }`）。头为字符串键值表，正文为 `Uint8Array`。目标白名单、凭据和限流由宿主代理负责。
- **特权管理**：仅 `official` 可声明 `plugins.manage`，第三方声明即 `manifest-invalid`。它不默认授予，`role: 'manager'` 也不代替审批。应由宿主按 ID 在 `grants` 中显式批准。`ctx.plugins` 提供 `list()`、`rejections()`、`grant(id, capability)`、`revoke(id, capability)`、`unload(id)`、`subscribe(listener)`，不能启动插件或转授特权。注意宿主自身的 `host.grant` 只检查会话和声明范围，不要把它直接交给插件。

## 服务图

`provides` 和 `requires` 填**服务名**而非插件 ID，不能依赖自己提供的服务。每个服务只有一个提供者，已激活者优先，同批按输入顺序，冲突者报 `service-conflict`。缺少提供者或出现循环依赖报 `dependency-missing`；提供者启动失败则消费者报 `dependency-failed`，不执行消费者的 `load()`。

例如，两个条目的 `load()` 分别返回下面的 `provider` 和 `consumer`。前者声明 `provides: ['demo.label']`，后者声明 `requires: ['demo.label']`。即使把消费者排在前面，它也能在 `setup` 中使用服务：

```ts
import type { PluginModule } from '@online-gal/plugin-host';

const provider: PluginModule = {
  setup() {
    return { 'demo.label': { text: () => '已就绪' } };
  },
};
const consumer: PluginModule = {
  setup(ctx) {
    const label = ctx.use<{ text(): string }>('demo.label');
    ctx.log(label.text());
  },
};
```

没有服务时 `setup` 可不返回值；声明了服务时，返回对象的键必须与 `provides` 完全一致，每个服务对象至少有一个方法，否则报 `service-invalid`。未声明的 `ctx.use` 报 `capability-denied`。消费者得到的冻结对象只暴露方法，每次调用都检查提供者是否仍为 `active`，停止后旧引用也报 `dependency-failed`。方法返回值原样传递，不要返回宿主句柄或可变的内部状态。

## 资源预算

`options.budgets` 按插件 ID 覆盖 `DEFAULT_BUDGETS` 的单个或两个字段，例如 `budgets: { 'demo.notice': { timeMs: 500 } }`。

| 来源 | `timeMs`（每次调用） | `memoryBytes`（每次会话） |
| --- | ---: | ---: |
| `official` | 5000 ms | 32 MiB |
| `third-party` | 1000 ms | 8 MiB |

- `setup` 和每次钩子分别开启时间窗口，包含等待异步操作的时间，不含 `load()`。宿主在受控调用的检查点和处理函数返回时检查。预算是**协作式**的，不能抢占同步死循环，也不能强制结束一直不返回的 Promise。
- 字节数按会话累计，不随钩子或垃圾回收重置。计入游戏文件读取、私有存储读写、网络请求体和响应体；`readRange` 按请求长度预扣，后续读取失败也不退还。这不是 JS 堆大小或磁盘配额。

## 异常、诊断与回收

按 `failure.code`（`PluginErrorCode`）判断错误，不要解析 `message`。`asPluginError` 保留 `PluginError`，其他抛出值转为 `plugin-failed`；模块缺少 `setup` 也会报此码。`setup` 或钩子中未处理的异常（包括 `budget-exceeded`）会使该插件转为 `failed` 并触发清理，其他未受依赖影响的插件继续运行。

| 要检查什么 | 宿主接口 |
| --- | --- |
| 未建立记录的拒绝 | `host.rejections`：如 `manifest-invalid`、`api-version-mismatch`、`duplicate-plugin-id`，不会替换原有活动插件 |
| 已建立记录的状态 | `host.plugins` 或 `host.get(id)` 返回的 `PluginRuntimeInfo` 含 `state`、`capabilities`、`provides`、`requires`、授权拒绝次数 `denials`、`budget`（`memoryBytes`、`elapsedMs`）及可选 `failure`。失败和卸载记录仍可查 |
| 状态变化 | `const unsubscribe = host.subscribe(listener)`；回调中重新读取状态，用完调用 `unsubscribe()` |

`host.get(id)` 找不到时返回 `undefined`，对未知 ID 授权、撤销或卸载则报 `unknown-plugin`。

- `await host.unload(id)` 只停止这次运行，不卸载 SW 中的包，也不删除私有存储。若它提供服务，先从最近激活的消费者开始，以 `dependency-failed` 停止依赖者。消费者清理期间提供者仍可应答，随后提供者转为 `unloaded`。
- 停止时先清空该插件的授权和 `ctx.plugins.subscribe` 订阅，再调用已载入模块可选的 `dispose()`，支持异步清理。不要在此时依赖已撤销的权限。清理抛错只记警告，不覆盖原失败原因。
- `await host.dispose()` 按激活逆序卸载仍在运行的插件。宿主可再次使用；同 ID 重新注册会建立新会话，不继承上次的临时授权。
