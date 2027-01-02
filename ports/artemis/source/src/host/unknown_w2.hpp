#pragma once

// Coverage remediation wave-2 unknown-owner helpers (header-only, C++17).
// Self-contained semantic models of the module=unknown rows listed in
// openspec/tools/wasm-work/coverage-r1/remaining/wave2-unknown.tsv.
// These helpers are models for review only: not wired into the runtime and
// not runtime-verified. Host/async/allocator operations are passed explicitly
// as callbacks or injected tables/constants.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace artemis {
namespace unknown_w2 {

namespace detail {
inline uint8_t u8(const void* p, std::size_t off) {
    uint8_t v = 0;
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}
inline uint16_t u16(const void* p, std::size_t off) {
    uint16_t v = 0;
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}
inline uint32_t u32(const void* p, std::size_t off) {
    uint32_t v = 0;
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}
inline uint64_t u64(const void* p, std::size_t off) {
    uint64_t v = 0;
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}
inline void w8(void* p, std::size_t off, uint8_t v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}
inline void w32(void* p, std::size_t off, uint32_t v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}
inline void w64(void* p, std::size_t off, uint64_t v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}
template <class T>
inline T ptr_at(const void* p, std::size_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}
} // namespace detail

// 3200 (implemented): ignore param0; look up param1 as a NUL-terminated name
// in the static {char* key, uint32_t value} table starting at 0x3d250 via 505
// (219 is a strcmp-style byte comparison). Table contents are injected by the
// caller; keys are scanned until a null key or count is reached.
inline int32_t uw_3200_lookup_static_name_value(const char* const* keys,
                                                const uint32_t* values,
                                                std::size_t max_entries,
                                                const char* name) {
    if (!keys || !values || !name) return 0;
    for (std::size_t i = 0; i < max_entries; ++i) {
        const char* k = keys[i];
        if (!k) break;
        if (std::strcmp(k, name) == 0) {
            return static_cast<int32_t>(values[i]);
        }
    }
    return 0;
}

// 3625 (implemented): param0 unused; calls 1114(840564, *(840568)). 1114 is a
// post-order recursive free of binary nodes stored as {uint32 child0, child1}
// at the node address itself; the actual free is the allocator callback.
inline void uw_3625_free_binary_nodes(const uint8_t* mem, uint32_t node_addr,
                                      void (*free_node)(uint32_t)) {
    if (!mem || node_addr == 0 || !free_node) return;
    uint32_t child0 = 0;
    uint32_t child1 = 0;
    std::memcpy(&child0, mem + node_addr, sizeof(child0));
    std::memcpy(&child1, mem + node_addr + 4, sizeof(child1));
    uw_3625_free_binary_nodes(mem, child0, free_node);
    uw_3625_free_binary_nodes(mem, child1, free_node);
    free_node(node_addr);
}

inline void uw_3625_dispatch_global_tree(const uint8_t* mem, uint32_t slot_addr,
                                         void (*free_node)(uint32_t)) {
    if (!mem) return;
    uint32_t root = 0;
    std::memcpy(&root, mem + slot_addr, sizeof(root));
    uw_3625_free_binary_nodes(mem, root, free_node);
}

// 3378: destructor chain (WAT 3378.wat). Writes vtable 740540 at obj-44, then
// calls 523(obj-12, *(u32*)(obj-8)), 523(obj-24, *(u32*)(obj-20)) and
// 662(obj-36, *(u32*)(obj-32)), returning obj-44. Targets 523/662 are injected
// as dtor_a/dtor_b callbacks; obj is used directly (no null guard) as in WAT.
inline uint8_t* uw_3378_destructor_chain(uint8_t* obj,
                                         void (*dtor_a)(void*, uint32_t),
                                         void (*dtor_b)(void*, uint32_t)) {
    uint8_t* base = obj - 44;
    detail::w32(base, 0, 740540u);
    dtor_a(obj - 12, detail::u32(obj - 8, 0));
    dtor_a(obj - 24, detail::u32(obj - 20, 0));
    dtor_b(obj - 36, detail::u32(obj - 32, 0));
    return base;
}

// 3504 (partial): scan code values from *cursor+1..0xff through the uint16
// map (+0x10), resolve each mapped code to a name via callback, and match the
// name array (+0x1c) with count at +0x18. Partial: indirect resolve/Asyncify
// resume is injected as a callback.
inline int32_t uw_3504_find_code_by_name_next(const void* obj, uint32_t* cursor,
                                              const char* (*resolve_name)(uint32_t)) {
    if (!obj || !cursor) return 0;
    const uint16_t* code_map = detail::ptr_at<const uint16_t*>(obj, 0x10);
    const uint32_t name_count = detail::u32(obj, 0x18);
    const char* const* names = detail::ptr_at<const char* const*>(obj, 0x1c);
    if (!code_map || !resolve_name || !names) {
        *cursor = 0;
        return 0;
    }
    uint32_t code = *cursor;
    while (true) {
        ++code;
        if (code > 0xffu) {
            *cursor = 0;
            return 0;
        }
        const uint16_t mapped = code_map[code];
        const char* candidate = resolve_name(mapped);
        if (!candidate) continue;
        for (uint32_t i = 0; i < name_count; ++i) {
            const char* entry = names[i];
            if (entry && std::strcmp(entry, candidate) == 0 && i != 0) {
                *cursor = code;
                return static_cast<int32_t>(i);
            }
        }
    }
}

// 3514 (partial): map code <= 0xff through the uint16 table and resolve its
// name index in names[0..name_count). Partial: resolve callback/Asyncify
// resume and table ownership are injected explicitly.
inline int32_t uw_3514_lookup_code_name_index(const void* obj, uint32_t code,
                                              const char* (*resolve_name)(uint32_t)) {
    if (!obj || code > 0xffu) return 0;
    const uint16_t* code_map = detail::ptr_at<const uint16_t*>(obj, 0x10);
    const uint32_t name_count = detail::u32(obj, 0x18);
    const char* const* names = detail::ptr_at<const char* const*>(obj, 0x1c);
    if (!code_map || !resolve_name || !names) return 0;
    const char* candidate = resolve_name(code_map[code]);
    if (!candidate) return 0;
    for (uint32_t i = 0; i < name_count; ++i) {
        const char* entry = names[i];
        if (entry && std::strcmp(entry, candidate) == 0) return static_cast<int32_t>(i);
    }
    return 0;
}

// 3681 (implemented): state object initializer. Sets flags/pointers from the
// context and nested object, calls 634 (injected callback), copies two 32-bit
// fields from param2, conditionally fills +0x48 from sub->+0x24, zeros 24..47
// and copies a 4x u64 constant block (data 187356..187387) into 80..111.
// Constant block is injected because the data segment values are not in WAT.
struct uw_3681_constants {
    uint64_t v[4];
};

inline void uw_3681_init_state(void* obj, const uint8_t* ctx, const uint8_t* param2,
                               const uint8_t* sub, uint32_t flag,
                               const uw_3681_constants& constants,
                               void (*call634)(uint32_t)) {
    if (!obj) return;
    uint8_t* o = static_cast<uint8_t*>(obj);
    detail::w8(o, 68, 1);
    detail::w32(o, 64, 0);
    detail::w32(o, 8, sub ? static_cast<uint32_t>(reinterpret_cast<std::uintptr_t>(sub)) : 0);
    detail::w32(o, 4, ctx ? static_cast<uint32_t>(reinterpret_cast<std::uintptr_t>(ctx)) : 0);
    detail::w32(o, 0, ctx ? detail::u32(ctx, 100) : 0);
    if (sub) {
        const uint8_t* s = static_cast<const uint8_t*>(sub);
        const uint8_t* p = detail::ptr_at<const uint8_t*>(s, 156);
        const uint32_t v = p ? detail::u32(p, 0) : 0;
        detail::w32(o, 12, v);
        detail::w32(o, 20, v + 56u);
        detail::w32(o, 16, v + 20u);
        if (call634) call634(v);
        const uint32_t r = param2 ? detail::u32(param2, 40) : 0;
        detail::w32(o, 72, 0);
        detail::w32(o, 76, r);
        if (flag != 0 && p) {
            detail::w32(o, 72, detail::u32(p, 36));
        }
    }
    detail::w32(o, 24, 0);
    detail::w32(o, 28, 0);
    detail::w32(o, 32, 0);
    detail::w32(o, 36, 0);
    detail::w32(o, 40, 0);
    detail::w32(o, 44, 0);
    for (int i = 0; i < 4; ++i) {
        detail::w64(o, static_cast<std::size_t>(80 + i * 8), constants.v[i]);
    }
}

// 3837 (implemented): record constructor writing fields 0/4/8/12/16, copying
// six 64-bit and one 32-bit constants from data 187304..187355 into offsets
// 20..71. Constants are injected (not embedded in WAT).
struct uw_3837_constants {
    uint64_t q[6];
    uint32_t tail;
};

inline void uw_3837_init_record(void* obj, uint32_t p1, uint32_t p2, uint32_t p3,
                                const uw_3837_constants& constants) {
    if (!obj) return;
    detail::w32(obj, 8, p2);
    detail::w32(obj, 4, p1);
    detail::w32(obj, 12, 0);
    detail::w32(obj, 16, p3);
    detail::w32(obj, 0, p1);
    for (int i = 0; i < 6; ++i) {
        detail::w64(obj, static_cast<std::size_t>(20 + i * 8), constants.q[i]);
    }
    detail::w32(obj, 68, constants.tail);
}

// 3719 (partial): if byte +0x3c == 0 invoke the indirect dispatch callback,
// then return field +0x2c when byte +0x3d != 0 else +0x28. Partial: indirect
// call/Asyncify save-restore is represented by the callback.
inline uint32_t uw_3719_get_conditional_field(void* obj, void (*dispatch)(void*)) {
    if (!obj) return 0;
    if (detail::u8(obj, 0x3c) == 0 && dispatch) dispatch(obj);
    return detail::u32(obj, detail::u8(obj, 0x3d) != 0 ? 0x2c : 0x28);
}

// 4385/4396 (partial): zero output slot, return 0x51 on null input, else call
// 667 with table base 0x51600 (4385) or 0x51607 (4396). Partial: call 667 and
// Asyncify resume are explicit callbacks; type-table ownership is unverified.
inline int32_t uw_4385_checked_output_667(int32_t input, int32_t* out,
                                          int32_t arg4,
                                          int32_t (*call667)(int32_t, int32_t, int32_t)) {
    if (out) *out = 0;
    if (input == 0) return 0x51;
    return call667 ? call667(input, 333312, arg4) : 0;
}

inline int32_t uw_4396_checked_output_667(int32_t input, int32_t* out,
                                          int32_t arg4,
                                          int32_t (*call667)(int32_t, int32_t, int32_t)) {
    if (out) *out = 0;
    if (input == 0) return 0x51;
    return call667 ? call667(input, 333319, arg4) : 0;
}

} // namespace unknown_w2
} // namespace artemis
