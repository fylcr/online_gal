# Service Worker 内核 API

要查看或切换插件，打开主站的 <a href="/__kernel/" target="_blank" rel="noopener">插件系统</a>。要在管理器或插件页面里实现这些操作，用同源 `fetch` 调用 `/__kernel/api/`。**请求由控制当前页面的 Service Worker（SW）处理，改动只作用于当前浏览器里这个站点的插件。** 它不是远程服务器 API，不能用命令行请求代替。

内核负责安装、验证、更新和提供文件。`activate` 只选择由哪个管理器提供站点页面，不会启动普通插件、执行 `setup` 或授予权限。代码加载和运行期接口见[插件规则层](./host.md)，手动操作见[使用指南](./usage.md)。

## 接口速查

以下为全部插件管理接口。路径从主站根目录开始，不加 `/docs` 或尾斜杠。成功均返回 HTTP `200`、`Content-Type: application/json`、`Cache-Control: no-store`。表中 `?` 表示可省略的字段。

| 方法与路径 | JSON 请求体 | 成功响应结构 |
| --- | --- | --- |
| `GET /__kernel/api/state` | 无 | `{ ok: true, kernelVersion, defaultManager, activeManager, lastUpdateCheck, plugins }` |
| `GET /__kernel/api/registry` | 无 | `{ ok: true, registry, defaultChannel }` |
| `POST /__kernel/api/install` | `{ source, activate?, channel? }` | `{ ok: true, plugin }` |
| `POST /__kernel/api/activate` | `{ id }` | `{ ok: true }` |
| `POST /__kernel/api/uninstall` | `{ id }` | `{ ok: true }` |
| `POST /__kernel/api/update` | `{}` | `{ ok: true, updated, failed }` |
| `POST /__kernel/api/reset` | `{}` | `{ ok: true }` |

- 只能从受控页面发起非导航请求。直接在地址栏打开 API 或用表单导航，即使是 `GET` 也会被拒绝。`HEAD` 不是管理 API 的读取方法。
- `POST` 发送 `Content-Type: application/json` 和 JSON **对象**。没有参数也发 `{}`，不要发空请求体、数组或 `null`。`id` 和 `source` 按各自接口要求传非空字符串，不放在查询串里。
- 失败响应为 `{ ok: false, error: { code, message } }`。按 HTTP 状态和 `error.code` 处理，不要解析 `message`。批量更新另有逐项失败列表，见下文。

## 先读取本地状态

在主站受控页面的浏览器控制台或 ES 模块中运行。下面的 `kernel` 是示例封装，不是全局 SDK。后续示例复用它。

```js
async function kernel(name, body) {
  if (!navigator.serviceWorker?.controller) {
    throw new Error('页面尚未受内核控制，请等待接管或正常刷新后重试');
  }
  const response = await fetch(`/__kernel/api/${name}`, body === undefined ? {} : {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
  if (!response.headers.get('content-type')?.includes('application/json')) {
    throw new Error(`未收到内核 JSON 响应（HTTP ${response.status}）`);
  }
  const data = await response.json();
  if (!response.ok || data.ok !== true) {
    throw Object.assign(new Error(data.error?.message ?? '内核请求失败'), {
      status: response.status, code: data.error?.code,
    });
  }
  return data;
}

const state = await kernel('state');
console.log(state.kernelVersion, state.activeManager);
console.table(state.plugins);
```

### GET state

读取最近已提交的本地状态，不查注册表。字段直接位于响应顶层，没有 `state` 包装层。

| 字段 | 含义 |
| --- | --- |
| `kernelVersion` | 当前 SW 的构建版本字符串。与插件 `version`、清单里的宿主 `apiVersion` 是三个不同的值。 |
| `defaultManager` | 默认官方管理器 ID，当前为 `online-gal.manager`。接入时以返回值为准。 |
| `activeManager` | 当前管理器 ID，没有时为 `null`。默认管理器不一定已安装或正在使用。 |
| `lastUpdateCheck` | 最近一次记录的检查时间，Unix 毫秒，初始为 `0`。首次自动安装默认管理器也会记时；有单项失败仍可能记时。 |
| `plugins` | 已安装的 `PluginInfo[]`，按 `id` 排序。`install` 返回的 `plugin` 也是这个结构。 |

```ts
type ReleaseChannel = 'stable' | 'beta' | 'alpha';

type PluginInfo = {
  id: string;
  name: string;
  version: string;
  description?: string;
  provenance: 'official' | 'third-party';
  role?: 'manager';
  source: string;
  channel?: ReleaseChannel;
  channelPinned?: boolean;
  bytes: number;
  files: number;
  installedAt: number;
  active: boolean;
  attestation?: 'verified' | 'unverified' | 'revoked';
};
```

- `active` 表示该 ID 是当前管理器，不表示插件代码在运行。`installedAt` 是本代安装时间（Unix 毫秒）。`files` 包括按需文件，`bytes` 只统计安装时下载的非按需文件字节，不是实时缓存占用量。
- `channel` 和 `channelPinned` 表示官方频道及是否固定选择。第三方和旧记录可能没有这两个字段。旧版官方安装没有频道时视为未固定的正式版，默认管理器仍会跟随默认选择；早期预览版没有固定标记时按已固定处理。
- `attestation` 是来源证明状态，不是 `provenance`。字段缺失不代表已验证。`revoked` 是类型允许的值，当前实现没有对全部已装包自动补验、标记撤销的流程。

## 查询官方可用版本

### GET registry

内核以 `no-store` 请求主站 `/registry/index.json`，校验后返回。与 `state` 不同，这需要网络，不会安装插件。`defaultChannel` 是**本次注册表为默认管理器选出的频道**，不表示用户当前选择；没有合格条目时为 `null`。

```ts
type RegistryEntry = {
  version: string;
  digest: string; // mf-manifest.json 的 SHA-256，64 位小写十六进制
  path: string;   // 相对 /registry/ 的包目录，以 / 结尾
  name?: string;
  description?: string;
  role?: string;
};
type Registry = {
  format: 1;
  plugins: Record<string, RegistryEntry>;
  channels?: Partial<Record<'alpha' | 'beta', {
    label: string;
    plugins: Record<string, RegistryEntry>;
  }>>;
};
```

```js
const { defaultManager } = await kernel('state');
const { registry, defaultChannel } = await kernel('registry');
console.log('默认频道', defaultChannel);
console.table({
  stable: registry.plugins[defaultManager]?.version,
  beta: registry.channels?.beta?.plugins[defaultManager]?.version,
  alpha: registry.channels?.alpha?.plugins[defaultManager]?.version,
});
```

正式条目在 `registry.plugins`，不是 `channels.stable`。默认管理器依次选择**合格的正式版 → Beta → Alpha**。正式条目的版本在 `+` 构建信息之前含 `-` 时视为预发布，不能作为正式版安装。选中后若下载或校验失败，不自动改装其他频道。

## 安装与选择频道

### POST install

`source` 必填，`activate` 和 `channel` 可省略。只有布尔值 `activate: true` 才要求同时设为管理器，此时包必须声明 `role: 'manager'`。省略或传 `false` 不切换当前管理器；若更新的正是当前管理器，它仍然是当前管理器。

| 来源 | 选择版本与更新方式 |
| --- | --- |
| `official:<id>` | 从官方注册表选包。`channel` 只能是 `stable`、`beta`、`alpha`；不接受 `auto` 或 `null`。 |
| `github:<owner>/<repo>@<tag>` | 读取该仓库 `refs/tags/<tag>` 下的包，只接受标签，不接受分支、任意 URL 或 `channel`。换版本需用同仓库的新标签再次安装。 |

同一 ID 只能有一份安装记录。换频道或换同仓库标签会更新这份记录；换来源须先卸载，否则返回 `source-conflict`。GitHub 仓库的所有者和仓库名比较时忽略大小写。第三方包须声明 `third-party`，不得使用 `online-gal.` 前缀。详见[插件包与来源](./package.md)。

::: warning 切换前先保存并退出游戏
管理器在主站同源运行，可访问本站存储。只安装和打开可信来源的代码。下面的写操作会改变本地插件状态，请按需单独执行。
:::

**恢复跟随默认频道并设为管理器**：重新安装默认管理器，省略 `channel`。不要把查询到的 `defaultChannel` 原样传回，否则会变成手动选择。

```js
const { plugin } = await kernel('install', {
  source: 'official:' + (await kernel('state')).defaultManager,
  activate: true,
});
console.log(plugin.id, plugin.version, plugin.channel, plugin.channelPinned);
```

**手动选 Beta**：只在该频道已发布时执行。之后要取新版 Beta，再次执行同样的 `install`，而不是调用 `update`。

```js
const id = (await kernel('state')).defaultManager;
const available = (await kernel('registry')).registry.channels?.beta?.plugins[id];
if (available) {
  await kernel('install', { source: `official:${id}`, channel: 'beta', activate: true });
}
```

| 选择 | 后续自动检查与 `POST update` |
| --- | --- |
| 默认管理器省略 `channel` | `channelPinned: false`。跟随注册表默认选择，即使当前选中预览版也会跟进。 |
| 显式 `stable` | `channelPinned: true`。仍更新正式版，不转到预览版。 |
| 显式 `alpha` 或 `beta` | `channelPinned: true`。固定当前制品，跳过更新。缓存修复也不能换成不同摘要的预览包。 |
| 其他官方插件省略 `channel` | 通常使用正式版。兼容例外：默认管理器已激活且处于 Alpha 时，安装 `online-gal.diagnostics` 会选并固定 Alpha。 |
| GitHub 标签 | 不参与官方更新。例如请求体 <code>{"source":"github:alice/reader<span>@</span>release-001"}</code> 中的仓库和标签仅为格式示例。 |

**证明与安装失败**：启用来源证明时，官方包要通过验证。信任记录不可达且无可用缓存时，正式版可在受限模式下装为 `unverified`，GitHub 安装被拒绝。生产预览版必须验证为 `verified`。记录冲突或证明无效不会当成网络不可达处理。当前内核不验证 GitHub 来源的可选证明，也不会将其提升为官方包。

## 切换、卸载与重置

### POST activate

传入已安装管理器的 `id`，**不是** `source`。重复激活当前管理器也成功。它只切换本地选择，不安装、不刷新现有页面。成功后正常导航到 `/` 或在新标签页打开主站即可使用。

```js
// 切回已安装的默认管理器，保留它原有的频道选择。
const current = await kernel('state');
if (current.plugins.some(p => p.id === current.defaultManager && p.role === 'manager')) {
  await kernel('activate', { id: current.defaultManager });
}
```

### POST uninstall

发送 `await kernel('uninstall', { id: 'demo.reader' })`（将示例 ID 换成 `state.plugins` 中要移除的 ID）。卸载会移除该插件的记录及各代文件缓存。未安装返回 `not-installed`，当前管理器返回 `manager-in-use`；请先激活另一个管理器。卸载不等于停止已加载到页面里的代码。

### POST reset

`await kernel('reset', {})` 会清空**全部**内核插件状态和插件缓存，包括当前管理器，不是卸载单个插件，也不是清空全部站点数据。接口本身不弹确认框、不注销 SW、不跳转。内置页面的重置按钮在用户确认并调用成功后，另行注销 SW 并回到 `/`。若保留 SW，下次管理器导航可能再次安装默认管理器。

## 检查并应用更新

### POST update

`update` 会立即尝试安装所有符合条件的**已安装官方插件**的新版本，不是只读查询，也不能按 `id` 指定目标。只看可用版本请用 `registry`。它不更新 `/sw.js`。

```js
const { updated, failed } = await kernel('update', {});
console.log('已更新的插件 ID', updated);
for (const { id, code, message } of failed) console.warn(id, code, message);
```

- `updated` 是 ID 字符串数组，`failed` 是 `{ id, code, message }[]`。单项失败不阻止其他插件，**即使 HTTP 200 且 `ok: true`，也要检查 `failed`**。注册表整体读取或解析失败则直接返回错误响应。
- 缺少合格条目、已是当前制品、手动固定的预览版及第三方插件会跳过，不列为失败。判断是否已是当前制品看内容清单摘要和频道；含按需文件的包还比较下载目录。不是按版本号大小排序，`updated` 也不保证 `version` 字符串改变。

## 错误响应

例如卸载当前管理器时返回 HTTP `409`：

```json
{
  "ok": false,
  "error": {
    "code": "manager-in-use",
    "message": "\"online-gal.manager\" is the active manager; activate another manager first"
  }
}
```

| HTTP | `error.code` | 如何处理 |
| --- | --- | --- |
| 400 | `request-invalid` | 核对接口名、方法、非导航调用、JSON 类型和必填字段，以及频道拼写。 |
| 400 | `source-invalid` | 核对来源格式；GitHub 来源不能传频道。 |
| 404 | `not-in-registry`、`not-installed` | 分别检查注册表的合格条目、本地已安装列表。 |
| 409 | `source-conflict`、`manager-in-use` | 核实同 ID 的原来源；卸载当前管理器前先切换。 |
| 413 | `too-large` | 包超过文件数、单文件大小或总大小限制。 |
| 422 | `manifest-invalid`、`api-version-mismatch`、`package-invalid` | 修正清单、宿主 API 版本或包格式。当前宿主要求 `apiVersion: 1` 精确匹配。 |
| 422 | `provenance-mismatch`、`reserved-id`、`not-a-manager` | 核对来源、ID、版本、保留前缀及管理器角色。 |
| 422 | `attestation-invalid` | 信任记录或来源证明不符合要求，停止安装并核对发布物。 |
| 502 | `registry-invalid`、`fetch-failed`、`integrity-failed` | 分别检查注册表格式、上游请求、清单摘要或文件大小和哈希。 |
| 503 | `attestation-unavailable`、`storage-missing` | 证明条件暂不满足，或本地副本缺失。文件请求失败时不一定返回 JSON。 |
| 500 | `internal` 或其他未映射错误码 | 非预期失败；保留状态码和错误信息以便排查。 |

## 页面与文件的生命周期

1. **接管。** 首访可能先拿到静态页或引导页。站点在加载和首屏绘制后注册 `/sw.js`（作用域 `/`，`updateViaCache: 'none'`）。SW 安装时尝试确保有管理器，失败不阻止启用；随后 `skipWaiting()`，激活时 `clients.claim()`。`navigator.serviceWorker.ready` 不等于当前页已受控，应检查 `controller`，必要时等 `controllerchange`。SW 自身由浏览器检查更新。
2. **导航。** 普通管理器导航没有可用管理器时，先选已安装的管理器，再尝试安装默认管理器。无法应答时可从恢复页重试或进入 `/__kernel/`。内核页不依赖管理器。已有当前管理器时，管理器页和内核页的导航都会在应答前尝试检查官方更新；检查失败仍尝试使用本地版本。当前导航路径**不受 6 小时间隔限制**，普通子资源请求不会触发这轮检查。
3. **提交。** 改动排队执行，读取看到最近已提交的状态。新包的非按需文件全部下载、校验且状态写入成功后才切换；安装失败保留旧版。同摘要且缓存检查通过时复用文件，仍可能改变来源标签、频道、证明状态或当前管理器。
4. **旧页面。** 文件优先从当前代查找，路径不存在时再查保留的旧代。多个窗口可能占用不同代，刷新或关闭窗口后才逐步回收。相同路径不会按窗口锁定旧内容；这也不是对外的版本回滚接口。

### 入口与文件请求

| `GET` / `HEAD` 路径 | 行为 |
| --- | --- |
| `/__kernel`、`/__kernel/`、`/__kernel/index.html` | 内核自带的管理页，返回 HTML。 |
| `/__plugins/<id>/<path>` | 读取已安装插件的清单内文件，不要求它是当前管理器。已安装插件的 `/__plugins/<id>` 以 `308` 补 `/`。 |
| `/` 及其他非保留页面、资源路径 | 由当前管理器提供；缺页时可返回其 `404.html`，状态仍为 `404`。 |
| `/sw.js`、`/registry/**`、`/.well-known/online-gal-deployment.json` | 直接到站点取内核脚本、发布文件或部署标记，不是本地管理 API。跨源请求也不由此内核处理。 |

内核应答带 `Cross-Origin-Opener-Policy: same-origin`、`Cross-Origin-Embedder-Policy: credentialless` 和 `X-Content-Type-Options: nosniff`。

文件按静态站点规则查找：目录读 `index.html`，无尾斜杠的路径先查同名文件，再查目录（`308`，保留查询串），最后尝试补 `.html`。无法解码返回 `400`，插件或文件不存在返回 `404`。单段 `Range: bytes=0-99` 可返回 `206`；不可满足时 `416` 并带 `Content-Range: bytes */<size>`，多段或其他单位可返回完整 `200`。

`lazy: true` 文件首次请求时才下载、校验和缓存，同一文件的并发下载合并。官方按需文件下载遇到 `fetch-failed` 时会立即查注册表，若有符合频道策略的新制品则按原路径重试。校验不通过不会缓存错误内容。管理器导航发现本地文件丢失时会尝试从原来源修复。无法恢复时可能收到 `503` 文本或恢复页，而不是管理 API 的错误对象。

## Service Worker 消息

### 内核发给页面：变更通知

SW 向受控窗口发送 `message`。每条 `event.data` 都有 `source: 'online-gal-kernel'` 和 `type`，其他字段如下：

| `type` | 其他字段 | 触发条件 |
| --- | --- | --- |
| `plugin-installed` | `id: string`、`version: string`、`updated: boolean` | 新一代提交成功；`updated` 表示此 ID 原来已安装，不是版本号比较结果。 |
| `plugin-removed` | `id: string` | 卸载完成。 |
| `manager-changed` | `id: string` | 显式激活或安装时切换了当前管理器，`id` 为新管理器。 |

```js
navigator.serviceWorker.addEventListener('message', async (event) => {
  if (event.source !== navigator.serviceWorker.controller) return;
  const notice = event.data;
  if (notice?.source !== 'online-gal-kernel') return;
  if (!['plugin-installed', 'plugin-removed', 'manager-changed'].includes(notice.type)) return;
  console.table((await kernel('state')).plugins);
});
```

一次安装并切换可能产生两条通知。同包复用不发 `plugin-installed`，重复激活不发切换通知，`reset` 也不逐项通知。不要靠通知重建历史；页面初始化、写入完成或 SW 更换后用 `state` 同步。

### 页面发给内核：发布验收

`online-gal:verify-release` 是[发布验收](./release.md)使用的单次请求，**不是安装、更新或查询本地状态的消息通道**。同源页面向 SW 发送 `{ type: 'online-gal:verify-release', trust }`，转移一个 `MessagePort`。SW 通过第一个端口回复一次并关闭。来源不符、类型不符、缺少 `trust` 字段或端口时不回复，调用方应设置超时。

```js
// trust 取自待验收发布的公开信息；在对应的 HTTPS 站点上调用。
function verifyRelease(trust) {
  const worker = navigator.serviceWorker?.controller;
  if (!worker) throw new Error('页面尚未受内核控制');
  const { port1, port2 } = new MessageChannel();
  let timer;
  return new Promise((resolve, reject) => {
    timer = setTimeout(() => reject(new Error('验收超时')), 60_000);
    port1.onmessage = ({ data }) => resolve(data);
    worker.postMessage({ type: 'online-gal:verify-release', trust }, [port2]);
  }).finally(() => {
    clearTimeout(timer);
    port1.close();
  });
}
```

- `trust` 为 `{ host, salt, hash }`：`host` 是与当前 HTTPS 源匹配的规范域名，不含协议或路径；`salt` 是非空的 Base64URL 字符串（无填充），`hash` 是 64 位小写十六进制承诺哈希。
- 回复为 `{ ok, resolvers, packages, error? }`。先重新查询并核对 DNS 信任记录，再验证官方注册表中正式及预览包的身份、目录、清单与证明。不会把这些包安装到本地。
- `resolvers` 为各解析器的观察结果数组，元素含 `resolver`、`cors`（`readable` 或 `unavailable`）、`httpStatus`、`ad`、`txt` 和可选 `error`；状态、AD 位和 TXT 可能为 `null`。成功时 `packages` 的元素为 `{ id, version, digest, path, channel? }`，仅预览包带 `channel`。
- 验收失败仍会收到 `ok: false`，`packages` 为空数组，`error` 为 `{ stage, message, code? }`，`stage` 是 `doh` 或 `packages`。这与没有回复而超时不同。

## 仓库内的 TypeScript 接口

**写网页插件用上面的 `fetch` 和消息即可。** 下表供维护内核、编写测试或构建工具时查阅。`@online-gal/plugin-system` 是工作区私有包，方法名不是新的 HTTP 端点。浏览器中由 `packages/plugin-system/src/sw.ts` 创建内核实例；不要在同一站点上另建实例操作同一份缓存。

`new Kernel(options)` 必填 `origin`（站点源）、`caches`（`CacheStorage`）、`fetch`、`defaultManager` 和 `kernelVersion`。站点还接入 `fetchTrustRecord` 获取信任策略、`windowClients` 跟踪窗口、`notify` 发送通知、`log` 记录异常。`concurrency` 默认 6，`updateIntervalMs` 默认 6 小时。测试使用独立的缓存和可控时钟 `now`。

| `Kernel` 方法 | 返回值与职责 |
| --- | --- |
| `status()` / `registry()` | 分别返回 `Promise<KernelStatus>`、`Promise<Registry>`。直接调用不带 HTTP 的 `ok`、`defaultChannel` 等外层字段。 |
| `install(ref, { activate?, channel? }?)` | `Promise<PluginInfo>`，`ref` 即安装请求的 `source`。失败时捕获 `KernelError` 并查看 `code`。 |
| `activate(id)` / `uninstall(id)` | `Promise<void>`，切换管理器或移除插件。 |
| `checkUpdates()` / `maybeCheckUpdates()` | 前者返回 `Promise<UpdateReport>`；后者按时间和内核版本决定是否检查，合并并发检查，捕获错误并记录，返回 `Promise<void>`。需要逐项结果时用前者。 |
| `ensureManager()` | `Promise<void>`。没有可用的当前管理器时，优先启用已装的管理器，否则安装并启用官方默认管理器。 |
| `collectGarbage()` / `reset()` | `Promise<void>`。前者回收不再被窗口占用的旧代和无引用缓存；后者清除内核状态与插件缓存，不负责注销 SW。 |
| `route(request)` | 同步返回 `Route` 或 `null`。`null` 表示交给网络，不能先异步等待再决定是否调用 `respondWith`。 |
| `respond(request, route, clientId?, navigationClientId?)` | `Promise<Response>`，用于已接管的请求。两个 ID 分别标识发起请求的客户端与导航产生的新客户端。 |

构建工具也可以直接校验作者输入。例如，给定已解析的 `plugin.json`，识别它是内联清单还是分离入口：

```ts
import { parsePluginJson, parseSource, formatSource } from '@online-gal/plugin-system'

function describePackage(ref: string, input: unknown) {
  const source = formatSource(parseSource(ref))
  const entry = parsePluginJson(input)
  return entry.kind === 'inline'
    ? { source, id: entry.pkg.manifest.id }
    : { source, manifestPath: entry.envelope.manifest }
}
```

`parseEnvelope` 只校验入口，`parsePackage` 校验内容清单，`safeRelativePath(path)` 返回原路径或 `null`。这些检查不下载文件、不验证发布者。验证证明还需用 `parseBundle` 解析，再 `await verifyBundle(bundle, manifestBytes, policy)`，传入**原始清单字节**和可信策略。站点验收优先使用[发布验收接口](./release.md)，不要把单个文件通过格式检查当成整站通过验证。
