# Tasks

`file-system` 负责本变更的浏览器选型、VFS 和游戏库实现及验收。先用本地 Blob 和跨源 HTTP Range 夹具验证 ZIP 路线。ZIP 能力验证通过后即可实现共用接口和 ZIP 读取，同时推进 7z、RAR 的选型验证。各格式通过对应的第 1 节验证后即可接入第 2 节。第 3.2a 项在 WebDAV 可寻址挂载就绪后执行。

## 1. 浏览器选型验证

- [x] 1.1 建立可重复的读取夹具及指标。为同一内容生成 ZIP/Zip64、7z、RAR4、RAR5，覆盖普通单卷、7z/RAR solid、至少一种 zip.js 支持的加密 ZIP。准备本地 Blob 和能够记录 `Range` 的跨源 HTTP 夹具。记录源读取的偏移、请求数和总字节、首块耗时、索引与解码器内存、在途输出峰值。记录夹具生成命令和预期哈希。
- [x] 1.2 用 `@zip.js/zip.js` 验证自定义偏移 Reader、`WritableStream` 输出、STORED 成员直读、DEFLATE 分块、Zip64 和加密 ZIP。至少对一个大成员验证消费尚未完成时能收到首块。若关键接口不满足需求，按同样的输入与输出指标验证 `unzipit`，逐项记录其格式与加密支持。
- [x] 1.3 用 `7z-wasm` 验证 Worker 内 `WORKERFS` 的 Blob 切片读取。对普通和 solid 夹具分别验证网络偏移桥接、成员分块输出及背压，测量 WASM 线性内存和 JS 队列峰值。若需要定制构建，记录所需读写回调、源码版本和构建命令。首选不满足时用相同指标验证 JS7z 或具备所需接口的 7-Zip 构建。
- [x] 1.4 用 libarchive 浏览器 WASM 分别验证 RAR4/RAR5 的 read/seek 回调、索引读取、`archive_read_data_block()` 和中后段 solid 成员。针对缺失的变体记录复现；`node-unrar-js` 只有在能证明分段输入和分块输出，并核对可分发许可后才进入备选。用同一夹具对比原始文件字节、对网络的读取范围和输出实测峰值。
- [x] 1.5 把各库的实测结果、没有通过的来源或变体、WASM/JS 体积、对应源码与许可证写回本任务节。按实际浏览器可用能力选择实现路径，给出索引、并发、输入、解码工作量、内存和输出预算的默认值及测试上限。

### ZIP 浏览器证据（1.1 ZIP 子集、1.2）

Chromium 156.0.8078.4，`@zip.js/zip.js` 2.25.0（BSD-3-Clause）。在独立工具目录运行 `npm install @zip.js/zip.js@2.25.0 @noble/hashes@2.2.0 esbuild@0.27.7 playwright@1.65.1`，安装匹配的 Chromium 或设置 `CHROMIUM_PATH`。从工具目录运行 `node <变更目录>/fixtures/run-zip.mjs`。脚本生成同一确定性内容并逐项验证 SHA-256，设置 `ARCHIVE_PROBE_FULL_TRACE=1` 可输出所有偏移。HTTP 页面和归档通过两个不同端口模拟跨源，归档端记录实际 `Range` 和 `206`。

| 用例 | 建索引请求 / 字节 | Blob / HTTP 首块 ms | 共读取字节 | 已交付 / 单次写入峰值 |
| --- | ---: | ---: | ---: | ---: |
| 普通 ZIP STORED 48 MiB 后读 96 KiB | 2 / 65,689 | 4.2 / 14.2 | 164,066 | 98,304 / 98,304 |
| 普通 ZIP DEFLATE 全读 | 2 / 65,689 | 7.4 / 17.2 | 37,976,502 | 75,497,472 / 65,536 |
| DEFLATE 慢消费后取消 | 2 / 65,689 | 6.1 / 24.1 | 852,172 | 196,608 / 65,536 |
| 强制 Zip64、AES-256 全读 | 4 / 65,726 | 128.4 / 11.8 | 592,165 | 1,048,576 / 65,536 |

普通归档 113,408,520 字节，Zip64 夹具 526,654 字节。完整 DEFLATE 前 4 个偏移（偏移 / 长度）为 113,342,963 / 65,557、113,408,366 / 132、75,497,537 / 30 和 75,497,567 / 21，合计 583 次读取。慢写端每次等待 25 ms，在第 3 块取消，两侧都收到 `AbortError`，合计 16 次读取。两侧均通过缺密码和密码错误诊断。DEFLATE 同时执行写入的数量最高为 1。`performance.memory` 中完整解压时采样到的 JS 堆增长约 95 MiB（Blob）和 45 MiB（HTTP），含 GC 前分配，浏览器没有公开原生解码器独立峰值。探针未启用 zip.js Worker，未观察到独立 WASM 请求。

预期 SHA-256：完整 72 MiB `698365afa3bc3586df568d4d23dfb0212d174766bfbb57e85c0c39a185a1c28e`，STORED 范围 `3f4a1e54fdd44f994edb57b837843b782cef791d6373ee51eb15ff1a5dbe96ae`，AES 1 MiB `74a2a97f4f11143682edf4fdb551a7b5cc22feeb3f6ee233323b6dfdbadf6989`。`ZipReader` 通过自定义 `Reader` 与 `WritableStream` 满足 ZIP 验证条件。发行包独立 WASM 55,126 字节、Worker 28,349 字节。探针未压缩 JS 411,267 字节，含哈希库。正式产物的取消与静态分发结果见下文。[zip.js 2.25.0 源码](https://github.com/gildas-lormeau/zip.js/tree/v2.25.0)

### ZIP 正式 VFS 验收（2.1、2.2 ZIP、2.3 ZIP、3.1 ZIP、3.2 ZIP）

在上述命令加 `--vfs` 运行 Chromium 156.0.8078.4。该模式编译实际 VFS 和游戏库入口，核对哈希与服务端范围日志。113,408,520 字节的普通 ZIP 在 Blob / HTTP 上分别用 4 / 5 次输入读建索引，读 65,700 / 65,701 字节。以下总读取量含索引。

| 用例 | Blob / HTTP 总读取字节 | Blob / HTTP 首块 ms | 交付字节 |
| --- | ---: | ---: | ---: |
| STORED 48 MiB 后读 96 KiB | 164,077 / 164,078 | 5.7 / 13.7 | 98,304 |
| DEFLATE 顺序跳过 1 MiB 后读 96 KiB | 852,183 / 852,184 | 15.7 / 41.6 | 98,304 |
| DEFLATE 完整 72 MiB | 37,976,513 / 37,976,514 | 7.6 / 14.6 | 75,497,472 |
| DEFLATE 慢速消费后取消 | 852,183 / 852,184 | 4.9 / 14.3 | 196,608 |
| Zip64 AES-256 完整读取 | 592,176 / 592,177 | 26.5 / 16.4 | 1,048,576 |

完整流输出块峰值 65,536 字节。完整 DEFLATE 的 Chromium JS 堆增长采样约为 109 / 92 MiB，含 GC 前分配。整成员和单次范围收集上限 64 MiB，输入分块 64 KiB，索引读取上限 8 MiB，索引条目上限 32,768，单次读取的解压工作上限 512 MiB，每归档一个解码操作与八个等待请求。完整读取检查完整性，部分读取只处理请求所需的范围。

加密夹具通过正确密码、缺少密码与错误密码测试。连接测试分别覆盖忽略 Range 的 200 响应、CORS 拒绝、未暴露 Content-Range、短读、不可寻址来源、版本变化及取消。测试页面在打开 ZIP 前未发出 ZIP 解码器请求。游戏库夹具保留了原 ZIP 路径，经引擎宿主范围接口读出对应哈希，写入的本地存档在关闭并重开后可读。

### 7z 与 RAR 浏览器证据（1.1、1.3–1.5、2.3、3.2）

复现使用 Chromium 156.0.8078.4。工具目录在 ZIP 依赖之外安装 `7z-wasm@1.2.0` 与 `7zip-bin@5.2.0`。设置 `ARCHIVE_PROBE_TOOLS` 指向工具目录，`RAR_PROBE_RAR` 指向 RAR 6.23（Windows 可指定 `wsl:/…/rar`）。从仓库根运行以下命令。两个生产入口均生成确定性数据，核对期望 SHA-256 和真实的跨源 `206` 范围。`ARCHIVE_PROBE_FULL_TRACE=1` 展开全部偏移。

```sh
fixtures=openspec/changes/add-vfs-streaming-archive-decompression/fixtures
node "$fixtures/run-7z.mjs"
node "$fixtures/libarchive-7z-run.mjs" --vfs
node "$fixtures/run-rar.mjs" --vfs
node "$fixtures/run-legacy.mjs"
node "$fixtures/run-pages.mjs" --build
```

`7z-wasm` 1.2.0（7-Zip 24.09）用 Worker 中的 `WORKERFS` 正确读取带底层偏移的 Blob。24 MiB 普通和 solid 成员分别通过 17 / 21 次跨源范围读，读取 12,655,016 / 17,399,591 字节。自定义同步读桥需要 `SharedArrayBuffer` 与跨源隔离。普通解包仍把 24 MiB 成员写入 MEMFS，stdout 测试在命令返回前已排队整个 1 MiB 样本，无法等待下游消费。该构建未公开可测量的 WASM 内存。探针 Worker 2,329,311 字节，原 WASM 1,651,931 字节。采用验证通过的定制 libarchive 3.8.5 + liblzma 5.8.1 构建。独立探针及命令见 [7z 选型记录](fixtures/libarchive-7z-results.md)。

RAR4 和 RAR5 使用同一套 libarchive 3.8.5 异步 read/skip/seek 与 `archive_read_data_block()`。RAR4 普通成员通过。RAR4 solid 的中、后成员均无法由 libarchive 输出，且生产入口读 17 字节后明确拒绝。RAR5 普通和 solid 均通过。RAR5 直接遍历原文件头并跳过压缩数据，solid 后段解码从适用压缩块起点重放。RAR 6.23 仅用于生成两种格式夹具。

下表采用 HTTP 生产 VFS 数据，包含建索引的读取量。Blob 结果也通过同一哈希校验。7z 普通和 solid 压缩包分别为 7,511,894 / 6,725,675 字节，RAR4 普通、RAR5 普通与 RAR5 solid 分别为 79,979,050 / 79,936,969 / 3,258,084 字节。

| 用例 | 请求数 | 读取字节 | 首块 ms | 交付块峰值（字节） |
| --- | ---: | ---: | ---: | ---: |
| 7z 普通 / solid 建索引 | 4 / 4 | 65,740 / 65,738 | — | — |
| 7z 普通后段成员完整读 16 MiB | 46 | 2,635,509 | 55.1 | 65,536 |
| 7z solid 后段成员完整读 16 MiB | 110 | 6,857,108 | 563.6 | 65,536 |
| 7z 普通 / solid 后段成员区间读 32 KiB | 13 / 80 | 524,685 / 4,915,593 | 97.6 / 551.2 | 32,768 |
| 7z 大成员区间读 32 KiB | 8 | 327,847 | 77.8 | 32,768 |
| 7z 大成员流读 72 MiB | 392 | 25,438,258 | 44.5 | 65,536 |
| RAR4 / RAR5 普通建索引 | 7 / 14 | 262,168 / 204 | — | — |
| RAR4 / RAR5 普通 STORED 48 MiB 后读 32 KiB | 9 / 15 | 393,240 / 32,972 | 39.0 / 2.4 | 32,768 |
| RAR4 / RAR5 普通后段成员完整读 9 MiB | 33 / 40 | 1,952,664 / 1,676,651 | 98.1 / 46.2 | 131,072 / 966,447 |
| RAR5 solid 建索引 | 12 | 164 | — | — |
| RAR5 solid 后段成员完整读 9 MiB | 62 | 3,258,248 | 228.2 | 966,454 |
| RAR5 solid 后段成员区间读 32 KiB | 50 | 2,490,532 | 243.9 | 32,768 |

7z 大归档 25,307,051 字节。72 MiB 的成员超过 64 MiB 收集上限，整文件 API 拒绝，局部读取仅消耗归档的约 1.3%。完整成员 SHA-256 为 `feb9a8799513bfbf2274bd5dfdb682617881b1fc6e75858c6183663bb313cd93`。普通和 solid 7z 后段成员完整哈希为 `870683990e5417c1480e4b7924ce6a47ee96c8ecb3e2ebe0a215785b35303f60`。RAR4/RAR5 后段成员完整哈希均为 `26fcb3f585d8570678ae8580796450e3c4d46923d45f82d311c534c4f4ac7529`，STORED 区间为 `c25b5a15c80f26c4bc492179999f5d74ffb8457cd5b0ad33a4e56a104730f30d`。

7z 共通过 46 个矩阵用例，涵盖普通和 solid 中后成员、慢消费后取消再打开、超限字典、加密头和 CRC 损坏。RAR 共记录 48 个组合，涵盖普通和 solid 的中后成员、提前取消及再次打开。取消用例统计含重开验证的累计范围，脚本另行断言取消后到重开前的输入读计数保持稳定。添加 513 MiB 前置成员后，7z 独立块和普通 RAR5 仍在两种来源返回正确的 32 KiB 区间，累计分别读取 524,649 / 393,338 字节。将同一组成员设为 solid 时，两种格式均在解码前报告 512 MiB 工作量超限。7z 独立探针 WASM 线性内存为 8 MiB，索引分配峰值约 192 KB，解码分配峰值约 4.38 MB。RAR 生产探针的页面 JS 堆采样增加最高约 16 MB（solid 后段全读），含 GC 前分配。浏览器的页面堆采样无法衡量 Worker 内存或网络缓冲。

### 大型固实 7z 分页回归

`libarchive-7z-run.mjs --vfs` 另加两项 `reset-solid.7z`（共 48 项）。在 513 MiB 前置成员后，从同一固实块中的第二个成员跨重置点读取、顺读、回读、重复读取并验证 EOF 截断，覆盖取消后重试。Blob / HTTP `206` 均请求 429 次、读取 2,375,012 字节，五次返回共 2,097,175 字节，与原文件区间拼接结果的 SHA-256 一致。没有可用重置点的 `budget-solid.7z` 仍按预算拒绝。

KiriKiri 本地实包对照：原来读取 `data.xp3` 偏移 2,311,585,792 的 524,288 字节时超出解码预算。修复后对照解压文件逐页验证，到首次游戏提示框的 507 次读取均匹配。此测试含逐页校验，压缩包约 418 秒，直接提供 XP3 字节约 12 秒。压缩包累计切片 8,079,089,218 字节（含重复区间），不代表常驻内存。此结果仅覆盖启动，不代表整个游戏。

### 支持范围与资源上限

| 变体 | 本地 Blob | 跨源 HTTP `206` |
| --- | --- | --- |
| ZIP / Zip64、STORED、DEFLATE、AES-256 | 通过 | 通过 |
| 7z LZMA2，普通及 solid | 通过 | 通过 |
| RAR4 普通，STORED 和压缩成员 | 通过 | 通过 |
| RAR5 普通及 solid，STORED 和压缩成员 | 通过 | 通过 |
| RAR4 solid、加密 RAR、加密 7z、分卷归档 | 拒绝 | 拒绝 |
| WebDAV 归档 | — | 待 3.2a |

7z 通过范围选取压缩块。压缩或 libarchive 未公开直接映射的成员按解码顺序读取。读取 solid 后段成员时可能读取整段压缩输入，输出只保留目标范围。7z、RAR 的异常路径包括格式不支持、超限和损坏。部分读取不覆盖完整成员的校验，完整成员读取校验解码器提供的 CRC。

生产 7z 解码器的 WASM / 胶水 JS 为 182,864 / 19,999 字节。RAR 为 174,335 / 21,397 字节。两者共用 Worker 并按格式加载胶水和 WASM。默认索引输入和路径预算 8 MiB，条目 32,768，输入块 64 KiB，解码任务累计输入与解压工作量分别最多 512 MiB。7z 按目标压缩块内的解码前缀计费。RAR5 的 solid 档案按 libarchive 选择目标时会处理的前置块计费。普通 RAR5 和 7z 的独立块可跳过之前的成员。最多两个 libarchive Worker 和八个等待任务，单条 Worker 命令 30 秒。7z / RAR WASM 初始线性内存 8 / 16 MiB，每个 Worker 上限 128 MiB。7z LZMA/LZMA2 字典上限 64 MiB，RAR5 字典上限 32 MiB。成员流每次拉取一块，单块上限 1 MiB，整成员收集上限 64 MiB。ZIP 预算见上节。

仅对解压后超过 512 MiB 的单流、无额外过滤器的 LZMA2 压缩块，`readRange` 局部读取按需索引包头（最多 262,144 项）。复制包可直接映射；压缩包从最近的字典重置点或可复用的解码位置开始，按实际依赖段计费。单批最多 64 个包、512 KiB 输入、2 MiB 解码输出。每个读取器只保留一个块的索引、最多 64 MiB 解码缓存和一个空闲不超过 750 ms 的解码器。关闭时释放。完整成员仍经 libarchive 处理，不绕过 CRC 与工作量限制。

生产构建命令、固定源码校验值与许可证见 [7z vendor](../../../packages/vfs/vendor/libarchive-7z/README.md)、[RAR vendor](../../../packages/vfs/vendor/libarchive/README.md) 和 [第三方通知](../../../THIRD_PARTY_NOTICES.md)。

## 2. VFS 接口与格式实现

- [x] 2.1 在 `packages/vfs/src/archives/` 共用 `ByteSource`。适配 Blob 切片和可寻址 `GameSource`，将大小、真实范围能力及可用版本验证信息贯穿打开和读取流程。覆盖请求取消、返回长度异常、远端拒绝范围和打开期间源版本变化。
- [x] 2.2 扩展 `ArchiveReader` 的成员流、解压后范围、资源关闭接口和 `ArchiveGameSource` 的适配。将旧整成员调用接到有字节上限的路径。验证 STORED 直接读、压缩成员顺序跳过前缀、完整读取校验和取消释放。由 `packages/vfs/src/archives/index.ts` 登记 `.zip`、`.7z`、`.rar` 及签名检测。
- [x] 2.3 接入通过第 1 节验证的 ZIP、7z、RAR 解码路径，每个格式的 Worker、WASM 与库资源仅在使用时加载。拒绝越界绝对路径、父目录跳转、链接和规范化后冲突。分别验证加密 ZIP 正确/缺少/错误密码、损坏数据、字典大小和索引超限、慢速消费、取消和重开。记录支持矩阵和诊断信息。

## 3. 游戏库与浏览器验收

- [x] 3.1 将 `packages/core/src/library.ts` 的可寻址归档导入、打开和恢复接到 `openGameSourceArchive()`，保留原包路径和现有来源优先顺序。用合成游戏验证引擎宿主按范围读取成员，存档写入本地覆层。回归 XP3、NSA、NS2、SAR、ASAR 及既有 ZIP 打开路径。
- [x] 3.2 在部署候选的真实浏览器里跑 ZIP/Zip64、7z、RAR4、RAR5 的本地 Blob 和跨源 HTTP 范围矩阵。比较输出哈希，并记录建索引、取首块、局部读、整成员读和取消的网络与内存数据。用大于缓冲预算的夹具证明局部访问无需预下载或将全部成员放入缓冲。复测跨源拒绝和 Range 被忽略的错误提示，验证未使用归档时不会请求对应解码器。
- [ ] 3.2a `integrate-webdav-source` 提供可寻址挂载后，在同一候选上用 WebDAV 重跑第 3.2 项的归档矩阵，另行记录实际 206 响应、请求范围、字节校验和失败场景。
- [x] 3.3 写回来源与格式支持矩阵、预算和证据。格式或来源组合尚未验证时保留对应未完成项。按项目发布约定保存构建对应源码及许可通知，运行 `npm run check` 和相关测试，确认经 Pages 静态分发的 Worker/WASM 可加载。全仓构建前在频道广播确认共享产物空闲。

在独立 worktree 运行 `npm run check`，应用与安装页均为零错误、警告和提示。`run-legacy.mjs` 用 Chromium 回归 XP3、NSA、NS2、SAR、ASAR，读出相同 SHA-256。`run-pages.mjs --build` 从 Pages 静态目录加载，打开前无解码器请求，ZIP、7z、RAR4 和 RAR5 的 237 字节范围与原文件一致。模块 Worker 和胶水以 JavaScript 响应，两个 WASM 均返回 `200 application/wasm`。管理器发布清单把解码资源与许可文件标为按需下载。最终 `npm run build:pages -- --phase=site` 正常生成站点和归档许可证，不含测试路由。WebDAV 的 3.2a 保持开放，等待 `integrate-webdav-source` 的可寻址挂载。
