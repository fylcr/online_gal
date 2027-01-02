# Artemis C++ 第三方依赖与许可清单 (D / 依赖许可 owner)

本文件记录 `targets/selectoblige-trial-2024/artemis-cpp`（下称 `P`）的第三方源码来源、锁版哈希、许可核证、构建接入方式、运行/集成边界与已知风险。代码接入见 `P/cmake/Dependencies.cmake`。

## 1. 获取与锁定方式

- 唯一获取脚本：`P/tools/dependencies.mjs`（Node 22+ 内置模块，只列 HTTPS 源，SHA-256 硬编码锁定，离线模式 `--offline` 只读缓存并逐文件校验，禁止重定向到非 HTTPS，解包到**全新**目录，不写入源码树）。历史记录中的旧解包脚本已从当前源码移除。
- 离线解包命令（将目标改为不存在的目录；正常构建会自动执行）：

  ```sh
  node targets/selectoblige-trial-2024/artemis-cpp/tools/dependencies.mjs \
    --offline --cache .cache/pi/cpp-r72/download --dest .cache/pi/cpp-r72/unpacked
  ```

  预期生成 `lua-5.1.5/`、`zlib-1.3.1/`、`libogg-1.3.5/`、`libtheora-1.1.1/`、`freetype-VER-2-14-3/`、`jpeg-9f/`、`stb/`（非 Windows 请提供 bsdtar）。缓存中任一文件缺失或与锁定值不符即停止；历史 B9 构建记录对应旧脚本，不能证明现行命令已通过。
- 源码树与缓存目录均**不纳入** git/安装产物；CMake 只读取 `ARTEMIS_DEPS`，所有生成文件与许可证副本写入构建目录。

### 锁定哈希（SHA-256）

| 依赖 | 版本 | 下载 URL | 锁定/实测 SHA-256 |
|---|---|---|---|
| IJG | 9f | `https://www.ijg.org/files/jpegsrc.v9f.tar.gz` | `04705c110cb2469caa79fb71fba3d7bf834914706e9641a4589485c1f832565b` |
| Lua | 5.1.5 | `https://www.lua.org/ftp/lua-5.1.5.tar.gz` | `2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333` |
| zlib | 1.3.1 | `https://zlib.net/fossils/zlib-1.3.1.tar.gz` | `9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23` |
| libogg | 1.3.5 | `https://downloads.xiph.org/releases/ogg/libogg-1.3.5.tar.xz` | `c4d91be36fc8e54deae7575241e03f4211eb102afb3fc0775fbbc1b740016705` |
| libtheora | 1.1.1 | `https://downloads.xiph.org/releases/theora/libtheora-1.1.1.tar.xz` | `f36da409947aa2b3dcc6af0a8c2e3144bc19db2ed547d64e9171c59c66561c61` |
| stb `stb_image.h` | commit `21866938dc8288aec83f31bb02e655a0d3847cd7` | `https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_image.h` | `dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020` |
| FreeType | 2.14.3 | `https://github.com/freetype/freetype/archive/VER-2-14-3.zip` | `3f624983444f9e9149707853a792dc5a897f3afc9f23a9b8669c03ac564779d1` |
| stb `stb_vorbis.c` | 同上 commit | 同前缀 `/stb_vorbis.c` | `97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764` |
| stb `LICENSE` | 同上 commit | 同前缀 `/LICENSE` | `eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7` |

（stb 无正式版本号，以 commit `21866938dc8288aec83f31bb02e655a0d3847cd7` 锁定；`deps/stb/LICENSE` 哈希与锁定值一致。）

## 2. 许可核证（逐文件读取解包源码）

| 依赖 | 许可文件 | 核证结论 | 义务/注意 |
|---|---|---|---|
| IJG 9f | `jpeg-9f/README` | Copyright (C) 1991-2024, Thomas G. Lane, Guido Vollbeding. | this software is based in part on the work of the Independent JPEG Group. 保留原声明，不以作者名义宣传。 |
| Lua 5.1.5 | `lua-5.1.5/COPYRIGHT` | MIT（"Copyright (C) 1994-2012 Lua.org, PUC-Rio"） | 保留版权声明与许可全文；可闭源/商用。 |
| zlib 1.3.1 | `zlib-1.3.1/LICENSE` | zlib License（版权声明 + 3 条限制：不得歪曲来源、修改版须标明、不得移除声明） | 保留声明；修改 zlib 源码须标注为修改版（本项目**不修改** zlib 源码）。 |
| libogg 1.3.5 | `libogg-1.3.5/COPYING` | BSD-3-Clause（Xiph.org Foundation） | 源码/二进制再分发保留版权声明与免责声明；不得用 Xiph 名义背书。 |
| libtheora 1.1.1 | `libtheora-1.1.1/COPYING` | BSD-3-Clause（Xiph.org Foundation） | 同上；另见 `LICENSE`。 |
| libtheora 1.1.1 | `libtheora-1.1.1/LICENSE` | 指向 `COPYING`，并含 On2 Technologies 对 VP3/Theora 专利的互不主张声明（non-assertion statement） | 作为附加声明随许可一并保留，不改变 BSD-3-Clause 授权。 |
| FreeType | `freetype-VER-2-14-3/docs/FTL.TXT` | FreeType Project License（选择 FTL 而非 GPL） | Portions of this software are copyright © 2026 The FreeType Project (www.freetype.org). All rights reserved. |
| stb | `stb/LICENSE` | 双许可：Public Domain（Unlicense 式）或 MIT 任选其一 | 本项目按 MIT/公有领域接收；保留 `LICENSE` 副本。 |

未发现 GPL/LGPL/AGPL 或其他 copyleft 依赖；全部为宽松许可（IJG / FTL / MIT / zlib / BSD-3-Clause / Public Domain），可静态链接进 wasm 产物，但**必须**随二进制分发版权声明与许可（CMake 已复制到构建输出，打包阶段须继续带入最终分发物）。

### 构建输出的许可与声明副本

`cmake/Dependencies.cmake` 在配置时用 `configure_file(COPYONLY)`、并在 `ALL` 目标 `artemis_third_party_licenses` 中再次 `copy_if_different`，写入 `${CMAKE_BINARY_DIR}/licenses/`：

- `lua-5.1.5-COPYRIGHT.txt` ← `lua-5.1.5/COPYRIGHT`
- `zlib-1.3.1-LICENSE.txt` ← `zlib-1.3.1/LICENSE`
- `libogg-1.3.5-COPYING.txt` ← `libogg-1.3.5/COPYING`
- `libtheora-1.1.1-COPYING.txt` ← `libtheora-1.1.1/COPYING`
- `libtheora-1.1.1-LICENSE.txt` ← `libtheora-1.1.1/LICENSE`
- `IJG-README.txt` ← `jpeg-9f/README`
- `FreeType-FTL.txt` ← `freetype-VER-2-14-3/docs/FTL.TXT`
- `stb-LICENSE.txt` ← `stb/LICENSE`
- `THIRD_PARTY.md` ← `P/THIRD_PARTY.md`（本文件）

此外，顶层 `CMakeLists.txt` 从本次使用的 Emscripten SDK 复制 `emscripten.txt`、`musl.txt`、`libcxx.txt`、`libcxxabi.txt` 和 `compiler-rt.txt`。分别保留 Emscripten 运行时、musl 及 LLVM 系统库的许可和例外条款；工具版本见输出的 `dist/manifest.json`。WABT 仅用于离线后链接，不将工具打进运行时。

### SDK 分配器

`P/cmake/Allocator.cmake` 校验 Emscripten 6.0.9 自带的 `system/lib/dlmalloc.c` 和 `system/lib/libc/sbrk.c` 的 SHA-256。前者为 Doug Lea 的 dlmalloc 2.8.6（公有领域）及 Emscripten 适配，后者及 SDK 适配沿用 Emscripten 许可（MIT 或 Illinois/NCSA，见随包 `emscripten.txt`，`sbrk.c` Copyright 2019 The Emscripten Authors）。不下载或改写 SDK。只在构建目录的副本将 `UNSIGNED_MORECORE` 改为 0，恢复单次扩堆限制；`sbrk.c` 原样编译。两个目标均以这组对象代替默认分配器库，不另设堆。

## 3. CMake 集成（`P/cmake/Dependencies.cmake`）

约定：`P/CMakeLists.txt` 在 `project(... LANGUAGES C CXX)` 之后 `include(cmake/Dependencies.cmake)`，业务目标只需：

```cmake
target_link_libraries(artemis PRIVATE engine_deps)
```

- 输入变量：`ARTEMIS_DEPS`（绝对目录，指向 `.cache/pi/cpp-r72/deps`）。缺失/非绝对/缺文件时 `FATAL_ERROR` 并提示重跑 `tools/dependencies.mjs`。
- 输出目标：
  - `engine_deps`（INTERFACE）：传递所有头文件目录与静态库（含 stb include）。
  - `artemis_lua` / `artemis_zlib` / `artemis_ogg` / `artemis_theora`（STATIC），以及别名 `artemis::lua` 等。
- 生成文件（仅构建目录）：
  - `${CMAKE_BINARY_DIR}/generated/artemis_deps/include/ogg/config_types.h`，由 `libogg-1.3.5/include/ogg/config_types.h.in` 生成（`INCLUDE_*` 均为 1；`SIZE16=int16_t`, `USIZE16=uint16_t`, `SIZE32=int32_t`, `USIZE32=uint32_t`, `SIZE64=int64_t`, `USIZE64=uint64_t`）。
- 链接关系：`engine_deps → artemis_jpeg, freetype, artemis_lua, artemis_zlib, artemis_ogg, artemis_theora`；`artemis_theora → PUBLIC artemis_ogg`。
- 头文件目录传递：Lua `lua-5.1.5/src`；zlib 根目录；Ogg `generated/.../include` + `libogg-1.3.5/include`；Theora `libtheora-1.1.1/include`；stb `deps/stb`。
- 所有库均静态编译（`STATIC`），无 `install()`、无下载、不写入 `ARTEMIS_DEPS`。

### 各库编译单元

- **Lua 5.1.5**（29 个 C 文件，纯 C）：`lapi lauxlib lbaselib lcode ldblib ldebug ldo ldump lfunc lgc linit liolib llex lmathlib lmem loadlib lobject lopcodes loslib lparser lstate lstring lstrlib ltable ltablib ltm lundump lvm lzio`。**排除** `lua.c`、`luac.c`、`print.c`（独立解释器/编译器/字节码打印工具）。
- **zlib 1.3.1**（15 个 C 文件）：`adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast inflate inftrees trees uncompr zutil`。`PUBLIC Z_HAVE_UNISTD_H=1`。
- **libogg 1.3.5**（2 个 C 文件）：`src/bitwise.c`、`src/framing.c`。`config_types.h` 为生成头。
- **libtheora 1.1.1 解码器**（13 个纯 C 文件，可移植实现，无 x86 汇编、无编码器、无 Cairo）：
  `apiwrapper.c bitpack.c decapiwrapper.c decinfo.c decode.c dequant.c fragment.c huffdec.c idct.c info.c internal.c quant.c state.c`。
  **不编译**编码器（`analyze fdct encfrag encapiwrapper encinfo encode enquant huffenc mathops mcenc rate tokenize`）、x86/x86_vc 汇编源码、`cpu.c`、`encoder_disabled.c`。未定义 `HAVE_CONFIG_H` / `HAVE_CAIRO` / `OC_X86_ASM`，因此不要求生成 theora `config.h`。版本宏（`TH_VERSION_MAJOR/MINOR/SUB = 3/2/1`）来自 `lib/internal.h`。
- **IJG 9f**：不改上游文件，复制 `jconfig.txt` 为构建目录 `jconfig.h`，编译内存编解码所需 C 文件，不构建命令行程序。编码使用自有分块内存目标，不改变 PNG 截图格式。静态图及 MJA 使用内存源；按原件使用 IFAST 并关闭 fancy upsampling。未声明原件次版本相同。
- **FreeType**：上游 CMake 静态库，关闭外部 zlib、bzip2、PNG、HarfBuzz、Brotli。只从引擎虚拟资源读取字体字节，使用内存字体和自动驱动选择；保留内部流支持以重新打开资源分叉内的 sfnt/POST，不查找系统字体。正文按 `FT_LOAD_NO_HINTING` 加载。
- **FreeType 修改说明**：本软件部分基于 FreeType 团队的工作。构建时 `cmake/FontRaster.cmake` 在构建目录生成修改版 `src/smooth/ftgrays.c`，选用逐行积分，以 `src/scene/font_raster.h` 实现三次曲线的弦长判据、逐级中点截断和带符号面积的覆盖率换算，细分栈耗尽时报轮廓错误。原版权头、FTL、下载包、解压源码和其它驱动不变。
- **stb**：仅提供 include 目录，不在此处编译任何实现。`P/src/host/image.cpp` 定义 `STB_IMAGE_IMPLEMENTATION`，`P/src/media/vorbis_decoder.cpp` 单独包含 `stb_vorbis.c`。

## 4. 运行路径与打包

- 构建期：`ARTEMIS_DEPS` 指向本地解包目录（如 `D:/artemis/.cache/pi/cpp-r72/deps`），只被 CMake 读取；产物为静态库/目标文件，不依赖解包目录。
- 运行期：wasm/JS 产物**不读取** `.cache`、`ARTEMIS_DEPS` 或外部源码路径；上游仅依赖 Emscripten 运行时与引擎自带的资源/存档路径。
- 许可分发：`tools/build.mjs` 从构建目录收集上述 12 个文件到 `dist/licenses/`，缺失时停止打包。即使只交付一种宿主也要保留通知。游戏、原引擎、原 loader 和媒体资源不在分发清单内。

## 5. Emscripten 6.0.9 / 工具链支持与局限

- 目标工具链：`emcmake`（Emscripten 6.0.9）、CMake 4.4.4、C11、C++17。
- **libc**：Emscripten 提供 `<unistd.h>`、`<sys/types.h>`、`<stdint.h>`、`<inttypes.h>`、`<setjmp.h>`。zlib 的 `gz*` 通过 `Z_HAVE_UNISTD_H=1` 使用 `lseek/off_t`，在 Emscripten libc 下声明可用（wasm 虚拟文件系统支持 `lseek`；`fopen/open` 类文件路径在浏览器中受 MEMFS/NODEFS 限制）。Ogg `config_types.h` 使用标准 `int16_t/.../uint64_t`。
- **libc++**：第三方 C 头文件均带 `__cplusplus` 保护（Ogg/Theora/zlib/stb 已核对），可被 C++17 直接包含。**例外：Lua 5.1.5 的 `lua.h/lauxlib.h/lualib.h` 没有 `extern "C"` 保护**，C++ 源文件包含时必须自行包裹 `extern "C" { ... }`，否则链接找不到 C 符号（见风险 R1）。
- **OpenAL / GLFW**：两种目标都从顶层 `player()` 链接 Emscripten 的 `-lopenal`、`-sUSE_GLFW=3`，供 `src/media/media.cpp`、`src/host/runtime.cpp` 使用。独立宿主分发对应的 Emscripten JS 实现；原 loader 目标按契约绑定宿主函数，不分发桌面 OpenAL 或 GLFW 二进制。
- **wasm 局限**：
  - 仅静态库，无 `dlopen`/共享库；Lua 未启用 `LUA_USE_DLOPEN`、`LUA_USE_READLINE`、`LUA_USE_POSIX`（不引入 `popen/dlopen/readline`）。
  - wasm32 下 `lua_Integer`（`ptrdiff_t`）为 32 位，`lua_Number` 默认 `double`；如需 64 位整数需改 `luaconf.h`（本项目不改第三方源码）。
  - 不启用 Lua `LUA_USE_ULONGJMP`，使用标准 `setjmp/longjmp`（Emscripten 支持，但异常/优化交互见风险 R6）。
  - Theora 纯 C 路径使用浮点/定点混合，无 SIMD 汇编；不启用 Cairo 调试输出。
  - 本模块不要求 pthreads/SharedArrayBuffer，也不引入线程库；若引擎后续启用线程，需单独配置 Emscripten 线程选项。

## 6. 集成风险与修复建议

- **R1 Lua 头文件无 C++ 保护（高）**：`lua.h/lauxlib.h/lualib.h` 不被 `extern "C"` 包裹。修复：所有包含 Lua 头的 C++ 文件外部包 `extern "C" { #include ... }`（或在引擎内加 C++ 包装头）；不要给 Lua 头打补丁。
- **R2 zlib `Z_HAVE_UNISTD_H` 必须一致（高）**：`z_off_t` 在该宏下为 `off_t`，否则为 `long`，会影响 `gzseek/gztell/gzoffset` 原型 ABI。`Dependencies.cmake` 已将 `Z_HAVE_UNISTD_H=1` 设为 `artemis_zlib` 的 **PUBLIC** 编译定义，随 `engine_deps` 传递给调用方；禁止在调用方单独 `#undef` 或重复以不同宏编译 zlib 代码。若未来不用 `gz*` 文件，可改为裁剪源列表而不能只改宏。
- **R3 stb 实现必须单一定义（高）**：`stb_image.h` 的 IMPLEMENTATION 只在 `src/host/image.cpp`；`stb_vorbis.c` 只在 A 的媒体 C++ 中包含一次。重复定义/漏定义会导致重复符号或未定义符号；不要把 `stb_vorbis.c` 再加进任何 CMake 源列表。
- **R4 Ogg 生成头路径（中）**：`ogg/os_types.h` 包含 `<ogg/config_types.h>`，必须让生成目录 (`${CMAKE_BINARY_DIR}/generated/artemis_deps/include`) 出现在 include 路径；`engine_deps`/`artemis_ogg` 的 PUBLIC include 已设置。不要在 `ARTEMIS_DEPS` 源码树里放置生成文件（脚本目录只读/可重建）。
- **R5 Theora 编码器未构建（中）**：本模块只提供解码器；若引擎调用 `th_encode_*` / `theora_encode_*` 会缺符号。修复：仅使用 `theoradec.h`/`theora.h` 解码 API；确需编码时另行评估（需增加编码器纯 C 源或 `encoder_disabled.c` 桩并重审许可/体积）。
- **R6 Lua `setjmp/longjmp` 与优化（中）**：Lua 5.1.5 用 `longjmp` 处理错误，Emscripten 下可工作但不应在受 C++ 异常/析构保护的栈帧间穿越；建议 Lua 调用边界集中在 C++ 包装层，避免把需要 RAII 的对象留在 Lua 调用栈上，且不要混用 C++ 异常向外抛出。
- **R7 旧源码告警（低）**：Theora 1.1.1（2009）与现代 Clang 可能产生未使用变量/对齐告警。`Dependencies.cmake` 未开启 `-Werror`；若顶层开启全局 `-Werror`，应为第三方目标排除（不要修改第三方源码）。
- **R8 许可分发遗漏（中）**：如果绕过 `tools/build.mjs` 直接分发 CMake 输出，须另行携带 `licenses/` 目录，特别注意 zlib 的声明与 Theora 的 On2 附加声明。
- **R9 `ARTEMIS_DEPS` 缺失/相对路径（低）**：已由 `Dependencies.cmake` 的 `FATAL_ERROR` 拦截；CI 需先运行 `node tools/dependencies.mjs --offline --cache ... --dest <新目录>`（`--dest` 必须不存在，脚本拒绝覆写已有目录）。
- **R10 证据边界**：静态库的编译单元不等于最终保留的所有符号。以具体整件 `dist/manifest.json`、`dist/abi.json` 和构建日志核对链接和打包身份。库行为及实际分发范围仍需整机验证与独立复核。
