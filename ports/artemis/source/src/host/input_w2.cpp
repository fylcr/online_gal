#include "input_w2.hpp"

#include <algorithm>

namespace artemis::input_w2 {

// 1115: probe entry builds "<base>_cache" (6 bytes) and schedules the
// async IDB existence check via fixed slots 2486 (call), 2487 (cb), 2488 (err).
CacheProbe in_1115_probe_cache_resource(const std::string& base_path) {
    CacheProbe r;
    r.key = base_path;
    r.key.append("_cache", 6);
    r.slots[0] = 2486;
    r.slots[1] = 2487;
    r.slots[2] = 2488;
    r.invoked = true;
    return r;
}

// 1272: Q16 fixed-point multiply (truncating toward negative infinity via >>).
std::int32_t in_1272_q16_mul(std::int32_t a, std::int32_t b) {
    const std::int64_t p = static_cast<std::int64_t>(a) * static_cast<std::int64_t>(b);
    return static_cast<std::int32_t>(p >> 16);
}

// 1272: cache scale/offset params; on change recompute each item's
// coordinates/width with Q16 multiplication and mark it updated.
bool in_1272_apply_scale(LayoutContext& ctx, const ScaleParams& params,
                         std::vector<LayoutItem>& items) {
    const ScaleParams& cur = ctx.active;
    const bool changed = cur.sx_q16 != params.sx_q16 || cur.sy_q16 != params.sy_q16 ||
                         cur.ox != params.ox || cur.oy != params.oy ||
                         cur.step != params.step;
    if (!changed) return false;
    ctx.active = params;
    ctx.flags |= 1u;
    for (LayoutItem& it : items) {
        it.x = in_1272_q16_mul(it.x, params.sx_q16) + params.ox;
        it.y = in_1272_q16_mul(it.y, params.sy_q16) + params.oy;
        it.w = in_1272_q16_mul(it.w, params.sx_q16);
        it.flags |= 1u;
    }
    return true;
}

// 1652: walk active children, place by cumulative primary size, track max
// cross size and total primary size, apply flag/direction adjust, mark done.
LayoutBox in_1652_layout_children(std::vector<LayoutChild>& children,
                                  bool vertical, bool adjust_flag) {
    std::int32_t pos = 0;
    std::int32_t max_cross = 0;
    std::int32_t total_primary = 0;
    for (LayoutChild& ch : children) {
        if (!ch.active) continue;
        if (vertical) {
            ch.x = 0;
            ch.y = pos;
            pos += ch.h;
            total_primary += ch.h;
            max_cross = std::max(max_cross, ch.w);
        } else {
            ch.x = pos;
            ch.y = 0;
            pos += ch.w;
            total_primary += ch.w;
            max_cross = std::max(max_cross, ch.h);
        }
        ch.processed = true;
    }
    LayoutBox box;
    if (vertical) {
        box.w = max_cross;
        box.h = total_primary;
    } else {
        box.w = total_primary;
        box.h = max_cross;
    }
    if (adjust_flag) {
        box.x = 0;
        box.y = 0;
    }
    box.processed = true;
    return box;
}

// 1659: solve node positions along one axis. Resolved anchors (>= 0) are kept,
// unresolved runs are linearly interpolated between neighbours (or 0..total),
// and for 6/12 nodes with equidistant requested the chain is corrected.
std::vector<std::int32_t> in_1659_solve_axis(const std::vector<std::int32_t>& sizes,
                                             const std::vector<std::int32_t>& anchors,
                                             std::int32_t total,
                                             bool equidistant) {
    const std::size_t n = sizes.size();
    std::vector<std::int32_t> out(n, 0);
    if (n == 0) return out;
    if (equidistant && (n == 6 || n == 12) && total > 0) {
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = static_cast<std::int32_t>(
                static_cast<std::int64_t>(total) * static_cast<std::int64_t>(i) /
                static_cast<std::int64_t>(n - 1));
        }
        return out;
    }
    auto resolved = [&anchors](std::size_t i) {
        return i < anchors.size() && anchors[i] >= 0;
    };
    std::vector<std::size_t> pts;
    for (std::size_t i = 0; i < n; ++i) {
        if (resolved(i)) {
            out[i] = anchors[i];
            pts.push_back(i);
        }
    }
    if (pts.empty()) {
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = (n > 1) ? static_cast<std::int32_t>(
                                   static_cast<std::int64_t>(total) *
                                   static_cast<std::int64_t>(i) /
                                   static_cast<std::int64_t>(n - 1))
                             : 0;
        }
        return out;
    }
    const std::size_t first = pts.front();
    for (std::size_t i = 0; i < first; ++i) {
        out[i] = static_cast<std::int32_t>(
            static_cast<std::int64_t>(anchors[first]) * static_cast<std::int64_t>(i) /
            static_cast<std::int64_t>(first));
    }
    for (std::size_t p = 0; p + 1 < pts.size(); ++p) {
        const std::size_t a = pts[p];
        const std::size_t b = pts[p + 1];
        const std::int64_t va = anchors[a];
        const std::int64_t vb = anchors[b];
        const std::int64_t span = static_cast<std::int64_t>(b - a);
        for (std::size_t k = a + 1; k < b; ++k) {
            out[k] = static_cast<std::int32_t>(
                va + (vb - va) * static_cast<std::int64_t>(k - a) / span);
        }
    }
    const std::size_t last = pts.back();
    if (last + 1 < n && total > anchors[last]) {
        const std::int64_t va = anchors[last];
        const std::int64_t span = static_cast<std::int64_t>(n - 1 - last);
        for (std::size_t k = last + 1; k < n; ++k) {
            out[k] = static_cast<std::int32_t>(
                va + (static_cast<std::int64_t>(total) - va) *
                         static_cast<std::int64_t>(k - last) / span);
        }
    }
    return out;
}

// 3645: download error callback message.
std::string in_3645_download_error(bool list_failed, const std::string& filename) {
    if (list_failed) return "Download list failed";
    return "Download file " + filename + " failed";
}

// 3686: Boost-style bytewise hash (hash_combine mix per byte).
std::uint32_t in_3686_boost_hash(const std::string& key) {
    std::uint32_t h = 0;
    for (char ch : key) {
        const std::uint32_t c = static_cast<unsigned char>(ch);
        h ^= c + 0x9e3779b9u + (h << 6) + (h >> 2);
    }
    return h;
}

// 3686: hit -> map (value & ~1) - 0xa0 in {0,2,4} to 0x10/0x11/0x12;
// miss -> "NumpadEnter" dispatches 0xd, otherwise -1.
int in_3686_key_dispatch(const std::string& key, std::int32_t value, bool found) {
    if (found) {
        const std::int32_t k = (value & ~1) - 0xa0;
        if (k == 0) return 0x10;
        if (k == 2) return 0x11;
        if (k == 4) return 0x12;
        return -1;
    }
    if (key == "NumpadEnter") return 0xd;
    return -1;
}

} // namespace artemis::input_w2
