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
- [ ] 5.2 锁定已校验的管理器制品，推送主站并核对生产频道、安装脚本和入口。
