## ADDED Requirements

### Requirement: Unified per-game mod management

平台 MUST 提供引擎无关的 mod 身份、适用范围及按游戏隔离的选择和状态管理。文件型内容与接口型内容 MUST 可独立声明并可在同一 mod 中组合；具体加载和接口操作 MUST 由引擎适配器显式声明能力。

#### Scenario: Different engines support different mod types

- **WHEN** 某游戏的引擎只支持文件型 mod，另一个引擎声明了受限接口型 mod
- **THEN** 平台用同一管理流程呈现各自实际声明的能力，不把某引擎的文件格式或 hook 语义套用到其他引擎

#### Scenario: A mod combines files and hooks

- **WHEN** 用户选择同时提供归档文件与类型化 hook 操作的 mod
- **THEN** 平台分别校验并报告两个组件的兼容性、授权及应用结果，不以其中一项成功宣称整体成功

#### Scenario: One game is changed

- **WHEN** 用户为一个游戏启用、排序、配置或移除 mod
- **THEN** 变更只影响该游戏的记录和后续运行，其他游戏的选择不变

### Requirement: Explicit discovery and activation

补丁发现 MUST 只提供有界的候选、来源证据和兼容性信息；发现、文件名推断或导入 MUST NOT 自动安装、信任、启用或应用 mod。用户确认前 MUST 保留原有手动选择与默认启动行为。

#### Scenario: Duplicate backups and conflicts

- **WHEN** 发现多份重复备份或互相冲突的候选
- **THEN** 平台去重并展示依据、冲突和用户可选优先级，在用户确认前不改变应用顺序

#### Scenario: Candidate needs an unsupported Windows component

- **WHEN** 候选含 Windows EXE/DLL 或其所需运行时不受当前适配器支持
- **THEN** 平台显示已观察到的证据与不支持原因，不执行组件、不宣称已挂载或已生效

#### Scenario: No rule or unreadable optional file

- **WHEN** 引擎没有发现规则或可选候选无法读取
- **THEN** 原有游戏导入和启动继续可用，不要求重新授权、不丢弃用户已保存的手动设置

### Requirement: Declared and constrained engine extension interfaces

接口型 mod MUST 仅调用引擎公开、版本化、类型化并经校验的扩展接口。平台 MUST 呈现操作所需权限和作用范围；接口失败 MUST 隔离并报告。接口型 mod MUST NOT 默认获得任意脚本执行、任意内存写入、进程注入或宿主文件访问能力。

#### Scenario: Hook registered through a supported engine API

- **WHEN** mod 请求当前引擎版本声明支持的 hook，且用户已启用并批准所需权限
- **THEN** 适配器按声明的参数、生命周期及顺序注册 hook，并记录本次注册结果

#### Scenario: Unsupported operation or incompatible API version

- **WHEN** mod 请求未声明的 hook、无效参数或不兼容的接口版本
- **THEN** 适配器拒绝该操作并报告 mod 与具体原因，不调用未知代码且不破坏基础游戏启动

### Requirement: Read-only file application and isolated failure

文件型 mod MUST 经适配器验证后以声明的只读方式应用，不得修改原始游戏文件。依赖、冲突、权限失效或组件错误 MUST 显示对应阶段；单个 mod 失败 MUST NOT 静默报告成功或连带删除其他 mod 及原游戏文件。

#### Scenario: Removing an applied file mod

- **WHEN** 用户禁用或卸载由平台管理的文件型 mod
- **THEN** 后续会话不再应用它，原游戏来源内容保持完整

#### Scenario: One component fails

- **WHEN** 组合 mod 的文件组件成功而接口组件失败
- **THEN** 平台分别展示实际结果，并按适配器声明的原子性规则继续或回滚，不标记整个 mod 为完全应用

#### Scenario: Access authorization expires

- **WHEN** 文件来源权限失效
- **THEN** 复用平台既有的用户触发恢复流程，恢复前不扩大读取权限或丢弃 mod 元数据