# 引擎源码布局与 GitHub 上传边界

这份导航回答三件事：**源码在哪里、构建从哪里进入、哪些本地资料不能被顺手提交**。


## 一、三套引擎的源码边界

| 引擎 | 本仓库维护的源码 | 构建时取得的引擎输入 | Linux CI 主入口 |
| --- | --- | --- | --- |
| ONScripter | [`ports/ons/`](../ports/ons/README.md) 的事件 shim、配方及 harness；[`engine-core-onscripter-yuri`](../packages/engine/core/onscripter-yuri/) 的浏览器适配 | 固定 commit 的 OnscripterYuri C++ 检出 | [`build-ons.sh`](../.github/scripts/build-ons.sh) |
| KiriKiri | [`ports/krkr/`](../ports/krkr/README.md) 的 VLFS 接缝、vcpkg overlays、配方；[`engine-core-kirikiroid2-web`](../packages/engine/core/kirikiroid2-web/) 的 iframe 接线及 [`engine-interpreter-kirikiri-kag3`](../packages/engine/interpreter/kirikiri-kag3/) 解释器回退 | 固定 commit 的 kirikiroid2-web C++ 检出及 submodules | [`build-krkr.sh`](../.github/scripts/build-krkr.sh) |
| Artemis | [B294 源码](../ports/artemis/b294/) 和 [宿主](../packages/engine/core/artemis-compat/src/b294/) | 仅 B294 standalone；锁定第三方依赖 | [构建和发行包安装](../ports/artemis/README.md) |

固定版本见 [`upstream-pins.json`](../.github/upstream-pins.json)，实际 workflow 的默认值也要同步维护。
该表只负责 ONS/KiriKiri；Artemis 由同仓库源码标签及独立清单锁定。
共享构建和包闭包装配分别见
[`build-wasm-reusable.yml`](../.github/workflows/build-wasm-reusable.yml) 与
[`make-package.mjs`](../.github/scripts/make-package.mjs)。
本地脚本不是一律跨平台：KiriKiri 的本地配方仍有 Windows / 本机路径。

## 二、源码交付与包可用性是两件事

| 引擎 | 当前 GitHub 构建交付形状 | 必须保留的限制 |
| --- | --- | --- |
| ONS | engine-core-onscripter-yuri private tarball，装入本次引擎资产和 workspace 依赖闭包 | worker 同步取数需要 SharedArrayBuffer；部署须正确设置隔离响应头 |
| KiriKiri | engine-core-kirikiroid2-web private tarball + 单独的六个引擎页面资产 | tarball 未内置这六个文件；需要部署页面并配置 `pageUrl`，不是完全自包含包 |
| Artemis | Alpha 管理器内的 `engines/artemis/`（5 个运行文件和 14 个许可文件） | 非自包含 npm 包；真实游戏待验收 |

全部运行时包保持 `private: true`、GPL-3.0-or-later，不发布 npm。
下游不应自行编译 wasm，但 KiriKiri 的自包含包目标及 Artemis 的完整游戏验收仍未完成。
历史下载与测试记录见 [`fetch-engine-artifacts.md`](fetch-engine-artifacts.md)；本次未重跑这些记录。

## 三、留在本机的内容

| 边界 | 处理方式 |
| --- | --- |
| `.ref/`、`.test/` | 上游检出、游戏、存档、本地套件与证据；已忽略，不删除 |
| `dist/`、`out/`、`build-final/`、编译缓存 | 构建输出，不作为源码提交。包括 `ports/artemis/out/` |
| 下载的 WABT、Zig、emsdk、vcpkg 二进制缓存 | 本机/CI 依赖，不是自有源码 |
| `test/` | 可随仓库交付、无需私有游戏的测试；本次上传检查器回归测试与新 CI 契约测试放这里 |

**已有资产例外不自动删掉：**

- [`engine/core/onscripter-yuri/assets/`](../packages/engine/core/onscripter-yuri/assets/) 的三个引擎资产已跟踪；更新需另行验收。
- VFS 四个已跟踪的解码器 WASM 只允许锁定的 Git blob；不允许任意替换。
- Artemis 不提交 SDK、转译生成体、引擎二进制或原始研发包。许可见 [第三方声明](../THIRD_PARTY_NOTICES.md)。

## 四、提交前检查

执行 `npm run check:layout`、`npm run check:sources`、`npm run test:sources`；
显式暂存后再运行 `npm run check:sources -- --staged`。检查器区分工作树和索引，
既不自动暂存，也不证明授权或游戏兼容性。
