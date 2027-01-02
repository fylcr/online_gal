## ADDED Requirements

### Requirement: 唯一的 artemis 运行时

项目 MUST 只从 `ports/artemis/source/` 的独立源码生成 `artemis.tar.gz`，使用锁定的五个运行文件和十四个许可文件，不包含或回退到其他引擎构建。

#### Scenario: 发布 Alpha

- **WHEN** 构建 Alpha 管理器
- **THEN** 校验独立包及每个文件的大小和 SHA-256，经管理器和频道锁提供 `engines/artemis/`，不包含开发 ZIP、分析资料或其他加载器

#### Scenario: 错误或多余的运行文件

- **WHEN** 发行包摘要不符，或安装候选缺件、混入额外文件、内容不匹配
- **THEN** 拒绝该候选，不发布混合版本，也不使用旧 Artemis 构建

#### Scenario: 开发与其他频道

- **WHEN** 本地开发服务器绑定回环地址且已安装匹配的 artemis
- **THEN** 提供已验证的资源；未安装则禁用。Beta 及非 Alpha 生产构建不启用 artemis

### Requirement: 通过现有平台运行独立宿主

启用 artemis 时平台 SHALL 使用不带版本后缀的 `artemis` 作为展示名和游戏库标识，按需读取用户所选来源，按游戏隔离存档，并在停止时释放宿主。

#### Scenario: 目录挂载

- **WHEN** 用户选择含主包和编号补丁的游戏目录
- **THEN** 主包在前，编号补丁依次追加，不自动叠加其他候选包；宿主按区间读取，不把整包预载入内存

#### Scenario: 其他布局

- **WHEN** 游戏仅有独立的 `artemis.data` 包，或使用松散的 `system.ini` 与启动脚本
- **THEN** 游戏库能以 `artemis` 标识识别并交给 artemis 宿主，不要求用户额外选择引擎文件

#### Scenario: 会话与存档

- **WHEN** 引擎写入游戏内存档，随后暂停、恢复或停止
- **THEN** 读写使用平台提供的当前游戏存储；暂停和恢复控制独立宿主的帧循环；停止时取消后续读取并销毁 iframe，不承诺平台快照

#### Scenario: 已有存档

- **WHEN** 用户打开曾由旧版独立宿主创建存档的游戏
- **THEN** 能读取旧目录下的存档，新写入优先，删除后不会再次回退到已删除的数据
