// Wave-2 覆盖补缺：scene-animation 辅助纯函数模型（id 2152/2167/3516/3548/3993）。
// 依据 openspec/tools/wasm-work/reviewed-r1/function_ledger.jsonl 台账摘要建模，
// 仅标准库、自包含，未接入主运行时调用路径。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace artemis::anim_w2 {

// ---- 2152 / 2167：定点变换回调助手 -----------------------------------------

// 6 个定点变换分量（原函数读入临时缓冲区）。
struct Transform6 {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t w = 0;
    std::int32_t a = 0;
    std::int32_t b = 0;
};

// param1 变换目标布局：+0x44 比例 short，+0x1b4..+0x1c8 分量区。
struct TransformTarget {
    std::int16_t ratio_at_44 = 0;
    std::int32_t comps_at_1b4[6] = {0, 0, 0, 0, 0, 0};
};

// 函数表回调：按索引读 6 个定点分量，返回是否成功。
using TransformReader = std::function<bool(std::uint32_t table_index, Transform6* out)>;

// 2152：通过 param2+0x34 的函数表索引调用回调读 6 个定点分量；
// 对 buffer[3] 取绝对值并按定点除法（>>16）计算比例写入 +0x44，
// 分量按高 16 位或完整 32 位写入 +0x1b4..+0x1c8。
bool aw_2152_apply_transform_from_reader(TransformTarget& t, std::uint32_t table_index,
                                         const TransformReader& read);

// 2167：取对象索引，检查 0 <= index < count_at_12c；越界返回 0。
// 通过函数表索引调回调读 6 个定点分量，归一化为浮点后写入
// 基址 base、stride 的索引元素 +0xd8..+0xec，比例 short 写 +0x44。
int aw_2167_apply_indexed_transform(TransformTarget& t, std::uint32_t index,
                                    std::uint32_t count_at_12c, std::uint32_t base,
                                    std::uint32_t stride, std::vector<std::uint8_t>& param1,
                                    const TransformReader& read);

// ---- 3516：动画/补间参数解析 -------------------------------------------------

// 参数树节点（key/value 文本）。
struct ParamTreeNode {
    std::string key;
    std::string value;
};

// 解析结果：缓动、透明、缩放、旋转、灰度等设置。
struct TweenParams {
    std::int32_t id = 0;
    std::string ease;
    float from = 0.0f;
    float to = 0.0f;
    float time = 0.0f;
    float randomdelay = 0.0f;
    float loopdelay = 0.0f;
    bool transparent = false;
    bool scale = false;
    bool rotate = false;
    bool grayscale = false;
};

// 3516：从参数树按 id/ease/from/to/time/randomdelay/loopdelay 等键查找，
// 把缓动、透明、缩放、旋转、灰度等设置写入目标对象。
bool aw_3516_parse_tween_params(const std::vector<ParamTreeNode>& tree, TweenParams& out);

// ---- 3548：转场配置解析 ------------------------------------------------------

enum class TransitionMode { None, Fade, Wipe, Dissolve, Slide, Zoom };
enum class EasingKind { Linear, InQuad, OutQuad, InOutQuad, InCubic, OutCubic };

struct TransitionConfig {
    std::string mode;
    std::string type;
    std::string ease;
    float param = 0.0f;
    float time = 0.0f;
    float diff = 0.0f;
    float randomdelay = 0.0f;
};

// 0x24 字节转场结构体（压入 param1 偏移 0x680 的 vector）。
struct TransitionEntry {
    std::uint8_t raw[0x24] = {};
};

TransitionMode aw_3548_transition_mode_from_string(const std::string& s);
EasingKind aw_3548_easing_from_string(const std::string& s);

// 3548：按字符串匹配把 mode/type/ease 映射为转场/缓动枚举与数值，
// 构造 0x24 字节结构体压入输出 vector。
bool aw_3548_parse_transition_config(const TransitionConfig& cfg,
                                     std::vector<TransitionEntry>& out_vec);

// ---- 3993：唯一表调度插入 ------------------------------------------------------

// 索引块（param3/param4）：浮点因子序列 + 游标，推进并回收。
struct TweenIndexBlock {
    std::vector<float> factors;
    std::size_t cursor = 0;
};

// 动画层对象引用：仅建模 +0x7c 字段。
struct AnimObjectRef {
    std::uint32_t field_at_7c = 0;
};

// 1138：生成/调度浮点 tween；1136：插入 param5 唯一表。
using TweenScheduler = std::function<void(std::uint32_t object_index, float factor)>;
using UniqueTableInsert = std::function<bool(std::uint32_t key, std::uint32_t value)>;

// 3993：根据 gate（param2+4 字节）是否为零，遍历两组对象或单个对象；
// 对每个 +0x7c 字段非零的对象从索引块取浮点因子，调度 tween 并插入唯一表，
// 同时推进并回收索引块。
bool aw_3993_dispatch_tween_unique(std::uint8_t gate,
                                   const std::vector<AnimObjectRef>& group_a,
                                   const std::vector<AnimObjectRef>& group_b,
                                   const AnimObjectRef& single, TweenIndexBlock& block,
                                   const TweenScheduler& schedule,
                                   const UniqueTableInsert& insert);

}  // namespace artemis::anim_w2
