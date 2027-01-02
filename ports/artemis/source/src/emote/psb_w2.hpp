// psb_w2.hpp — wave-2 emote 补缺模型（覆盖补缺 remediation2）
// 依据 function_ledger 摘要建模的纯 C++17 模型，仅标准库，未逐条对照 WAT。
// 不接入主运行时，仅作语义占位，对应 status=partial。
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace artemis {
namespace emote_w2 {

// 原始布局视图（按台账摘要中的对象+偏移访问，纯数据模型）
struct PsbObjView {
    std::vector<std::uint8_t> raw;
    std::uint32_t u32(std::size_t off) const {
        std::uint32_t v = 0;
        if (off + 4 <= raw.size()) std::memcpy(&v, raw.data() + off, 4);
        return v;
    }
    void setU32(std::size_t off, std::uint32_t v) {
        if (off + 4 <= raw.size()) std::memcpy(raw.data() + off, &v, 4);
    }
};

// 3990：检查两个指针区间是否为空；非空时优先 +0x90/+0x94，返回所选区间最后一个元素 +0x70 的 32 位字段；空返回 0。
std::uint32_t psb_3990_tail_field(const PsbObjView& a, const PsbObjView& b);

// 3991：区间非空返回首元素 +0x70 的 32 位字段；否则返回 0。
std::uint32_t psb_3991_head_field(const PsbObjView& a);

// 3994：将高偏移 8/4/4/8 字节字段复制到 +4/+0xc/+0x18/+0x1c，遍历两个指针容器调用虚槽 +0xa4 无参方法。
void psb_3994_copy_and_invoke(PsbObjView& obj,
                              const std::vector<PsbObjView*>& container1,
                              const std::vector<PsbObjView*>& container2);

// 3995：先遍历 +0x90..+0x94 再遍历 +0x84..+0x88，对每个元素调用虚槽 +0x10 方法传 (param2,param3)；
// 最后若 +0xb0 非空对该对象同样调用。
void psb_3995_invoke_pair(const std::vector<PsbObjView*>& first,
                          const std::vector<PsbObjView*>& second,
                          PsbObjView* tail, std::uint32_t param2, std::uint32_t param3);

// 3018：按 param1[1] 对齐、*param1 移位，把 param3..param4 换算为位图索引；更新最小/最大字节索引，
// 在字节数组中置位，跨字节时 memset(0xff) 填充中间部分。
void psb_3018_bitmap_set(std::uint32_t* alignShift, std::uint32_t* bitmapBytes,
                         std::size_t bitmapBytesLen, std::uint32_t* minIdx,
                         std::uint32_t* maxIdx, std::uint32_t param3, std::uint32_t param4);

// 3023：按对齐区间、标志低 3 位及互指条件决定是否操作位图；允许时置一个位并更新最小/最大字节索引，
// 模式 2/3 或条件不满足时提前返回。
bool psb_3023_bitmap_set_guarded(std::uint32_t* alignShift, std::uint32_t* bitmapBytes,
                                 std::size_t bitmapBytesLen, std::uint32_t* minIdx,
                                 std::uint32_t* maxIdx, std::uint32_t param3, std::uint32_t param4,
                                 std::uint32_t flags, std::uint32_t mode,
                                 const std::uint32_t* peer, std::uint32_t peerIdx);

// 3557：命名树容器元素插入/更新：按字符串键查找，不存在则插入 44 字节元素，存在则复制字符串字段更新。
bool psb_3557_tree_insert_or_update(std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& tree,
                                    const std::string& key,
                                    const std::vector<std::string>& fields);

}  // namespace emote_w2
}  // namespace artemis
