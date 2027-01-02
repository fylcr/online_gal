// Wave-2 覆盖补缺：media 辅助纯函数模型（id 1544）。
// 依据 openspec/tools/wasm-work/reviewed-r1/function_ledger.jsonl 台账摘要建模，
// 仅标准库、自包含，未接入主运行时调用路径。
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace artemis::media_w2 {

// ---- 1544：音量应用与 s.segain. 节点清理 ---------------------------------------

// 配置对象：提供 s.bgmvol / s.sevol 键值。
struct ConfigObject {
    std::string bgmvol;
    std::string sevol;
};

// 音量目标：param1[0xdfd]/param1[0xe01] 的 0xc 字段。
struct VolumeTarget {
    std::uint32_t vol_bgm_at_dfd = 0;
    std::uint32_t vol_se_at_e01 = 0;
};

// param1[0xe03..0xe05] 维护的节点树元素。
struct SeGainNode {
    std::string key;      // 形如 s.segain.<name>
    std::string query_val;
    SeGainNode* next = nullptr;
};

// 音量变化回调（对应 unnamed_function_904）。
using VolumeChangeCallback = std::function<void(std::uint32_t field_index)>;

// 1544：按 "s.bgmvol"/"s.sevol" 键读取音量写入目标 0xc 字段，变化时调用回调；
// 随后遍历节点树，用 "s.segain." 前缀构造键查询，查询为空时删除节点、
// 递减计数并释放节点字符串与节点。返回剩余节点数。
std::uint32_t mw_1544_apply_volume_and_cleanup_nodes(const ConfigObject& cfg,
                                                     VolumeTarget& t,
                                                     std::vector<SeGainNode*>& tree,
                                                     const VolumeChangeCallback& on_change);

}  // namespace artemis::media_w2
