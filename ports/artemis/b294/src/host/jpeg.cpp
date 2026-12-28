#include "jpeg.hpp"

#include <array>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#ifdef ARTEMIS_DIAGNOSTICS
#include "diagnostics.hpp"
// Only the diagnostic player needs the callback types of the pinned IJG build.
#define JPEG_INTERNALS
#endif
#include <jpeglib.h>

namespace artemis::image {
namespace {

// The library's default fatal handler exits the process. Keep the jump inside
// one synchronous codec call, below all C++ owners and any async file I/O.
struct ErrorHandler : jpeg_error_mgr {
    std::jmp_buf recovery;
    static void fail(j_common_ptr context) {
        std::longjmp(static_cast<ErrorHandler*>(context->err)->recovery, 1);
    }
};

// Keep storage outside IJG's jump frame. A growing jpeg_mem_dest can free
// a previous buffer before publishing its replacement to the caller.
struct JpegOutput : jpeg_destination_mgr {
    std::array<JOCTET, 16384> chunk;
    std::vector<std::uint8_t> bytes;

    static JpegOutput& get(j_compress_ptr c) { return *static_cast<JpegOutput*>(c->dest); }
    static void reset(j_compress_ptr c) {
        auto& dest = get(c);
        dest.next_output_byte = dest.chunk.data();
        dest.free_in_buffer = dest.chunk.size();
    }
    static void flush(j_compress_ptr c) {
        auto& dest = get(c);
        const auto count = dest.chunk.size() - dest.free_in_buffer;
        dest.bytes.insert(dest.bytes.end(), dest.chunk.data(), dest.chunk.data() + count);
    }
    static boolean refill(j_compress_ptr c) {
        // When the entropy coder calls this, free_in_buffer is still its
        // saved pre-MCU value. Only term_destination sees a partial chunk.
        get(c).free_in_buffer = 0;
        flush(c);
        reset(c);
        return TRUE;
    }
    JpegOutput() {
        init_destination = reset;
        empty_output_buffer = refill;
        term_destination = flush;
    }
};

struct Encoder {
    jpeg_compress_struct info{};
    ErrorHandler errors{};
    JpegOutput destination;
    ~Encoder() { if (info.mem) jpeg_destroy_compress(&info); }

    bool write(const std::uint8_t* rgba, int width, int height, int quality) {
        info.err = jpeg_std_error(&errors);
        errors.error_exit = ErrorHandler::fail;
        if (setjmp(errors.recovery)) return false;
        jpeg_create_compress(&info);
        info.dest = &destination;
        info.image_width = width;
        info.image_height = height;
        info.input_components = 3;
        info.in_color_space = JCS_RGB;
        jpeg_set_defaults(&info);
        jpeg_set_quality(&info, quality, TRUE);
        jpeg_start_compress(&info, TRUE);
        auto rows = info.mem->alloc_sarray(reinterpret_cast<j_common_ptr>(&info), JPOOL_IMAGE,
                                           info.image_width * 3, 1);
        while (info.next_scanline < info.image_height) {
            const auto y = info.image_height - info.next_scanline - 1;
            const auto* src = rgba + std::size_t(y) * width * 4;
            for (int x = 0; x < width; ++x) {
                rows[0][3*x] = src[4*x];
                rows[0][3*x + 1] = src[4*x + 1];
                rows[0][3*x + 2] = src[4*x + 2];
            }
            if (jpeg_write_scanlines(&info, rows, 1) != 1) return false;
        }
        jpeg_finish_compress(&info);
        return !errors.num_warnings && !destination.bytes.empty();
    }
};

struct Decoder {
    jpeg_decompress_struct info{};
    ErrorHandler errors{};
    bool monochrome = false;
    ~Decoder() { if (info.mem) jpeg_destroy_decompress(&info); }

#ifdef ARTEMIS_DIAGNOSTICS
    // Observe the methods IJG actually calls, not just the options requested by
    // the client. Restore each slot before forwarding: the codec itself swaps
    // consume_input when it moves between marker and coefficient processing.
    decltype(jpeg_input_controller::start_input_pass) startPass;
    decltype(jpeg_input_controller::consume_input) readMarkers;
    decltype(jpeg_d_coef_controller::decompress_data) readBlocks;
    decltype(jpeg_d_post_controller::post_process_data) sampleRows;

    static Decoder& owner(j_decompress_ptr c) { return *static_cast<Decoder*>(c->client_data); }
    void observeStart() {
        info.client_data = this;
        startPass = info.inputctl->start_input_pass;
        info.inputctl->start_input_pass = [](j_decompress_ptr c) {
            c->inputctl->start_input_pass = owner(c).startPass;
            c->inputctl->start_input_pass(c);
            trace("jpeg", "start-scan", c->comps_in_scan == 1 ? "single" : "interleaved", c->blocks_in_MCU);
        };
    }

    void observeOutput() {
        readBlocks = info.coef->decompress_data;
        info.coef->decompress_data = [](j_decompress_ptr c, JSAMPIMAGE rows) {
            c->coef->decompress_data = owner(c).readBlocks;
            const int result = c->coef->decompress_data(c, rows);
            trace("jpeg", "first-imcu", c->coef->coef_arrays ? "buffered" : "one-pass", result);
            return result;
        };
        // Without quantization, start_pass_dpost copies the chosen upsampler
        // into the post controller. The main controller calls that copy.
        sampleRows = info.post->post_process_data;
        info.post->post_process_data = [](j_decompress_ptr c, JSAMPIMAGE input, JDIMENSION* in,
                                         JDIMENSION available, JSAMPARRAY output, JDIMENSION* out, JDIMENSION limit) {
            c->post->post_process_data = owner(c).sampleRows;
            const auto group = *in, row = *out;
            c->post->post_process_data(c, input, in, available, output, out, limit);
            const char* mode = c->cconvert ? "separate" : c->max_v_samp_factor == 2 ? "merged-2v" : "merged-1v";
            trace("jpeg", "input-groups", mode, *in - group);
            trace("jpeg", "output-rows", mode, *out - row);
        };
    }

    void observeFinish() {
        if (info.inputctl->eoi_reached || info.inputctl->has_multiple_scans) return;
        readMarkers = info.inputctl->consume_input;
        info.inputctl->consume_input = [](j_decompress_ptr c) {
            c->inputctl->consume_input = owner(c).readMarkers;
            const int result = c->inputctl->consume_input(c);
            trace("jpeg", "final-marker", c->inputctl->eoi_reached ? "eoi" : "pending", result);
            return result;
        };
    }
#endif

    bool read(const std::uint8_t* data, std::size_t size, std::size_t limit,
              Pixels& rgba, int& width, int& height, bool mask) {
        if (!data || size < 2 || data[0] != 0xff || data[1] != 0xd8) return false;
        info.err = jpeg_std_error(&errors);
        errors.error_exit = ErrorHandler::fail;
        if (setjmp(errors.recovery)) return false;
        jpeg_create_decompress(&info);
        jpeg_mem_src(&info, data, size);
        if (jpeg_read_header(&info, TRUE) != JPEG_HEADER_OK) return false;
        const auto w = info.image_width, h = info.image_height;
        if (!w || !h || w > 16384 || h > 16384 || w > limit / h) return false;
        if (mask && (info.num_components != 1 || int(w) != width || int(h) != height)) return false;
        if (info.num_components != 1 && info.num_components != 3) return false;

        monochrome = info.num_components == 1;
        info.out_color_space = mask ? JCS_GRAYSCALE : JCS_RGB;
        info.dct_method = JDCT_IFAST;
        info.do_fancy_upsampling = FALSE;
        info.quantize_colors = FALSE;
        info.dither_mode = JDITHER_NONE;
        info.two_pass_quantize = FALSE;
        info.desired_number_of_colors = 216;
#ifdef ARTEMIS_DIAGNOSTICS
        observeStart();
#endif
        if (!jpeg_start_decompress(&info) || info.output_width != w || info.output_height != h ||
            info.output_components != (mask ? 1 : 3)) return false;
#ifdef ARTEMIS_DIAGNOSTICS
        observeOutput();
#endif
        if (!mask) {
            rgba.reset(static_cast<std::uint8_t*>(std::malloc(std::size_t(w) * h * 4)));
            if (!rgba) return false;
            width = int(w);
            height = int(h);
        }
        auto rows = info.mem->alloc_sarray(reinterpret_cast<j_common_ptr>(&info), JPOOL_IMAGE,
                                           w * info.output_components, 1);
        while (info.output_scanline < h) {
            auto* out = rgba.get() + std::size_t(info.output_scanline) * w * 4;
            if (jpeg_read_scanlines(&info, rows, 1) != 1) return false;
            const auto* src = rows[0];
            if (mask) {
                for (unsigned x = 0; x < w; ++x) out[4*x + 3] = src[x];
            } else {
                for (unsigned x = 0; x < w; ++x) {
                    out[4*x] = src[3*x];
                    out[4*x + 1] = src[3*x + 1];
                    out[4*x + 2] = src[3*x + 2];
                    out[4*x + 3] = 255;
                }
            }
        }
#ifdef ARTEMIS_DIAGNOSTICS
        observeFinish();
#endif
        return jpeg_finish_decompress(&info) && !errors.num_warnings;
    }
};

} // namespace

bool encodeJpeg(const std::uint8_t* rgba, std::size_t size, int width, int height,
                int quality, std::vector<std::uint8_t>& output) {
    if (!rgba || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        size != std::size_t(width) * height * 4) return false;
    Encoder encoder;
    if (!encoder.write(rgba, width, height, quality)) return false;
    output.swap(encoder.destination.bytes);
    return true;
}

Pixels decodeJpeg(const std::uint8_t* data, std::size_t size, int& width, int& height,
                  const std::uint8_t* alpha, std::size_t alphaSize, JpegOptions options) {
    Pixels rgba;
    int w = 0, h = 0;
    if (options.failure) *options.failure = JpegFailure::image;
    bool monochrome;
    {
        Decoder decoder;
        if (!decoder.read(data, size, options.maxPixels, rgba, w, h, false)) return {};
        monochrome = decoder.monochrome;
    }
    if (alpha || alphaSize) {
        if (options.failure) *options.failure = JpegFailure::mask;
        if (!Decoder{}.read(alpha, alphaSize, options.maxPixels, rgba, w, h, true)) return {};
    }
    if (options.failure) *options.failure = JpegFailure::none;
    if (options.monochrome) *options.monochrome = monochrome && !alpha;
    width = w;
    height = h;
    return rgba;
}
} // namespace artemis::image
