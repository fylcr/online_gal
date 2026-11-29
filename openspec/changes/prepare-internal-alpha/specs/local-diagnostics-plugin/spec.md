# Spec Delta

## Purpose

让玩家在浏览器内查看和主动导出管理器、插件内核及引擎的故障诊断信息，在不泄露游戏和账户数据的前提下提供足够的发布与运行上下文。

## ADDED Requirements

### Requirement: Local structured diagnostics across components

官方日志插件 MUST 汇集管理器、插件内核、ONS 和 KRKRSDL3 会话的受控诊断事件。事件 MUST 可按来源、级别和时间查看，包含安全的版本与错误码。MUST 拒绝非预期发送方、过期会话和不合规字段；MUST NOT 采集原始控制台文本、请求地址、游戏路径、用户文件内容、凭据或存档。

#### Scenario: A shipped engine fails to start

- **WHEN** 玩家打开诊断面板查看一次 ONS 或 KRKRSDL3 启动失败
- **THEN** 可定位失败阶段、稳定错误码和对应的安全构建版本，不显示目录名、下载地址或内部请求信息
- **AND** 非活动的引擎会话与不匹配的发送方不能写入该会话的诊断

#### Scenario: Kernel or manager emits an early error

- **WHEN** 管理器或内核在日志插件加载前发生可诊断错误
- **THEN** 在本次会话的有限缓冲范围内，之后打开插件仍可查看该脱敏事件

### Requirement: Retention and export stay under user control

诊断 MUST 默认只在浏览器当前会话内限量保留，旧事件在超限时淘汰。MUST 支持查看、清空和用户主动下载脱敏日志。MUST NOT 自动上传、落盘保留跨会话副本或复用现有网络接口上传。

#### Scenario: Inspect and export diagnostics

- **WHEN** 有限留存区溢出，随后玩家主动导出并清空日志
- **THEN** 下载内容只含尚保留的合规字段和安全的构建身份，超限的旧记录不存在
- **AND** 清空后旧事件不会从尚存的各组件缓冲区重新出现；新会话不会恢复旧日志

### Requirement: Diagnostics are independent of first paint and playability

日志插件 MUST 沿用官方插件校验及安装机制，不得延迟首屏或游戏启动。插件未安装、离线不可用、被禁用或卸载时，原有界面与错误提示 MUST 继续工作；MUST NOT 自动重装用户主动卸载的插件。

#### Scenario: Diagnose without a usable plugin

- **WHEN** 用户禁用或卸载日志插件，或者插件因离线或验签失败不可用
- **THEN** 页面、两个引擎的播放及原有错误提示不依赖日志插件而继续工作
- **AND** 诊断入口给出可理解的不可用状态，不发起违背用户设置的安装
