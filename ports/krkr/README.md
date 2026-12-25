# KiriKiri WASM

OnlineGal 的原生 KiriKiri 引擎使用 [KRKRSDL3](https://github.com/krkrsdl3/krkrsdl3_build) 的 WebAssembly 构建。KAG3 TypeScript 解释器继续提供回退。运行时 ID `krkr2-wasm` 和 iframe 入口 `/krkr2-web/index.html` 沿用原有配置。

## 构建与部署

[上游锁定清单](../../.github/upstream-pins.json)记录了 KRKRSDL3 和 vcpkg 的 commit。构建需要递归初始化上游 submodules，并使用 Emscripten 6.0.9。

[CI 配方](../../.github/workflows/build-wasm-krkr.yml)调用 [build-krkr.sh](../../.github/scripts/build-krkr.sh)。本地先运行 `pnpm install --frozen-lockfile` 安装 daisyUI，再使用同一构建脚本，在环境中设置 `UPSTREAM_PATH`、`VCPKG_ROOT` 和 `EMSDK`。脚本会给专用 KRKRSDL3 检出应用下列适配。

- [patch-web.mjs](krkrsdl3/patch-web.mjs)接入浏览器播放页和原生文件调用。播放页默认窗口模式，等比缩放画布，支持通过工具栏切换浏览器全屏。加载、错误、日志、存档按钮和游戏弹窗使用内置的 daisyUI 样式。
- [file-io.inc](krkrsdl3/file-io.inc)通过 Asyncify 和 Emscripten pthread 代理交给浏览器处理字节读取。
- [storage.js](krkrsdl3/storage.js)处理 XP3 的 HTTP Range 和宿主 VFS，并限制范围缓存的大小。导入 ZIP 时使用 VFS 展开的目录和文件。

`dist/krkr/` 包含 `index.html`、`index.js`、`index.wasm`、`index.data`、`onlinegal-storage.js` 和上游 `LICENSE`。将这些文件部署在同一目录，用 `configureKirikiriWasm({ pageUrl })` 指向 `index.html`。iframe 与宿主须同源，且响应须提供 COOP/COEP 以启用 WebAssembly 线程。

独立页面使用 `index.html?xp3=/data.xp3` 时，XP3 服务器需要支持 `HEAD`、`206 Partial Content` 和 `Content-Range`。应用 iframe 通过宿主的 `GameSource` 读取主 XP3，并允许引擎在同一游戏目录内按需查找补丁包和散装脚本。独立 HTTP 模式仍只访问指定的 XP3，不会向服务器探测其他文件。

宿主按 512 KiB 分页，最多缓存 32 页。连续大块读取每批最多 16 页（8 MiB），直接写入 WASM 内存，避免挤出常用的索引和脚本页。对于 ZIP 中未加密、未压缩的条目，每个 VFS 读取器默认最多并行读取 16 个分段。打开归档时可用 `maxParallelReads` 将并发数调低（整数 1–16），不改变每批的字节上限。压缩和加密条目继续走原有解码和验证流程。

Alpha 构建先验证固定版本的引擎文件，再在应用输出目录中用本仓库的 `storage.js` 替换 `onlinegal-storage.js`。发布清单记录实际交付文件的大小和摘要，并保留原始文件信息；不修改下载缓存。

[`kirikiroid2/`](kirikiroid2/) 和 [`krkrsdl2/`](krkrsdl2/) 保留旧版构建与诊断工具。许可说明见 [THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md)。测试游戏和存档存放在本地测试目录。
