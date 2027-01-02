## 1. 初版本机验证（已由第 3 节取代）

- [x] 1.1 核对 B294 的说明、独立构建和清单。全量材料存入独立私有仓库；重新克隆后与输入 ZIP 的 6,401 个文件逐字节比对一致，包含校验清单自身。额外的 Git 属性文件关闭换行转换。
- [x] 1.2 引入仅供本机开发服务器使用的校验挂载点，保持发布与默认运行时选择不变。
- [x] 1.3 接入已有 provider、目录分段读取、游戏内存档、暂停恢复与退出清理；提供启停与恢复归档说明。

## 2. 验证与边界

- [x] 2.1 带原包运行 `node --test test/artemis*.test.mjs test/build-packages-release-policy.test.mjs`：477 通过、0 跳过。另从私有归档提交重新生成 ZIP，专用挂载测试通过。
- [x] 2.2 `npm run build:packages`、`npm run check` 和带有研发包环境变量的应用生产构建通过。15 页构建输出没有 B294 资源目录或独立 WASM。
- [x] 2.3 Edge 本机开发服务器使用合成目录，逐个经游戏库导入并启动：PF8 主包、同内容的 artemis.data、散装脚本三者均进入 running，读取分别为 6 次 212 字节、6 次 212 字节、2 次 73 字节。暂停/恢复开关、存档桥写入与回读、退出移除 iframe 均符合预期。未使用真实游戏。
- [x] 2.4 核验并清理本任务的解包副本（`.ref/artemis-b294`、`.test/artemis-b294-archive`）、回拉副本、校验日志与归档工作树的本地 dist；远端保留所有文件。原输入 ZIP、分析工具、其他任务的工作树与共享游戏夹具保留。独立集成工作树及其构建缓存、合成测试脚本和日志在提交推送核验后整体移除。
- [ ] 2.5 真实游戏由用户执行一次预热后再测两次，核对输入、音频、剧情及存读档；完成前不判定为可玩，Alpha 发布不代表真实游戏验收通过。

## 3. 唯一源码与 v0.0.7alpha

- [x] 3.1 按提供者授权公开 B294 独立源码；移除其他 Artemis 构建、SDK、legacy 配置、CI 和复制路径。保留原始私有归档，不将其作为发布依赖。
- [x] 3.2 用 Emscripten 6.0.9 / CMake 4.4.4 / Ninja 从仓库源码重建，5 个运行文件和 14 个许可与锁匹配；WASM 9,614,211 字节。Alpha 六套引擎构建、类型检查、17 项针对性测试及源码门禁通过。
- [x] 3.3 从 `e59fafe` 发布 `engine-artemis-b294-r1`，下载解包与本机源码构建逐文件一致。管理器预检 [52340482285](https://github.com/fylcr/online_gal/actions/runs/52340482285) 与预发布 [52340673702](https://github.com/fylcr/online_gal/actions/runs/52340673702) 通过。回读 `manager-v0.0.7-alpha-r1` 的两包和两份元数据，匹配 GitHub SHA-256 与源码提交，更新锁；原五套引擎、诊断插件内容未变。
- [x] 3.3a 本机便携测试 305 项、来源检查回归 87 项、频道和签名回归 17 项通过。锁定 Pages 构建（本机无签名）通过频道检查，管理器 `0.1.0+085c1d4a3a29` 共 868 个文件；B294 19 项全部延迟加载，逐项与源码构建字节相同，无旧 Artemis 文件。
- [x] 3.3b 发布前检查发现，r1/r2 虽含引擎文件，但 Alpha 的游戏库未注册 B294。修复注册并加入覆盖全部六个 provider 及 `artemis.data` 的回归测试，CI 预检改用完整包构建以包含 ONS 宿主。两版候选均未部署为主站。
- [x] 3.3c 从 `228d163` 通过[预检](https://github.com/fylcr/online_gal/actions/runs/52342907507)及[发行校验](https://github.com/fylcr/online_gal/actions/runs/52343088716)。回读 `manager-v0.0.7-alpha-r3` 的两包及两份元数据，核对四项 GitHub 摘要，六套引擎和诊断包与 r1 一致。锁定管理器 `0.1.0+d354bb98be38`，站点版本 `v0.0.7alpha`。
- [x] 3.3d 本机 307 项便携测试和 17 项频道及签名回归通过。无签名 Pages 构建从 GitHub 获取 r3，19 项 B294 文件与本机源码重建一致。Edge 分别从 Alpha 构建与回读的管理器导入合成目录，识别为 Artemis B294，进入 running（640×360、2 次读取共 73 字节），退出后 iframe 移除，无页面错误。
- [x] 3.4 [PR #2](https://github.com/fylcr/online_gal/pull/2) 合入 `main`，标签 `v0.0.7alpha` 和[生产部署](https://52f102da.online-gal.pages.dev/) 均指向 `e7ed695`。GitHub 构建、频道检查和 Pages 通过。主站与部署地址均显示 `v0.0.7alpha`，管理器及诊断插件在两个地址均验签通过。主站的 19 项 B294 文件全部匹配锁定摘要。
- [x] 3.4a Edge 在[主站](https://onlinegal.de5.net/)通过游戏库导入合成目录，识别为 Artemis B294。Service Worker 返回 5 个运行文件，进入 running（640×360、2 次读取共 73 字节）；游戏库刷新与离线刷新均通过，无页面错误。不替代 2.5 的真实游戏验收。
- [x] 3.5 清理本次 `.test/release-b294-007/` 隔离工作树，包括 `.test/007/` 下的下载、合成测试脚本与日志、`.ref/cf/` 参考副本、依赖及构建缓存。保留用户原包、共享游戏夹具、其他工作树及本地未提交工作。

## 4. 同步提供者源码，统一名称

- [x] 4.1 固定 `fylcr/artemis@01fd433470d3e9afed0b54c85ef6088661451e58`。对照 GitHub 子树逐文件核验 `source.tar` 的 129 项和 9 份依赖；仅纳入独立目标，120 项源码、依赖脚本与声明字节一致，另保留独立构建的 CMake 入口与说明。未导入原版加载器、ABI 工具、私有分析资料或预编译文件。
- [x] 4.2 同一套 Emscripten 6.0.9 工具链离线重建；19 项与来源发行清单的长度和 SHA-256 一致。`artemis.wasm` 9,931,834 字节，SHA-256 `5aa169f1a5d56df48cfc4913d681728b57addf5c821d0032cbd280b4e629a95e`。
- [x] 4.3 游戏库、探测、宿主、文档及新存档统一为 `artemis`。旧存档回读、覆盖与删除纳入回归。包构建、项目检查和 114 项定向测试通过。上述验证不替代 2.5。
- [x] 4.4 源码提交 `d8fde9e` 的[分支预检](https://github.com/fylcr/online_gal/actions/runs/53277209843)和[管理器构建](https://github.com/fylcr/online_gal/actions/runs/53277351053)通过。回读 `manager-v0.0.8-alpha-r4` 两包和两份元数据，核验 GitHub 摘要、清单与源码提交。管理器 `0.1.0+5bcdac0c1ef2` 中 `engine-artemis-r1` 的 19 项均为延迟加载，与本机重建逐字节一致；沿用其他五套引擎和诊断插件。
- [x] 4.5 锁定管理器的本机 Pages 构建（无签名）与频道断言通过，便携测试 307 项全部通过。Edge 加载 GitHub 管理器并从游戏库导入合成目录，识别为 `artemis`，进入 running，读取 2 次共 73 字节。画布按窗口从 1280×720 调整至 1024×768、640×360，无页面异常。这不是生产部署或真实游戏验收。
- [x] 4.6 [PR #4](https://github.com/fylcr/online_gal/pull/4) 合并至 `main`（`57e11101e70292c36897aa69d769bc22836bc68e`），[包构建](https://github.com/fylcr/online_gal/actions/runs/53278536637)和[频道检查](https://github.com/fylcr/online_gal/actions/runs/53278536618)通过。Cloudflare Pages 生产部署 `0109721d-a8de-42e4-9429-e52e9b3505b9` 与[主站部署标记](https://onlinegal.de5.net/.well-known/online-gal-deployment.json)一致。保留 `v0.0.8alpha`，管理器更新至 `0.1.0+5bcdac0c1ef2`。从正式域名回读 19 项 artemis 文件，共 10,435,996 字节，长度和 SHA-256 逐项与锁一致。
- [x] 4.7 Edge 全新会话通过主站 Service Worker 核验两路 DoH、管理器和诊断插件签名及摘要。游戏库导入合成目录识别为 `artemis`，5 个运行文件由 Service Worker 返回，进入 running（1280×720，2 次读取共 73 字节），无页面异常。未测试真实游戏。
- [x] 4.8 已移除 `.test/artemis-source-sync/` 的下载、解包、重建对照、合成夹具、脚本、日志与隔离工作树。生产核验仅使用 `.test/artemis-main-verify/`，本记录推送后移除该工作树及其中 `.test/prod/` 的两份核验脚本和合成夹具。保留共享游戏夹具、本地未提交工作及其他工作树。
