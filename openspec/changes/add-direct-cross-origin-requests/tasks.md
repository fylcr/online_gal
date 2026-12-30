# Tasks

## 1. 用户脚本

- [x] 1.1 发布独立的 vfs-fuckcors.user.js，实现限来源、逐对象授权的 GM 直连和严格 Range 校验。用模拟 GM 验证权限边界、签名保留、错误响应及中止行为。

## 2. VFS 字节源

- [x] 2.1 提供 @online-gal/vfs/fuckcors 子入口，实现脚本检测、打开、分段随机读和关闭；用包构建、合成大对象、RangedLazyFile、并发和取消测试核对内容与实际传输量。

## 3. 主站入口与集成

- [x] 3.1 在主站设置中提供安装、检测、连接和指定区间下载，补充使用说明。检查前端类型及静态构建产物，验证安装链接、无脚本提示和模拟脚本下的区间下载；记录尚需用户实装验证的步骤。

## 4. 任意站点及本地启动

- [x] 4.1 修改脚本匹配任意 HTTP(S) 顶层网页，保持逐对象授权，支持 B2 版本校验，更新使用说明和验证。
- [x] 4.2 本地开发站接入存储式 ZIP → XP3 按需启动、停止与诊断；验证请求范围、构建及独立 Edge + ScriptCat 本地直连链路，记录实际启动结果。

## 5. v0.0.8alpha 主站发布

- [x] 5.1 在主线 Alpha 打开 KRKR 按需启动入口，提供无需 Service Worker 的脚本安装路径，更新指南和版本，验证新的管理器发行包。
  - `7b04d26` 通过[预检](https://github.com/fylcr/online_gal/actions/runs/52564944936)和[发行校验](https://github.com/fylcr/online_gal/actions/runs/52565266726)。回读 `manager-v0.0.8-alpha-r1`，两包及两份元数据均匹配 GitHub 摘要。管理器 `0.1.0+d3fd283ba141` 含 VFS 面板、安装脚本及指南；六套引擎清单和诊断插件与 v0.0.7alpha r3 一致。类型检查、脚本与字节源测试、35 项引擎/ZIP/制品等测试和 17 项频道/签名测试通过。
  - 在 Edge 回归时发现 Swup 导航遗留的旧 VFS 面板会截获再次连接，改为换页后通知断开连接的 Astro 岛卸载。修复提交 `2d8180a` 通过[预检](https://github.com/fylcr/online_gal/actions/runs/52566627862)和[发行校验](https://github.com/fylcr/online_gal/actions/runs/52566799195)。候选包 `manager-v0.0.8-alpha-r2`（`0.1.0+e0fa19b6c7d2`）替代 r1；四项制品回读校验通过，引擎与诊断插件未变。
  - 发行前清除指南多余文本。`ab951eb` 通过[预检](https://github.com/fylcr/online_gal/actions/runs/52567975819)和[发行校验](https://github.com/fylcr/online_gal/actions/runs/52568160189)。最终锁定 `manager-v0.0.8-alpha-r3`（`0.1.0+53164448176f`）；两包及元数据回读匹配，管理器相对 r2 仅文档和清单变化。
- [x] 5.2 锁定已校验的管理器制品，推送主站并核对生产频道、安装脚本和入口。
  - [PR #3](https://github.com/fylcr/online_gal/pull/3) 合入 `main`。标签 `v0.0.8alpha` 和 [Pages 生产部署](https://342c6db1.online-gal.pages.dev/)（`342c6db1-6586-4915-976e-2173b759ba0a`）均指向 `1caf9af`。主线及标签的包构建和频道检查均通过。管理器归档 `online-gal.manager-0.1.0_53164448176f.tar.gz` 的 SHA-256 为 `c7219e1e9fec9c4862447e4416dc004d6f5280b4f25f3b016d57db0aacbde8d7`，源码、清单摘要与六套引擎固定在 `packages/plugin-system/alpha-channel.lock.json`。
  - [主站](https://onlinegal.de5.net/)和部署地址均返回 `v0.0.8alpha`，管理器与诊断插件验签通过，根路径 `/vfs-fuckcors.user.js` 与发行脚本一致。核对了 `/settings/vfs/`、KRKR ZIP 启动入口和引擎存储适配器。Edge 159 通过生产 Service Worker 加载 VFS，验证无脚本提示、隔离环境下模拟 GM 的授权、分段下载、EOF、出错、取消和换页重连。未用生产站启动真实游戏，仍由用户验收。
  - 部署切换时 LAX 节点缓存了插件包内 `c655f90d714e429c/vfs-fuckcors.user.js` 的 HTML 回退页，单 URL 清理请求返回 401。按内核已有的 `?sha256=…` 重试路径取回正确字节且通过校验，未放宽完整性检查；根路径安装链接不受影响。
  - 收尾清理范围仅限本次 `.test/vfs-fuckcors/` 的脚本、日志和静态站副本，以及隔离工作树 `.test/release-008/`（含 `.test/008/` 发行包副本、测试、构建和依赖）。保留共享游戏夹具、其他工作树和原工作区未提交改动。

## 6. onlinegal-script

- [x] 6.1 统一脚本与安装入口，收窄运行页面，改用 `@connect *`，更新指南和制品校验，验证任意存储域名和逐对象授权。
- [x] 6.2 直链添加和 VFS 连接失败时保留报错并按脚本状态提示，验证取消、重试和非连接错误。
  - `onlinegal-script` 1.2.0 的新通信标识不与旧版共用。模拟 GM 检查了任意 HTTPS 存储域名、签名保留、匿名区间、禁止网页指定目标、非站点页面和子框架、取消。脚本名和元数据纳入频道 CI 校验。
  - 包构建、前端检查、文档和 Astro 构建通过；直链、频道和签名相关 25 项测试通过。独立 Edge 159 使用本地构建和模拟 GM，验证手机及桌面直链失败、安装和 VFS 入口、重试、取消、非法输入及本地错误；脚本就绪时无重复安装提示，不会自动接管请求。`9fdb0d7` 通过[管理器预检](https://github.com/fylcr/online_gal/actions/runs/52783975551)，未发布主站。
  - 独立 Edge 159 + ScriptCat 1.5.3 实装 `onlinegal-script` 1.2.0，通过本地 VFS 直连未单独声明的 `dl.imoe.uk`。首次请求返回整包 200，由测试保护在响应头阶段中止。重新连接后 `0-0` 和 `0-3` 均为无 CORS 响应头的 206，合计 5 字节，下载文件头为 `50 4b 03 04`。本次未启动游戏，未更改日常浏览器配置。
  - 已清理隔离工作树内 `.test/` 的测试脚本、截图、Edge 配置及扩展副本。保留 `.test/onlinegal-script/` 工作树、依赖及 KRKR 构建副本，供本地开发站试用。
