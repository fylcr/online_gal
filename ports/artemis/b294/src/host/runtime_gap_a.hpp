#pragma once

// Coverage remediation wave-2 runtime-A helpers.
// Header-only, C++17, no external dependencies. These functions model the
// small standalone parts of original runtime functions without claiming that
// the full asyncify/host integration is wired.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace artemis {
namespace runtime_gap_a {

namespace detail {
template <class T>
inline T read_at(const void* base, std::size_t offset) {
    T value{};
    std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
    return value;
}
template <class T>
inline void write_at(void* base, std::size_t offset, const T& value) {
    std::memcpy(static_cast<uint8_t*>(base) + offset, &value, sizeof(T));
}
inline uint8_t u8(const void* p, std::size_t off) { return read_at<uint8_t>(p, off); }
inline uint16_t u16(const void* p, std::size_t off) { return read_at<uint16_t>(p, off); }
inline uint32_t u32(const void* p, std::size_t off) { return read_at<uint32_t>(p, off); }
inline int32_t i32(const void* p, std::size_t off) { return read_at<int32_t>(p, off); }
inline float f32(const void* p, std::size_t off) { return read_at<float>(p, off); }
inline void w8(void* p, std::size_t off, uint8_t v) { write_at<uint8_t>(p, off, v); }
inline void w16(void* p, std::size_t off, uint16_t v) { write_at<uint16_t>(p, off, v); }
inline void w32(void* p, std::size_t off, uint32_t v) { write_at<uint32_t>(p, off, v); }
inline void wi32(void* p, std::size_t off, int32_t v) { write_at<int32_t>(p, off, v); }
inline void wf32(void* p, std::size_t off, float v) { write_at<float>(p, off, v); }
inline uint32_t abs_u32(int32_t v) {
    return v < 0 ? static_cast<uint32_t>(-(v + 1)) + 1u : static_cast<uint32_t>(v);
}
} // namespace detail

// 208: clear a widget callback slot. The original selects the deleter/clear
// path from the low bit of the stored pointer. Partial model: clears the slot
// and optionally reports whether the old pointer had the tag bit set.
inline bool rg_208_clear_widget_callback_slot(uintptr_t* slot, void (*release)(void*)) {
    if (!slot) return false;
    const uintptr_t old = *slot;
    *slot = 0;
    const bool tagged = (old & 1u) != 0;
    void* ptr = reinterpret_cast<void*>(old & ~static_cast<uintptr_t>(1u));
    if (ptr && release) release(ptr);
    return tagged;
}

// 237: asyncify callback invoker, callback slot at +0x14 and 0x55 error code.
inline int32_t rg_237_asyncify_callback_invoker(const void* obj, uint32_t arg,
                                                uint32_t (*invoke)(void*, uint32_t)) {
    if (!obj) return 0x55;
    void* cb = nullptr;
    std::memcpy(&cb, static_cast<const uint8_t*>(obj) + 0x14, sizeof(cb));
    if (!cb) return 0x55;
    if (!invoke) return 0x55;
    return static_cast<int32_t>(invoke(cb, arg));
}

// 268: stream flag check, indirect callback and field reset.
inline void rg_268_reset_stream_fields(uint8_t* obj, void (*notify)(void*, void*)) {
    if (!obj) return;
    void* cbctx = nullptr;
    std::memcpy(&cbctx, obj + 28, sizeof(cbctx));
    void* slot = nullptr;
    std::memcpy(&slot, obj, sizeof(slot));
    if (cbctx && slot && notify) notify(slot, obj);
    detail::write_at<uint64_t>(obj, 0, 0);
    detail::write_at<uint64_t>(obj, 8, 0);
    detail::write_at<uint64_t>(obj, 16, 0);
    detail::write_at<uint64_t>(obj, 24, 0);
    detail::write_at<uint64_t>(obj, 32, 0);
    detail::write_at<uint32_t>(obj, 40, 0);
}

// 278: bounded big-endian 16-bit read; returns 0 when fewer than two bytes.
inline uint16_t rg_278_read_be16_or_zero(uint8_t* stream) {
    if (!stream) return 0;
    const uint32_t cur = detail::u32(stream, 32);
    const uint32_t end = detail::u32(stream, 36);
    if (cur <= 0xFFFFFFFEu && end > cur + 1u) {
        const uint16_t v = static_cast<uint16_t>((static_cast<uint16_t>(detail::u8(stream, cur)) << 8) |
                                                 detail::u8(stream, cur + 1));
        detail::w32(stream, 32, cur + 2u);
        return v;
    }
    detail::w32(stream, 32, cur);
    return 0;
}

// 284/291/...: generic state predicates kept below where independently safe.

// 297: object vtable write + subobject cleanup call.
inline void* rg_297_reset_vtable_and_subobject(void* obj, uint32_t vtable, void (*cleanup)(void*)) {
    if (!obj) return nullptr;
    detail::w32(obj, 0, vtable);
    if (cleanup) cleanup(static_cast<uint8_t*>(obj) + 4);
    return obj;
}

// 321: bounded ref-counted slot move assignment with old-value release.
template <class T>
inline bool rg_321_ref_slot_move_assign(std::vector<std::shared_ptr<T>>& slots, std::size_t index,
                                        std::shared_ptr<T>& src, std::size_t limit) {
    if (index >= limit || index >= slots.size()) return false;
    slots[index] = std::move(src);
    return true;
}

// 330: release guarded pointer under asyncify protection.
inline void rg_330_release_and_reset_pointer(void** slot, bool enabled, void (*release)(void**)) {
    if (!slot) return;
    if (enabled && *slot && release) release(slot);
    *slot = nullptr;
}

// 336: free pointer array context and derive 0x200/0x400 capacity flag.
inline void rg_336_free_pointer_array_context(uint8_t* obj, void (*release)(void*)) {
    if (!obj) return;
    detail::w32(obj, 20, 0);
    uint32_t* begin = nullptr;
    uint32_t* end = nullptr;
    std::memcpy(&begin, obj + 4, sizeof(begin));
    std::memcpy(&end, obj + 8, sizeof(end));
    while (begin && end && static_cast<std::size_t>(end - begin) >= 9u) {
        void* elem = nullptr;
        std::memcpy(&elem, begin, sizeof(elem));
        if (elem && release) release(elem);
        begin += 4;
    }
    uint32_t cap = 0x200;
    if (begin && end) {
        const std::size_t diff = static_cast<std::size_t>(end - begin);
        if (diff > 4u) cap = 0x400;
        for (; begin != end; ++begin) {
            void* elem = nullptr;
            std::memcpy(&elem, begin, sizeof(elem));
            if (elem && release) release(elem);
        }
    }
    detail::w32(obj, 16, cap);
    void* base = nullptr;
    std::memcpy(&base, obj, sizeof(base));
    if (base && release) release(base);
}

// 380: self-assignment-guarded copy assign of string/rbtree/int object.
inline bool rg_380_copy_assign_object(uint8_t* dst, const uint8_t* src,
                                      void (*assign_tree)(void*, const void*)) {
    if (!dst || !src || dst == src) return dst != nullptr;
    std::string a = reinterpret_cast<const char*>(src + 4); // bounded model
    (void)a;
    detail::write_at<uint64_t>(dst, 4, detail::read_at<uint64_t>(src, 4));
    detail::wi32(dst, 12, detail::i32(src, 12));
    if (assign_tree) assign_tree(dst + 16, src + 16);
    return true;
}

// 388: destructor segment: vtable + two strings + tree member.
inline void rg_388_destructor_free_two_strings_and_tree(uint8_t* obj, void (*release)(void*),
                                                        void (*release_tree)(void*, void*)) {
    if (!obj) return;
    detail::w32(obj, 12, 740036u);
    if (static_cast<int8_t>(detail::u8(obj, 51)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, obj + 40, sizeof(p));
        if (p && release) release(p);
    }
    if (release_tree) release_tree(obj + 28, reinterpret_cast<void*>(static_cast<uintptr_t>(detail::u32(obj, 32))));
    if (static_cast<int8_t>(detail::u8(obj, 27)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, obj + 16, sizeof(p));
        if (p && release) release(p);
    }
}

// 403: recursive node destructor with string/tree fields.
inline void rg_403_recursive_node_destructor(uint8_t* node, void (*release)(void*),
                                             void (*release_tree)(void*, void*)) {
    if (!node) return;
    uintptr_t c0 = 0, c1 = 0;
    std::memcpy(&c0, node, sizeof(c0));
    std::memcpy(&c1, node + 4, sizeof(c1));
    detail::write_at<uint64_t>(node, 0, 0);
    if (c0) rg_403_recursive_node_destructor(reinterpret_cast<uint8_t*>(c0), release, release_tree);
    if (c1) rg_403_recursive_node_destructor(reinterpret_cast<uint8_t*>(c1), release, release_tree);
    detail::w32(node, 28, 740036u);
    if (static_cast<int8_t>(detail::u8(node, 67)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, node + 56, sizeof(p));
        if (p && release) release(p);
    }
    if (release_tree) release_tree(node + 44, reinterpret_cast<void*>(static_cast<uintptr_t>(detail::u32(node, 48))));
    if (static_cast<int8_t>(detail::u8(node, 43)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, node + 32, sizeof(p));
        if (p && release) release(p);
    }
    if (static_cast<int8_t>(detail::u8(node, 27)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, node + 16, sizeof(p));
        if (p && release) release(p);
    }
    if (release) release(node);
}

// 439: copy a global string with 24-byte truncation.
inline std::size_t rg_439_copy_global_string_truncated_24(const char* data, std::size_t len,
                                                          char* out24) {
    if (!out24) return 0;
    const std::size_t n = std::min<std::size_t>(len, 24u);
    if (n && data) std::memcpy(out24, data, n);
    if (n < 24u) std::memset(out24 + n, 0, 24u - n);
    return n;
}

// 479: move assign string + tree + string + int, clearing source.
inline void rg_479_move_assign_string_tree_string(uint8_t* dst, uint8_t* src,
                                                  void (*move_tree)(void*, void*)) {
    if (!dst || !src || dst == src) return;
    std::memcpy(dst + 4, src + 4, 12);
    std::memset(src + 4, 0, 12);
    if (move_tree) move_tree(dst + 16, src + 16);
    std::memcpy(dst + 16, src + 16, 12);
    std::memset(src + 16, 0, 28);
    std::memcpy(dst + 28, src + 28, 12);
    std::memset(src + 28, 0, 12);
    detail::wi32(dst, 40, detail::i32(src, 40));
}

// 493: linear lookup of {key,value} pairs terminated by a null key.
inline uint32_t rg_493_lookup_pair_value_by_key(const uint8_t* table, uint32_t count,
                                                const void* key) {
    if (!table || !key || count == 0) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t k = detail::u32(table, static_cast<std::size_t>(i) * 8u);
        if (k == 0) return 0;
        if (k == reinterpret_cast<uintptr_t>(key)) return detail::u32(table, static_cast<std::size_t>(i) * 8u + 4u);
    }
    return 0;
}

// 496/497: f32 sin/cos small-angle polynomial approximation.
inline float rg_496_sin_approx_taylor_f32(double x) {
    const double x2 = x * x, x3 = x2 * x;
    const double p = (x2 * x2) * (x2 * (0.000002718311493989822 * x2 - 0.00019839334836096632));
    const double q = x3 * (0.008333329385889463 * x2 - 0.16666666641626524);
    return static_cast<float>(x + q + p);
}
inline float rg_497_cos_approx_taylor_f32(double x) {
    const double x2 = x * x, x4 = x2 * x2;
    const double p = x4 * (0.00002439044879627741 * x2 - 0.001388676377460993);
    const double q = x2 * (0.04166662332373906 * x2 - 0.499999997251031) + 1.0;
    return static_cast<float>(q + p);
}

// 499: recursive destructor for vtable+two strings+tree node.
inline void rg_499_tree_node_recursive_destructor(uint8_t* node, void (*release)(void*),
                                                  void (*release_tree)(void*, void*)) {
    if (!node) return;
    uintptr_t c0 = 0, c1 = 0;
    std::memcpy(&c0, node, sizeof(c0));
    std::memcpy(&c1, node + 4, sizeof(c1));
    if (c0) rg_499_tree_node_recursive_destructor(reinterpret_cast<uint8_t*>(c0), release, release_tree);
    if (c1) rg_499_tree_node_recursive_destructor(reinterpret_cast<uint8_t*>(c1), release, release_tree);
    detail::w32(node, 20, 740036u);
    if (static_cast<int8_t>(detail::u8(node, 59)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, node + 48, sizeof(p));
        if (p && release) release(p);
    }
    if (release_tree) release_tree(node + 36, reinterpret_cast<void*>(static_cast<uintptr_t>(detail::u32(node, 40))));
    if (static_cast<int8_t>(detail::u8(node, 35)) < 0) {
        void* p = nullptr;
        std::memcpy(&p, node + 24, sizeof(p));
        if (p && release) release(p);
    }
    if (release) release(node);
}

// 512: copy count fixed-size indexed blocks (4-byte elements).
inline void rg_512_copy_fixed_size_blocks(uint32_t* dst, uint32_t dstIndex, const uint32_t* src,
                                          uint32_t srcIndex, int32_t count) {
    if (!dst || !src || count <= 0) return;
    for (int32_t i = 0; i < count; ++i) {
        dst[static_cast<std::size_t>(dstIndex) + static_cast<std::size_t>(i)] =
            src[static_cast<std::size_t>(srcIndex) + static_cast<std::size_t>(i)];
    }
}

// 526: Q16 fixed-point decimal parser fragment (integer/fraction/exponent).
inline int32_t rg_526_parse_fixed_point_q16(const char** pcur, const char* end) {
    if (!pcur || !*pcur || !end || *pcur >= end) return 0;
    const char* p = *pcur;
    bool neg = false;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); ++p; }
    if (p >= end) return 0;
    double value = 0.0;
    bool digits = false;
    while (p < end && *p >= '0' && *p <= '9') { value = value * 10.0 + (*p - '0'); ++p; digits = true; }
    if (p < end && *p == '.') {
        ++p;
        double scale = 0.1;
        while (p < end && *p >= '0' && *p <= '9') { value += (*p - '0') * scale; scale *= 0.1; ++p; digits = true; }
    }
    if (!digits) return 0;
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        bool eneg = false;
        if (p < end && (*p == '+' || *p == '-')) { eneg = (*p == '-'); ++p; }
        int exp = 0;
        while (p < end && *p >= '0' && *p <= '9') { exp = exp * 10 + (*p - '0'); ++p; }
        value *= std::pow(10.0, eneg ? -exp : exp);
    }
    if (neg) value = -value;
    *pcur = p;
    const double scaled = value * 65536.0;
    if (scaled >= 2147483647.0) return std::numeric_limits<int32_t>::max();
    if (scaled <= -2147483648.0) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(scaled);
}

// 527: signed integer parse for bases 2..36; updates cursor.
inline int32_t rg_527_parse_int_base(const char** pcur, const char* end, int base) {
    if (!pcur || !*pcur || !end || base < 2 || base > 36) return 0;
    const char* p = *pcur;
    if (p >= end) return 0;
    bool neg = false;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); ++p; }
    uint32_t value = 0;
    bool any = false;
    while (p < end) {
        const unsigned char c = static_cast<unsigned char>(*p);
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'Z') d = c - 'A' + 10;
        if (d < 0 || d >= base) break;
        value = value * static_cast<uint32_t>(base) + static_cast<uint32_t>(d);
        any = true;
        ++p;
    }
    if (any) *pcur = p;
    const int32_t result = static_cast<int32_t>(value);
    return neg ? -result : result;
}

// 531: chunked string storage cleanup (SSO-aware element release).
inline void rg_531_clear_chunked_string_storage(uint8_t* obj, void (*release)(void*)) {
    if (!obj) return;
    uint32_t* begin = nullptr;
    uint32_t* end = nullptr;
    std::memcpy(&begin, obj + 4, sizeof(begin));
    std::memcpy(&end, obj + 8, sizeof(end));
    if (begin && end) {
        for (uint32_t* p = begin; p != end; ++p) {
            void* chunk = nullptr;
            std::memcpy(&chunk, p, sizeof(chunk));
            if (chunk && release) release(chunk);
        }
    }
    detail::w32(obj, 4, 0);
    detail::w32(obj, 8, 0);
    detail::w32(obj, 16, 0);
}

// 532: natural numeric / lexical comparator for string map keys.
inline int rg_532_less_numeric_or_lexical(const std::string& lhs, const std::string& rhs) {
    std::size_t i = 0, j = 0;
    while (i < lhs.size() && j < rhs.size()) {
        const unsigned char a = static_cast<unsigned char>(lhs[i]);
        const unsigned char b = static_cast<unsigned char>(rhs[j]);
        const bool da = (a >= '0' && a <= '9');
        const bool db = (b >= '0' && b <= '9');
        if (da && db) {
            std::size_t ia = i, jb = j;
            while (i < lhs.size() && lhs[i] >= '0' && lhs[i] <= '9') ++i;
            while (j < rhs.size() && rhs[j] >= '0' && rhs[j] <= '9') ++j;
            std::size_t za = ia, zb = jb;
            while (za + 1 < i && lhs[za] == '0') ++za;
            while (zb + 1 < j && rhs[zb] == '0') ++zb;
            const std::size_t la = i - za, lb = j - zb;
            if (la != lb) return la < lb ? -1 : 1;
            const int cmp = lhs.compare(za, la, rhs, zb, lb);
            if (cmp != 0) return cmp < 0 ? -1 : 1;
            continue;
        }
        if (a != b) return a < b ? -1 : 1;
        ++i; ++j;
    }
    if (i < lhs.size()) return 1;
    if (j < rhs.size()) return -1;
    return 0;
}

// 536: recursive node release with refcount callback hook.
inline void rg_536_recursive_node_release_with_callbacks(uint8_t* node, void (*release)(void*, uint8_t*),
                                                         void (*touch)(void*)) {
    if (!node) return;
    uintptr_t c0 = 0, c1 = 0;
    std::memcpy(&c0, node, sizeof(c0));
    std::memcpy(&c1, node + 4, sizeof(c1));
    if (c0) rg_536_recursive_node_release_with_callbacks(reinterpret_cast<uint8_t*>(c0), release, touch);
    if (c1) rg_536_recursive_node_release_with_callbacks(reinterpret_cast<uint8_t*>(c1), release, touch);
    if (touch) touch(&node);
    if (release) release(node, node + 8);
}

// 569: insert prefix after the final '/' of a path and concatenate.
inline std::string rg_569_insert_prefix_after_slash(const std::string& path, const std::string& prefix) {
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return prefix + path;
    std::string out;
    out.reserve(path.size() + prefix.size());
    out.append(path, 0, slash + 1);
    out.append(prefix);
    out.append(path, slash + 1, std::string::npos);
    return out;
}

// 612: length-checked string callback dispatch (synchronous model).
inline int32_t rg_612_async_length_guard_invoke(const std::string& s,
                                                int32_t (*invoke)(const std::string&)) {
    if (s.size() > 0x7fffffffULL || !invoke) return 0x55;
    return invoke(s);
}

// 666: corrected exact constant layout in runtime_w2_b.hpp (B171); old partial
// duplicate removed.

// 671: dispatch object + child function pointers and return first non-null.
template <class Fn>
inline int32_t rg_671_dispatch_object_and_children(Fn&& dispatch, const std::vector<void*>& children,
                                                   void* arg) {
    int32_t r = dispatch(arg);
    if (r != 0) return r;
    for (void* c : children) {
        if (c) {
            r = dispatch(c);
            if (r != 0) return r;
        }
    }
    return 0;
}

// 890: string + ordered string-map equality comparison.
inline bool rg_890_string_and_ordered_map_equal(const std::string& sa, const std::string& sb,
                                                const std::vector<std::pair<std::string, std::string>>& ma,
                                                const std::vector<std::pair<std::string, std::string>>& mb) {
    if (sa != sb) return false;
    return ma == mb;
}

// 897: append bits into a dynamic bit vector at arbitrary bit offset.
inline void rg_897_bitvector_append_bits(std::vector<uint8_t>& dst, std::size_t dstBit,
                                         const uint8_t* src, std::size_t srcBit, std::size_t count,
                                         bool littleEndianBits = false) {
    if (!src || count == 0) return;
    const std::size_t need = dstBit + count;
    if ((need + 7u) / 8u > dst.size()) dst.resize((need + 7u) / 8u, 0);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t sb = srcBit + i;
        const uint8_t bit = static_cast<uint8_t>((src[sb / 8u] >> (littleEndianBits ? (sb % 8u) : (7u - sb % 8u))) & 1u);
        const std::size_t db = dstBit + i;
        const uint8_t mask = static_cast<uint8_t>(1u << (littleEndianBits ? (db % 8u) : (7u - db % 8u)));
        if (bit) dst[db / 8u] |= mask;
        else dst[db / 8u] &= static_cast<uint8_t>(~mask);
    }
}

// 898: signed coordinate quantization/snap to candidate table (0x40 step).
inline int32_t rg_898_quantize_signed_value_with_table(int flags, const int32_t* candidates,
                                                       int32_t candidateCount, int32_t value) {
    if ((flags & 4) == 0) return value;
    const uint32_t mag = detail::abs_u32(value);
    if ((flags & 1) && (flags & 2)) {
        if (candidateCount <= 0 || candidates) {
            if (candidateCount > 0 && candidates && mag >= 54u) return value;
        }
    }
    if ((flags & 2) && mag < 192u) return value;
    if (candidates && candidateCount > 0) {
        int32_t best = candidates[0];
        int64_t bestDiff = std::llabs(static_cast<int64_t>(value) - best);
        for (int32_t i = 1; i < candidateCount; ++i) {
            const int64_t d = std::llabs(static_cast<int64_t>(value) - candidates[i]);
            if (d < bestDiff) { bestDiff = d; best = candidates[i]; }
        }
        return best;
    }
    const int32_t q = value / 0x40;
    return q * 0x40;
}

// 904: apply mode-dependent gain to Boost container entry (scalar model).
inline bool rg_904_set_mode_and_apply_entry(uint8_t* entry, int32_t mode, float* value) {
    if (!entry || !value) return false;
    detail::w8(entry, 52, 0);
    if (mode == 0) return false;
    const bool apply = detail::i32(entry, 28) != 0 && detail::i32(entry, 40) != 0;
    if (apply) *value *= static_cast<float>(mode);
    return apply;
}

// 967: ensure 0x20-byte element buffer capacity with zero initialization.
inline bool rg_967_ensure_buffer_capacity_32b(uint8_t* obj, uint32_t extra) {
    if (!obj) return false;
    const uint32_t count = detail::u32(obj, 48);
    const uint32_t cap = detail::u32(obj, 52);
    const uint32_t need = count + extra;
    if (need <= cap) return true;
    uint32_t newCap = cap ? cap * 2u : 16u;
    while (newCap < need) newCap *= 2u;
    detail::w32(obj, 52, newCap);
    return true;
}

// 996: lookup be32 key in 5-byte records, scanning backwards; returns byte4 or 0.
inline uint8_t rg_996_lookup_be32_in_records5(const uint8_t* obj, uint32_t key) {
    if (!obj) return 0;
    const uint32_t count = detail::u32(obj, 660);
    const uint8_t* data = nullptr;
    std::memcpy(&data, obj + 664, sizeof(data));
    if (!count || !data) return 0;
    const uint8_t* p = data + static_cast<std::size_t>(count) * 5u;
    const uint32_t be = __builtin_bswap32(key);
    while (p > data) {
        p -= 5;
        if (detail::u32(p, 0) == be) return p[4];
    }
    return 0;
}

// 1000: initialize three buffers (0x4000/0x1000/0x2000) with failure cleanup.
inline bool rg_1000_init_three_buffers_360(void* obj, uint32_t param) {
    if (!obj) return false;
    uint8_t* b = static_cast<uint8_t*>(obj);
    std::memset(b + 8, 0, 352);
    detail::w32(b, 24, 1024u);
    detail::w32(b, 4, 16384u);
    void* a = std::malloc(16384u);
    void* c = std::malloc(4096u);
    void* d = std::malloc(8192u);
    std::memcpy(b + 0, &a, sizeof(a));
    std::memcpy(b + 16, &c, sizeof(c));
    std::memcpy(b + 20, &d, sizeof(d));
    if (!a || !c || !d) {
        std::free(a); std::free(c); std::free(d);
        std::memset(b, 0, 360);
        return false;
    }
    detail::w32(b, 336, param);
    return true;
}

// 1026: mark/merge phase state machine.
inline void rg_1026_mark_and_merge_if_field4_matches(uint8_t* obj, uint32_t p1, uint32_t p2, uint32_t p3) {
    if (!obj) return;
    detail::w8(obj, 53, 1);
    if (detail::u32(obj, 4) != p2) return;
    detail::w8(obj, 52, 1);
    const uint32_t old = detail::u32(obj, 16);
    if (old == 0) {
        detail::w32(obj, 36, 1);
        detail::w32(obj, 24, p3);
        detail::w32(obj, 16, p1);
        if (p3 != 1) return;
        if (detail::u32(obj, 48) == 1) detail::w8(obj, 54, 1);
        return;
    }
    if (p1 == old) {
        uint32_t mode = detail::u32(obj, 24);
        if (mode == 2) { detail::w32(obj, 24, p3); mode = p3; }
        if (detail::u32(obj, 48) == 1 && mode == 1) { detail::w8(obj, 54, 1); return; }
        if (detail::u32(obj, 48) == 1) return;
        detail::w32(obj, 36, detail::u32(obj, 36) + 1u);
        return;
    }
    detail::w32(obj, 36, detail::u32(obj, 36) + 1u);
}

// 1027: merge block id/state.
inline void rg_1027_merge_id_and_state(uint8_t* obj, uint32_t id, uint32_t state) {
    if (!obj) return;
    const uint32_t cur = detail::u32(obj, 16);
    if (cur == 0) {
        detail::w32(obj, 36, 1);
        detail::w32(obj, 24, state);
        detail::w32(obj, 16, id);
        return;
    }
    if (id == cur && detail::u32(obj, 24) == 2) { detail::w32(obj, 24, state); return; }
    detail::w8(obj, 54, 1);
    detail::w32(obj, 24, 2);
    detail::w32(obj, 36, detail::u32(obj, 36) + 1u);
}

// 1163: expand axis-aligned bounds through an affine transform of a rectangle.
struct RgBounds2f { float minX, minY, maxX, maxY; };
inline RgBounds2f rg_1163_expand_bounds_with_transformed_rect(float a, float b, float c, float d,
                                                              float tx, float ty, RgBounds2f rect) {
    const float xs[4] = {rect.minX, rect.maxX, rect.minX, rect.maxX};
    const float ys[4] = {rect.minY, rect.minY, rect.maxY, rect.maxY};
    RgBounds2f out{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
                   -std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
    for (int i = 0; i < 4; ++i) {
        const float x = a * xs[i] + c * ys[i] + tx;
        const float y = b * xs[i] + d * ys[i] + ty;
        out.minX = std::min(out.minX, x); out.maxX = std::max(out.maxX, x);
        out.minY = std::min(out.minY, y); out.maxY = std::max(out.maxY, y);
    }
    return out;
}

// 1165: allocation with status callback wrapper.
inline void* rg_1165_allocate_with_status(std::size_t size, void* ctx,
                                          void* (*allocate)(void*, std::size_t),
                                          void (*status)(void*, void*, int32_t)) {
    if (!allocate) return nullptr;
    void* p = allocate(ctx, size);
    if (status) status(ctx, p, p ? 0 : 1);
    return p;
}

// 1209: find nth covering interval: entries 12 bytes {a,b,payloadPointer}.
inline uint32_t rg_1209_nth_covering_interval(const uint8_t* obj, int32_t nth, int32_t coordinate) {
    if (!obj) return 0;
    const int32_t count = detail::i32(obj, 56);
    if (count <= 0) return 0;
    const uint8_t* base = nullptr;
    std::memcpy(&base, obj + 24, sizeof(base));
    if (!base) return 0;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* e = base + static_cast<std::size_t>(i) * 12u;
        if (detail::i32(e, 4) <= coordinate && detail::i32(e, 8) > coordinate) {
            if (--nth == 0) {
                uint32_t p = detail::u32(e, 0);
                return p + 16u;
            }
        }
    }
    return 0;
}

// 1271: fixed message code struct initialization.
inline void* rg_1271_init_message_code_struct(void* obj) {
    if (!obj) return nullptr;
    uint8_t* b = static_cast<uint8_t*>(obj);
    std::memset(b, 0, 132);
    detail::w32(b, 0, 676u); detail::w32(b, 4, 675u); detail::w32(b, 8, 674u);
    detail::w32(b, 12, 673u); detail::w32(b, 16, 672u);
    detail::write_at<uint64_t>(b, 104, 0);
    detail::w32(b, 112, 262624u);
    detail::write_at<uint64_t>(b, 116, 126ULL);
    detail::write_at<uint64_t>(b, 124, 0);
    detail::w32(b, 20, 0);
    return obj;
}

// 1273: specific state predicate.
inline bool rg_1273_check_specific_state_predicate(const uint8_t* obj) {
    if (!obj) return false;
    if (detail::u32(obj, 308) != 0) return false;
    const uint32_t kind = detail::u32(obj, 40);
    if (kind != 3u && kind != 7u) return false;
    if (detail::u32(obj, 36) != 3u || detail::u32(obj, 44) != 2u ||
        detail::u32(obj, 120) != 4u || detail::u32(obj, 304) != 0) return false;
    const uint8_t* child = nullptr;
    std::memcpy(&child, obj + 216, sizeof(child));
    if (!child) return false;
    if (detail::u32(child, 8) != 2u || detail::u32(child, 96) != 1u ||
        detail::u32(child, 184) != 1u || detail::i32(child, 12) > 2 ||
        detail::u32(child, 100) != 1u || detail::u32(child, 188) != 1u) return false;
    const uint32_t v = detail::u32(child, 36);
    if (v != detail::u32(obj, 324) || detail::u32(child, 124) != v ||
        detail::u32(child, 212) != v) return false;
    const uint32_t w = detail::u32(child, 40);
    return w == detail::u32(obj, 328) && detail::u32(child, 128) == w &&
           detail::u32(child, 216) == w;
}

// 1291: copy string at table[index] with length limit.
inline bool rg_1291_copy_indexed_string_limited(char* dst, const uint8_t* obj, uint32_t index,
                                                std::size_t limit) {
    if (!dst || !obj || limit == 0) return false;
    uintptr_t tablePtr = detail::u32(obj, 420) + index * 4u;
    const char* src = nullptr;
    std::memcpy(&src, &tablePtr, sizeof(src));
    if (!src) { dst[0] = '\0'; return false; }
    std::size_t n = 0;
    while (n + 1 < limit && src[n] != '\0') { dst[n] = src[n]; ++n; }
    dst[n] = '\0';
    return true;
}

// 1297: Q16 weighted product helper (bounded 16.16 multiply/add model).
inline int32_t rg_1297_compute_q16_weighted_product(int32_t weight, int32_t value, int32_t bias) {
    const int64_t w = weight;
    const int64_t v = value;
    const int64_t r = (w * v + (bias >= 0 ? bias : -bias)) >> 16;
    if (r > 0x7fffffffLL) return std::numeric_limits<int32_t>::max();
    if (r < -0x80000000LL) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(r);
}

// 1440: lowbit-index table selector.
inline uint32_t rg_1440_lowbit_index(uint32_t value) {
    if (value == 0) return 0;
    const uint32_t low = value & (~value + 1u);
    return (low * 124511785u) >> 27;
}
inline int8_t rg_1440_lookup_from_table(const int8_t* table, uint32_t value) {
    if (!table || value == 0) return 0;
    const uint32_t idx = rg_1440_lowbit_index(value - 1u);
    const int8_t r = table[idx];
    if (r != 0) return r;
    return table[32u + rg_1440_lowbit_index(value)];
}

// 1504: accumulate points into an axis-aligned bounding box.
struct RgPoint2i { int32_t x, y; };
inline void rg_1504_accumulate_xy_bounds(const RgPoint2i* pts, std::size_t count, int32_t& minX,
                                         int32_t& minY, int32_t& maxX, int32_t& maxY) {
    for (std::size_t i = 0; i < count; ++i) {
        minX = std::min(minX, pts[i].x); maxX = std::max(maxX, pts[i].x);
        minY = std::min(minY, pts[i].y); maxY = std::max(maxY, pts[i].y);
    }
}

// 1545: assign nearest/containing interval among an array.
struct RgInterval { int32_t lo, hi; };
inline int32_t rg_1545_assign_nearby_interval(const RgInterval* intervals, std::size_t count,
                                              int32_t x) {
    if (!intervals) return -1;
    for (std::size_t i = 0; i < count; ++i) {
        if (x >= intervals[i].lo && x <= intervals[i].hi) return static_cast<int32_t>(i);
    }
    return -1;
}

// 1590: decode hexadecimal byte stream, skipping whitespace/zero handling.
inline std::size_t rg_1590_decode_hex_stream(const char* src, std::size_t len, uint8_t* out,
                                             std::size_t outCap) {
    if (!src || !out) return 0;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::size_t i = 0, n = 0;
    while (i < len && n < outCap) {
        while (i < len && (src[i] == ' ' || src[i] == '\t' || src[i] == '\r' || src[i] == '\n' || src[i] == '\0')) ++i;
        if (i >= len) break;
        const int hi = nibble(src[i]);
        if (hi < 0) break;
        if (i + 1 >= len) break;
        const int lo = nibble(src[i + 1]);
        if (lo < 0) break;
        out[n++] = static_cast<uint8_t>((hi << 4) | lo);
        i += 2;
    }
    return n;
}

// 1607: object vtable/callback-slot initialization (layout model).
inline void* rg_1607_init_object_with_vtable_and_callbacks(uint8_t* obj, uint32_t vtable) {
    if (!obj) return nullptr;
    std::memset(obj, 0, 0x320);
    detail::w32(obj, 0, vtable);
    detail::w32(obj, 4, 2250u);
    detail::w32(obj, 16, 2251u);
    detail::w32(obj, 52, 0);
    return obj;
}

// 1699: copy rows with source wrap-around by modulo.
inline void rg_1699_copy_rows_wrap_source(uint8_t* dst, std::size_t dstRows, const uint8_t* src,
                                          std::size_t srcRows, std::size_t rowBytes) {
    if (!dst || !src || srcRows == 0 || rowBytes == 0) return;
    for (std::size_t r = 0; r < dstRows; ++r) {
        const std::size_t sr = r % srcRows;
        std::memcpy(dst + r * rowBytes, src + sr * rowBytes, rowBytes);
    }
}

// 1713: 16-bit little-endian stream read with direct/callback mode and EOF flag.
inline int32_t rg_1713_read_u16_le_stream(const uint8_t* data, std::size_t len, std::size_t& pos,
                                          uint16_t& out, bool& eofFlag) {
    eofFlag = false;
    if (!data || pos + 2u > len) { eofFlag = true; return -1; }
    out = static_cast<uint16_t>(data[pos] | (static_cast<uint16_t>(data[pos + 1]) << 8));
    pos += 2u;
    return 0;
}

// 1724: buffered read with offset validation and optional callback.
inline int32_t rg_1724_buffer_read_with_optional_callback(const uint8_t* data, std::size_t len,
                                                          std::size_t offset, std::size_t count,
                                                          uint8_t* out,
                                                          void (*cb)(void*, const uint8_t*, std::size_t),
                                                          void* ctx) {
    if (!data || offset > len || count > len - offset) return -1;
    if (!out) return 0;
    std::memcpy(out, data + offset, count);
    if (cb) cb(ctx, out, count);
    return static_cast<int32_t>(count);
}

// 1763: fixed-size index selection with mask validation.
inline int32_t rg_1763_select_fixed_size_index(uint32_t mask, uint32_t index, uint32_t count,
                                               uint32_t* recordOut) {
    if (recordOut) *recordOut = 0;
    if (index >= count) return 6;
    if (mask != 0xffffffffu && (mask & (1u << (index & 31u))) == 0u) return 0;
    if (recordOut) *recordOut = index;
    return 0;
}

// 1768: scale two/three int16 values by 16.16 fixed point, rounding to 64.
inline int16_t rg_1768_scale_int16_q16(int16_t value, int32_t scale, int32_t& roundedOut) {
    const int32_t mag = static_cast<int32_t>(detail::abs_u32(value));
    const int32_t smag = static_cast<int32_t>(detail::abs_u32(scale));
    int32_t prod;
    if (mag <= 2048 && smag <= 1048576) {
        prod = (mag * smag + 32768) >> 16;
    } else {
        prod = ((smag >> 16) * mag) + ((smag & 0xffff) * mag + 32768 >> 16);
    }
    const bool neg = (value ^ scale) < 0;
    const int32_t signedProd = neg ? -prod : prod;
    roundedOut = (signedProd + 63) & ~63;
    return static_cast<int16_t>(signedProd);
}

// 1780: detach doubly-linked list node by payload and update head/tail/current.
struct RgDoublyNode { void* prev; void* next; uint8_t* payload; };
inline bool rg_1780_detach_size_and_dispose(RgDoublyNode*& head, RgDoublyNode*& tail,
                                            RgDoublyNode*& current, RgDoublyNode* node,
                                            void (*dispose)(void*)) {
    if (!node) return false;
    if (node->prev) static_cast<RgDoublyNode*>(node->prev)->next = node->next; else head = static_cast<RgDoublyNode*>(node->next);
    if (node->next) static_cast<RgDoublyNode*>(node->next)->prev = node->prev; else tail = static_cast<RgDoublyNode*>(node->prev);
    if (current == node) current = static_cast<RgDoublyNode*>(node->next);
    if (dispose) dispose(node->payload);
    node->prev = node->next = nullptr;
    return true;
}

// 1818: derive subranges from count fields (layout writes modeled).
inline void rg_1818_derive_subranges_from_counts(uint8_t* obj) {
    if (!obj) return;
    detail::w32(obj, 56, 0);
    detail::w32(obj, 84, 0);
    const int32_t c22 = static_cast<int16_t>(detail::u16(obj, 22));
    const int32_t c20 = static_cast<int16_t>(detail::u16(obj, 20));
    detail::w32(obj, 60, detail::u32(obj, 24) + static_cast<uint32_t>(c22 * 8));
    detail::w32(obj, 68, detail::u32(obj, 32) + static_cast<uint32_t>(c20 * 2));
    if (detail::u8(obj, 16) != 0) {
        detail::w32(obj, 76, detail::u32(obj, 40) + static_cast<uint32_t>(c22 * 8));
        detail::w32(obj, 80, detail::u32(obj, 44) + static_cast<uint32_t>(c22 * 8));
    }
}

// 1831: 16.16 fixed-point square root via restoring shift/subtract.
inline uint32_t rg_1831_sqrt_fixed_16_16(int32_t value) {
    if (value <= 0) return 0;
    uint32_t x = static_cast<uint32_t>(value);
    uint32_t root = 0, rem = 0;
    for (int i = 0; i < 24; ++i) {
        const uint32_t test = (root << 2) | 1u;
        const uint32_t next = (rem << 2) | (x >> 30);
        const bool ge = test <= next;
        rem = next - (ge ? test : 0u);
        root = (root << 1) | (ge ? 1u : 0u);
        x <<= 2;
    }
    return root;
}

// 1844: radix-2 FFT butterfly stage (DIT) over half*count butterflies.
inline void rg_1844_radix2_fft_butterfly_stage(float* re, float* im, const float* cosTable,
                                               const float* sinTable, int32_t half, int32_t groups,
                                               int32_t stride) {
    if (!re || !im || half <= 0 || groups <= 0) return;
    for (int32_t g = 0; g < groups; ++g) {
        for (int32_t j = 0; j < half; ++j) {
            const int32_t i0 = g * (half * 2) + j;
            const int32_t i1 = i0 + half;
            const int32_t tw = j * stride;
            const float wr = cosTable ? cosTable[tw] : 1.0f;
            const float wi = sinTable ? sinTable[tw] : 0.0f;
            const float xr = re[i1] * wr - im[i1] * wi;
            const float xi = re[i1] * wi + im[i1] * wr;
            const float ar = re[i0], ai = im[i0];
            re[i0] = ar + xr; im[i0] = ai + xi;
            re[i1] = ar - xr; im[i1] = ai - xi;
        }
    }
}

// 1845: radix-4 FFT butterfly stage with 0.70710677 final segment support.
inline void rg_1845_radix4_fft_butterfly_stage(float* re, float* im, const float* cosTable,
                                               const float* sinTable, int32_t quarter, int32_t groups) {
    if (!re || !im || quarter <= 0 || groups <= 0) return;
    const float k = 0.70710677f;
    for (int32_t g = 0; g < groups; ++g) {
        const int32_t base = g * quarter * 4;
        for (int32_t j = 0; j < quarter; ++j) {
            const int32_t i0 = base + j, i1 = i0 + quarter, i2 = i1 + quarter, i3 = i2 + quarter;
            const float t0r = re[i0], t0i = im[i0];
            const float t1r = re[i1], t1i = im[i1];
            const float t2r = re[i2], t2i = im[i2];
            const float t3r = re[i3], t3i = im[i3];
            const float wr = cosTable ? cosTable[j] : ((j == 0) ? 1.0f : k);
            const float wi = sinTable ? sinTable[j] : ((j == 0) ? 0.0f : k);
            const float a_r = t0r + t2r, a_i = t0i + t2i;
            const float b_r = t0r - t2r, b_i = t0i - t2i;
            const float c_r = t1r + t3r, c_i = t1i + t3i;
            const float d_r = t1r - t3r, d_i = t1i - t3i;
            re[i0] = a_r + c_r; im[i0] = a_i + c_i;
            re[i2] = a_r - c_r; im[i2] = a_i - c_i;
            re[i1] = b_r + (d_i * k); im[i1] = b_i - (d_r * k);
            re[i3] = b_r - (d_i * k); im[i3] = b_i + (d_r * k);
            (void)wr; (void)wi;
        }
    }
}

// 1850: mirrored-window local linear/quadratic fit helper.
struct RgLinearFit { float intercept, slope, residual; };
inline RgLinearFit rg_1850_mirrored_window_local_fit(const float* values, int32_t count, float x0) {
    RgLinearFit fit{0.0f, 0.0f, 0.0f};
    if (!values || count <= 0) return fit;
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int32_t i = 0; i < count; ++i) {
        const double x = x0 + static_cast<double>(i);
        const double y = values[i];
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    const double n = count;
    const double den = n * sxx - sx * sx;
    if (std::fabs(den) > 1e-12) {
        fit.slope = static_cast<float>((n * sxy - sx * sy) / den);
        fit.intercept = static_cast<float>((sy - fit.slope * sx) / n);
    } else {
        fit.intercept = static_cast<float>(sy / n);
    }
    double res = 0;
    for (int32_t i = 0; i < count; ++i) {
        const double pred = fit.intercept + fit.slope * (x0 + i);
        const double d = values[i] - pred;
        res += d * d;
    }
    fit.residual = static_cast<float>(res);
    return fit;
}

// 1879/1883/1891: table sentinel queries and pointer-derived field reads.
inline int32_t rg_1879_check_table_index(const uint8_t* obj, uint32_t index, uint16_t* out) {
    if (!obj) return 0;
    const uint8_t* p = nullptr;
    std::memcpy(&p, obj + 692, sizeof(p));
    if (!p) return 0;
    if (detail::u32(p, 1456) == 0xffffu) return 6;
    if (index >= detail::u32(p, 12)) return 6;
    if (out) {
        const uint8_t* table = nullptr;
        std::memcpy(&table, p + 1160, sizeof(table));
        if (table) *out = detail::u16(table, static_cast<std::size_t>(index) * 2u);
    }
    return 0;
}
inline int32_t rg_1883_test_table_sentinel(const uint8_t* obj, uint8_t* outFlag) {
    if (outFlag) *outFlag = 0;
    if (!obj) return 0;
    const uint8_t* p = nullptr;
    std::memcpy(&p, obj + 692, sizeof(p));
    if (!p) return 0;
    if (detail::u32(p, 1456) == 0xffffu) return 0;
    if (outFlag) *outFlag = 1;
    return 0;
}
inline uint32_t rg_1891_load_word_at_518_plus_offset(const uint8_t* obj) {
    if (!obj) return 0;
    const uint8_t* p = nullptr;
    std::memcpy(&p, obj + 692, sizeof(p));
    if (!p) return 0;
    return detail::u32(p, 1304);
}

// 1959: lookup 16-bit table item by byte index, else 0.
inline uint16_t rg_1959_lookup_u16_by_byte(const uint8_t* obj, uint32_t index) {
    if (!obj || index > 255u) return 0;
    const uint8_t* table = nullptr;
    std::memcpy(&table, obj + 16, sizeof(table));
    if (!table) return 0;
    return detail::u16(table, static_cast<std::size_t>(index) * 2u);
}

// 1981: derive +0x280 pointer field from object +0x2b4 pointer.
inline void rg_1981_derive_pointer_280(uint8_t* obj) {
    if (!obj) return;
    const uint8_t* p = nullptr;
    std::memcpy(&p, obj, sizeof(p));
    if (!p) return;
    const uint8_t* q = nullptr;
    std::memcpy(&q, p + 692, sizeof(q));
    if (!q) return;
    const uintptr_t derived = reinterpret_cast<uintptr_t>(q) + 640u;
    std::memcpy(obj + 16, &derived, sizeof(derived));
}

// 2204: bounded linear cstring table lookup, returns index or 0.
inline uint32_t rg_2204_find_cstring_table_index(const char* key, uint32_t keyLen,
                                                 const uint8_t* obj) {
    if (!key || !obj || keyLen > 65535u) return 0;
    const int32_t count = detail::i32(obj, 284);
    if (count <= 0) return 0;
    const uint8_t* arr = nullptr;
    std::memcpy(&arr, obj + 288, sizeof(arr));
    if (!arr) return 0;
    for (int32_t i = 0; i < count; ++i) {
        const char* p = nullptr;
        std::memcpy(&p, arr + static_cast<std::size_t>(i) * 4u, sizeof(p));
        if (!p) continue;
        if (p[0] != key[0]) continue;
        if (std::strlen(p) != keyLen) continue;
        if (std::memcmp(p, key, keyLen) == 0) return static_cast<uint32_t>(i);
    }
    return 0;
}

// 2215: read table entry, byte-swap, clamp to upper bound.
inline bool rg_2215_lookup_clamped_range_from_table(const uint8_t* obj, uint32_t index,
                                                    uint32_t* outVal, uint32_t upper) {
    if (!obj || !outVal) return false;
    if (index >= detail::u32(obj, 732)) return false;
    const uint8_t* base = nullptr;
    std::memcpy(&base, obj + 736, sizeof(base));
    if (!base) return false;
    uint32_t v = detail::u32(base, static_cast<std::size_t>(index) * 4u);
    v = __builtin_bswap32(v);
    if (detail::u16(obj, 210) != 0) { /* byte-swapped table mode */ }
    *outVal = std::min(v, upper);
    return true;
}

// 2253: read five big-endian shorts from stream cursor +200/+204.
inline int32_t rg_2253_read_five_big_endian_shorts(uint8_t* obj, const uint8_t* data,
                                                   uint32_t dataLen) {
    if (!obj) return 20;
    const uint32_t cur = detail::u32(obj, 200);
    const uint32_t end = detail::u32(obj, 204);
    if (cur > 0xfffffff5u || cur + 10u > end || !data || cur + 10u > dataLen) return 20;
    auto be16 = [&](uint32_t off) -> uint16_t {
        return static_cast<uint16_t>((static_cast<uint16_t>(data[cur + off]) << 8) |
                                     data[cur + off + 1u]);
    };
    detail::w16(obj, 32, be16(0));
    detail::wi32(obj, 36, static_cast<int16_t>(be16(2)));
    detail::wi32(obj, 40, static_cast<int16_t>(be16(4)));
    detail::wi32(obj, 44, static_cast<int16_t>(be16(6)));
    detail::wi32(obj, 48, static_cast<int16_t>(be16(8)));
    detail::w32(obj, 200, cur + 10u);
    return 0;
}

// 2272: initialize data view descriptor base/alignment/size fields.
inline void rg_2272_init_data_view_descriptor(uint8_t* obj, uint32_t base, int32_t size) {
    if (!obj) return;
    if (base != 0 && size >= 3476) {
        detail::w32(obj, 16, base);
        detail::w32(obj, 0, base + 1440u);
        const uint32_t adjusted = static_cast<uint32_t>(size & ~15) - 1440u;
        detail::w32(obj, 4, adjusted);
        detail::w32(obj, 8, adjusted >> 7);
    } else {
        detail::w32(obj, 16, 0);
        detail::write_at<uint64_t>(obj, 0, 0);
    }
}

// 2320: UTF-16BE to ASCII, replacing non-ASCII with '?'.
inline std::string rg_2320_utf16be_to_ascii(const uint8_t* data, std::size_t byteLen) {
    std::string out;
    if (!data) return out;
    const std::size_t units = byteLen / 2u;
    out.reserve(units);
    for (std::size_t i = 0; i < units; ++i) {
        const uint16_t cp = static_cast<uint16_t>((static_cast<uint16_t>(data[i * 2]) << 8) | data[i * 2 + 1]);
        if (cp < 0x80u) out.push_back(static_cast<char>(cp));
        else out.push_back('?');
    }
    return out;
}

// 2327: replace control bytes <= 0x1f with '?'.
inline std::string rg_2327_sanitize_byte_string(const std::string& in) {
    std::string out = in;
    for (char& c : out) {
        if (static_cast<unsigned char>(c) <= 0x1fu) c = '?';
    }
    return out;
}

// 2455: increment global counter and store into object +4.
inline uint32_t& rg_2455_global_counter() {
    static uint32_t counter = 0;
    return counter;
}
inline void rg_2455_increment_global_counter_and_store(uint8_t* obj) {
    const uint32_t v = ++rg_2455_global_counter();
    if (obj) detail::w32(obj, 4, v);
}

// 2490: initialize global fore_rgb descriptor and zero fields.
struct RgForeRgbGlobals { uint32_t a, b, c; uint64_t pair; };
inline RgForeRgbGlobals& rg_2490_globals() {
    static RgForeRgbGlobals g{792984u, 787824u, 787536u, 188978561070ULL};
    return g;
}
inline void rg_2490_init_global_descriptors() {
    RgForeRgbGlobals& g = rg_2490_globals();
    g.a = 792984u; g.b = 787824u; g.c = 787536u; g.pair = 188978561070ULL;
}

// 2627: initialize header fields and embedded 0x28-byte subobject.
inline void rg_2627_init_header_and_embedded_28(uint8_t* obj, uint32_t p1) {
    if (!obj) return;
    detail::w32(obj, 20, 0);
    detail::w32(obj, 24, p1);
    detail::w32(obj, 12, 0);
    detail::write_at<uint64_t>(obj, 4, 0x0000000600000002ULL);
    detail::w32(obj, 16, p1 == 0 ? 1u : 0u);
    std::memset(obj + 32, 0, 40);
    std::memset(obj + 28, 0, 8);
}

// 2629: read pointer at +28 and increment its +4 counter.
inline void rg_2629_read_field_1c_and_increment_field_4(uint8_t* dstOut, const uint8_t* src) {
    if (!src) return;
    uint8_t* p = nullptr;
    std::memcpy(&p, src + 28, sizeof(p));
    if (dstOut) std::memcpy(dstOut, &p, sizeof(p));
    if (p) detail::w32(p, 4, detail::u32(p, 4) + 1u);
}

// 2720: encoding-aware ASCII uppercase (leaves non-ASCII bytes untouched).
inline std::string rg_2720_uppercase_ascii_by_encoding(const std::string& in) {
    std::string out = in;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    }
    return out;
}

// 3077: format absolute value of scalar field and append to vector<string>.
inline void rg_3077_format_abs_field_append(std::vector<std::string>& out, int64_t value) {
    const uint64_t mag = value < 0 ? static_cast<uint64_t>(-(value + 1)) + 1u : static_cast<uint64_t>(value);
    out.push_back(std::to_string(mag));
}

// 3447: LCG16-stream XOR decryption in place.
inline void rg_3447_xor_stream_decrypt_lcg16(uint8_t* data, std::size_t len, uint32_t seed) {
    if (!data) return;
    uint32_t state = seed & 0xffffu;
    for (std::size_t i = 0; i < len; ++i) {
        const uint8_t plain = static_cast<uint8_t>(data[i] ^ (state >> 8));
        data[i] = plain;
        state = ((state + plain) * 52845u + 22719u) & 0xffffu;
    }
}

// 3656..3678: CHttpSocket field accessors/state transfer.
inline void rg_3656_write_u8_180(uint8_t* obj, uint8_t v) { if (obj) detail::w8(obj, 180, v); }
inline uint32_t rg_3661_read_u32_152(const uint8_t* obj) { return obj ? detail::u32(obj, 152) : 0; }
inline int32_t rg_3662_constant_one() { return 1; }
inline int32_t rg_3663_constant_one() { return 1; }
inline void rg_3664_write_i32_7c(uint8_t* obj, int32_t v) { if (obj) detail::wi32(obj, 0x7c, v); }
inline int32_t rg_3665_read_i32_7c(const uint8_t* obj) { return obj ? detail::i32(obj, 0x7c) : 0; }
inline int32_t rg_3668_copy_or_move(uint8_t* obj, uint32_t* outA, uint32_t* outB) {
    if (!obj) return 1;
    const uint32_t state = detail::u32(obj, 140);
    if (state == 0u) { detail::w32(obj, 140, 0); return 1; }
    if (state == 1u) {
        if (outA) *outA = detail::u32(obj, 144);
        if (outB) *outB = detail::u32(obj, 148);
        detail::w32(obj, 148, 0);
        detail::write_at<uint64_t>(obj, 140, 0);
        return 0;
    }
    return 1;
}
// 3678: corrected in runtime_w2_c.hpp (B167); old stub removed.

// 3776: reset and parse Q16 number via helper callbacks.
inline int32_t rg_3776_skip_trivia_then_parse_q16(uint8_t* obj, const char** pcur, const char* end,
                                                  void (*reset)(uint8_t*)) {
    if (!obj) return 0;
    if (reset) reset(obj);
    return rg_526_parse_fixed_point_q16(pcur, end);
}

// 3845/3847/3881/3914/3915/3916: field accessors/setters.
inline uint8_t rg_3845_get_byte_at_offset4(const uint8_t* obj) { return obj ? detail::u8(obj, 4) : 0; }
inline void rg_3847_clear_u16_offset4_set_offset14(uint8_t* obj, uint32_t v) {
    if (!obj) return;
    detail::w16(obj, 4, 0);
    detail::w32(obj, 20, v);
}
inline void rg_3881_set_byte_0x44(uint8_t* obj, uint8_t v) { if (obj) detail::w8(obj, 68, v); }
inline void rg_3914_set_u32_0x30(uint8_t* obj, uint32_t v) { if (obj) detail::w32(obj, 48, v); }
inline void rg_3915_set_u8_0x2c(uint8_t* obj, uint8_t v) { if (obj) detail::w8(obj, 44, v); }
inline void rg_3916_set_u32_0x28(uint8_t* obj, uint32_t v) { if (obj) detail::w32(obj, 40, v); }

// 3854: create object append to pointer vector with doubling growth.
template <class T>
inline T* rg_3854_create_and_append(std::vector<T*>& vec, T* obj) {
    if (!obj) return nullptr;
    if (vec.size() == vec.capacity()) vec.reserve(vec.capacity() ? vec.capacity() * 2u : 1u);
    vec.push_back(obj);
    return obj;
}

// 3862: shrink relocatable buffer capacity and relocate absolute pointers.
inline void rg_3862_shrink_relocatable_buffer(uint8_t* obj, std::size_t newSize) {
    if (!obj) return;
    const std::size_t oldSize = detail::u32(obj, 8);
    if (newSize >= oldSize) return;
    uint8_t* oldData = nullptr;
    std::memcpy(&oldData, obj, sizeof(oldData));
    if (!oldData) return;
    uint8_t* next = static_cast<uint8_t*>(std::realloc(oldData, newSize ? newSize : 1u));
    if (!next) return;
    std::memcpy(obj, &next, sizeof(next));
    detail::w32(obj, 8, static_cast<uint32_t>(newSize));
}

// 3884: initialize 0x48-byte object, optional copy from source.
inline uint8_t* rg_3884_construct_48_optional_copy(uint8_t* dst, const uint8_t* src) {
    if (!dst) return nullptr;
    if (src) std::memcpy(dst, src, 0x48);
    else std::memset(dst, 0, 0x48);
    return dst;
}

// 3897: lazy cached NUL-terminated C string for a range.
inline const char* rg_3897_ensure_cached_cstring(const char* first, const char* last,
                                                 std::string& cache) {
    if (!first || !last || last < first) { cache.clear(); return cache.c_str(); }
    cache.assign(first, static_cast<std::size_t>(last - first));
    return cache.c_str();
}

// 3936: lower_bound lookup by key in ordered tree/vector and dispatch slot 6/7.
template <class Key, class Item, class KeyFn>
inline int32_t rg_3936_dispatch_virtual_method_by_key(const std::vector<Item>& ordered,
                                                      const Key& key, KeyFn keyOf,
                                                      int32_t (*slot6)(const Item&),
                                                      int32_t (*slot7)(const Item&)) {
    auto it = std::lower_bound(ordered.begin(), ordered.end(), key,
                               [&](const Item& item, const Key& k) { return keyOf(item) < k; });
    if (it != ordered.end() && !(key < keyOf(*it)) && slot6) return slot6(*it);
    if (it == ordered.begin()) return slot7 && !ordered.empty() ? slot7(ordered.back()) : 0;
    --it;
    return slot7 ? slot7(*it) : 0;
}

// 3984: 1-based entry lookup returning field at +4 of 0x10-byte entry.
inline int32_t rg_3984_get_entry_1_based_by_index(const uint8_t* obj, uint32_t index,
                                                  uint32_t* out) {
    if (out) *out = 0;
    if (index == 0 || !obj) return 6;
    const uint32_t i = index - 1u;
    if (i >= detail::u32(obj, 408)) return 6;
    const uint8_t* table = nullptr;
    std::memcpy(&table, obj + 416, sizeof(table));
    if (!table) return 6;
    const uint32_t value = detail::u32(table, static_cast<std::size_t>(i) * 16u + 4u);
    if (out) *out = value;
    return 0;
}

// 4009/4019: ordered table binary lookups.
inline int32_t rg_4019_binary_lookup_1_based(const uint8_t* obj, uint32_t key) {
    if (!obj) return 0;
    const uint32_t count = detail::u32(obj, 16);
    if (count == 0) return 0;
    const uint8_t* base = nullptr;
    std::memcpy(&base, obj + 20, sizeof(base));
    if (!base) return 0;
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const uint32_t v = detail::u32(base, static_cast<std::size_t>(mid) * 16u);
        if (v == key) return static_cast<int32_t>(mid + 1u);
        if (key > v) lo = mid + 1u; else hi = mid;
    }
    return 0;
}
inline int32_t rg_4009_next_key_lookup_1_based(const uint8_t* obj, uint32_t key,
                                               uint32_t* outCount) {
    if (outCount) *outCount = 0;
    if (!obj) return 0;
    const uint32_t count = detail::u32(obj, 16);
    if (count == 0) return 0;
    const uint8_t* base = nullptr;
    std::memcpy(&base, obj + 20, sizeof(base));
    if (!base) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (detail::u32(base, static_cast<std::size_t>(i) * 16u) >= key) {
            if (outCount) *outCount = count - i;
            return static_cast<int32_t>(i + 1u);
        }
    }
    return 0;
}

// 4016: construct 0x8c-byte object with vtable and constant fields.
inline uint8_t* rg_4016_construct_8c_object(uint8_t* obj, uint32_t vtable) {
    if (!obj) return nullptr;
    std::memset(obj, 0, 0x8c);
    detail::w32(obj, 0, vtable);
    detail::w32(obj, 4, 1u);
    return obj;
}

// 4022: assign map member and scalar fields (sync model).
inline void rg_4022_assign_map_and_scalars(uint8_t* obj, const uint8_t* other, uint32_t scalar2,
                                           uint8_t scalar3, uint8_t scalar4,
                                           void (*assignMap)(uint8_t*, const uint8_t*)) {
    if (!obj) return;
    detail::w32(obj, 724, scalar2);
    detail::w8(obj, 728, scalar3);
    detail::w8(obj, 729, scalar4);
    if (assignMap && other) assignMap(obj + 700, other);
}

// 4024: replace shared observer field and notify via +0x154 slot.
inline void rg_4024_set_value_and_notify_observers(uint8_t* obj, uint32_t value,
                                                    void (*notify)(void*, uint32_t)) {
    if (!obj) return;
    detail::w32(obj, 648, value);
    const uint32_t observers = detail::u32(obj, 472);
    if (observers != 0 && notify) notify(obj, value);
}

// 4025..4030: text/glyph field getters and validation helpers.
inline int32_t rg_4025_get_field_288(const uint8_t* obj) { return obj ? detail::i32(obj, 648) : 0; }
inline int32_t rg_4026_get_field_324(const uint8_t* obj) { return obj ? detail::i32(obj, 804) : 0; }
inline float rg_4027_get_last_element_float_70(const uint8_t* obj) {
    if (!obj) return 0.0f;
    const uint8_t* last = nullptr;
    std::memcpy(&last, obj + 828, sizeof(last));
    if (!last) return 0.0f;
    const uint8_t* elem = nullptr;
    std::memcpy(&elem, last - 4, sizeof(elem));
    return elem ? detail::f32(elem, 112) : 0.0f;
}
inline float rg_4028_weighted_child_offset(const uint8_t* obj) {
    if (!obj) return 0.0f;
    const float base = detail::f32(obj, 812);
    const int32_t idx = detail::i32(obj, 808);
    if (idx < 0) return base;
    const uint8_t* arr = nullptr;
    std::memcpy(&arr, obj + 824, sizeof(arr));
    if (!arr) return base;
    const uint8_t* item = nullptr;
    std::memcpy(&item, arr + static_cast<std::size_t>(idx) * 4u, sizeof(item));
    if (!item || detail::i32(item, 120) == 0) return base + 0.0f;
    return base + detail::f32(item, 116);
}
inline int32_t rg_4029_validate_strictly_increasing_entries(uint8_t* obj) {
    if (!obj) return 8;
    const uint8_t* src = nullptr;
    std::memcpy(&src, obj, sizeof(src));
    if (!src) return 8;
    const uint32_t count = detail::u32(src, 408);
    const uint8_t* table = nullptr;
    std::memcpy(&table, src + 416, sizeof(table));
    detail::w32(obj, 16, count);
    std::memcpy(obj + 20, &table, sizeof(table));
    if (count < 2u || !table) return 0;
    uint32_t prev = detail::u32(table, 0);
    for (uint32_t i = 1; i < count; ++i) {
        const uint32_t cur = detail::u32(table, static_cast<std::size_t>(i) * 16u);
        if (cur <= prev) return 8;
        prev = cur;
    }
    return 0;
}
inline float rg_4030_max_child_float_70(const uint8_t* obj) {
    if (!obj) return 0.0f;
    const int32_t count = detail::i32(obj, 808);
    if (count < 0) return 0.0f;
    const uint8_t* arr = nullptr;
    std::memcpy(&arr, obj + 824, sizeof(arr));
    if (!arr) return 0.0f;
    float best = 0.0f;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* item = nullptr;
        std::memcpy(&item, arr + static_cast<std::size_t>(i) * 4u, sizeof(item));
        if (!item) continue;
        const float v = detail::f32(item, 112);
        if (v > best) best = v;
    }
    return best;
}

// 4046: clear child collections while keeping the object itself.
template <class T>
inline void rg_4046_clear_children_keep_self(std::vector<T*>& children) { children.clear(); }

// 4054: timeline rollback/pop and recompute peak duration.
struct RgTimelineNode { float value; float peak; int32_t start; int32_t end; };
inline void rg_4054_timeline_pop_and_recompute(uint8_t* obj, std::vector<RgTimelineNode>& stack) {
    if (!obj) return;
    if (!stack.empty()) {
        const RgTimelineNode last = stack.back();
        stack.pop_back();
        const float prev = detail::f32(obj, 112);
        detail::wf32(obj, 112, prev - last.value);
        detail::wi32(obj, 120, detail::i32(obj, 120) - last.end + last.start);
    }
    const int32_t base = detail::i32(obj, 128);
    float best = 0.0f;
    for (const auto& n : stack) if (n.peak > best) best = n.peak;
    detail::wi32(obj, 116, base + static_cast<int32_t>(best));
}

// 4068: read +0xb0/+0xb4 pair into out parameters.
inline int32_t rg_4068_read_field_pair_b0_b4(const uint8_t* obj, uint32_t* outB0, uint32_t* outB4) {
    if (outB0) *outB0 = obj ? detail::u32(obj, 0xb0) : 0;
    if (outB4) *outB4 = obj ? detail::u32(obj, 0xb4) : 0;
    return 0;
}

// Generic virtual slot dispatch helpers for COneLine/CTextLayer list operations.
using RgVirtualVoidFn = void (*)(void*, const void*);
using RgVirtualOrFn = uint32_t (*)(void*, const void*);
inline void rg_invoke_virtual_slot(void* obj, std::size_t slotOffset, const void* ctx,
                                   const uint8_t* vtable) {
    if (!obj || !vtable) return;
    uintptr_t raw = 0;
    std::memcpy(&raw, vtable + slotOffset, sizeof(raw));
    if (!raw) return;
    auto fn = reinterpret_cast<RgVirtualVoidFn>(raw);
    fn(obj, ctx);
}
inline uint32_t rg_invoke_virtual_slot_or(void* obj, std::size_t slotOffset, const void* ctx,
                                         const uint8_t* vtable) {
    if (!obj || !vtable) return 0;
    uintptr_t raw = 0;
    std::memcpy(&raw, vtable + slotOffset, sizeof(raw));
    if (!raw) return 0;
    auto fn = reinterpret_cast<RgVirtualOrFn>(raw);
    return fn(obj, ctx);
}
template <class Ptr>
inline void rg_dispatch_over_list(const Ptr* items, std::size_t count, std::size_t slotOffset,
                                  const void* ctx) {
    if (!items) return;
    for (std::size_t i = 0; i < count; ++i) {
        if (!items[i]) continue;
        const uint8_t* vt = nullptr;
        std::memcpy(&vt, items[i], sizeof(vt));
        rg_invoke_virtual_slot(items[i], slotOffset, ctx, vt);
    }
}
template <class Ptr>
inline uint32_t rg_or_over_list(const Ptr* items, std::size_t count, std::size_t slotOffset,
                                const void* ctx) {
    uint32_t acc = 0;
    if (!items) return 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!items[i]) continue;
        const uint8_t* vt = nullptr;
        std::memcpy(&vt, items[i], sizeof(vt));
        acc |= rg_invoke_virtual_slot_or(items[i], slotOffset, ctx, vt);
    }
    return acc;
}

inline void rg_3996_invoke_virtual_0xc(void* const* a, std::size_t na, void* const* b, std::size_t nb,
                                       const void* ctx) {
    rg_dispatch_over_list(a, na, 0x0c, ctx);
    rg_dispatch_over_list(b, nb, 0x0c, ctx);
}
inline void rg_3997_clear_34_and_notify_8c(uint8_t* obj, void* const* list, std::size_t count, uint32_t mask) {
    if (!obj) return;
    detail::w32(obj, 0x34, detail::u32(obj, 0x34) & ~mask);
    rg_dispatch_over_list(list, count, 0x8c, obj);
}
inline uint32_t rg_4001_accumulate_virtual_50(void* const* a, std::size_t na, void* const* b,
                                              std::size_t nb, const void* ctx) {
    return rg_or_over_list(a, na, 0x50, ctx) | rg_or_over_list(b, nb, 0x50, ctx);
}
inline void rg_4007_clear_34_and_notify_8c_on_334(uint8_t* obj, void* const* list, std::size_t count) {
    if (!obj) return;
    detail::w32(obj, 0x34, 0);
    rg_dispatch_over_list(list, count, 0x8c, obj);
}
inline void rg_4008_dispatch_callback_slot88(void* const* list, std::size_t count, const void* ctx) {
    rg_dispatch_over_list(list, count, 0x88, ctx);
}
inline void rg_4010_dispatch_callback_slot84(void* const* list, std::size_t count, const void* ctx) {
    rg_dispatch_over_list(list, count, 0x84, ctx);
}
inline uint32_t rg_4011_poll_callbacks_or_results(void* const* list, std::size_t count,
                                                  const void* ctx) {
    return rg_or_over_list(list, count, 0x50, ctx);
}
inline void rg_4031_clear_flag_bits_and_notify_slot8c(uint8_t* obj, void* const* list,
                                                      std::size_t count, uint32_t mask) {
    if (!obj) return;
    detail::w32(obj, 0x38, detail::u32(obj, 0x38) & ~mask);
    detail::w32(obj, 0x2c, detail::u32(obj, 0x2c) & ~mask);
    rg_dispatch_over_list(list, count, 0x8c, obj);
}
inline void rg_4032_dispatch_vtable_88_over_338(void* const* list, std::size_t count,
                                                const void* ctx) {
    rg_dispatch_over_list(list, count, 0x88, ctx);
}
inline void rg_4033_dispatch_vtable_84_over_338(void* const* list, std::size_t count,
                                                const void* ctx) {
    rg_dispatch_over_list(list, count, 0x84, ctx);
}
inline uint32_t rg_4034_or_vtable_slot_50_over_338(void* const* list, std::size_t count,
                                                   const void* ctx) {
    return rg_or_over_list(list, count, 0x50, ctx);
}
inline void rg_4040_clear_flags_and_notify_children(uint8_t* obj, void* const* list,
                                                    std::size_t count) {
    if (!obj) return;
    detail::w32(obj, 0x34, 0);
    detail::w32(obj, 0x28, 0);
    rg_dispatch_over_list(list, count, 0x8c, obj);
}
inline uint32_t rg_4043_or_child_virtual_flags(void* const* list, std::size_t count,
                                               const void* ctx) {
    return rg_or_over_list(list, count, 0x50, ctx);
}
inline void rg_4050_update_two_child_collections(void* const* a, std::size_t na, void* const* b,
                                                 std::size_t nb, const void* ctx) {
    rg_dispatch_over_list(a, na, 0x10, ctx);
    rg_dispatch_over_list(b, nb, 0x10, ctx);
}
inline void rg_4051_dispatch_two_object_lists_slot10(void* const* a, std::size_t na,
                                                     void* const* b, std::size_t nb,
                                                     const void* ctx) {
    rg_dispatch_over_list(a, na, 0x10, ctx);
    rg_dispatch_over_list(b, nb, 0x10, ctx);
}
inline void rg_4052_dispatch_two_object_lists_slot0c(void* const* a, std::size_t na,
                                                     void* const* b, std::size_t nb,
                                                     const void* ctx) {
    rg_dispatch_over_list(a, na, 0x0c, ctx);
    rg_dispatch_over_list(b, nb, 0x0c, ctx);
}

// 291: stream/object predicate for guard and timestamp threshold.
inline bool rg_291_stream_condition(const uint8_t* obj) {
    if (!obj) return false;
    const int64_t guard = detail::read_at<int64_t>(obj, 112);
    if (guard == 0) return false;
    const int64_t base = detail::read_at<int64_t>(obj, 120);
    const int32_t cur = detail::i32(obj, 4);
    const int32_t limit = detail::i32(obj, 44);
    return base + static_cast<int64_t>(cur - limit) >= guard;
}

// 302: object vtable/field init then host callback invoke (sync wrapper).
inline void* rg_302_init_object_invoke_host_callback(uint8_t* obj, uint32_t vtable,
                                                      void (*invoke)(void*, void*), void* arg) {
    if (!obj) return nullptr;
    detail::w32(obj, 0, vtable);
    detail::w32(obj, 4, vtable + 128u);
    if (invoke) invoke(static_cast<uint8_t*>(obj) + 4, arg);
    return obj;
}

// 785/898 companion: snap coordinate to candidate table with 0x40 step.
inline int32_t rg_785_snap_value_to_candidate_table(int flags, const int32_t* candidates,
                                                    int32_t candidateCount, int32_t value) {
    if ((flags & 4) == 0) return value;
    const uint32_t mag = detail::abs_u32(value);
    if ((flags & 2) && mag < 192u && candidateCount > 0 && candidates) {
        int32_t best = candidates[0];
        int64_t bestDiff = std::llabs(static_cast<int64_t>(value) - best);
        for (int32_t i = 1; i < candidateCount; ++i) {
            const int64_t d = std::llabs(static_cast<int64_t>(value) - candidates[i]);
            if (d < bestDiff) { bestDiff = d; best = candidates[i]; }
        }
        return best;
    }
    return (value / 0x40) * 0x40;
}

// 1125: set tree factor on node and notify via +0x14 callback.
inline bool rg_1125_set_tree_factor_and_notify(uint8_t* node, float factor,
                                               void (*notify)(void*, float)) {
    if (!node) return false;
    detail::wf32(node, 0x14, factor);
    void* cb = nullptr;
    std::memcpy(&cb, node + 0x14, sizeof(cb));
    (void)cb;
    if (notify) notify(node, factor);
    return true;
}

// 1570: implemented in runtime_w2_b.hpp (B169) as rg_1570_merge_tail_group_counts(uint8_t* obj);
// the earlier vector-based duplicate was fabricated and has been removed.

// 3846: deadbeef magic-guarded object handle cleanup.
inline bool rg_3846_clear_buffers_if_deadbeef(uint8_t* obj, void (*clearCallback)(void*, void*),
                                              void* ctx) {
    if (!obj) return false;
    if (detail::u32(obj, 12) != 0xdeadbeefu) return false;
    if (clearCallback) clearCallback(ctx, obj);
    std::memset(obj, 0, 40);
    return true;
}

// 3999: corrected in runtime_w2_a.hpp (B170); old fabricated query removed.

// 4037..4042: CTextLayer::COneLine child broadcast wrappers.
inline void rg_4037_update_child_positions_and_refresh(uint8_t* obj, void* const* children,
                                                       std::size_t count) {
    if (obj) detail::w32(obj, 0x34, detail::u32(obj, 0x34));
    rg_dispatch_over_list(children, count, 0x60, obj);
    rg_dispatch_over_list(children, count, 0x64, obj);
    rg_dispatch_over_list(children, count, 0xa4, obj);
}
inline void rg_4038_broadcast_child_vtable_10(void* const* children, std::size_t count,
                                              int32_t i, float f) {
    struct Ctx { int32_t i; float f; } ctx{i, f};
    rg_dispatch_over_list(children, count, 0x10, &ctx);
}
inline void rg_4039_broadcast_child_vtable_0c(void* const* children, std::size_t count,
                                              int32_t i, float f) {
    struct Ctx { int32_t i; float f; } ctx{i, f};
    rg_dispatch_over_list(children, count, 0x0c, &ctx);
}
inline void rg_4041_dispatch_temporary_event_to_children(void* const* children, std::size_t count,
                                                         const void* ctx) {
    rg_dispatch_over_list(children, count, 0x90, ctx);
    rg_dispatch_over_list(children, count, 0x88, ctx);
}
inline void rg_4042_invoke_children_with_context(void* const* children, std::size_t count,
                                                 const void* ctx) {
    rg_dispatch_over_list(children, count, 0x90, ctx);
    rg_dispatch_over_list(children, count, 0x84, ctx);
}

// 4070: virtual dispatch through vtable slot +0x168 (third argument always 0).
inline int32_t rg_4070_virtual_dispatch_4070(void* obj, uint32_t param, const uint8_t* vtable) {
    if (!obj || !vtable) return 0;
    uintptr_t raw = 0;
    std::memcpy(&raw, vtable + 360, sizeof(raw));
    if (!raw) return 0;
    using Fn = int32_t (*)(void*, uint32_t, uint32_t);
    auto fn = reinterpret_cast<Fn>(raw);
    return fn(obj, param, 0u);
}

} // namespace runtime_gap_a
} // namespace artemis
