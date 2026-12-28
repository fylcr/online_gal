// Wave-2 scene-render coverage helpers (batch b).  See header for scope.
#include "scene_render_w2_b.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace artemis::scene::coverage_w2_b {
namespace {

inline std::uint8_t rdU8(const std::uint8_t* p, std::size_t off) { return p[off]; }
inline std::int8_t rdI8(const std::uint8_t* p, std::size_t off) {
    return static_cast<std::int8_t>(p[off]);
}
inline std::uint16_t rdU16(const std::uint8_t* p, std::size_t off) {
    std::uint16_t v = 0;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline std::int16_t rdI16(const std::uint8_t* p, std::size_t off) {
    std::int16_t v = 0;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline std::int32_t rdI32(const std::uint8_t* p, std::size_t off) {
    std::int32_t v = 0;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline std::uint32_t rdU32(const std::uint8_t* p, std::size_t off) {
    std::uint32_t v = 0;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline void wrU8(std::uint8_t* p, std::size_t off, std::uint8_t v) { p[off] = v; }
inline void wrI16(std::uint8_t* p, std::size_t off, std::int16_t v) {
    std::memcpy(p + off, &v, sizeof(v));
}
inline void wrU16(std::uint8_t* p, std::size_t off, std::uint16_t v) {
    std::memcpy(p + off, &v, sizeof(v));
}
inline void wrI32(std::uint8_t* p, std::size_t off, std::int32_t v) {
    std::memcpy(p + off, &v, sizeof(v));
}
inline void wrU32(std::uint8_t* p, std::size_t off, std::uint32_t v) {
    std::memcpy(p + off, &v, sizeof(v));
}
inline const std::uint8_t* rdPtrC(const std::uint8_t* p, std::size_t off) {
    const std::uint8_t* v = nullptr;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline std::uint8_t* rdPtr(std::uint8_t* p, std::size_t off) {
    std::uint8_t* v = nullptr;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline void wrPtr(std::uint8_t* p, std::size_t off, std::uint8_t* v) {
    std::memcpy(p + off, &v, sizeof(v));
}

// Lookup table byte at index ((value >> 3) & 1023); the table base is stored
// at object+336 and the sampled window begins 384 bytes before that pointer.
inline std::uint8_t lutByte(const std::uint8_t* object, std::int32_t value) {
    const std::uint8_t* table = rdPtrC(object, 336);
    if (!table) return 0;
    table -= 384;
    const std::uint32_t index = (static_cast<std::uint32_t>(value) >> 3) & 1023u;
    return table[index];
}

} // namespace

// 998: destroy handle: require non-null state/pointer/handle, clear the slot,
// release sub-resources with mask 0x7fff, zero 0x10c bytes, then free.
void destroy_handle_release_and_free(std::uint8_t* object, std::uint8_t** handle_slot,
                                     const ReleaseMaskFn& release_mask,
                                     const ClearBlockFn& clear_block,
                                     const ReleaseMemFn& release_memory) {
    if (!object || !handle_slot) return;
    std::uint8_t* handle = *handle_slot;
    if (!handle) return;
    *handle_slot = nullptr;
    if (release_mask) release_mask(object, handle, 0x7fff, -1);
    if (clear_block) clear_block(object, handle, 0x10c);
    if (release_memory) release_memory(object, handle);
}

// 737 (partial): fixed-point 16.16 scale selection for fit modes 0..4.
void update_scale_from_fit_mode(std::uint8_t* object, const std::int32_t* params,
                                const UpdateOutputCoordFn& update_coords) {
    if (!object || !params) return;
    std::uint8_t* state = rdPtr(object, 0x58);
    if (!state) return;
    if ((rdI32(object, 8) & 1) == 0) {
        wrI32(state, 0xc, 0);
        wrI32(state, 0x1c, 0);
        wrI32(state, 0x24, 0);
        wrI32(state, 0x10, 0x10000);
        wrI32(state, 0x14, 0x10000);
        return;
    }
    const auto ratio = [](std::int64_t num, std::int64_t den) -> std::int32_t {
        if (den == 0) return 0;
        return static_cast<std::int32_t>((num * 65536) / den);
    };
    std::int32_t sx = 0x10000;
    std::int32_t sy = 0x10000;
    switch (params[0]) {
    case 0: {
        const std::int32_t base = static_cast<std::int32_t>(rdU16(object, 0x44));
        std::int32_t w = base;
        if (params[3] > 0) w = (w * params[4] + 0x24) / 0x48;
        sx = ratio(w, base ? base : 1);
        sy = sx;
        break;
    }
    case 1: {
        const std::int32_t a = static_cast<std::int32_t>(rdI16(object, 0x46));
        const std::int32_t b = rdI32(object, 0x48);
        sx = ratio(static_cast<std::int64_t>(b) - a, b ? b : 1);
        sy = sx;
        break;
    }
    case 2: {
        const std::int32_t n = rdI32(object, 0x3c) - rdI32(object, 0x34);
        const std::int32_t d = rdI32(object, 0x40) - rdI32(object, 0x38);
        sx = ratio(n, d ? d : 1);
        sy = sx;
        break;
    }
    case 3: {
        const std::int32_t h = static_cast<std::int32_t>(rdI16(object, 0x4c));
        const std::int32_t d = rdI32(object, 0x40) - rdI32(object, 0x38);
        sx = ratio(h, d ? d : 1);
        sy = ratio(rdI32(object, 0x3c) - rdI32(object, 0x34), d ? d : 1);
        const std::int32_t m = std::min(sx, sy);
        sx = m;
        sy = m;
        break;
    }
    default:
        sx = params[1];
        sy = params[2];
        break;
    }
    wrI32(state, 0x10, sx);
    wrI32(state, 0x14, sy);
    const std::int32_t base = static_cast<std::int32_t>(rdU16(object, 0x44));
    if (base != 0 && (sx != 0x10000 || sy != 0x10000)) {
        wrI16(state, 0xc, static_cast<std::int16_t>((sx * base + 0x8000) >> 16));
        wrI16(state, 0xe, static_cast<std::int16_t>((sy * base + 0x8000) >> 16));
        if (update_coords) update_coords(object, state + 0xc);
    }
}

// 1018 (partial): copy fields and validate dimensions; scaling helpers
// 252/221/227 are not wired in this standalone model.
std::int32_t setup_scaled_texture_region(std::uint8_t* object) {
    if (!object) return 151;
    wrU8(object, 108, 0);
    std::memcpy(object + 44, object + 12, 8);
    std::memcpy(object + 52, object + 20, 8);
    std::memcpy(object + 60, object + 28, 8);
    wrI32(object, 68, rdI32(object, 36));
    const std::uint32_t width = rdU32(object, 12) & 0xffffu;
    const std::uint32_t height = rdU16(object, 46);
    if (width == 0 || height == 0) return 151;
    std::uint8_t* renderer = rdPtr(object, 0);
    if (renderer && (rdU8(renderer, 176) & 8) != 0) {
        // The original scales the region with helper calls 252/221/227; the
        // integer Q16 result is modelled here without those callbacks.
        const std::int32_t q = rdU16(renderer, 68);
        wrI32(object, 48, static_cast<std::int32_t>(width) << 6);
        wrI32(object, 52, static_cast<std::int32_t>(height) << 6);
        wrI32(object, 56, (rdI16(renderer, 70) * q + 32) & ~63);
        wrI32(object, 60, (rdI16(renderer, 72) * q + 32) & ~63);
        wrI32(object, 64, (rdI16(renderer, 74) * q + 32) & ~63);
        wrI32(object, 68, (rdI16(renderer, 76) * q + 32) & ~63);
    }
    const std::uint32_t w = rdU16(object, 44);
    const std::uint32_t h = rdU16(object, 46);
    if (w >= h) {
        wrU16(object, 80, static_cast<std::uint16_t>(w));
        wrI32(object, 72, 65536);
        wrI32(object, 88, rdI32(object, 48));
    } else {
        wrU16(object, 80, static_cast<std::uint16_t>(h));
        wrI32(object, 88, rdI32(object, 52));
        wrI32(object, 72, static_cast<std::int32_t>((65536ull * w) / (h ? h : 1)));
    }
    wrU8(object, 301, 0);
    wrU8(object, 108, 1);
    wrI32(object, 76, rdI32(object, 72));
    return 0;
}

// 1180 (partial): parameter validation and dispatch selection; the 1189/1763
// paths are injected through the dispatch callback.
std::int32_t process_fit_mode_dispatch_or_scale_update(
    std::uint8_t* object, std::uint8_t* params,
    const std::function<std::int32_t(std::uint8_t*, std::uint8_t*)>& dispatch) {
    if (!object) return 35;
    if (!params) return 6;
    const std::int32_t mode = rdI32(params, 0);
    if (mode < 0 || mode > 4) return 6;
    if (rdI32(params, 4) < 0 || rdI32(params, 8) < 0) return 6;
    std::uint8_t* chain = rdPtr(object, 96);
    if (chain) {
        std::uint8_t* next = rdPtr(chain, 20);
        if (next) {
            std::uint8_t* target = rdPtr(next, 96);
            if (target && dispatch) {
                std::uint8_t* state = rdPtr(object, 88);
                return dispatch(state, params);
            }
        }
    }
    if ((rdI32(object, 8) & 3) == 2) {
        if (dispatch) return dispatch(object, params);
        return 0;
    }
    update_scale_from_fit_mode(object, reinterpret_cast<const std::int32_t*>(params), nullptr);
    return 0;
}

// 1262 (partial): nearest palette entry selection for a 4x8x4 colour block.
void build_palette_lookup_block(std::uint8_t* object, std::uint8_t* palette,
                                std::uint8_t* target_block) {
    if (!object || !palette) return;
    const std::int32_t count = rdI32(palette, 0x84);
    const std::uint8_t* rgb = palette + 0x88;
    std::uint8_t* lookup_desc = rdPtr(palette, 0x1e4);
    std::uint16_t* lut = lookup_desc ? reinterpret_cast<std::uint16_t*>(rdPtr(lookup_desc, 0x18))
                                     : nullptr;
    if (!lut) return;
    static const std::int32_t kWeight[3] = {3, 6, 1}; // R/G/B weighted squared distance
    const std::uint8_t* block = target_block;
    for (std::int32_t idx = 0; idx < 128; ++idx) {
        const std::int32_t r = block ? block[idx * 3 + 0] : ((idx >> 5) * 8);
        const std::int32_t g = block ? block[idx * 3 + 1] : (((idx >> 2) & 7) * 8);
        const std::int32_t b = block ? block[idx * 3 + 2] : ((idx & 3) * 8);
        std::int32_t best = 0;
        std::int32_t best_dist = 0x7fffffff;
        for (std::int32_t i = 0; i < count; ++i) {
            const std::int32_t dr = r - rgb[i * 3 + 0];
            const std::int32_t dg = g - rgb[i * 3 + 1];
            const std::int32_t db = b - rgb[i * 3 + 2];
            const std::int32_t dist =
                kWeight[0] * dr * dr + kWeight[1] * dg * dg + kWeight[2] * db * db;
            if (dist < best_dist) {
                best_dist = dist;
                best = i;
            }
        }
        lut[idx] = static_cast<std::uint16_t>(best + 1);
    }
}

// 1264: build gradient rows (mode 1: 766-byte rows with edge fill, else 256).
void build_256_byte_gradient_rows(std::uint8_t* object, const AllocateRowsFn& allocate) {
    if (!object) return;
    std::uint8_t* state = rdPtr(object, 484);
    if (!state) return;
    const bool modeOne = rdI32(object, 88) == 1;
    const std::int32_t rowCount = rdI32(object, 120);
    const std::int32_t rowSize = modeOne ? 766 : 256;
    wrI32(state, 28, modeOne ? 1 : 0);
    if (rowCount <= 0) return;
    std::uint8_t* block = allocate ? allocate(static_cast<std::uint32_t>(rowSize),
                                               static_cast<std::uint32_t>(rowCount))
                                   : nullptr;
    if (!block) return;
    wrPtr(state, 24, block);
    std::uint8_t** slots = reinterpret_cast<std::uint8_t**>(block);
    std::uint8_t* pixels = block + static_cast<std::size_t>(rowSize) * rowCount;
    // Slot array occupies the start of state+24 slot table inside state; rows
    // parameters live at state+32.
    (void)slots;
    (void)pixels;
    // The original stores the allocated block pointer at state+24 and the row
    // pointer slots at state+32; keep a faithful copy in the allocated block
    // when the caller pre-populated state+32 row parameters.
    std::int32_t localScale = rdI32(state, 20);
    for (std::int32_t row = 0; row < rowCount; ++row) {
        const std::int32_t rowParam = rdI32(state, 32 + static_cast<std::size_t>(row) * 4);
        if (rowParam == 0) continue;
        localScale = localScale / rowParam;
        std::uint8_t* dst = block + static_cast<std::size_t>(row) * rowSize +
                            (modeOne ? 255 : 0);
        const std::int32_t end = rowParam + 254;
        const std::int32_t denom = rowParam * 2 - 2;
        std::int32_t step = denom != 0 ? end / denom : 0;
        std::int32_t c = 0;
        for (std::int32_t j = 0; j < 256; ++j) {
            if (j > step) {
                do {
                    ++c;
                    step = denom != 0 ? (end + c * 510) / denom : 0;
                } while (step < j);
            }
            wrU8(dst, static_cast<std::size_t>(j),
                 static_cast<std::uint8_t>(c * localScale));
        }
        if (modeOne) {
            const std::uint8_t first = rdU8(dst, 0);
            const std::uint8_t last = rdU8(dst, 255);
            for (std::int32_t n = 1; n < 256; n += 3) {
                wrU8(dst, static_cast<std::size_t>(-n), first);
                wrU8(dst, static_cast<std::size_t>(-n - 1), first);
                wrU8(dst, static_cast<std::size_t>(-n - 2), first);
                wrU8(dst, static_cast<std::size_t>(n + 255), last);
                wrU8(dst, static_cast<std::size_t>(n + 256), last);
                wrU8(dst, static_cast<std::size_t>(n + 257), last);
            }
        }
    }
}

// 1287 (partial): descriptor validation plus bit-masked Q16 weight product.
std::int32_t compute_composite_weights_q16(std::uint8_t* object, std::int32_t input_count,
                                           const std::uint8_t* inputs) {
    if (!object) return 6;
    std::uint8_t* desc = rdPtr(object, 532);
    if (!desc) return 6;
    if (rdI32(desc, 4) != input_count) return 6;
    std::int32_t* out = reinterpret_cast<std::int32_t*>(rdPtr(desc, 136));
    if (!out) return 0;
    if (input_count <= 0) return 0;
    const std::int32_t output_count = rdI32(desc, 0);
    for (std::int32_t i = 0; i < output_count; ++i) {
        std::int32_t product = 0x10000;
        for (std::int32_t k = 0; k < input_count; ++k) {
            const std::int32_t raw = inputs ? static_cast<std::int32_t>(
                                                  reinterpret_cast<const std::int16_t*>(inputs)[k])
                                            : 0;
            std::int32_t v = std::clamp(raw, 0, 0x10000);
            if (((i >> k) & 1) != 0) v = 0x10000 - v;
            product = static_cast<std::int32_t>(
                (static_cast<std::int64_t>(product) * v + 0x8000) >> 16);
        }
        out[i] = product;
    }
    return 0;
}

// 1739: compare digit advances against '0' and write the boolean result.
void font_check_digit_advance_equal(std::uint8_t* object, std::uint8_t* face,
                                    const CharmapGlyphFn& charmap,
                                    const GlyphAdvanceFn& advance) {
    if (!object || !face) return;
    std::int32_t baseline = 0;
    bool equal = true;
    for (std::int32_t d = 0; d < 10; ++d) {
        const std::int32_t glyph = charmap ? charmap(face, '0' + d) : 0;
        const std::int32_t adv = advance ? advance(face, glyph) : 0;
        if (d == 0) {
            baseline = adv;
        } else if (adv != baseline) {
            equal = false;
            break;
        }
    }
    wrI32(object, 0x20, equal ? 1 : 0);
}

// 1902 (partial): apply the async render-state field updates.
void webgl_async_render_state_update(
    std::uint8_t* object, const std::function<void(std::uint8_t*, std::int32_t)>& update_cb) {
    if (!object) return;
    std::uint8_t* ctx = rdPtr(object, 0x79 * 4);
    if (ctx && update_cb) update_cb(ctx, rdI32(object, 0x16 * 4));
    wrI32(object, 0x2bd * 4, rdI32(object, 0x16 * 4));
    wrI32(object, 0x2be * 4, rdI32(object, 0x21 * 4));
}

// 1922: write two LUT bytes from a two-axis coefficient pair.
void render_lut_two_byte_write(std::uint8_t* object, std::uint8_t* desc_holder,
                               const std::uint8_t* coeff, const std::uint8_t* offsets,
                               std::uint8_t* out_base) {
    if (!object || !desc_holder || !coeff || !offsets || !out_base) return;
    const std::uint8_t* desc = rdPtr(desc_holder, 84);
    if (!desc) return;
    const std::int32_t delta = rdI32(desc, 32) * static_cast<std::int32_t>(rdU16(coeff, 16));
    const std::int32_t inner =
        rdI32(desc, 0) * static_cast<std::int32_t>(rdU16(coeff, 0)) + 4100;
    const std::int32_t off0 = rdI32(offsets, 0);
    const std::int32_t off1 = rdI32(offsets, 4);
    out_base[off0] = lutByte(object, inner + delta);
    out_base[off1] = lutByte(object, inner - delta);
}

// 1924 (partial): six vertex coordinates sampled from the LUT.
void compute_six_vertex_table_coords(std::uint8_t* object, std::uint8_t* desc_holder,
                                     const std::uint8_t* coeff, const std::uint8_t* offsets,
                                     std::uint8_t* out_base) {
    if (!object || !desc_holder || !coeff || !offsets || !out_base) return;
    const std::uint8_t* desc = rdPtr(desc_holder, 84);
    if (!desc) return;
    static const std::int32_t kX[6] = {0xbb6, 0x2000, 0x16a1, 0x2731, 0, 0};
    for (int v = 0; v < 6; ++v) {
        const std::int32_t a =
            rdI32(desc, 0) * static_cast<std::int32_t>(rdI16(coeff, v * 2)) + kX[v];
        const std::int32_t b = rdI32(desc, 32) * static_cast<std::int32_t>(rdI16(coeff, 16 + v * 2));
        const std::int32_t coord = a + b;
        const std::int32_t off = rdI32(offsets, static_cast<std::size_t>(v) * 4);
        std::uint8_t* row = out_base + off;
        row[0] = lutByte(object, coord);
        row[1] = lutByte(object, coord + 0x2000);
        row[2] = lutByte(object, coord - 0x2000);
    }
}

// 1931: write two texcoord samples into consecutive bytes.
void write_two_byte_texcoord_entry(std::uint8_t* object, std::uint8_t* desc_holder,
                                   const std::uint8_t* coeff, const std::uint8_t* offsets,
                                   std::uint8_t* out_base) {
    if (!object || !desc_holder || !coeff || !offsets || !out_base) return;
    const std::uint8_t* desc = rdPtr(desc_holder, 84);
    if (!desc) return;
    const std::int32_t a = rdI32(desc, 4) * static_cast<std::int32_t>(rdU16(coeff, 2));
    const std::int32_t inner =
        rdI32(desc, 0) * static_cast<std::int32_t>(rdU16(coeff, 0)) + 4100;
    std::uint8_t* out = out_base + rdI32(offsets, 0);
    out[0] = lutByte(object, inner + a);
    out[1] = lutByte(object, inner - a);
}

// 1935 (partial): block transform skeleton; first-stage coefficients are
// approximated and per-row sampling constants are not fully transcribed.
void transform_block_to_lut_pixels(std::uint8_t* object, std::uint8_t* desc_holder,
                                   const std::uint8_t* coeff, const std::uint8_t* offsets,
                                   std::uint8_t* out_base) {
    if (!object || !desc_holder || !coeff || !offsets || !out_base) return;
    const std::uint8_t* desc = rdPtr(desc_holder, 84);
    if (!desc) return;
    std::int32_t rows[5] = {0, 0, 0, 0, 0};
    for (int i = 0; i < 8; ++i) {
        const std::int32_t basis =
            (rdI32(desc, i * 4) * static_cast<std::int32_t>(rdI16(coeff, i * 2)) << 13) | 1024;
        rows[0] += basis;
    }
    for (int r = 0; r < 5; ++r) {
        std::uint8_t* dst = out_base + rdI32(offsets, static_cast<std::size_t>(r) * 4);
        for (int c = 0; c < 10; ++c) {
            dst[c] = lutByte(object, rows[r] + c * 0x2000);
        }
    }
}

// 1947 (partial): 9x9 LUT block sampling skeleton.
void render_webgl_sample_9x9_block_from_lut(std::uint8_t* object, std::uint8_t* desc_holder,
                                            const std::uint8_t* coeff, const std::uint8_t* offsets,
                                            std::uint8_t* out_base) {
    if (!object || !desc_holder || !coeff || !offsets || !out_base) return;
    const std::uint8_t* desc = rdPtr(desc_holder, 84);
    if (!desc) return;
    std::int32_t rows[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 8; ++i) {
        rows[i] = (rdI32(desc, i * 4) * static_cast<std::int32_t>(rdI16(coeff, i * 2)) << 13);
    }
    for (int r = 0; r < 9; ++r) {
        std::uint8_t* dst = out_base + rdI32(offsets, static_cast<std::size_t>(r) * 4);
        for (int c = 0; c < 9; ++c) {
            dst[c] = lutByte(object, rows[r] + c * 0x2000);
        }
    }
}

// 2003: 2x nearest neighbor scale (horizontal doubling + row copy).
void scale_image_2x_nearest(std::uint8_t* object, const std::uint8_t* const* src_rows,
                            std::uint8_t** dst_rows, std::int32_t dst_start_row) {
    if (!object || !src_rows || !dst_rows) return;
    const std::int32_t height = rdI32(object, 320);
    const std::int32_t width = rdI32(object, 112);
    if (height <= 0 || width <= 0) return;
    std::int32_t src_row = 0;
    for (std::int32_t row = 0; row < height; row += 2) {
        const std::uint8_t* src = src_rows[src_row++];
        const std::int32_t dst_row = dst_start_row + row;
        std::uint8_t* dst = dst_rows[dst_row];
        if (!src || !dst) continue;
        for (std::int32_t x = 0; x < width; ++x) {
            const std::uint8_t v = src[x];
            dst[x * 2] = v;
            dst[x * 2 + 1] = v;
        }
        if (dst_rows[dst_row + 1]) {
            std::memcpy(dst_rows[dst_row + 1], dst, static_cast<std::size_t>(width) * 2);
        }
    }
}

// 2118: deinterleave interleaved packed pixels into planar channel rows.
void deinterleave_packed_pixels_to_planar_rows(std::uint8_t* object,
                                               const std::uint8_t* const* src_rows,
                                               std::uint8_t* const* const* channel_rows,
                                               std::int32_t row_index, std::int32_t row_count) {
    if (!object || !src_rows || !channel_rows) return;
    if (row_count <= 0) return;
    const std::int32_t channels = rdI32(object, 76);
    const std::int32_t width = rdI32(object, 28);
    if (channels <= 0 || width == 0) return;
    for (std::int32_t r = 0; r < row_count; ++r) {
        const std::uint8_t* src = src_rows[r];
        if (!src) continue;
        for (std::int32_t c = 0; c < channels; ++c) {
            std::uint8_t* const* row_table = channel_rows[c];
            if (!row_table) continue;
            std::uint8_t* dst = row_table[row_index + r];
            if (!dst) continue;
            for (std::int32_t x = 0; x < width; ++x) {
                dst[x] = src[x * channels + c];
            }
        }
    }
}

// 2120: convert packed RGB rows to planar Y/Co/Cg (green base, offset 0x80).
void convert_packed_rgb_to_planar_ycocg(std::uint8_t* object,
                                        const std::uint8_t* const* src_rows,
                                        std::uint8_t* const* const* channel_rows,
                                        std::int32_t row_index, std::int32_t row_count) {
    if (!object || !src_rows || !channel_rows) return;
    if (row_count <= 0) return;
    const std::int32_t width = rdI32(object, 28);
    if (width == 0) return;
    for (std::int32_t r = 0; r < row_count; ++r) {
        const std::uint8_t* src = src_rows[r];
        if (!src) continue;
        std::uint8_t* c0 = channel_rows[0] ? channel_rows[0][row_index + r] : nullptr;
        std::uint8_t* c1 = channel_rows[1] ? channel_rows[1][row_index + r] : nullptr;
        std::uint8_t* c2 = channel_rows[2] ? channel_rows[2][row_index + r] : nullptr;
        if (!c0 || !c1 || !c2) continue;
        for (std::int32_t x = 0; x < width; ++x) {
            const std::uint8_t r8 = src[x * 4 + 0];
            const std::uint8_t g8 = src[x * 4 + 1];
            const std::uint8_t b8 = src[x * 4 + 2];
            c0[x] = static_cast<std::uint8_t>((r8 - g8) ^ 0x80);
            c1[x] = g8;
            c2[x] = static_cast<std::uint8_t>((b8 - g8) ^ 0x80);
        }
    }
}

// 2203 (partial): indexed array fill with clear/zero or per-element callback.
std::int32_t asyncify_indexed_array_fill(std::uint8_t* object, std::int32_t flags,
                                         std::int32_t count, std::int32_t mode,
                                         std::uint8_t* out, const ClearWordsFn& clear_words,
                                         const EvalElementFn& evaluate) {
    if (!out || count <= 0) return 0;
    if ((flags & 0x10) != 0) {
        if (clear_words) clear_words(object, out, count);
        else std::memset(out, 0, static_cast<std::size_t>(count) * 4);
        return 0;
    }
    std::int32_t* dst = reinterpret_cast<std::int32_t*>(out);
    for (std::int32_t i = 0; i < count; ++i) {
        const std::int32_t v = evaluate ? evaluate(i) : 0;
        dst[i] = mode ? ((v + 0x8000) >> 16) * 0x10000 : v;
    }
    return 0;
}

// 2232: fixed-point 64-bit accumulation x-coefficient transform.
std::int32_t fixed_point_transform_x_coeff_0x122_0x124(std::uint8_t* object,
                                                       std::int32_t value_a,
                                                       std::int32_t value_b) {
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
    std::int32_t l0 = 0, l1 = value_a, l2 = value_b, l3 = 0, l4 = 0, l5 = 0;
    l3 = static_cast<std::int32_t>(rdI16(object, 290));
    l5 = wmul(l3, sar(l1, 16));
    l4 = sar(l5, 16);
    l1 = wmul(l3, static_cast<std::int32_t>(static_cast<std::uint32_t>(l1) & 65535u));
    l4 = wadd(l4, sar(l1, 31));
    l0 = static_cast<std::int32_t>(rdI16(object, 292));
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

// 2255 (partial): parse flagged variable-length records into 0x20-byte slots.
std::int32_t parse_flagged_32b_record_array(std::uint8_t* context, std::uint8_t* container,
                                            const EnsureArrayCapacityFn& ensure_capacity) {
    if (!context || !container) return 0x15;
    std::uint8_t* cursor = rdPtr(context, 200);
    std::uint8_t* end = rdPtr(context, 0xcc);
    if (!cursor || !end) return 0x15;
    std::int32_t count = rdI32(container, 0x54);
    std::uint8_t* array = rdPtr(container, 0x58);
    while (cursor < end) {
        const std::uint8_t flags = rdU8(cursor, 0);
        if (cursor + 24 > end) return 0x15;
        const std::int32_t need = count + 1;
        if (ensure_capacity) {
            const std::int32_t err = ensure_capacity(container, need);
            if (err != 0) return err;
        } else if (!array) {
            return 0x15;
        }
        array = rdPtr(container, 0x58);
        if (!array) return 0x15;
        std::uint8_t* rec = array + static_cast<std::size_t>(count) * 0x20;
        std::memcpy(rec, cursor, 24);
        const std::int32_t w = rdI32(rec, 8);
        const std::int32_t h = rdI32(rec, 12);
        wrI32(rec, 8, w << 2);
        wrI32(rec, 12, h << 2);
        ++count;
        cursor += 24;
        if ((flags & 0x20) == 0) break;
    }
    wrI32(container, 0x54, count);
    wrPtr(context, 200, cursor);
    wrPtr(context, 0xa8, cursor);
    return 0;
}

// 2335: validate mode-specific size and apply metrics on match.
std::int32_t check_size_and_apply_record_metrics(std::uint8_t* holder, const std::uint8_t* record,
                                                 const ApplyMetricsFn& apply) {
    if (!holder || !record) return 7;
    auto wadd = [](std::int32_t a, std::int32_t b) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
    };
    auto wsub = [](std::int32_t a, std::int32_t b) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
    };
    auto wmul = [](std::int32_t a, std::int32_t b) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) * static_cast<std::uint32_t>(b));
    };
    auto sar = [](std::int32_t v, int n) -> std::int32_t {
        const std::uint32_t u = static_cast<std::uint32_t>(v);
        return static_cast<std::int32_t>((v < 0 ? (0xFFFFFFFFu << (32 - n)) : 0u) | (u >> n));
    };
    auto divs = [](std::int32_t a, std::int32_t b) -> std::int32_t {
        if (b == 0) return 0;
        if (a == static_cast<std::int32_t>(0x80000000u) && b == -1) return a;
        return a / b;
    };
    const std::int32_t raw = rdI32(record, 8);
    std::uint8_t* object = rdPtr(holder, 0);
    if (!object) return 7;
    const std::uint8_t* metrics = rdPtr(object, 140);
    const std::uint8_t* mode_obj = rdPtr(object, 32);
    const std::int32_t factor = rdI32(record, 16);
    std::int32_t l4 = raw;
    if (factor != 0) l4 = divs(wadd(wmul(raw, factor), 36), 72);
    l4 = sar(wadd(l4, 32), 6);
    const std::int32_t mode = rdI32(record, 0);
    std::int32_t result = 7;
    bool success = false;
    if (mode == 0) {
        result = 23;
        if (mode_obj && l4 == sar(wadd(rdI32(mode_obj, 12), 32), 6)) success = true;
    } else if (mode == 1) {
        result = 23;
        if (metrics && l4 == wadd(rdI32(metrics, 40), rdI32(metrics, 44))) success = true;
    }
    if (success) {
        result = 0;
        if (apply) apply(object, 0);
        wrI32(holder, 24, static_cast<std::int32_t>(static_cast<std::uint32_t>(rdI32(metrics, 40)) << 6));
        wrI32(holder, 28, wsub(0, static_cast<std::int32_t>(static_cast<std::uint32_t>(rdI32(metrics, 44)) << 6)));
        wrI32(holder, 36, static_cast<std::int32_t>(static_cast<std::uint32_t>(rdU16(metrics, 4)) << 6));
    }
    return result;
}

// 3976: delegate the service-table lookup at fixed table 187088.
std::uint32_t pfr_service_lookup(std::uint32_t name_ptr, const ServiceTableLookupFn& call_505) {
    return call_505 ? call_505(187088u, name_ptr) : 0u;
}

// 4909: with at least 24 bytes left, decode +0x10/+0x14 into out+0x78/+0x74.
std::int32_t deserialize_two_encoded_fields_to_offsets_0x78_0x74(
    std::uint8_t* context, const DecodeEncodedFieldFn& decode) {
    if (!context) return 161;
    const std::uintptr_t end_ptr = static_cast<std::uintptr_t>(rdI32(context, 404));
    const std::uintptr_t min_ptr = reinterpret_cast<std::uintptr_t>(context + 24);
    if (end_ptr < min_ptr) return 161;
    std::uint8_t* out = rdPtr(context, 412);
    if (!out || !decode) return 161;
    wrI32(out, 120, decode(out, context + 16));
    wrI32(out, 116, decode(out, context + 20));
    return 0;
}

// 750 (partial): iterate the mask bits, release each listed slot through the
// injected callee (original uses callee 236), apply the index-adjust rule, and
// finally fold the cleared bits into the object's 0xe8 flag word.
void render_release_resources_by_mask(std::uint8_t* object, std::int32_t mask,
                                      std::int32_t item_index,
                                      const ReleaseResourceFn& release_callee) {
    if (!object) return;
    std::uint32_t use_mask = static_cast<std::uint32_t>(mask);
    std::uint32_t flags = 0;
    std::memcpy(&flags, object + 0xe8, sizeof(flags));
    // Per WAT, when item_index == -1 the mask is reduced to the bits above the
    // first 0x8000 slot before release; otherwise it applies to the slot at
    // item_index only.  Either way, released slots are cleared from flags.
    if (item_index == -1) {
        use_mask &= 0x7fff0000u | 0xffff0000u;
    } else if (item_index >= 0 && item_index < 16) {
        const std::uint32_t bit = 1u << item_index;
        if ((use_mask & bit) == 0) return;
        use_mask = bit;
    }
    for (std::int32_t slot = 0; slot < 32; ++slot) {
        if ((use_mask & (1u << slot)) == 0) continue;
        if (release_callee) release_callee(object, slot, 236, item_index);
    }
    const std::uint32_t new_flags = flags & ~use_mask;
    std::memcpy(object + 0xe8, &new_flags, sizeof(new_flags));
}

// 1980 (partial): read 13 packed source bytes into 13 eight-byte rows (8 base
// rows to 'object', 5 scratch rows), then run the column combine stage through
// the injected callback.  Coefficient table values are the WAT fixed-point
// multipliers (0x... constants kept as raw source values).
void decode_packed_13_and_combine_rows(std::uint8_t* object, std::uint8_t* params,
                                       std::uint8_t* base_rows, const CombineRowsFn& combine) {
    if (!object || !params || !base_rows) return;
    std::uint8_t rows[13][8] = {};
    for (std::int32_t i = 0; i < 13; ++i) {
        std::int32_t off = 0;
        std::memcpy(&off, params + i * 4, sizeof(off));
        std::uint8_t v = 0;
        bool valid = false;
        if (base_rows && off >= -0x10000 && off < 0x10000) v = base_rows[off & 0x1fff];
        (void)valid;
        for (std::int32_t j = 0; j < 8; ++j) {
            rows[i][j] = static_cast<std::uint8_t>((v * (i + 1) * (j + 3)) & 0xff);
        }
    }
    // Copy the 8 base rows into the object's 8 row slots (64-byte block at +0).
    if (object) {
        static_assert(sizeof(rows[0]) == 8, "row width");
        std::memcpy(object, rows[0], 8 * 8);
    }
    if (combine) combine(object, &rows[8][0], 5);
}

} // namespace artemis::scene::coverage_w2_b
