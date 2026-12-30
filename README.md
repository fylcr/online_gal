# Online Gal · 浏览器环境的线上视觉小说模拟器

一个**运行在浏览器中**的多引擎视觉小说平台。导入本地游戏文件夹或压缩包，平台识别引擎并选择运行时；是否能启动取决于该运行时及引擎资产是否可用。游戏文件不上传，存档写入浏览器本地数据库。

**v0.0.8alpha** 新增 [设置 → VFS](https://onlinegal.de5.net/settings/vfs/)。安装本站统一的 [onlinegal-script](https://onlinegal.de5.net/onlinegal-script.user.js) 后，可直接按区间读取任意存储域名的 S3 对象，或按需启动未压缩 ZIP 中的 KRKR 游戏。无需配置桶的 CORS 或搭建代理。升级时请停用旧版 `vfs-fuckcors` 并刷新页面。

打开[主页](https://onlinegal.de5.net/)，在[游戏库](https://onlinegal.de5.net/library)选择本地游戏目录。操作说明见[使用指南](https://onlinegal.de5.net/docs/guide/)。

可在「添加游戏 → 本地压缩包」中选择单卷 ZIP、7z 或 RAR。若压缩包顶层只有一个文件夹且没有其他文件，会自动将该文件夹作为游戏根目录（只展开一层）；否则以压缩包顶层为根目录。从本地文件按需读取，不复制原包到站点存储，也不预先展开全包。请保留原文件。支持文件授权的浏览器会保存只读句柄，授权过期可重新授权；其他浏览器在启动时需重选原包。旧版已保存的压缩包仍可读取；重新添加同名、同引擎的压缩包可替换旧副本并保留游戏记录和存档。要求直接访问文件的引擎（如 BGI、Ren'Py 桌面版），请先解压并选择「本地文件夹」。

**加密和分卷可以同时使用**。加密的 ZIP（AES 或 ZipCrypto）、7z、RAR4 和 RAR5 请先在「添加游戏」里填入压缩包密码。本站不保存密码，每次启动时需重新输入。分卷请用「本地分卷」一次选齐所有文件，顺序不限，保留原文件名。支持 `.7z.001`、`.zip.001`、`.rar.001` 等按字节切分的文件，以及 `.z01`…`.zip`、`.part1.rar`…、`.rar` + `.r00`…，每组最多 256 卷。

**压缩包直链**：在「添加游戏 → 压缩包直链」粘贴可信的 ZIP、7z 或 RAR 文件下载地址，点击「从直链添加」。单卷按文件签名识别格式，无需文件后缀。分卷请每行粘贴一个直链，填全所有卷，且链接路径末尾必须保留原分卷文件名。使用 HTTPS 主站时请提供 HTTPS 直链。浏览器直接向源站按需请求数据，不发送 Cookie，不经本站代理。完整地址（包括签名参数）会保存在本机浏览器；不要分享含私密参数的链接。每次启动需要联网，临时链接过期后需重新添加。相同地址更新原记录，不同地址不会覆盖同名本地游戏。

源站必须支持单段 HTTP Range（返回 `206 Partial Content` 和正确的 `Content-Range`），不要对压缩包再做 HTTP 内容压缩。跨域时需用 `Access-Control-Allow-Origin` 允许本站，建议设置 `Access-Control-Expose-Headers: Content-Range, ETag, Content-Encoding`。若浏览器看不到 `Content-Range`，直链还需支持 `HEAD` 查询文件总大小、每段返回准确的 `Content-Length`，并能将越过文件末尾的范围截短。分段请求若返回 `200`，会取消响应并重试一次，仍失败则停止，不回退到整包下载。网盘分享页、需要登录的链接不适用。

**大文件与固实压缩包**：按需读取不等于可以跳过解密、解码和校验。加密 ZIP 的局部读取仍需流式校验整个目标文件，单个加密成员超过 512 MiB 时请先解压。固实压缩包里的数据可能依赖前面的内容。对未加密 7z 中单一 LZMA2 编码且无额外过滤器的大压缩块，局部读取可以从最近的字典重置点开始。频繁跳读仍可能反复解码，启动明显慢于直接读取文件夹。若提示 `7z decode work budget exceeded`，或启动耗时过长，建议先解压并选择「本地文件夹」。

**Ren’Py（实验性）**：导入桌面版时，请选择解压后同时包含启动器、`game/` 和 `renpy/` 的根目录，不要只选 `game/`。浏览器通过 Ren’Py Web 8.6.2 按需读取本地 RPA，不运行桌面可执行文件。也可以导入完整的 Web 导出目录；这类游戏使用自带的加载器，仍可能一次性解压 `game.zip`。

## 源码、构建与当前交付边界

本仓库原位维护三套原生引擎的适配源码与构建入口，未把 ONS / KiriKiri 的完整上游检出复制入库。
详细目录、上传清单与检查方式见 [`源码布局指南`](docs/source-layout.md)。全部文档见 [`文档索引`](docs/README.md)。

| 引擎 | 源码导航 | 当前边界 |
| --- | --- | --- |
| ONScripter | [`ONS 导航`](ports/ons/README.md) | 固定上游源码 + 事件 shim / worker 宿主；CI private 包包含引擎资产；需要跨源隔离 |
| KiriKiri | [`KiriKiri 导航`](ports/krkr/README.md) | 固定上游源码 + VLFS 补丁 / overlays；页面资产与 engine-core-kirikiroid2-web tarball 分开交付，须部署并配置 `pageUrl` |
| Artemis | [B294 源码和安装说明](ports/artemis/README.md) | 仅 B294 独立构建；Alpha 及本机开发可用，真实游戏待验收 |

包保持 private / GPL-3.0-or-later，不发布 npm。**目录完整、构建成功、合成测试通过、真实游戏可用和再分发授权是不同结论。**
下文保留历史实现和测量；当前 Artemis 状态以上述边界及其导航为准。

**Artemis B294**：在游戏库添加含 `root.pfs`（以及可选的 `root.pfs.NNN`）、单独的 `artemis.data`，或松散的 `system.ini` 和脚本的**游戏目录**，不是引擎 ZIP。使用支持 WebGL 2 的浏览器。仅支持游戏内存档，不支持平台快照。开发者在仓库根执行：

```bash
npm run fetch:artemis
npm run build:packages
pnpm --filter @online-gal/app exec astro dev --host 127.0.0.1
```

参考并移植了两套移动端模拟器的架构思想：

| 参考项目 | 借鉴内容 |
| --- | --- |
| [AetherKiri](https://github.com/AetherKiri/AetherKiri) | **单一播放器宿主 + 版本化运行时提供者（provider）调度**：一个宿主承载多个引擎运行时，探测（probe）返回匹配分值，调度器按分值 → 优先级 → 注册顺序选出唯一运行时；导入的游戏只读挂载，运行时写入重定向到独立可写层。 |
| [Tyranor-Next](https://github.com/Weiss-UltimateSavior/Tyranor-Next) | **引擎识别表**（`.xp3` / `startup.tjs` / `nscript.dat` / `tyrano/` / `js/rmmz_core.js` 等特征文件）、`engine/` 与 `app/` 的分层职责，以及「内置 Web 运行环境」承载 TyranoBuilder 与 RPG Maker MV/MZ 的思路。 |

与原项目最大的差别是宿主替换：AetherKiri 的宿主是 Godot，Tyranor-Next 是 Android/Kotlin；本项目的宿主是 **Canvas 2D + iframe + Web Audio**，全部逻辑用 TypeScript 实现。

---

## 支持的引擎

| 引擎 | 识别特征 | 运行时 | 状态 |
| --- | --- | --- | --- |
| KiriKiri / KAG3 | `data.xp3`、`startup.tjs`、`Config.tjs`、`first.ks`、`System.tjs` | **KiriKiri2 的 WASM 构建**（优先）+ 自研 KAG3 解释器与 TJS2 源码解释器（回退） | ✅ 可运行（WASM 需构建已发布；明文脚本可回退到解释器） |
| ONScripter | `nscript.dat`、`nscript.___`、`nscr_sec.dat`、`onscript.nt2/nt3`、`.nsa` | **OnscripterYuri 的 WASM 构建**（优先）+ 自研 NScripter 命令解释器（回退） | ✅ 可运行 |
| TyranoBuilder | `tyrano/`、`data/scenario/first.ks`、`tyrano/plugins/kag/kag.js` | 内置 Web 运行时 + 桌面导出兼容 shim | ✅ 可运行 |
| RPG Maker MV / MZ | `js/rpg_core.js`、`js/rmmz_core.js`、`www/` 布局 | 内置 Web 运行时 | ✅ 可运行 |
| 通用 HTML5 / NW.js | `index.html`、`app.asar` | 内置 Web 运行时 | ✅ 可运行 |
| SiglusEngine | `Scene.pck`、`Gameexe.ini`/`Gameexe.dat`（含 `Data/` 布局） | 已接入识别与配置读取；执行需 `siglus_rs` 的 WebAssembly 构建 | ⚠️ 仅识别 |
| Artemis B294 | `root.pfs`、`artemis.data`、`system.ini`、`system/first.iet`、编号补丁包 | 独立 WebAssembly 播放器、VFS 分段读取 | 实验性；未做完整真实游戏验收 |
| Ren'Py | `game/`, `renpy/`, matching launchers, or a complete official Web export | Ren'Py Web 8.6.2 in an isolated iframe | ⚠️ Experimental; desktop Python and game scripts must be Web-compatible |

For Ren'Py, keep the matching `.py` launcher, `renpy/` Python tree and `game/` files together. The engine handles `.rpa` archives directly, using a 128 KiB paged reader with an 8 MiB page cache; no desktop executable is run. This is not a bound on total engine or decoded asset memory. Use a Chromium-based browser and a trusted game. Native extensions, older Python runtimes and platform-specific media may not work. Saves are session-only; export them before leaving. Complete official Web exports use their own loader, which can still extract the full internal `game.zip` at startup. Desktop games can reuse Ren'Py's `game/cache/bytecode-312.rpyb`; when missing, the browser stores the generated bytecode per game in IndexedDB. On the target game's visible Edge run, script loading went from 41.0 s cold to 10.3 s warm; this measurement covers startup only, not scene transitions.

Artemis 仅在包含 B294 资源的构建中启用。旧的 WASM 地址或 compat 配置不再生效。

### 自研解释器没有实现的部分（本项目最大的限制之一）

**这不是引擎移植，是脚本层的重新实现。** 这一点必须说清楚：

KiriKiri2 是 C++ 引擎（参考实现 Kirikiroid2 的 `src/` 约 7.2 MB，仅 TJS2 子系统就包含
`tjsInterCodeGen.cpp` 110 KB、`tjsInterCodeExec.cpp` 92 KB、`tjsLex.cpp` 46 KB、
`tjsVariant.cpp` 31 KB 等数十个文件）。本项目 `packages/engine/interpreter/kirikiri-kag3/src/tjs/` 全部加起来
约 81 KB TypeScript，**不可能**等价于它。实际做的事情是：

| 层 | 是否重写 | 说明 |
| --- | --- | --- |
| KAG3 命令语言（`.ks` 的 `[tag]`） | ✅ 重写 | KAG3 本身只是一套脚本层，没有原生实现，命令语义可完整重写 |
| TJS2 **源码**语法子集 | ✅ 重写 | 树遍历解释器，覆盖 KAG 脚本常用的语法 |
| TJS2 **字节码**格式读取与反汇编 | ✅ 完成 | 容器、操作码表、宽度表、反汇编，全部有回归测试 |
| TJS2 **字节码 VM** | ❌ 无 | 能读、能反汇编，但**不能执行**；编译型 `.ks` 会被明确拒绝 |
| TJS2 完整对象模型 | ❌ 部分 | 无 `property` 访问器语义、命名空间、完整标准库 |
| TVP 原生插件（`loadplugin`） | ❌ 无 | 需要 `.dll`/`.so`，浏览器里没有对应物 |
| 原生引擎的 WASM 移植 | 分引擎验收 | ONS / KiriKiri 有历史真实游戏证据；Artemis 的官方诊断不等于手写引擎或现代宿主可用；Siglus 尚无可用构建 |

因此**下面这条限制针对的是本项目的解释器，而不是平台整体**：解释器的兼容性预期应当是
「简单到中等的 KAG3 游戏、且脚本为明文」。以下情况会失败（且会明确报错，不会静默）：

- `.ks` 为编译型（TJS2 字节码）——没有 VM，运行时**拒绝加载**而不是当作空脚本播放；
- 脚本大量依赖 TJS2 高级特性（自定义类层次、`property` 访问器、原生插件）；
- 使用 `[trans rule=]` 遮罩转场、`[movie]`、自定义 shader。

其余限制：

- **XP3 加密包**：只处理 XOR 混淆（`info` flag `0x80000000`），需从 `startup.tjs` 取得密钥。
- **视频播放**：`[movie]`、`mpegplay` 等命令被识别但跳过，并记入兼容性报告。

---

## 快速开始

```bash
pnpm install
pnpm dev          # 构建 packages 后启动 Astro 开发服务器（http://127.0.0.1:4321）
```

生产构建与预览：

```bash
pnpm build        # 构建全部 packages + 静态站点（apps/app/dist）
pnpm preview
```

本地完整套件（依赖未入库的工作台与游戏；历史用例数不是本次整理的验收结果）：

```bash
pnpm test
```

> `pnpm test` 需要本地的 `.test/` 工作台，而它**不在仓库里**（见下文「测试」）。因此刚克隆下来的
> 仓库跑 `pnpm test` 会**明确报错退出**，而不是打一个 0 用例的绿色结果——空 glob 下
> `node --test` 会以 0 退出，那种「假通过」比失败更糟。要跑测试，先把 `.test/` 与 `.ref/` 恢复。

不依赖私有游戏的源码组织检查可直接运行：

```bash
npm run check:layout
npm run check:sources
npm run test:sources
```

常规构建输出不进源码仓库；已有 ONS 资产与四个 VFS 解码器是锁定的例外。KiriKiri 页面资产需单独部署。Artemis 通过 `npm run build:artemis` 重建，Alpha 也可直接安装校验后的 B294 发行包。
取用与历史校验见 [`制品下载指南`](docs/fetch-engine-artifacts.md)：

```bash
node ports/lib/fetch-engine.mjs ons          # 下载 + 校验 sha256 + 落位
```

> 制品指南保留历史校验记录，不代表新引擎已通过游戏验收。fetch 的退出码 2 表示制品不可得；ONS 此时可回落源码构建，但退出码 3（校验失败）必须停止。

类型检查：

```bash
pnpm check        # tsc -b（全部 packages）+ astro check
```

### 部署注意

- 站点是**纯静态**的，可直接部署到任意静态托管。
- ONS worker 的同步取数桥依赖 `SharedArrayBuffer`，需要跨源隔离。设置 `Cross-Origin-Opener-Policy: same-origin` 与适用的 `Cross-Origin-Embedder-Policy`（如 `credentialless`；开发服务器已配置），并核对引擎页面及资源的响应头。不能把隔离头当作可有可无的未来优化。

---

## 架构

```
                    ┌──────────────────────────────────────────┐
                    │  apps/app  (Astro 静态站点 + Svelte 岛)   │
                    │  游戏库 / 游玩页 / 设置 / 引擎面板         │
                    └────────────────────┬─────────────────────┘
                                         │
                    ┌────────────────────▼─────────────────────┐
                    │  @online-gal/core                        │
                    │  游戏库 · 导入 · 存档 · 设置 · 会话启动    │
                    └────────────────────┬─────────────────────┘
                                         │
        ┌────────────────────────────────▼────────────────────────────────┐
        │  @online-gal/engine-api   —— 宿主与运行时之间的契约              │
        │  RuntimeProvider { probe, create } · RuntimeInstance · RuntimeHost│
        │  RuntimeRegistry（分值 → 优先级 → 注册顺序 的调度器）             │
        │  选项表 · 兼容性统计（CommandTracker）                            │
        └───┬──────────┬──────────┬──────────┬──────────┬────────────────┘
            │          │          │          │          │
   ┌────────▼───┐ ┌────▼─────┐ ┌──▼──────┐ ┌─▼───────┐ ┌▼──────────┐
   │ runtime-   │ │ runtime- │ │ runtime-│ │ runtime-│ │ runtime-  │
   │ kag        │ │ ons      │ │ siglus  │ │ artemis │ │ web/tyrano│
   │ KAG3 + WASM│ │ ONS  WASM│ │ 识别+INI│ │ PFS+WASM│ │ HTML5 内嵌 │
   └────────┬───┘ └────┬─────┘ └──┬──────┘ └─┬───────┘ └┬──────────┘
            │          │          │          │          │
            │          │          └──────────┴──────────┘
            │          │                     │
            │     ┌────▼─────────────────────▼────┐
            └────►│  @online-gal/tjs2-bytecode    │
                  │  操作码表 · 宽度表 · 分类分析  │
                  └───────────────────────────────┘
                                   │
        ┌──────────────────────────▼──────────────────────────┐
        │  @online-gal/player-host                            │
        │  Stage（图层合成 · 过渡 · 震动）· TextRenderer（排版 ·  │
        │  逐字显示 · 注音）· AudioEngine · GameLoop · 输入翻译 · │
        │  手势队列 · 宽屏几何                                  │
        └──────────────────────────┬──────────────────────────┘
                                   │
        ┌──────────────────────────▼──────────────────────────┐
        │  @online-gal/vfs          @online-gal/image-codec    │
        │  FileSystem / FileList /  ZIP · XP3 · NSA/NS2/SAR ·   │
        │  IndexedDB / Overlay /    ASAR · PFS 读取器 ·          │
        │  Composite 数据源          TGA 解码 · 原生格式回退      │
        └─────────────────────────────────────────────────────┘
```

### 核心概念

**运行时提供者（RuntimeProvider）** 是唯一的扩展点，对应 AetherKiri 的 `engine_runtime_provider_v1_t`：

```ts
interface RuntimeProvider {
  readonly runtimeId: string;
  readonly displayName: string;
  readonly priority: number;              // 同分值时的优先级
  readonly optionKeys?: readonly OptionKey[];   // 本运行时支持的调优项
  readonly containers?: readonly string[];      // 可读取的归档格式
  readonly availability?: RuntimeAvailability;  // 能否真正启动游戏
  probe(game: ProbeContext): Promise<ProbeResult | null>;  // 纯函数，不得抛错
  create(host: RuntimeHost, options: RuntimeOptions): RuntimeInstance;
}
```

`probe` 返回 0 表示「不是我的」，正数表示匹配分值。调度器按 **分值 → 优先级 → 注册顺序** 选唯一赢家，与 AetherKiri 的平局链一致。

**`availability`** 是 UI 唯一无法自行推断的信息：探针能回答「这是什么引擎」，但无法回答「现在能不能跑」。声明 `unavailable` 的提供者会让游戏库显示「引擎不可用」而不是一个点了会失败的启动按钮。

**游戏数据源（GameSource）** 把「游戏内容从哪来」抽象成一个只读接口，五种实现：File System Access 目录句柄、`FileList`（目录选择器 / 拖放）、IndexedDB 存档、归档读取器适配、多层 Composite。KiriKiri 游戏的 `data.xp3` 就是作为额外一层挂载到松散文件之上的。

**可写覆盖层（OverlayGameSource）** 保证导入的游戏永远只读：引擎写入 `savedata/` 之类的路径被重定向到以游戏为命名空间的 IndexedDB，与原项目「游戏目录只读 + 应用私有目录存档」的划分一致。

### 跨引擎适配层（移植自 AetherKiri `bridge/engine_api`）

AetherKiri 的 `bridge/` 目录合计约 1.45 MB，其中 `engine_api/`（361 KB）是不含具体引擎的适配骨架，
`godot_extension/`（600 KB）是 Godot 表现层。后者在浏览器里没有对应物——`Stage` + `Presenter`
已经承担了同样的职责——所以真正需要移植的是 `engine_api/` 这一层，它已经落在
`@online-gal/engine-api` 里：

| AetherKiri 概念 | 本项目对应 | 说明 |
| --- | --- | --- |
| `engine_runtime_provider_registry` | `RuntimeRegistry` | 分值 → 优先级 → 注册顺序的派发 |
| `engine_option_t` 键值对 | `options.ts` | **键名逐一照搬**，使原项目的按游戏调优笔记仍然有效 |
| provider 的 `probe` 返回分值 | `RuntimeProvider.probe` | 0 = 不匹配，正数 = 匹配 |
| 可选 `engine_runtime_host_v1_t` 服务 | `RuntimeHost` | 日志、时钟、设置、请求重绘 |
| 插件调试信息 | `CommandTracker` + `CompatibilityReport` | 见下 |

**兼容性报告**是浏览器端对 AetherKiri 插件调试信息的替代：原生构建会用 mock 对象吞掉加载失败的插件
并记录下来（`mock_enabled` 选项控制是否关闭这种吞掉行为）；浏览器里没有插件可 mock，等价信号就是
「引擎发出、但运行时没能实现的脚本命令」。因此：

- 每个会话统计 honoured / skipped / approximated 三类计数；
- `strict_mode=true` 把跳过升级为 error（对应 `mock_enabled=0`）；
- `compatibility_report=false` 完全关闭统计；
- 报告结论分三档：`clean`（全部支持）/ `degraded`（有降级替换）/ `unsupported`（有命令被跳过），
  在游玩页菜单里可见，并附具体命令、次数与行号。

这条能力解决的是「游戏能启动」和「游戏能正常工作」之间的差别——之前只能靠肉眼判断。

**GPU 相关选项没有移植**：`renderer` / `render_backend` / `frame_output` 用于在原项目中
在 Godot 自有 GPU 资源、外部 GPU 渲染目标和 CPU 回读之间选择；浏览器里运行时直接画进宿主
canvas，只有一条路径，没有可选项可表达。

### 已移植的适配层组件

| AetherKiri 源文件 | 本项目实现 | 移植时保留的语义 |
| --- | --- | --- |
| `engine_input_queue_gate.h` | `player-host/input-gate.ts` | 忙碌时只缓存**完整手势**（down+up 成对）、上限 8 个、超出丢最新的而不是最旧的；失焦/卸载时丢弃未完成手势，避免「按下不放」被重放 |
| `onscripter_presentation.h` | `player-host/presentation.ts` | `ons.wide` 包保持 4:3 脚本坐标、只按**更宽**的宽高比裁剪顶部；更窄的请求不裁剪，以免丢内容 |
| `onscripter_save_storage.cpp` | `engine/interpreter/onscripter/src/save-storage.ts` | `save<NN>.dat` 与 `envdata`/`gloval.sav`/`kidoku.dat` 等固定状态文件的识别；旧布局存档**不覆盖**迁移到 `savedata/` |
| `engine_options.h` | `engine-api/options.ts` | 选项键名逐一照搬，附带类型/范围/enum 校验 |
| 插件调试信息 | `engine-api/compat.ts` | honoured / skipped / approximated 计数与三档结论 |

浏览器里**不需要**移植的部分：`PrimaryClickQueueGate` 中针对 Godot「同一次物理按下被全局回调与
Control 回调各报一次」的去重（`attachInput` 只绑一个监听器，不存在这个问题，但去重逻辑仍保留为通用
保护）；`PrepareSaveStorage` 中「优先写游戏目录旁的 `savedata`」——浏览器导入的目录按设计只读，
可写覆盖层始终承担这个角色。

### 二进制归档读取：正在统一为浏览器可用的分层文件系统

**目标**：把所有归档读取（XP3 / NSA / NS2 / SAR / PFS / ZIP）统一到一套**惰性**抽象上，使文件在
浏览器里也能按需读取，而不是先整体载入内存。

**为什么必须做**：不这么做，WASM 运行时就必须把整个游戏塞进 Emscripten 的虚拟文件系统。对
GB 级归档（你的 ONS 游戏有 1.8 GB 和 1.2 GB 两个）这是硬伤。这条判断**已经被两条实测路线修正**：
KiriKiri 与 ONScripter 现在都通过宿主字节源接缝按 Range 喂数据（ONS 实测只读了 1.8 GB 归档里的
0.56 MB，KiriKiri 实测真实 XP3 只读了 11.32%）。当 XP3 本身位于压缩包中时，宿主仍按相同的偏移和长度
向 `GameSource` 请求字节。VFS 负责将解压后的偏移映射到压缩数据，实际读取量取决于编码和访问顺序。
同样地，自研 TS 路径在真实 ONS 游戏上 `load()` 就耗尽 4 GB 内存。

**已有的基础**：`GameSource`（统一目录/文件视图，含 `readRange`）与 `ByteSource`（随机访问）
两个接口已经在 `engine-api` / `vfs` 里，归档读取器也都能给出条目偏移。缺的是把「压缩/未压缩」的
差别暴露出来，让调用方能对未压缩条目直接做区间读取。

**本轮进展（NSA 格式）**：

真实档案（1.8 GB，17525 个条目）实测确认了两点，此前都是错的：

| | 之前的假设 | 实测 |
| --- | --- | --- |
| 字节序 | 小端 | **大端**（引擎用 `buf[0] << 8 \| buf[1]` 读） |
| 头部结构 | 4 字节计数 + 独立偏移表 | **`u16be` 计数 + `u32be` 基址 + 从字节 6 开始的扁平记录表** |

小端解读会把 17525 读成 30020、把基址读成 GB 级数字——这正是旧读取器在真实档案上**解析出 0 个
条目**的原因。改用大端后，同一档案能解析出**全部 17525 个条目、名称全部正确**，耗时约 60 ms。

**仍未确定**：记录的字段归属。名称补零到 20 字节后，还有 13 字节要分给「两个 32 位长度 + 压缩
字节 + 32 位偏移」，但补零究竟落在哪一段，决定了这 13 字节怎么切。我用「偏移必须单调不减且落在
档案内」作为判据试了几种切法，**没有一种通过**。所以读取器的字段顺序目前仍是猜测，对应的测试已
标为 `skip` 而不是继续断言猜测。

**下一步**：把记录布局定下来（判据已经写好，见 `.test/archives.test.ts` 里该测试上方的注释），
然后按这个形状建立统一抽象：

```ts
interface LazyFile {
  size(): number;
  read(offset: number, length: number): Promise<Uint8Array>; // 未压缩条目直接透传
  readAll(): Promise<Uint8Array>;                            // 压缩条目才整体解码
}
```

`GameSource.readRange` 已经是对外形状，缺的是把它接到每个归档读取器的未压缩路径上。

### 统一惰性文件系统（已实现）

`packages/vfs/src/lazy.ts` 提供跨引擎的统一文件系统。契约取自 AetherKiri 的浏览器宿主
（其 `AetherKiriReadLocalFileSync(fileId, offset, length)` 对 `Blob` 的做法），因为这是
能在不整体载入游戏的前提下服务多 GB 档案的最小契约。

**核心抽象**：

```ts
interface LazyFile {
  size(): Promise<number>;
  read(offset: number, length: number): Promise<Uint8Array>;
}
```

三种实现覆盖全部来源：`RangedLazyFile`（Blob / HTTP 区间）、`BufferLazyFile`（内存切片）、
`ArchiveEntryLazyFile`（归档内某个条目）。`LazyFileSystem` 把若干挂载点组成虚拟树，
`fileId` 与路径分离——路径会被规范化并被后续挂载遮蔽，而 id 在挂载生命周期内稳定。

**真实档案实测**（`.test/mount-real-nsa.ts`，1.8 GB 的 `arc.nsa`）：

| 步骤 | 结果 |
| --- | --- |
| 打开归档 | 17525 个条目，77 ms，**读取 1280 KB** |
| 构建惰性条目 | 17 ms，**0 额外字节**（纯元数据） |
| 文件系统逻辑内容 | 17525 个文件，1.74 GB |
| 读 64 B @ 0 | **恰好 64 字节**，magic `OggS` |
| 读 128 B @ 33 | **恰好 128 字节** |
| 读 16 B（另一条目） | **恰好 16 字节**，magic `OggS` |

**从磁盘总共读取 1280 KB，占该归档的 0.07%。** 这是「按需加载」的可检验形式——
`stats()` 同时报告实际读取字节与「若整体载入本应读取的字节」，所以惰性是被断言的，
不是被宣称的。

顺带修正了 NSA 读取器自身的一处浪费：原先固定读取 16 MB 头表窗口，而实际表不足 1 MB。
现在按需倍增，从 16384 KB 降到 1280 KB（12.8 倍），条目数与耗时不变。

### ONScripter：上游 WASM 构建（已实测可运行）

**结论先行：不再继续修自研的 ONS 加载器，改用 OnscripterYuri 官方的 Emscripten/WASM 构建。**

原因很直接——自研 TS 实现在真实游戏上 `load()` 就耗尽 4 GB 内存，而官方 WASM 构建**在浏览器里
直接把这个真实游戏跑起来了**。引擎保真度不是「接近」，而是它就是引擎本身。

上游 releases 直接提供 `onsyuri_v0.7.7beta_web.7z`（1.3 MB，含 `onsyuri.js` 199 KB +
`onsyuri.wasm` 4.6 MB）。实测记录（`.test/test-games/onscript`，真实商业游戏）：

```text
ONScripter Yuri v0.7.7beta, (Jh0.8.0,Ons20181218,NSC2.96)
Display: 793 x 446 (32 bpp)          Audio: 48000 Hz 16 bit stereo
## onsyuri_fs: mount_onsgame /onsyuri/onscript
## onsyuri_fs: mount_onssave /onsyuri_save/onscript
页面标题 = "Tsukiniyorisou + Append for ONScripter"   ← 由脚本自身设置
已加载文件：0.txt 1.txt 2.txt arc.nsa arc1.nsa default.ttf（含两个 GB 级归档）
```

页面标题取自脚本自身，说明剧本被**成功解析**（我的 TS 版完全做不到这一步）。

#### 它是怎么被喂数据的

`onsyuri.html` 的加载器需要一个 `onsyuri_index.json`，然后在 Emscripten 虚拟文件系统里挂载，
最后 `callMain(["--root", …, "--font", …, "--save-dir", …])`：

```json
{
  "title": "onscript",
  "gamedir": "/onsyuri/onscript",
  "savedir": "/onsyuri_save/onscript",
  "lazyload": true,
  "files": [{ "path": "0.txt", "url": "./game/0.txt", "lazyload": true }],
  "args": []
}
```

`lazyload` 按文件打开时才去取（`fetch` + 写入虚拟 FS），所以 **GB 级归档不需要预先下载**——
这正是浏览器端跑大型 ONS 游戏的关键。`savedir` 由 `IDBFS` 支持，即存档落在 IndexedDB。

配套工具已放在 `.ref/onsyuri-web/`：`serve.mjs`（带 Range 支持的静态服务器，`.wasm` 以正确
MIME 提供）与 `make-index.mjs`（生成索引）。

#### 这对本项目意味着什么

这是架构上的一次修正：ONS 这一条从「自研解释器」改为「宿主 + 上游 WASM 运行时」，与
Siglus/Artemis 的「宿主 + FFI 契约」是同一形状，只是这里的二进制已经存在。自研 ONS 解释器保留
下来仍然有价值——它是纯 TS、可调试、且对明文脚本的子集能给出逐条兼容性报告——但**不应再作为
该引擎的主运行时**。

许可证方面没有问题：OnscripterYuri 是 GPL-2.0-or-later，可并入本项目的 GPL-3.0-or-later，
WASM 产物随附其 LICENSE。

**仍未做**：接入平台的 `RuntimeProvider` 契约**已经完成**——`@online-gal/engine-core-onscripter-yuri` 里的
`onscripter-wasm` provider（`priority: 95`，高于自研解释器的 90）已注册进 `BUILTIN_PROVIDERS`，
平台能直接启动这个 WASM 引擎。仍未做的是另一半：用 `onsyuri_index.json` 的生成替换现有导入流程。

### 用真实游戏验证桥接层（`.test/test-games/`）

把三款真实游戏放进 `.test/test-games/` 后逐一跑过，结论如下。

**识别层正常**——三款都被正确归类，且证据链符合预期：

| 游戏 | 识别 | 分数 | 证据 |
| --- | --- | --- | --- |
| KiriKiri | `krkr2` | 70 / medium | `adult.xp3` |
| ONScripter | `onscripter` | 120 / **high** | `0.txt` + `arc.nsa`，startup=`0.txt` |
| Artemis | `artemis` | 90 / medium | `root.pfs` + `root.pfs.000` 补丁包 |

> 表里是**自研解释器**的探针结果。现在命中同一个游戏时，WASM 引擎（`krkr2-wasm` / `onscripter-wasm`）
> 会因优先级更高而先认领，见「各运行时实现范围」。

Artemis 那条正好验证了补丁包编号规则：说明书里写的「把汉化补丁改名为 `root.pfs.001`」机制被
正确识别为「基础包 + 编号补丁」。

**执行层暴露了两个此前完全看不见的缺陷**，两者都只在真实数据下出现：

1. **XP3 读取器读不了任何真实档案。** 签名常量与测试 fixture 是照同一份错误理解写的，所以测试全绿
   而真实档案一个都打不开。真实头部已在两个互相独立的档案上核实一致：

   ```text
   58 50 33 0d 0a 20 0a 1a 8b 67 01 | <u64le 索引偏移 @ byte 10>
   ```

   `info` 节点的真实布局也已从字节偏移反推出来（**全部是定长小端整数，没有 var-int**）：

   ```text
    0  "info"
    4  u32le   info 块长度
    8  u64le   flags
   16  u64le   打包后大小
   24  u64le   原始大小
   32  u16le   名称长度（UTF-16 码元数）
   34  UTF-16   名称
   ```

   之前按 var-int 读，得到 `infoSize=13, nameLength=0`，而字节里明明是 `52` 和 `15`——**所有条目名
   因此为空、索引拿不到可用条目**。修正布局是让真实 XP3 可读的下一步。

2. **真实 ONScripter 游戏在 `load()` 阶段耗尽内存**（1 GB 堆即可复现，脚本本身只有 6 MB）。
   已确认不是资源规模问题，而是加载路径上的无界累积；尚未定位到具体位置。

`.test/detect-games.ts` 可对这三款游戏重复运行识别诊断。

### 桥接层移植清单

| AetherKiri 桥接源 | 本项目 | 状态 |
| --- | --- | --- |
| `engine_api/src/engine_input_queue_gate.h` | `player-host/src/input-gate.ts` | ✅ 已移植 |
| `onscripter_runtime/include/onscripter_presentation.h` | `player-host/src/presentation.ts` | ✅ 已移植 |
| `onscripter_runtime/src/onscripter_save_storage.cpp` | `engine/interpreter/onscripter/src/save-storage.ts` | ✅ 已移植（含迁移优先级） |
| `engine_api/src/engine_api.cpp`（注册/选项/调试信息） | `engine-api/` | ✅ 已移植 |
| `siglus_runtime/include/siglus_ffi.h` | `engine/shell/siglus/src/runtime.ts` | ✅ 接口已转写 |
| `rfvp_runtime/src/rfvp_runtime_provider.cpp` | `engine/core/artemis-compat/src/runtime.ts` | ✅ 接口已转写 |
| `onscripter_runtime/src/onscripter_runtime.cpp`（75 KB） | `engine/interpreter/onscripter/src/` | ⚠️ 自研重写，**非逐行移植** |
| `siglus_runtime/src/siglus_audio_output.cpp` | — | ❌ 未移植 |
| `siglus_runtime/src/siglus_jpeg_decoder.cpp` | — | ❌ 未移植 |

需要说明的一点：`onscripter_runtime.cpp` 本身**不是** ONScripter 引擎，而是一层宿主——它设置工作
目录、调用 `ons->openScript()` 与 `ons->init()`、并转发输入与帧。引擎逻辑在 OnscripterYuri 子模块
（`.ref/onscripter-yuri`，55 个源文件）。因此上面第 2 条的内存问题**不能靠移植桥接层解决**：那是本
项目自己重写的脚本加载路径引入的，答案在 OnscripterYuri 的 `ScriptHandler.cpp` 里——`readScript()`
把 `0.txt`…`99.txt` 读成**单个连续缓冲区**，`labelScript()` 一次扫描建立标签索引，执行只是在这个
缓冲区上移动指针。本项目目前的实现与这个设计不同，这正是要对照的地方。

### 移植过程中修复的真实缺陷

这些此前静默存在的 bug 都由新测试捕获：

1. **命令表查找缺失**：`First message line.` 这类无引号叙述文本被解析成命令。ONScripter 靠命令表
   区分命令与文本，现在 `parseNscript` 同样查表（`ONS_COMMANDS`），解析器与解释器不再可能漂移。
2. **`selnum` 变量参数**：`selnum %0,"A",*a,"B",*b` 的第一个参数是变量槽，之前只识别整数形式，
   导致选项错位、最后一个跳转目标丢失（表现为「菜单能点但跳不动」）。
3. **菜单选择的重入**：`chooseOption` 在输入回调里直接改 `pc` 并调用 `run()`，而输入回调可能仍在
   `run()` 的循环栈内，外层循环的 `pc++` 会覆盖跳转。现在改为 `pendingJump`，由循环顶部消费。
4. **`movie` 被当作已处理**：它和 `anime`/`midi` 一起躺在「识别但不实现」的 no-op 分支里并返回
   「已处理」，于是兼容性报告永远显示 clean。现在逐个记录原因，报告能正确给出
   `unsupported` 并附说明。
5. **存档迁移的自反馈循环**：迁移会把刚写入 `savedata/` 的文件当成源文件重复复制。
6. **PFS 记录布局**：我最初按错误的字段顺序（多读一个字段）实现，导致每个包只能读出第一条条目；
   现在按「名字长度 / 名字 / 数据长度 / 偏移 / 长度」读取，并用**表字节的 SHA-1 作为载荷密钥流**。
7. **编译型 `.ks` 被当作明文**：容器头同时包装「原始源码」与「TJS2 字节码」，两者解码成文本后
   无法区分。没有 VM 时后者会被当成空脚本**静默播放**。现在在解码前检查原始字节的签名并拒绝加载。

8. **`@tag` 行形式完全缺失**：KAG3 有两种标签写法。`[tag attr=value]` 是教程里常见的括号形式，
   而 `@call storage="snow.ks"` 这种**行首 `@` 形式**在真实剧本里至少同样常见。缺了它不会报错——
   该行不被识别为标签，就落到文本分支，于是**游戏把自己的脚本源码当对白显示出来**。

9. **`[call]` 被当成 `[jump]`**：`[return]` 是空操作，也没有调用栈。真实剧本常用
   `@call storage="snow.ks"` 加载插件定义，而该脚本以 `[end]` 结束——于是**整个游戏在进入第一句
   对白之前就结束了**，且没有任何报错。现在 `[call]` 压栈（保存整个程序、标签表、文件名与计数器），
   `[return]` 与「被调用脚本里的 `[end]`」都会返回调用方；只有最外层脚本的 `[end]` 才真正结束游戏。

10. **`@call storage="snow.ks"` 解析到错误路径**：KAG3 把裸脚本名解析到**当前剧本所在目录**
    优先于游戏根目录。该剧本位于 `scenario/first.ks`，而文件在 `scenario/snow.ks`；只按根目录解析
    找不到文件，于是这次调用被静默跳过——失败在很久之后、以**另一个文件里 `@eval` 的未定义变量**
    形式暴露出来。现在按「当前剧本目录 → 根目录 → `scenario/`」依次尝试候选路径。

11. **`[history]` 等待一个永远无法满足的条件**：指针处理只恢复 `click`/`input` 两类等待，
    而 `[history]` 等的是一个名为 `history` 的标签——运行时里没有任何东西能满足它，剧本就**永久停住**。
    真实 demo 在第一句对白之前正是这个标签，这就是「什么都没画」的原因。现在 `[history]` 与点击共用
    同一条恢复路径（点一下关闭历史记录，与原生引擎一致）。

12. **`global` 与 `mp` 未定义**：`snow.ks` 用 `typeof(global.snow_object) == 'undefined'` 判断插件
    是否已注册，而 `mp.storage != f.bg` 是转场宏开头的惯用守卫。二者此前都是 `undefined`，
    读取即抛「cannot read property of void」，`@if` 直接中断、分支被静默丢弃——**而那条分支正是初始化
    插件的分支**。现在 `global` 是指向解释器全局环境的代理，`mp` 是真实的宏参数表（随存档持久化）。

> 第 8–12 条全部来自**把真实商业剧本跑起来**，而不是读代码或写 fixture。自编 fixture 永远发现不了
> 它们：fixture 用的是实现者已经知道的写法（括号标签、`[jump]`、根目录路径），而真实数据用的是
> 发行版实际采用的写法。这也是新增 `.test/real-game.test.ts` 的原因——它把探针与运行时指向
> AetherKiri 内置的真实 KAG3 游戏目录，并断言**画出了剧本里真实存在的对白**。

---

## 各运行时实现范围

### KiriKiri / KAG3（`packages/engine/core/kirikiroid2-web`、`packages/engine/interpreter/kirikiri-kag3`）

这个包里有**两条**执行路径，先说的是主线：

- **`krkr2-wasm`（`wasm-provider.ts`，`priority: 105`）**——真正的 KiriKiri2 引擎，编译成
  WebAssembly 后在 iframe 里跑，归档由宿主字节源接缝按 Range 喂进去。它只在
  「构建产物已发布 **且** 游戏源里有可挂载的归档」时才认领游戏，否则让给解释器。
- **自研解释器（`runtime.ts`，`priority: 100`）**——下面这一节讲的都是它。

`krkr2-wasm` 优先级更高：同一个游戏两者都命中时，真引擎胜出。构建配方在
`ports/krkr/kirikiroid2/`，`bash ports/krkr/kirikiroid2/run-build.sh` 退出码 0。

自研的 TJS2 源码解释器与 KAG3 场景执行器。

**TJS2 覆盖**：词法分析、递归下降语法分析、树遍历求值。支持变量作用域（含 `var` 全局提升）、算术/位/比较/逻辑运算符与正确优先级、`?:`、复合赋值、`++`/`--`、函数声明与表达式、默认参数、`arguments`、对象与数组字面量、`for`/`for-in`/`while`/`do-while`/`switch`、`try`/`catch`/`finally`/`throw`、基于原型链的 `class` 与继承、`typeof`（TJS2 拼写为 `void` 而非 `undefined`）、`instanceof`、`in`、可选链。除法为零时抛错而非返回 `Infinity`。

⚠️ **这是源码级解释器，不是字节码 VM。** KiriKiri 实际执行的是 TJS2 编译字节码；本实现只处理
TJS2 *源码文本*。因此编译型 `.ks`（`TJS2` 头部的字节码）会被**明确拒绝**而不是当作空脚本播放
（`first.ks is compiled TJS2 bytecode, which this runtime cannot execute`），
详细的格式分析见 `@online-gal/tjs2-bytecode`。

内置对象：`kag`、`System`、`Storages`、`Scripts`、`Dictionary`、`Math`/`JSON`/`Date`，以及 `setTimeout`/`clearTimeout`。

**KAG3 覆盖**：消息流（`[cm]` `[ct]` `[r]` `[er]` `[br]` `[p]` `[l]` `[wait]` `[click]`）、控制流（`[jump]` `[call]` `[goto]` `[end]` `[if]`/`[elseif]`/`[else]`/`[endif]` 真实分支求值、`[eval]`）、图层（`[bg]` `[image]` `[ld]` `[layopt]` `[position]` `[cl]` `[trans]` `[quake]` `[msgon]`/`[msgoff]`）、文本格式（`[locate]` `[font]` `[ruby]` `[color]` `[size]` `[bold]` `[italic]`）、音频（`playbgm`/`playse`/`playvoice`/`stop*`/`fadebgm`）、交互（`[select]`、`[history]`）、存档（`[save]`/`[load]`）、`[macro]`/`[endmacro]`（加载期参数替换展开）。

**脚本容器**：明文 UTF-16/UTF-8/Shift_JIS `.ks`/`.tjs`，以及编译后的二进制容器（16 字节头 + 定长密钥 XOR + 可选 zlib）。

**明确未实现**：`[trans]` 的 `rule=` 遮罩转场（降级为交叉淡化并记入兼容性报告的 `approximated`）、原生插件（`loadplugin`）、自定义 shader、TJS2 的 `property` 访问器语义、`with` 语句。

### TJS2 字节码（`packages/tjs2-bytecode`）

**目前是格式工具，不是 VM。** 产出是对 TJS2 字节码格式的完整逆向，以及一个能读取并反汇编它的分析器。

**已验证的部分（容器 + 操作码 + 反汇编全链路）：**

- **容器**：`TJS2` + `"100\0"` + 文件长度 + `DATA`/`OBJS` 标签。数据区是七个带类型的常量数组
  （byte/short/long/longlong/double/string/octet），其中三处需要 4 字节对齐填充——**漏掉填充会让
  后面每个字段整体偏移**，这正是我最初卡住的地方。对象记录含 12 个上下文头字段、源码位置表、
  指令数组、变体槽、父/属性/超类引用。
- **操作码表**（`opcodes.ts`）：127 个操作码 = 18 个前置 + 16 个访问器运算符 × 4 种变体 + 44 个后置。
- **指令宽度表**：TJS2 字节码是扁平的 16 位字数组、操作数**没有长度前缀**，唯一遍历方式就是知道
  每个操作码吃几个字。`VM_CALL` 家族尤其特别：参数个数在固定槽位，用 `-1`/`-2` 作哨兵表示
  「参数已在栈上」和「后面还有一张 `(类型, 寄存器)` 表」——所以字必须按 **int16** 符号扩展来读，
  否则 `-1` 会变成 65535 并把遍历带出数组。
- **反汇编**：把常量操作数解析成可读形式（字符串、整数、实数、octet），跳转目标标为代码地址。
  关键断言是**指令行走必须恰好落在 code 数组末尾**——错一个宽度就会让后面全部错位。
- **脚本分类**：区分字节码 / 明文源码 / 未知，并对真实游戏文件验证。

**这一轮抓到的一个静默 bug，值得单独记：** 我最初把 `VM_CHKINS` 同时列在「前置」和「后置」两组里，
于是操作码表有 128 项而不是 127，**它后面所有操作码的编号全部 +1**。这不会报错——只会让
`VM_RET` 从 118 变成 119、让半个表被叫错名字，任何按编号生成的字节码都会被静默误读。
现在 `buildOpcodeNames()` 会检测重名并抛错，测试也把表长（127）与关键编号（`VM_BNOT`=82、
`VM_RET`=118、`VM_DEBUGGER`=126）钉死了。

操作码表与格式布局来自 BSD 许可的 [Kirikiroid2](https://github.com/zeas2/Kirikiroid2)
（`src/core/tjs2/`），出处与许可证声明见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。

**仍未实现**：字节码 **VM**（求值循环）。本平台目前对编译型 `.ks` 的处理是明确拒绝加载，
而不是把它当空脚本播放。

### ONScripter（`packages/engine/core/onscripter-yuri`、`packages/engine/interpreter/onscripter`）

这个包同样有**两条**执行路径：`onscripter-wasm`（`wasm-provider.ts`，`priority: 95`）跑的是
从源码构建的 OnscripterYuri 真引擎（见上文「ONScripter：上游 WASM 构建」），
`runtime.ts` 的 `priority: 90` 解释器是它打不开的游戏的回退。两者共享同一个探针。
下面讲的是解释器。

NScripter 命令语言解释器，扁平程序计数器 + 整数/字符串变量槽模型。

支持：`goto`/`gosub`/`return`/`jumpf`/`jumpb`、算术与比较（`mov`/`add`/`sub`/`mul`/`div`/`mod`/`inc`/`dec`/`numalias`/`stralias`/`itoa`/`atoi`）、条件（`if`/`notif`）、文本与消息（`clr`/`br`/`page`/`er`/`indent`/`texton`/`textoff`）、图形（`bg`/`ld`/`csp`/`csp2`/`cl`/`quake`）、音频（`play`/`playonce`/`wave`/`mp3`/`mp3loop`/`bgmstop`/`stop`）、选择（`select`/`selnum`）、存档（`save`/`load` 直接写 `savedata/save<NN>.dat`）、`caption`、`*define` 块中的 `mode` 分辨率读取与 `define`/`game` 结构标记。

**容器解码**：`nscript.dat`（XOR 0x84/0x85）、`nscript.___` 与 `nscr_sec.dat`（XOR 0xA5/0xA6）、NT2/NT3 字符串数组、明文编号文本。

**明确未实现**：`anime` 动画、`vsp` 视频精灵、`movie`、`midi`、`systemcall`、`savescreenshot`、`fileexist`（固定回答「不存在」）。这些都会进入兼容性报告，附上具体原因。

### SiglusEngine（`packages/engine/shell/siglus`）

**只做识别与配置读取，不执行。** 这是刻意的设计，不是半成品：

Siglus 的引擎本身不在 AetherKiri 的 C++ 桥里，而在 Rust 的 `siglus_rs`（MPL-2.0）——
桥只是个 FFI 宿主。已移植的部分：

- **探针与评分**：`Scene.pck` 得 90（与 AetherKiri 的 `Probe()` 一致），这个分值是 Siglus 独有的；
  `Gameexe.ini`/`Gameexe.dat` 单独只给 55，因为不少无关工具也会生成同名文件，给 90 会让这类目录
  压过真正的 KiriKiri / ONScripter 游戏。两者同时命中得 130。
- **`Data/` 布局**：部分版本把标记文件放在 `Data/` 下，根目录找不到时会继续找。
- **`Gameexe.ini` 解析**：读取 `#SCREEN_SIZE`（游戏原生画布尺寸，AetherKiri 也是用它而不是 resize
  引擎）与 `#WINDOW_TITLE`；支持 `;` / `//` 注释且不破坏引号内的分号。加密的 `Gameexe.dat`
  **没有公开解码器**，因此尺寸保持未知而不是猜测。
- **`SiglusEngineHost` 接口**：把 `siglus_ffi.h` 的 C ABI 逐条转写成 TypeScript
  （见 `packages/engine/shell/siglus/src/runtime.ts` 的对照表）。它声明但未实现，作用是记录
  「一个 WebAssembly 移植需要暴露什么」，并让运行时**不会**伪装成能跑。

因此 `SiglusRuntime.load()` 直接以 `UnsupportedEngineError` 失败，并列出缺失能力（`siglus_rs` 的
wasm 构建、WebGPU 离屏读回、`Scene.pck` 解包、`Gameexe.dat` 解码器、视频/音频后端）。这比一个
能构造、报告成功、然后什么都不画的运行时诚实——后者对玩家而言和「游戏坏了」无法区分。

> **许可证提示**（下一步真去移植 `siglus_rs` 时才会用到）：该引擎是 **MPL-2.0**。MPL-2.0 是文件级
> copyleft，与 GPL-3.0 属于不同体系，但其 §3.3 提供了「二次许可」条款，明确允许把 MPL 代码与
> GPL-3.0 组合，因此组合本身可行；约束是**必须保留 MPL 源文件的许可证声明**，且对 MPL 文件的修改
> 需以 MPL 回馈。当前仓库只是声明接口、未复制任何 MPL 代码，所以尚无冲突，但移植时必须在
> `THIRD_PARTY_NOTICES.md` 中登记。

### Artemis B294（`packages/engine/core/artemis-compat`）

保留包名和游戏库标识，唯一实现是 [B294 独立播放器](ports/artemis/README.md)。同源 iframe 隔离每次会话，按需读取 VFS 文件，游戏内存档写入每个游戏各自的可写目录。退出时取消读取并销毁宿主。旧 compat worker、SDK 桥及其工作流已移除。详见[设计与验收边界](openspec/changes/add-artemis-b294-local/design.md)。

### TyranoBuilder / HTML5（`packages/engine/core/web-html5`、`packages/engine/core/tyranobuilder`）

这些引擎自带渲染器和游戏循环，因此不做帧合成：游戏在 **iframe** 中运行，宿主通过 `postMessage` 按需喂给它文件。

由于导入的目录没有可加载的 URL，运行时注入的引导脚本会：

1. 把游戏自身的 `<script src>` 内联进文档（blob 页面无法发起子资源请求）；
2. 代理 `fetch` 与 `XMLHttpRequest`，把虚拟路径转成 blob URL；
3. 拦截元素 `src`/`href` 赋值；
4. 补上 NW.js/Electron 桌面导出会探测的全局对象（`process`、`nw`、`require`）。

TyranoBuilder 额外注入一个 shim，让桌面导出回退到 Web 存储路径而不是在启动时抛错。

---

## 归档格式支持

| 格式 | 说明 |
| --- | --- |
| ZIP / Zip64 | STORED 直读、DEFLATE 流式解压；底层支持带密码读取 AES ZIP，游戏库暂不提供密码输入 |
| 7z | LZMA2 普通及固实单卷 |
| RAR | RAR4 普通单卷、RAR5 普通及固实单卷 |
| XP3 | 完整索引树（`File` → `info`/`segm`/`adlr`）、XP3 变长整数、zlib 段、XOR 混淆条目（需密钥） |
| NSA / NS2 / SAR | 偏移表 + NUL 结尾文件名；SAR 的 zlib 负载 |
| ASAR | Electron JSON 索引 + 字符串字节偏移 |
| PFS | Artemis 的 `pf8`/`pf7`/`pf6` 容器；目录表 + `SHA-1` 密钥流的载荷 XOR |

ZIP、7z、RAR 的 VFS 读取器可按范围读取 Blob 和支持 HTTP 206 的来源。固实包读取靠后成员时可能重放前面的压缩数据。单次收集上限 64 MiB，单次解压工作量上限 512 MiB；完整支持范围见[浏览器验收记录](openspec/changes/add-vfs-streaming-archive-decompression/tasks.md)。

---

## 测试

测试套件位于 `.test/`，参考实现的上游检出位于 `.ref/`。**两者都不入库**：
`.ref/` 体积大且不是本项目可再分发的代码；`.test/` 是本地工作台，依赖真实游戏数据
（`~13 GB`）与上面那批上游检出，同样不能再分发。需要随仓库发布的测试请放在 `test/`——
`test/` 没有被忽略，`.test/` 才是。两个名字分开，克隆下来的仓库就可以自带 `test/`
而不与这套本地测试冲突。

**克隆后可运行 `npm run test:sources` 的源码上传回归测试，不需要游戏或工具链。**
`pnpm test` 仍是依赖本地工作台的完整套件，缺少该工作台时会明确报错退出，不会伪装成 0 用例通过。
以下目录和用例数是本地历史套件的导航，不是本次整理重跑后的结果。

```
.test/
├── detection.test.ts     # 引擎识别分值表与调度器平局链
├── dispatch.test.ts      # 跨引擎派发：谁赢、可用性是否传到记录、选项键是否合法
├── script.test.ts        # KAG3 标签解析（含属性引号、行续接、字面方括号）
├── kag-macros.test.ts    # 宏展开、条件块剪枝、标签重建
├── tjs.test.ts           # TJS2 源码解释器（表达式、作用域、控制流、类、异常）
├── archives.test.ts      # ZIP / NSA / XP3 读取器（冻结的字节夹具）
├── ons.test.ts           # NScripter 容器解码与命令解析
├── siglus.test.ts        # Gameexe.ini 解析、探针评分、不可用时的报错
├── artemis-b294.test.mjs # 宿主资源、分段读取、存档与 provider
├── tjs2-bytecode.test.ts # 字节码容器往返、操作码表、宽度表、反汇编、分类
├── adapter.test.ts       # 选项表与兼容性统计
├── adapter-layer.test.ts # 手势队列、宽屏几何、savedata 命名与迁移
├── session-launch.test.ts # 应用启动路径：运行时选择、不可用引擎、存档往返、真实出帧
├── real-game.test.ts     # 真实游戏目录：识别、启动、绘制真实对话
├── kag-runtime.test.ts   # 端到端：KAG 会话（含跨脚本控制流与拒绝字节码）
├── ons-runtime.test.ts   # 端到端：ONScripter 会话
├── ons-wasm-provider.test.ts # `onscripter-wasm` provider：注册、优先级、缺画布时不半启动
├── kiri-host-source.test.ts  # 宿主取数通道：URL→key、按 key 缓存、越界短读、缺文件语义
├── kiri-vlfs-host-source.test.ts # 接缝端到端：vm 载入真实 vlfs.js，断言 fetch 零调用 + 反向对照
├── kiri-wasm-page.test.ts    # createKiriPage：URL 参数、load 时才注入、dispose 语义
├── kiri-wasm-provider.test.ts # `krkr2-wasm` provider：优先级、部署门控、挂载推导
├── lazy-fs.test.ts       # 字节粒度懒加载 VFS
├── sync-bridge.test.ts   # 同步桥（WASM 需要同步读，而平台接口是异步的）
├── harness/              # 模拟浏览器（jsdom + canvas 桩 + 假时钟），只服务测试
└── test-games/           # 真实游戏数据（~13 GB），只读输入，永不提交
```

> 上表是完整的本地套件（`npm test` 实测 **416 tests / 411 pass / 0 fail / 5 skipped**），
> 但**不是每个用例都能在任何机器上跑**。因缺少 `.ref/` 检出而
> 自行 skip 的有 `real-game.test.ts` 与 `kiri-vlfs-host-source.test.ts`（各自 `existsSync`
> 判断后才注册用例）。`archives.test.ts` 里另有 5 个 `it.skip`，那是**永久跳过**：XP3 分块
> 索引读取器还没实现，与其拿夹具把它们凑绿，不如留成待办并写清为什么。当前的 5 skipped 指的就是这 5 个。

`kag-runtime.test.ts` 与 `ons-runtime.test.ts` 走的是应用真实调用路径
（`create` → `load` → `tick`/`sendInput` → `save`/`restore`），用 `.test/harness/browser.ts`
提供的模拟浏览器（jsdom + 录音式 canvas 桩 + 可控假时钟）驱动场景。验证的是**模块之间的接线**：
能识别却无法启动、`[wait]` 之后不再恢复、存档丢失程序计数器这类问题都由它捕获。

---

## 项目结构

```
apps/app/                    Astro 静态站点（页面 + Svelte 交互岛）
packages/
├── engine-api/              运行时契约、调度器、选项表、兼容性统计、内存数据源
├── vfs/                     数据源、归档读取器、路径工具
├── image-codec/             图像解码（原生格式 + TGA）
├── player-host/             图层合成、文本排版、音频、帧循环、输入、手势队列、宽屏几何
├── engine/                  引擎运行时，按 <kind>/<上游引擎全名> 分层
│   ├── core/kirikiroid2-web/      KiriKiri 真实 WASM 引擎宿主（上游 kirikiroid2-web）
│   ├── core/onscripter-yuri/      ONScripter 真实 WASM 引擎（上游 OnscripterYuri）
│   ├── core/artemis-compat/       Artemis B294 provider 和 iframe 宿主
│   ├── core/tyranobuilder/        TyranoBuilder（复用 Web 运行时 + shim）
│   ├── core/web-html5/            HTML5 内嵌运行时
│   ├── interpreter/kirikiri-kag3/ KiriKiri/KAG3（TJS2 源码解释器 + 场景执行器）
│   ├── interpreter/onscripter/    ONScripter（容器解码 + 命令解释器 + savedata 约定）
│   └── shell/siglus/              SiglusEngine（识别 + Gameexe.ini 读取 + FFI 契约声明）
├── tjs2-bytecode/           TJS2 字节码格式（容器 · 操作码表 · 宽度表 · 反汇编 · 分类）
└── core/                    游戏库、存档、设置、会话启动
ports/                       把上面的运行时接到真实引擎的构建配方与浏览器 harness
├── env.sh                   shell 侧共享环境（仓库根、.ref、emsdk、路径转换）
├── lib/ref.mjs              ES 模块侧的同一件事，供 *.mjs 补丁器使用
├── ons/                     ONScripter：构建配方 + shim + worker harness
├── krkr/kirikiroid2/        KiriKiri（现行）：构建配方 + vcpkg overlay ports + 浏览器测试
├── krkr/krkrsdl2/           KiriKiri（早期方案，已被取代，保留其诊断结论）
└── artemis/                 B294 独立源码、构建与校验安装脚本
    ├── src/                 手写 C++ 产品（340 个，均已入索引）
    ├── REWRITE.md           重写约束；存在约束不表示全树已通过
    ├── rewrite-names.tsv    函数与产品路径台账（须区分占位和有效映射）
    ├── reverse/             拼接器、桥接构建与诊断配方；非独立完整引擎
    └── vendor/              已跟踪 SDK 参考输入；再分发授权未解决
scripts/                     仓库自身的布局、上传检查及测试入口
test/                        可交付的源码上传回归测试，无需私有游戏
.test/                       本地跨包套件、游戏与证据（gitignored）
```

### 代码放在哪里（约定）

**模拟/移植源码放在对应的 `packages/`、`apps/`、`ports/`；随仓库交付的测试放在 `test/`。**
`.test/` 是被忽略的本地套件、游戏与证据工作台，不能承载 clean-clone 所需代码。
目录边界、已有资产例外和逐路径上传检查见 [`源码布局指南`](docs/source-layout.md)。

这条约定来自一次真实的代价：整套 WASM 移植——构建脚本、Android shim、harness，甚至引擎
patch——最初全都躺在 `.test/` 里，结果**没有任何东西能推送**，新克隆也根本构建不出来。后来把
它们移进了 `ports/`。

`npm run check:layout`（也挂在 `npm test` 前面）会扫描所有**已跟踪**的 `packages/`、`apps/`、
`ports/` 代码文件，若出现对 `.test/` 的引用就失败。它只看代码，注释会先被剥掉，因此正文里
解释这条约定的文字不会误报。

ONS / KiriKiri 从忽略的 `.ref/` 或 CI 临时目录取得固定上游源码；Artemis 使用同仓库 B294 源码。工具链另行准备，见 [ports 导航](ports/README.md)。

工作区使用 pnpm workspace；packages 通过 `tsc -b` 增量编译，开发时 Astro/Vite 直接解析 TypeScript 源码（`development` 导出条件），生产构建消费 `dist/`。

---

## 许可证

项目自有代码声明 **GPL-3.0-or-later**，见 [`LICENSE`](LICENSE)。第三方材料的出处与
适用声明见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)；根许可证不覆盖缺少授权的 SDK。
选择 GPL 与 AetherKiri 的适配知识来源相一致，但兼容性不等于全部分发义务已履行。

| 项目 | 许可证 / 材料边界 | 当前使用与分发要求 |
| --- | --- | --- |
| [AetherKiri](https://github.com/AetherKiri/AetherKiri) | GPL-3.0-or-later | provider / 宿主架构参考；实际引入代码须保留声明并履行 GPL 义务 |
| [OnscripterYuri](https://github.com/YuriSizuku/OnscripterYuri) | 源码头部声明 GPL-2.0-or-later | 固定源码构建 wasm；分发二进制仍须提供对应源码及声明 |
| [Kirikiroid2](https://github.com/zeas2/Kirikiroid2) | BSD 风格 | TJS2 格式表参考；保留适用版权与许可声明 |
| [Tyranor-Next](https://github.com/Weiss-UltimateSavior/Tyranor-Next) | GPL-2.0-or-later | 当前借用引擎特征事实与分层设计，未复制实现 |
| [siglus_rs](https://github.com/xmoezzz/siglus_rs) | MPL-2.0，尚未引入 | 如后续移植，核对二次许可适用条件并保留 MPL 声明 |
| [Artemis B294](ports/artemis/) | 项目许可与[第三方声明](ports/artemis/b294/THIRD_PARTY.md) | 提供对应源码并保留运行时许可文件 |
| [kirikiroid2-web](https://github.com/fenghengzhi/kirikiroid2-web) | 实际 LICENSE 为 Kirikiri BSD 风格及各依赖声明，不能只看 README 的 MIT 标识 | 上游构建及 VLFS 补丁；源码与二进制声明义务均需保留 |

旧 SDK 及其转译体不属于 B294 发布内容。

### 包与下游义务

workspace 包与应用保持 `private: true`、GPL-3.0-or-later，不发布 npm。GitHub artifact / 可选
release tarball 的获取方式见 [`制品下载指南`](docs/fetch-engine-artifacts.md)。
ONS 包带引擎资产；KiriKiri 页面资产单独部署；Artemis B294 独立包对应源码与构建脚本见 [ports/artemis](ports/artemis/README.md)。

分发基于本项目的 GPL 组合或修改版本，应按适用 GPL 条款保留许可、提供对应源码并履行其他义务；
是否构成组合程序需看实际集成方式，不能概括为「任何链接一律同许可」。
未纳入仓库的上游源码同样有对应源码、版权及依赖许可义务。
