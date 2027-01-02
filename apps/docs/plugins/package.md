# 插件包与清单

安装时内核先读取发布目录根部的 `plugin.json`，再按相对路径读取内容清单和文件。下面对应 `packages/plugin-system/src/format.ts` 和 `packages/plugin-host/src/manifest.ts`。需要直接运行的例子见[开发第一个插件](./quickstart.md)。

## 三个版本号各管什么

| 字段 | 当前取值 | 含义 |
| --- | --- | --- |
| `plugin.json` 的 `format` | 推荐 `2` | 入口如何定位内容与证明。旧版 `1` 为内联格式，仅 GitHub 来源接受。 |
| 内容清单的 `format` | `1` | `manifest` 和 `files` 的数据结构。外层为 `2` 时这里仍写 `1`。 |
| `manifest.apiVersion` | `1` | 宿主 API 版本，精确匹配，不向前或向后猜测兼容性。 |

此外 `manifest.version` 是作者自己的包版本，例如 `1.2.0-beta.1+build.7`，与上面的协议版本无关。

## 入口 `plugin.json`

```json
{
  "format": 2,
  "manifest": "mf-manifest.json"
}
```

- `manifest` 必填，指向内容清单。`bundle` 可选，指向来源证明，如 `plugin.bundle.json`。这两个字段都是相对于**发布根目录**的文件路径，不是外部 URL。
- 正式验签的官方包需要有效证明。给 GitHub 包加 `bundle` 不会使它变成官方插件，也不会获得额外权限。
- 内联旧包把下文的 `{ format: 1, manifest, files }` 直接作为 `plugin.json`。新包建议用打包器生成分离格式。两种格式的顶层都不允许添加自定义字段。

## 内容清单 `mf-manifest.json`

```ts
interface PluginPackage {
  format: 1
  manifest: PluginManifest
  files: Array<{
    path: string
    size: number
    sha256: string
    lazy?: boolean
  }>
}
```

### `manifest` 字段

| 字段 | 必填 | 规则 |
| --- | --- | --- |
| `id` | 是 | 最多 128 个字符。小写字母或数字组成各段，用单个 `.` 或 `-` 分隔，例如 `demo.hello`。第三方不能使用 `online-gal.` 前缀。 |
| `name` | 是 | 非空白字符串，最多 80 个字符。用于控制页展示。 |
| `version` | 是 | 最多 64 个字符。三段数字，可以带 `-预发布标识`、`+构建标识`，标识使用 ASCII 字母、数字、点或短横线。不要加 `v` 前缀。 |
| `apiVersion` | 是 | 数字 `1`，不是字符串 `"1"`。 |
| `provenance` | 是 | `official` 或 `third-party`，必须与安装来源相符。 |
| `description` | 否 | 描述字符串。 |
| `role` | 否 | 只接受 `manager`。普通包直接省略，不要填 `plugin` 或 `null`。 |
| `capabilities` | 否 | 请求的权限数组：`vfs.read`、`vfs.write`、`net.request`、`ui.notify`、`plugins.manage`。最后一项仅官方可声明。 |
| `hooks` | 否 | 打算响应的钩子名数组；处理函数由宿主加载的模块提供。 |
| `provides` | 否 | 发布的服务名数组；`setup` 的返回对象须与声明匹配。 |
| `requires` | 否 | 依赖的服务名数组，不可依赖自己提供的服务。 |

各数组内部不得重复。钩子名和服务名必须以小写字母开头，其他字符按 ID 的分段规则，例如 `demo.ready`、`game.library`。清单拒绝未知键，不支持 `entry`、`main` 或 `permissions`。声明能力不等于已经获准使用，见[权限与 Host API](./host.md)。

### `files` 中的每一项

- `path` 是唯一的相对路径，最长 512 个字符，用 `/` 分隔。禁止空段、`.`、`..`、控制字符以及 <code>\ ? # % : * &quot; &lt; &gt; |</code>。清单记录原路径，不提前进行 URL 编码。
- `size` 为文件的实际字节数（非负安全整数），`sha256` 为原始字节的 64 位小写十六进制摘要。不要对文本重新排版后复用旧摘要。
- `lazy` 省略或为 `false` 时随安装下载；为 `true` 时第一次请求才下载并校验。所有文件都计入上限，且至少有一个非延迟文件。建议让 HTML 和启动所需的脚本立即下载。
- 每包 **1–5,000 个文件**，单文件最多 **256 MiB**，总计最多 **1 GiB**。浏览器实际可用存储可能更小。

管理器还要避开 `sw.js` 和 `__kernel/`、`__plugins/`、`__ca/`、`__cf/`、`registry/`。官方管理器制品检查更严格，还会保留 `.well-known/`、`__webdav/`、`sw.js.map`、部署配置文件及包元数据等名称。不要以清单文件本身作为载荷。

## 打包命令

先运行 `pnpm exec tsc -b packages/plugin-system`，再从仓库根目录调用：

```bash
node packages/plugin-system/scripts/pack-plugin.mjs .test/hello/site \
  --manifest .test/hello/manifest.json \
  --version 1.1.0 --lazy 'assets/**' --lazy '!assets/start.js'
```

| 参数 | 作用 |
| --- | --- |
| `<dir>`、`--manifest <文件>` | 必填。分别是载荷目录和作者编写的 JSON 声明，建议分开放置。 |
| `--version <版本>` | 只覆盖本次生成的包版本，不改写输入声明。 |
| `--lazy <模式>` | 可重复。`*` 不跨目录，`**` 可跨目录，`!` 排除匹配项，排除优先。用引号避免 shell 展开。 |
| `--bundle <相对路径>` | 只写入证明文件指针，不生成或签署证明。普通第三方包不需要。 |
| `--out <目录>` | 默认写入载荷目录。指定时**只写两份 JSON**，不复制载荷或证明。发布时须自行保持完整目录结构。 |

打包器忽略隐藏路径、根目录的 `node_modules` 和三份标准包元数据，其余普通文件可能全部被收录。发布前直接检查 `files`，不要把源代码仓库、个人配置或游戏目录整个当作载荷目录。
