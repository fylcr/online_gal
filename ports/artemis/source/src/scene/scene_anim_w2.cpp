// Wave-2 覆盖补缺：scene-animation 辅助纯函数模型实现。仅标准库，未接线。
#include "scene_anim_w2.hpp"

#include <cstring>

namespace artemis::anim_w2 {

namespace {

constexpr std::int32_t kFixedPointShift = 16;
constexpr std::int32_t kFixedPointOne = 1 << kFixedPointShift;

inline void put_i16(std::vector<std::uint8_t>& buf, std::size_t off, std::int16_t v) {
    buf[off] = static_cast<std::uint8_t>(v & 0xff);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
}

inline void put_f32(std::vector<std::uint8_t>& buf, std::size_t off, float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    buf[off] = static_cast<std::uint8_t>(bits & 0xff);
    buf[off + 1] = static_cast<std::uint8_t>((bits >> 8) & 0xff);
    buf[off + 2] = static_cast<std::uint8_t>((bits >> 16) & 0xff);
    buf[off + 3] = static_cast<std::uint8_t>((bits >> 24) & 0xff);
}

}  // namespace

bool aw_2152_apply_transform_from_reader(TransformTarget& t, std::uint32_t table_index,
                                         const TransformReader& read) {
    Transform6 c{};
    if (!read(table_index, &c)) {
        return false;
    }
    // buffer[3] 取绝对值，定点除法得比例，写入 +0x44。
    std::int32_t abs_w = c.w < 0 ? -c.w : c.w;
    t.ratio_at_44 = static_cast<std::int16_t>(abs_w / kFixedPointOne);
    // 分量按高 16 位或完整 32 位写入 +0x1b4..+0x1c8。
    t.comps_at_1b4[0] = c.x;
    t.comps_at_1b4[1] = c.y;
    t.comps_at_1b4[2] = c.z;
    t.comps_at_1b4[3] = c.w;
    t.comps_at_1b4[4] = c.a >> kFixedPointShift;
    t.comps_at_1b4[5] = c.b;
    return true;
}

int aw_2167_apply_indexed_transform(TransformTarget& t, std::uint32_t index,
                                    std::uint32_t count_at_12c, std::uint32_t base,
                                    std::uint32_t stride, std::vector<std::uint8_t>& param1,
                                    const TransformReader& read) {
    // 越界直接返回 0。
    if (index >= count_at_12c) {
        return 0;
    }
    Transform6 c{};
    std::uint32_t table_index = index;
    if (!read(table_index, &c)) {
        return 0;
    }
    // 归一化：定点分量 / 65536 为浮点。
    float fx = static_cast<float>(c.x) / static_cast<float>(kFixedPointOne);
    float fy = static_cast<float>(c.y) / static_cast<float>(kFixedPointOne);
    float fz = static_cast<float>(c.z) / static_cast<float>(kFixedPointOne);
    float fw = static_cast<float>(c.w) / static_cast<float>(kFixedPointOne);
    float fa = static_cast<float>(c.a) / static_cast<float>(kFixedPointOne);
    float fb = static_cast<float>(c.b) / static_cast<float>(kFixedPointOne);

    // 比例 short 写入 +0x44。
    std::int32_t abs_w = c.w < 0 ? -c.w : c.w;
    t.ratio_at_44 = static_cast<std::int16_t>(abs_w / kFixedPointOne);

    // 写入基址 base、stride 的索引元素 +0xd8..+0xec。
    const std::size_t elem = base + static_cast<std::size_t>(index) * stride + 0xd8;
    if (param1.size() < elem + 6 * sizeof(float)) {
        param1.resize(elem + 6 * sizeof(float), 0);
    }
    put_f32(param1, elem + 0 * sizeof(float), fx);
    put_f32(param1, elem + 1 * sizeof(float), fy);
    put_f32(param1, elem + 2 * sizeof(float), fz);
    put_f32(param1, elem + 3 * sizeof(float), fw);
    put_f32(param1, elem + 4 * sizeof(float), fa);
    put_f32(param1, elem + 5 * sizeof(float), fb);
    return 1;
}

bool aw_3516_parse_tween_params(const std::vector<ParamTreeNode>& tree, TweenParams& out) {
    const ParamTreeNode* found = nullptr;
    for (const auto& n : tree) {
        if (n.key == "id") {
            out.id = std::stoi(n.value);
        } else if (n.key == "ease") {
            out.ease = n.value;
        } else if (n.key == "from") {
            out.from = std::stof(n.value);
        } else if (n.key == "to") {
            out.to = std::stof(n.value);
        } else if (n.key == "time") {
            out.time = std::stof(n.value);
        } else if (n.key == "randomdelay") {
            out.randomdelay = std::stof(n.value);
        } else if (n.key == "loopdelay") {
            out.loopdelay = std::stof(n.value);
        } else if (n.key == "transparent" || n.key == "opacity") {
            out.transparent = (n.value == "1" || n.value == "true");
        } else if (n.key == "scale") {
            out.scale = (n.value == "1" || n.value == "true");
        } else if (n.key == "rotate" || n.key == "rotation") {
            out.rotate = (n.value == "1" || n.value == "true");
        } else if (n.key == "gray" || n.key == "grayscale") {
            out.grayscale = (n.value == "1" || n.value == "true");
        }
        if (!n.value.empty()) {
            found = &n;  // 至少解析到一个有效节点
        }
    }
    return found != nullptr;
}

TransitionMode aw_3548_transition_mode_from_string(const std::string& s) {
    if (s == "fade") return TransitionMode::Fade;
    if (s == "wipe") return TransitionMode::Wipe;
    if (s == "dissolve") return TransitionMode::Dissolve;
    if (s == "slide") return TransitionMode::Slide;
    if (s == "zoom") return TransitionMode::Zoom;
    return TransitionMode::None;
}

EasingKind aw_3548_easing_from_string(const std::string& s) {
    if (s == "linear") return EasingKind::Linear;
    if (s == "in_quad" || s == "inquad") return EasingKind::InQuad;
    if (s == "out_quad" || s == "outquad") return EasingKind::OutQuad;
    if (s == "in_out_quad" || s == "inoutquad") return EasingKind::InOutQuad;
    if (s == "in_cubic" || s == "incubic") return EasingKind::InCubic;
    if (s == "out_cubic" || s == "outcubic") return EasingKind::OutCubic;
    return EasingKind::Linear;
}

bool aw_3548_parse_transition_config(const TransitionConfig& cfg,
                                     std::vector<TransitionEntry>& out_vec) {
    TransitionMode mode = aw_3548_transition_mode_from_string(cfg.mode);
    EasingKind ease = aw_3548_easing_from_string(cfg.ease);
    if (mode == TransitionMode::None && !cfg.mode.empty() && cfg.mode != "none") {
        return false;  // 无法识别的转场模式
    }
    TransitionEntry e{};
    std::size_t off = 0;
    std::uint32_t mv = static_cast<std::uint32_t>(mode);
    std::memcpy(&e.raw[off], &mv, sizeof(mv));
    off += sizeof(mv);
    std::uint32_t ev = static_cast<std::uint32_t>(ease);
    std::memcpy(&e.raw[off], &ev, sizeof(ev));
    off += sizeof(ev);
    std::memcpy(&e.raw[off], &cfg.param, sizeof(cfg.param));
    off += sizeof(cfg.param);
    std::memcpy(&e.raw[off], &cfg.time, sizeof(cfg.time));
    off += sizeof(cfg.time);
    std::memcpy(&e.raw[off], &cfg.diff, sizeof(cfg.diff));
    off += sizeof(cfg.diff);
    std::memcpy(&e.raw[off], &cfg.randomdelay, sizeof(cfg.randomdelay));
    off += sizeof(cfg.randomdelay);
    out_vec.push_back(e);
    return true;
}

bool aw_3993_dispatch_tween_unique(std::uint8_t gate,
                                   const std::vector<AnimObjectRef>& group_a,
                                   const std::vector<AnimObjectRef>& group_b,
                                   const AnimObjectRef& single, TweenIndexBlock& block,
                                   const TweenScheduler& schedule,
                                   const UniqueTableInsert& insert) {
    // gate（param2+4 字节）非零：遍历两组对象；为零：只处理单个对象。
    std::vector<const AnimObjectRef*> objects;
    if (gate != 0) {
        for (const auto& o : group_a) objects.push_back(&o);
        for (const auto& o : group_b) objects.push_back(&o);
    } else {
        objects.push_back(&single);
    }
    for (const AnimObjectRef* o : objects) {
        if (o->field_at_7c == 0) {
            continue;  // +0x7c 字段为零的对象不处理
        }
        // 索引块游标推进并回收。
        if (block.cursor >= block.factors.size()) {
            block.cursor = 0;  // 回收：块耗尽后回到头部复用
        }
        float factor = block.factors[block.cursor++];
        schedule(o->field_at_7c, factor);
        insert(o->field_at_7c, static_cast<std::uint32_t>(factor));
    }
    return true;
}

}  // namespace artemis::anim_w2
