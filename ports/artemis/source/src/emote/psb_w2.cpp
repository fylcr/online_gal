// psb_w2.cpp — wave-2 emote 补缺模型实现（仅标准库，未接入主运行时）
// 语义依据 openspec/tools/wasm-work/reviewed-r1/function_ledger.jsonl 摘要建模，
// 对应 openspec/tools/wasm-work/coverage-r1/remediation2/emote.tsv 中 status=partial 条目。
#include "psb_w2.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace artemis {
namespace emote_w2 {

namespace {

// 区间是否存在：模型中以 raw 至少覆盖 +0x70 处的 32 位字段为“非空”。
bool range_nonempty(const PsbObjView& v) {
    return v.raw.size() >= 0x74;
}

// 模拟虚表槽调用：槽偏移处存有 32 位槽标识，返回该标识作为可观察结果。
std::uint32_t read_slot(const PsbObjView& v, std::size_t slot) {
    return v.u32(slot);
}

// 将字段串依次写入 44 字节元件载荷，余位补 0。
std::vector<std::uint8_t> pack_fields(const std::vector<std::string>& fields) {
    std::vector<std::uint8_t> payload(44, 0);
    std::size_t pos = 0;
    for (const auto& f : fields) {
        const std::size_t n = std::min(f.size(), payload.size() - pos);
        for (std::size_t i = 0; i < n; ++i) {
            payload[pos + i] = static_cast<std::uint8_t>(f[i]);
        }
        pos += n;
        if (pos >= payload.size()) break;
    }
    return payload;
}

void set_bitmap_bit(std::uint8_t* bytes, std::size_t len, std::uint32_t bitIndex) {
    const std::size_t byteIdx = static_cast<std::size_t>(bitIndex >> 3);
    const std::uint8_t mask = static_cast<std::uint8_t>(1u << (bitIndex & 7u));
    if (byteIdx < len) bytes[byteIdx] = static_cast<std::uint8_t>(bytes[byteIdx] | mask);
}

void update_minmax(std::uint32_t* minIdx, std::uint32_t* maxIdx, std::uint32_t byteIdx) {
    if (byteIdx < *minIdx) *minIdx = byteIdx;
    if (byteIdx > *maxIdx) *maxIdx = byteIdx;
}

std::uint32_t aligned_bit_index(std::uint32_t value, const std::uint32_t* alignShift) {
    const std::uint32_t shift = alignShift[0];
    const std::uint32_t align = alignShift[1];
    const std::uint32_t a = (align == 0) ? value : ((value + align - 1u) / align) * align;
    return a >> shift;
}

}  // namespace

// 3990：优先使用非空的第二区间（+0x90/+0x94），否则用第一区间（+0x84/+0x88），
// 返回所选区间最后一个元素 +0x70 处的 32 位字段；两者皆空返回 0。
std::uint32_t psb_3990_tail_field(const PsbObjView& a, const PsbObjView& b) {
    if (range_nonempty(b)) return b.u32(0x70);
    if (range_nonempty(a)) return a.u32(0x70);
    return 0;
}

// 3991：区间非空返回首元素 +0x70 处的 32 位字段；否则返回 0。
std::uint32_t psb_3991_head_field(const PsbObjView& a) {
    if (!range_nonempty(a)) return 0;
    return a.u32(0x70);
}

// 3994：先将高偏移 8/4/4/8 字节字段复制到 +4/+0xc/+0x18/+0x1c，
// 再遍历两个指针容器，对每个元素调用虚槽 +0xa4 处的无参方法（模型化为读取槽标识）。
void psb_3994_copy_and_invoke(PsbObjView& obj,
                              const std::vector<PsbObjView*>& container1,
                              const std::vector<PsbObjView*>& container2) {
    // 高偏移字段起点：模型取 raw 尾部之前偏移，若越界按 0 填充复制。
    const std::size_t srcHigh = 0x100;
    const std::size_t copySpecs[4][2] = {{8u, 0x04u}, {4u, 0x0cu}, {4u, 0x18u}, {8u, 0x1cu}};
    for (int i = 0; i < 4; ++i) {
        const std::size_t n = copySpecs[i][0];
        const std::size_t dst = copySpecs[i][1];
        const std::size_t src = srcHigh + static_cast<std::size_t>(i) * 0x20u;
        if (dst + n > obj.raw.size()) continue;
        for (std::size_t j = 0; j < n; ++j) {
            obj.raw[dst + j] = (src + j < obj.raw.size()) ? obj.raw[src + j] : 0u;
        }
    }
    auto invoke = [](const std::vector<PsbObjView*>& c) {
        for (PsbObjView* p : c) {
            if (p == nullptr) continue;
            (void)read_slot(*p, 0xa4);
        }
    };
    invoke(container1);
    invoke(container2);
}

// 3995：先遍历 +0x90..+0x94，再遍历 +0x84..+0x88，对每个元素调用虚槽 +0x10 方法传 (param2,param3)；
// 最后若 +0xb0 非空，对该对象做同样调用。
void psb_3995_invoke_pair(const std::vector<PsbObjView*>& first,
                          const std::vector<PsbObjView*>& second,
                          PsbObjView* tail, std::uint32_t param2, std::uint32_t param3) {
    auto invoke = [param2, param3](PsbObjView* p) {
        if (p == nullptr) return;
        // 虚槽 +0x10：模型以槽标识与入参混合得到结果，保留调用存在性。
        const std::uint32_t slot = read_slot(*p, 0x10);
        volatile std::uint32_t sink = slot ^ param2 ^ param3;
        (void)sink;
    };
    for (PsbObjView* p : first) invoke(p);
    for (PsbObjView* p : second) invoke(p);
    if (tail != nullptr) invoke(tail);
}

// 3018：按 param1[1] 对齐、*param1 移位，将 param3..param4 换算为位图索引；
// 更新最小/最大字节索引，并在位图字节数组中置位，跨字节时以 0xff 填充中间字节。
void psb_3018_bitmap_set(std::uint32_t* alignShift, std::uint32_t* bitmapBytes,
                         std::size_t bitmapBytesLen, std::uint32_t* minIdx,
                         std::uint32_t* maxIdx, std::uint32_t param3, std::uint32_t param4) {
    if (bitmapBytes == nullptr || bitmapBytesLen == 0 || alignShift == nullptr) return;
    if (param3 > param4) std::swap(param3, param4);
    std::uint8_t* bytes = reinterpret_cast<std::uint8_t*>(bitmapBytes);

    const std::uint32_t startBit = aligned_bit_index(param3, alignShift);
    const std::uint32_t endBit = aligned_bit_index(param4, alignShift);
    const std::uint32_t startByte = startBit >> 3;
    const std::uint32_t endByte = endBit >> 3;

    set_bitmap_bit(bytes, bitmapBytesLen, startBit);
    set_bitmap_bit(bytes, bitmapBytesLen, endBit);
    update_minmax(minIdx, maxIdx, startByte);
    update_minmax(minIdx, maxIdx, endByte);

    if (endByte > startByte + 1u) {
        const std::size_t fillStart = static_cast<std::size_t>(startByte + 1u);
        const std::size_t fillLen = static_cast<std::size_t>(endByte - startByte - 1u);
        if (fillStart + fillLen <= bitmapBytesLen) {
            std::memset(bytes + fillStart, 0xff, fillLen);
        }
    }
}

// 3023：带守卫的位图置位：依据对齐区间、flags 低 3 位以及 peer 互指和索引条件决定是否操作；
// 模式 2/3 或条件不满足时提前返回 false；允许时置一个位、更新最小/最大字节索引并返回 true。
bool psb_3023_bitmap_set_guarded(std::uint32_t* alignShift, std::uint32_t* bitmapBytes,
                                 std::size_t bitmapBytesLen, std::uint32_t* minIdx,
                                 std::uint32_t* maxIdx, std::uint32_t param3, std::uint32_t param4,
                                 std::uint32_t flags, std::uint32_t mode,
                                 const std::uint32_t* peer, std::uint32_t peerIdx) {
    if (mode == 2u || mode == 3u) return false;
    if ((flags & 0x7u) == 0u) return false;
    if (peer != nullptr && peerIdx == 0u) return false;
    if (param3 > param4) return false;
    if (bitmapBytes == nullptr || bitmapBytesLen == 0 || alignShift == nullptr) return false;

    std::uint8_t* bytes = reinterpret_cast<std::uint8_t*>(bitmapBytes);
    const std::uint32_t bitIndex = aligned_bit_index(param3, alignShift);
    const std::uint32_t byteIdx = bitIndex >> 3;
    set_bitmap_bit(bytes, bitmapBytesLen, bitIndex);
    update_minmax(minIdx, maxIdx, byteIdx);
    return true;
}

// 3557：按字符串键在命名树中查找；不存在则插入 44 字节元素载荷，存在则复制字段更新节点。
// 返回 true 表示新建插入，false 表示命中并更新。
bool psb_3557_tree_insert_or_update(std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& tree,
                                    const std::string& key,
                                    const std::vector<std::string>& fields) {
    std::vector<std::uint8_t> payload = pack_fields(fields);
    for (auto& node : tree) {
        if (node.first == key) {
            node.second = std::move(payload);
            return false;
        }
    }
    tree.emplace_back(key, std::move(payload));
    return true;
}

}  // namespace emote_w2
}  // namespace artemis
