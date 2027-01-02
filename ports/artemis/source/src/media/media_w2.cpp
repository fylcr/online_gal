// Wave-2 覆盖补缺：media 辅助纯函数模型实现。仅标准库，未接线。
#include "media_w2.hpp"

namespace artemis::media_w2 {

namespace {

constexpr std::uint32_t kFieldBgm = 0xdfd;
constexpr std::uint32_t kFieldSe = 0xe01;
constexpr std::uint32_t kVolumeFieldOffset = 0xc;

bool parse_volume(const std::string& s, std::uint32_t& out) {
    if (s.empty()) {
        return false;
    }
    try {
        out = static_cast<std::uint32_t>(std::stoul(s));
    } catch (...) {
        return false;
    }
    return true;
}

bool has_segain_prefix(const std::string& key) {
    return key.size() >= 9 && key.compare(0, 9, "s.segain.") == 0;
}

}  // namespace

std::uint32_t mw_1544_apply_volume_and_cleanup_nodes(const ConfigObject& cfg,
                                                     VolumeTarget& t,
                                                     std::vector<SeGainNode*>& tree,
                                                     const VolumeChangeCallback& on_change) {
    // 按 "s.bgmvol"/"s.sevol" 键读取音量并写回 0xdfd/0xe01 的 0xc 字段。
    std::uint32_t vol = 0;
    if (parse_volume(cfg.bgmvol, vol)) {
        std::uint32_t old = t.vol_bgm_at_dfd;
        t.vol_bgm_at_dfd = (t.vol_bgm_at_dfd & ~(0xfu << kVolumeFieldOffset)) |
                           (vol << kVolumeFieldOffset);
        if (t.vol_bgm_at_dfd != old && on_change) {
            on_change(kFieldBgm);  // 变化时调用 unnamed_function_904
        }
    }
    if (parse_volume(cfg.sevol, vol)) {
        std::uint32_t old = t.vol_se_at_e01;
        t.vol_se_at_e01 = (t.vol_se_at_e01 & ~(0xfu << kVolumeFieldOffset)) |
                           (vol << kVolumeFieldOffset);
        if (t.vol_se_at_e01 != old && on_change) {
            on_change(kFieldSe);
        }
    }

    // 遍历 param1[0xe03..0xe05] 维护的节点树；用 "s.segain." 前缀构造键查询，
    // 查询为空时删除节点、递减计数并释放节点字符串与节点。
    std::vector<SeGainNode*> kept;
    kept.reserve(tree.size());
    for (SeGainNode* node : tree) {
        if (node != nullptr && has_segain_prefix(node->key) && node->query_val.empty()) {
            delete node;  // 释放节点字符串与节点
            continue;
        }
        kept.push_back(node);
    }
    tree.swap(kept);
    return static_cast<std::uint32_t>(tree.size());
}

}  // namespace artemis::media_w2
