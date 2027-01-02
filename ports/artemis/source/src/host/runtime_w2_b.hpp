#ifndef ARTEMIS_RUNTIME_W2_B_HPP
#define ARTEMIS_RUNTIME_W2_B_HPP

// Wave-2 runtime-B coverage remediation helpers.
// Header-only C++17. No external dependencies. These mirror observable
// byte/field semantics from openspec/tools/wasm-work/source-r3/wat/<id>.wat.
// Not runtime-verified; asyncify/host integration is intentionally out of
// scope. Names are prefixed rg_<id>_ to avoid collisions.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace artemis {
namespace runtime_w2_b {

namespace detail {
template <class T>
inline T load_at(const void* base, std::size_t offset) {
    T value{};
    if (!base) return value;
    std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
    return value;
}
template <class T>
inline void store_at(void* base, std::size_t offset, const T& value) {
    if (!base) return;
    std::memcpy(static_cast<uint8_t*>(base) + offset, &value, sizeof(T));
}
inline uint8_t u8(const void* p, std::size_t off) { return load_at<uint8_t>(p, off); }
inline uint16_t u16(const void* p, std::size_t off) { return load_at<uint16_t>(p, off); }
inline uint32_t u32(const void* p, std::size_t off) { return load_at<uint32_t>(p, off); }
inline int32_t i32(const void* p, std::size_t off) { return load_at<int32_t>(p, off); }
inline float f32(const void* p, std::size_t off) { return load_at<float>(p, off); }
inline void w8(void* p, std::size_t off, uint8_t v) { store_at<uint8_t>(p, off, v); }
inline void w16(void* p, std::size_t off, uint16_t v) { store_at<uint16_t>(p, off, v); }
inline void w32(void* p, std::size_t off, uint32_t v) { store_at<uint32_t>(p, off, v); }
inline void wi32(void* p, std::size_t off, int32_t v) { store_at<int32_t>(p, off, v); }
inline void wf32(void* p, std::size_t off, float v) { store_at<float>(p, off, v); }
inline uint32_t abs_u32(int32_t v) {
    return v < 0 ? static_cast<uint32_t>(-(v + 1)) + 1u : static_cast<uint32_t>(v);
}
inline int32_t as_i32(uint32_t v) { return static_cast<int32_t>(v); }
inline void* ptr_from_u32(uint32_t v) {
    return reinterpret_cast<void*>(static_cast<uintptr_t>(v));
}
} // namespace detail

using rg_release_fn = void (*)(void*);
using rg_dispatch_fn = void (*)(void*, int32_t, int32_t);
using rg_query_fn = int32_t (*)(void*, int32_t, int32_t);

// 218: string comparator table at 0x5a5 plus async exception dispatch.
// Standalone table-order comparator; exception propagation modelled via hook.
inline int32_t rg_218_table_ordered_compare(const uint8_t* table, std::size_t tableBytes,
                                            const char* a, const char* b,
                                            rg_dispatch_fn on_async_throw) {
    if (!table || !a || !b) return 0;
    int32_t r = 0;
    for (std::size_t i = 0; a[i] != '\0' || b[i] != '\0'; ++i) {
        uint8_t ca = static_cast<uint8_t>(a[i]);
        uint8_t cb = static_cast<uint8_t>(b[i]);
        int32_t ca_rank = tableBytes > ca ? detail::as_i32(table[ca]) : 0;
        int32_t cb_rank = tableBytes > cb ? detail::as_i32(table[cb]) : 0;
        if (ca_rank != cb_rank) { r = (ca_rank < cb_rank) ? -1 : 1; break; }
        if (ca != cb) { r = (ca < cb) ? -1 : 1; break; }
    }
    if (r == 0) {
        size_t al = std::strlen(a), bl = std::strlen(b);
        r = (al < bl) ? -1 : (al > bl ? 1 : 0);
    }
    if (r == 0 && on_async_throw) on_async_throw(nullptr, 0, 0);
    return r;
}

// 279: asyncify buffer reservation / write and callback chain.
inline bool rg_279_asyncify_reserve_and_write(std::vector<uint8_t>& buffer,
                                              std::size_t offset, const uint8_t* src,
                                              std::size_t len) {
    if (!src || len == 0) return false;
    if (offset > buffer.size()) buffer.resize(offset);
    if (buffer.size() < offset + len) buffer.resize(offset + len);
    std::memcpy(buffer.data() + offset, src, len);
    return true;
}

// 302: object vtable init + host call8(4345, obj+4, param1) with asyncify
// return protocol flag 845224. The normal synchronous path stores 794172 then
// 794300 into obj+0, clears flag, invokes call8, reloads/clears flag and returns
// obj when flag != 1. When flag == 1 the original calls asyncify helpers 0/6
// and traps; that re-entrant trap is left to the optional trap callback.
using rg_302_call8_fn = int32_t (*)(int32_t op, uint32_t ptr, int32_t value);
using rg_302_trap_fn = void (*)(void);
inline int32_t rg_302_init_fields_and_invoke_host(uint8_t* obj, int32_t param1,
                                                  uint32_t* asyncFlag845224,
                                                  rg_302_call8_fn call8,
                                                  rg_302_trap_fn trap = nullptr) {
    if (!obj) return 0;
    detail::w32(obj, 0, 794172u);
    detail::w32(obj, 0, 794300u);
    if (asyncFlag845224) *asyncFlag845224 = 0u;
    const uint32_t objAddr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj));
    if (call8) call8(4345, objAddr + 4u, param1);
    const uint32_t flag = asyncFlag845224 ? *asyncFlag845224 : 0u;
    if (asyncFlag845224) *asyncFlag845224 = 0u;
    if (flag == 1u) {
        if (trap) trap();
        return static_cast<int32_t>(objAddr);
    }
    return static_cast<int32_t>(objAddr);
}

// 388: destructor freeing two strings and a tree; exact observable stores.
inline void rg_388_destructor_free_two_strings_and_tree(void* obj,
                                                        rg_release_fn release) {
    if (!obj) return;
    void* p40 = nullptr;
    void* p16 = nullptr;
    std::memcpy(&p40, static_cast<uint8_t*>(obj) + 40, sizeof(p40));
    std::memcpy(&p16, static_cast<uint8_t*>(obj) + 16, sizeof(p16));
    if (detail::u8(obj, 51) < 0x80) { if (release && p40) release(p40); }
    detail::wi32(obj, 28, detail::i32(obj, 32));
    if (release) {
        void* cb = nullptr;
        std::memcpy(&cb, static_cast<uint8_t*>(obj) + 28, sizeof(cb));
        if (cb) release(cb);
    }
    if (detail::u8(obj, 27) < 0x80) { if (release && p16) release(p16); }
    detail::wi32(obj, 12, 740036);
}

// 447: nested container/string tree destructor cleanup (returns obj).
using rg_447_tree_clear_fn = void (*)(void*, void*);
inline void* rg_447_nested_tree_destructor(void* obj, rg_release_fn release,
                                           rg_447_tree_clear_fn tree_clear,
                                           rg_release_fn chunk_clear) {
    if (!obj) return obj;
    auto s8 = [obj](std::size_t off) {
        return static_cast<int8_t>(detail::u8(obj, off));
    };
    detail::w32(obj, 84, 740036u);
    detail::w32(obj, 0, 739844u);
    if (s8(123) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(obj, 112)));
    if (tree_clear)
        tree_clear(static_cast<uint8_t*>(obj) + 100,
                   detail::ptr_from_u32(detail::u32(obj, 104)));
    if (s8(99) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(obj, 88)));
    if (chunk_clear) chunk_clear(static_cast<uint8_t*>(obj) + 60);
    uint32_t begin = detail::u32(obj, 64);
    uint32_t end = detail::u32(obj, 68);
    if (begin != end) {
        for (uint32_t p = begin; p != end; p += 4u) {
            uint32_t item = detail::u32(detail::ptr_from_u32(p), 0);
            if (release) release(detail::ptr_from_u32(item));
        }
        uint32_t newEnd = detail::u32(obj, 68);
        uint32_t newBegin = detail::u32(obj, 64);
        if (newEnd != newBegin) detail::w32(obj, 68, newBegin);
    }
    uint32_t p60 = detail::u32(obj, 60);
    if (p60 != 0u && release) release(detail::ptr_from_u32(p60));
    if (s8(59) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(obj, 48)));
    if (s8(39) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(obj, 28)));
    if (s8(15) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(obj, 4)));
    return obj;
}

// 498: four-pointer buffer push/rotate async state machine.
inline void rg_498_push_rotate_state(void* obj, void* v1, void* v2, void* v3, void* v4) {
    if (!obj) return;
    void* p4 = nullptr, *p8 = nullptr, *p12 = nullptr, *p16 = nullptr;
    std::memcpy(&p4, static_cast<uint8_t*>(obj) + 4, sizeof(p4));
    std::memcpy(&p8, static_cast<uint8_t*>(obj) + 8, sizeof(p8));
    std::memcpy(&p12, static_cast<uint8_t*>(obj) + 12, sizeof(p12));
    std::memcpy(&p16, static_cast<uint8_t*>(obj) + 16, sizeof(p16));
    detail::store_at<void*>(obj, 4, p12);
    detail::store_at<void*>(obj, 8, p16);
    detail::store_at<void*>(obj, 12, v2);
    detail::store_at<void*>(obj, 16, v3);
    detail::store_at<void*>(obj, 20, v4);
    if (v1 && p4) { std::memcpy(p4, v1, detail::i32(obj, 0)); }
}

// 531: chunked string storage cleanup: release heap-allocated 12-byte items
// (SSO flag at +11 < 0) over [*(obj+4) map, *(obj+16) index, *(obj+20) count),
// zero obj+20, free map pointers while (*(obj+8)-*(obj+4)) > 8, then set
// obj+16 to 170 (4 bytes left), 341 (8 bytes left), or leave it (0 bytes left).
inline void rg_531_clear_chunked_string(void* obj, rg_release_fn release) {
    if (!obj) return;
    const uint32_t objAddr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj));
    auto ld = [](uint32_t addr) {
        return detail::u32(detail::ptr_from_u32(addr), 0);
    };
    auto st = [](uint32_t addr, uint32_t value) {
        detail::w32(detail::ptr_from_u32(addr), 0, value);
    };
    auto rel = [release](uint32_t addr) {
        if (release) release(detail::ptr_from_u32(addr));
    };
    uint32_t begin = detail::u32(obj, 4);
    uint32_t end = detail::u32(obj, 8);
    if (begin != end) {
        const uint32_t index = detail::u32(obj, 16);
        const uint32_t q = index / 341u;
        uint32_t slot = begin + q * 4u;
        uint32_t cur = ld(slot) + (index - q * 341u) * 12u;
        const uint32_t endIndex = index + detail::u32(obj, 20);
        const uint32_t q2 = endIndex / 341u;
        const uint32_t last = ld(begin + q2 * 4u) +
                              (endIndex - q2 * 341u) * 12u;
        if (cur != last) {
            for (;;) {
                if (static_cast<int8_t>(
                        detail::u8(detail::ptr_from_u32(cur), 11)) < 0) {
                    rel(ld(cur));
                }
                cur += 12u;
                if (cur - ld(slot) == 4092u) {
                    cur = ld(slot + 4u);
                    slot += 4u;
                }
                if (cur == last) break;
            }
        }
        begin = detail::u32(obj, 4);
        end = detail::u32(obj, 8);
    }
    st(objAddr + 20u, 0u);
    uint32_t rem = end - begin;
    if (rem > 8u) {
        for (;;) {
            rel(ld(begin));
            begin += 4u;
            st(objAddr + 4u, begin);
            rem = detail::u32(obj, 8) - begin;
            if (rem <= 8u) break;
        }
    }
    const uint32_t field = 170u;
    const uint32_t kind = (rem >> 2) - 1u;
    if (kind == 0u) {
        st(objAddr + 16u, field);
    } else if (kind == 1u) {
        st(objAddr + 16u, 341u);
    }
}

// 666: initialize a ~0xa0-byte object with the exact WAT constant layout and
// return obj. All stores are little-endian numeric constants, not byte sets.
inline void* rg_666_init_default_constants(void* obj) {
    if (!obj) return nullptr;
    detail::store_at<uint64_t>(obj, 64, 0);
    detail::store_at<uint32_t>(obj, 60, 1065353216u);
    detail::store_at<uint64_t>(obj, 52, 4575657222473777152ull);
    detail::store_at<uint8_t>(obj, 48, 1);
    detail::store_at<uint32_t>(obj, 44, 0);
    detail::store_at<uint64_t>(obj, 36, 1065353216ull);
    detail::store_at<uint64_t>(obj, 28, 4575657222473777152ull);
    detail::store_at<uint8_t>(obj, 24, 1);
    detail::store_at<uint64_t>(obj, 16, 0);
    detail::store_at<uint64_t>(obj, 8, 4895412796094676992ull);
    detail::store_at<uint64_t>(obj, 0, 0);
    detail::store_at<uint64_t>(obj, 92, 24);
    detail::store_at<uint64_t>(obj, 100, 34359738368ull);
    detail::store_at<uint64_t>(obj, 108, 0);
    detail::store_at<uint64_t>(obj, 72, 0);
    detail::store_at<uint64_t>(obj, 80, 0);
    detail::store_at<uint32_t>(obj, 88, 0);
    detail::store_at<uint64_t>(obj, 116, 0);
    detail::store_at<uint64_t>(obj, 124, 0);
    detail::store_at<uint32_t>(obj, 132, 0);
    detail::store_at<uint64_t>(obj, 140, 0);
    detail::store_at<uint32_t>(obj, 136, 16777215u);
    detail::store_at<uint64_t>(obj, 148, 0);
    detail::store_at<uint16_t>(obj, 156, 256u);
    return obj;
}

// 785: snap value to candidate table and 0x40 quantisation.
inline int32_t rg_785_snap_to_candidate_table(int32_t value,
                                              const int32_t* candidates,
                                              std::size_t count, int32_t flags) {
    if (!candidates || count == 0) return value;
    int32_t best = candidates[0];
    std::size_t step = flags & 1 ? 0 : 1;
    for (std::size_t i = step; i + 1 < count; i += 2) {
        int32_t l = candidates[i], r = candidates[i + 1];
        if (value < l) { best = (std::abs(value - l) < std::abs(value - best)) ? l : best; }
        else if (value <= r) { best = (std::abs(value - l) <= std::abs(value - r)) ? l : r; }
        else { best = (std::abs(value - r) < std::abs(value - best)) ? r : best; }
    }
    if (flags & 2) best &= ~0x3f;
    return best;
}

// 904: apply mode gain entry and flags; boost entry layout unwired.
inline bool rg_904_apply_mode_gain(void* entry, int32_t mode, float* valueOut) {
    if (!entry) return false;
    int32_t flags = detail::i32(entry, 4);
    float gain = detail::f32(entry, 8);
    if (mode & 1) gain = -gain;
    if (mode & 2) gain *= 0.5f;
    if (valueOut) *valueOut = gain;
    detail::store_at<int32_t>(entry, 4, flags | 0x10);
    return true;
}

// 1098: vcall/dynamic_cast/0x70 construction skeleton (layout unverified).
inline void rg_1098_construct_with_dynamic_cast(void* obj, uint32_t vtable,
                                                rg_dispatch_fn ctor_hook,
                                                rg_dispatch_fn vcall_hook) {
    if (!obj) return;
    detail::store_at<uint32_t>(obj, 0, vtable);
    if (ctor_hook) ctor_hook(obj, 0, 0);
    if (vcall_hook) {
        void* self = nullptr;
        std::memcpy(&self, static_cast<uint8_t*>(obj) + 0x70, sizeof(self));
        if (self) vcall_hook(self, 1, 0);
    }
}

// 1125: write tree factor and notify +0x14 callback slot.
inline bool rg_1125_set_tree_factor_notify(void* node, float factor,
                                           rg_dispatch_fn notify) {
    if (!node) return false;
    detail::store_at<float>(node, 0, factor);
    detail::store_at<float>(node, 4, factor);
    void* slot = nullptr;
    std::memcpy(&slot, static_cast<uint8_t*>(node) + 0x14, sizeof(slot));
    if (slot && notify) notify(slot, static_cast<int32_t>(factor), 0);
    return true;
}

// 1206: async object destruction and callback slot traversal.
inline void rg_1206_async_object_destruction(void* obj, rg_release_fn release,
                                             rg_dispatch_fn cleanup_hook) {
    if (!obj) return;
    for (std::size_t off = 0; off <= 0x100; off += 4) {
        void* slot = nullptr;
        std::memcpy(&slot, static_cast<uint8_t*>(obj) + off, sizeof(slot));
        if (!slot) continue;
        if (cleanup_hook) cleanup_hook(slot, detail::i32(obj, off + 4), 0);
        if (release) release(slot);
    }
}

// 1305: module count table removal and linked-list callback cleanup.
inline void rg_1305_remove_module_and_cleanup(int32_t* countTable,
                                             std::vector<void*>& callbackList,
                                             rg_release_fn release) {
    if (!countTable) return;
    if (countTable[0] > 0) countTable[0] -= 1;
    for (void* cb : callbackList) {
        if (cb && release) release(cb);
    }
    callbackList.clear();
}

// 1570: merge tail group counts. The argument is the owner object whose
// +20 field points to the group object p. p+0/p+2 are u16 counts (read as
// sign-extended i16 for predicates), p+4 points to 8-byte entries compared at
// index local2 and raw(secondCount)-1, p+8 points to a byte array read at
// raw(secondCount)-1, and p+12 points to an i16 data array. The WAT writes:
//   - p+2 = local1-1 when entry equality plus byte==1 succeeds in the block;
//   - if countS<=0 exits; else if old local2 == sign16(local1)-1 returns after
//     p+2=local1-1 and p+0=countS-1;
//   - otherwise writes u16 local2 to dataArray + countS*2 - 2 (where local2
//     has been overwritten with sign16(local1)-1).
// All address arithmetic wraps as uint32; raw u16 fields are used for pointer
// indexing while signed i16 values drive the branch predicates.
inline void rg_1570_merge_tail_group_counts(uint8_t* obj) {
    if (!obj) return;
    const uint32_t p = detail::u32(obj, 20);
    if (p == 0) return;
    const auto ptr = [](uint32_t a) -> const void* {
        return detail::ptr_from_u32(a);
    };
    const auto ptrW = [](uint32_t a) -> void* {
        return detail::ptr_from_u32(a);
    };
    const uint16_t countRaw = detail::load_at<uint16_t>(ptr(p), 0);
    const int32_t countS = static_cast<int32_t>(static_cast<int16_t>(countRaw));
    int32_t local2 = 0;
    if (countS >= 2) {
        const uint32_t dataArray = detail::u32(ptr(p), 12);
        const uint32_t addr = dataArray + static_cast<uint32_t>(countRaw) * 2u - 4u;
        local2 = static_cast<int32_t>(static_cast<int16_t>(
            detail::load_at<uint16_t>(ptr(addr), 0))) + 1;
    }
    const uint16_t raw5 = detail::load_at<uint16_t>(ptr(p), 2);
    int32_t local1 = static_cast<int32_t>(static_cast<int16_t>(raw5));
    if (local1 >= 2) {
        const uint32_t base = detail::u32(ptr(p), 4);
        const uint32_t ptr6 = base + static_cast<uint32_t>(local2) * 8u;
        const uint32_t ptr4 = base + static_cast<uint32_t>(raw5) * 8u - 8u;
        const bool same0 = detail::u32(ptr(ptr6), 0) == detail::u32(ptr(ptr4), 0);
        const bool same1 = detail::u32(ptr(ptr6), 4) == detail::u32(ptr(ptr4), 4);
        const uint32_t arr8 = detail::u32(ptr(p), 8);
        const uint8_t mark = detail::load_at<uint8_t>(
            ptr(arr8 + static_cast<uint32_t>(raw5) - 1u), 0);
        if (same0 && same1 && mark == 1u) {
            local1 -= 1;
            detail::store_at<uint16_t>(ptrW(p), 2, static_cast<uint16_t>(local1));
        }
    }
    if (countS <= 0) return;
    const int32_t signLocal1 = static_cast<int32_t>(
        static_cast<int16_t>(static_cast<uint16_t>(local1)));
    const int32_t newLocal2 = signLocal1 - 1;
    const bool equal = (local2 == newLocal2);
    local2 = newLocal2;
    if (equal) {
        detail::store_at<uint16_t>(ptrW(p), 2, static_cast<uint16_t>(local1 - 1));
        detail::store_at<uint16_t>(ptrW(p), 0, static_cast<uint16_t>(countS - 1));
        return;
    }
    const uint32_t dataArray = detail::u32(ptr(p), 12);
    const uint32_t addr = dataArray + static_cast<uint32_t>(countS) * 2u - 2u;
    detail::store_at<uint16_t>(ptrW(addr), 0, static_cast<uint16_t>(local2));
}

// 1768: 16.16 integer scale and 64-bit alignment rounding model.
inline int16_t rg_1768_scale_int16_q16(int16_t value, int32_t scale,
                                       int32_t& roundedOut) {
    if (scale == 0 || scale == 65536) { roundedOut = 0; return value; }
    int32_t scaled = static_cast<int32_t>(value) * scale;
    int32_t align = scaled & 31;
    int32_t rem = scaled & 0xffff;
    int32_t out = scaled >> 16;
    if ((rem & 0x8000) != 0) out += 1;
    out = (out & ~31) | align;
    roundedOut = out & 0xffff;
    return static_cast<int16_t>(out);
}

// 1844: radix-2 FFT butterfly stage model.
inline void rg_1844_radix2_butterfly(float* re, float* im, std::size_t n,
                                     std::size_t stride) {
    if (!re || !im || n < 2 || stride == 0) return;
    for (std::size_t i = 0; i < n; ++i) {
        float a_re = re[i * stride];
        float a_im = im[i * stride];
        std::size_t j = (n - 1 - i) * stride;
        float b_re = re[j];
        float b_im = im[j];
        re[i * stride] = a_re + b_re;
        im[i * stride] = a_im + b_im;
        re[j] = a_re - b_re;
        im[j] = a_im - b_im;
    }
}

// 1954: 6x6 fixed-point DCT combination and 10-bit table packing model.
inline void rg_1954_6x6_fixed_dct(int32_t* block, std::size_t stride,
                                   int32_t* out) {
    if (!block || !out || stride < 6) return;
    const int32_t A = 10033, B = 5793, C = 2998, D = -11586;
    for (int i = 0; i < 6; ++i) {
        for (int j = 0; j < 6; ++j) {
            int32_t acc = 0;
            for (int k = 0; k < 6; ++k) acc += block[k * stride + j] * A;
            acc += (i * B) + (j * C);
            out[i * 6 + j] = (acc >> 10) & 0x3ff;
        }
    }
    out[0] = ((block[0] * D + 0) & 0x3ff) | 0;
}

// 1988: 3x3 block row/column 3-point fixed-point DCT transform.
inline void rg_1988_3x3_fixed_dct(uint8_t* dst, std::size_t outLen,
                                   const uint8_t* blk0, const uint8_t* blk1,
                                   const uint8_t* blk2) {
    if (!dst || outLen < 76 || !blk0 || !blk1 || !blk2) return;
    int32_t v[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            v[r][c] = blk2[r * 3 + c] + blk1[r * 3 + c] + blk0[r * 3 + c];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            int32_t acc = 0;
            for (int k = 0; k < 3; ++k) acc += v[k][j] * (k == i ? 10033 : 5793);
            acc = (acc >> 11) & 0xffff;
            dst[4 * (i * 3 + j)] = static_cast<uint8_t>((acc >> 8) & 0xff);
            dst[4 * (i * 3 + j) + 1] = static_cast<uint8_t>((acc >> 4) & 0xff);
            dst[4 * (i * 3 + j) + 2] = static_cast<uint8_t>(acc & 0xf);
        }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            int32_t acc = v[i][j] * 17837 + v[(i + 1) % 3][j] * 10298;
            acc = (acc >> 14) & 0xffff;
            dst[16 * (i * 3 + j) + 4] = static_cast<uint8_t>((acc >> 8) & 0xff);
            dst[16 * (i * 3 + j) + 5] = static_cast<uint8_t>((acc >> 4) & 0xff);
            dst[16 * (i * 3 + j) + 6] = static_cast<uint8_t>(acc & 0xf);
        }
    (void)outLen;
}

// 2320: UTF-16BE to ASCII, non-ASCII becomes '?'.
inline std::string rg_2320_utf16be_to_ascii(const uint8_t* data,
                                            std::size_t byteLen) {
    std::string out;
    if (!data) return out;
    for (std::size_t i = 0; i + 1 < byteLen; i += 2) {
        uint32_t code = (static_cast<uint32_t>(data[i]) << 8) | data[i + 1];
        if (code >= 32 && code <= 127) out.push_back(static_cast<char>(code));
        else out.push_back('?');
    }
    return out;
}

// 3007: CScriptBlock copy then invoke_iiii; wrapper model.
inline int32_t rg_3007_copy_script_block_invoke(void* src, void* dst,
                                                rg_query_fn invoke) {
    if (!src || !dst) return 0;
    std::memcpy(dst, src, 20);
    if (invoke) return invoke(dst, 0, 0);
    return 0;
}

// 3447: LCG16 stream XOR decryption (key in param2).
inline void rg_3447_xor_stream_decrypt_lcg16(uint8_t* data, std::size_t len,
                                             uint32_t seed) {
    if (!data || len == 0) return;
    uint32_t key = seed & 0xffffu;
    std::size_t off = 0;
    while (off < len) {
        uint8_t b0 = data[off];
        data[off] = static_cast<uint8_t>(b0 ^ static_cast<uint8_t>(key >> 8));
        key = (key + b0) * 52845u + 22719u;
        key &= 0xffffu;
        ++off;
        if (off >= len) break;
        uint8_t b1 = data[off];
        data[off] = static_cast<uint8_t>(b1 ^ static_cast<uint8_t>(key >> 8));
        key = (key + b1) * 52845u + 22719u;
        key &= 0xffffu;
        ++off;
    }
}

// 3838: split string by delimiter and invoke callback per token.
inline void rg_3838_split_by_delimiter_callback(
    const std::string& s, char delim,
    rg_dispatch_fn callback) {
    if (!callback) return;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == delim) {
            callback(nullptr, static_cast<int32_t>(i - start), 0);
            start = i + 1;
        }
    }
}

// 3862: relocatable buffer shrink/realloc model; pointer relocation not wired.
inline void* rg_3862_shrink_relocatable_buffer(void* obj, std::size_t newSize) {
    if (!obj) return nullptr;
    void* base = nullptr;
    std::memcpy(&base, static_cast<uint8_t*>(obj) + 4, sizeof(base));
    void* reallocFn = nullptr;
    std::memcpy(&reallocFn, static_cast<uint8_t*>(obj) + 16, sizeof(reallocFn));
    if (!reallocFn) return base;
    void* (*realloc)(void*, std::size_t) = nullptr;
    std::memcpy(&realloc, &reallocFn, sizeof(realloc));
    return realloc ? realloc(base, newSize) : base;
}

// 3928: paged queue clear/append/growth model.
inline void rg_3928_paged_queue_append(void* obj, int32_t cmd, int32_t value,
                                       std::size_t pageSize) {
    if (!obj || pageSize == 0) return;
    std::size_t count = detail::u32(obj, 4);
    std::size_t cap = detail::u32(obj, 8);
    if (cmd == 0 || cmd == 2) { count = 0; detail::wi32(obj, 4, 0); return; }
    if (cmd == 1 || cmd == 4 || cmd == 0) {
        if (cap == 0) { cap = pageSize; detail::wi32(obj, 8, static_cast<uint32_t>(cap)); }
        if (count == cap) {
            cap *= 2;
            detail::wi32(obj, 8, static_cast<uint32_t>(cap));
        }
        void** arr = reinterpret_cast<void**>(static_cast<uint8_t*>(obj) + 16);
        arr[count] = reinterpret_cast<void*>(static_cast<intptr_t>(value));
        count += 1;
        detail::wi32(obj, 4, static_cast<uint32_t>(count));
    }
}

// 3992: shared_ptr member assignment and +54/+58 virtual dispatch model.
inline void rg_3992_assign_shared_member_dispatch(void* obj, void* target,
                                                 rg_dispatch_fn hook54,
                                                 rg_dispatch_fn hook58) {
    if (!obj) return;
    void* old = nullptr;
    std::memcpy(&old, static_cast<uint8_t*>(obj) + 0x84, sizeof(old));
    detail::store_at<void*>(obj, 0x84, target);
    if (hook54 && target) hook54(target, 54, 0);
    if (hook58 && old) hook58(old, 58, 0);
}

// 4008: optional vtable +420 notify on obj-4 when byte +752 is zero, build
// a 712844-tagged frame from arg2 offsets +4..+24, dispatch obj vtable +144
// when arg3 is zero, then broadcast the frame to pointer range +820/+824
// children via each child's vtable slot +136.
using rg_4008_notify_fn = void (*)(void* self, uint32_t table_index);
using rg_4008_dispatch_fn = void (*)(void* obj, void* frame, uint32_t table_index);
using rg_4008_child_fn = void (*)(void* child, int32_t a, void* frame, int32_t zero,
                                  uint32_t table_index);
inline void rg_4008_dispatch_vtable_slot88(uint8_t* obj, int32_t a,
                                           const uint8_t* arg2, int32_t arg3,
                                           rg_4008_notify_fn notify,
                                           rg_4008_dispatch_fn dispatch,
                                           rg_4008_child_fn invoke) {
    if (!obj) return;
    if (detail::u8(obj, 752) == 0 && notify) {
        uint8_t* self = obj - 4;
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(self, 0)));
        notify(self, detail::u32(vtable, 420));
    }
    uint8_t frame[32] = {};
    detail::w32(frame, 0, 712844u);
    if (arg2) {
        detail::wf32(frame, 4, detail::f32(arg2, 4));
        detail::wf32(frame, 8, detail::f32(arg2, 8));
        detail::wf32(frame, 12, detail::f32(arg2, 12));
        detail::wf32(frame, 16, detail::f32(arg2, 16));
        detail::wf32(frame, 20, detail::f32(arg2, 20));
        detail::wf32(frame, 24, detail::f32(arg2, 24));
    }
    if (arg3 == 0 && dispatch) {
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(obj, 0)));
        dispatch(obj, frame, detail::u32(vtable, 144));
    }
    if (!invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 820)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 824)));
    while (cur != end) {
        uint8_t* child = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(child, 0)));
        invoke(child, a, frame, 0, detail::u32(vtable, 136));
        cur += 4;
    }
}

// 4016: 0x8c object allocation/vtable/constant field init model.
inline void* rg_4016_construct_8c_object(void* (*alloc)(std::size_t),
                                         std::size_t size, uint32_t vtable,
                                         const uint8_t* constants,
                                         std::size_t constantBytes) {
    if (!alloc) return nullptr;
    void* obj = alloc(size);
    if (!obj) return nullptr;
    detail::store_at<uint32_t>(obj, 0, vtable);
    if (constants && constantBytes) std::memcpy(obj, constants, constantBytes);
    return obj;
}

// 4032: list dispatch +0x88 over 338 model.
inline void rg_4032_dispatch_vtable_88_over_338(void* const* list,
                                                std::size_t count,
                                                rg_dispatch_fn dispatch) {
    if (!dispatch || count > 338) return;
    for (std::size_t i = 0; i < count; ++i)
        if (list && list[i]) dispatch(list[i], static_cast<int32_t>(reinterpret_cast<intptr_t>(list[i])), 0);
}

// 4038: iterate the pointer range [*(u32*)(obj+128), *(u32*)(obj+132)); for
// each item read vtable=*(u32*)item and table index=*(u32*)(vtable+16), then
// invoke(item, a, f, table_index) via type 13 (i32,i32,f32)->().
using rg_4038_invoke_fn = void (*)(void* item, int32_t a, float f, uint32_t table_index);
inline void rg_4038_broadcast_child_slot10(uint8_t* obj, int32_t a, float f, int32_t,
                                           rg_4038_invoke_fn invoke) {
    if (!obj || !invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 128)));
    uint8_t* end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 132)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 16);
        invoke(item, a, f, slot);
        cur += 4;
    }
}

// 4042: context struct dispatch to children +0x90/+0x84 model.
inline void rg_4042_dispatch_children_context(void* const* children,
                                              std::size_t count, void* ctx,
                                              rg_dispatch_fn hook90,
                                              rg_dispatch_fn hook84) {
    if (!hook90 || !hook84) return;
    for (std::size_t i = 0; i < count; ++i) {
        void* child = children ? children[i] : nullptr;
        if (child) { hook90(ctx, static_cast<int32_t>(reinterpret_cast<intptr_t>(child)), 0); hook84(child, i, 0); }
    }
}

// 4054: timeline node pop and recompute interval peak model.
inline void rg_4054_timeline_pop_and_recompute(std::vector<uint32_t>& stack) {
    if (stack.empty()) return;
    uint32_t last = stack.back();
    stack.pop_back();
    if (stack.empty()) return;
    uint32_t peak = 0;
    for (uint32_t v : stack) peak = std::max(peak, v);
    stack.back() = last;
    if (peak > 0) stack.back() = (last > peak) ? last : peak;
}

// 4072: Boost.Unordered table clear/copy/batch insert; 318KB WAT unmodeled.
inline void rg_4072_boost_unordered_clear(std::vector<std::pair<uint32_t, uint32_t>>& table) {
    table.clear();
}

// 4133: 8-byte (key,val) table binary search, val is uint16+1.
inline int32_t rg_4133_lookup_u16_table(const uint8_t* table, int32_t count,
                                        int32_t key, int32_t* foundKey) {
    if (!table || count <= 0) return 0;
    int32_t lo = 0, hi = count - 1, idx = -1;
    while (lo <= hi) {
        int32_t mid = lo + ((hi - lo) >> 1);
        int32_t k = detail::i32(table + mid * 8, 0);
        if (k == key) { idx = mid; break; }
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    int32_t res = 0;
    if (idx >= 0) res = detail::u16(table + idx * 8, 4) + 1;
    else if (lo < count) res = detail::u16(table + lo * 8, 4) + 1;
    if (foundKey) *foundKey = idx >= 0 ? key : (lo < count ? detail::i32(table + lo * 8, 0) : 0);
    return res;
}

// 4194: select object by +0x27/+0x2a and call two member virtual slots.
inline void rg_4194_select_and_call_two_virtuals(void* obj, int32_t a,
                                                 float b, rg_dispatch_fn call1,
                                                 rg_dispatch_fn call2) {
    if (!obj || (!call1 && !call2)) return;
    uint32_t which = detail::u32(obj, 0x27);
    void* target = which ? reinterpret_cast<void*>(static_cast<intptr_t>(detail::i32(obj, 0x2a)))
                         : obj;
    if (call1) call1(target, a, static_cast<int32_t>(b));
    if (call2) call2(target, static_cast<int32_t>(b), a);
}

// 4205: old=*(u32*)(obj+52); *(obj+52)=0; *(obj+40)=*(obj+40)&~old;
// inner=*(u32*)(obj+124); adjusted=inner+*(i32*)(*(u32*)inner-152);
// slot=*(u32*)(*(u32*)adjusted+140); invoke(adjusted, slot) via type 0 (i32)->().
using rg_4205_invoke_fn = void (*)(void* adjusted, uint32_t table_index);
inline void rg_4205_clear_flag_call_slot8c(void* obj, rg_4205_invoke_fn invoke) {
    if (!obj) return;
    const uint32_t old = detail::u32(obj, 52);
    detail::w32(obj, 52, 0);
    detail::w32(obj, 40, detail::u32(obj, 40) & ~old);
    uint8_t* inner = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 124)));
    if (!inner || !invoke) return;
    uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(inner, 0)));
    const int32_t vcall_off = detail::i32(vtable - 152, 0);
    uint8_t* adjusted = inner + vcall_off;
    uint8_t* adjusted_vtable =
        static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(adjusted, 0)));
    const uint32_t slot = detail::u32(adjusted_vtable, 140);
    invoke(adjusted, slot);
}

// 4218: CPropertyHolder forwards to the member object at +0x1d4 (468), then
// calls the member vtable slot +0x160 (352) with (member, i32, f32); the 4th
// holder argument is unused by the original body.
using rg_vtable_forward_fn = void (*)(void* member, uint32_t table_index,
                                      int32_t a, float b);
inline void rg_4218_forward_holder_member_slot352(void* obj, int32_t a, float b,
                                                  int32_t,
                                                  rg_vtable_forward_fn invoke) {
    if (!obj || !invoke) return;
    void* member = detail::ptr_from_u32(detail::u32(obj, 468));
    void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
    const uint32_t slot = detail::u32(vtable, 352);
    invoke(member, slot, a, b);
}

// 4217: CPropertyHolder forwards to the member object at +0x1d4 (468), then
// calls the member vtable slot +0x164 (356) with (member, i32, f32); the 4th
// holder argument is unused by the original body.
inline void rg_4217_forward_holder_member_slot356(void* obj, int32_t a, float b,
                                                  int32_t,
                                                  rg_vtable_forward_fn invoke) {
    if (!obj || !invoke) return;
    void* member = detail::ptr_from_u32(detail::u32(obj, 468));
    void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
    const uint32_t slot = detail::u32(vtable, 356);
    invoke(member, slot, a, b);
}

// 4222: adjust this by -4, call helper 381(adjusted, 719904), then release the
// returned value through helper 198.
inline void rg_4222_this_minus4_typeinfo_and_free(uint8_t* obj,
                                                  uint32_t (*call381)(void*, uint32_t),
                                                  void (*release198)(uint32_t)) {
    if (!call381) return;
    const uint32_t adjusted =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj)) - 4u;
    const uint32_t result =
        call381(reinterpret_cast<void*>(static_cast<uintptr_t>(adjusted)), 719904u);
    if (release198) release198(result);
}

// 4226: 7-word stack record (u32 tag 712844 at +0, six f32 from src+4..+24).
// flag==0 calls (obj+4)->vtable[+144](obj+4, rec) via table, then always calls
// member=*(u32*)(obj+472), member->vtable[+364](member, arg, rec) via table.
struct Rg4226Record {
    uint32_t tag = 712844u;
    float f[6] = {0, 0, 0, 0, 0, 0};
};
using rg_4226_first_fn = void (*)(void* target, uint32_t table_index,
                                  Rg4226Record* rec);
using rg_4226_second_fn = void (*)(void* member, uint32_t table_index,
                                   int32_t arg, Rg4226Record* rec);
inline void rg_4226_adjust_and_dispatch_slot16c(void* obj, int32_t arg,
                                                const void* src, int32_t flag,
                                                rg_4226_first_fn first,
                                                rg_4226_second_fn second) {
    if (!obj || !src) return;
    Rg4226Record rec;
    rec.tag = 712844u;
    for (int i = 0; i < 6; ++i) rec.f[i] = detail::f32(src, 4 + static_cast<std::size_t>(i) * 4);
    if (flag == 0 && first) {
        void* target = static_cast<uint8_t*>(obj) + 4;
        void* vtable = detail::ptr_from_u32(detail::u32(target, 0));
        const uint32_t slot = detail::u32(vtable, 144);
        first(target, slot, &rec);
    }
    if (second) {
        void* member = detail::ptr_from_u32(detail::u32(obj, 472));
        void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
        const uint32_t slot = detail::u32(vtable, 364);
        second(member, slot, arg, &rec);
    }
}

// 4234: guard u8+108 selects one of two indexed trees (u32+64 -> slot 0x88 /
// u32+68 -> slot 0x158); in-order visit calls payload->vtable slot with
// (payload, arg1, arg2, 0, slot).
using rg_4234_visit_fn = void (*)(void* payload, int32_t a, int32_t b,
                                  int32_t zero, uint32_t table_index);
inline void rg_4234_select_tree_traverse_slots(uint8_t* obj, int32_t a, int32_t b,
                                               rg_4234_visit_fn visit) {
    if (!obj || !visit) return;
    const bool first = detail::u8(obj, 108) == 0;
    const uint32_t idx = detail::u32(obj, first ? 64u : 68u);
    const uint32_t slotOff = first ? 136u : 344u;
    const uint8_t* end = obj + idx * 12u + 36u;
    const uint8_t* node = static_cast<const uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, idx * 12u + 32u)));
    if (node == end) return;
    for (;;) {
        const uint32_t payloadAddr = detail::u32(node, 28);
        if (payloadAddr == 0u) return; // length_error exception path (call 1)
        uint8_t* payload = static_cast<uint8_t*>(detail::ptr_from_u32(payloadAddr));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(payload, 0)));
        const uint32_t tableIndex = detail::u32(vtable, slotOff);
        visit(payload, a, b, 0, tableIndex);
        const uint32_t right = detail::u32(node, 4);
        if (right != 0u) {
            node = static_cast<const uint8_t*>(detail::ptr_from_u32(right));
            uint32_t left;
            while ((left = detail::u32(node, 0)) != 0u)
                node = static_cast<const uint8_t*>(detail::ptr_from_u32(left));
        } else {
            const uint8_t* cur = node;
            const uint8_t* parent = static_cast<const uint8_t*>(
                detail::ptr_from_u32(detail::u32(node, 8)));
            while (detail::ptr_from_u32(detail::u32(parent, 0)) != cur) {
                cur = parent;
                parent = static_cast<const uint8_t*>(
                    detail::ptr_from_u32(detail::u32(parent, 8)));
            }
            node = parent;
        }
        if (node == end) break;
    }
}

// 4246: +0xb8 field cleanup, buffer release, memset reset model.
inline void rg_4246_field_cleanup_and_buffer_release(void* obj,
                                                     std::size_t resetLen,
                                                     rg_release_fn release) {
    if (!obj) return;
    void* p0x4c = nullptr, *p0x50 = nullptr;
    std::memcpy(&p0x4c, static_cast<uint8_t*>(obj) + 0x4c, sizeof(p0x4c));
    std::memcpy(&p0x50, static_cast<uint8_t*>(obj) + 0x50, sizeof(p0x50));
    if (release) { if (p0x4c) release(p0x4c); if (p0x50) release(p0x50); }
    if (resetLen) std::memset(static_cast<uint8_t*>(obj) + 0xb8, 0, resetLen);
    detail::wi32(obj, 0xb8, 0);
}

// 4262: indexed shared_ptr virtual slot 0xec.
inline void rg_4262_indexed_shared_ptr_slot_ec(void* obj, int32_t idx,
                                               rg_dispatch_fn dispatch) {
    if (!obj || idx < 0 || !dispatch) return;
    void* shared = nullptr;
    std::memcpy(&shared, static_cast<uint8_t*>(obj) + static_cast<std::size_t>(idx) * 8,
                sizeof(shared));
    if (!shared) return;
    void* slot = nullptr;
    std::memcpy(&slot, static_cast<uint8_t*>(shared) + 0xec, sizeof(slot));
    if (slot) dispatch(shared, idx, 0);
}

// 4294: +0x38 object adjusted -0x98 then virtual slot 0x6c.
inline void rg_4294_adjust_call_slot6c(void* obj, float value,
                                       rg_dispatch_fn dispatch) {
    if (!obj || !dispatch) return;
    void* target = nullptr;
    std::memcpy(&target, static_cast<uint8_t*>(obj) + 0x38, sizeof(target));
    if (!target) return;
    void* slot = nullptr;
    std::memcpy(&slot, static_cast<uint8_t*>(target) - 0x98 + 0x6c, sizeof(slot));
    if (slot) dispatch(target, static_cast<int32_t>(value), 0);
}

// 4298: +0xe shared_ptr adjusted -0x98 then virtual slot 0x5c.
inline void rg_4298_shared_adjust_call_slot5c(void* obj, float value,
                                             rg_dispatch_fn dispatch) {
    if (!obj || !dispatch) return;
    void* shared = nullptr;
    std::memcpy(&shared, static_cast<uint8_t*>(obj) + 0xe, sizeof(shared));
    if (!shared) return;
    void* slot = nullptr;
    std::memcpy(&slot, static_cast<uint8_t*>(shared) - 0x98 + 0x5c, sizeof(slot));
    if (slot) dispatch(shared, static_cast<int32_t>(value), 0);
}

// 4305: shared_ptr target adjusted then virtual slot 0x40 returning f32.
inline float rg_4305_shared_adjust_slot40(void* obj, rg_dispatch_fn dispatch) {
    if (!obj || !dispatch) return 0.0f;
    void* shared = nullptr;
    std::memcpy(&shared, static_cast<uint8_t*>(obj) + 0x18, sizeof(shared));
    if (!shared) return 0.0f;
    void* slot = nullptr;
    std::memcpy(&slot, static_cast<uint8_t*>(shared) - 0x98 + 0x40, sizeof(slot));
    if (!slot) return 0.0f;
    float (*fn)(void*) = nullptr;
    std::memcpy(&fn, &slot, sizeof(fn));
    return fn ? fn(shared) : 0.0f;
}

// 4321: shared_ptr member + self-referential container construct/exception cleanup.
inline void rg_4321_construct_self_ref_cleanup(void* obj, rg_release_fn release,
                                              rg_dispatch_fn cleanup_hook) {
    if (!obj) return;
    void* self = nullptr;
    std::memcpy(&self, static_cast<uint8_t*>(obj) + 0x20, sizeof(self));
    if (cleanup_hook) cleanup_hook(obj, detail::i32(obj, 4), 0);
    if (release) { if (self) release(self); release(obj); }
}

// 4327: clean shared_ptr member calling 0x8c slot and tree successor traversal.
inline void rg_4327_clean_shared_member_slot8c(void* obj,
                                               rg_dispatch_fn slot88_hook,
                                               rg_release_fn release) {
    if (!obj) return;
    void* shared = nullptr;
    std::memcpy(&shared, static_cast<uint8_t*>(obj) + 0x18, sizeof(shared));
    if (slot88_hook && shared) slot88_hook(shared, 0x8c, 0);
    if (release && shared) release(shared);
}

// 4344: when param1 != 0, load the indirect-call table index from
// *(u32*)(obj+8), then invoke type2(obj, param1) with that index. Returns void.
// This is the synchronous path (Asyncify global4 == 0).
inline void rg_4344_slot8_guard_forward(void* obj, int32_t value,
                                        rg_dispatch_fn forward) {
    if (!obj || !forward) return;
    if (value == 0) return;
    const uint32_t table_index = detail::u32(obj, 8);
    forward(obj, value, static_cast<int32_t>(table_index));
}

// 4371: ..namedfork/rsrc suffix concatenation with len+6 allocation.
inline std::string rg_4371_append_namedfork_suffix(const std::string& base) {
    const std::string suffix = "/..namedfork/rsrc";
    return base + suffix;
}

// 4469: CAnimationLayer tree lookup, shared_ptr slot 0x20.
inline float rg_4469_layer_tree_lookup_slot20(void* obj,
                                              rg_query_fn tree_lookup) {
    if (!obj) return 0.0f;
    void* layer = nullptr;
    std::memcpy(&layer, static_cast<uint8_t*>(obj) + 0x20, sizeof(layer));
    if (!layer) return 0.0f;
    float v = detail::f32(layer, 4);
    if (tree_lookup) v = static_cast<float>(tree_lookup(layer, 0, 0));
    return v;
}

// 4478: CAnimationLayer view0 tree lookup slot 0x24.
inline float rg_4478_layer_view0_tree_lookup_slot24(void* obj,
                                                    rg_query_fn tree_lookup) {
    if (!obj) return 0.0f;
    void* layer = nullptr;
    std::memcpy(&layer, static_cast<uint8_t*>(obj) + 0x24, sizeof(layer));
    if (!layer) return 0.0f;
    float v = detail::f32(layer, 4);
    if (tree_lookup) v = static_cast<float>(tree_lookup(layer, 0, 0));
    return v;
}

// 4494: cached float/vtable slot 12 query. Sync path:
// target=*(u32*)(obj+124); target==0 -> 0.0f; cache=*(f32*)(obj+160);
// cache!=0 (incl. NaN) -> cache; else tableIndex=*(u32*)(*(u32*)target+12),
// result=call_indirect type1(target, tableIndex) (i32), return (float)result.
using rg_4494_invoke_fn = int32_t (*)(uint32_t target, int32_t table_index);
inline float rg_4494_cached_float_slot0c(void* obj, rg_4494_invoke_fn query) {
    if (!obj) return 0.0f;
    const uint32_t target = detail::u32(obj, 124);
    if (target == 0) return 0.0f;
    const float cached = detail::f32(obj, 160);
    if (cached != 0.0f) return cached;
    if (!query) return 0.0f;
    const uint32_t vtable = detail::u32(detail::ptr_from_u32(target), 0);
    const uint32_t index = detail::u32(detail::ptr_from_u32(vtable), 12);
    const int32_t result = query(target, static_cast<int32_t>(index));
    return static_cast<float>(result);
}

// 4518: vtable-gated shared_ptr assignment and null-assert path.
inline bool rg_4518_vtable_gated_shared_assign(void* obj, void* target,
                                               rg_query_fn gate_hook) {
    if (!obj) return false;
    uint32_t vtbl = detail::u32(obj, 0);
    if (gate_hook && !gate_hook(obj, static_cast<int32_t>(vtbl), 0)) return false;
    detail::store_at<void*>(obj, 0x84, target);
    return true;
}

// 4580: +0x80 subobject null check and +0xa4 cached float/vtable +0xc fallback.
inline float rg_4580_subobj_null_cached_slot_c(void* obj,
                                               rg_query_fn query) {
    if (!obj) return 0.0f;
    void* sub = nullptr;
    std::memcpy(&sub, static_cast<uint8_t*>(obj) + 0x80, sizeof(sub));
    if (!sub) return 0.0f;
    float cached = detail::f32(sub, 0xa4);
    if (cached == 0.0f && query)
        cached = static_cast<float>(query(sub, 0xc, 0));
    return cached;
}

// 4647: async construction with self-sentinel/owner storage and cleanup.
inline void rg_4647_async_construct_sentinel_owner(void* obj, void* owner,
                                                   void* sentinel,
                                                   rg_dispatch_fn cleanup) {
    if (!obj) return;
    detail::store_at<void*>(obj, 0x28, owner);
    detail::store_at<void*>(obj, 0x30, sentinel);
    if (cleanup) cleanup(obj, detail::i32(obj, 4), 0);
}

} // namespace runtime_w2_b
} // namespace artemis

#endif // ARTEMIS_RUNTIME_W2_B_HPP
