# Spec Delta

## Purpose

定义对外交付的 Alpha 构建身份、发布门禁及本轮只开放两个 WASM 引擎的边界，并确保合并前端候选时不会丢失已交付的操作。

## ADDED Requirements

### Requirement: Alpha uses the normal public release chain

本轮公开显示名和最终站点发布标签 MUST 使用 `v0.0.1alpha`。要求 SemVer 的站点构建字段 MUST 使用 `0.0.1-alpha`，并在同一发布清单映射显示名、源码 SHA 和各独立制品版本。管理器 MUST 由正式 GitHub Actions 发布不可变制品，站点 MUST 通过正式 Pages 链路校验、装配和验签。MUST NOT 使用 Beta 版号、引入供 Alpha 专用的登录门槛或关闭现有验收门禁。Beta MUST 待 Alpha 稳定后再独立安排。

#### Scenario: Trace a live Alpha deployment

- **WHEN** 通过验收的 Alpha 切到正式站点
- **THEN** 页面与发布记录均标明 Alpha，且能对应同一源码提交、管理器归档及清单摘要、两个固定的引擎制品和 Pages 部署标识
- **AND** 普通玩家沿用现有访问方式，所有者管理功能的认证规则不变

#### Scenario: A release candidate cannot be verified

- **WHEN** 取包、摘要、验签、许可或本轮要求的真实游戏验收未通过
- **THEN** 不切换到该候选，上一已验收的可用部署不受影响

### Requirement: Exactly two shipped runtimes

Alpha MUST 仅打包和注册 ONScripter Yuri WASM 与 KRKRSDL3 WASM。其他引擎和解释器 MUST NOT 作为可启动项或运行资产发出。已有游戏记录 MUST 保持，已识别但未随包提供的游戏 MUST 显示不可用原因，MUST NOT 尝试下载或启动被排除的引擎。

本轮每个引擎 MUST 从装配后的 Alpha 游戏库启动真实游戏并显示可辨认的标题、菜单或剧情画面。仅引擎初始化或独立引擎测试页出画面不算通过。本轮不要求存读档、重开或后续游玩；测试素材 MUST NOT 随制品发布或上传。

#### Scenario: Inspect the registry and start each shipped runtime

- **WHEN** 从待上线的 Alpha 制品启动浏览器并检查可用引擎、请求和发布文件
- **THEN** 只提供两个约定的 WASM 引擎，KiriKiri 的运行资产可追溯到 KRKRSDL3，不能用旧 Kirikiroid2 Web 顶替
- **AND** 对于其他已识别游戏，库内保留记录但没有有效启动入口，也不发出对其引擎资产的请求

### Requirement: The integrated frontend preserves accepted actions

候选 MUST 在同一个已提交的版本上验证普通页面的固定导航和页脚、搜索与汉堡操作、真实游戏库、本地目录导入以及播放器。MUST 保留游戏库右下角受主题控制的圆形添加按钮、右键删除确认及已存在的游戏记录和存档行为，不得因候选换布局而静默移除已交付操作。

#### Scenario: Use the revised layout in a narrow window

- **WHEN** 玩家访问普通页面、从设置页打开本地搜索，然后在游戏库导入和删除条目
- **THEN** 没有重要控件被固定栏遮住，搜索不外发数据，导入仍可从游戏库右下角打开，删除只在确认后对所选记录和本站存档生效
- **AND** 播放器不显示普通外壳，返回库后外壳与原目录访问继续正常
