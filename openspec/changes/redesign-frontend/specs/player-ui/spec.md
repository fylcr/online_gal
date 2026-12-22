# Spec Delta

## Purpose

定义宿主播放页的外壳、控制与存档功能，不改写引擎内的游戏界面。当前 Alpha 的布局、操作和实测尺寸见[游戏界面基线](../../design.md#20-游戏界面基线)。功能对等与浏览器全屏是重构目标，交付进度见[任务 6](../../tasks.md#6-播放器)。

## ADDED Requirements

### Requirement: Independent game page
播放器 MUST 通过 `/play?id=<游戏 ID>` 进入独立页面，不加载普通站点的导航栏、dock 和页脚，不通过局部换页复用引擎实例。

#### Scenario: Launch from the library
- **WHEN** 用户打开可运行的游戏记录
- **THEN** 播放页通过平台按该 ID 恢复来源、已有设置与对应的存档覆层，启动游戏会话
- **AND** 播放时可使用完整的浏览器可视窗口，不需要先申请浏览器全屏权限

#### Scenario: Leave while starting
- **WHEN** 页面在游戏启动完成前被销毁
- **THEN** 迟到的会话被停止，不在新页面残留游戏画面或声音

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

#### Scenario: Resize without resetting the game
- **WHEN** 用户调整窗口大小或旋转设备，而引擎没有改变游戏分辨率
- **THEN** 仅更新显示矩形，不改写画布内部分辨率、不重启会话
- **AND** 点击或触摸画面中偏离中心的位置时，扣除黑边偏移后仍命中对应游戏坐标

#### Scenario: Hide and recover the return bar
- **WHEN** 播放开始或用户通过顶部居中的「显示播放控制栏」按钮展开控制栏
- **THEN** 浮栏提供「返回游戏库」与游戏标题，不移动或缩小游戏画面；非交互区域不拦截游戏输入
- **AND** 默认 2.5 秒后隐藏，键盘聚焦返回链接时仍可见、可操作；隐藏后可再次用鼠标或触控展开

#### Scenario: Fullscreen
- **WHEN** 用户进入全屏
- **THEN** 游戏画面按宽高比铺满屏幕，控制栏不常驻遮挡

### Requirement: Clear loading and failure states
播放器 MUST 区分“加载中”、“游戏不存在”、“本构建不支持该引擎”、“启动失败”四种状态，并给出原因与返回游戏库的入口。不支持的游戏 MUST NOT 创建引擎实例。

#### Scenario: Unknown id
- **WHEN** 打开的 `/play?id=` 不对应任何游戏
- **THEN** 显示“游戏不存在”与返回入口

#### Scenario: Recover the original directory
- **WHEN** 已有记录的游戏目录失去读取权限
- **THEN** 播放页提供「重新授权」「重选文件夹」和返回入口，不自动弹出授权请求
- **AND** 恢复成功后沿用原游戏 ID 和存档重试启动，取消或失败不删除已有记录
