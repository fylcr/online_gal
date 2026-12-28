// Wave-2 scene-render coverage helpers (batch b).
// Standalone C++17 models of original WASM functions in the scene-render
// module.  Only the standard library is used; no existing shared header or
// translation unit is modified.  Indirect/GL callees that the original
// reached through the Emscripten table are injected as std::function
// callbacks so callers can wire them later without changing this interface.
#pragma once

#include <cstdint>
#include <functional>

namespace artemis::scene::coverage_w2_b {

// --- 998 destroy_handle_release_and_free -----------------------------------
using ReleaseMaskFn = std::function<void(std::uint8_t*, std::uint8_t*, std::int32_t, std::int32_t)>;
using ClearBlockFn = std::function<void(std::uint8_t*, std::uint8_t*, std::int32_t)>;
using ReleaseMemFn = std::function<void(std::uint8_t*, std::uint8_t*)>;
void destroy_handle_release_and_free(std::uint8_t* object, std::uint8_t** handle_slot,
                                     const ReleaseMaskFn& release_mask,
                                     const ClearBlockFn& clear_block,
                                     const ReleaseMemFn& release_memory);

// --- 737 update_scale_from_fit_mode (partial) ------------------------------
using UpdateOutputCoordFn = std::function<void(std::uint8_t*, std::uint8_t*)>;
void update_scale_from_fit_mode(std::uint8_t* object, const std::int32_t* params,
                                const UpdateOutputCoordFn& update_coords);

// --- 1018 setup_scaled_texture_region (partial) ----------------------------
std::int32_t setup_scaled_texture_region(std::uint8_t* object);

// --- 1180 process_fit_mode_dispatch_or_scale_update (partial) --------------
std::int32_t process_fit_mode_dispatch_or_scale_update(
    std::uint8_t* object, std::uint8_t* params,
    const std::function<std::int32_t(std::uint8_t*, std::uint8_t*)>& dispatch);

// --- 1262 build_palette_lookup_block (partial) -----------------------------
void build_palette_lookup_block(std::uint8_t* object, std::uint8_t* palette,
                                std::uint8_t* target_block);

// --- 1264 build_256_byte_gradient_rows -------------------------------------
using AllocateRowsFn = std::function<std::uint8_t*(std::uint32_t, std::uint32_t)>;
void build_256_byte_gradient_rows(std::uint8_t* object, const AllocateRowsFn& allocate);

// --- 1287 compute_composite_weights_q16 (partial) --------------------------
std::int32_t compute_composite_weights_q16(std::uint8_t* object, std::int32_t input_count,
                                           const std::uint8_t* inputs);

// --- 1333 render_glyph_bitmap_recursive ------------------------------------
// (deferred: see remediation report)

// --- 1739 font_check_digit_advance_equal -----------------------------------
using CharmapGlyphFn = std::function<std::int32_t(std::uint8_t*, std::int32_t)>;
using GlyphAdvanceFn = std::function<std::int32_t(std::uint8_t*, std::int32_t)>;
void font_check_digit_advance_equal(std::uint8_t* object, std::uint8_t* face,
                                    const CharmapGlyphFn& charmap,
                                    const GlyphAdvanceFn& advance);

// --- 1902 webgl_async_render_state_update (partial) ------------------------
void webgl_async_render_state_update(std::uint8_t* object,
                                     const std::function<void(std::uint8_t*, std::int32_t)>& update_cb);

// --- 1922 render_lut_two_byte_write ----------------------------------------
void render_lut_two_byte_write(std::uint8_t* object, std::uint8_t* desc_holder,
                               const std::uint8_t* coeff, const std::uint8_t* offsets,
                               std::uint8_t* out_base);

// --- 1924 compute_six_vertex_table_coords (partial) ------------------------
void compute_six_vertex_table_coords(std::uint8_t* object, std::uint8_t* desc_holder,
                                     const std::uint8_t* coeff, const std::uint8_t* offsets,
                                     std::uint8_t* out_base);

// --- 1931 write_two_byte_texcoord_entry ------------------------------------
void write_two_byte_texcoord_entry(std::uint8_t* object, std::uint8_t* desc_holder,
                                   const std::uint8_t* coeff, const std::uint8_t* offsets,
                                   std::uint8_t* out_base);

// --- 1935 transform_block_to_lut_pixels (partial) --------------------------
void transform_block_to_lut_pixels(std::uint8_t* object, std::uint8_t* desc_holder,
                                   const std::uint8_t* coeff, const std::uint8_t* offsets,
                                   std::uint8_t* out_base);

// --- 1947 render_webgl_sample_9x9_block_from_lut (partial) -----------------
void render_webgl_sample_9x9_block_from_lut(std::uint8_t* object, std::uint8_t* desc_holder,
                                            const std::uint8_t* coeff, const std::uint8_t* offsets,
                                            std::uint8_t* out_base);

// --- 2003 scale_image_2x_nearest -------------------------------------------
void scale_image_2x_nearest(std::uint8_t* object, const std::uint8_t* const* src_rows,
                            std::uint8_t** dst_rows, std::int32_t dst_start_row);

// --- 2118 deinterleavePackedPixelsToPlanarRows -----------------------------
void deinterleave_packed_pixels_to_planar_rows(std::uint8_t* object,
                                               const std::uint8_t* const* src_rows,
                                               std::uint8_t* const* const* channel_rows,
                                               std::int32_t row_index, std::int32_t row_count);

// --- 2120 convertPackedRGBToPlanarYCoCg ------------------------------------
void convert_packed_rgb_to_planar_ycocg(std::uint8_t* object,
                                        const std::uint8_t* const* src_rows,
                                        std::uint8_t* const* const* channel_rows,
                                        std::int32_t row_index, std::int32_t row_count);

// --- 2203 asyncify_indexed_array_fill (partial) ----------------------------
using ClearWordsFn = std::function<void(std::uint8_t*, std::uint8_t*, std::int32_t)>;
using EvalElementFn = std::function<std::int32_t(std::int32_t)>;
std::int32_t asyncify_indexed_array_fill(std::uint8_t* object, std::int32_t flags,
                                         std::int32_t count, std::int32_t mode,
                                         std::uint8_t* out, const ClearWordsFn& clear_words,
                                         const EvalElementFn& evaluate);

// --- 2232 fixed_point_transform_x_coeff_0x122_0x124 ------------------------
std::int32_t fixed_point_transform_x_coeff_0x122_0x124(std::uint8_t* object,
                                                       std::int32_t value_a,
                                                       std::int32_t value_b);

// --- 2255 parse_flagged_32b_record_array (partial) -------------------------
using EnsureArrayCapacityFn = std::function<std::int32_t(std::uint8_t*, std::int32_t)>;
std::int32_t parse_flagged_32b_record_array(std::uint8_t* context, std::uint8_t* container,
                                            const EnsureArrayCapacityFn& ensure_capacity);

// --- 2335 check_size_and_apply_record_metrics -------------------------------
using ApplyMetricsFn = std::function<void(std::uint8_t*, std::int32_t)>;
std::int32_t check_size_and_apply_record_metrics(std::uint8_t* holder, const std::uint8_t* record,
                                                 const ApplyMetricsFn& apply);

// --- 3976 pfr_service_lookup -----------------------------------------------
using ServiceTableLookupFn = std::function<std::uint32_t(std::uint32_t, std::uint32_t)>;
std::uint32_t pfr_service_lookup(std::uint32_t name_ptr, const ServiceTableLookupFn& call_505);

// --- 4909 deserialize_two_encoded_fields_to_offsets_0x78_0x74 --------------
using DecodeEncodedFieldFn = std::function<std::int32_t(std::uint8_t*, const std::uint8_t*)>;
std::int32_t deserialize_two_encoded_fields_to_offsets_0x78_0x74(
    std::uint8_t* context, const DecodeEncodedFieldFn& decode);

// --- 750 render_release_resources_by_mask (partial) ------------------------
using ReleaseResourceFn = std::function<void(std::uint8_t*, std::int32_t, std::int32_t, std::int32_t)>;
void render_release_resources_by_mask(std::uint8_t* object, std::int32_t mask,
                                      std::int32_t item_index,
                                      const ReleaseResourceFn& release_callee);

// --- 1980 decodePacked13AndCombineRows (partial) ---------------------------
using CombineRowsFn = std::function<void(std::uint8_t*, const std::uint8_t*, std::int32_t)>;
void decode_packed_13_and_combine_rows(std::uint8_t* object, std::uint8_t* params,
                                       std::uint8_t* base_rows, const CombineRowsFn& combine);

} // namespace artemis::scene::coverage_w2_b
