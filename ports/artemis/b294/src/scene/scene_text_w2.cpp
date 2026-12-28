// Wave-2 覆盖补缺：scene-text 辅助纯函数模型实现。仅标准库，未接线。
#include "scene_text_w2.hpp"

#include <cstring>

namespace artemis::text_w2 {

bool aw_1612_append_text_checked(const char* nul_text, TextBufferState& st,
                                 const TextDispatch& newline_dispatch,
                                 const TextDispatch& special_dispatch) {
    if (nul_text == nullptr) {
        return false;
    }
    // 按字节处理并维护 UTF-8 状态（多字节序列的延续字节计数）。
    std::uint32_t utf8_remain = 0;
    for (const char* p = nul_text; *p != '\0'; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (utf8_remain > 0) {
            // 延续字节：不单独计入文本长度状态。
            --utf8_remain;
            st.text.push_back(static_cast<char>(c));
            continue;
        }
        if (c < 0x80) {
            utf8_remain = 0;
            if (c == '\n' || c == '\r') {
                if (newline_dispatch && !newline_dispatch(st.text)) {
                    return false;
                }
            } else if (c < 0x20 || c == 0x7f) {
                // 特殊字符分支：间接分发。
                if (special_dispatch && !special_dispatch(st.text)) {
                    return false;
                }
            }
            st.text.push_back(static_cast<char>(c));
            ++st.count_at_4;
        } else if ((c & 0xe0) == 0xc0) {
            utf8_remain = 1;
            st.text.push_back(static_cast<char>(c));
        } else if ((c & 0xf0) == 0xe0) {
            utf8_remain = 2;
            st.text.push_back(static_cast<char>(c));
        } else if ((c & 0xf8) == 0xf0) {
            utf8_remain = 3;
            st.text.push_back(static_cast<char>(c));
        } else {
            // 非法 UTF-8 起始字节：按单字节处理并计入特殊分支。
            utf8_remain = 0;
            if (special_dispatch && !special_dispatch(st.text)) {
                return false;
            }
            st.text.push_back(static_cast<char>(c));
        }
        ++st.count_at_5;
    }
    return true;
}

bool aw_1804_create_and_link_slot(SlotContext& ctx, NodeSlot*& head_at_54,
                                  NodeSlot*& out_param2, const SlotInit& init,
                                  const SlotCleanup& cleanup) {
    // 按上下文计数选择分配器：计数为 0 视为不可分配。
    if (ctx.allocator_count == 0) {
        out_param2 = nullptr;
        return false;
    }
    NodeSlot* slot = new NodeSlot();
    std::memset(slot->storage, 0, sizeof(slot->storage));  // 清零 0x60 字节结构
    if (!init(*slot)) {
        // 初始化回调失败：清理回调后返回错误值。
        if (cleanup) cleanup(*slot);
        delete slot;
        out_param2 = nullptr;
        return false;
    }
    // 成功后挂到链表头并回写 param2。
    slot->storage[0x28] = 1;  // 0x28 字节结构初始化标记
    slot->storage[0x54] = static_cast<std::uint8_t>(head_at_54 != nullptr);
    slot->storage[0x58] = 0;
    slot->storage[0x5c] = 0;
    NodeSlot* previous = head_at_54;
    head_at_54 = slot;
    if (previous != nullptr) {
        previous->storage[0x28] = 1;
    }
    out_param2 = slot;
    return true;
}

void aw_4185_assign_variant_by_type(TypeVariant& dst, const TypeVariant& src,
                                    std::uint32_t mode,
                                    const char* target_type_name,
                                    const void* placeholder_type_info) {
    // mode == 4：写 tag=0 并把 +0 槽写成占位类型描述符。
    if (mode == 4) {
        dst.tag = 0;
        dst.ptr = placeholder_type_info;
        return;
    }
    // mode <= 1（无符号比较）：整块复制 12 字节。
    if (mode <= 1) {
        std::memcpy(&dst, &src, sizeof(dst));
        return;
    }
    if (mode == 2) return;
    if (mode == 3) {
        const char* stored = nullptr;
        if (dst.ptr != nullptr) {
            stored = static_cast<const TypeVariantDescriptor*>(dst.ptr)->name;
        }
        if (stored != target_type_name &&
            !(stored && target_type_name && std::strcmp(stored, target_type_name) == 0)) {
            dst.ptr = nullptr;
        } else {
            dst.ptr = &src;
        }
        return;
    }
    // 其余 mode（>=5 或负数按无符号视为大于 4）：走占位分支。
    dst.tag = 0;
    dst.ptr = placeholder_type_info;
}

}  // namespace artemis::text_w2
