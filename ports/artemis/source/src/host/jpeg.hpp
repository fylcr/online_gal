#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace artemis::image {
struct PixelRelease { void operator()(std::uint8_t* pixels) const; };
using Pixels = std::unique_ptr<std::uint8_t, PixelRelease>;
enum class JpegFailure { none, image, mask };
struct JpegOptions {
    std::size_t maxPixels = 16384u * 16384u;
    JpegFailure* failure = nullptr;
    // Report the source plane, before libjpeg expands grayscale to RGB.
    bool* monochrome = nullptr;
};
// Encoded alpha is an optional second JPEG plane, not a scene mask. Never
// infer filenames or replace a colour component with coverage.
Pixels decodeJpeg(const std::uint8_t* data, std::size_t size, int& width, int& height,
                  const std::uint8_t* alpha = nullptr, std::size_t alphaSize = 0,
                  JpegOptions options = {});
// Input rows are bottom-up, tightly packed RGBA. JPEG has no alpha channel.
// On failure the caller retains its previous output.
bool encodeJpeg(const std::uint8_t* rgba, std::size_t size, int width, int height,
                int quality, std::vector<std::uint8_t>& output);
} // namespace artemis::image
