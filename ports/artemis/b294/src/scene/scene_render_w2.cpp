// Wave-2 scene-render coverage helpers.  These implement pure/isolated pieces
// of the original scene renderer contract (fixed point, vertex/texcoord math,
// LUT/row conversion, batch ordering and small render-state bookkeeping).
// They stay in a dedicated translation unit so the existing scene pipeline and
// ABI remain unchanged until wiring is reviewed.
#include "scene_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace artemis::scene::coverage_w2 {

struct IPoint2 { std::int32_t x = 0, y = 0; };
struct IPoint3 { std::int32_t x = 0, y = 0, z = 0; };

static std::int32_t roundQ16(std::int32_t value) {
    // Matches the sign-aware Q16 rounding sequence in the original WAT.
    if (value >= 0) return ((value + 32768) & ~65535) >> 16;
    return -((32768 - value) & ~65535) / 65536;
}

static std::uint8_t clampByte(int value) {
    return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

// 500: append one vertex position pair and a type byte into the indexed pool.
struct VertexPoolView {
    std::int16_t count = 0;
    std::uint8_t pad[2]{};
    IPoint2* points = nullptr;
    std::uint8_t* types = nullptr;
};
void append_vertex_with_type(VertexPoolView& pool, std::int32_t xQ16, std::int32_t yQ16, std::int32_t type) {
    if (pool.count >= 0 && pool.points && pool.types) {
        pool.points[pool.count] = {roundQ16(xQ16), roundQ16(yQ16)};
        pool.types[pool.count] = type ? 1 : 2;
    }
    ++pool.count;
}

// 3925: precision flag stored as 1 for a non-zero request and 2 for zero.
void set_render_precision_flag(std::uint8_t* object, std::int32_t request) {
    const std::int32_t value = request ? 1 : 2;
    std::memcpy(object + 8504, &value, sizeof(value));
}

// 3932: write the pair of floats at +0xc and +0x10.
void set_float_fields_c_10(std::uint8_t* object, float fieldC, float field10) {
    std::memcpy(object + 12, &fieldC, sizeof(fieldC));
    std::memcpy(object + 16, &field10, sizeof(field10));
}

// 2018: reset auxiliary render state and copy the current source selector.
void reset_aux_render_state_fields(std::uint8_t* object) {
    std::int32_t* aux = nullptr;
    std::memcpy(&aux, object + 476, sizeof(aux));
    if (!aux) return;
    aux[9] = 0; // +0x24 = +36
    std::int32_t selector = 0;
    std::memcpy(&selector, object + 116, sizeof(selector));
    aux[11] = selector; // +0x2c = +44
}

// 3941: clear the two render-effect buffers at +0x2014/+0x14.
void clear_render_effect_buffers(std::uint8_t* object) {
    std::memset(object + 8212, 0, 256);
    std::memset(object + 20, 0, 2048);
}

static std::int32_t entryStateAt(const std::uint8_t* object, std::uint32_t id) {
    std::int32_t value = 0;
    std::memcpy(&value, object + 20 + static_cast<std::size_t>(id) * 4, sizeof(value));
    return value;
}
bool entry_state_eq_4(const std::uint8_t* object, std::uint32_t id) {
    return id <= 255 && entryStateAt(object, id) == 4;
}
bool entry_state_eq_1(const std::uint8_t* object, std::uint32_t id) {
    return id <= 255 && entryStateAt(object, id) == 1;
}
bool entry_state_in_1_to_3(const std::uint8_t* object, std::uint32_t id) {
    if (id > 255) return false;
    const auto v = entryStateAt(object, id);
    return v >= 1 && v <= 3;
}
bool entry_state_is_1_or_3(const std::uint8_t* object, std::uint32_t id) {
    if (id > 255) return false;
    const auto v = entryStateAt(object, id);
    return (v & ~2) == 1;
}

// 3933/3934: accessors for the two 12-byte fields at +0x2114/+0x2120.
void* get_pointer_field_288(std::uint8_t* object) { return object + 8468; }
void* get_pointer_field_294(std::uint8_t* object) { return object + 8480; }

// 4120: 4 bytes per pixel when the format field (+0x10) is non-zero, else 1.
int surface_bytes_per_pixel(const std::uint8_t* surface) {
    std::int32_t format = 0;
    std::memcpy(&format, surface + 16, sizeof(format));
    return format ? 4 : 1;
}

// 4128: address of one surface row for packed/byte/word formats.
std::uint8_t* surface_row_address(std::uint8_t* surface, std::int32_t row) {
    std::uint8_t* base = nullptr;
    std::memcpy(&base, surface + 4, sizeof(base));
    if (!base) return nullptr;
    std::int32_t stride = 0, format = 0;
    std::memcpy(&stride, surface + 8, sizeof(stride));
    std::memcpy(&format, surface + 16, sizeof(format));
    if (format == 0) return base + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride) * 4;
    if (format == 1 || format == 2) return base + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride);
    return nullptr;
}

// 1261: reset texture-like object fields after releasing its backing store.
void reset_texture_like_object_fields(std::uint8_t* object) {
    if (!object) return;
    std::uint32_t backing = 0;
    std::memcpy(&backing, object, sizeof(backing));
    if (!backing) return;
    std::memset(object + 344, 0, 8);
    const std::int32_t minusOne = -1;
    std::memcpy(object + 340, &minusOne, 4);
    std::memset(object + 332, 0, 4);
    std::memset(object + 324, 0, 8);
    std::memset(object + 36, 0, 4);
    std::memset(object + 28, 0, 8);
    std::memset(object + 8, 0, 8);
    std::memset(object + 352, 0, 8);
}

// 2932: quadratic Bezier t=0.5 subdivision.  The original stores five points:
// p0, p01, p012, p12, p2 in ten i32 slots.
void subdivide_quadratic_bezier_half(IPoint2 points[5]) {
    const IPoint2 p0 = points[0], p1 = points[1], p2 = points[2];
    points[4] = p2;
    points[1] = {(p1.x + p0.x) / 2, (p1.y + p0.y) / 2};
    points[3] = {(p2.x + p1.x) / 2, (p2.y + p1.y) / 2};
    points[2] = {(points[1].x + points[3].x) / 2, (points[1].y + points[3].y) / 2};
}

// 2914: cubic Bezier t=0.5 subdivision into the original seven-point table.
void subdivide_cubic_bezier_half(IPoint2 p[7]) {
    const IPoint2 p0 = p[0], p1 = p[1], p2 = p[2], p3 = p[3];
    const auto mid = [](std::int32_t a, std::int32_t b) { return (a + b + 1) >> 1; };
    p[6] = p3;
    p[1] = {mid(p0.x, p1.x), mid(p0.y, p1.y)};
    p[5] = {mid(p2.x, p3.x), mid(p2.y, p3.y)};
    const std::int32_t x12 = mid(p1.x, p2.x);
    const std::int32_t y12 = mid(p1.y, p2.y);
    p[2] = {mid(p[1].x, x12), mid(p[1].y, y12)};
    p[4] = {mid(x12, p[5].x), mid(y12, p[5].y)};
    p[3] = {mid(p[2].x, p[4].x), mid(p[2].y, p[4].y)};
}

// 979: copy/flip a 3-block, 12-word vertex record.
struct VertexBlock { std::int32_t w[12]{}; };
VertexBlock copy_and_flip_vertex_block(const VertexBlock& source) {
    VertexBlock out;
    out.w[0] = source.w[0];
    out.w[1] = source.w[1];
    const std::int32_t t2 = -source.w[2];
    out.w[2] = t2;
    out.w[3] = source.w[3] + t2 * (1 - source.w[1]);
    out.w[4] = source.w[4];
    out.w[5] = source.w[5];
    const std::int32_t t6 = -source.w[6];
    out.w[6] = t6;
    out.w[7] = source.w[7] + t6 * (1 - source.w[5]);
    out.w[8] = source.w[8];
    out.w[9] = source.w[9];
    const std::int32_t t10 = -source.w[10];
    out.w[10] = t10;
    out.w[11] = source.w[11] + t10 * (1 - source.w[9]);
    return out;
}

// 2275: apply record fixed-point metrics (64ths) to the parser offsets.
void apply_record_fixed_point_metrics(std::uint8_t* parser, const std::int32_t* metrics,
                                      std::int32_t* out24, std::int32_t* out28, std::int32_t* out36) {
    (void)parser;
    if (!metrics) return;
    if (out24) *out24 = metrics[10] << 6;
    if (out28) *out28 = -(metrics[11] << 6);
    if (out36) *out36 = static_cast<std::int32_t>(metrics[2] & 0xffff) << 6;
}

// 1890: copy a shader source string only when the index is valid.
bool copy_shader_source_by_index(const std::vector<std::string>& sources, std::size_t index,
                                 std::string& out) {
    if (index >= sources.size()) return false;
    out = sources[index];
    return true;
}

// 1885: lookup a cached uniform location; returns -1 when absent.
int cached_shader_uniform_lookup_async(const std::unordered_map<std::string, int>& cache,
                                       const std::string& name) {
    const auto it = cache.find(name);
    if (it == cache.end()) return -1;
    return it->second;
}

// 1895: get-or-create the 32-byte render-state cache slot.
using RenderStateCache32 = std::array<std::uint8_t, 32>;
RenderStateCache32& get_or_create_render_state_cache_32(
    std::unordered_map<std::uint64_t, RenderStateCache32>& cache, std::uint64_t key) {
    auto [it, inserted] = cache.try_emplace(key);
    if (inserted) it->second.fill(0);
    return it->second;
}

// 1721: inverse of a 2x3 affine transform (column-major-like row arrays).
bool compute_affine_inverse(const float m[6], float inv[6]) {
    const float a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5];
    const float det = a * e - b * d;
    if (std::fabs(det) < 1.0e-6f) return false;
    const float id = 1.0f / det;
    inv[0] = e * id;
    inv[1] = -b * id;
    inv[2] = (b * f - e * c) * id;
    inv[3] = -d * id;
    inv[4] = a * id;
    inv[5] = (d * c - a * f) * id;
    return true;
}

// 1899: map RGB rows to the nearest palette index.
std::uint8_t nearest_palette_index(const std::array<std::array<std::uint8_t, 3>, 256>& palette,
                                   int paletteCount, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    int best = 0;
    long bestDist = std::numeric_limits<long>::max();
    const int count = std::clamp(paletteCount, 1, 256);
    for (int i = 0; i < count; ++i) {
        const long dr = int(r) - palette[static_cast<std::size_t>(i)][0];
        const long dg = int(g) - palette[static_cast<std::size_t>(i)][1];
        const long db = int(b) - palette[static_cast<std::size_t>(i)][2];
        const long dist = dr * dr + dg * dg + db * db;
        if (dist < bestDist) { bestDist = dist; best = i; }
    }
    return static_cast<std::uint8_t>(best);
}
void rgb_to_palette_index_rows(const std::uint8_t* rgb, int pixelCount,
                               const std::array<std::array<std::uint8_t, 3>, 256>& palette,
                               int paletteCount, std::uint8_t* indices) {
    for (int i = 0; i < pixelCount; ++i) {
        indices[i] = nearest_palette_index(palette, paletteCount,
            rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
    }
}

// 1898: 3-channel RGB error diffusion into a palette.
void rgb_to_palette_dither_rows(const std::uint8_t* rgb, int width, int height,
                                const std::array<std::array<std::uint8_t, 3>, 256>& palette,
                                int paletteCount, std::uint8_t* indices) {
    if (width <= 0 || height <= 0) return;
    std::vector<int> err(static_cast<std::size_t>(width + 2) * 3, 0), next(err.size(), 0);
    for (int y = 0; y < height; ++y) {
        std::fill(next.begin(), next.end(), 0);
        for (int x = 0; x < width; ++x) {
            int c[3];
            for (int k = 0; k < 3; ++k) {
                c[k] = std::clamp(int(rgb[(static_cast<std::size_t>(y) * width + x) * 3 + k]) +
                                  err[static_cast<std::size_t>(x + 1) * 3 + k], 0, 255);
            }
            const auto idx = nearest_palette_index(palette, paletteCount,
                static_cast<std::uint8_t>(c[0]), static_cast<std::uint8_t>(c[1]),
                static_cast<std::uint8_t>(c[2]));
            indices[static_cast<std::size_t>(y) * width + x] = idx;
            for (int k = 0; k < 3; ++k) {
                const int diff = c[k] - palette[idx][k];
                err[static_cast<std::size_t>(x + 2) * 3 + k] += diff * 7 / 16;
                next[static_cast<std::size_t>(x) * 3 + k] += diff * 3 / 16;
                next[static_cast<std::size_t>(x + 1) * 3 + k] += diff * 5 / 16;
                next[static_cast<std::size_t>(x + 2) * 3 + k] += diff * 1 / 16;
            }
        }
        err.swap(next);
    }
}

// 1897: deterministic median-cut palette generation over RGB pixels.
struct PaletteRGB { std::array<std::uint8_t, 3> color{}; };
std::vector<PaletteRGB> median_cut_palette_quantize(const std::uint8_t* rgb, int pixelCount,
                                                    int maxColors) {
    std::vector<PaletteRGB> palette;
    if (!rgb || pixelCount <= 0 || maxColors <= 0) return palette;
    struct Box { std::vector<std::array<std::uint8_t, 3>> pixels; };
    std::vector<Box> boxes(1);
    boxes[0].pixels.reserve(static_cast<std::size_t>(pixelCount));
    for (int i = 0; i < pixelCount; ++i)
        boxes[0].pixels.push_back({rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]});
    maxColors = std::min(maxColors, 256);
    while (static_cast<int>(boxes.size()) < maxColors) {
        int choose = -1;
        int bestRange = 0, bestChannel = 0;
        for (int i = 0; i < static_cast<int>(boxes.size()); ++i) {
            if (boxes[i].pixels.size() < 2) continue;
            for (int c = 0; c < 3; ++c) {
                std::uint8_t lo = 255, hi = 0;
                for (const auto& p : boxes[i].pixels) {
                    lo = std::min(lo, p[c]); hi = std::max(hi, p[c]);
                }
                const int range = int(hi) - int(lo);
                if (range > bestRange) { bestRange = range; choose = i; bestChannel = c; }
            }
        }
        if (choose < 0 || bestRange == 0) break;
        auto& pixels = boxes[choose].pixels;
        const std::size_t mid = pixels.size() / 2;
        std::nth_element(pixels.begin(), pixels.begin() + mid, pixels.end(),
                         [&](const auto& a, const auto& b) { return a[bestChannel] < b[bestChannel]; });
        Box right;
        right.pixels.assign(pixels.begin() + mid, pixels.end());
        pixels.erase(pixels.begin() + mid, pixels.end());
        boxes.push_back(std::move(right));
    }
    for (const auto& box : boxes) {
        long sum[3]{};
        for (const auto& p : box.pixels) { sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2]; }
        const long n = static_cast<long>(box.pixels.size());
        PaletteRGB entry;
        for (int c = 0; c < 3; ++c) entry.color[c] = n ? clampByte(int(sum[c] / n)) : 0;
        palette.push_back(entry);
    }
    return palette;
}

// 2017: expand an indexed span through a 4-byte RGBA palette.
void convert_indexed_span_to_rgba(const std::uint8_t* paletteRGBA, const std::uint8_t* indices,
                                  int count, std::uint8_t* out) {
    for (int i = 0; i < count; ++i) {
        const std::uint8_t* src = paletteRGBA + static_cast<std::size_t>(indices[i]) * 4;
        std::memcpy(out + static_cast<std::size_t>(i) * 4, src, 4);
        out[static_cast<std::size_t>(i) * 4 + 3] = 255;
    }
}

// 2015: convert one planar YUV420 row pair to RGBA (integer BT.601).
void convert_planar_420_row_to_rgba(const std::uint8_t* yRow, const std::uint8_t* uRow,
                                    const std::uint8_t* vRow, int width, std::uint8_t* out) {
    for (int x = 0; x < width; ++x) {
        const int y = int(yRow[x]);
        const int u = int(uRow[x / 2]) - 128;
        const int v = int(vRow[x / 2]) - 128;
        const int r = y + ((359 * v) >> 8);
        const int g = y - ((88 * u + 183 * v) >> 8);
        const int b = y + ((454 * u) >> 8);
        out[x * 4] = clampByte(r);
        out[x * 4 + 1] = clampByte(g);
        out[x * 4 + 2] = clampByte(b);
        out[x * 4 + 3] = 255;
    }
}

// 2081: horizontal 2x average downsample of packed byte rows.
void texture_downsample_horizontal_average_2x(const std::uint8_t* src, int srcStride,
                                             std::uint8_t* dst, int dstStride,
                                             int width, int height) {
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* in = src + static_cast<std::size_t>(y) * srcStride;
        std::uint8_t* out = dst + static_cast<std::size_t>(y) * dstStride;
        const int pairs = width / 4;
        for (int i = 0; i < pairs; ++i) {
            out[i * 2] = static_cast<std::uint8_t>((in[i * 4] + in[i * 4 + 1]) >> 1);
            out[i * 2 + 1] = static_cast<std::uint8_t>((in[i * 4 + 2] + in[i * 4 + 3] + 1) >> 1);
        }
        if (width & 2) {
            const int i = pairs;
            out[i * 2] = static_cast<std::uint8_t>((in[i * 4] + in[i * 4 + 1]) >> 1);
        }
    }
}

// 2080: 2x downsample using the weighted 4x4 kernel from the original path.
void texture_downsample_2x_weighted_4x4(const std::uint8_t* src, int srcStride,
                                        std::uint8_t* dst, int dstStride,
                                        int width, int height) {
    const int w = width / 2, h = height / 2;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            for (int c = 0; c < 4; ++c) {
                int sum = 0, weight = 0;
                for (int dy = 0; dy < 4; ++dy) {
                    const int sy = std::min(height - 1, std::max(0, y * 2 - 1 + dy));
                    for (int dx = 0; dx < 4; ++dx) {
                        const int sx = std::min(width - 1, std::max(0, x * 2 - 1 + dx));
                        const int wgt = (dx == 1 || dx == 2) && (dy == 1 || dy == 2) ? 4 : 1;
                        sum += int(src[static_cast<std::size_t>(sy) * srcStride + sx * 4 + c]) * wgt;
                        weight += wgt;
                    }
                }
                dst[static_cast<std::size_t>(y) * dstStride + x * 4 + c] =
                    static_cast<std::uint8_t>(sum / std::max(1, weight));
            }
        }
    }
}

// 2083: blur byte rows with clamped edge fill.
void blur_bytes_rows_with_edge_fill(const std::uint8_t* src, int srcStride,
                                    std::uint8_t* dst, int dstStride, int width, int height) {
    if (width <= 0 || height <= 0) return;
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = src + static_cast<std::size_t>(y) * srcStride;
        std::uint8_t* out = dst + static_cast<std::size_t>(y) * dstStride;
        for (int x = 0; x < width; ++x) {
            const int xm = std::max(0, x - 1), xp = std::min(width - 1, x + 1);
            out[x] = static_cast<std::uint8_t>((int(row[xm]) + int(row[x]) * 2 + int(row[xp])) / 4);
        }
    }
}

// 4126: fill surface rows with mode 0=byte, 1=32-bit word, 2=byte word blend.
void fill_surface_rows_with_value(std::uint8_t* surface, int mode, int rows,
                                  int rowStride, std::uint32_t value) {
    if (!surface || rows <= 0) return;
    for (int r = 0; r < rows; ++r) {
        std::uint8_t* row = surface + static_cast<std::size_t>(r) * rowStride;
        if (mode == 0) {
            std::memset(row, static_cast<int>(value & 255), rowStride);
        } else if (mode == 1) {
            for (int x = 0; x + 4 <= rowStride; x += 4) std::memcpy(row + x, &value, 4);
        } else {
            for (int x = 0; x < rowStride; ++x) row[x] = static_cast<std::uint8_t>((x & 1) ? (value >> 8) : value);
        }
    }
}

// 1158: copy a rectangular region of 4-byte pixels between scanlines.
void copy_rect_four_bytes_per_pixel(const std::uint8_t* src, int srcStride,
                                    std::uint8_t* dst, int dstStride,
                                    int x, int y, int w, int h) {
    if (!src || !dst || w <= 0 || h <= 0) return;
    for (int row = 0; row < h; ++row) {
        std::memcpy(dst + static_cast<std::size_t>(y + row) * dstStride + x * 4,
                    src + static_cast<std::size_t>(row) * srcStride,
                    static_cast<std::size_t>(w) * 4);
    }
}

// 3985: detect tabular Unicode digits, then restore the previous charmap flag.
bool font_check_tabular_digits_with_unicode_charmap(
    const std::unordered_map<std::uint32_t, int>& advances, int& charmapFlag) {
    int first = 0;
    bool have = false, equal = true;
    for (std::uint32_t cp = '0'; cp <= '9'; ++cp) {
        const auto it = advances.find(cp);
        if (it == advances.end()) continue;
        if (!have) { first = it->second; have = true; }
        else if (it->second != first) equal = false;
    }
    charmapFlag = 0;
    return have && equal;
}

// 1962: apply a Q10 3x3 transform to six RGB samples.
void transform_six_rgb_samples_fixed_point(const std::int32_t matrix[9],
                                           std::uint8_t samples[6][3]) {
    for (int i = 0; i < 6; ++i) {
        const int c[3] = {samples[i][0], samples[i][1], samples[i][2]};
        int out[3]{};
        for (int r = 0; r < 3; ++r) {
            long sum = 512;
            for (int k = 0; k < 3; ++k) sum += long(matrix[r * 3 + k]) * c[k];
            out[r] = clampByte(static_cast<int>(sum >> 10));
        }
        for (int k = 0; k < 3; ++k) samples[i][k] = static_cast<std::uint8_t>(out[k]);
    }
}

// 1990: apply a 5x5 integer matrix to a vector and normalize by 1024.
std::array<int, 5> compute_5x5_integer_matrix_transform(
    const int matrix[5][5], const std::array<int, 5>& input) {
    std::array<int, 5> out{};
    for (int r = 0; r < 5; ++r) {
        long sum = 512;
        for (int c = 0; c < 5; ++c) sum += long(matrix[r][c]) * input[static_cast<std::size_t>(c)];
        out[static_cast<std::size_t>(r)] = static_cast<int>(sum >> 10);
    }
    return out;
}

// 1982: decimate a 12x12 block to 8x8 through integer Q10 basis weights.
void fixed_point_12x12_to_8x8_transform(const std::uint8_t src[12][12],
                                        std::uint8_t dst[8][8], int scaleQ10) {
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            long sum = 0;
            for (int dy = 0; dy < 12; ++dy) {
                for (int dx = 0; dx < 12; ++dx) {
                    const int wx = 1024 - std::abs((x * 12 + 6) - (dx * 8 + 4)) * 21;
                    const int wy = 1024 - std::abs((y * 12 + 6) - (dy * 8 + 4)) * 21;
                    if (wx > 0 && wy > 0) sum += long(src[dy][dx]) * wx * wy;
                }
            }
            long norm = long(scaleQ10) * 1024;
            if (norm <= 0) norm = 1;
            dst[y][x] = clampByte(static_cast<int>((sum + norm / 2) / norm));
        }
    }
}

// 1302: piecewise linear interpolation over a sorted fixed-point range table.
bool fixed_point_range_linear_interpolate(const std::int32_t* keys, const std::int32_t* values,
                                          int count, std::int32_t x, std::int32_t& out) {
    if (!keys || !values || count <= 0) return false;
    if (count == 1) { out = values[0]; return true; }
    if (x <= keys[0]) { out = values[0]; return true; }
    if (x >= keys[count - 1]) { out = values[count - 1]; return true; }
    int lo = 0, hi = count - 1;
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (keys[mid] <= x) lo = mid; else hi = mid;
    }
    const std::int64_t span = std::int64_t(keys[hi]) - keys[lo];
    if (span <= 0) { out = values[lo]; return false; }
    const std::int64_t num = std::int64_t(values[hi] - values[lo]) * (x - keys[lo]);
    out = values[lo] + static_cast<std::int32_t>(num / span);
    return true;
}

// 1951: 3x3 fixed-point colour-matrix transform on packed bytes.
void transform_lut3x3_bytes(const int matrix[9], const std::uint8_t in[3],
                            std::uint8_t out[3], int shift) {
    for (int r = 0; r < 3; ++r) {
        long sum = 1L << std::max(0, shift - 1);
        for (int c = 0; c < 3; ++c) sum += long(matrix[r * 3 + c]) * in[c];
        const int val = static_cast<int>(sum >> shift);
        out[r] = clampByte(val);
    }
}

static std::int16_t readI16(const std::uint8_t* p) {
    std::int16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
std::int32_t fixed_point_transform_x_coeff_0x122_0x124(const std::uint8_t* object,
                                                       std::int32_t x, std::int32_t y) {
    auto wadd = [](std::int32_t p, std::int32_t q) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(p) + static_cast<std::uint32_t>(q));
    };
    auto wmul = [](std::int32_t p, std::int32_t q) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(p) * static_cast<std::uint32_t>(q));
    };
    auto sar = [](std::int32_t v, int n) -> std::int32_t {
        const std::uint32_t u = static_cast<std::uint32_t>(v);
        return static_cast<std::int32_t>((v < 0 ? (0xFFFFFFFFu << (32 - n)) : 0u) | (u >> n));
    };
    auto sal = [](std::int32_t v, int n) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(v) << n);
    };
    std::int32_t l0 = 0, l1 = x, l2 = y, l3 = 0, l4 = 0, l5 = 0;
    l3 = static_cast<std::int32_t>(readI16(object + 290));
    l5 = wmul(l3, sar(l1, 16));
    l4 = sar(l5, 16);
    l1 = wmul(l3, static_cast<std::int32_t>(static_cast<std::uint32_t>(l1) & 65535u));
    l4 = wadd(l4, sar(l1, 31));
    l0 = static_cast<std::int32_t>(readI16(object + 292));
    l3 = wmul(l0, static_cast<std::int32_t>(static_cast<std::uint32_t>(l2) & 65535u));
    l4 = wadd(l4, sar(l3, 31));
    l0 = wmul(sar(l2, 16), l0);
    l4 = wadd(l4, sar(l0, 16));
    l2 = l1;
    l1 = sal(l5, 16);
    l2 = wadd(l2, l1);
    l5 = wadd(l4, static_cast<std::uint32_t>(l1) > static_cast<std::uint32_t>(l2) ? 1 : 0);
    l1 = sal(l0, 16);
    l0 = wadd(l3, l1);
    l3 = wadd(l5, static_cast<std::uint32_t>(l0) < static_cast<std::uint32_t>(l1) ? 1 : 0);
    l1 = wadd(l0, l2);
    l2 = wadd(l3, static_cast<std::uint32_t>(l1) < static_cast<std::uint32_t>(l0) ? 1 : 0);
    l0 = sar(l2, 31);
    l3 = wadd(l2, l0);
    l2 = l0;
    l0 = wadd(l2, l1);
    l3 = wadd(l3, static_cast<std::uint32_t>(l2) > static_cast<std::uint32_t>(l0) ? 1 : 0);
    l3 = wadd(l3, static_cast<std::uint32_t>(l0) > 4294959103u ? 1 : 0);
    l1 = sal(l3, 18);
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(l1) |
        (static_cast<std::uint32_t>(wadd(l0, 8192)) >> 14));
}
std::int32_t fixed_point_transform_y_coeff_0x126_0x128(const std::uint8_t* object,
                                                       std::int32_t x, std::int32_t y) {
    const std::int64_t c = readI16(object + 294);
    const std::int64_t d = readI16(object + 296);
    return static_cast<std::int32_t>((c * x + d * y) >> 16);
}

// 2016: batch two items while keeping a pending slot for the next call.
struct BatchTwoState {
    std::array<int, 2> pending{};
    int pendingCount = 0;
    int consumedItems = 0;
    int completedBatches = 0;
};
int batch_two_items_with_pending(BatchTwoState& state, const int* items, int itemCount,
                                 void (*flush)(void*, const int*, int), void* user) {
    int used = 0;
    while (used < itemCount) {
        while (state.pendingCount < 2 && used < itemCount)
            state.pending[static_cast<std::size_t>(state.pendingCount++)] = items[used++];
        if (state.pendingCount == 2) {
            if (flush) flush(user, state.pending.data(), 2);
            state.pendingCount = 0;
            ++state.completedBatches;
            ++state.consumedItems;
        }
    }
    return used;
}

// 3926: compute scaled result coordinates and cache the offset.
struct ScaledResult { int x = 0, y = 0, width = 0, height = 0; };
ScaledResult compute_scaled_result_coordinates(int srcW, int srcH, int dstW, int dstH,
                                               int offsetX, int offsetY) {
    ScaledResult out;
    if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return out;
    out.width = dstW;
    out.height = dstH;
    out.x = offsetX + (srcW - dstW) / 2;
    out.y = offsetY + (srcH - dstH) / 2;
    return out;
}

// 3927: reset an indexed surface slot and maintain queue capacity.
struct IndexedSurfaceSlot {
    void* surface = nullptr;
    int width = 0, height = 0;
    int state = 0;
    std::vector<int> queue;
};
void reset_indexed_surface_slot(IndexedSurfaceSlot& slot, int capacity) {
    slot.surface = nullptr;
    slot.width = slot.height = 0;
    slot.state = 0;
    if (capacity > 0) {
        if (slot.queue.capacity() < static_cast<std::size_t>(capacity))
            slot.queue.reserve(static_cast<std::size_t>(capacity));
        slot.queue.clear();
    } else {
        std::vector<int>().swap(slot.queue);
    }
}

// 3935: point-in-virtual-bounds test over ancestor rectangles.
struct VirtualBounds { float x = 0, y = 0, w = 0, h = 0; };
bool test_point_within_virtual_bounds(const VirtualBounds& bounds, float x, float y) {
    return bounds.w > 0 && bounds.h > 0 && x >= bounds.x && y >= bounds.y &&
           x < bounds.x + bounds.w && y < bounds.y + bounds.h;
}

// 3983: initialize the 256-entry render-effect object arrays.
struct RenderEffectObject {
    std::array<std::int32_t, 256> state{};
    std::array<std::int32_t, 256> color{};
    std::array<std::uint8_t, 256> lut{};
    void reset() { state.fill(0); color.fill(0); lut.fill(0); }
};
void init_render_effect_object(RenderEffectObject& object) { object.reset(); }

// 3683: ordered map acquire-or-insert helper used by deferred async requests.
template <class Map, class Key>
bool async_ordered_map_acquire_or_dispatch(Map& map, const Key& key) {
    auto [it, inserted] = map.emplace(key, 0);
    if (inserted) it->second = 1; // queued
    return inserted;
}
template bool async_ordered_map_acquire_or_dispatch<std::map<int, int>, int>(std::map<int, int>&, const int&);

// 681: decode one tagged value from a bounded byte stream.
struct EncodedValueStream {
    const std::uint8_t* data = nullptr;
    const std::uint8_t* end = nullptr;
};
std::int32_t decode_value_or_shader_source_pointer(
    const EncodedValueStream& stream,
    std::int32_t (*decode_long)(const std::uint8_t*, const std::uint8_t*, std::int32_t, std::int32_t) = nullptr) {
    const std::uint8_t* p = stream.data;
    const std::uint8_t* end = stream.end;
    if (!p || !end || p >= end) return 0;
    const std::uint8_t tag = p[0];
    if (tag == 30) {
        if (!decode_long) return 0;
        return decode_long(p, end, 0, 0) >> 16;
    }
    if (tag == 28) {
        if (p + 3 > end) return 0;
        const std::uint16_t v = static_cast<std::uint16_t>(p[1] | (p[2] << 8));
        const std::uint16_t swapped = static_cast<std::uint16_t>((v << 8) | (v >> 8));
        return static_cast<std::int16_t>(swapped);
    }
    if (tag == 29) {
        if (p + 5 > end) return 0;
        const std::uint32_t v = static_cast<std::uint32_t>(p[1]) |
                                (static_cast<std::uint32_t>(p[2]) << 8) |
                                (static_cast<std::uint32_t>(p[3]) << 16) |
                                (static_cast<std::uint32_t>(p[4]) << 24);
        return static_cast<std::int32_t>((v >> 24) | ((v >> 8) & 0xff00u) |
                                         ((v << 8) & 0xff0000u) | (v << 24));
    }
    if (tag <= 246) return static_cast<std::int32_t>(tag) - 139;
    if (p + 2 > end) return 0;
    const std::int32_t v = static_cast<std::int32_t>(p[1]) + (static_cast<std::int32_t>(tag) << 8);
    if (tag <= 250) return v - 63124;
    return 64148 - v;
}

// 2195: round Q16 inputs and forward to the composite-weight solver.
std::int32_t compute_composite_weights_from_rounded_inputs(
    void* state, int count, const std::int32_t* q16Inputs,
    std::int32_t (*compute)(void*, int, const std::int32_t*)) {
    if (count < 1 || count > 4 || !q16Inputs) return 6;
    std::array<std::int32_t, 4> rounded{};
    for (int i = 0; i < count; ++i) rounded[i] = roundQ16(q16Inputs[i]);
    if (!compute) return 6;
    return compute(state, count, rounded.data());
}

} // namespace artemis::scene::coverage_w2
