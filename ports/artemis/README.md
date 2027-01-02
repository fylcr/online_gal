# artemis · 独立 WebAssembly 播放器

本站仅构建 [artemis 独立播放器源码](source/)。保留 `artemis` 游戏标识及
`@online-gal/engine-core-artemis-compat` 包名，包内不再有 compat worker、SDK 桥或旧加载器。
仅在 Alpha 管理器和安装后启动的本机开发服务器上启用，Beta 不变。

## 源码来源

同步自 `fylcr/artemis` 提交 `01fd433470d3e9afed0b54c85ef6088661451e58` 的
`targets/selectoblige-trial-2024/artemis-cpp/`，对应 `source.tar` 的 SHA-256 为
`33e1960d9da36f164a2a524c475995af7391c28d7c645214e101484885de51a5`。
C++、头文件、Web 宿主、CMake 模块、依赖脚本和声明保留原始字节。
顶层 CMake 只保留独立目标；不导入原加载器、ABI 后处理与双目标打包脚本。
构建不需要访问来源仓库。引擎名固定为 `artemis`，发布标签只用于固定制品。

## 使用与构建

在仓库根目录执行，使用 Node 22.12+。使用已发布的固定构建需要 curl 和 tar：

```bash
node ports/artemis/install.mjs
npm run build:packages
pnpm --filter @online-gal/app exec astro dev --host 127.0.0.1
```

在游戏库添加游戏目录而非引擎压缩包。使用 WebGL 2；支持主包与编号补丁、单独的
`artemis.data` 和松散脚本。仅支持游戏内存档。合成测试不代表真实游戏可用。

要从源码重建同一版本，在已配置 Emscripten 6.0.9、Clang 24、CMake 4.4.4、Ninja
和 bsdtar（Windows 使用系统 tar）的终端执行：

```bash
node ports/artemis/build.mjs --jobs 4
# 已有依赖缓存时追加 --cache <下载目录> --offline
```

脚本在 `ports/artemis/out/` 下创建隔离目录，校验并展开[锁定依赖](source/THIRD_PARTY.md)，
只编译 Release、诊断关闭的 `artemis` 目标。源码按提供者授权以项目许可证公开；
第三方依赖保留各自的许可。源码标签为 [engine-artemis-r1](https://github.com/fylcr/online_gal/tree/engine-artemis-r1/ports/artemis)。
[release.mjs](release.mjs) 锁定发行包及 19 个文件（5 个运行文件、14 个声明）的长度和 SHA-256。
安装与源码重建都须通过同一清单校验才替换 `out/standalone/`，拒绝意外文件。
更改源码或工具链后须重新核验，发布新标签并更新清单，不要覆盖旧发行包。

`npm run build:alpha` 自动取得或复用已验证的 `artemis.tar.gz`，放在管理器的 `engines/artemis/`。
原始研发包、分析工具和其他构建不参与生产构建。
