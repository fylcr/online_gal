# Artemis C++17 独立播放器

本目录只构建独立宿主，构建入口和发行清单见[上级说明](../README.md)，依赖版本及声明见 [THIRD_PARTY.md](THIRD_PARTY.md)。以下保留原始源码的诊断接口说明，不是游戏兼容性承诺。

## 真实调用路径与诊断接口

默认关闭 `ARTEMIS_DIAGNOSTICS`。`?diag=1` 只显示独立页面的文件读取计数、状态和错误，不会打开 C++ 跟踪。需要定位整机差异时，换用**相同源码**的 `--diagnostics` 整件重放同一输入。独立宿主已内置收集器；原 loader 诊断目录另附 `diagnostics.js`，由隔离宿主在 `Module` 对象创建之后、原 JS 保存 `printErr` 之前引入，保持同一个 `Module`。不要改原件。两者都从 stderr 接收 `@art|` 记录，不增加 WASM 导入、导出，不向引擎发送命令。

```js
const d = Module.artemisDiagnostics;
const frame = d.snapshot({frame: 42});          // 帧号来自失败回放，不是 RAF 序号
const first = frame.entries.find(e => e.module === 'renderer' && e.operation === 'present');
if (first) console.table(d.lineage(first.seq).entries);
const next = d.snapshot({after: frame.last});   // after 是排他的全局序号
```

`snapshot({module, frame, request, after})` 的条件可选且取交集。`seq` 单调递增，`frame=0` 可包含启动调用；`request` 为当前调用入口序号，`parent` 指向上游，`0` 表示没有已知上游。`events.deliver/handle` 的 `value` 指向投递序号。`lineage(seq)` 只返回祖先和指定记录，**不包括同帧兄弟调用**；用 `snapshot({frame})` 横向核对输入、脚本与绘制。`value` 为十进制字符串，`leave` 的状态依次为 `0 unhandled / 1 ok / 2 error / 3 wait / 4 exit`。`unhandled` 表示可尝试下一分派者；`lua.leave` 成功只表示返回 Lua，不保证 Lua 结果为真。

最多保留 4,096 条记录。`overwritten` 是覆盖量，`lost` 是观察到的序号缺口，`missing` 是回溯不到的祖先。`module/operation/detail` 最多取 32/48/192 字节，截断以 `truncated` 标记。缺项不能证明调用未发生。诊断版会改变成本，最后必须回到关闭诊断的发布版复现。

| 模块筛选名 | 调用、返回与关键观测点（相对 `src/`） |
|---|---|
| `scheduler`、`config` | `host/runtime.cpp` 的 `run → Runtime::start → advance`；`host/settings.cpp` 读取入口和尺寸。`tick` 包住一帧，`elapsed-us/delta-us` 为时钟，启动或更新错误走 `fatal` 和 stderr。 |
| `resources`、`network` | `resources/resources.cpp` 挂载 PF8/散文件、校验范围、展开压缩、访问 IDB。`range-offset/range-read` 为独立宿主切片，`read-*` 区分来源与错误。`host/network.cpp` 获取资源目录与文件；`host/http.cpp` 用 `send → response → received/failed → events.post` 关联异步完成，退出时 `cancel-delivery`。 |
| `input`、`events` | `host/input.cpp` 登记鼠标、键盘、滚轮、触摸和可见性回调；`Runtime::post` 入队，下一批 `deliver`，`script/script_events.cpp` 等消费 `handle`。`registration-error` 标出注册失败。 |
| `script`、`lua` | `script/script_runner.cpp` 驱动 ASB/IET、等待、跳转、系统变量保存；`script_tags.cpp` 分发标签，`script_lua.cpp` 的 `e_call` 进入绑定。观察 `runner`、`asb-step/iet-step`、`tag`、`wait/wait-clear`、`arguments/results`、`error` 及存储错误。 |
| `dispatch`、`platform` | `Runtime::dispatch` 依次询问 scene、media、platform；记录参数个数、结果状态与 `unhandled`。`host/platform.cpp` 处理窗口、宿主操作、编码、线性内存状态等；错误通过 `Reply` 返回调用者。 |
| `image`、`scene`、`renderer` | `scene/scene.cpp → scene_impl.cpp / scene_render.cpp`：解码尺寸、纹理缓存与淘汰、图层、蒙版、着色器和离屏合成。`drawError` 交回帧调用者；`flip` 与交换缓冲后的 `present` 分开记录。截图走 `scene/screenshot.cpp`。 |
| `text`、`animation` | `scene/font_cache.cpp`、`scene_text.cpp`、`scene_anim.cpp` 记录字体页匹配、字形、排版、逐字计划与结束、关键帧及转场进度 `progress-ppm`。文字时序差异须连同输入帧、脚本发出帧和提交帧比较。 |
| `media` | `media/media.cpp` 调度 `vorbis_decoder.cpp`、`video_decoder.cpp`、OpenAL 与 `overlay.cpp`；观察 BGM、SE、语音、影片的命令、播放时长、更新返回、读取错误和完成事件。命令成功不等于设备已出声。 |

接口用于整机失败定位，不是逐模块验收工具。内存/表内容、异常与恢复、像素、PCM、实际播放及性能须由同一版本的外部对照补证，不能从日志条数推断。
