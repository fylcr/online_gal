## ADDED Requirements

### Requirement: Manual patch configuration per BGI game

游戏库 MUST 允许用户为单个 BGI 游戏选择一个或多个本地原生补丁归档、指定是否使用 GBK、取消或移除。保存 MUST 按游戏 ID 隔离，不能修改原始游戏或存档。

#### Scenario: Save and launch by ID

- **WHEN** 用户确认有效选择，刷新后直接打开该游戏的播放链接
- **THEN** 使用保存的选择和编码启动，无需重新导入游戏或选择补丁

#### Scenario: Cancel, reject or remove

- **WHEN** 用户取消，或选择不可读、损坏或非原生补丁
- **THEN** 保留之前的选择，失败时解释原因，不执行 Windows 程序或声称译文已加载
- **WHEN** 用户确认移除全部补丁
- **THEN** 后续启动恢复无手动补丁的原有行为，不影响其他记录

### Requirement: Read-only native resource overrides

适配器 MUST 仅在用户已保存补丁时合成原生归档视图，保留未冲突资源，不整体读入归档负载，不绕过现有权限和同源握手。

#### Scenario: Partial patch and explicit archive lookup

- **WHEN** 补丁覆盖原归档内部分资源
- **THEN** 按归档名查找也能取得替换数据，未覆盖条目仍从原始 Blob 读取，后选的包优先

#### Scenario: Same archive name

- **WHEN** 同名补丁包只替换 system.arc 中的 ipl._bp
- **THEN** autoload.arc 中独立的 ipl._bp 不变，其他条目仍可读取

#### Scenario: Explicitly apply a patch already in the game folder

- **WHEN** 用户从游戏原目录选择一个已经存在的独立补丁归档，并明确为它启用跨包覆盖
- **THEN** 该补丁也覆盖其他根归档中的同名资源，保留自身路径且不创建重复文件；未勾选的同名归档仍只更新自身

#### Scenario: No manual selection

- **WHEN** 游戏没有手动选择
- **THEN** 沿用原文件和编码，不追加发现扫描、提示或权限请求
