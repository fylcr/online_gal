#include "scene_internal.hpp"

#include <GLES2/gl2.h>

namespace artemis::scene {

std::optional<PixelEdit> pixelEdit(const Command& cmd) {
    const auto mode = cmd.get("mode");
    if (mode == "negative") return PixelEdit::negative;
    if (mode == "gray") return PixelEdit::gray;
    if (mode == "sepia") return PixelEdit::sepia;
    return std::nullopt;
}

namespace {
// The file texture was uploaded as RGBA bytes. Read the texture directly,
// not the cropped, tinted, masked or transformed result of a scene draw.
constexpr std::size_t rgbaBytes = 4;

bool readSurface(const TextureRef& source, Bytes& pixels) {
    const auto count = std::uint64_t(source.width) * source.height;
    if (count > pixels.max_size() / rgbaBytes) return false;
    std::string error;
    const auto texture = source.textureId(error);
    if (!texture) return false;
    pixels.resize(static_cast<std::size_t>(count) * rgbaBytes);
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    if (!fbo) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    // No row flip: this is a texture-to-texture transfer, not a screen capture.
    if (complete) glReadPixels(0, 0, source.width, source.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    return textureTransferSucceeded() && complete;
}

void filterPixels(Bytes& pixels, PixelEdit edit) {
    // Original lyedit gray/sepia coefficients (B253). Keep the two f32
    // additions in order and truncate, rather than rounding as in a shader.
    constexpr float redWeight = 0x1.3215fcp-2f;
    constexpr float greenWeight = 0x1.2c5846p-1f;
    constexpr float blueWeight = 0x1.d4e6e2p-4f;
    constexpr unsigned sepiaRed = 240, sepiaGreen = 200, sepiaBlue = 145; // Q8 gains
    for (std::size_t i = 0; i < pixels.size(); i += rgbaBytes) {
        auto& r = pixels[i];
        auto& g = pixels[i + 1];
        auto& b = pixels[i + 2];
        if (edit == PixelEdit::negative) {
            r = static_cast<std::uint8_t>(~r);
            g = static_cast<std::uint8_t>(~g);
            b = static_cast<std::uint8_t>(~b);
            continue;
        }
        const float luma = blueWeight * b + (redWeight * r + greenWeight * g);
        if (edit == PixelEdit::gray) {
            r = g = b = static_cast<std::uint8_t>(static_cast<unsigned>(luma));
        } else {
            const auto tint = [luma](unsigned gain) {
                return static_cast<std::uint8_t>(static_cast<unsigned>(luma * gain) >> 8);
            };
            r = tint(sepiaRed);
            g = tint(sepiaGreen);
            b = tint(sepiaBlue);
        }
    }
}
} // namespace

ImageLease ImageCache::editedCopy(const TextureRef& source, PixelEdit edit) {
    if (!source.valid() || source.monochrome) return {};
    Bytes pixels;
    if (!readSurface(source, pixels)) return {};
    filterPixels(pixels, edit);

    // Account for the edited texture but never index it under the source
    // filename. The last lease destroys it instead of putting it in idle_.
    auto& entry = active_.emplace_front();
    entry.invalidated = true;
    auto& result = entry.ref;
    if (!uploadImageTexture(pixels.data(), source.width, source.height, result) ||
        !textureTransferSucceeded()) {
        if (result.id) glDeleteTextures(1, &result.id);
        active_.pop_front();
        return {};
    }
    result.privatePixels = true;
    result.hitAlpha = source.hitAlpha; // All three filters preserve alpha.
    used_ += imageBytes(result);
    return lease(active_.begin());
}

} // namespace artemis::scene
