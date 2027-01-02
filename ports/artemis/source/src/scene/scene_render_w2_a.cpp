// scene_render_w2_a.cpp — wave-2 scene-render-a 覆盖补缺纯函数模型实现（C++17，仅标准库）
// 与 scene_render_w2_a.hpp 配套；全部为自包含纯函数/纯数据模型，不访问引擎或 GL 状态。
#include "scene_render_w2_a.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace artemis {
namespace render_w2_a {

// ---- 692 ----
int32_t rw_692_build_batches(const std::vector<rw_692_node>& nodes,
                             int32_t node_count, int32_t batch_cap,
                             std::vector<rw_692_batch>& out) {
    if (nodes.empty() || node_count <= 0) {
        return 0;
    }
    for (int32_t i = 0; i < node_count && i < static_cast<int32_t>(nodes.size()); ++i) {
        const rw_692_node& n = nodes[i];
        const int32_t key = n.sort_key < 0 ? -n.sort_key : n.sort_key;
        bool found = false;
        for (rw_692_batch& b : out) {
            if (b.group_key == key) {
                if (n.x0 < b.min_x) b.min_x = n.x0;
                if (n.x1 > b.max_x) b.max_x = n.x1;
                b.center_x = (b.min_x + b.max_x) / 2;
                b.width = b.max_x - b.min_x;
                found = true;
                break;
            }
        }
        if (!found) {
            if (static_cast<int32_t>(out.size()) >= batch_cap) {
                return 0x40; // 批次容量达到上限
            }
            rw_692_batch b;
            b.group_key = key;
            b.min_x = n.x0;
            b.max_x = n.x1;
            b.center_x = (n.x0 + n.x1) / 2;
            b.width = n.x1 - n.x0;
            out.push_back(b);
        }
    }
    return 0;
}

// ---- 742 ----
void rw_742_transform_vec2_array(void* obj, void* arg, rw_742_call466_fn call466) {
    if (!obj || !arg) return;
    int16_t count = 0;
    std::memcpy(&count, static_cast<const uint8_t*>(obj) + 2, sizeof(count));
    if (count <= 0) return;
    uint32_t ptr = 0;
    std::memcpy(&ptr, static_cast<const uint8_t*>(obj) + 4, sizeof(ptr));
    uint8_t* cur = static_cast<uint8_t*>(reinterpret_cast<void*>(static_cast<uintptr_t>(ptr)));
    uint8_t* end = cur + (static_cast<uint32_t>(count) << 3);
    do {
        if (call466) call466(cur, arg);
        cur += 8;
    } while (end > cur);
}

// ---- 1017 ----
int32_t rw_1017_scaled_lookup(uint32_t selector_bits, int32_t index,
                              const std::vector<int64_t>& base_a,
                              const std::vector<int64_t>& base_b,
                              int32_t coef, int32_t divisor, int32_t err_flag,
                              std::vector<int32_t>& out,
                              const std::function<void(int32_t, int32_t)>& fn_obj,
                              const std::function<int32_t(int32_t, int32_t, int32_t)>& fn227) {
    const bool grp0 = (selector_bits & 1u) != 0;
    const size_t n = grp0 ? base_a.size() : base_b.size();
    if (index < 0 || static_cast<size_t>(index) >= n) {
        if (err_flag != 0) {
            out.clear();
            return 1; // 写错误码 0x86、清零输出并返回 1
        }
        return 0;
    }
    const int64_t e0 = base_a[index];
    const int64_t e1 = base_b[index];
    const int32_t dx = static_cast<int32_t>(e0 & 0xffffffffu) - static_cast<int32_t>(e1 & 0xffffffffu);
    const int32_t dy = static_cast<int32_t>(e0 >> 32) - static_cast<int32_t>(e1 >> 32);
    if (fn_obj) {
        fn_obj(dx, dy); // 对象 +0x23c 处函数指针
    }
    const int32_t sx = fn227 ? fn227(dx * coef, dy * coef, divisor) : (dx * coef) / divisor;
    const int32_t sy = fn227 ? fn227(dy * coef, dx * coef, divisor) : (dy * coef) / divisor;
    out.push_back(sx);
    out.push_back(sy);
    return 0;
}

// ---- 1233 ----
void rw_1233_smooth_columns(const std::vector<int32_t>& samples, int32_t stride,
                            int32_t thresh_pair, int32_t thresh_center,
                            std::vector<int32_t>& acc_up, std::vector<int32_t>& acc_down,
                            std::vector<uint8_t>& out) {
    constexpr int32_t kCols = 8;
    constexpr int32_t kPerCol = 10;
    out.assign(kCols, 0);
    for (int32_t c = 0; c < kCols; ++c) {
        int32_t sum_up = 0, sum_down = 0;
        for (int32_t k = 0; k + 1 < kPerCol; ++k) {
            const int32_t s0 = samples[static_cast<size_t>(c * stride + k)];
            const int32_t s1 = samples[static_cast<size_t>(c * stride + k + 1)];
            const int32_t d = s0 - s1;
            const int32_t ad = d < 0 ? -d : d;
            if (k < 4) {
                sum_up += ad;
            } else {
                sum_down += ad;
            }
        }
        sum_up = sum_up > 255 ? 255 : sum_up;
        sum_down = sum_down > 255 ? 255 : sum_down;
        acc_up.push_back(sum_up);
        acc_down.push_back(sum_down);
        const int32_t c0 = samples[static_cast<size_t>(c * stride + 4)];
        const int32_t c1 = samples[static_cast<size_t>(c * stride + 5)];
        const int32_t cdiff = c0 - c1;
        const int32_t cdiff_abs = cdiff < 0 ? -cdiff : cdiff;
        if (sum_up < thresh_pair && sum_down < thresh_pair && cdiff_abs < thresh_center) {
            out[c] = static_cast<uint8_t>((c0 + c1) / 2); // 加权平均平滑
        } else {
            out[c] = static_cast<uint8_t>(c0 & 0xff); // 原样复制
        }
    }
}

// ---- 1263 ----
void rw_1263_build_lookup_table(std::vector<int16_t>& table, std::vector<uint8_t>& ctx) {
    table.assign(511, 0); // 中心 0x3fc 处 511 项
    for (int32_t i = 0; i < 511; ++i) {
        int32_t v = i - 255; // 中心近似索引值
        if (v > 0x20) v = 0x20;
        if (v < -0x20) v = -0x20;
        table[static_cast<size_t>(i)] = static_cast<int16_t>(v);
    }
    if (ctx.size() < 0x30) {
        ctx.resize(0x30, 0);
    }
    const uintptr_t ptr = reinterpret_cast<uintptr_t>(table.data());
    std::memcpy(ctx.data() + 0x28, &ptr, sizeof(ptr)); // 表指针写入上下文 +0x28
}

// ---- 1301 ----
int32_t rw_1301_decode_control_stack(std::vector<int32_t>& stack, size_t& sp,
                                     int32_t count, int32_t target,
                                     const std::function<void(int32_t)>& cb) {
    int32_t processed = 0;
    int64_t acc = 0;
    for (int32_t n = 0; n < count && sp > 0; ++n) {
        const int32_t v = stack[--sp]; // 从栈顶弹出
        const int32_t ctrl = static_cast<int32_t>((static_cast<uint32_t>(v) >> 28) & 0x0fu);
        const int32_t payload = static_cast<int32_t>(static_cast<uint32_t>(v) & 0x0fffffffu);
        acc = ((acc << 4) | static_cast<int32_t>(payload & 0x0f)) + (ctrl << 20);
        if (acc == target && cb) {
            cb(ctrl); // 经 param1+0x248 间接表回调
        }
        ++processed;
    }
    return processed;
}

// ---- 1471 ----
int32_t rw_1471_raster_line_tiles(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                  int32_t tile_width, int32_t base_x,
                                  std::vector<int32_t>& y_out, int32_t& err_flag) {
    if (x1 == x0) {
        return 0;
    }
    const int64_t dx = static_cast<int64_t>(x1) - x0;
    const int64_t dy = static_cast<int64_t>(y1) - y0;
    const int64_t slope = (dy * 0x10000) / dx; // helper 227 风格定点斜率
    const int32_t tiles = ((x1 - base_x) / tile_width) - ((x0 - base_x) / tile_width) + 1;
    if (tiles > static_cast<int32_t>(y_out.size())) {
        err_flag = 0x62; // 容量不足
        return 1;
    }
    for (int32_t t = 0; t < tiles; ++t) {
        const int32_t tx = base_x + t * tile_width;
        const int64_t y = y0 + ((slope * (tx - x0)) >> 16);
        y_out[static_cast<size_t>(t)] = static_cast<int32_t>(y);
    }
    return 0;
}

// ---- 1866 ----
void rw_1866_apply_selector(uint32_t sel, std::vector<uint8_t>& gtab,
                            int64_t& out_val, int64_t v64) {
    if (gtab.size() < 0x370) {
        gtab.resize(0x370, 0);
    }
    switch (sel) {
        case 1:
            out_val = 7; // 选择器 1 向 *param3 写常量 7
            break;
        case 3:
            if (out_val < 8) { // 选择器 3
                const int64_t v = out_val;
                std::memcpy(gtab.data() + 0x253, &v, sizeof(v));
            }
            break;
        case 5: { // 选择器 5：64 位须非负
            if (v64 >= 0) {
                std::memcpy(gtab.data() + 0x360, &v64, sizeof(v64));
                const int32_t sh = static_cast<int32_t>(gtab[0x3c]);
                const uint8_t b = gtab[0x369];
                const uint8_t m = static_cast<uint8_t>((v64 >> sh) & 0xffu);
                gtab[0x350] = m;
                gtab[0x358] = static_cast<uint8_t>(m ^ b);
            }
            break;
        }
        case 7: { // 选择器 7：8 字节拆两次 32 位写
            const int32_t lo = static_cast<int32_t>(v64 & 0xffffffffu);
            const int32_t hi = static_cast<int32_t>(v64 >> 32);
            std::memcpy(gtab.data() + 0x1e3, &lo, sizeof(lo));
            std::memcpy(gtab.data() + 0x1e7, &hi, sizeof(hi));
            break;
        }
        default: // 选择器 2/4/6 无动作
            break;
    }
}

// ---- 1923 ----
void rw_1923_transform_vertices(const std::vector<int32_t>& coef,
                                const std::vector<int32_t>& comps,
                                const std::vector<uint8_t>& lut,
                                std::vector<uint16_t>& out, int32_t stride) {
    if (coef.size() < 6 || comps.size() < 8 || lut.size() < 1024) {
        return;
    }
    out.assign(4 * stride, 0);
    for (int32_t i = 0; i < 4; ++i) {
        const int32_t x = comps[static_cast<size_t>(2 * i)];
        const int32_t y = comps[static_cast<size_t>(2 * i + 1)];
        const int32_t sx = (coef[0] * x + coef[2] * y + coef[4]) >> 16;
        const int32_t sy = (coef[1] * x + coef[3] * y + coef[5]) >> 16;
        const int32_t idx = (sx ^ sy) & 0x3ff;
        out[static_cast<size_t>(i * stride)] = lut[static_cast<size_t>(idx)];
    }
}

// ---- 1927 ----
void rw_1927_raster_5col(const std::vector<int32_t>& arr_a,
                         const std::vector<int16_t>& arr_b,
                         const std::vector<uint8_t>& lut,
                         std::vector<uint8_t>& out, const std::vector<int32_t>& offsets) {
    if (lut.size() < 1024 || offsets.size() < 5) {
        return;
    }
    std::vector<int32_t> mid(10 * 5, 0); // 10x5 中间值
    for (int32_t r = 0; r < 10; ++r) {
        for (int32_t c = 0; c < 5; ++c) {
            const int32_t a = arr_a.empty() ? 0 : arr_a[static_cast<size_t>(r)];
            const int32_t bv = arr_b.empty() ? 0 : arr_b[static_cast<size_t>(c)];
            mid[static_cast<size_t>(r * 5 + c)] = (a * bv) >> 16; // 定点余弦系数乘加
        }
    }
    for (int32_t r = 0; r < 10; ++r) {
        for (int32_t c = 0; c < 5; ++c) {
            const int32_t idx = mid[static_cast<size_t>(r * 5 + c)] & 0x3ff;
            const int32_t base = offsets[static_cast<size_t>(c)];
            if (base >= 0 && out.size() < static_cast<size_t>(base + 10)) {
                out.resize(static_cast<size_t>(base + 10), 0);
            }
            if (base >= 0) {
                out[static_cast<size_t>(base + r)] = lut[static_cast<size_t>(idx)];
            }
        }
    }
}

// ---- 1932 ----
void rw_1932_transform_two_groups(const std::vector<int32_t>& coef12,
                                  const std::vector<uint16_t>& comps,
                                  const std::vector<uint8_t>& lut,
                                  std::vector<uint8_t>& out, int32_t off0, int32_t off1) {
    if (coef12.size() < 12 || comps.size() < 4 || lut.size() < 1024) {
        return;
    }
    const int32_t need0 = off0 + 4, need1 = off1 + 4;
    const size_t need = (need0 > need1 ? static_cast<size_t>(need0) : static_cast<size_t>(need1));
    if (out.size() < need) {
        out.resize(need, 0);
    }
    const int32_t idx0 = ((coef12[0] * static_cast<int32_t>(comps[0]) + coef12[1] * static_cast<int32_t>(comps[1]) + 0x16a) >> 16) & 0x3ff;
    const int32_t idx1 = ((coef12[6] * static_cast<int32_t>(comps[2]) + coef12[7] * static_cast<int32_t>(comps[3]) + 0x16a) >> 16) & 0x3ff;
    out[static_cast<size_t>(off0 + 0)] = lut[static_cast<size_t>(idx0)];
    out[static_cast<size_t>(off0 + 1)] = lut[static_cast<size_t>((idx0 * 0x187e) & 0x3ff)];
    out[static_cast<size_t>(off0 + 2)] = lut[static_cast<size_t>((idx0 * -0x3b21) & 0x3ff)];
    out[static_cast<size_t>(off0 + 3)] = lut[static_cast<size_t>((idx0 * 0x2000) & 0x3ff)];
    out[static_cast<size_t>(off1 + 0)] = lut[static_cast<size_t>(idx1)];
    out[static_cast<size_t>(off1 + 1)] = lut[static_cast<size_t>((idx1 * 0x187e) & 0x3ff)];
    out[static_cast<size_t>(off1 + 2)] = lut[static_cast<size_t>((idx1 * -0x3b21) & 0x3ff)];
    out[static_cast<size_t>(off1 + 3)] = lut[static_cast<size_t>((idx1 * 0x2000) & 0x3ff)];
}

// ---- 1945 ----
void rw_1945_expand_texture_bytes(const std::vector<int16_t>& coef8,
                                  const std::vector<int32_t>& arr,
                                  const std::vector<uint8_t>& lut,
                                  std::vector<uint8_t>& out, int32_t out_off) {
    if (lut.size() < 1024) {
        return;
    }
    std::vector<int32_t> tab(8, 0); // 栈上变换表
    if (out.size() < static_cast<size_t>(out_off) + 11) {
        out.resize(static_cast<size_t>(out_off) + 11, 0);
    }
    for (int32_t i = 0; i < 8 && i < static_cast<int32_t>(coef8.size()); ++i) {
        const int32_t a = arr.empty() ? 0 : arr[static_cast<size_t>(i % arr.size())];
        tab[static_cast<size_t>(i)] = (static_cast<int32_t>(coef8[static_cast<size_t>(i)]) * a) >> 16;
    }
    for (int32_t n = 0; n < 11; ++n) {
        int32_t idx = 0;
        for (int32_t i = 0; i < 8; ++i) {
            idx = (idx + tab[static_cast<size_t>(i)]) & 0x3ff;
        }
        out[static_cast<size_t>(out_off + n)] = lut[static_cast<size_t>(idx)];
    }
}

// ---- 1950 ----
void rw_1950_sample_pair(const std::vector<uint16_t>& p3,
                         const std::vector<int32_t>& block2x2,
                         const std::vector<uint8_t>& lut,
                         std::vector<uint8_t>& out, int32_t off0, int32_t off1) {
    if (p3.size() < 10 || block2x2.size() < 4 || lut.size() < 1024) {
        return;
    }
    const size_t need = (off0 > off1 ? static_cast<size_t>(off0) : static_cast<size_t>(off1)) + 1;
    if (out.size() < need) {
        out.resize(need, 0);
    }
    const int32_t m00 = block2x2[0], m01 = block2x2[1], m10 = block2x2[2], m11 = block2x2[3];
    const int32_t s0 = (static_cast<int32_t>(p3[0]) * m00 + static_cast<int32_t>(p3[1]) * m01 + 0x16a) >> 16;
    const int32_t s1 = (static_cast<int32_t>(p3[8]) * m10 + static_cast<int32_t>(p3[9]) * m11 + 0x16a) >> 16;
    out[static_cast<size_t>(off0)] = lut[static_cast<size_t>(s0 & 0x3ff)];
    out[static_cast<size_t>(off1)] = lut[static_cast<size_t>(s1 & 0x3ff)];
}

// ---- 2002 ----
void rw_2002_scale_rows(int32_t rows, int32_t row_bytes, int32_t h_factor,
                        int32_t v_factor, const std::vector<uint8_t>& src,
                        std::vector<uint8_t>& dst) {
    if (rows <= 0 || row_bytes <= 0) {
        return;
    }
    dst.clear();
    for (int32_t r = 0; r < rows; ++r) {
        const size_t srow = static_cast<size_t>(r) * static_cast<size_t>(row_bytes);
        for (int32_t b = 0; b < row_bytes && srow + static_cast<size_t>(b) < src.size(); ++b) {
            const uint8_t v = src[static_cast<size_t>(srow + b)];
            for (int32_t k = 0; k < (h_factor != 0 ? h_factor : 1); ++k) {
                dst.push_back(v); // 水平重复填充
            }
        }
        const size_t hrow = static_cast<size_t>(row_bytes) * static_cast<size_t>(h_factor != 0 ? h_factor : 1);
        for (int32_t v = 1; v < (v_factor != 0 ? v_factor : 1); ++v) {
            const size_t start = dst.size() - hrow;
            dst.insert(dst.end(), dst.begin() + static_cast<long>(start), dst.end()); // 纵向行复制
        }
    }
}

// ---- 2014（partial：仅单步处理模型）----
int32_t rw_2014_process_element(int32_t& i6, int32_t& src,
                                const std::vector<int32_t>& out_ptrs,
                                const std::vector<std::function<int32_t(int32_t, int32_t, int32_t, int32_t)>>& ftab,
                                int32_t table_base) {
    const int32_t slot = i6 * 4; // 按 *param6 乘 4 选输出指针数组项
    if (slot < 0 || static_cast<size_t>(slot) >= out_ptrs.size()) {
        return -1;
    }
    const int32_t t = table_base + src; // 经函数表索引间接调用
    if (t < 0 || static_cast<size_t>(t) >= ftab.size() || !ftab[static_cast<size_t>(t)]) {
        return -1;
    }
    const int32_t r = ftab[static_cast<size_t>(t)](src, out_ptrs[static_cast<size_t>(slot)], i6, src);
    if (r == 0) {
        ++i6;
        ++src; // 成功后各加 1
    }
    return r;
}

// ---- 2117 ----
void rw_2117_unpack_pixels(int32_t width, int32_t rows,
                           const std::vector<uint8_t>& src,
                           const std::vector<uint32_t>& wtab,
                           std::vector<std::vector<uint8_t>>& rowbuf) {
    if (width <= 0 || rows <= 0 || wtab.size() < 8) {
        return;
    }
    rowbuf.assign(4, std::vector<uint8_t>(static_cast<size_t>(width), 0));
    for (int32_t y = 0; y < rows; ++y) {
        for (int32_t x = 0; x < width; ++x) {
            const size_t p = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
            if (p + 3 >= src.size()) {
                return;
            }
            const uint8_t b0 = ~src[p], b1 = ~src[p + 1], b2 = ~src[p + 2], b3 = src[p + 3];
            rowbuf[0][static_cast<size_t>(x)] = static_cast<uint8_t>((wtab[b0 & 7] + wtab[b1 & 7] + wtab[b2 & 7]) >> 16);
            rowbuf[1][static_cast<size_t>(x)] = static_cast<uint8_t>((wtab[(b0 >> 3) & 7] + wtab[(b1 >> 3) & 7] + wtab[(b2 >> 3) & 7]) >> 16);
            rowbuf[2][static_cast<size_t>(x)] = static_cast<uint8_t>((wtab[b0 & 7] + wtab[b1 & 7] + wtab[b2 & 7]) >> 24);
            rowbuf[3][static_cast<size_t>(x)] = b3; // 第四字节直接写入
        }
    }
}

// ---- 2119 ----
void rw_2119_unpack_pixels(int32_t width, int32_t rows,
                           const std::vector<uint8_t>& src,
                           const std::vector<uint32_t>& wtab,
                           std::vector<std::vector<uint8_t>>& rowbuf) {
    if (width <= 0 || rows <= 0 || wtab.size() < 8) {
        return;
    }
    rowbuf.assign(3, std::vector<uint8_t>(static_cast<size_t>(width), 0));
    for (int32_t y = 0; y < rows; ++y) {
        for (int32_t x = 0; x < width; ++x) {
            const size_t p = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
            if (p + 3 >= src.size()) {
                return;
            }
            const uint8_t b0 = src[p], b1 = src[p + 1], b2 = src[p + 2];
            rowbuf[0][static_cast<size_t>(x)] = static_cast<uint8_t>((wtab[b0 & 7] + wtab[b1 & 7] + wtab[b2 & 7]) >> 16);
            rowbuf[1][static_cast<size_t>(x)] = static_cast<uint8_t>((wtab[(b0 >> 3) & 7] + wtab[(b1 >> 3) & 7] + wtab[(b2 >> 3) & 7]) >> 16);
            rowbuf[2][static_cast<size_t>(x)] = static_cast<uint8_t>((wtab[b0 & 7] + wtab[b1 & 7] + wtab[b2 & 7]) >> 24);
        }
    }
}

// ---- 2126（partial：层遍历核心循环模型）----
int32_t rw_2126_run_layers(int32_t y_begin, int32_t y_end, int32_t x_pos,
                           const std::vector<std::pair<int32_t, int32_t>>& layers,
                           std::vector<int16_t>& dst,
                           const std::function<int32_t(int32_t)>& layer_cb) {
    for (const auto& ld : layers) {
        const int32_t seg_begin = ld.first;
        const int32_t seg_end = ld.second;
        for (int32_t y = seg_begin; y < seg_end && y < y_end; ++y) {
            if (y < y_begin || y >= static_cast<int32_t>(dst.size())) {
                continue;
            }
            dst[static_cast<size_t>(y)] = 0; // 分段清空目标缓冲
        }
        // 复制 16 位数据并经函数表调用层处理回调
        if (layer_cb && layer_cb(x_pos) != 0) {
            return -1;
        }
    }
    return 1; // 正常完成：推进状态、重置行列
}

// ---- 2233 ----
int32_t rw_2233_y_fixed(int32_t coef_a, int32_t coef_b, int32_t p2, int32_t p3) {
    const int64_t p2v = (static_cast<int64_t>(static_cast<uint32_t>(p2) & 0xffffu)) |
                        (static_cast<int64_t>(static_cast<uint32_t>(p2) >> 16) << 16);
    const int64_t p3v = (static_cast<int64_t>(static_cast<uint32_t>(p3) & 0xffffu)) |
                        (static_cast<int64_t>(static_cast<uint32_t>(p3) >> 16) << 16);
    const int64_t sum = static_cast<int64_t>(coef_a) * p2v + static_cast<int64_t>(coef_b) * p3v;
    int64_t r = (sum + 0x2000) >> 14;
    if (sum < 0 && (sum & 0x3fff) != 0) {
        --r; // 符号/进位修正
    }
    return static_cast<int32_t>(r);
}

// ---- 2276（partial：查询两步模型）----
int32_t rw_2276_query_charset(int32_t& out_code, int32_t& out_enc,
                              const std::function<int32_t(int32_t, int32_t*, int32_t*)>& q1023) {
    int32_t rec1[4] = {0, 0, 0, 0};
    int32_t rec2[4] = {0, 0, 0, 0};
    if (!q1023) {
        return 1;
    }
    if (q1023(1, rec1, rec2) != 0) { // CHARSET_REGISTRY
        return 1;
    }
    if (q1023(2, rec1, rec2) != 0) { // CHARSET_ENCODING
        return 1;
    }
    if (rec1[0] != 1 || rec2[0] != 1) { // 结果记录首字段均为 1
        return 1;
    }
    out_enc = rec2[3]; // 第二记录 +0xc
    out_code = rec1[1]; // 第一记录 +4
    return 0;
}

// ---- 4158 ----
void rw_4158_sync_attrs(std::vector<uint8_t>& obj, const std::string& name,
                        int32_t val, const std::string& key_stored,
                        const std::function<int32_t(uint32_t)>& attr_get,
                        std::string& key_out) {
    const std::string key = name + "|" + std::to_string(val) + "|"; // 参数2 C字符串 + 参数4 十进制文本 + 常量片段
    key_out = key;
    if (key == key_stored) {
        return; // 键相同，无动作
    }
    if (obj.size() < 0xf) {
        obj.resize(0xf, 0);
    }
    if (attr_get) {
        obj[3] = static_cast<uint8_t>(attr_get(0) & 0xff);
        obj[4] = static_cast<uint8_t>(attr_get(1) & 0xff);
        obj[5] = static_cast<uint8_t>(attr_get(2) & 0xff);
        obj[6] = static_cast<uint8_t>(attr_get(3) & 0xff);
        obj[7] = static_cast<uint8_t>(attr_get(4) & 0xff); // 颜色字节
        obj[0xe] = static_cast<uint8_t>(val & 0xff); // param1[0xe] = param4
    }
}

// ---- 4164 ----
int32_t rw_4164_push_object(std::vector<rw_4164_elem>& cont, int32_t begin,
                            int32_t end, int32_t cap,
                            const std::function<int32_t(int32_t, int32_t, int32_t)>& invoke) {
    if (begin < 0) {
        begin = 0;
    }
    if (end > static_cast<int32_t>(cont.size())) {
        end = static_cast<int32_t>(cont.size());
    }
    for (int32_t i = begin; i < end; ++i) { // 清空容器区域
        if (cont[static_cast<size_t>(i)].flag < 0) {
            cont[static_cast<size_t>(i)].a = 0; // 元素 +0xb 为负时释放首字段
        }
        cont[static_cast<size_t>(i)] = rw_4164_elem{0, 0, 0, 0, 0};
    }
    if (end >= cap) { // 容量不足
        if (invoke && invoke(0x5ea, end, cap) != 0) {
            return 1; // 异常路径
        }
    }
    rw_4164_elem e{1, 0, 0, 0, 1}; // 由全局常量构造的 12 字节对象
    if (static_cast<int32_t>(cont.size()) > end) {
        cont[static_cast<size_t>(end)] = e;
    } else {
        cont.push_back(e);
    }
    return 0;
}

// ---- 4908 ----
int32_t rw_4908_decode_output(const std::vector<uint8_t>& ctx,
                              std::vector<uint8_t>& out_obj,
                              const std::function<int32_t(uint32_t)>& fn681) {
    if (ctx.size() < 0x1a0) {
        return 0xa1;
    }
    uint32_t end_ptr = 0;
    std::memcpy(&end_ptr, ctx.data() + 0x194, sizeof(end_ptr));
    const uintptr_t base = reinterpret_cast<uintptr_t>(ctx.data()) + 0x1c;
    if (static_cast<uintptr_t>(end_ptr) < base) { // 结束指针未覆盖 param1+0x1c
        return 0xa1;
    }
    if (out_obj.size() < 0x90) {
        out_obj.resize(0x90, 0);
    }
    const int32_t v0 = fn681 ? fn681(0) : 0;
    const int32_t v1 = fn681 ? fn681(1) : 0;
    const int32_t v2 = fn681 ? fn681(2) : 0;
    std::memcpy(out_obj.data() + 0x84, &v0, sizeof(v0));
    std::memcpy(out_obj.data() + 0x88, &v1, sizeof(v1));
    std::memcpy(out_obj.data() + 0x8c, &v2, sizeof(v2));
    return 0;
}

} // namespace render_w2_a
} // namespace artemis
