# Spec Delta

## Purpose

定义重构后播放器页面的外壳、控制与存档功能。

## ADDED Requirements

### Requirement: Player feature parity
重构后的播放器 MUST 保留现有全部功能：按 `?id=` 加载游戏、暂停/继续、全屏、现有键盘快捷键、存档到槽位（含缩略图与时间）、读取存档、删除存档、导出与导入全部存档、应用设置（音量、静音、文字速度、显示表面）、诊断信息开关、返回游戏库并正确停止会话。

#### Scenario: Save and load
- **WHEN** 用户在播放中存档到某槽位，再读取该槽位
- **THEN** 槽位显示缩略图与时间
- **AND** 读取后游戏恢复到该存档

#### Scenario: Leave player
- **WHEN** 用户从播放器返回游戏库
- **THEN** 当前会话被停止，不残留音频或引擎实例

### Requirement: Game surface has priority
播放中游戏画面 MUST 占据主要区域并保持原始宽高比；控制栏 SHALL 可隐藏或自动淡出，不遮挡游戏输入区域。

#### Scenario: Fit the game page to the browser window
- **WHEN** 播放开始、游戏分辨率变化、调整窗口或切换横竖屏
- **THEN** 以整个浏览器可视窗口为边界，按宽高缩放比中的较小值居中放大或缩小完整画面，不裁剪、不拉伸，余量留黑
- **AND** 画布及其视频层共享显示区域，输入按该区域映射；自带布局的嵌入式播放器使用整个窗口，不受占位画布比例影响
- **AND** 返回栏浮在画面上方并自动隐藏，不预留高度；触控、鼠标和键盘均可再次访问返回入口

#### Scenario: Fullscreen
- **WHEN** 用户进入全屏
- **THEN** 游戏画面按宽高比铺满屏幕，控制栏不常驻遮挡

### Requirement: Clear loading and failure states
播放器 MUST 区分“加载中”、“游戏不存在”、“本构建不支持该引擎”、“启动失败”四种状态，并给出原因与返回游戏库的入口。不支持的游戏 MUST NOT 创建引擎实例。

#### Scenario: Unknown id
- **WHEN** 打开的 `/play?id=` 不对应任何游戏
- **THEN** 显示“游戏不存在”与返回入口
