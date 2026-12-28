// runtime_gap_b.hpp — Wave-2 runtime-B gap remediation (header-only, C++17).
//
// Scope: coverage-r1 backlog rows with module=runtime and id > 4070 (219 rows).
// Each helper mirrors the observable behaviour of the original WAT function
// with the same id (byte offsets match `i32.load/store offset=N` in
// openspec/tools/wasm-work/source-r3/wat/<id>.wat).
//
// Standalone: no dependencies beyond the C++17 standard library.
// Nothing here is runtime-verified; logic follows the WAT evidence only.
// Names are prefixed `rg_<id>_` to avoid collisions.

#ifndef ARTEMIS_RUNTIME_GAP_B_HPP
#define ARTEMIS_RUNTIME_GAP_B_HPP

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace artemis {
namespace runtime_gap_b {

// ---------------------------------------------------------------------------
// Direct raw-object accessors (offsets relative to obj).
// ---------------------------------------------------------------------------

inline int32_t rg_4129_read_u8_off64(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(obj) + 64));
}

inline int32_t rg_4130_subobj_addr_off24(const void* obj) {
    return reinterpret_cast<int32_t>(
        reinterpret_cast<const int8_t*>(obj) + 24);
}

inline int32_t rg_4131_subobj_addr_off12(const void* obj) {
    return reinterpret_cast<int32_t>(
        reinterpret_cast<const int8_t*>(obj) + 12);
}

// 4134: CRenderedFontFile/Open assert-false landing (call 13; unreachable).
template <typename Fn>
inline void rg_4134_font_assert_false(Fn&& hook) {
    hook(133390, 131425, 33, 128352);
    std::abort();
}

// 4135: CRenderedFontFile constructor assert-false stub (no such C++ class).
inline void rg_4135_constructor_assert_false_stub() { std::abort(); }

// 4143: pure lookup over 8-byte (key,val) table; returns val+1 or 0.
inline int32_t rg_4143_lookup_incremented_u16(const int32_t* table, int32_t count,
                                              int32_t key) {
    if (!table || count <= 0) return 0;
    int32_t lo = 0, hi = count - 1;
    while (lo <= hi) {
        int32_t mid = lo + ((hi - lo) >> 1);
        int32_t k = table[mid * 2];
        if (k == key) return table[mid * 2 + 1] + 1;
        if (k < key)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

// 4145: global config object init hook (calls 1144 with fixed global addrs).
template <typename Fn>
inline void rg_4145_forward_globals_init_hook(Fn&& hook) {
    hook(833736, 833740);
}

// 4152: snapshot object +0x128/+0x12c into +0x10/+0x14.
inline void rg_4152_cache_field_pair_128_12c(void* obj) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[4] = o[74];   // +0x128 -> +0x10
    o[5] = o[75];   // +0x12c -> +0x14
}

// 4173: CMja +0x44 float nonzero test (1/0).
inline int32_t rg_4173_is_field_0x44_nonzero(const void* obj) {
    float v = *reinterpret_cast<const float*>(
        reinterpret_cast<const int8_t*>(obj) + 68);
    return v != 0.0f ? 1 : 0;
}

// 4175: malloc(param2) thin wrapper, param1 ignored.
template <typename AllocFn>
inline void* rg_4175_memory_management(AllocFn&& alloc, int32_t /*unused*/,
                                       int32_t n) {
    return alloc(static_cast<size_t>(n));
}

// 4183: drop first two args, swap last two, forward to 411.
template <typename Fn>
inline int32_t rg_4183_swap_args_forward(Fn&& fn, int32_t a, int32_t b,
                                         int32_t c, int32_t d) {
    return fn(d, c);
}

inline void rg_4186_clink_zero_0x99(void* obj) {  // +0x99 = 153
    *reinterpret_cast<uint8_t*>(reinterpret_cast<int8_t*>(obj) + 153) = 0;
}
inline void rg_4187_clink_set1_0x99(void* obj) {
    *reinterpret_cast<uint8_t*>(reinterpret_cast<int8_t*>(obj) + 153) = 1;
}
inline void rg_4188_clink_set1_0x98(void* obj) {
    *reinterpret_cast<uint8_t*>(reinterpret_cast<int8_t*>(obj) + 152) = 1;
}

inline int32_t rg_4209_field_getter_0x84(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 132);
}

inline void rg_4240_field_setter_0x64(void* obj, int32_t v) {
    *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 100) = v;
}
inline int32_t rg_4243_field_getter_0x64(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 100);
}
inline int32_t rg_4244_field_getter_stride12(const void* obj) {
    const int32_t* o = reinterpret_cast<const int32_t*>(obj);
    return reinterpret_cast<int32_t>(
        reinterpret_cast<const int8_t*>(o + 17) + 32);  // obj[17] + 32
}
inline int32_t rg_4245_field_getter_stride12_off40(const void* obj) {
    const int32_t* o = reinterpret_cast<const int32_t*>(obj);
    return reinterpret_cast<int32_t>(
        reinterpret_cast<const int8_t*>(o + 16) + 32);  // obj[16] + 32
}

// 4247: copy two fields of the 8-byte slot record (base = slot + obj[15]*8):
// [base] = [base+16]; obj[1] = *(slot+20); if obj[1] != 0 increment it.
inline void rg_4247_copy_two_fields_refcount(void* obj, int32_t slot) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    int8_t* base = reinterpret_cast<int8_t*>(slot) + (o[15] << 3);
    *reinterpret_cast<int32_t*>(base) =
        *reinterpret_cast<int32_t*>(base + 16);
    o[1] = *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(slot) + 20);
    if (o[1] != 0) o[1] += 1;
}

// 4358: throw invalid operation: hook, store -1, hook, abort.
template <typename Fn, typename Gn>
inline void rg_4358_throw_invalid_operation(Fn&& hook_throw, Gn&& hook_mark) {
    int32_t r = hook_throw(4);
    r = -1;
    hook_mark(r, 0);
    std::abort();
}

// 4360: GetSupportedSuffix assertion landing (call 13; unreachable).
template <typename Fn>
inline void rg_4360_stub_or_assertion(Fn&& hook) {
    hook(133390, 131298, 22, 115180);
    std::abort();
}

inline int32_t rg_4375_field_getter_u8_off8(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(obj) + 8));
}

// ---------------------------------------------------------------------------
// TRect<int> / TRect<float> bound setters (flag==0 -> derive other bound).
// ---------------------------------------------------------------------------

inline void rg_4441_set_height_derive_bottom(void* obj, int32_t h) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[4] = h;
    o[6] = o[2] + h - 1;
}
inline void rg_4442_set_width_derive_right(void* obj, int32_t w) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[3] = w;
    o[5] = o[1] + w - 1;
}
inline void rg_4443_set_bottom_adjust(void* obj, int32_t b, int32_t flag) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[6] = b;
    if (flag == 0) {
        o[4] = (b + 1) - o[2];
        return;
    }
    o[2] = (b + 1) - o[4];
}
inline void rg_4444_set_right_adjust(void* obj, int32_t r, int32_t flag) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[5] = r;
    if (flag == 0) {
        o[3] = (r + 1) - o[1];
        return;
    }
    o[1] = (r + 1) - o[3];
}
inline void rg_4445_set_top_adjust(void* obj, int32_t t, int32_t flag) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[2] = t;
    if (flag == 0) {
        o[4] = o[6] - t + 1;
        return;
    }
    o[6] = o[4] + t - 1;
}
inline void rg_4446_set_left_adjust(void* obj, int32_t l, int32_t flag) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[1] = l;
    if (flag == 0) {
        o[3] = o[5] - l + 1;
        return;
    }
    o[5] = o[3] + l - 1;
}

inline int32_t rg_4451_field_product_0xc_0x10(const void* obj) {
    const int32_t* o = reinterpret_cast<const int32_t*>(obj);
    return o[3] * o[4];
}
inline float rg_4462_get_float_product_0xc_0x10(const void* obj) {
    const float* o = reinterpret_cast<const float*>(obj);
    return o[3] * o[4];
}

inline void rg_4452_set_float_0x10_derive_0x18(void* obj, float h) {
    float* o = reinterpret_cast<float*>(obj);
    o[4] = h;
    o[6] = o[2] + h - 1.0f;
}
inline void rg_4453_set_float_0xc_derive_0x14(void* obj, float w) {
    float* o = reinterpret_cast<float*>(obj);
    o[3] = w;
    o[5] = o[1] + w - 1.0f;
}
inline void rg_4454_set_max_y_update_top_or_height(void* obj, float y,
                                                  int32_t flag) {
    float* o = reinterpret_cast<float*>(obj);
    o[6] = y;
    if (flag == 0) {
        o[4] = y - o[2] + 1.0f;
        return;
    }
    o[2] = y - o[4] + 1.0f;
}
inline void rg_4455_set_max_x_update_left_or_width(void* obj, float x,
                                                  int32_t flag) {
    float* o = reinterpret_cast<float*>(obj);
    o[5] = x;
    if (flag == 0) {
        o[3] = x - o[1] + 1.0f;
        return;
    }
    o[1] = x - o[3] + 1.0f;
}
inline void rg_4456_set_y_update_max_y_or_height(void* obj, float y,
                                                int32_t flag) {
    float* o = reinterpret_cast<float*>(obj);
    o[2] = y;
    if (flag == 0) {
        o[4] = o[6] - y + 1.0f;
        return;
    }
    o[6] = o[4] + y - 1.0f;
}
inline void rg_4457_set_x_update_max_x_or_width(void* obj, float x,
                                                int32_t flag) {
    float* o = reinterpret_cast<float*>(obj);
    o[1] = x;
    if (flag == 0) {
        o[3] = o[5] - x + 1.0f;
        return;
    }
    o[5] = o[3] + x - 1.0f;
}

inline void rg_4463_set_float_offset_0x4(void* obj, float v) {
    *reinterpret_cast<float*>(reinterpret_cast<int8_t*>(obj) + 4) = v;
}

// ---------------------------------------------------------------------------
// "adjusted this" pattern: base = obj + *(int32_t*)(*obj + delta).
// ---------------------------------------------------------------------------

inline int8_t* rg_adj_base(const void* obj, int32_t delta) {
    const int8_t* o = reinterpret_cast<const int8_t*>(obj);
    int32_t vtbl = *reinterpret_cast<const int32_t*>(o);
    int32_t off = *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(vtbl) + delta);
    return const_cast<int8_t*>(o) + off;
}

inline void rg_4483_set_vbase_byte_and_dirty(void* obj, uint8_t v) {
    int8_t* b = rg_adj_base(obj, -132);
    if (b[38] != static_cast<int8_t>(v)) {
        b[38] = static_cast<int8_t>(v);
        *reinterpret_cast<int32_t*>(b + 40) |= 8;
    }
}

inline void rg_4488_set_byte_0x26_dirty8(void* obj, uint8_t v) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (o[38] != v) {
        o[38] = v;
        *reinterpret_cast<int32_t*>(o + 40) |= 8;
    }
}

inline void rg_4502_set_indexed_byte_flag(void* obj, int32_t idx, uint8_t v) {
    if (idx < 0 || idx > 5) return;
    reinterpret_cast<uint8_t*>(obj)[372 + idx] = v;
}
inline int32_t rg_4520_get_indexed_bool_flag(const void* obj, int32_t idx) {
    if (idx < 0 || idx > 5) return 0;
    return reinterpret_cast<const uint8_t*>(obj)[372 + idx] != 0 ? 1 : 0;
}

inline void rg_4506_set_byte_field_f4(void* obj, uint8_t v) {
    *reinterpret_cast<uint8_t*>(reinterpret_cast<int8_t*>(obj) + 244) = v;
}
inline void rg_4507_set_int_field_f0(void* obj, int32_t v) {
    *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 240) = v;
}
inline void rg_4508_set_pair_e8_ec_dirty4(void* obj, int32_t a, int32_t b) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    if (o[58] == a && o[59] == b) return;
    o[59] = b;
    o[58] = a;
    o[11] |= 4;
}
inline void rg_4512_set_int_c0_dirty4(void* obj, int32_t v) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    if (o[48] != v) {
        o[48] = v;
        o[11] |= 4;
    }
}
inline void rg_4513_set_byte_bd_dirty4(void* obj, uint8_t v) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (o[189] != v) {
        o[189] = v;
        *reinterpret_cast<int32_t*>(o + 44) |= 4;
    }
}
inline void rg_4514_set_byte_bc_dirty4(void* obj, uint8_t v) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (o[188] != v) {
        o[188] = v;
        *reinterpret_cast<int32_t*>(o + 44) |= 4;
    }
}
inline void rg_4515_set_object_field_b8_dirty32(void* obj, int32_t v) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    if (o[46] != v) {
        o[46] = v;
        o[11] |= 32;
    }
}
inline void rg_4516_set_object_field_b4_dirty_mask(void* obj, int32_t v) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    if (o[45] != v) {
        o[45] = v;
        o[11] |= (v == 3 ? 48 : 16);
    }
}

inline int32_t rg_4523_get_byte_0xf4(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(
            reinterpret_cast<const int8_t*>(obj) + 244)));
}
inline int32_t rg_4524_get_u32_0xf0(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 240);
}
inline void rg_4525_get_pair_0xe8_0xec(const void* obj, int32_t* out_a,
                                       int32_t* out_b) {
    const int32_t* o = reinterpret_cast<const int32_t*>(obj);
    *out_a = o[58];
    *out_b = o[59];
}
inline int32_t rg_4530_get_u32_0xc0(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 192);
}
inline int32_t rg_4531_get_byte_0xbd(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(
            reinterpret_cast<const int8_t*>(obj) + 189)));
}
inline int32_t rg_4532_get_byte_0xbc(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(
            reinterpret_cast<const int8_t*>(obj) + 188)));
}
inline int32_t rg_4533_get_field_0xb8(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 184);
}
inline int32_t rg_4534_get_field_0xb4(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 180);
}

inline void rg_4538_clear_mask_0x34_from_0x28(void* obj) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    int32_t old = o[13];
    o[13] = 0;
    o[10] = o[10] & ~old;
}
inline void rg_4539_clear_flag_mask_via_vbase(void* obj) {
    int8_t* b = rg_adj_base(obj, -148);
    int32_t old = *reinterpret_cast<int32_t*>(b + 52);
    *reinterpret_cast<int32_t*>(b + 52) = 0;
    *reinterpret_cast<int32_t*>(b + 40) &= ~old;
}
inline void rg_4540_or_flags_at_offset_0x28(void* obj, int32_t v) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[10] = o[10] | v;
}
inline void rg_4541_or_flags_at_offset_0x28_via_vbase(void* obj, int32_t v) {
    int8_t* b = rg_adj_base(obj, -136);
    *reinterpret_cast<int32_t*>(b + 40) |= v;
}

inline void rg_4543_set_byte_0x25_dirty5(void* obj, uint8_t v) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (o[37] != v) {
        o[37] = v;
        *reinterpret_cast<int32_t*>(o + 40) |= 5;
    }
}
inline void rg_4544_set_byte_0x25_via_vbase_dirty5(void* obj, uint8_t v) {
    int8_t* b = rg_adj_base(obj, -128);
    if (b[37] != static_cast<int8_t>(v)) {
        b[37] = static_cast<int8_t>(v);
        *reinterpret_cast<int32_t*>(b + 40) |= 5;
    }
}
inline void rg_4545_set_byte_0x24_dirty5(void* obj, uint8_t v) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (o[36] != v) {
        o[36] = v;
        *reinterpret_cast<int32_t*>(o + 40) |= 5;
    }
}
inline void rg_4546_set_byte_0x24_via_table_dirty5(void* obj, uint8_t v) {
    int8_t* b = rg_adj_base(obj, -124);
    if (b[36] != static_cast<int8_t>(v)) {
        b[36] = static_cast<int8_t>(v);
        *reinterpret_cast<int32_t*>(b + 40) |= 5;
    }
}

inline void rg_4547_set_normalized_float_0x20_dirty5(void* obj, float ang) {
    int32_t n;
    if (ang < -2147483600.0f || ang > 2147483600.0f) {
        n = -2147483648;
    } else {
        n = static_cast<int32_t>(ang);
    }
    float r = static_cast<float>(n) - static_cast<float>(n - (n % 360));
    float* o = reinterpret_cast<float*>(obj);
    if (o[8] != r) {
        o[8] = r;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 5;
    }
}
inline void rg_4548_set_normalized_float_via_offset(void* obj, float ang) {
    int32_t n;
    if (ang < -2147483600.0f || ang > 2147483600.0f) {
        n = -2147483648;
    } else {
        n = static_cast<int32_t>(ang);
    }
    float r = static_cast<float>(n) - static_cast<float>(n - (n % 360));
    int8_t* b = rg_adj_base(obj, -120);
    float* o = reinterpret_cast<float*>(b);
    if (o[8] != r) {
        o[8] = r;
        *reinterpret_cast<int32_t*>(b + 40) |= 5;
    }
}

inline void rg_4549_set_float_0x1c_dirty5(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[7] != v) {
        o[7] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 5;
    }
}
inline void rg_4550_set_float_0x1c_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -116);
    float* o = reinterpret_cast<float*>(b);
    if (o[7] != v) {
        o[7] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 5;
    }
}
inline void rg_4551_set_float_0x18_dirty5(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[6] != v) {
        o[6] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 5;
    }
}
inline void rg_4552_set_float_0x18_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -112);
    float* o = reinterpret_cast<float*>(b);
    if (o[6] != v) {
        o[6] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 5;
    }
}
inline void rg_4553_set_float_0x14_dirty1(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[5] != v) {
        o[5] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 1;
    }
}
inline void rg_4554_set_float_0x14_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -108);
    float* o = reinterpret_cast<float*>(b);
    if (o[5] != v) {
        o[5] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 1;
    }
}
inline void rg_4555_set_float_0x10_dirty1(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[4] != v) {
        o[4] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 1;
    }
}
inline void rg_4556_set_float_0x10_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -104);
    float* o = reinterpret_cast<float*>(b);
    if (o[4] != v) {
        o[4] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 1;
    }
}
inline void rg_4557_set_float_0xc_dirty2(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[3] != v) {
        o[3] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 2;
    }
}
inline void rg_4558_set_float_0xc_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -100);
    float* o = reinterpret_cast<float*>(b);
    if (o[3] != v) {
        o[3] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 2;
    }
}
inline void rg_4559_set_float_0x8_dirty1(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[2] != v) {
        o[2] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 1;
    }
}
inline void rg_4560_set_float_0x8_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -96);
    float* o = reinterpret_cast<float*>(b);
    if (o[2] != v) {
        o[2] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 1;
    }
}
inline void rg_4561_set_float_0x4_dirty1(void* obj, float v) {
    float* o = reinterpret_cast<float*>(obj);
    if (o[1] != v) {
        o[1] = v;
        *reinterpret_cast<int32_t*>(reinterpret_cast<int8_t*>(obj) + 40) |= 1;
    }
}
inline void rg_4562_set_float_0x4_via_offset(void* obj, float v) {
    int8_t* b = rg_adj_base(obj, -92);
    float* o = reinterpret_cast<float*>(b);
    if (o[1] != v) {
        o[1] = v;
        *reinterpret_cast<int32_t*>(b + 40) |= 1;
    }
}

inline int32_t rg_4563_get_flags_gated_by_float_0xc(const void* obj) {
    int32_t flags = *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 40);
    int32_t masked = flags & -5;  // flags & (~4)
    if (masked == 0) return flags;
    float v = *reinterpret_cast<const float*>(
        reinterpret_cast<const int8_t*>(obj) + 12);
    return (v == 0.0f) ? flags : masked;
}
inline int32_t rg_4564_get_flags_gated_via_table(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -88);
    int32_t flags = *reinterpret_cast<const int32_t*>(b + 40);
    int32_t masked = flags & -5;
    if (masked == 0) return flags;
    float v = *reinterpret_cast<const float*>(b + 12);
    return (v == 0.0f) ? flags : masked;
}
inline int32_t rg_4565_get_byte_0x26(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(
            reinterpret_cast<const int8_t*>(obj) + 38)));
}
inline int32_t rg_4566_get_byte_0x26_via_table(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -84);
    return static_cast<int32_t>(static_cast<uint8_t>(b[38]));
}
inline int32_t rg_4567_get_byte_0x25(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(
            reinterpret_cast<const int8_t*>(obj) + 37)));
}
inline int32_t rg_4568_get_byte_0x25_via_vtable(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -80);
    return static_cast<int32_t>(static_cast<uint8_t>(b[37]));
}
inline int32_t rg_4569_get_u8_0x24(const void* obj) {
    return static_cast<int32_t>(static_cast<uint8_t>(
        *reinterpret_cast<const uint8_t*>(
            reinterpret_cast<const int8_t*>(obj) + 36)));
}
inline int32_t rg_4570_get_u8_0x24_via_object_offset(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -76);
    return static_cast<int32_t>(static_cast<uint8_t>(b[36]));
}
inline float rg_4571_get_f32_0x20(const void* obj) {
    return *reinterpret_cast<const float*>(
        reinterpret_cast<const int8_t*>(obj) + 32);
}
inline float rg_4572_get_f32_0x20_via_offset(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -72);
    return *reinterpret_cast<const float*>(b + 32);
}
inline float rg_4573_get_f32_0x1c(const void* obj) {
    return *reinterpret_cast<const float*>(
        reinterpret_cast<const int8_t*>(obj) + 28);
}
inline float rg_4574_get_f32_0x1c_via_offset(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -68);
    return *reinterpret_cast<const float*>(b + 28);
}
inline float rg_4575_get_float_0x18(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -64);
    return *reinterpret_cast<const float*>(b + 24);
}
inline float rg_4576_get_float_0x14(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -60);
    return *reinterpret_cast<const float*>(b + 20);
}
inline float rg_4577_get_float_0x10(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -56);
    return *reinterpret_cast<const float*>(b + 16);
}
inline float rg_4578_get_float_0xc(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -52);
    return *reinterpret_cast<const float*>(b + 12);
}
inline float rg_4583_get_adjusted_float_0x18(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -32);
    return *reinterpret_cast<const float*>(b + 8);
}
inline float rg_4584_get_adjusted_float_0x4(const void* obj) {
    const int8_t* b = rg_adj_base(obj, -28);
    return *reinterpret_cast<const float*>(b + 4);
}

inline void rg_4600_clear_first_word(void* obj) {
    *reinterpret_cast<int32_t*>(obj) = 0;
}
inline void rg_4602_set_vtable_zero_second(void* obj, int32_t vtable) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[1] = 0;
    o[0] = vtable;
}

inline void rg_4643_set_nested_quad_fields(int32_t* nested, int32_t a, int32_t b,
                                           int32_t c, int32_t d) {
    nested[9] = a;   // +0x24
    nested[10] = b;  // +0x28
    nested[11] = d;  // +0x2c
    nested[12] = c;  // +0x30
}

inline void rg_4836_init_three_words_and_zero(void* obj, int32_t a, int32_t b,
                                              int32_t c) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[0] = a;
    o[1] = b;
    o[2] = c;
    o[3] = 0;
}

inline int32_t rg_4839_read_int_offset_0x3c(const void* obj) {
    return *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(obj) + 60);
}

inline int32_t rg_4907_span_delta_div16(const void* obj) {
    const int32_t* o = reinterpret_cast<const int32_t*>(obj);
    return (o[2] - o[3]) >> 4;
}

// 4954: store link at +0x6c and copy param2+0x1c to +0x64.
inline void rg_4954_set_link_and_copy_field(void* obj, int32_t link,
                                            const void* src_obj) {
    int32_t* o = reinterpret_cast<int32_t*>(obj);
    o[27] = link;  // +0x6c
    o[25] = *reinterpret_cast<const int32_t*>(
        reinterpret_cast<const int8_t*>(src_obj) + 28);  // +0x1c -> +0x64
}

}  // namespace runtime_gap_b
}  // namespace artemis

#endif  // ARTEMIS_RUNTIME_GAP_B_HPP
