#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace artemis::input_w2 {

// ---- 1115: resource cache existence probe --------------------------------
struct CacheProbe {
    std::string key;            // base + "_cache" (6 bytes appended)
    int slots[3];               // existence check / callback / error slots
    bool invoked;
};
CacheProbe in_1115_probe_cache_resource(const std::string& base_path);

// ---- 1272: Q16 fixed-point layout scale application ---------------------
struct ScaleParams {
    std::int32_t sx_q16 = 1 << 16;
    std::int32_t sy_q16 = 1 << 16;
    std::int32_t ox = 0;
    std::int32_t oy = 0;
    std::int32_t step = 0x18c;
};
struct LayoutContext {
    ScaleParams active;
    std::uint32_t flags = 0;
};
struct LayoutItem {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t w = 0;
    std::uint32_t flags = 0;    // stride 0x1c model
};
std::int32_t in_1272_q16_mul(std::int32_t a, std::int32_t b);
bool in_1272_apply_scale(LayoutContext& ctx, const ScaleParams& params,
                         std::vector<LayoutItem>& items);

// ---- 1652: child array layout by cumulative primary size ----------------
struct LayoutChild {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t w = 0;
    std::int32_t h = 0;
    bool active = true;
    bool processed = false;
};
struct LayoutBox {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t w = 0;
    std::int32_t h = 0;
    bool processed = false;
};
LayoutBox in_1652_layout_children(std::vector<LayoutChild>& children,
                                  bool vertical, bool adjust_flag);

// ---- 1659: axis solve / interpolation / equidistant chain ---------------
std::vector<std::int32_t> in_1659_solve_axis(const std::vector<std::int32_t>& sizes,
                                             const std::vector<std::int32_t>& anchors,
                                             std::int32_t total,
                                             bool equidistant);

// ---- 3645: download error callback message ------------------------------
std::string in_3645_download_error(bool list_failed, const std::string& filename);

// ---- 3686: Boost-style bytewise key hash + virtual dispatch -------------
std::uint32_t in_3686_boost_hash(const std::string& key);
int in_3686_key_dispatch(const std::string& key, std::int32_t value, bool found);

} // namespace artemis::input_w2
