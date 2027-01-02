# 引擎支持与兼容性

游戏导入后，浏览器会根据目录中的文件判断引擎。**识别到引擎不等于一定能启动，更不等于每个游戏都能完整运行。**

## 先看构建

下表对比 Beta 的目标范围与 Alpha 测试构建，不代表两个频道都已上线。请在[插件系统](../../plugins/usage.md)查看本站提供的版本。

| 引擎 | 公开 Beta | Alpha 测试构建 | 说明 |
| --- | --- | --- | --- |
| [ONScripter / NScripter](./onscripter.md) | 提供 | 提供 | 主要支持范围；WASM 引擎优先，部分构建可带解释器回退 |
| [KiriKiri / KAG](./kirikiri.md) | 提供 | 提供 | 主要支持范围；优先使用原生 WASM 引擎 |
| [CatSystem2](./catsystem2.md) | 不提供 | 可选 | 实验性，需要构建中安装对应核心 |
| [Ethornell / BGI](./ethornell.md) | 不提供 | 可选 | 实验性，需要构建中安装对应核心 |
| [Ren’Py](./renpy.md) | 不提供 | 可选 | 实验性，部分网页导出或桌面目录在 Alpha 中运行 |
| [artemis](../index.md#artemis) | 不提供 | 可选 | 实验性，需 WebGL 2；不支持平台快照 |

实际的可用状态以游戏卡片的提示为准；请在 **设置 → 引擎** 查看各引擎的状态与原因。页面顶部显示“未识别”表示没有找到可用的入口文件；显示“本测试版不支持”或具体原因表示已识别但当前构建不能运行。

如果你想在公开 Beta 中运行实验引擎的游戏，看到“不支持”是预期行为，不是导入步骤出错。

## 如何判断游戏使用的引擎

常见引擎可以从根目录的特征文件判断：

| 看到这些文件 | 通常是什么引擎 | 查阅 |
| --- | --- | --- |
| `nscript.dat`、`nscript.___`、`nscr_sec.dat`、`onscript.nt2/nt3`、`.nsa` | ONScripter / NScripter | [ONScripter / NScripter](./onscripter.md) |
| `data.xp3`、`startup.tjs`、`Config.tjs`、`first.ks`、`System.tjs` | KiriKiri / KAG | [KiriKiri / KAG](./kirikiri.md) |
| `*.int`、`main.kcs`、`kcs/main.kcs` | CatSystem2 | [CatSystem2](./catsystem2.md) |
| `system.arc`（BURIKO ARC20）、`data*.arc`、`sysgrp.arc`、`sysprg.arc` | Ethornell / BGI | [Ethornell / BGI](./ethornell.md) |
| 启动器 + `game/` + `renpy/`，或 `index.html` + `game.zip` + `renpy.wasm` | Ren’Py | [Ren’Py](./renpy.md) |

无法确认时可以搜索文件名，或在安装目录查看启动程序名。不要只凭文件夹名判断引擎。

## 浏览器能力

- 需要 **IndexedDB** 保存游戏库、授权记录和部分引擎存档。
- 当前主要验证 **桌面版 Chromium 内核浏览器**（Chrome / Edge）。Firefox、Safari、移动浏览器可能缺少某些能力；页面会在无法启动时显示原因。
- 原生 WASM 引擎可能需要 WebAssembly、OffscreenCanvas、`SharedArrayBuffer`、`DecompressionStream` 或 `createImageBitmap`。这些能力通常由浏览器版本和站点响应头决定，不是玩家需要手动开启的选项。
- 不支持目录授权的浏览器会退化为文件选择框；此时本地游戏会复制到当前浏览器站点存储中。

## 两套运行方式

同一引擎可能有两种实现：

- **原生 WASM 引擎**：运行实际引擎的 WebAssembly 构建，兼容性通常更好。需要站点正确部署引擎资源。
- **脚本解释器**：在浏览器里重写并执行脚本，只覆盖部分语法和命令，用于没有原生引擎或原生引擎无法启动的情况。

当前版本会优先选择可用的原生引擎。解释器是回退方案，能力有限，详细边界见[已知限制](./limitations.md)。

## 遇到问题时

1. 确认选择的游戏根目录正确。
2. 查看游戏卡片上的不可用原因。
3. 查阅对应引擎页面的“常见问题”。
4. 如果仍无法解决，按[常见问题与反馈](../faq.md)准备信息。
