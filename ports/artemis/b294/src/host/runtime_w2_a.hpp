#pragma once

// Wave-2 runtime-A coverage remediation helpers.
// Header-only C++17, standalone, no external dependencies.
// Each helper mirrors the observable behaviour/offsets of the original WAT
// function with the same id (openspec/tools/wasm-work/source-r3/wat/<id>.wat).
// Nothing here is runtime-verified; callback-bearing helpers require the caller
// to supply the original indirect/alloc/init targets.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <memory>
#include <vector>

namespace artemis {
namespace runtime_w2_a {

namespace detail {
template <class T>
inline T load_at(const void* base, std::size_t offset) {
    T value{};
    std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
    return value;
}
template <class T>
inline void store_at(void* base, std::size_t offset, const T& value) {
    std::memcpy(static_cast<uint8_t*>(base) + offset, &value, sizeof(T));
}
inline uint32_t u32(const void* p, std::size_t off) { return load_at<uint32_t>(p, off); }
inline int32_t i32(const void* p, std::size_t off) { return load_at<int32_t>(p, off); }
inline float f32(const void* p, std::size_t off) { return load_at<float>(p, off); }
inline uint8_t u8(const void* p, std::size_t off) { return load_at<uint8_t>(p, off); }
inline uint16_t u16(const void* p, std::size_t off) { return load_at<uint16_t>(p, off); }
inline void w32(void* p, std::size_t off, uint32_t v) { store_at<uint32_t>(p, off, v); }
inline void wi32(void* p, std::size_t off, int32_t v) { store_at<int32_t>(p, off, v); }
inline void wf32(void* p, std::size_t off, float v) { store_at<float>(p, off, v); }
inline void w8(void* p, std::size_t off, uint8_t v) { store_at<uint8_t>(p, off, v); }
inline void* ptr_from_u32(uint32_t v) {
    return reinterpret_cast<void*>(static_cast<uintptr_t>(v));
}
inline int32_t abs_i32(int32_t v) {
    const int32_t sh = v >> 31;
    return (v ^ sh) - sh;
}
} // namespace detail

// CPropertyHolder forwards (I32,I32,F32,I32)->() calls to a member object
// loaded from +0x1d4 (468) / +0x1d8 (472); the member's first word is the
// vtable pointer, and the called function index lives at vtable+0x160 (352)
// or +0x164 (356). The 4th argument of the holder thunk is unused.
using rg_vtable_forward_fn = void (*)(void* member, uint32_t table_index,
                                      int32_t a, float b);
inline void rg_4217_forward_holder_member_slot356(void* holder, int32_t a, float b,
                                                  int32_t,
                                                  rg_vtable_forward_fn invoke) {
    if (!holder || !invoke) return;
    void* member = detail::ptr_from_u32(detail::u32(holder, 468));
    void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
    const uint32_t slot = detail::u32(vtable, 356);
    invoke(member, slot, a, b);
}
inline void rg_4225_forward_holder_member_slot352(void* holder, int32_t a, float b,
                                                  int32_t,
                                                  rg_vtable_forward_fn invoke) {
    if (!holder || !invoke) return;
    void* member = detail::ptr_from_u32(detail::u32(holder, 472));
    void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
    const uint32_t slot = detail::u32(vtable, 352);
    invoke(member, slot, a, b);
}

// 208: clear a tagged widget callback slot. Original selects the clear/call
// path from the global asyncify state and the stored pointer's low bit.
// Partial model: clear the slot and optionally invoke a supplied callback for
// a non-tagged old pointer.
inline void rg_208_clear_slot(uintptr_t* slot, void (*invoke)(void*)) {
    if (!slot) return;
    const uintptr_t old = *slot;
    *slot = 0;
    if ((old & 1u) == 0) {
        void* p = reinterpret_cast<void*>(old);
        if (p && invoke) invoke(p);
    }
}

// 268: if u32(obj+20)!=0 { b=u32(obj,0); if b!=0: p=ptr(u32(obj,28)),
// slot=u32(p,8), invoke type2 table[slot](p,b); then u32(obj,0)=0; }
// finally u64(obj+32)=0. Asyncify resume path is external; null obj guard is
// defensive (original traps at u32(obj+20) store).
using rg_268_notify_fn = void (*)(void* p, uint32_t b, uint32_t table_index);
inline void rg_268_reset_stream_fields(uint8_t* obj, rg_268_notify_fn notify) {
    if (!obj) return;
    const uint32_t a = detail::u32(obj, 20);
    if (a != 0) {
        const uint32_t b = detail::u32(obj, 0);
        if (b != 0) {
            uint8_t* p = static_cast<uint8_t*>(
                detail::ptr_from_u32(detail::u32(obj, 28)));
            const uint32_t slot = detail::u32(p, 8);
            if (notify) notify(p, b, slot);
        }
        detail::w32(obj, 0, 0);
    }
    detail::store_at<uint64_t>(obj, 32, 0);
}

// 297: write vtable 794300 to obj, then call 1307(obj+4): read
// *(u32*)(obj+4) as a pointer, base = value-12, decrement *(u32*)(base+8)
// (wrapping i32); if the new signed value is < 0, call 198(base). Return obj.
inline void* rg_297_reset_vtable_and_subobject(void* obj, void (*release198)(void*)) {
    if (!obj) return nullptr;
    detail::w32(obj, 0, 794300u);
    const uint32_t raw = detail::u32(static_cast<const uint8_t*>(obj) + 4, 0);
    uint8_t* base = static_cast<uint8_t*>(
        detail::ptr_from_u32(static_cast<uint32_t>(raw - 12u)));
    const uint32_t count = detail::u32(base, 8) - 1u;
    detail::w32(base, 8, count);
    if (static_cast<int32_t>(count) < 0 && release198) release198(base);
    return obj;
}

// 380: self-assignment-guarded object copy. Partial model: original also
// saves/restores asyncify state and copies tree/string fields from the source.
inline void* rg_380_copy_object_guarded(void* dst, const void* src) {
    if (!dst || !src) return dst;
    if (dst == src) return dst;
    std::memcpy(dst, src, 64);
    return dst;
}

// 526: parse a signed Q16 fixed-point number from [*cursor, end).
// Partial model: sign/integer/fraction/exponent handling follows the original;
// the original drives helpers 527/252 and a global stack pointer, so exact
// rounding is not reproduced here.
inline int32_t rg_526_parse_q16(uint8_t** cursor, const uint8_t* end, int32_t exponent) {
    if (!cursor || !*cursor || !end) return 0;
    uint8_t* p = *cursor;
    if (p >= end) return 0;
    bool neg = false;
    if (*p == '+' || *p == '-') {
        neg = (*p == '-');
        ++p;
    }
    int64_t acc = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        acc = acc * 10 + (*p - '0');
        ++p;
    }
    if (p < end && *p == '.') {
        ++p;
        int64_t scale = 1;
        while (p < end && *p >= '0' && *p <= '9' && scale < 65536) {
            acc = acc * 10 + (*p - '0');
            scale *= 10;
            ++p;
        }
        if (scale > 0) acc = acc * 65536 / scale;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        bool eneg = false;
        if (p < end && (*p == '+' || *p == '-')) {
            eneg = (*p == '-');
            ++p;
        }
        int32_t e = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            e = e * 10 + (*p - '0');
            ++p;
        }
        if (eneg) e = -e;
        acc += static_cast<int64_t>(e) * exponent;
    }
    *cursor = p;
    if (neg) acc = -acc;
    return static_cast<int32_t>(acc);
}

// Synchronous string comparison. The last byte holds the short length or
// marks an external buffer; the invoke adapter also needs the table slot.
inline int32_t rg_612_length_guard_dispatch(const void* obj, const char* text,
                                            int32_t (*strlen)(const char*),
                                            int32_t (*invoke)(int32_t, int32_t, int32_t,
                                                             int32_t, int32_t, int32_t)) {
    if (!obj || !text) return 1;
    const int32_t len = strlen ? strlen(text) : static_cast<int32_t>(std::strlen(text));
    const auto tag = detail::u8(obj, 11);
    const auto stored = (tag & 0x80u) ? detail::i32(obj, 4) : int32_t(tag);
    if (len != stored || !invoke) return 1;
    return invoke(1445, static_cast<int32_t>(reinterpret_cast<uintptr_t>(obj)), 0, -1,
                  static_cast<int32_t>(reinterpret_cast<uintptr_t>(text)), len) != 0;
}

// 898: quantize a signed value using a table-backed channel/axis selector.
// Partial model: original selects channel/axis state and searches a 0xc-byte
// table; this model applies the 64-aligned absolute-value normalization.
inline int32_t rg_898_quantize_signed(int32_t mode, const void* obj, int32_t axis,
                                       int32_t value) {
    if ((mode & 4) == 0) return value;
    const int32_t state = detail::i32(obj, static_cast<std::size_t>(axis) * 0x154 + 48);
    if (state == 0) return value;
    int32_t abs_v = detail::abs_i32(value);
    if (abs_v <= 0x20) return value;
    int32_t q = (abs_v + 0x20) & ~0x3f;
    return (value < 0) ? -q : q;
}

// 1297: Q16 weighted product over a value array. Partial model: original uses
// helper 227 for bounded interpolation; this model accumulates |value|/0x10000.
inline int32_t rg_1297_q16_weighted_product(const void* count_obj, const int32_t* values,
                                            const int32_t* weights, int32_t count,
                                            int32_t (*call227)(int32_t, int32_t, int32_t)) {
    const int32_t n = detail::i32(count_obj, 0);
    if (n == 0) return 0x10000;
    int32_t acc = 0x10000;
    for (int32_t i = 0; i < n; ++i) {
        const int32_t v = values ? values[i] : 0;
        const int32_t w = weights ? weights[i] : 0;
        if (v == 0 || w == 0) return 0;
        acc += (detail::abs_i32(v) * detail::abs_i32(w)) / 0x10000;
    }
    (void)count;
    (void)call227;
    return acc;
}

// 1440: low-bit indexed table lookup. Pure memory read; returns the char value
// or 0/0x20+char according to the original two-path selection.
inline int32_t rg_1440_lowbit_lookup(const uint8_t* mem, int32_t key) {
    if (!mem) return 0;
    const int32_t idx1 = (((key - 1) & -(key - 1)) * 124511785) >> 27;
    const int32_t v1 = static_cast<int32_t>(mem[778032 + idx1]);
    if (v1 != 0) return v1;
    const int32_t key2 = detail::i32(mem + key, 4);
    const int32_t idx2 = ((key2 & -key2) * 124511785) >> 27;
    const int32_t v2 = static_cast<int32_t>(mem[778032 + idx2]);
    return (v2 == 0) ? 0 : v2 + 32;
}

// 1607: initialize an object with a fixed vtable and four callback slots.
inline void* rg_1607_init_object_vtable(void* obj) {
    if (!obj) return nullptr;
    detail::wi32(obj, 52, 0);
    detail::store_at<uint64_t>(obj, 20, 0);
    detail::store_at<uint64_t>(obj, 776, 0);
    detail::wi32(obj, 4, 2250);
    detail::wi32(obj, 0, 732816);
    detail::store_at<uint64_t>(obj, 28, 0);
    detail::store_at<uint64_t>(obj, 36, 0);
    detail::store_at<uint16_t>(obj, 42, 0);
    detail::w8(obj, 784, 0);
    detail::wi32(obj, 16, 2251);
    detail::wi32(obj, 8, 2252);
    detail::wi32(obj, 12, 2253);
    return obj;
}

// 1827: pure arithmetic L1-distance elimination test; zero memory access.
inline int32_t rg_1827_l1_elimination(int32_t p1, int32_t p2, int32_t p3, int32_t p4) {
    const int32_t u = detail::abs_i32(p2 + p4) + detail::abs_i32(p1 + p3);
    const int32_t sum = detail::abs_i32(p1) + detail::abs_i32(p2) +
                        detail::abs_i32(p3) + detail::abs_i32(p4);
    return (sum - u) < (u >> 4) ? 1 : 0;
}

// 2264: clipped position/state refresh. Calls helper 514(state) at entry
// (and again on mismatch), updates state fields from the i32 pair at *a,
// including signed shift/clamp arithmetic and u32 conversions; returns 0.
using rg_2264_call514_fn = void (*)(uint8_t* state);
inline int32_t rg_2264_update_clipped_position(uint8_t* a, uint8_t* state,
                                               rg_2264_call514_fn call514) {
    if (!a || !state) return 0;
    if (call514) call514(state);
    auto sar8 = [](int32_t v) -> int32_t {
        const uint32_t u = static_cast<uint32_t>(v);
        return static_cast<int32_t>((v < 0 ? 0xFF000000u : 0u) | (u >> 8));
    };
    auto wrap_sub = [](int32_t x, int32_t y) -> int32_t {
        return static_cast<int32_t>(static_cast<uint32_t>(x) - static_cast<uint32_t>(y));
    };
    const int32_t raw0 = detail::i32(a, 0);
    const int32_t raw1 = detail::i32(a, 4);
    detail::store_at<uint64_t>(state, 32, 0ull);
    detail::w32(state, 40, 0);
    const uint32_t local6 = static_cast<uint32_t>(raw1) << 2;
    detail::w32(state, 72, local6 & 0xFFFFFF00u);
    const int32_t local7 = wrap_sub(sar8(static_cast<int32_t>(local6)),
                                    detail::i32(state, 16));
    detail::wi32(state, 4, local7);
    const int32_t s8 = detail::i32(state, 8);
    const int32_t local4 = static_cast<int32_t>(static_cast<uint32_t>(s8) - 1u);
    const uint32_t local8 = static_cast<uint32_t>(raw0) << 2;
    int32_t local2 = sar8(static_cast<int32_t>(local8));
    const int32_t s12 = detail::i32(state, 12);
    if (local2 > s12) local2 = s12;
    const int32_t chosen = (local2 < s8) ? local4 : local2;
    int32_t local0 = wrap_sub(chosen, s8);
    detail::wi32(state, 0, local0);
    const int32_t delta1 = local0;
    int32_t clamped = (chosen > s12) ? s12 : chosen;
    local0 = wrap_sub(clamped, s8);
    const bool neg = local0 < 0;
    const int32_t finalDelta = neg ? -1 : local0;
    local0 = finalDelta;
    if (delta1 != local0) {
        if (call514) call514(state);
        detail::store_at<uint64_t>(state, 32, 0ull);
    }
    detail::wi32(state, 4, local7);
    detail::wi32(state, 0, local0);
    int32_t flag = 1;
    if (static_cast<uint32_t>(local7) < detail::u32(state, 28)) {
        flag = (detail::i32(state, 24) <= local0) ? 1 : 0;
    }
    detail::w32(state, 68, local6);
    detail::w32(state, 64, local8);
    detail::w32(state, 40, static_cast<uint32_t>(flag));
    return 0;
}

// 3897: lazily materialize a NUL-terminated C string cache. Partial model:
// original uses the global stack pointer; this model allocates and writes the
// cache field at +0x14.
inline int32_t rg_3897_ensure_cached_cstring(void* ctx, const char* begin, const char* end,
                                             void* (*alloc)(std::size_t)) {
    if (!ctx || !begin || !end) return 0;
    void** cache = reinterpret_cast<void**>(static_cast<uint8_t*>(ctx) + 0x14);
    if (*cache) return 0;
    const std::size_t n = static_cast<std::size_t>(end - begin) + 1;
    void* p = alloc ? alloc(n) : std::calloc(n, 1);
    if (!p) return 0x40;
    std::memcpy(p, begin, n - 1);
    static_cast<uint8_t*>(p)[n - 1] = 0;
    *cache = p;
    return 0;
}

// 3999: five-arg geometry query: load p=*(u32*)(obj+88); write *(u32*)(obj+300)
// to param1 and *(u32*)(obj+304) to param2 when non-null; if p==0 both computed
// values are 65536; else call helper 252 twice with (*(u16*)(p+12)<<6,
// *(i32*)(obj+304)) and (*(u16*)(p+14)<<6, *(i32*)(obj+304)); write results
// to param3/param4 when non-null; returns 0.
using rg_3999_call252_fn = int32_t (*)(int32_t, int32_t);
inline int32_t rg_3999_geometry_query(const void* obj, int32_t* out1, int32_t* out2,
                                      int32_t* out3, int32_t* out4,
                                      rg_3999_call252_fn call252) {
    if (!obj) return 0;
    if (out1) *out1 = detail::i32(obj, 300);
    if (out2) *out2 = detail::i32(obj, 304);
    const uint32_t p = detail::u32(obj, 88);
    int32_t v1 = 0x10000;
    int32_t v2 = 0x10000;
    if (p != 0) {
        const uint8_t* node = static_cast<const uint8_t*>(detail::ptr_from_u32(p));
        const int32_t second = detail::i32(obj, 304);
        v1 = call252 ? call252(static_cast<int32_t>(detail::u16(node, 12)) << 6, second) : 0;
        v2 = call252 ? call252(static_cast<int32_t>(detail::u16(node, 14)) << 6, second) : 0;
    }
    if (out3) *out3 = v1;
    if (out4) *out4 = v2;
    return 0;
}

// 4007: clear the +0x34 flag state (+0x34=0, +0x28 &= ~old) then iterate
// the pointer range [*(u32*)(obj+0x334), *(u32*)(obj+0x338)); for each item
// read table index = *(u32*)(*(u32*)item + 0x8c) and invoke(item, table_index)
// via type 0.
using rg_4007_invoke_fn = void (*)(void* item, uint32_t table_index);
inline void rg_4007_clear_0x34_and_notify(uint8_t* obj, rg_4007_invoke_fn invoke) {
    if (!obj || !invoke) return;
    const uint32_t old = detail::u32(obj, 0x34);
    detail::wi32(obj, 0x34, 0);
    detail::w32(obj, 0x28, detail::u32(obj, 0x28) & ~old);
    uint8_t* cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0x334)));
    uint8_t* end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0x338)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 140);
        invoke(item, slot);
        cur += 4;
    }
}

// 4011: seed acc=*(u32*)(obj+0x28), iterate the pointer range
// [*(u32*)(obj+0x334), *(u32*)(obj+0x338)); for each item read table index
// = *(u32*)(*(u32*)item + 0x50), invoke(item, table_index) via type 1 and OR
// the result into acc; return acc.
using rg_4011_poll_fn = int32_t (*)(void* item, uint32_t table_index);
inline int32_t rg_4011_poll_or_results(uint8_t* obj, rg_4011_poll_fn poll) {
    if (!obj || !poll) return 0;
    uint32_t acc = detail::u32(obj, 0x28);
    uint8_t* cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0x334)));
    uint8_t* end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0x338)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 80);
        acc |= static_cast<uint32_t>(poll(item, slot));
        cur += 4;
    }
    return static_cast<int32_t>(acc);
}

// 4031: clear the +0x38 flag state (+0x38=0, +0x2c &= ~old) then iterate the
// pointer range [*(u32*)(obj+0x338), *(u32*)(obj+0x33c)); for each item read
// table index = *(u32*)(*(u32*)item + 0x8c) and invoke(item, table_index) via
// type 0.
using rg_4031_invoke_fn = void (*)(void* item, uint32_t table_index);
inline void rg_4031_clear_0x38_and_notify(uint8_t* obj, rg_4031_invoke_fn invoke) {
    if (!obj || !invoke) return;
    const uint32_t old = detail::u32(obj, 0x38);
    detail::wi32(obj, 0x38, 0);
    detail::w32(obj, 0x2c, detail::u32(obj, 0x2c) & ~old);
    uint8_t* cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0x338)));
    uint8_t* end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0x33c)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 140);
        invoke(item, slot);
        cur += 4;
    }
}

// 4037: update child positions and broadcast refresh. Partial model: original
// computes float parameters and calls child vtable slots 0x60/0x64/0xa4.
inline void rg_4037_update_children(void* obj, const void* src,
                                   void (*call_slot)(void*, std::size_t, float)) {
    if (!obj || !src) return;
    detail::wf32(obj, 0x10, detail::f32(src, 0) - detail::f32(obj, 4));
    detail::wf32(obj, 0x14, detail::f32(src, 4) - detail::f32(obj, 8));
    if (detail::i32(obj, 0x80) == detail::i32(obj, 0x84)) return;
    const int32_t* children = reinterpret_cast<const int32_t*>(static_cast<uint8_t*>(obj) + 0x80);
    const int32_t* end = reinterpret_cast<const int32_t*>(static_cast<uint8_t*>(obj) + 0x84);
    for (const int32_t* it = children; it != end; ++it) {
        if (!*it) continue;
        void* child = reinterpret_cast<void*>(*it);
        const float a = detail::f32(child, 0x78);
        const float b = detail::f32(child, 0x7c);
        if (call_slot) {
            call_slot(child, 0x60, a);
            call_slot(child, 0x64, b);
            call_slot(child, 0xa4, 0.0f);
        }
    }
}

// 4041: dispatch a temporary event to children. Partial model: original builds
// a stack temporary and calls vtable slots 0x90/0x88.
inline void rg_4041_dispatch_temp_event(void* obj, void* child, void* tmp,
                                       void (*call_slot)(void*, void*, void*, int32_t)) {
    if (!obj) return;
    if (!child) {
        if (call_slot) call_slot(obj, nullptr, tmp, 0);
    }
    const int32_t* children = reinterpret_cast<const int32_t*>(static_cast<uint8_t*>(obj) + 0x80);
    const int32_t* end = reinterpret_cast<const int32_t*>(static_cast<uint8_t*>(obj) + 0x84);
    for (const int32_t* it = children; it != end; ++it) {
        if (*it && call_slot) call_slot(reinterpret_cast<void*>(*it), child, tmp, 0);
    }
}

// 4052: optional vtable +420 notify on obj-4 when byte +752 is zero, then
// dispatch two pointer ranges (+832/+836, then +820/+824) through each child's
// vtable slot +12; the callback receives the selected table index.
inline void rg_4052_dispatch_two_lists(uint8_t* obj, int32_t a, float f, int32_t,
                                       void (*notify)(void* receiver, uint32_t table_index),
                                       void (*invoke)(void* item, int32_t a, float f,
                                                      uint32_t table_index)) {
    if (!obj) return;
    if (detail::u8(obj, 752) == 0 && notify) {
        uint8_t* self = obj - 4;
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(self, 0)));
        notify(self, detail::u32(vtable, 420));
    }
    if (!invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 832)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 836)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        invoke(item, a, f, detail::u32(vtable, 12));
        cur += 4;
    }
    cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 820)));
    end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 824)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        invoke(item, a, f, detail::u32(vtable, 12));
        cur += 4;
    }
}

// 4342: pure store of param2 at offset 8 of param1.
inline void rg_4342_store_offset8(void* obj, int32_t value) {
    if (!obj) return;
    detail::wi32(obj, 8, value);
}

// 4493: lazy cached float lookup. Sync path: target=*(u32*)(obj+124); if
// target==0 return 0.0f; cache=*(f32*)(obj+164); if cache != 0.0f return cache
// (including NaN, which is != 0); otherwise vtable=*(u32*)target,
// tableIndex=*(u32*)(vtable+16), result=call_indirect type1(target, tableIndex)
// (i32 result), return (float)(int32_t)result.
using rg_4493_invoke_fn = int32_t (*)(uint32_t target, int32_t table_index);
inline float rg_4493_cached_float_or_call(void* obj,
                                          rg_4493_invoke_fn call_slot) {
    if (!obj) return 0.0f;
    const uint32_t target = detail::u32(obj, 124);
    if (target == 0) return 0.0f;
    const float cache = detail::f32(obj, 164);
    if (cache != 0.0f) return cache;
    if (!call_slot) return 0.0f;
    const uint32_t vtable = detail::u32(detail::ptr_from_u32(target), 0);
    const uint32_t index = detail::u32(detail::ptr_from_u32(vtable), 16);
    const int32_t result = call_slot(target, static_cast<int32_t>(index));
    return static_cast<float>(result);
}

// 4579: lazy cached float at obj+0xa8. Sync path:
// target=*(u32*)(obj+0x80); target==0 -> 0.0f; cache=*(f32*)(obj+168);
// cache!=0 (incl. NaN) -> cache; else tableIndex=*(u32*)(*(u32*)target+16),
// result=call_indirect type1(target, tableIndex) i32, return (float)result.
using rg_4579_invoke_fn = int32_t (*)(uint32_t target, int32_t table_index);
inline float rg_4579_cached_float_0xa8(void* obj, rg_4579_invoke_fn call_slot) {
    if (!obj) return 0.0f;
    const uint32_t target = detail::u32(obj, 0x80);
    if (target == 0) return 0.0f;
    const float cache = detail::f32(obj, 0xa8);
    if (cache != 0.0f) return cache;
    if (!call_slot) return 0.0f;
    const uint32_t vtable = detail::u32(detail::ptr_from_u32(target), 0);
    const uint32_t index = detail::u32(detail::ptr_from_u32(vtable), 16);
    const int32_t result = call_slot(target, static_cast<int32_t>(index));
    return static_cast<float>(result);
}

// 4644: allocate 0x4c bytes, invoke a fixed callback, and store the pointer
// pair. Partial model: original uses operator_new + invoke_iii; caller
// supplies the alloc and invoke targets.
inline int32_t rg_4644_alloc_invoke_store(void* out, int32_t arg,
                                          void* (*alloc)(std::size_t),
                                          void (*invoke)(void*, void*)) {
    if (!out) return 0;
    void* p = alloc ? alloc(0x4c) : std::calloc(0x4c, 1);
    if (!p) return 0;
    if (invoke) invoke(p, reinterpret_cast<void*>(arg));
    detail::store_at<void*>(out, 0, p);
    detail::store_at<void*>(out, static_cast<std::size_t>(sizeof(void*)), p);
    return reinterpret_cast<int32_t>(out);
}

// 2095: copy source header fields and apply both layout passes.
// WAT 2095 calls 1272(obj, src, 0) then 1272(obj, src, 1); the two
// layout-transform passes are supplied by the caller as a callback.
using rg_2095_call1272_fn = void (*)(void* obj, const void* src, int32_t index);
inline void rg_2095_apply_ui_layout_source_pair(void* obj, const void* src,
                                                 rg_2095_call1272_fn call1272) {
    detail::store_at<int32_t>(obj, 24, detail::i32(src, 20));
    detail::store_at<int32_t>(obj, 4, detail::i32(src, 0));
    if (call1272) {
        call1272(obj, src, 0);
        call1272(obj, src, 1);
    }
}

} // namespace runtime_w2_a
} // namespace artemis
