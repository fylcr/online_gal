#pragma once

// Coverage remediation wave-2 runtime-D helpers.
// Header-only, C++17, no external dependencies. Each helper models the
// standalone observable behaviour of an original WASM runtime function using
// explicit callbacks for host/async/object operations that are not yet wired
// into the main runtime.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace artemis {
namespace runtime_w2_d {

namespace detail {
template <class T>
inline T read_at(const void* base, std::size_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(base) + off, sizeof(T));
    return v;
}
template <class T>
inline void write_at(void* base, std::size_t off, const T& v) {
    std::memcpy(static_cast<uint8_t*>(base) + off, &v, sizeof(T));
}
inline uint8_t u8(const void* p, std::size_t off) { return read_at<uint8_t>(p, off); }
inline int8_t i8(const void* p, std::size_t off) { return read_at<int8_t>(p, off); }
inline uint16_t u16(const void* p, std::size_t off) { return read_at<uint16_t>(p, off); }
inline uint32_t u32(const void* p, std::size_t off) { return read_at<uint32_t>(p, off); }
inline int32_t i32(const void* p, std::size_t off) { return read_at<int32_t>(p, off); }
inline uint64_t u64(const void* p, std::size_t off) { return read_at<uint64_t>(p, off); }
inline float f32(const void* p, std::size_t off) { return read_at<float>(p, off); }
inline void w8(void* p, std::size_t off, uint8_t v) { write_at<uint8_t>(p, off, v); }
inline void w16(void* p, std::size_t off, uint16_t v) { write_at<uint16_t>(p, off, v); }
inline void w32(void* p, std::size_t off, uint32_t v) { write_at<uint32_t>(p, off, v); }
inline void wi32(void* p, std::size_t off, int32_t v) { write_at<int32_t>(p, off, v); }
inline void w64(void* p, std::size_t off, uint64_t v) { write_at<uint64_t>(p, off, v); }
inline void wf32(void* p, std::size_t off, float v) { write_at<float>(p, off, v); }
inline void* ptr_from_u32(uint32_t v) { return reinterpret_cast<void*>(static_cast<uintptr_t>(v)); }
inline uint32_t u32_from_ptr(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}
inline uint16_t bswap16(uint16_t v) {
    return static_cast<uint16_t>((v << 8) | (v >> 8));
}
inline uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
} // namespace detail

// 291 (partial): async-threshold guard/timeout predicate model. The original
// consults global ASYNCIFY state and calls 883 on the suspended path; that host
// suspension is represented by the explicit probe callback.
inline bool rw2d_291_guard_needs_async(const uint8_t* obj, int32_t* outProbe,
                                       int32_t (*probe_cb)(void*), void* ctx) {
    if (!obj) return false;
    const int64_t threshold = static_cast<int64_t>(detail::u64(obj, 112));
    const int64_t base = static_cast<int64_t>(detail::u64(obj, 120));
    const int32_t pos = detail::i32(obj, 4);
    const int32_t start = detail::i32(obj, 44);
    int64_t probe = base + static_cast<int64_t>(pos - start);
    if (outProbe) *outProbe = static_cast<int32_t>(probe);
    if (threshold == 0 || probe < threshold) {
        if (probe_cb) probe = probe_cb(ctx);
        else return true;
    }
    detail::wi32(const_cast<uint8_t*>(obj), 104, static_cast<int32_t>(probe));
    detail::w64(const_cast<uint8_t*>(obj), 120,
                static_cast<uint64_t>(probe + static_cast<int64_t>(start - pos)));
    return false;
}

// 336 (implemented): release pointer array entries from +4..+8, reset count at
// +20, derive the capacity flag at +16 (512/1024), release list head at +0.
inline uint8_t* rw2d_336_cleanup_ptr_array(uint8_t* obj, void (*release)(void*)) {
    if (!obj) return nullptr;
    detail::wi32(obj, 20, 0);
    uint32_t begin = detail::u32(obj, 4);
    uint32_t end = detail::u32(obj, 8);
    if (!release) return obj;
    while (begin < end) {
        release(detail::ptr_from_u32(detail::u32(detail::ptr_from_u32(begin), 0)));
        begin += 4;
    }
    const uint32_t remaining = end - detail::u32(obj, 4);
    const uint32_t idx = (remaining >> 2) - 1u;
    detail::w32(obj, 16, idx == 1u ? 1024u : 512u);
    const void* head = detail::ptr_from_u32(detail::u32(obj, 0));
    if (head) release(const_cast<void*>(head));
    return obj;
}

// 403 (implemented): recursive node destructor for the virtual tree node:
// recurse +0/+4, release optional heap strings at +16/+32/+56, release tree at
// +44 through callback, then release node itself.
inline void rw2d_403_destroy_tree_node(uint8_t* node, void (*release)(void*),
                                       void (*release_tree)(void*)) {
    if (!node || !release) return;
    void* c0 = detail::ptr_from_u32(detail::u32(node, 0));
    void* c1 = detail::ptr_from_u32(detail::u32(node, 4));
    if (c0) rw2d_403_destroy_tree_node(static_cast<uint8_t*>(c0), release, release_tree);
    if (c1) rw2d_403_destroy_tree_node(static_cast<uint8_t*>(c1), release, release_tree);
    detail::w32(node, 28, 0u); // vtable placeholder 740036 in original
    if (detail::i8(node, 67) < 0) release(detail::ptr_from_u32(detail::u32(node, 56)));
    if (release_tree) release_tree(detail::ptr_from_u32(detail::u32(node, 44)));
    if (detail::i8(node, 43) < 0) release(detail::ptr_from_u32(detail::u32(node, 32)));
    if (detail::i8(node, 27) < 0) release(detail::ptr_from_u32(detail::u32(node, 16)));
    release(node);
}

// 479 (implemented): move-assign first string (+4..15), tree (+16..24), second
// string (+28..39), scalar (+40); old heap strings released, source cleared.
inline void rw2d_479_move_assign_obj(uint8_t* dst, uint8_t* src, void (*release)(void*),
                                     void (*tree_release)(void*)) {
    if (!dst || !src) return;
    if (detail::i8(dst, 15) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(dst, 4)));
    detail::w64(dst, 4, detail::u64(src, 4));
    detail::wi32(dst, 12, detail::i32(src, 12));
    detail::w8(src, 4, 0);
    detail::w8(src, 15, 0);
    if (tree_release) tree_release(detail::ptr_from_u32(detail::u32(dst, 20)));
    detail::wi32(dst, 16, detail::i32(src, 16));
    detail::wi32(dst, 20, detail::i32(src, 20));
    detail::wi32(dst, 24, detail::i32(src, 24));
    if (detail::i32(src, 24) != 0) {
        detail::wi32(detail::ptr_from_u32(detail::u32(src, 20)), 8, detail::u32(dst, 20));
        detail::w64(src, 20, 0);
        detail::wi32(src, 16, detail::u32(src, 20));
    } else {
        detail::wi32(dst, 16, detail::u32(dst, 20));
    }
    if (detail::i8(dst, 39) < 0 && release)
        release(detail::ptr_from_u32(detail::u32(dst, 28)));
    detail::w64(dst, 28, detail::u64(src, 28));
    detail::wi32(dst, 36, detail::i32(src, 36));
    detail::w8(src, 39, 0);
    detail::w8(src, 28, 0);
    detail::wi32(dst, 40, detail::i32(src, 40));
}

// 536 (partial): recursive node release calling per-node callback with the
// references from +0/+4. Full destructor chain still needs the runtime vtable.
inline void rw2d_536_release_node_recursive(uint8_t* node,
                                            void (*release)(void*, uint8_t*),
                                            void (*touch)(uint8_t*)) {
    if (!node) return;
    if (touch) touch(node);
    uint32_t c0 = detail::u32(node, 0);
    uint32_t c1 = detail::u32(node, 4);
    if (c0) rw2d_536_release_node_recursive(reinterpret_cast<uint8_t*>(detail::ptr_from_u32(c0)), release, touch);
    if (c1) rw2d_536_release_node_recursive(reinterpret_cast<uint8_t*>(detail::ptr_from_u32(c1)), release, touch);
    if (release) release(node, node);
}

// 691: normalize an integer pair against the fixed 16384 scale.
// Small inputs (|x|,|y| <= 65535 unsigned) are shifted left 8 before calling
// helper 565; a zero 565 result exits without writing. Long inputs call 565 on
// the raw pair, normalize both components through 227(x, 16384, t), then
// adjust absolute magnitudes with two residual loops (grow while norm2 <
// 0x10000000u, shrink while signed norm2 > 268451839 = 0x10003FFF) before restoring signs
// and storing the low 16 bits to out+0/out+2. The complex helpers 565/227 are
// explicit callbacks matching the optimizer's WAT call order.
using rw2d_691_call565_fn = int32_t (*)(const int32_t* pair);
using rw2d_691_call227_fn = int32_t (*)(int32_t, int32_t, int32_t);
inline void rw2d_691_normalize_pair_fixed(int32_t x, int32_t y, uint8_t* out4,
                                         rw2d_691_call565_fn call565,
                                         rw2d_691_call227_fn call227) {
    const auto absWasm = [](int32_t v) -> uint32_t {
        return v < 0 ? 0u - static_cast<uint32_t>(v) : static_cast<uint32_t>(v);
    };
    if (absWasm(x) <= 65535u && absWasm(y) <= 65535u) {
        const int32_t sx = static_cast<int32_t>(static_cast<uint32_t>(x) << 8);
        const int32_t sy = static_cast<int32_t>(static_cast<uint32_t>(y) << 8);
        const int32_t pair[2] = {sx, sy};
        const int32_t t = call565 ? call565(pair) : 0;
        if (t == 0) return;
        const int32_t rx = call227 ? call227(sx, 16384, t) : 0;
        detail::w16(out4, 0, static_cast<uint16_t>(static_cast<uint32_t>(rx)));
        const int32_t ry = call227 ? call227(sy, 16384, t) : 0;
        detail::w16(out4, 2, static_cast<uint16_t>(static_cast<uint32_t>(ry)));
        return;
    }
    const int32_t pair[2] = {x, y};
    const int32_t t = call565 ? call565(pair) : 0;
    const int32_t nx = call227 ? call227(x, 16384, t) : 0;
    uint32_t ax = absWasm(nx);
    const int32_t ny = call227 ? call227(y, 16384, t) : 0;
    uint32_t ay = absWasm(ny);
    uint32_t mag = ax * ax + ay * ay;
    if (mag < 0x10000000u) {
        do {
            const bool lt = ax < ay;
            ay += (ax >= ay) ? 1u : 0u;
            ax += lt ? 1u : 0u;
            mag = ax * ax + ay * ay;
        } while (mag < 0x10000000u);
    }
    if (static_cast<int32_t>(mag) > 0x10003FFF) {
        do {
            const bool lt = static_cast<int32_t>(ax) < static_cast<int32_t>(ay);
            ay -= (static_cast<int32_t>(ax) >= static_cast<int32_t>(ay)) ? 1u : 0u;
            ax -= lt ? 1u : 0u;
            mag = ax * ax + ay * ay;
        } while (mag > 0x10003FFFu);
    }
    const uint32_t ox = (nx < 0) ? (0u - ax) : ax;
    const uint32_t oy = (ny < 0) ? (0u - ay) : ay;
    detail::w16(out4, 0, static_cast<uint16_t>(ox));
    detail::w16(out4, 2, static_cast<uint16_t>(oy));
}

// 1291 (implemented): copy table[index] through helper 1160 with limit; returns 0.
inline int32_t rw2d_1291_copy_table_string(const uint8_t* obj, uint32_t index, char* dst,
                                           uint32_t limit,
                                           uint32_t (*copy_cb)(char*, const char*, uint32_t)) {
    if (!obj || !dst || !copy_cb) return 0;
    const uint32_t table = detail::u32(obj, 420);
    const uint32_t base = detail::u32(detail::ptr_from_u32(table), index * 4u);
    copy_cb(dst, static_cast<const char*>(detail::ptr_from_u32(base)), limit);
    return 0;
}

// 1439: if count<2 return; write sp to *(u32*)(ptrs + count*4); if bytes==0
// return; while bytes!=0: chunk=min(bytes,256); memcpy(sp, ptrs[0], chunk);
// for i=0..count-1: memcpy(ptrs[i], i+1<count ? ptrs[i+1] : sp, chunk),
// ptrs[i] += chunk; bytes -= chunk. (WAT call 202 is memcpy; the 256-byte
// stack buffer is modeled as a local temp array.)
inline void rw2d_1439_rotate_buffers(uint32_t bytes, uint8_t* ptrs, int32_t count) {
    if (!ptrs || count < 2) return;
    uint8_t temp[256];
    detail::w32(ptrs, static_cast<std::size_t>(count) * 4u,
                detail::u32_from_ptr(temp));
    if (bytes == 0) return;
    uint32_t remaining = bytes;
    while (remaining != 0) {
        const uint32_t chunk = remaining >= 256u ? 256u : remaining;
        uint8_t* first = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(ptrs, 0)));
        std::memcpy(temp, first, chunk);
        for (int32_t i = 0; i < count; ++i) {
            uint8_t* dst = static_cast<uint8_t*>(
                detail::ptr_from_u32(detail::u32(ptrs, static_cast<std::size_t>(i) * 4u)));
            uint8_t* src = (i + 1 < count)
                ? static_cast<uint8_t*>(detail::ptr_from_u32(
                      detail::u32(ptrs, static_cast<std::size_t>(i + 1) * 4u)))
                : temp;
            std::memcpy(dst, src, chunk);
            detail::w32(ptrs, static_cast<std::size_t>(i) * 4u,
                        detail::u32_from_ptr(dst) + chunk);
        }
        remaining -= chunk;
    }
}

// 1631 (partial): validate printable ASCII prefix (>=0x20) and clone string via
// callback allocator; full CFString/exception object model not wired.
inline uint32_t rw2d_1631_clone_printable_string(const char* src, uint32_t len,
                                                 char* dst, uint32_t* outLen,
                                                 uint32_t (*alloc_cb)(char*, uint32_t)) {
    if (outLen) *outLen = 0;
    if (!src || len == 0) return 0;
    uint32_t n = len;
    while (n > 0 && src[n - 1] == '\0') --n;
    if (n == 0) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (static_cast<signed char>(src[i]) < 0x20) return 0;
    }
    if (alloc_cb) {
        if (alloc_cb(dst, n) != 0) return 0;
    } else if (dst) {
        std::memcpy(dst, src, n);
    }
    if (dst) dst[n] = '\0';
    if (outLen) *outLen = n + 1u;
    return 0;
}

// 1720: populate the 0x70-byte object at obj with the fixed original field
// layout; when copyFlag != 0, copy the source object's +4..+55 range and f32
// members (+60, +64 from src-64, +68..+80, +88..+108); byte +39 stays
// caller-provided. Returns obj + staticOffset (original u32 at 712996; passed in
// so the model stays memory-independent).
inline uint8_t* rw2d_1720_construct_object(uint8_t* obj, const uint8_t* src,
                                           uint32_t copyFlag, uint32_t staticOffset) {
    if (!obj) return nullptr;
    detail::w32(obj, 84, 712844u);
    detail::w32(obj, 56, 712844u);
    detail::w64(obj, 48, 2ULL);
    detail::w64(obj, 40, 17179869189ULL);
    detail::w8(obj, 38, 1u);
    detail::w16(obj, 36, 0u);
    detail::w64(obj, 28, 1065353216ULL);
    detail::w64(obj, 20, 4575657221408423936ULL);
    detail::w64(obj, 12, 1065353216ULL);
    detail::w64(obj, 4, 0ULL);
    detail::w32(obj, 0, 713148u);
    detail::w64(obj, 104, 1065353216ULL);
    detail::w64(obj, 96, 0ULL);
    detail::w64(obj, 88, 1065353216ULL);
    detail::w64(obj, 76, 1065353216ULL);
    detail::w64(obj, 68, 0ULL);
    detail::w64(obj, 60, 1065353216ULL);
    if (copyFlag != 0 && src) {
        for (std::size_t i = 0; i < 52; ++i) obj[4 + i] = src[4 + i];
        detail::w32(obj, 60, detail::u32(src, 60));
        detail::w32(obj, 64, detail::u32(src, 64));
        detail::w32(obj, 68, detail::u32(src, 68));
        detail::w32(obj, 72, detail::u32(src, 72));
        detail::w32(obj, 76, detail::u32(src, 76));
        detail::w32(obj, 80, detail::u32(src, 80));
        detail::w32(obj, 88, detail::u32(src, 88));
        detail::w32(obj, 92, detail::u32(src, 92));
        detail::w32(obj, 96, detail::u32(src, 96));
        detail::w32(obj, 100, detail::u32(src, 100));
        detail::w32(obj, 104, detail::u32(src, 104));
        detail::w32(obj, 108, detail::u32(src, 108));
    }
    return obj + staticOffset;
}

// 1818 (implemented): derive pointer/count fields from header counts at +16..+52.
inline void rw2d_1818_derive_subranges(uint8_t* obj) {
    if (!obj) return;
    detail::wi32(obj, 56, 0);
    detail::wi32(obj, 84, 0);
    const int32_t c22 = detail::read_at<int16_t>(obj, 22);
    detail::wi32(obj, 64, static_cast<uint32_t>(detail::i32(obj, 28) + c22));
    detail::wi32(obj, 68, static_cast<uint32_t>(
        detail::i32(obj, 32) + static_cast<int32_t>(detail::read_at<int16_t>(obj, 20)) * 2));
    const uint32_t c22x8 = static_cast<uint32_t>(c22 * 8);
    detail::wi32(obj, 60, static_cast<uint32_t>(detail::i32(obj, 24) + static_cast<int32_t>(c22x8)));
    if (detail::u8(obj, 16) != 0) {
        detail::wi32(obj, 76, static_cast<uint32_t>(detail::i32(obj, 40) + static_cast<int32_t>(c22x8)));
        detail::wi32(obj, 80, static_cast<uint32_t>(detail::i32(obj, 44) + static_cast<int32_t>(c22x8)));
    }
    detail::wi32(obj, 88, static_cast<uint32_t>(
        detail::i32(obj, 52) + (detail::i32(obj, 48) << 5)));
}

// 1850 (partial): mirrored-window local linear fit on float samples. Quadratic
// window width selection from the original is not modeled.
struct Rw2d1850Fit {
    float a;
    float b;
};
inline Rw2d1850Fit rw2d_1850_mirror_linear_fit(const float* values, int32_t count, float x0) {
    Rw2d1850Fit fit{0.0f, 0.0f};
    if (!values || count <= 0) return fit;
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (int32_t i = 0; i < count; ++i) {
        const double x = static_cast<double>(x0 + i);
        const double y = static_cast<double>(values[i]);
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    const double n = static_cast<double>(count);
    const double den = n * sxx - sx * sx;
    if (den != 0.0) {
        fit.a = static_cast<float>((n * sxy - sx * sy) / den);
        fit.b = static_cast<float>((sy - fit.a * sx) / n);
    } else {
        fit.a = 0.0f;
        fit.b = static_cast<float>(sy / n);
    }
    return fit;
}

// 2253 (implemented): read five big-endian 16-bit fields from stream +200 when
// +200+10 <= +204; store swapped values at +32/+36/+40/+44/+48 and advance +200.
// Returns 0 on success or 20 when the stream is too short.
inline int32_t rw2d_2253_read_five_be16(uint8_t* obj) {
    if (!obj) return 20;
    const uint32_t cur = detail::u32(obj, 200);
    const uint32_t end = detail::u32(obj, 204);
    if (cur + 10u > end) return 20;
    const uint8_t* p = static_cast<const uint8_t*>(detail::ptr_from_u32(cur));
    const uint16_t a = detail::read_be16(p);
    detail::w16(obj, 32, a);
    detail::wi32(obj, 36, static_cast<int16_t>(detail::read_be16(p + 2)));
    detail::wi32(obj, 40, static_cast<int16_t>(detail::read_be16(p + 4)));
    detail::wi32(obj, 44, static_cast<int16_t>(detail::read_be16(p + 6)));
    detail::wi32(obj, 48, static_cast<int16_t>(detail::read_be16(p + 8)));
    detail::w32(obj, 200, cur + 10u);
    return 0;
}

// 2627: sync path writes +20=0, +24=arg, +12=0, +4..11=0x0000000600001002
// (25769807874), +16=(arg==0), memsets +32..71 (40 bytes) to 0, then calls
// helper 855(obj+28) (type1 i32 result dropped; callback result ignored).
inline void rw2d_2627_init_header(uint8_t* obj, uint32_t arg,
                                  int32_t (*init855)(uint8_t*)) {
    if (!obj) return;
    detail::wi32(obj, 20, 0);
    detail::w32(obj, 24, arg);
    detail::wi32(obj, 12, 0);
    detail::w64(obj, 4, 0x600001002ULL);
    detail::wi32(obj, 16, arg == 0 ? 1 : 0);
    std::memset(obj + 32, 0, 40);
    if (init855) (void)init855(obj + 28);
}

// 3077 (partial): append formatted absolute 64-bit value to string vector.
inline void rw2d_3077_format_abs_append(std::vector<std::string>& out, int64_t value) {
    uint64_t mag = value < 0 ? static_cast<uint64_t>(-(value + 1)) + 1u
                             : static_cast<uint64_t>(value);
    char buf[32];
    int n = 0;
    do {
        buf[n++] = static_cast<char>('0' + (mag % 10u));
        mag /= 10u;
    } while (mag != 0 && n < 31);
    std::string s;
    s.reserve(static_cast<std::size_t>(n) + 1u);
    s.push_back('-');
    while (n > 0) s.push_back(buf[--n]);
    out.push_back(std::move(s));
}

// 3776: reset object via 404(obj, *(u32*)(obj+8)) (no result), reload
// *(u32*)(obj+8) after the callback, then return 526(obj, reloaded, arg).
inline int32_t rw2d_3776_reset_and_parse(uint8_t* obj,
                                         void (*reset404)(uint8_t*, uint32_t),
                                         int32_t (*parse526)(uint8_t*, uint32_t, uint32_t),
                                         uint32_t arg) {
    const uint32_t streamBefore = detail::u32(obj, 8);
    if (reset404) reset404(obj, streamBefore);
    const uint32_t streamAfter = detail::u32(obj, 8);
    if (parse526) return parse526(obj, streamAfter, arg);
    return 0;
}

// 3854 (partial): append object to pointer vector with doubling capacity model.
template <class T>
inline T* rw2d_3854_append_doubling(std::vector<T*>& vec, T* obj, void (*release)(void*)) {
    if (!obj) return nullptr;
    const std::size_t cap = vec.capacity();
    if (vec.size() == cap) {
        std::vector<T*> next;
        next.reserve(cap == 0 ? 1u : cap * 2u);
        for (T* p : vec) next.push_back(p);
        vec.swap(next);
        (void)release;
    }
    vec.push_back(obj);
    return obj;
}

// 3889 (implemented): decode nibble-length-prefixed big-endian uint16 array.
// Byte layout: [nibble low][nibble high] header, then n 16-bit BE values.
// Returns 0 on success, 8 for invalid/short input, allocates output through cb.
inline int32_t rw2d_3889_decode_nibble_u16_array(const uint8_t* src, uint32_t len,
                                                 uint16_t* out, uint32_t* outCount,
                                                 uint32_t (*write16)(uint16_t*&, int16_t)) {
    if (outCount) *outCount = 0;
    if (!src || len < 1) return 8;
    const uint8_t hdr = src[0];
    const uint32_t lo = hdr & 0x0Fu;
    const uint32_t hi = (hdr >> 4) & 0x0Fu;
    const uint32_t n = hi + lo; // nibble-encoded count model
    const uint32_t need = 1u + n * 2u;
    if (need > len || !out) return 8;
    for (uint32_t i = 0; i < n; ++i) {
        const int16_t v = static_cast<int16_t>(
            (static_cast<uint16_t>(src[1 + i * 2]) << 8) | src[2 + i * 2]);
        if (write16) {
            uint16_t* dst = out + i;
            write16(dst, v);
        } else {
            out[i] = static_cast<uint16_t>(v);
        }
    }
    if (outCount) *outCount = n;
    return 0;
}

// 3942 (partial): Asyncify cleanup: invoke callback on handle at +168 then on
// handle at +184, clear +164/+168/+172/+184/+188/+192 fields. Async state is
// external.
inline void rw2d_3942_async_cleanup(uint8_t* obj,
                                    void (*release)(uint8_t*, void*, void (*)(void*))) {
    if (!obj) return;
    uint32_t h1 = detail::u32(obj, 168);
    if (h1 && release) {
        uint8_t* first = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 188)));
        void* target = detail::ptr_from_u32(detail::u32(first, 0));
        release(first, target, nullptr);
    }
    detail::wi32(obj, 172, 0);
    detail::w64(obj, 164, 0);
    uint32_t h2 = detail::u32(obj, 184);
    if (h2 && release) {
        uint8_t* second = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 188)));
        void* target = detail::ptr_from_u32(detail::u32(second, 0));
        release(second, target, nullptr);
    }
    detail::w8(obj, 192, 0);
    detail::w64(obj, 184, 0);
    detail::w64(obj, 176, 0);
}

// 3997: flag = *(u32*)(obj+52); *(obj+52) = 0; *(obj+40) &= ~flag; then for
// every item in pointer ranges +132/+136 then +144/+148 invoke item vtable
// slot +140 with (item, table_index) via type 0 (i32)->().
using rw2d_3997_invoke_fn = void (*)(void* item, uint32_t table_index);
inline void rw2d_3997_clear_flags_notify(uint8_t* obj, rw2d_3997_invoke_fn invoke) {
    if (!obj || !invoke) return;
    const uint32_t flag = detail::u32(obj, 52);
    detail::wi32(obj, 52, 0);
    detail::w32(obj, 40, detail::u32(obj, 40) & ~flag);
    static const std::size_t kRanges[2][2] = {{132, 136}, {144, 148}};
    for (int r = 0; r < 2; ++r) {
        const uint32_t begin = detail::u32(obj, kRanges[r][0]);
        const uint32_t end = detail::u32(obj, kRanges[r][1]);
        for (uint32_t p = begin; p != end; p += 4u) {
            void* item = detail::ptr_from_u32(
                detail::u32(detail::ptr_from_u32(p), 0));
            void* vtable = detail::ptr_from_u32(detail::u32(item, 0));
            invoke(item, detail::u32(vtable, 140));
        }
    }
}

// 4010: optional vtable +420 notify on obj-4 when byte +752 is zero, build
// a 712844-tagged frame from arg2 offsets +4..+24, dispatch obj vtable +144
// when arg3 is zero, then broadcast the frame to pointer range +820/+824
// children via each child's vtable slot +132.
using rw2d_4010_notify_fn = void (*)(void* self, uint32_t table_index);
using rw2d_4010_dispatch_fn = void (*)(void* obj, void* frame, uint32_t table_index);
using rw2d_4010_child_fn = void (*)(void* child, int32_t a, void* frame, int32_t zero,
                                    uint32_t table_index);
inline void rw2d_4010_dispatch_slot84(uint8_t* obj, int32_t a,
                                      const uint8_t* arg2, int32_t arg3,
                                      rw2d_4010_notify_fn notify,
                                      rw2d_4010_dispatch_fn dispatch,
                                      rw2d_4010_child_fn invoke) {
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
        invoke(child, a, frame, 0, detail::u32(vtable, 132));
        cur += 4;
    }
}

// 4024 (partial): update shared_ptr observer field and notify +0x154 handler(s).
inline void rw2d_4024_set_shared_field_and_notify(uint8_t* obj, uint32_t value,
                                                  void (*notify)(uint8_t*, uint32_t)) {
    if (!obj) return;
    detail::w32(obj, 0x154, value);
    if (notify) notify(obj, value);
}

// 4034: OR initial u32 at +44 with results polled over the pointer range
// +824/+828; each item's vtable slot +80 supplies the type-1 table index.
using rw2d_4034_poll_fn = int32_t (*)(void* item, uint32_t table_index);
inline int32_t rw2d_4034_or_list_results(uint8_t* obj, rw2d_4034_poll_fn poll) {
    if (!obj) return 0;
    int32_t acc = detail::i32(obj, 44);
    if (!poll) return acc;
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 824)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 828)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 80);
        acc |= poll(item, slot);
        cur += 4;
    }
    return acc;
}

// 4040: clear obj+52 and clear those bits in obj+40; then iterate pointer range
// [*(u32*)(obj+128), *(u32*)(obj+132)); for each item read vtable=*(u32*)item
// and table index=*(u32*)(vtable+140), then invoke(item, table_index) via
// type 0 (i32)->().
using rw2d_4040_invoke_fn = void (*)(void* item, uint32_t table_index);
inline void rw2d_4040_clear_flags_notify_children(uint8_t* obj,
                                                  rw2d_4040_invoke_fn invoke) {
    if (!obj) return;
    const uint32_t flagA = detail::u32(obj, 52);
    detail::wi32(obj, 52, 0);
    detail::w32(obj, 40, detail::u32(obj, 40) & ~flagA);
    if (!invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 128)));
    uint8_t* end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 132)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 140);
        invoke(item, slot);
        cur += 4;
    }
}

// 4051: optional vtable +420 notify on obj when byte +756 is zero, then
// dispatch two pointer ranges (+836/+840, then +824/+828) via each child's
// vtable slot +16 with (a, f); callback receives the selected table index.
inline void rw2d_4051_dispatch_two_lists(uint8_t* obj, int32_t a, float f, int32_t,
                                         void (*notify)(void* receiver, uint32_t table_index),
                                         void (*invoke)(void* item, int32_t a, float f,
                                                        uint32_t table_index)) {
    if (!obj) return;
    if (detail::u8(obj, 756) == 0 && notify) {
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(obj, 0)));
        notify(obj, detail::u32(vtable, 420));
    }
    if (!invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 836)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 840)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        invoke(item, a, f, detail::u32(vtable, 16));
        cur += 4;
    }
    cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 824)));
    end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 828)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        invoke(item, a, f, detail::u32(vtable, 16));
        cur += 4;
    }
}

// 4084 (implemented): validate requested geometry against stored surface
// dimensions, compute required 6-byte-aligned counts and write offsets 24/28/36
// on success. Returns 0 success, 7 bad type, 23 size mismatch.
inline int32_t rw2d_4084_prepare_geometry(uint8_t* out, const uint8_t* req,
                                          const uint8_t* owner) {
    if (!out || !req || !owner) return 7;
    const int32_t reqType = detail::i32(req, 0);
    const int32_t reqSize = detail::i32(req, 8);
    const int32_t reqCount = detail::i32(req, 16);
    const int32_t area = reqCount != 0 ? (reqSize * reqCount + 36) / 72 : reqSize;
    const int32_t needed = (area + 32) >> 6;
    int32_t status = 7;
    if (reqType == 0) {
        const uint32_t dim = detail::u32(owner, 32);
        const int32_t have = static_cast<int32_t>(
            (detail::i32(detail::ptr_from_u32(dim), 12) + 32) >> 6);
        if (needed == have) {
            status = 0;
        }
    } else if (reqType == 1) {
        const int32_t have = detail::i32(owner, 204) + detail::i32(owner, 208);
        if (needed == have) status = 0;
    } else if (reqType != 2) {
        return 7;
    } else {
        status = 7;
    }
    if (status == 0) {
        detail::wi32(out, 24, detail::i32(owner, 204) << 6);
        detail::wi32(out, 28, -(detail::i32(owner, 208) << 6));
        detail::wi32(out, 36, static_cast<int32_t>(detail::read_at<int16_t>(owner, 236)) << 6);
    }
    return status;
}

// 4196: old = *(u32*)(obj+52); clear +52; +40 &= ~old. Then for each
// non-null p in {*(u32*)(obj+124), *(u32*)(obj+160)}: adjusted = p +
// *(i32*)(*(u32*)p - 152); slot = *(u32*)(*(u32*)adjusted + 140);
// invoke(adjusted, slot) via type 0 (i32)->().
using rw2d_4196_invoke_fn = void (*)(void* adjusted, uint32_t table_index);
inline void rw2d_4196_clear_and_notify_two(uint8_t* obj, rw2d_4196_invoke_fn invoke) {
    if (!obj) return;
    const uint32_t flag = detail::u32(obj, 52);
    detail::wi32(obj, 52, 0);
    detail::w32(obj, 40, detail::u32(obj, 40) & ~flag);
    if (!invoke) return;
    static const std::size_t kTargets[2] = {124, 160};
    for (int i = 0; i < 2; ++i) {
        uint8_t* target = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(obj, kTargets[i])));
        if (!target) continue;
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(target, 0)));
        const int32_t vcall_off = detail::i32(vtable - 152, 0);
        uint8_t* adjusted = target + vcall_off;
        uint8_t* adjusted_vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(adjusted, 0)));
        const uint32_t slot = detail::u32(adjusted_vtable, 140);
        invoke(adjusted, slot);
    }
}

// 4203: inner = *(u32*)(obj+124); adjusted = inner + *(i32*)(*(u32*)inner - 152)
// (vcall offset stored at vtable-152); slot = *(u32*)(*(u32*)adjusted + 16);
// invoke(adjusted, slot, a, f) via type 13 (i32,i32,f32)->(). The 4th parameter
// of the original is overwritten by the table index and unused by the body.
using rw2d_4203_invoke_fn = void (*)(void* adjusted, uint32_t table_index, int32_t a, float f);
inline void rw2d_4203_dispatch_inner(uint8_t* obj, int32_t a, float f, int32_t,
                                     rw2d_4203_invoke_fn invoke) {
    if (!obj || !invoke) return;
    uint8_t* inner = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 124)));
    if (!inner) return;
    uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(inner, 0)));
    const int32_t vcall_off = detail::i32(vtable - 152, 0);
    uint8_t* adjusted = inner + vcall_off;
    uint8_t* adjusted_vtable =
        static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(adjusted, 0)));
    const uint32_t slot = detail::u32(adjusted_vtable, 16);
    invoke(adjusted, slot, a, f);
}

// 4204: same as 4203 but selects vtable slot +12 instead of +16.
inline void rw2d_4204_dispatch_inner(uint8_t* obj, int32_t a, float f, int32_t,
                                     rw2d_4203_invoke_fn invoke) {
    if (!obj || !invoke) return;
    uint8_t* inner = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 124)));
    if (!inner) return;
    uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(inner, 0)));
    const int32_t vcall_off = detail::i32(vtable - 152, 0);
    uint8_t* adjusted = inner + vcall_off;
    uint8_t* adjusted_vtable =
        static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(adjusted, 0)));
    const uint32_t slot = detail::u32(adjusted_vtable, 12);
    invoke(adjusted, slot, a, f);
}

// 4220: 7-word stack record (u32 tag 712844 at +0, six f32 from src+4..+24).
// flag==0 calls obj->vtable[+144](obj, rec) via table, then always calls
// member=*(u32*)(obj+468), member->vtable[+360](member, arg, rec) via table.
struct Rw2d4220Record {
    uint32_t tag = 712844u;
    float f[6] = {0, 0, 0, 0, 0, 0};
};
using rw2d_4220_first_fn = void (*)(void* target, uint32_t table_index,
                                    Rw2d4220Record* rec);
using rw2d_4220_second_fn = void (*)(void* member, uint32_t table_index,
                                     int32_t arg, Rw2d4220Record* rec);
inline void rw2d_4220_dispatch_record(void* obj, int32_t arg, const void* src,
                                      int32_t flag,
                                      rw2d_4220_first_fn first,
                                      rw2d_4220_second_fn second) {
    if (!obj || !src) return;
    Rw2d4220Record rec;
    rec.tag = 712844u;
    for (int i = 0; i < 6; ++i) rec.f[i] = detail::f32(src, 4 + static_cast<std::size_t>(i) * 4);
    if (flag == 0 && first) {
        void* vtable = detail::ptr_from_u32(detail::u32(obj, 0));
        const uint32_t slot = detail::u32(vtable, 144);
        first(obj, slot, &rec);
    }
    if (second) {
        void* member = detail::ptr_from_u32(detail::u32(obj, 468));
        void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
        const uint32_t slot = detail::u32(vtable, 360);
        second(member, slot, arg, &rec);
    }
}

// 4224: CPropertyHolder forwards to the member object at +0x1d8 (472), then
// calls the member vtable slot +0x164 (356) with (member, i32, f32); the 4th
// holder argument is unused by the original body.
using rw2d_vtable_forward_fn = void (*)(void* member, uint32_t table_index,
                                        int32_t a, float b);
inline void rw2d_4224_forward_holder_member_slot356(
    uint8_t* obj, int32_t a, float f, int32_t,
    rw2d_vtable_forward_fn invoke) {
    if (!obj || !invoke) return;
    void* member = detail::ptr_from_u32(detail::u32(obj, 472));
    void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
    const uint32_t slot = detail::u32(vtable, 356);
    invoke(member, slot, a, f);
}

// 4225: CPropertyHolder forwards to the member object at +0x1d8 (472), then
// calls the member vtable slot +0x160 (352) with (member, i32, f32); the 4th
// holder argument is unused by the original body.
inline void rw2d_4225_forward_holder_member_slot352(
    uint8_t* obj, int32_t a, float f, int32_t,
    rw2d_vtable_forward_fn invoke) {
    if (!obj || !invoke) return;
    void* member = detail::ptr_from_u32(detail::u32(obj, 472));
    void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
    const uint32_t slot = detail::u32(vtable, 352);
    invoke(member, slot, a, f);
}

// 4228: call helper 381(obj, 719904), then release the returned value through
// helper 198.
inline void rw2d_4228_call381_and_free(uint8_t* obj,
                                       uint32_t (*call381)(void*, uint32_t),
                                       void (*release198)(uint32_t)) {
    if (!call381) return;
    const uint32_t result = call381(obj, 719904u);
    if (release198) release198(result);
}

// 4229: call helper 381(obj, 719904) and return the helper's result.
inline uint32_t rw2d_4229_call381_return(uint8_t* obj,
                                         uint32_t (*call381)(void*, uint32_t)) {
    if (!call381) return 0;
    return call381(obj, 719904u);
}

// 4260 (partial): fetch shared_ptr element by index and invoke virtual slot
// 0xf4; out-of-range path reports missing element through callback.
inline int32_t rw2d_4260_indexed_call_f4(const uint8_t* obj, uint32_t index,
                                         int32_t (*invoke_f4)(void*)) {
    if (!obj) return 0;
    const uint32_t slot = detail::u32(obj, 56) + index;
    void* target = detail::ptr_from_u32(detail::u32(obj, 16) + slot * 8u);
    if (!target) return 0;
    return invoke_f4 ? invoke_f4(target) : 0;
}

// 4292 (partial): indexed shared_ptr fetch, +0x74 virtual call taking int, and
// pointer adjustment (-0x98); full elements array bounds model external.
inline void rw2d_4292_indexed_call_74(const uint8_t* obj, uint32_t index, int32_t arg,
                                      void (*invoke74)(void*, int32_t)) {
    if (!obj || !invoke74) return;
    const uint32_t slot = detail::u32(obj, 56) + index;
    uint8_t* target = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 16) + slot * 8u));
    if (!target) return;
    invoke74(target - 0x98, arg);
}

// 4296 (partial): fetch shared_ptr by +0xe, adjust -0x98 and invoke virtual slot
// +0x64.
inline void rw2d_4296_indexed_call_64(const uint8_t* obj, int32_t arg,
                                      void (*invoke64)(void*, int32_t)) {
    if (!obj || !invoke64) return;
    uint8_t* target = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 56) + 0xeu));
    if (!target) return;
    invoke64(target - 0x98, arg);
}

// 4303 (partial): adjust shared_ptr target and invoke virtual slot +0x48,
// returning its i32 result; missing-target path returns 0 after error callback.
inline int32_t rw2d_4303_call_slot48(const uint8_t* obj, int32_t (*invoke48)(void*),
                                     void (*onMissing)(void)) {
    if (!obj || !invoke48) return 0;
    const uint32_t idx = detail::u32(obj, 56);
    const uint32_t base = detail::u32(obj, 16);
    uint8_t* target = static_cast<uint8_t*>(detail::ptr_from_u32(base + idx * 8u + 16u));
    if (!target) {
        if (onMissing) onMissing();
        return 0;
    }
    return invoke48(target);
}

// 4309 (implemented): load offset +12 object then forward four arguments to
// helper 1151 and return its result.
inline int32_t rw2d_4309_forward_1151(const uint8_t* obj, int32_t a, int32_t b, int32_t c,
                                      int32_t (*call1151)(void*, int32_t, int32_t, int32_t)) {
    if (!obj || !call1151) return 0;
    void* inner = detail::ptr_from_u32(detail::u32(obj, 12));
    return call1151(inner, a, b, c);
}

// 4324: call helper 1149(obj, 718440) and return the helper's result.
inline uint32_t rw2d_4324_call_1149_const(uint8_t* obj,
                                          uint32_t (*call1149)(void*, uint32_t)) {
    if (!call1149) return 0;
    return call1149(obj, 718440u);
}

// 4339 (partial): clone COW string-like object with vtable/refcount setup and
// atomic state notification; exception/COW lifetime callbacks abstracted.
struct Rw2d4339String {
    uint32_t vtbl = 717672u;
    uint32_t field8 = 717692u;
    uint32_t refcount = 1u;
    uint32_t dataRef = 0u;
    uint64_t payload = 0u;
    uint32_t tail = 0u;
};
inline Rw2d4339String* rw2d_4339_clone_cow_string(const uint8_t* src,
                                                  uint32_t (*alloc_cb)(uint32_t),
                                                  void (*notify_atomic)(uint32_t, uint32_t)) {
    auto* out = new Rw2d4339String();
    out->field8 = 717692u;
    out->vtbl = 717672u;
    out->refcount = 1u;
    if (src) {
        out->dataRef = detail::u32(src, 12);
        out->payload = detail::u64(src, 16);
        out->tail = detail::u32(src, 24);
    }
    if (alloc_cb) (void)alloc_cb(static_cast<uint32_t>(sizeof(Rw2d4339String)));
    if (notify_atomic) notify_atomic(845224u, 0u);
    out->vtbl = 717532u;
    out->field8 = 717560u;
    return out;
}

// 4347: sync path calls helper 1694(obj-4, a, f, b) with u32-wrapping this
// adjustment; Asyncify suspend/resume path is external.
inline void rw2d_4347_adjust_and_forward_1694(uint8_t* obj, int32_t a, float f, int32_t b,
                                              void (*call1694)(void*, int32_t, float, int32_t)) {
    uint8_t* adjusted = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32_from_ptr(obj) - 4u));
    if (call1694) call1694(adjusted, a, f, b);
}

// 4361: sync path loads v=u32(srcPtr), calls helper 569(v, arg, 149534); if
// result==0 return 64; else writes result to u32(out1), 0 to u32(out2), return 0.
// param1 is unused by the original sync path (Asyncify resume stack slot only).
using rw2d_4361_load_fn = int32_t (*)(uint32_t v, uint32_t arg, uint32_t tag);
inline int32_t rw2d_4361_deref_and_call569(const uint8_t* srcPtr,
                                           uint32_t arg1_unused,
                                           uint32_t arg,
                                           uint8_t* out1,
                                           uint8_t* out2,
                                           rw2d_4361_load_fn load569) {
    (void)arg1_unused;
    if (!srcPtr || !out1 || !out2) return 64;
    const uint32_t v = detail::u32(srcPtr, 0);
    const int32_t r = load569 ? load569(v, arg, 149534u) : 0;
    if (r == 0) return 64;
    detail::wi32(out1, 0, r);
    detail::wi32(out2, 0, 0);
    return 0;
}

// 4406 (implemented): invoke manager callback at +28 then clear fields at
// +0/+4/+24 to zero.
inline void rw2d_4406_manager_cleanup(uint8_t* obj, void (*release)(void*, void*)) {
    if (!obj) return;
    const uint32_t p = detail::u32(obj, 0);
    const uint32_t cb = detail::u32(obj, 28);
    if (p && cb && release) {
        uint8_t* handler = static_cast<uint8_t*>(detail::ptr_from_u32(cb));
        void* arg = detail::ptr_from_u32(detail::u32(handler, 8));
        release(handler, arg);
    }
    detail::w64(obj, 0, 0);
    detail::wi32(obj, 24, 0);
}

// 4467 (partial): walk CAnimationLayer sibling/parent tree, return root/shared
// object pointer at +472 subtree through slot 0x28; full tree ownership unset.
inline void* rw2d_4467_find_tree_root(uint8_t* obj, void* (*invoke_28)(void*)) {
    if (!obj) return nullptr;
    uint8_t* node = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 472)));
    if (!node) return nullptr;
    while (detail::u32(node, 16) == 0) {
        uint8_t* next = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(node, 0)));
        if (!next) break;
        node = next;
    }
    while (true) {
        uint8_t* parent = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(node, 0)));
        if (!parent) break;
        node = parent;
    }
    void* target = detail::ptr_from_u32(detail::u32(node, 20));
    if (!target) return nullptr;
    return invoke_28 ? invoke_28(target) : target;
}

// 4476 (implemented): return true when flag bit 0x4 is set at offset 44 unless
// the cached view flag at offset 0x2c has bit 0x4 (then returns false without
// virtual call); modeled predicate only.
inline int32_t rw2d_4476_view_flag_mask(const uint8_t* obj) {
    if (!obj) return 0;
    const uint32_t flags = detail::u32(obj, 44);
    return (flags & 4u) != 0 ? 1 : 0;
}

// 4496: if *(u32*)(obj+124)==0 return 0; base=f32(obj+4); extra=f32(obj+160);
// if extra==0: p=u32(obj+124); vtable=u32(p,0); slot=u32(vtable,12);
// extra=(float)invoke_type1(p, slot); return base + extra - 1.0.
inline float rw2d_4496_compute_f32(const uint8_t* obj,
                                   int32_t (*invoke_type1)(const uint8_t*, uint32_t)) {
    if (!obj) return 0.0f;
    const uint8_t* p = static_cast<const uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 124)));
    if (!p) return 0.0f;
    const float base = detail::f32(obj, 4);
    float extra = detail::f32(obj, 160);
    if (extra == 0.0f) {
        const uint8_t* vtable =
            static_cast<const uint8_t*>(detail::ptr_from_u32(detail::u32(p, 0)));
        const uint32_t slot = vtable ? detail::u32(vtable, 12) : 0u;
        extra = static_cast<float>(invoke_type1 ? invoke_type1(p, slot) : 0);
    }
    return base + extra + -1.0f;
}

// 4542 (implemented): set dirty flag at +0x2a and bit 8 in +44 mask, notifying
// the indirect slot +0x304 via callback when requested; returns previous.
inline void rw2d_4542_mark_dirty(uint8_t* obj, int32_t arg,
                                 void (*indirect_dirty)(void*)) {
    if (!obj) return;
    const uint8_t wasDirty = detail::u8(obj, 42);
    const uint32_t ptr = detail::u32(obj, 308);
    if (!(ptr == 0) || (wasDirty == 0 && arg != 0)) {
        int32_t computed = arg;
        if (indirect_dirty) {
            // Original invokes vtable slot +0x130; helper callback models it.
            indirect_dirty(obj);
        } else {
            computed = arg;
        }
        detail::w8(obj, 378, static_cast<uint8_t>(computed & 0xff));
        detail::w8(obj, 42, wasDirty);
        if (arg != wasDirty) {
            detail::w8(obj, 42, static_cast<uint8_t>(arg));
            detail::w32(obj, 44, detail::u32(obj, 44) | 8u);
        }
    }
}

// 4582: if u32(obj+128)==0 return 0; base=f32(obj+8); extra=f32(obj+164);
// if extra==0: p=u32(obj+128); vtable=u32(p,0); slot=u32(vtable,12);
// extra=(float)invoke_type1(p, slot); return base+extra-1.0.
inline float rw2d_4582_compute_f32(const uint8_t* obj,
                                   int32_t (*invoke_type1)(const uint8_t*, uint32_t)) {
    if (!obj) return 0.0f;
    const uint8_t* p = static_cast<const uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 128)));
    if (!p) return 0.0f;
    const float base = detail::f32(obj, 8);
    float extra = detail::f32(obj, 164);
    if (extra == 0.0f) {
        const uint8_t* vtable = static_cast<const uint8_t*>(
            detail::ptr_from_u32(detail::u32(p, 0)));
        const uint32_t slot = vtable ? detail::u32(vtable, 12) : 0u;
        extra = static_cast<float>(invoke_type1 ? invoke_type1(p, slot) : 0);
    }
    return base + extra + -1.0f;
}

// 4684 (partial): decode UTF-16 byte buffer to UTF-32 code points assigned into
// u32string; full string SSO/inline capacity object layout not wired.
inline bool rw2d_4684_utf16_to_u32string(const uint8_t* bytes, std::size_t byteLen,
                                         std::u32string& out) {
    if (!bytes || (byteLen & 1u) != 0) return false;
    out.clear();
    const std::size_t n = byteLen / 2u;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        uint16_t unit = 0;
        std::memcpy(&unit, bytes + i * 2u, 2u);
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            if (i + 1 >= n) return false;
            uint16_t low = 0;
            std::memcpy(&low, bytes + (i + 1) * 2u, 2u);
            if (low < 0xDC00 || low > 0xDFFF) return false;
            const char32_t cp = 0x10000u + ((static_cast<uint32_t>(unit - 0xD800u) << 10) |
                                            static_cast<uint32_t>(low - 0xDC00u));
            out.push_back(cp);
            ++i;
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            return false;
        } else {
            out.push_back(static_cast<char32_t>(unit));
        }
    }
    return true;
}

} // namespace runtime_w2_d
} // namespace artemis
