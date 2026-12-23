# Ethornell / BGI：Windows 汉化补丁与 Web 兼容性

**结论：** 测试游戏的 `saclet_cn.exe` 是依赖原生 DLL 的游戏程序变体，不是可以交给 `ethornell-rs` 的数据包。能确认加载依赖，不能据此确定具体 Hook。对同类补丁，优先支持作者提供的可移植资源或译文表，而不是在浏览器中运行 Windows 补丁。

范围：本地 `.test/test-game/bgi`，OnlineGal `fe9b9d6` 加手动挂载工作树，`ethornell-rs` [28c5294](https://github.com/xmoezzz/ethornell-rs/tree/28c5294b80d554e6c7e6d49f6d16d9994b6bc66d)。仅作兼容性研究，不是支持声明。没有运行游戏 EXE 或 DLL、反编译补丁、读取 `.key` 内容、解包专用数据或修改游戏。随附《请读我.txt》明确禁止拆解、二改和跨平台移植；如要支持这套译文，应先联系作者获取允许使用的数据和说明。

## 1. 能从样本确认什么

| 检查 | 观测 | 能说明什么 |
| --- | --- | --- |
| PE 头与节表 | 两个 EXE 均为 x86 PE32，入口 RVA 相同。汉化版从 6 节变为 7 节，新增 `.detour`；两个 `.text` 原始节在 988,160 字节中仅 4 字节不同，另外 5 个原有节逐节相同。 | 更像在游戏程序上加入依赖，而不是独立的外部启动器。不能说只有导入表发生变化。 |
| 导入、导出表 | 17 个原有依赖 DLL 均保留，新增且排在首位的 `saclet_cn.dll` 按序号 1 导入，DLL 存在对应导出。 | Windows 正常装载该程序时须解析 DLL 依赖；不能据此断言游戏调用了该导出，或导出就是翻译逻辑。 |
| REA `inspect_pe_resources` | 两个 EXE 各 29 项，逐项按类型、名称、语言和内容 SHA-256 比对完全一致。DLL 的标准资源树只有一项清单（RT_MANIFEST）。 | 没有通过替换 EXE 的 Windows 资源表完成汉化。此结论不覆盖其他节、外部文件或运行时生成的文本。 |
| 伴随文件 | `saclet_cn.cpk` 不符合 BURIKO ARC20 或 PackFile 的文件头。另有同名 `.key`。 | 当前归档读取器不能直接挂载。不能凭后缀判断容器、加密方式、两者关系或译文位置。 |

`.detour` 和新增导入符合 Microsoft Detours 的[节名实现](https://github.com/microsoft/Detours/blob/main/src/image.cpp)和[导入表编辑机制](https://github.com/microsoft/Detours/wiki/OverviewPayloads)。这是对工具链的推断，不是运行时追踪。现有证据不能区分资源替换、脚本替换、消息替换和字体适配，也不能证明它们同时存在。DLL 导入的文件与字符转换 API 也可能仅由运行库使用。

REA 证据索引（仅对应 PE 资源；节表、字节比较与导入导出另由本地 PE 元数据比较及 `objdump -h/-p` 核对）：

- `saclet.exe` — `ev_8d74c3d584b535ea8299f6c76bc334617e99075dfdf70d31b6c965fd88e9d698`
- `saclet_cn.exe` — `ev_703ea8c523e7e81d9e74a49a9132368979a8de8006ba69d3a8bd3178ca7dd15e`
- `saclet_cn.dll` — `ev_b21265f6718ccaaeba9146546bf87c8f63ae5cac06df7c7443eb934fd2bbe83b`

## 2. Web 端缺的是哪一步

Windows 会装载汉化 EXE 及其 DLL。OnlineGal 启动的是另一个程序：Rust 编译的 WASM。浏览器授予文件访问权限只提供字节，不会触发 Windows 的 DLL 装载流程。即使把所有文件交给 worker，或把 `.cpk` 改名为 `.arc`，也不会执行补丁逻辑。

- **资源**：[手动挂载层](../packages/engine/core/ethornell-web/src/patch.ts)在启动前创建只读归档视图。上游 [hosted 文件策略](https://github.com/xmoezzz/ethornell-rs/blob/28c5294b80d554e6c7e6d49f6d16d9994b6bc66d/crates/ethornell-app/src/file_policy/hosted.rs#L339-L366)检查文件头，跳过未知归档并按路径排序。启动明确读取 `system.arc:ipl._bp`，不能只调整文件列表顺序。
- **编码**：[HostRuntime](https://github.com/xmoezzz/ethornell-rs/blob/28c5294b80d554e6c7e6d49f6d16d9994b6bc66d/crates/ethornell-app/src/host_runtime.rs#L283-L324)分别处理系统和场景编码；只有缺少显式 `nls` 时才应用 GBK 选项。它不会生成译文。若译文表单独使用 UTF-8，应保留原脚本的解码设置。
- **字体**：[桥接层](../ports/ethornell/onlinegal-bridge.js)依次考虑已保存的字体、游戏根目录字体、随包 Noto Sans JP。Web 端向引擎传字体字节，不能假设 CSS 字体回退会覆盖 WASM 绘制的文字。原游戏的日文系统界面也可能在剧情汉化后保留。

## 3. 可复用的支持路线（建议，未实现新功能）

1. **有原生资源包**：优先请作者提供允许在 Web 上使用的 `.arc`，附目标游戏版本、归档作用域、语言及推荐字体。沿用现有手动挂载。验证目标成员是否真的被替换，而不只验证归档已打开。全局同名覆盖必须谨慎，例如 `system.arc` 与 `autoload.arc` 的 `ipl._bp` 内容不同。
2. **有开放的散文件或数据格式**：由引擎适配器把资源映射到“目标归档 + 成员名”，复用只读合并；不在通用平台中执行任意补丁代码。若只给出了专用容器且没有获准使用的格式说明或导出，明确标为不支持。
3. **有授权的逐句译文表**：需要扩展上游 VM 或提供等价的引擎接口，当前 JS 桥没有逐句回调。[BCS 命令](https://github.com/xmoezzz/ethornell-rs/blob/28c5294b80d554e6c7e6d49f6d16d9994b6bc66d/crates/ethornell-script/src/bcs.rs#L33-L47)有命令位置和字符串引用。[场景预处理](https://github.com/xmoezzz/ethornell-rs/blob/28c5294b80d554e6c7e6d49f6d16d9994b6bc66d/crates/ethornell-vm/src/scenario.rs#L21-L92)有文件加载与代码加载两条路径，均需覆盖。先用自制场景验证 `say` / `msg` 的展示参数，按脚本版本、资源名、命令位置、参数和原文校验定位；不全局替换共享字符串、不影响资源名、语音、分支和控制标记。未命中回退原文。选项、回看、读档和图片文字另测。这是上游接口候选，不代表样本 DLL 使用这种方法。
4. **只有 Windows 运行时逻辑**：若作者能提供跨平台接口，按功能分别接入；否则保留“不支持原生组件”的结论。跨引擎发现仅负责提供候选、证据和兼容性，不等于挂载或翻译成功，仍按[既有规划](../openspec/changes/add-mod-system/design.md)暂缓。

## 4. 本次验证与后续验收

- `node --test test/ethornell-patch.test.mjs`：6/6 通过。另以自制 `data.arc:scene.bcs` 作内存对照，配套同名包替换后读回字节完全一致，`TextDecoder('gbk')` 得到 `<l>简体中文测试</l>`，相邻成员和原始文件不变。只验证到挂载与解码，不代表 VM 已执行该场景。
- 用 `fontTools.ttLib.TTFont.getBestCmap()` 检查随包 `NotoSansJP-Variable.ttf`（SHA-256 `c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f`）。枚举 GB 2312 汉字区 `B0–F7 × A1–FE` 的有效字符，6,763 字中 4,548 有映射，2,215 无映射；上例缺“简、测、试”。这是字体静态覆盖率，不是实际剧情缺字比例。
- 下一步优先用获准使用的中日混排场景和覆盖两种文字的字体，分别验证资源命中、解码、字体、真实画面、历史记录、读档和移除恢复。不能以启动成功或仅有中文标题作为剧情汉化成功的依据。
