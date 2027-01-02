#pragma once

// Coverage remediation wave-2 runtime-C helpers (header-only, C++17).
// Models the standalone observable logic of original runtime function ids
// listed in coverage-r1/remaining/wave2-runtime-c.tsv. Nothing here is
// runtime-verified; asyncify trampolines and host callbacks remain external.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace artemis {
namespace runtime_w2_c {

namespace detail {
template <class T>
inline T rd(const void* p, std::size_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(T));
    return v;
}
template <class T>
inline void wr(void* p, std::size_t off, const T& v) {
    std::memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(T));
}
inline uint8_t u8(const void* p, std::size_t off) { return rd<uint8_t>(p, off); }
inline uint16_t u16(const void* p, std::size_t off) { return rd<uint16_t>(p, off); }
inline int16_t i16(const void* p, std::size_t off) { return rd<int16_t>(p, off); }
inline uint32_t u32(const void* p, std::size_t off) { return rd<uint32_t>(p, off); }
inline int32_t i32(const void* p, std::size_t off) { return rd<int32_t>(p, off); }
inline float f32(const void* p, std::size_t off) { return rd<float>(p, off); }
inline void w8(void* p, std::size_t off, uint8_t v) { wr<uint8_t>(p, off, v); }
inline void w16(void* p, std::size_t off, uint16_t v) { wr<uint16_t>(p, off, v); }
inline void w32(void* p, std::size_t off, uint32_t v) { wr<uint32_t>(p, off, v); }
inline void wi32(void* p, std::size_t off, int32_t v) { wr<int32_t>(p, off, v); }
inline void wf32(void* p, std::size_t off, float v) { wr<float>(p, off, v); }
inline void* ptr_from_u32(uint32_t v) {
    return reinterpret_cast<void*>(static_cast<uintptr_t>(v));
}
inline uint32_t bswap32(uint32_t v) {
    return ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
}
inline uint32_t bswap16(uint32_t v) {
    return ((v & 0xFFu) << 8) | ((v >> 8) & 0xFFu);
}
// Generic pointer-to-member-function call using raw vtable slot function.
inline void call_vtable_slot(void*, std::size_t, void**, std::size_t) {}
} // namespace detail

// 237: asyncify callback invoker; checks callback slot at +0x14, returns 0x55
// on missing callback/argument, otherwise forwards invoke result.
inline int32_t rg_237_asyncify_callback_invoker(const void* obj, uint32_t arg,
                                                uint32_t (*invoke)(void*, uint32_t)) {
    if (!obj) return 0x55;
    void* cb = nullptr;
    std::memcpy(&cb, static_cast<const uint8_t*>(obj) + 0x14, sizeof(cb));
    if (!cb || !invoke) return 0x55;
    return static_cast<int32_t>(invoke(cb, arg));
}

// 284: conditional string callback construction with cleanup. Builds a
// temporary string and invokes the supplied callback; if callback fails the
// temporary is released and 0 is returned.
inline int32_t rg_284_conditional_string_callback(const uint8_t* srcObj, void* ctx,
                                                  int32_t (*invoke)(void*, const char*, std::size_t),
                                                  char* scratch, std::size_t scratchCap) {
    if (!srcObj || !scratch || scratchCap == 0) return 0;
    const uint8_t sso = detail::u8(srcObj, 11);
    const bool longStr = static_cast<int8_t>(sso) < 0;
    const std::size_t len = longStr ? static_cast<std::size_t>(detail::u32(srcObj, 4)) : sso;
    const char* ptr = longStr ? reinterpret_cast<const char*>(detail::u32(srcObj, 0))
                              : reinterpret_cast<const char*>(srcObj);
    if (!ptr) return 0;
    const std::size_t n = std::min(len, scratchCap);
    std::memcpy(scratch, ptr, n);
    if (!invoke) return 0;
    return invoke(ctx, scratch, n);
}

// 321: bounded ref-counted slot move assignment with old-value release.
struct RgRefSlot {
    std::shared_ptr<void> value;
    int32_t tag = 0;
};
inline bool rg_321_move_assign_ref_slot(RgRefSlot* slots, std::size_t count, std::size_t index,
                                        RgRefSlot& src) {
    if (!slots || index >= count) return false;
    if (&slots[index] == &src) return true;
    slots[index].value = std::move(src.value);
    slots[index].tag = src.tag;
    src.tag = 0;
    return true;
}

// 461: byte-wise stream read with callback; returns signed byte or 0x55 on
// bounds/failure, advancing the cursor at +8 on success.
inline int32_t rg_461_stream_read_byte(uint8_t* obj, int32_t* statusOut,
                                       int32_t (*fetch)(void*, uint8_t*, uint32_t, int32_t, uint8_t*)) {
    if (!obj) return 0;
    if (statusOut) *statusOut = 0;
    const uint32_t cur = detail::u32(obj, 8);
    const uint32_t end = detail::u32(obj, 4);
    int32_t result = 0;
    if (cur < end) {
        const uint8_t* base = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(detail::u32(obj, 0)));
        result = base ? static_cast<int32_t>(base[cur]) : 0;
        detail::w32(obj, 8, cur + 1u);
    } else if (fetch) {
        uint8_t tmp = 0;
        uint8_t dummy = 0;
        const int32_t r = fetch(obj, &tmp, 1u, 1, &dummy);
        if (r == 1) {
            result = static_cast<int32_t>(tmp);
            detail::w32(obj, 8, cur + 1u);
        } else {
            result = 0x55;
            if (statusOut) *statusOut = 0x55;
        }
    } else {
        result = 0x55;
        if (statusOut) *statusOut = 0x55;
    }
    return static_cast<int8_t>(result);
}

// 499: recursive destructor for vtable+two strings+tree node.
inline void rg_499_destroy_node(uint8_t* node, void (*release)(void*)) {
    if (!node || !release) return;
    uint8_t* left = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(detail::u32(node, 0)));
    uint8_t* right = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(detail::u32(node, 4)));
    if (left) rg_499_destroy_node(left, release);
    if (right) rg_499_destroy_node(right, release);
    detail::w32(node, 20, 740036u);
    if (static_cast<int8_t>(detail::u8(node, 59)) < 0) {
        void* p = reinterpret_cast<void*>(static_cast<uintptr_t>(detail::u32(node, 48)));
        if (p) release(p);
    }
    release(reinterpret_cast<void*>(node + 36));
    if (static_cast<int8_t>(detail::u8(node, 35)) < 0) {
        void* p = reinterpret_cast<void*>(static_cast<uintptr_t>(detail::u32(node, 24)));
        if (p) release(p);
    }
    release(node);
}

// 532: natural numeric / lexical string map-key comparator. Numeric runs are
// compared by parsed decimal magnitude (leading '-' allowed) when both strings
// are pure signed integers; otherwise byte-wise lexical compare.
inline int rg_532_natural_compare(const std::string& lhs, const std::string& rhs) {
    auto allDigits = [](const std::string& s) {
        if (s.empty()) return false;
        std::size_t i = (s[0] == '-') ? 1u : 0u;
        if (i == s.size()) return false;
        for (; i < s.size(); ++i)
            if (s[i] < '0' || s[i] > '9') return false;
        return true;
    };
    if (allDigits(lhs) && allDigits(rhs)) {
        char* endA = nullptr;
        char* endB = nullptr;
        const long long a = std::strtoll(lhs.c_str(), &endA, 10);
        const long long b = std::strtoll(rhs.c_str(), &endB, 10);
        if (a < b) return -1;
        if (a > b) return 1;
        return 0;
    }
    const std::size_t n = std::min(lhs.size(), rhs.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char a = static_cast<unsigned char>(lhs[i]);
        const unsigned char b = static_cast<unsigned char>(rhs[i]);
        if (a != b) return a < b ? -1 : 1;
    }
    if (lhs.size() == rhs.size()) return 0;
    return lhs.size() < rhs.size() ? -1 : 1;
}

// 671: dispatch object (+0x20) and child list through a function pointer,
// returning the first non-null result.
template <class Fn>
inline int32_t rg_671_dispatch_object_and_children(const uint8_t* obj, int32_t arg, Fn&& fn) {
    if (!obj) return 0;
    int32_t r = static_cast<int32_t>(fn(obj, arg));
    if (r != 0) return r;
    const uint32_t childPtr = detail::u32(obj, 4);
    if (!childPtr) return 0;
    const uint8_t* child = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(childPtr));
    const int32_t count = detail::i32(child, 24);
    if (count <= 0) return 0;
    const uint32_t base = detail::u32(child, 28);
    for (int32_t i = 0; i < count; ++i) {
        const uint32_t entry = base + static_cast<uint32_t>(i) * 4u;
        if (!entry) continue;
        const uint8_t* item = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(entry));
        if (!item) continue;
        r = static_cast<int32_t>(fn(item, arg));
        if (r != 0) return r;
    }
    return 0;
}

// 837: deferred cache 2D array allocation/init depends on complex object;
// only the bounded dimension check is modeled.
inline bool rg_837_cache_dims_valid(uint32_t w, uint32_t h) {
    return w != 0 && h != 0 && static_cast<uint64_t>(w) * h <= (1ull << 26);
}

// 1099: giant virtual-call + dynamic_cast constructor; only shape validator is
// modeled here, full asyncify object construction is deferred.
inline bool rg_1099_object_shape_valid(const uint8_t* obj) {
    return obj != nullptr && detail::u32(obj, 0) != 0;
}

// 1146: bitstream decoder state machine reading up to 32 bits through a
// refill callback; maintains bit position/remaining/marker state at +52/+56/+60.
inline int32_t rg_1146_bitstream_next(uint8_t* obj,
                                      int32_t (*refill)(void*, uint8_t*, int32_t)) {
    if (!obj) return -1;
    const uint32_t avail = detail::u32(obj, 60);
    const uint32_t consumed = detail::u32(obj, 56);
    if (avail <= consumed) {
        const uint32_t marker = detail::u32(obj, 52) + 1u;
        detail::w32(obj, 52, marker);
        const uint32_t limit = detail::u32(obj, 40);
        const uint32_t next = marker < limit ? ((1u << marker) - 256u) : (detail::u32(obj, 48) + 1u);
        detail::w32(obj, 60, next);
        if (detail::u8(obj, 32) != 0) {
            detail::w32(obj, 52, 9u);
            detail::w32(obj, 60, 256u);
            detail::w8(obj, 32, 0u);
        }
        if (refill) {
            uint8_t tmp[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            const int32_t got = refill(obj, tmp, 1);
            if (got <= 0) return -1;
            detail::w32(obj, 24, 0u);
            detail::w32(obj, 36, detail::u32(obj, 36) + static_cast<uint32_t>(got));
            detail::wi32(obj, 4, got < static_cast<int32_t>(detail::u32(obj, 52)) ? 0 : 0);
            detail::w32(obj, 28, static_cast<uint32_t>(got * 8) + 1u - detail::u32(obj, 52));
            detail::wi32(obj, 28, detail::i32(obj, 28) - 1);
        }
    }
    const uint32_t bitPos = detail::u32(obj, 56) & 7u;
    const uint32_t bytePos = detail::u32(obj, 56) >> 3;
    const uint8_t* data = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(detail::u32(obj, 0)));
    if (!data) return -1;
    uint32_t result = static_cast<uint32_t>(data[bytePos]) >> bitPos;
    const uint32_t need = detail::u32(obj, 52);
    const uint32_t rem = 8u - bitPos;
    if (need > rem) {
        result |= static_cast<uint32_t>(data[bytePos + 1]) << rem;
    }
    detail::w32(obj, 56, detail::u32(obj, 56) + need);
    return static_cast<int32_t>(result);
}

// 1209: find nth covering interval among 12-byte entries {start,end,payload}
// at +0x18; returns payload+16 or 0.
inline uint32_t rg_1209_nth_covering_interval(const uint8_t* obj, int32_t nth, int32_t coordinate) {
    if (!obj) return 0;
    const int32_t count = detail::i32(obj, 56);
    if (count <= 0) return 0;
    const uint8_t* table = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(detail::u32(obj, 24)));
    if (!table) return 0;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* e = table + static_cast<std::size_t>(i) * 12u;
        const int32_t begin = detail::i32(e, 4);
        const int32_t end = detail::i32(e, 8);
        if (begin <= coordinate && end > coordinate) {
            if (nth == 1) return detail::u32(e, 0) + 16u;
            --nth;
        }
    }
    return 0;
}

// 1389: big-endian segment-table expansion / u32 interval decode with growth.
inline int32_t rg_1389_expand_be_segments(std::vector<uint32_t>& table, const uint8_t* segment,
                                          std::size_t segmentBytes) {
    if (!segment || segmentBytes < 4) return -1;
    uint32_t index = 0;
    for (std::size_t off = 0; off + 4 <= segmentBytes; off += 4) {
        const uint32_t raw = (static_cast<uint32_t>(segment[off]) << 24) |
                             (static_cast<uint32_t>(segment[off + 1]) << 16) |
                             (static_cast<uint32_t>(segment[off + 2]) << 8) |
                             static_cast<uint32_t>(segment[off + 3]);
        const uint32_t count = raw & 0xFFFFu;
        const uint32_t base = raw >> 16;
        if (count > 0 && table.size() < index + count) table.resize(index + count, 0u);
        for (uint32_t i = 0; i < count; ++i) table[index + i] = base + i;
        index += count;
    }
    return static_cast<int32_t>(index);
}

// 1498: giant point-set bounding-box accumulator (31KB WAT); only bounds math
// is modeled standalone, full asyncify walk deferred.
struct RgBBox2f { float minX, minY, maxX, maxY; };
inline RgBBox2f rg_1498_accumulate_bbox(const float* pts, std::size_t count) {
    RgBBox2f box{0, 0, 0, 0};
    if (!pts || count == 0) return box;
    box.minX = box.maxX = pts[0];
    box.minY = box.maxY = pts[1];
    for (std::size_t i = 1; i < count; ++i) {
        const float x = pts[i * 2], y = pts[i * 2 + 1];
        box.minX = std::min(box.minX, x);
        box.minY = std::min(box.minY, y);
        box.maxX = std::max(box.maxX, x);
        box.maxY = std::max(box.maxY, y);
    }
    return box;
}

// 1548: select points by record bitmap, sort ascending and count.
inline std::size_t rg_1548_select_sort_count(const uint8_t* records, std::size_t recordCount,
                                             std::size_t stride, std::size_t bitOffset,
                                             std::vector<uint32_t>& out) {
    out.clear();
    if (!records || stride == 0) return 0;
    for (std::size_t i = 0; i < recordCount; ++i) {
        const uint8_t* rec = records + i * stride;
        const std::size_t byteIdx = bitOffset / 8u;
        if (byteIdx >= stride) continue;
        const uint8_t b = rec[byteIdx];
        if ((b >> (bitOffset & 7u)) & 1u) out.push_back(static_cast<uint32_t>(i));
    }
    std::sort(out.begin(), out.end());
    return out.size();
}

// 1670: nearest filtered candidate threshold comparison and pointer replace.
inline bool rg_1670_pick_nearest_candidate(uint8_t* obj, const uint8_t* candidates,
                                           std::size_t count, int32_t threshold) {
    if (!obj || !candidates) return false;
    uint32_t best = 0xFFFFFFFFu;
    std::size_t bestIndex = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const uint8_t* cand = candidates + i * 28u;
        const int32_t value = detail::i32(cand, 68);
        if (value <= threshold && static_cast<uint32_t>(value) < best) {
            best = static_cast<uint32_t>(value);
            bestIndex = i;
        }
    }
    if (best == 0xFFFFFFFFu) return false;
    const uint8_t* picked = candidates + bestIndex * 28u;
    detail::w32(obj, 0, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(picked)));
    return true;
}

// 1780: detach doubly-linked list node by payload and update head/tail/current.
struct RgListHead { uint32_t head, tail, current, count; };
inline bool rg_1780_detach_list_node(RgListHead* list, const uint8_t* target) {
    if (!list || !target) return false;
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(list->head));
    std::size_t guard = 0;
    while (cur && guard++ < 1000000u) {
        if (cur == target) {
            const uint32_t prev = detail::u32(cur, 8);
            const uint32_t next = detail::u32(cur, 12);
            if (prev) detail::w32(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(prev)), 12, next);
            else list->head = next;
            if (next) detail::w32(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(next)), 8, prev);
            else list->tail = prev;
            if (list->current == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(cur)))
                list->current = next;
            if (list->count) --list->count;
            return true;
        }
        cur = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(detail::u32(cur, 12)));
    }
    return false;
}

// 1845: radix-4 FFT butterfly stage with final 0.70710677 twiddle support.
inline void rg_1845_radix4_stage(float* re, float* im, const float* cosTable,
                                 const float* sinTable, int count, int stage) {
    if (!re || !im || count <= 0) return;
    const int half = count / 2;
    for (int i = 0; i < half; ++i) {
        const float c = cosTable ? cosTable[i] : 1.0f;
        const float s = sinTable ? sinTable[i] : 0.0f;
        const float k = (stage > 0 && i == count - 1) ? 0.70710677f : 1.0f;
        const float ar = re[i], ai = im[i];
        const float br = re[i + half], bi = im[i + half];
        const float tr = (br * c - bi * s) * k;
        const float ti = (br * s + bi * c) * k;
        re[i] = ar + tr;
        im[i] = ai + ti;
        re[i + half] = ar - tr;
        im[i + half] = ai - ti;
    }
}

// 1955: 7-point fixed-point DCT combination with 10-bit table lookup.
inline void rg_1955_dct7_fixed(const int32_t* in, int32_t* out, const int16_t* table) {
    if (!in || !out) return;
    for (int k = 0; k < 7; ++k) {
        int64_t acc = 0;
        for (int n = 0; n < 7; ++n) {
            const int32_t coeff = table ? static_cast<int32_t>(table[k * 7 + n])
                                        : ((k == 0 || n == 0) ? 512 : 256);
            acc += static_cast<int64_t>(in[n]) * coeff;
        }
        out[k] = static_cast<int32_t>(acc >> 10);
    }
}

// 2215: table entry byte-swap and clamp to upper bound; returns chosen value.
inline uint32_t rg_2215_table_lookup_swapped(const uint8_t* obj, uint32_t index,
                                             uint32_t* outHigh) {
    if (!obj) return 0;
    const uint32_t limit = detail::u32(obj, 732);
    const uint8_t* table = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(detail::u32(obj, 736)));
    if (!table) return 0;
    uint32_t lo = 0, hi = 0;
    if (detail::u16(obj, 210) != 0) {
        if (index >= limit) return 0;
        const uint8_t* p = table + static_cast<std::size_t>(index) * 4u;
        uint32_t raw = 0;
        std::memcpy(&raw, p, 4);
        const uint32_t swapped = detail::bswap32(raw);
        lo = swapped;
        hi = limit > index ? detail::u32(obj, 704) : 0;
    } else {
        if (index < limit) {
            const uint8_t* p = table + static_cast<std::size_t>(index) * 2u;
            lo = (static_cast<uint32_t>(p[0]) << 8) | p[1];
            hi = lo;
        } else {
            const uint8_t* p = table + static_cast<std::size_t>(limit) * 2u;
            lo = (static_cast<uint32_t>(p[0]) << 8) | p[1];
            const uint32_t b = detail::u32(obj, 704);
            if (lo > b) {
                hi = lo;
                lo = b;
            } else {
                hi = b;
            }
        }
    }
    if (outHigh) *outHigh = hi;
    const uint32_t base = detail::u32(obj, 704);
    const uint32_t chosen = lo < base ? lo : base;
    return chosen;
}

// 2490: fore_rgb global descriptor initialization (stores vtable constants at
// fixed global addresses 846904..846920); modeled via an explicit context.
// WAT stores i64 188978561070 = 0x0000002C0000002E at 846912: low word 46
// (846912), high word 44 (846916).
struct RgForeRgbGlobals {
    uint32_t g846904 = 0, g846908 = 0, g846912 = 0, g846916 = 0, g846920 = 0;
};
inline void rg_2490_init_fore_rgb_globals(RgForeRgbGlobals* g, void (*init266)(uint32_t)) {
    g->g846908 = 0u;
    g->g846904 = 792984u;
    g->g846904 = 787824u;
    g->g846912 = 0x2Eu;
    g->g846916 = 0x2Cu;
    g->g846904 = 787536u;
    if (init266) init266(846920u);
}

// 3008: CScriptBlock copy + output-parameter callback.
inline int32_t rg_3008_copy_script_block(const uint8_t* src, uint8_t* dst,
                                         void (*report)(void*, const uint8_t*, const uint8_t*)) {
    if (!src || !dst) return 0;
    std::memcpy(dst, src, 80);
    const uint32_t objPtr = detail::u32(src, 16);
    detail::w32(dst, 32, objPtr);
    if (report) report(dst, src, dst);
    return 1;
}

// 3678: constructor-style setup: assigns a C string into a short/long
// string object at +4 (SSO <=10 chars, else malloc via 201 and cap|0x80000000),
// zeroes/fills fields, stores self pointers +36/+128/+156, copies global
// 840424 into +124, increments global 840380, and defaults port at +16 to 80
// when param2 is 0. Returns obj.
using rg_3678_alloc_fn = uint8_t* (*)(uint32_t size);
inline uint8_t* rg_3678_init_http_slot(uint8_t* obj, const char* host,
                                       uint32_t portOrZero, uint32_t static840424,
                                       uint32_t* counter840380,
                                       rg_3678_alloc_fn alloc201) {
    if (!obj || !host) return obj;
    detail::w32(obj, 0, 732184u);
    const uint32_t len = static_cast<uint32_t>(std::strlen(host));
    uint8_t* dst = obj + 4;
    if (len >= 11u) {
        const uint32_t cap = (len | 15u) + 1u;
        uint8_t* p = alloc201 ? alloc201(cap) : nullptr;
        if (!p) return obj;
        dst = p;
        detail::w32(obj, 4, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)));
        detail::w32(obj, 8, len);
        detail::w32(obj, 12, cap | 0x80000000u);
    } else {
        detail::w8(obj, 15, static_cast<uint8_t>(len));
    }
    if (len != 0u) std::memcpy(dst, host, len);
    dst[len] = 0;
    detail::wr<uint64_t>(obj, 40, 0ull);
    detail::w16(obj, 16, static_cast<uint16_t>(portOrZero));
    detail::wr<uint64_t>(obj, 20, 0ull);
    detail::wr<uint64_t>(obj, 28, 0ull);
    detail::wr<uint64_t>(obj, 56, 0ull);
    detail::wr<uint64_t>(obj, 48, 0xFFFFFFFF00000000ull);
    detail::w32(obj, 36, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj + 40)));
    detail::w16(obj, 64, 0u);
    detail::wr<uint64_t>(obj, 68, 0ull);
    detail::wr<uint64_t>(obj, 76, 0ull);
    detail::wr<uint64_t>(obj, 84, 0ull);
    detail::wr<uint64_t>(obj, 92, 0ull);
    detail::w32(obj, 120, 0u);
    detail::wr<uint64_t>(obj, 100, 4095ull);
    if (counter840380) *counter840380 += 1u;
    detail::w32(obj, 0, 739240u);
    detail::w32(obj, 124, static840424);
    detail::wr<uint64_t>(obj, 132, 0ull);
    detail::w32(obj, 128, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj + 132)));
    detail::wr<uint64_t>(obj, 160, 0ull);
    detail::w32(obj, 156, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj + 160)));
    detail::wr<uint64_t>(obj, 140, 0ull);
    detail::wr<uint64_t>(obj, 148, 0ull);
    detail::wr<uint64_t>(obj, 168, 0ull);
    detail::wr<uint64_t>(obj, 173, 0ull);
    if (portOrZero == 0u) detail::w16(obj, 16, 80u);
    return obj;
}

// 3846: deadbeef magic-guarded buffer clear callback.
inline bool rg_3846_clear_if_deadbeef(uint8_t* obj, void (*clearCallback)(void*, void*),
                                      void* ctx) {
    if (!obj) return false;
    if (detail::u32(obj, 12) != 0xdeadbeefu) return false;
    if (clearCallback) clearCallback(ctx, obj);
    std::memset(obj, 0, 40);
    return true;
}

// 3884: allocate 72 bytes, construct via call 389, write vtable and field
// defaults, then conditionally copy from src via call 1615 when copyFlag != 0.
// Asyncify restore/exception branch (flag 845224 == 1 after call 389, calls
// 0/198/6) is unwind-only and returns nullptr here.
using rg_3884_alloc_fn = uint8_t* (*)(std::size_t);
using rg_3884_construct_fn = uint8_t* (*)(uint8_t*);
using rg_3884_copy_fn = void (*)(uint8_t*, const uint8_t*);
inline uint8_t* rg_3884_alloc_obj72(const uint8_t* src, uint32_t copyFlag,
                                    rg_3884_alloc_fn alloc201,
                                    rg_3884_construct_fn construct389,
                                    rg_3884_copy_fn copy1615,
                                    uint32_t* asyncFlag845224) {
    if (!alloc201 || !construct389 || !asyncFlag845224) return nullptr;
    uint8_t* local2 = alloc201(72u);
    *asyncFlag845224 = 0u;
    uint8_t* local3 = construct389(local2);
    uint32_t local5 = *asyncFlag845224;
    *asyncFlag845224 = 0u;
    local5 = (local5 != 1u) ? 1u : 0u;
    if (!local5) return nullptr;
    detail::wr<uint64_t>(local3, 40, uint64_t{0});
    detail::w32(local3, 36, 731332u);
    detail::w32(local3, 0, 731220u);
    detail::wr<uint64_t>(local3, 48, uint64_t{0});
    detail::wr<uint64_t>(local3, 56, uint64_t{0});
    detail::wr<uint64_t>(local3, 61, uint64_t{0});
    if (copyFlag != 0u && copy1615) copy1615(local3, src);
    return local3;
}

// 3994: copy cached state (i64 +120->+4, f32 +156->+12, f32 +160->+24,
// i64 +164->+28), then invoke slot +164 (type 0 (i32)->()) for every item in
// pointer ranges +132/+136 then +144/+148; the item pointer itself is passed.
using rg_3994_invoke_fn = void (*)(void* item, uint32_t table_index);
inline void rg_3994_copy_state_and_notify(uint8_t* obj, rg_3994_invoke_fn invoke) {
    if (!obj || !invoke) return;
    detail::wr<uint64_t>(obj, 4, detail::rd<uint64_t>(obj, 120));
    detail::wf32(obj, 12, detail::f32(obj, 156));
    detail::wf32(obj, 24, detail::f32(obj, 160));
    detail::wr<uint64_t>(obj, 28, detail::rd<uint64_t>(obj, 164));
    static const std::size_t kRanges[2][2] = {{132, 136}, {144, 148}};
    for (int r = 0; r < 2; ++r) {
        const uint32_t begin = detail::u32(obj, kRanges[r][0]);
        const uint32_t end = detail::u32(obj, kRanges[r][1]);
        for (uint32_t p = begin; p != end; p += 4u) {
            void* item = detail::ptr_from_u32(
                detail::u32(detail::ptr_from_u32(p), 0));
            void* vtable = detail::ptr_from_u32(detail::u32(item, 0));
            invoke(item, detail::u32(vtable, 164));
        }
    }
}

// 3995: invoke slot +16 (type 13 (i32,i32,f32)->()) for items in ranges
// +144/+148 then +132/+136, plus the single object at +176, passing (item, a, f).
using rg_3995_invoke_fn = void (*)(void* item, uint32_t table_index,
                                   int32_t a, float f);
inline void rg_3995_dispatch_slot16(uint8_t* obj, int32_t a, float f, int32_t,
                                    rg_3995_invoke_fn invoke) {
    if (!obj || !invoke) return;
    static const std::size_t kRanges[2][2] = {{144, 148}, {132, 136}};
    for (int r = 0; r < 2; ++r) {
        const uint32_t begin = detail::u32(obj, kRanges[r][0]);
        const uint32_t end = detail::u32(obj, kRanges[r][1]);
        for (uint32_t p = begin; p != end; p += 4u) {
            void* item = detail::ptr_from_u32(
                detail::u32(detail::ptr_from_u32(p), 0));
            void* vtable = detail::ptr_from_u32(detail::u32(item, 0));
            invoke(item, detail::u32(vtable, 16), a, f);
        }
    }
    void* single = detail::ptr_from_u32(detail::u32(obj, 176));
    if (single) {
        void* vtable = detail::ptr_from_u32(detail::u32(single, 0));
        invoke(single, detail::u32(vtable, 16), a, f);
    }
}

// 3996: invoke slot +12 (type 13) for items in ranges +144/+148 then +132/+136,
// plus the single object at +176, passing (item, a, f). The 4th argument is unused.
inline void rg_3996_broadcast_slot12(uint8_t* obj, int32_t a, float f, int32_t,
                                    rg_3995_invoke_fn invoke) {
    if (!obj || !invoke) return;
    static const std::size_t kRanges[2][2] = {{144, 148}, {132, 136}};
    for (int r = 0; r < 2; ++r) {
        const uint32_t begin = detail::u32(obj, kRanges[r][0]);
        const uint32_t end = detail::u32(obj, kRanges[r][1]);
        for (uint32_t p = begin; p != end; p += 4u) {
            void* item = detail::ptr_from_u32(
                detail::u32(detail::ptr_from_u32(p), 0));
            void* vtable = detail::ptr_from_u32(detail::u32(item, 0));
            invoke(item, detail::u32(vtable, 12), a, f);
        }
    }
    void* single = detail::ptr_from_u32(detail::u32(obj, 176));
    if (single) {
        void* vtable = detail::ptr_from_u32(detail::u32(single, 0));
        invoke(single, detail::u32(vtable, 12), a, f);
    }
}

// 4001: acc = *(i32*)(obj+40); for items in ranges +132/+136 then +144/+148,
// acc |= invoke(item, *(u32*)(*(u32*)item + 80)) via type 1 (i32)->i32; return acc.
using rg_4001_invoke_fn = int32_t (*)(void* item, uint32_t table_index);
inline int32_t rg_4001_or_virtual_slot50(const uint8_t* obj, rg_4001_invoke_fn invoke) {
    if (!obj || !invoke) return 0;
    int32_t acc = detail::i32(obj, 40);
    static const std::size_t kRanges[2][2] = {{132, 136}, {144, 148}};
    for (int r = 0; r < 2; ++r) {
        const uint32_t begin = detail::u32(obj, kRanges[r][0]);
        const uint32_t end = detail::u32(obj, kRanges[r][1]);
        for (uint32_t p = begin; p != end; p += 4u) {
            void* item = detail::ptr_from_u32(
                detail::u32(detail::ptr_from_u32(p), 0));
            void* vtable = detail::ptr_from_u32(detail::u32(item, 0));
            acc |= invoke(item, detail::u32(vtable, 80));
        }
    }
    return acc;
}

// 4009: advance cursor key by one; binary-search the ordered 16-byte entry table
// (first u32 key) and return 1-based index (0 when not found). A match at index 0
// is skipped so the loop retries with key+1; on miss, return lower_bound index
// (when < count and non-zero) with *cursor = entry[lo].key, else 0 and *cursor = 0.
inline int32_t rg_4009_next_key_index(const uint8_t* obj, uint32_t* cursor) {
    if (!obj || !cursor) return 0;
    const uint32_t count = detail::u32(obj, 16);
    if (count == 0) {
        *cursor = 0;
        return 0;
    }
    const uint8_t* entries =
        static_cast<const uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 20)));
    uint32_t key = *cursor;
    for (;;) {
        key += 1u;
        uint32_t lo = 0;
        uint32_t hi = count;
        bool matchAtZero = false;
        while (lo < hi) {
            const uint32_t mid = lo + ((hi - lo) >> 1u);
            const uint32_t v = detail::u32(entries, static_cast<std::size_t>(mid) * 16u);
            if (v == key) {
                if (mid == 0) {
                    matchAtZero = true;
                    break;
                }
                *cursor = key;
                return static_cast<int32_t>(mid + 1u);
            }
            if (key > v) lo = mid + 1u;
            else hi = mid;
        }
        if (matchAtZero) continue;
        if (lo >= count) {
            *cursor = 0;
            return 0;
        }
        if (lo != 0) {
            *cursor = detail::u32(entries, static_cast<std::size_t>(lo) * 16u);
            return static_cast<int32_t>(lo + 1u);
        }
        *cursor = 0;
        return 0;
    }
}

// 4022: map member replacement and scalar field assignment.
template <class K, class V>
inline bool rg_4022_replace_map_member(std::map<K, V>& table, const K& key, const V& value,
                                       uint8_t* obj, int32_t scalar) {
    auto it = table.find(key);
    if (it != table.end()) it->second = value;
    else table.emplace(key, value);
    if (obj) detail::wi32(obj, 700, scalar);
    return true;
}

// 4033: clear-time dispatch with 712844 frame over child pointer range +824/+828.
// Path: if *(u8*)(obj+756)==0, call vtable slot +420 of obj with (obj); copy six
// f32 from arg2+4..+24 into a 32-byte stack frame [712844, f1..f6, 0]; if
// arg3==0, call *(u32*)(*(u32*)(obj+4)+144) with (obj+4, frame); then for each
// item in [*(u32*)(obj+824), *(u32*)(obj+828)) call *(u32*)(*(u32*)item+132)
// with (item, arg1, frame, 0). All calls are call_indirect; the table index is
// loaded at runtime. Return is void.
using rg_4033_notify_fn = void (*)(void* obj, uint32_t table_index);
using rg_4033_dispatch_fn = void (*)(void* member, void* frame, uint32_t table_index);
using rg_4033_child_fn = void (*)(void* child, int32_t a, void* frame, int32_t zero,
                                  uint32_t table_index);
inline void rg_4033_dispatch_slot84(uint8_t* obj, int32_t a, const uint8_t* arg2,
                                    int32_t arg3, rg_4033_notify_fn notify,
                                    rg_4033_dispatch_fn dispatch,
                                    rg_4033_child_fn invoke) {
    if (!obj) return;
    if (detail::u8(obj, 756) == 0) {
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(obj, 0)));
        const uint32_t slot = vtable ? detail::u32(vtable, 420) : 0u;
        if (notify) notify(obj, slot);
    }
    uint8_t frame[32] = {};
    detail::w32(frame, 0, 712844u);
    if (arg2) {
        for (std::size_t i = 1; i <= 6; ++i) {
            const float f = detail::f32(arg2, 4u * i);
            detail::wf32(frame, 4u * i, f);
        }
    }
    if (arg3 == 0) {
        const uint32_t memberAddr = detail::u32(obj, 4);
        uint8_t* memberTable = static_cast<uint8_t*>(
            detail::ptr_from_u32(memberAddr));
        const uint32_t slot = memberTable ? detail::u32(memberTable, 144) : 0u;
        if (dispatch) dispatch(obj + 4, frame, slot);
    }
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 824)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 828)));
    while (cur != end) {
        const uint32_t itemAddr = detail::u32(cur, 0);
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(itemAddr));
        uint32_t slot = 0u;
        if (itemAddr) {
            uint8_t* vtable = static_cast<uint8_t*>(
                detail::ptr_from_u32(detail::u32(item, 0)));
            slot = vtable ? detail::u32(vtable, 132) : 0u;
        }
        if (invoke) invoke(item, a, frame, 0, slot);
        cur += 4;
    }
}

// 4039: iterate the pointer range [*(u32*)(obj+128), *(u32*)(obj+132)); for
// each item read vtable=*(u32*)item and table index=*(u32*)(vtable+12), then
// invoke(item, a, f, table_index) via type 13 (i32,i32,f32)->().
inline void rg_4039_broadcast_slot0c(uint8_t* obj, int32_t a, float f, int32_t,
                                     void (*invoke)(void* item, int32_t a, float f,
                                                    uint32_t table_index)) {
    if (!obj || !invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 128)));
    uint8_t* end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 132)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        const uint32_t slot = detail::u32(vtable, 12);
        invoke(item, a, f, slot);
        cur += 4;
    }
}

// 4042: build a 712844 frame with six f32 copied from arg2+4..+24; when
// arg3==0, call the object's vtable +144 slot with (obj, frame); then walk the
// pointer range [*(u32*)(obj+128), *(u32*)(obj+132)) and invoke each item's
// vtable +132 slot with (item, arg1, frame, 0). All calls are call_indirect
// type 2 / type 7 with the loaded table index; return is void.
using rg_4042_frame_fn = void (*)(void* obj, void* frame, uint32_t table_index);
using rg_4042_child_fn = void (*)(void* item, int32_t a, void* frame, int32_t zero,
                                  uint32_t table_index);
inline void rg_4042_dispatch_slot84(uint8_t* obj, int32_t a, const uint8_t* arg2,
                                    int32_t arg3, rg_4042_frame_fn dispatch,
                                    rg_4042_child_fn invoke) {
    if (!obj) return;
    uint8_t frame[32] = {};
    detail::w32(frame, 0, 712844u);
    if (arg2) {
        for (std::size_t i = 1; i <= 6; ++i) {
            const float f = detail::f32(arg2, 4u * i);
            detail::wf32(frame, 4u * i, f);
        }
    }
    if (arg3 == 0) {
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(obj, 0)));
        const uint32_t slot = vtable ? detail::u32(vtable, 144) : 0u;
        if (dispatch) dispatch(obj, frame, slot);
    }
    if (!invoke) return;
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 128)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 132)));
    while (cur != end) {
        const uint32_t itemAddr = detail::u32(cur, 0);
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(itemAddr));
        uint32_t slot = 0u;
        if (itemAddr) {
            uint8_t* vtable = static_cast<uint8_t*>(
                detail::ptr_from_u32(detail::u32(item, 0)));
            slot = vtable ? detail::u32(vtable, 132) : 0u;
        }
        invoke(item, a, frame, 0, slot);
        cur += 4;
    }
}

// 4043: OR initial u32 at +40 with results polled over the child pointer range
// +128/+132; each child's vtable slot +80 supplies the type-1 table index.
using rg_4043_poll_fn = int32_t (*)(void* item, uint32_t table_index);
inline int32_t rg_4043_or_slot50(uint8_t* obj, rg_4043_poll_fn poll) {
    if (!obj) return 0;
    int32_t acc = detail::i32(obj, 40);
    if (!poll) return acc;
    uint8_t* cur = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 128)));
    uint8_t* end = static_cast<uint8_t*>(
        detail::ptr_from_u32(detail::u32(obj, 132)));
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

// 4050: optional vtable +420 notify on obj-4 when byte +752 is zero, then
// dispatch two pointer ranges (+832/+836, then +820/+824) via each child's
// vtable slot +16 with (a, f); callback receives the selected table index.
inline void rg_4050_broadcast_slot10(uint8_t* obj, int32_t a, float f, int32_t,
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
        invoke(item, a, f, detail::u32(vtable, 16));
        cur += 4;
    }
    cur = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 820)));
    end = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 824)));
    while (cur != end) {
        uint8_t* item = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(cur, 0)));
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(item, 0)));
        invoke(item, a, f, detail::u32(vtable, 16));
        cur += 4;
    }
}

// 4064: nested collection/sublist callback (38KB WAT); only shallow traversal
// model, full callback plumbing deferred.
inline std::size_t rg_4064_visit_sublists(const std::vector<std::vector<void*>>& lists,
                                          void (*cb)(void*)) {
    if (!cb) return 0;
    std::size_t n = 0;
    for (const auto& list : lists)
        for (void* p : list)
            if (p) { cb(p); ++n; }
    return n;
}

// 4077: derive offsets +0x18/+0x1c/+0x24 from pointer at +0 and fields
// 204/208/236 of the target object (shift left 6).
inline int32_t rg_4077_compute_shifted_offsets(uint8_t* obj, const uint8_t* target) {
    if (!obj || !target) return 0;
    const uint32_t ptr = detail::u32(obj, 0);
    (void)ptr;
    detail::w32(obj, 24, detail::u32(target, 204) << 6);
    detail::w32(obj, 28, 0u - (detail::u32(target, 208) << 6));
    detail::wi32(obj, 36, static_cast<int32_t>(static_cast<int16_t>(detail::u16(target, 236))) << 6);
    return 0;
}

// 4102: CSurfaceManager chunked array string lookup/hash fallback (deferred
// shape only).
inline bool rg_4102_surface_lookup_shape(const uint8_t* obj) {
    return obj != nullptr && detail::u32(obj, 0) != 0;
}

// 4159: construct 0x40-byte object with two refcounted string fields and
// invoke call 2(1757, obj-64) before returning obj. The global exception
// flag at 845224 is cleared before the call and reloaded/cleared after; the
// exception unwind path (calls 0/198/203/6) remains external.
using rg_4159_call2_fn = void (*)(uint32_t id, uint8_t* arg);
inline uint8_t* rg_4159_construct_object(uint8_t* obj, const uint8_t* src1,
                                         const uint8_t* src2, uint32_t static840424,
                                         uint32_t* asyncFlag845224,
                                         rg_4159_call2_fn call2) {
    if (!obj || !src1 || !src2 || !asyncFlag845224) return obj;
    detail::w32(obj, 4, static840424);
    detail::wr<uint64_t>(obj, 8, 0ull);
    detail::wr<uint64_t>(obj, 16, 0ull);
    detail::w32(obj, 24, 0u);
    detail::w32(obj, 0, 724288u);
    detail::w32(obj, 28, detail::u32(src1, 0));
    const uint32_t p = detail::u32(src1, 4);
    detail::w32(obj, 32, p);
    if (p) {
        uint8_t* ctl = static_cast<uint8_t*>(detail::ptr_from_u32(p));
        detail::w32(ctl, 4, detail::u32(ctl, 4) + 1u);
    }
    detail::w32(obj, 36, detail::u32(src2, 0));
    const uint32_t q = detail::u32(src2, 4);
    detail::w32(obj, 40, q);
    if (q) {
        uint8_t* ctl = static_cast<uint8_t*>(detail::ptr_from_u32(q));
        detail::w32(ctl, 4, detail::u32(ctl, 4) + 1u);
    }
    detail::wr<uint64_t>(obj, 44, 0ull);
    detail::w8(obj, 60, 0u);
    detail::w32(obj, 52, 0u);
    detail::w32(asyncFlag845224, 0, 0u);
    if (call2) call2(1757u, obj + 64);
    const uint32_t flag = detail::u32(asyncFlag845224, 0);
    detail::w32(asyncFlag845224, 0, 0u);
    if (flag == 1u) {
        // Original enters the exception-only cleanup sequence (call 0, then
        // optional free at +44 when i8(+55)<0, destroy +36 and +28, call 6).
        // That unwind path is external to this observable-field model.
    }
    return obj;
}

// 4182: member-function thunk adjustment. Sync path (global4==0):
//  target = *(u32*)(obj+8); adjTarget = target ?
//  target + *(i32*)(*(u32*)target - 152) : 0; raw = *(u32*)(obj+4);
//  local2 = adjTarget + (raw >>s 1); base = *(u32*)(obj+0);
//  tableIndex = (raw & 1) ? *(u32*)(base + *(u32*)local2) + base : base;
//  call_indirect type11(local2, value) with that table index. No result.
using rg_4182_invoke_fn = void (*)(int32_t arg, float value, int32_t table_index);
inline void rg_4182_invoke_member_adjusted(uint8_t* obj, float value,
                                           rg_4182_invoke_fn invoke) {
    if (!obj || !invoke) return;
    const uint32_t raw = detail::u32(obj, 4);
    const uint32_t target = detail::u32(obj, 8);
    uint32_t adjTarget = 0u;
    if (target != 0u) {
        const uint32_t vptr = detail::u32(detail::ptr_from_u32(target), 0);
        const int32_t off = detail::i32(detail::ptr_from_u32(vptr - 152u), 0);
        adjTarget = target + static_cast<uint32_t>(off);
    }
    const int32_t s = static_cast<int32_t>(raw);
    const int32_t shifted = (s >= 0)
        ? (s / 2)
        : static_cast<int32_t>((static_cast<uint32_t>(s) >> 1) | 0x80000000u);
    const uint32_t local2 = adjTarget + static_cast<uint32_t>(shifted);
    const uint32_t base = detail::u32(obj, 0);
    uint32_t tableIndex = base;
    if ((raw & 1u) != 0u) {
        const uint32_t delta = detail::u32(detail::ptr_from_u32(local2), 0);
        tableIndex = detail::u32(detail::ptr_from_u32(base + delta), 0);
    }
    invoke(static_cast<int32_t>(local2), value, static_cast<int32_t>(tableIndex));
}

// 4195: dispatch to inner (+124) and subobject (+160) through their adjusted
// vtable views. For each non-null target: off = *(i32*)(*(u32*)target - 152);
// adjusted = target + off; slot = *(u32*)(*(u32*)adjusted + 12); invoke(adjusted,
// slot, a, f) via type 13 (i32,i32,f32)->(). The original's 4th parameter is
// overwritten by the table index and unused.
using rg_4195_invoke_fn = void (*)(void* adjusted, uint32_t table_index, int32_t a, float f);
inline void rg_4195_dispatch_two_inner(uint8_t* obj, int32_t a, float f,
                                       rg_4195_invoke_fn invoke) {
    if (!obj || !invoke) return;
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
        const uint32_t slot = detail::u32(adjusted_vtable, 12);
        invoke(adjusted, slot, a, f);
    }
}

// 4202: dispatch six f32 members via this vtable slots +84/+88/+92/+104/+108/+112
// and call_indirect type 11 (i32,f32)->() with table index. Fields are loaded in
// order +116, +120, +136, +140, +144, +148 before each call; vtable and slot are
// re-read per call.
using rg_4202_invoke_fn = void (*)(void* obj, uint32_t table_index, float value);
inline void rg_4202_dispatch_members(uint8_t* obj, rg_4202_invoke_fn invoke) {
    if (!obj || !invoke) return;
    static const std::size_t kFields[6] = {116, 120, 136, 140, 144, 148};
    static const std::size_t kSlots[6] = {84, 88, 92, 104, 108, 112};
    for (int i = 0; i < 6; ++i) {
        const float value = detail::f32(obj, kFields[i]);
        uint8_t* vtable = static_cast<uint8_t*>(
            detail::ptr_from_u32(detail::u32(obj, 0)));
        const uint32_t slot = detail::u32(vtable, kSlots[i]);
        invoke(obj, slot, value);
    }
}

// 4208: oldFlags=*(u32*)(obj+40); inner=*(u32*)(obj+124); if inner==0 return
// oldFlags; else adjusted=inner+*(i32*)(*(u32*)inner-152), slot=*(u32*)(*(u32*)adjusted+80),
// return oldFlags | invoke(adjusted, slot) via type 1 (i32)->i32.
using rg_4208_invoke_fn = int32_t (*)(void* adjusted, uint32_t table_index);
inline int32_t rg_4208_or_slot50_with_flags(const uint8_t* obj, rg_4208_invoke_fn invoke) {
    if (!obj) return 0;
    const int32_t oldFlags = detail::i32(obj, 40);
    uint8_t* inner = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 124)));
    if (!inner || !invoke) return oldFlags;
    uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(inner, 0)));
    const int32_t vcall_off = detail::i32(vtable - 152, 0);
    uint8_t* adjusted = inner + vcall_off;
    uint8_t* adjusted_vtable =
        static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(adjusted, 0)));
    const uint32_t slot = detail::u32(adjusted_vtable, 80);
    return oldFlags | invoke(adjusted, slot);
}

// 4197: optional inner (+124) and subobject (+160) dispatch; for each non-null
// target: vtable=*(u32*)target; offset=*(i32*)(vtable-152); adjusted=target+
// offset; slot=*(u32*)(*(u32*)adjusted+80); acc |= invoke(adjusted, slot) via
// call_indirect (type 1) (i32)->i32. Returns oldFlags=*(i32*)(obj+40) ORed with
// both results, skipping null targets.
using rg_4197_invoke_fn = int32_t (*)(void* adjusted, uint32_t table_index);
inline int32_t rg_4197_or_optional_inner_slots(const uint8_t* obj,
                                               rg_4197_invoke_fn invoke) {
    if (!obj) return 0;
    int32_t acc = detail::i32(obj, 40);
    if (!invoke) return acc;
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
        const uint32_t slot = detail::u32(adjusted_vtable, 80);
        acc |= invoke(adjusted, slot);
    }
    return acc;
}

// 4219: 7-word stack record construction and double-layer virtual dispatch:
// record is 28 bytes (u32 tag 712844 at +0, six f32 from src+4..src+24);
// when flag==0 call obj->vtable[+144](obj, rec) via table, then always call
// member = *(u32*)(obj+468), member->vtable[+364](member, arg, rec) via table.
struct RgStackRecord7 {
    uint32_t vtable = 712844u;
    float f[6] = {0, 0, 0, 0, 0, 0};
};
using rg_record2_fn = void (*)(void* target, uint32_t table_index,
                               RgStackRecord7* rec);
using rg_record5_fn = void (*)(void* member, uint32_t table_index,
                               int32_t arg, RgStackRecord7* rec);
inline void rg_4219_build_record_and_dispatch(void* obj, int32_t arg,
                                              const void* src, int32_t flag,
                                              rg_record2_fn first,
                                              rg_record5_fn second) {
    if (!obj || !src) return;
    RgStackRecord7 rec;
    rec.vtable = 712844u;
    for (int i = 0; i < 6; ++i) rec.f[i] = detail::f32(src, 4 + static_cast<std::size_t>(i) * 4);
    if (flag == 0 && first) {
        void* vtable = detail::ptr_from_u32(detail::u32(obj, 0));
        const uint32_t slot = detail::u32(vtable, 144);
        first(obj, slot, &rec);
    }
    if (second) {
        void* member = detail::ptr_from_u32(detail::u32(obj, 468));
        void* vtable = detail::ptr_from_u32(detail::u32(member, 0));
        const uint32_t slot = detail::u32(vtable, 364);
        second(member, slot, arg, &rec);
    }
}

// 4221: adjust this by -4 and forward to helper 1681(adjusted, arg), returning
// its result (WAT: obj' = obj - 4 on the normal path, then call 1681).
inline uint32_t rg_4221_this4_call1681(uint8_t* obj, uint32_t arg,
                                       uint32_t (*call1681)(void*, uint32_t)) {
    if (!call1681) return 0;
    const uint32_t adjusted =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj)) - 4u;
    return call1681(reinterpret_cast<void*>(static_cast<uintptr_t>(adjusted)), arg);
}

// 4223: adjust this by -4, call helper 381(adjusted, 719904) and return the
// helper's result.
inline uint32_t rg_4223_adjust_this_call(uint8_t* obj,
                                         uint32_t (*call381)(void*, uint32_t)) {
    if (!call381) return 0;
    const uint32_t adjusted =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj)) - 4u;
    return call381(reinterpret_cast<void*>(static_cast<uintptr_t>(adjusted)), 719904u);
}

// 4227: same 7-word record; flag==0 calls (obj+4)->vtable[+144](obj+4, rec),
// then always calls member=*(u32*)(obj+472), member->vtable[+360](member,arg,rec).
inline void rg_4227_build_record_two_callbacks(void* obj, int32_t arg,
                                               const void* src, int32_t flag,
                                               rg_record2_fn first,
                                               rg_record5_fn second) {
    if (!obj || !src) return;
    RgStackRecord7 rec;
    rec.vtable = 712844u;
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
        const uint32_t slot = detail::u32(vtable, 360);
        second(member, slot, arg, &rec);
    }
}

// 4235: in-order traversal by index selecting container and invoking slots
// 0x84/0x154; implemented as indexed traversal over a child vector.
inline void* rg_4235_select_inorder(std::vector<void*> children, std::size_t index,
                                    void (*call84)(void*), void (*call154)(void*)) {
    if (index >= children.size()) return nullptr;
    void* target = children[index];
    if (!target) return nullptr;
    if (call84) call84(target);
    if (call154) call154(target);
    return target;
}

// 4259: read shared_ptr by index and invoke virtual slot 0xf8.
inline void* rg_4259_access_shared_and_call(std::vector<std::shared_ptr<void>>& slots,
                                            std::size_t index, void (*callF8)(void*)) {
    if (index >= slots.size()) return nullptr;
    void* p = slots[index].get();
    if (p && callF8) callF8(p);
    return p;
}

// 4295: read object at +0x38, adjust -0x98 by field, invoke virtual slot 0x68.
inline int32_t rg_4295_adjust_call_slot68(uint8_t* obj, float value,
                                          int32_t (*call68)(void*, float)) {
    if (!obj || !call68) return 0;
    const uint32_t p = detail::u32(obj, 0x38);
    if (!p) return 0;
    uint8_t* base = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(p)) - 0x98;
    const uint32_t off = detail::u32(obj, 56);
    return call68(base + off, value);
}

// 4299: read object by +0xe, adjust -0x98 and invoke virtual slot 0x58.
inline int32_t rg_4299_adjust_call_slot58(uint8_t* obj, float value,
                                          int32_t (*call58)(void*, float)) {
    if (!obj || !call58) return 0;
    const uint16_t sel = detail::u16(obj, 0xe);
    const uint32_t p = detail::u32(obj, sel & 0xFFu);
    if (!p) return 0;
    uint8_t* base = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(p)) - 0x98;
    return call58(base, value);
}

// 4306: shared_ptr target adjustment, virtual slot 0x3c returning f32; returns
// 0 when the shared_ptr is empty (matching the original null-assert path).
inline float rg_4306_shared_slot3c_f32(const uint8_t* obj, float (*call3c)(void*)) {
    if (!obj) return 0.0f;
    const uint32_t index = detail::u32(obj, 56) << 3;
    const uint32_t slot = detail::u32(obj, index + 16);
    if (!slot) return 0.0f;
    if (!call3c) return 0.0f;
    uint8_t* target = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(slot));
    return call3c(target);
}

// 4323: call helper 1149(obj, 718440), then release the returned value through
// helper 198.
inline void rg_4323_call1149_release(uint8_t* obj,
                                     uint32_t (*call1149)(void*, uint32_t),
                                     void (*release198)(uint32_t)) {
    if (!call1149) return;
    const uint32_t result = call1149(obj, 718440u);
    if (release198) release198(result);
}

// 4329: giant natural-order string tree map insertion with shared_ptr SSO;
// only key comparator bridge is modeled standalone (full function deferred).
inline int rg_4329_compare_tree_keys(const std::string& a, const std::string& b) {
    return rg_532_natural_compare(a, b);
}

// 4346: affine transform tile/mask bounds check (Asyncify path deferred);
// standalone transform + bounds test modeled.
inline bool rg_4346_affine_tile_bounds(float m00, float m01, float tx, float m10, float m11,
                                       float ty, float x, float y, float maxX, float maxY) {
    const float ox = m00 * x + m01 * y + tx;
    const float oy = m10 * x + m11 * y + ty;
    return ox >= 0.0f && oy >= 0.0f && ox <= maxX && oy <= maxY;
}

// 4400: UTF-8 -> UTF-16 conversion (mode 2): only first code point decoded in
// wave-1; this model decodes the full BMP-safe stream, surrogates included.
inline std::u16string rg_4400_utf8_to_utf16(const std::string& in, bool* ok = nullptr) {
    std::u16string out;
    bool valid = true;
    std::size_t i = 0;
    while (i < in.size()) {
        const uint8_t c = static_cast<uint8_t>(in[i]);
        uint32_t cp = 0;
        std::size_t n = 0;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
        else { valid = false; break; }
        if (i + n > in.size()) { valid = false; break; }
        for (std::size_t k = 1; k < n; ++k) {
            const uint8_t cc = static_cast<uint8_t>(in[i + k]);
            if ((cc & 0xC0) != 0x80) { valid = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!valid) break;
        i += n;
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<char16_t>(cp));
        } else if (cp <= 0x10FFFF) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            valid = false;
            break;
        }
    }
    if (ok) *ok = valid;
    return out;
}

// 4466: CAnimationLayer asyncify flag check and indirect call.
inline int32_t rg_4466_animation_flag_call(const uint8_t* obj, int32_t (*invoke)(void*)) {
    if (!obj) return 0;
    const uint32_t flags = detail::u32(obj, 8);
    if ((flags & 2u) == 0) return 0;
    if (!invoke) return 0;
    return invoke(const_cast<uint8_t*>(obj));
}

// 4470: CAnimationLayer tree lookup returning shared_ptr slot 0x1c.
inline void* rg_4470_tree_lookup_slot1c(const std::vector<std::shared_ptr<void>>& tree,
                                        std::size_t index, void* (*slot1c)(void*)) {
    if (index >= tree.size() || !tree[index]) return nullptr;
    void* p = tree[index].get();
    return slot1c ? slot1c(p) : p;
}

// 4487: copy three 8-byte blocks +88/+96/+104 -> +60/+68/+76 (24 bytes);
// slot=*(u32*)(*(u32*)(obj)+144); invoke(obj, slot, obj+56) via type 2
// (i32,i32)->(); then *(u32*)(obj+52) |= 1.
using rg_4487_invoke_fn = void (*)(void* obj, uint32_t table_index, void* arg56);
inline void rg_4487_copy3_call_clear_dirty(uint8_t* obj, rg_4487_invoke_fn invoke) {
    if (!obj) return;
    std::memcpy(obj + 60, obj + 88, 24);
    uint8_t* vtable = static_cast<uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 0)));
    const uint32_t slot = detail::u32(vtable, 144);
    if (invoke) invoke(obj, slot, obj + 56);
    detail::w32(obj, 52, detail::u32(obj, 52) | 1u);
}

// 4495: if *(u32*)(obj+124)==0 return 0; base=f32(obj+8); extra=f32(obj+164);
// if extra==0: p=u32(obj+124); vtable=u32(p,0); slot=u32(vtable,16);
// extra=(float)invoke_type1(p, slot); return base + extra - 1.0.
inline float rg_4495_compute_f32(const uint8_t* obj,
                                 int32_t (*invoke_type1)(const uint8_t*, uint32_t)) {
    if (!obj) return 0.0f;
    const uint8_t* p = static_cast<const uint8_t*>(detail::ptr_from_u32(detail::u32(obj, 124)));
    if (!p) return 0.0f;
    const float base = detail::f32(obj, 8);
    float extra = detail::f32(obj, 164);
    if (extra == 0.0f) {
        const uint8_t* vtable =
            static_cast<const uint8_t*>(detail::ptr_from_u32(detail::u32(p, 0)));
        const uint32_t slot = vtable ? detail::u32(vtable, 16) : 0u;
        extra = static_cast<float>(invoke_type1 ? invoke_type1(p, slot) : 0);
    }
    return base + extra + -1.0f;
}

// 4521: copy 6 groups of 16-byte tagged values by index (Asyncify deferred);
// standalone block copy model.
inline void rg_4521_copy_tagged_groups(uint8_t* dst, const uint8_t* src, std::size_t index) {
    if (!dst || !src) return;
    const std::size_t off = index * 16u;
    std::memcpy(dst + off, src + off, 6u * 16u);
}

// 4581: (+0xc) + (+0xa8) fallback sum then subtract 1.0.
inline float rg_4581_sum_fields_minus_one(const uint8_t* obj) {
    if (!obj) return -1.0f;
    const float a = detail::f32(obj, 0xc);
    const float b = detail::f32(obj, 0xa8);
    return a + b - 1.0f;
}

// 4682: UTF-16BE bytes -> 4-byte wide string initialization (BMP/wide model).
inline std::u32string rg_4682_utf16be_to_wide(const uint8_t* data, std::size_t byteLen) {
    std::u32string out;
    if (!data) return out;
    for (std::size_t i = 0; i + 1 < byteLen; i += 2) {
        const uint32_t unit = (static_cast<uint32_t>(data[i]) << 8) | data[i + 1];
        out.push_back(static_cast<char32_t>(unit));
    }
    return out;
}

// 3991: first object slot 0x70 lookup. If the two range pointers at
// obj+132 and obj+136 are equal, returns 0; otherwise dereferences the first
// pointer at obj+132, then reads the u32 at that object's vtable pointer +112.
inline uint32_t rg_3991_first_object_slot70(const uint8_t* obj) {
    if (!obj) return 0;
    const uint32_t start = detail::u32(obj, 132);
    const uint32_t end = detail::u32(obj, 136);
    if (start == end) return 0;
    const uint8_t* first = static_cast<const uint8_t*>(detail::ptr_from_u32(start));
    const uint32_t target = detail::u32(first, 0);
    return detail::u32(detail::ptr_from_u32(target), 112);
}

} // namespace runtime_w2_c
} // namespace artemis
