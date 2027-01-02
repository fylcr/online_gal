// Wave-2 覆盖补缺：scene-text 辅助纯函数模型（id 1612/1804/4185）。
// 依据 openspec/tools/wasm-work/reviewed-r1/function_ledger.jsonl 台账摘要建模，
// 仅标准库、自包含，未接入主运行时调用路径。
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace artemis::text_w2 {

// ---- 1612：UTF-8 文本校验与追加 -----------------------------------------------

// 文本缓冲状态：维护 param1[4]/[5] 计数。
struct TextBufferState {
    std::string text;
    std::uint32_t count_at_4 = 0;
    std::uint32_t count_at_5 = 0;
};

// 间接分发回调（对应原函数 *(*param1+0x28)、*(*param1+0x2c) 的调用点）。
using TextDispatch = std::function<bool(const std::string&)>;

// 1612：对 NUL 结尾文本按字节与 UTF-8 状态处理，按长度构造/追加 std::string；
// 换行与特殊字符分支通过分发回调处理，同时维护计数 [4]/[5]。
// 返回是否成功追加。
bool aw_1612_append_text_checked(const char* nul_text, TextBufferState& st,
                                 const TextDispatch& newline_dispatch,
                                 const TextDispatch& special_dispatch);

// ---- 1804：对象/子节点创建与挂链 ---------------------------------------------

// 槽位存储：0x28/0x60 字节结构。
struct NodeSlot {
    std::uint8_t storage[0x60] = {};
};

// param1+0x60 处的上下文（含分配器计数）。
struct SlotContext {
    std::uint32_t allocator_count = 0;
};

using SlotInit = std::function<bool(NodeSlot&)>;
using SlotCleanup = std::function<void(NodeSlot&)>;

// 1804：从上下文取函数表，按计数选择分配器，清零并初始化槽位结构，
// 调用初始化回调，成功后挂到链表头并回写 param2；失败走清理回调返回 false。
bool aw_1804_create_and_link_slot(SlotContext& ctx, NodeSlot*& head_at_54,
                                  NodeSlot*& out_param2, const SlotInit& init,
                                  const SlotCleanup& cleanup);

// ---- 4185：12 字节变体槽赋值分派 ---------------------------------------------

// 原版 12 字节槽布局：+0 u32 指针字，+4 u16 tag，+8 u32 第二字。
struct TypeVariant {
    const void* ptr = nullptr;      // +0
    std::uint16_t tag = 0;          // +4
    const void* second = nullptr;   // +8
};
// 类型描述符：+0 vtable，+4 指向类型名字符串的指针。
struct TypeVariantDescriptor {
    const void* vtable = nullptr;
    const char* name = nullptr;
};

// 4185：逐分支复刻 WAT 4185（mode 按无符号比较）。mode 0/1 复制 12 字节；
// mode 2 无操作；mode 3 读取 dst.ptr+4 的类型名并与 target_type_name 比对
// （指针相等或 strcmp==0），命中时 dst.ptr = &src，否则清 0；其余 mode
// （含 4）写 tag=0 且 dst.ptr = placeholder_type_info。
void aw_4185_assign_variant_by_type(TypeVariant& dst, const TypeVariant& src,
                                    std::uint32_t mode,
                                    const char* target_type_name,
                                    const void* placeholder_type_info);

}  // namespace artemis::text_w2
