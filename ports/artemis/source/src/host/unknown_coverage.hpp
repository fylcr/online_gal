#pragma once

// Coverage remediation for the 67 "unknown" original-WASM candidates.
// Header-only, C++17, no external dependencies. These helpers model small
// standalone field accessors, constants, lookups, math and layout helpers.
// They are semantic models for review: not wired into the runtime and not
// runtime-verified. Wasm-side 32-bit pointer slots are represented either as
// host pointer fields (via memcpy) or explicit 32-bit values where the model
// operates on raw byte images.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace artemis {
namespace unknown_gap {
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
inline int32_t i32(const void* p, std::size_t off) {
    int32_t v = 0;
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}
inline void w8(void* p, std::size_t off, uint8_t v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}
inline void w16(void* p, std::size_t off, uint16_t v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}
inline void w32(void* p, std::size_t off, uint32_t v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}
template <class T>
inline T ptr_at(const void* p, std::size_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
    return v;
}

} // namespace detail

// 691: integer 2D vector normalized to about 0x4000. Partial model: algebraic
// normalization; original 565 hypot and 227 fixed-point divide paths are not
// reproduced bit-exactly, and zero magnitude leaves the output untouched.
inline void uq_691_normalize_vec2_to_0x4000(int32_t x, int32_t y, int16_t* out) {
    if (!out) return;
    const double d = std::sqrt(static_cast<double>(x) * static_cast<double>(x) +
                               static_cast<double>(y) * static_cast<double>(y));
    if (d == 0.0) return;
    const double nx = static_cast<double>(x) * 16384.0 / d;
    const double ny = static_cast<double>(y) * 16384.0 / d;
    out[0] = static_cast<int16_t>(std::llround(nx));
    out[1] = static_cast<int16_t>(std::llround(ny));
}

// 1828: compare 64-bit unsigned products a*d and b*c; zero operand paths
// return the sign-adjusted other operand exactly as in the WAT.
inline int32_t uq_1828_compare_cross_products_sign(int32_t a, int32_t b, int32_t c, int32_t d) {
    if (b == 0) return a < 0 ? -d : d;
    if (a == 0) return b < 0 ? -c : c;
    if (d == 0) return c < 0 ? -b : b;
    if (c == 0) return d < 0 ? a : -a;
    const uint64_t lhs = static_cast<uint64_t>(static_cast<uint32_t>(a)) * static_cast<uint32_t>(d);
    const uint64_t rhs = static_cast<uint64_t>(static_cast<uint32_t>(b)) * static_cast<uint32_t>(c);
    if (lhs > rhs) return 1;
    if (lhs < rhs) return -1;
    return 0;
}

// 1896: saturating 16-bit RGB565 histogram accumulation. Partial model: assumes
// caller supplies the 32-row quantization pointer table that the original
// reads via obj+0x484/+0x18; the object/global table binding itself is not wired.
inline void uq_1896_rgb565_histogram_accumulate(const uint8_t* const* lut32,
                                                const uint8_t* const* rows,
                                                uint32_t width,
                                                int32_t row_count) {
    if (!lut32 || !rows || width == 0 || row_count <= 0) return;
    for (int32_t row = 0; row < row_count; ++row) {
        const uint8_t* p = rows[row];
        if (!p) continue;
        for (uint32_t col = 0; col < width; ++col, p += 3) {
            const uint32_t r = p[0], g = p[1], b = p[2];
            const uint8_t* base = lut32[(r >> 3) & 0x1fu];
            if (!base) continue;
            const std::size_t off = (static_cast<std::size_t>((g >> 2) & 0x3fu) << 6) +
                                    (static_cast<std::size_t>((b >> 3) & 0x1fu) << 1);
            uint16_t cell = 0;
            std::memcpy(&cell, base + off, sizeof(cell));
            if (cell != 0xffffu) cell = static_cast<uint16_t>(cell + 1u);
            std::memcpy(const_cast<uint8_t*>(base) + off, &cell, sizeof(cell));
        }
    }
}

// 3029: constant global pointer-slot view (address 754548).
inline uint32_t uq_3029_get_global_ptr_b8374(uint32_t) { return 754548u; }

// 3081: copy nested object fields into output slots 4 and 5; returns 0.
inline int32_t uq_3081_cache_nested_object_fields(const void* out_obj, uint32_t) {
    if (!out_obj) return 0;
    const void* base = detail::ptr_at<const void*>(out_obj, 0);
    uint32_t v4 = 0;
    if (base) {
        const void* nested = detail::ptr_at<const void*>(base, 0x8c);
        if (nested) v4 = detail::u32(nested, 0x34);
        detail::w32(const_cast<void*>(out_obj), 0x14, detail::u32(base, 0x90));
    }
    detail::w32(const_cast<void*>(out_obj), 0x10, v4);
    return 0;
}

// 3101: initialize an output buffer view; clears on null offset or short length.
inline void uq_3101_init_buffer_view(void* out, uint32_t offset, int32_t length) {
    if (!out) return;
    if (offset == 0 || length < 3076) {
        detail::w32(out, 0, 0u);
        detail::w32(out, 4, 0u);
        detail::w32(out, 12, 0u);
        return;
    }
    detail::w32(out, 0, offset + 1032u);
    detail::w32(out, 4, static_cast<uint32_t>(length - 1032));
    detail::w32(out, 12, offset);
}

// 3193: constant global pointer-slot view (address 747456).
inline uint32_t uq_3193_get_global_ptr_b67c0(uint32_t) { return 747456u; }

// 3201: constant static table/metatable base view (address 741148).
inline uint32_t uq_3201_get_static_table_base(uint32_t) { return 741148u; }

// 3205: constant global pointer-slot view (address 793840).
inline uint32_t uq_3205_get_global_ptr_c1cf0(uint32_t) { return 793840u; }

// 3207: constant global pointer-slot address (793864, not its content).
inline uint32_t uq_3207_get_global_ptr_c1d08(uint32_t) { return 793864u; }

// 3378: destructor chain model. Partial: writes vtable and invokes three
// subobject destructor callbacks; concrete class/cleanup targets are not wired.
inline uint8_t* uq_3378_destructor_chain(uint8_t* obj,
                                         void (*dtor_a)(void*, uint32_t),
                                         void (*dtor_b)(void*, uint32_t)) {
    if (!obj) return nullptr;
    uint8_t* base = obj - 44;
    detail::w32(base, 0, 740540u);
    const uint32_t v1 = detail::u32(obj - 8, 0);
    if (dtor_a) dtor_a(obj - 12, v1);
    const uint32_t v2 = detail::u32(obj - 20, 0);
    if (dtor_a) dtor_a(obj - 24, v2);
    const uint32_t v3 = detail::u32(obj - 32, 0);
    if (dtor_b) dtor_b(obj - 36, v3);
    return base;
}

// 3457: indexed int read from the array pointer stored at +0x1a4 (no bounds check).
inline uint32_t uq_3457_get_indexed_i32(const void* obj, uint32_t index) {
    if (!obj) return 0;
    const uint8_t* arr = detail::ptr_at<const uint8_t*>(obj, 0x1a4);
    if (!arr) return 0;
    return detail::u32(arr, static_cast<std::size_t>(index) * 4u);
}

// 3469: scan forward from *cursor+1 in a bounded uint16 window for a nonzero value.
inline uint32_t uq_3469_find_next_nonzero_u16(const void* obj, uint32_t* cursor) {
    if (!obj || !cursor) return 0;
    uint32_t cand = *cursor + 1u;
    const uint32_t start = detail::u32(obj, 0x10);
    if (cand < start) cand = start;
    const uint32_t end = start + detail::u32(obj, 0x14);
    if (cand < end) {
        const uint16_t* data = detail::ptr_at<const uint16_t*>(obj, 0x18);
        if (data) {
            while (cand < end) {
                const uint16_t v = data[cand];
                if (v != 0) {
                    *cursor = cand;
                    return v;
                }
                ++cand;
            }
        }
    }
    *cursor = 0;
    return 0;
}

// 3473: bounded uint16 read in [start, start+length), else 0.
inline uint32_t uq_3473_get_u16_in_range(const void* obj, uint32_t index) {
    if (!obj) return 0;
    uint32_t result = 0;
    const uint32_t start = detail::u32(obj, 0x10);
    if (start <= index) {
        const uint32_t end = start + detail::u32(obj, 0x14);
        if (index < end) {
            const uint16_t* data = detail::ptr_at<const uint16_t*>(obj, 0x18);
            if (data) result = data[index];
        }
    }
    return result;
}

// 3480: clear 12 bytes at offset +0x10.
inline void uq_3480_clear_12_bytes(void* obj) {
    if (!obj) return;
    std::memset(static_cast<uint8_t*>(obj) + 0x10, 0, 12);
}

// 3483: copy span fields from *obj (+0x178/+0x17c/+0x180) into out slots 4..6.
inline int32_t uq_3483_init_span_from_context_178(const void* out_obj) {
    if (!out_obj) return 0;
    const void* ctx = detail::ptr_at<const void*>(out_obj, 0);
    if (!ctx) return 0;
    const uint32_t a = detail::u32(ctx, 0x178);
    const uint32_t b = detail::u32(ctx, 0x17c);
    const uint32_t c = detail::u32(ctx, 0x180);
    detail::w32(const_cast<void*>(out_obj), 0x10, a);
    detail::w32(const_cast<void*>(out_obj), 0x14, b - a);
    detail::w32(const_cast<void*>(out_obj), 0x18, c);
    return 0;
}

// 3494: fill output slots 4..7 from object/subobject fields.
inline int32_t uq_3494_fill_output_fields_variant_1c(const void* out_obj) {
    if (!out_obj) return 0;
    const void* ctx = detail::ptr_at<const void*>(out_obj, 0);
    if (!ctx) return 0;
    const void* sub = detail::ptr_at<const void*>(ctx, 0x1e4);
    detail::w32(const_cast<void*>(out_obj), 0x18, detail::u32(ctx, 0x1a0));
    detail::w32(const_cast<void*>(out_obj), 0x1c, detail::u32(ctx, 0x1a4));
    if (sub) {
        detail::w32(const_cast<void*>(out_obj), 0x14, detail::u32(sub, 0x14));
        detail::w32(const_cast<void*>(out_obj), 0x10, detail::u32(sub, 0x1c));
    }
    return 0;
}

// 3504/3514 shared code-name table view: +0x10 uint16 map, +0x14 wasm function
// table index (modeled by resolve_name callback), +0x18 count, +0x1c char* array.
struct uq_code_name_table {
    const uint16_t* code_map;
    uint32_t name_count;
    const char* const* names;
};

// 3504: scan codes from *cursor+1..0xff for a non-zero name index match.
// Partial: indirect resolve callback is explicit; Asyncify resume is not modeled.
inline int32_t uq_3504_find_code_by_name_next(const void* obj, uint32_t* cursor,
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
            if (!entry) continue;
            if (std::strcmp(entry, candidate) == 0 && i != 0) {
                *cursor = code;
                return static_cast<int32_t>(i);
            }
        }
    }
}

// 3514: map code (<=0xff) through the uint16 table and resolve its name index.
// Partial: resolve callback and strcmp over the name array are explicit.
inline int32_t uq_3514_lookup_code_name_index(const void* obj, uint32_t code,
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

// 3524: clear 16 bytes at offset +0x10 (slots 4..7).
inline void uq_3524_clear_output_fields_10_1f(void* obj) {
    if (!obj) return;
    std::memset(static_cast<uint8_t*>(obj) + 0x10, 0, 16);
}

// 3535: fill output slots 4..7 from object/subobject fields (variant 0x18).
inline int32_t uq_3535_fill_output_fields_variant_18(const void* out_obj) {
    if (!out_obj) return 0;
    const void* ctx = detail::ptr_at<const void*>(out_obj, 0);
    if (!ctx) return 0;
    const void* sub = detail::ptr_at<const void*>(ctx, 0x1e4);
    detail::w32(const_cast<void*>(out_obj), 0x18, detail::u32(ctx, 0x1a0));
    detail::w32(const_cast<void*>(out_obj), 0x1c, detail::u32(ctx, 0x1a4));
    if (sub) {
        detail::w32(const_cast<void*>(out_obj), 0x14, detail::u32(sub, 0x14));
        detail::w32(const_cast<void*>(out_obj), 0x10, detail::u32(sub, 0x18));
    }
    return 0;
}

// 3709: store the same pair of values into two offset pairs.
inline void uq_3709_store_pair_fields(void* obj, uint32_t a, uint32_t b) {
    if (!obj) return;
    detail::w32(obj, 0x24, b);
    detail::w32(obj, 0x20, a);
    detail::w32(obj, 0x0c, b);
    detail::w32(obj, 0x08, a);
}

// 3718: read 32-bit field at +0x30.
inline uint32_t uq_3718_get_field_0x30(const void* obj) {
    return obj ? detail::u32(obj, 0x30) : 0;
}

// 3719: conditional indirect call then select +0x28/+0x2c field by byte 0x3d.
// Partial: indirect dispatch is a callback; Asyncify save/restore is not modeled.
inline uint32_t uq_3719_get_conditional_field_0x28_0x2c(void* obj, void (*dispatch)(void*)) {
    if (!obj) return 0;
    if (detail::u8(obj, 0x3c) == 0 && dispatch) dispatch(obj);
    return detail::u32(obj, detail::u8(obj, 0x3d) != 0 ? 0x2c : 0x28);
}

// 3720: clear byte at +0x3d.
inline void uq_3720_clear_flag_0x3d(void* obj) {
    if (obj) detail::w8(obj, 0x3d, 0);
}

// 3721: clear byte at +0x3c when bit0 of byte at +0x14 is clear.
inline void uq_3721_clear_flag_0x3c_if_bit0_clear(void* obj) {
    if (obj && (detail::u8(obj, 0x14) & 1u) == 0) detail::w8(obj, 0x3c, 0);
}

// 3722: (field 0x24 * field 0x20) * (field 0x10 ? 4 : 1), wrapping 32-bit.
inline uint32_t uq_3722_compute_field_product_with_multiplier(const void* obj) {
    if (!obj) return 0;
    const uint32_t prod = detail::u32(obj, 0x24) * detail::u32(obj, 0x20);
    const uint32_t mul = detail::u32(obj, 0x10) != 0 ? 4u : 1u;
    return prod * mul;
}

// 3723: field 0x20 * (field 0x10 ? 4 : 1), wrapping 32-bit.
inline uint32_t uq_3723_get_scaled_field_0x20(const void* obj) {
    if (!obj) return 0;
    const uint32_t mul = detail::u32(obj, 0x10) != 0 ? 4u : 1u;
    return detail::u32(obj, 0x20) * mul;
}

// 3724: read 32-bit field at +0x24.
inline uint32_t uq_3724_get_field_0x24(const void* obj) {
    return obj ? detail::u32(obj, 0x24) : 0;
}

// 3725: read 32-bit field at +0x20.
inline uint32_t uq_3725_get_field_0x20(const void* obj) {
    return obj ? detail::u32(obj, 0x20) : 0;
}

// 3729: index address by type 0 (base + idx*stride) or type 1/2
// (base + idx*stride*4); null base or other type returns null.
inline uint8_t* uq_3729_index_address_by_type(const void* obj, uint32_t index) {
    if (!obj) return nullptr;
    uint8_t* base = detail::ptr_at<uint8_t*>(obj, 4);
    if (!base) return nullptr;
    const uint32_t type = detail::u32(obj, 0x10);
    const uint32_t stride = detail::u32(obj, 0x20);
    if (type == 0) {
        return base + static_cast<std::size_t>(index) * stride;
    }
    if (type == 1 || type == 2) {
        return base + static_cast<std::size_t>(index) * stride * 4u;
    }
    return nullptr;
}

// 3746: read 32-bit element index from array pointer stored at +0x30.
inline uint32_t uq_3746_get_element_at_offset_0x30(const void* obj, uint32_t index) {
    if (!obj) return 0;
    const uint8_t* base = detail::ptr_at<const uint8_t*>(obj, 0x30);
    if (!base) return 0;
    return detail::u32(base, static_cast<std::size_t>(index) * 4u);
}

// 3755: store 32-bit field at +0x48.
inline void uq_3755_set_field_0x48(void* obj, uint32_t value) {
    if (obj) detail::w32(obj, 0x48, value);
}

// 3756: read 32-bit field at +0x48.
inline uint32_t uq_3756_get_field_0x48(const void* obj) {
    return obj ? detail::u32(obj, 0x48) : 0;
}

// 3791: zero-extended uint16 read at +0x16.
inline uint32_t uq_3791_get_ushort_0x16(const void* obj) {
    return obj ? detail::u16(obj, 0x16) : 0;
}

// 3792: zero-extended uint16 read at +0x14.
inline uint32_t uq_3792_get_u16_at_offset_0x14(const void* obj) {
    return obj ? detail::u16(obj, 0x14) : 0;
}

// 3804: read 32-bit field at +0x34.
inline uint32_t uq_3804_get_u32_at_offset_0x34(const void* obj) {
    return obj ? detail::u32(obj, 0x34) : 0;
}

// 3805: zero-extended uint16 read at +0x30.
inline uint32_t uq_3805_get_u16_field_at_0x30(const void* obj) {
    return obj ? detail::u16(obj, 0x30) : 0;
}

// 3806: constant 0x10 result.
inline uint32_t uq_3806_constant_0x10(uint32_t) { return 0x10u; }

// 3807: read 32-bit field at +0x2c.
inline uint32_t uq_3807_get_u32_field_at_0x2c(const void* obj) {
    return obj ? detail::u32(obj, 0x2c) : 0;
}

// 4385/4396: zero output slot, return 0x51 on null input, else call 667 with
// table base 0x51600 (4385) or 0x51607 (4396). Partial: callback 667 explicit.
template <class Call667>
inline int32_t uq_4385_checked_output_667(int32_t input, int32_t* out, int32_t arg4, Call667&& call667) {
    if (out) *out = 0;
    if (input == 0) return 0x51;
    return call667(input, 333312, arg4);
}
template <class Call667>
inline int32_t uq_4396_checked_output_667(int32_t input, int32_t* out, int32_t arg4, Call667&& call667) {
    if (out) *out = 0;
    if (input == 0) return 0x51;
    return call667(input, 333319, arg4);
}

// 4644: allocate 0x4c bytes, invoke init callback, and store the same 32-bit
// allocation address into out[0] and out[1]. Partial: allocator/init/free
// callbacks are explicit; original fixed callback and exception resume unwired.
template <class Alloc, class Init>
inline void* uq_4644_allocate_invoke_store_pair(void* out_pair, uint32_t param2,
                                                Alloc&& alloc, Init&& init,
                                                void (*release)(void*)) {
    if (!out_pair) return nullptr;
    void* p = alloc(0x4c);
    if (!p) return nullptr;
    try {
        init(p, param2);
    } catch (...) {
        if (release) release(p);
        throw;
    }
    const uint32_t addr = static_cast<uint32_t>(reinterpret_cast<std::uintptr_t>(p));
    detail::w32(out_pair, 0, addr);
    detail::w32(out_pair, 4, addr);
    return out_pair;
}

} // namespace unknown_gap
} // namespace artemis
