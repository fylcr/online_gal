#include "scene_internal.hpp"

#include <GLES2/gl2.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include "png_metadata.hpp"
#include "jpeg.hpp"

namespace artemis::scene {

Reply takeScreenshot(SceneState& state) {
    const auto& frame = state.host->frame();
    const int w = frame.width, h = frame.height;
    if (w <= 0 || h <= 0 || std::uint64_t(w) * h > 16777216)
        return Reply::error("invalid capture size");
    // The save menu opens between takess and savess. Snapshot the underlying
    // scene once, before any menu layers can replace the visual save point.
    if (!ensureInit(state)) return Reply::error("screenshot requires WebGL");
    // Render orders the pinned subtree locally. A capture must not
    // reorder the working page (including unrelated input handlers).
    renderScene(state, RenderPurpose::capture);
    if (!state.drawError.empty()) return Reply::error(state.drawError);
    Bytes pixels(w * h * 4);
    // Capture always uses the logical target, even at native resolution.
    glBindFramebuffer(GL_FRAMEBUFFER, state.stage.fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!textureTransferSucceeded()) return Reply::error("screenshot readback failed");
#ifdef ARTEMIS_DIAGNOSTICS
    // Observe the separate JPEG writer on a real readback. No script tag,
    // persistent write or replacement of the PNG screenshot path.
    Bytes preview;
    if (image::encodeJpeg(pixels.data(), pixels.size(), w, h, 90, preview)) {
        int pw = 0, ph = 0;
        auto decoded = image::decodeJpeg(preview.data(), preview.size(), pw, ph);
        if (decoded && pw == w && ph == h)
            trace("image", "jpeg-preview", {}, preview.size());
    }
#endif
    state.screenshot = std::move(pixels);
    state.screenshotWidth = w;
    state.screenshotHeight = h;
    trace("renderer", "takess", {}, frame.number);
    return Reply::ok();
}

static Reply writeCapture(SceneState& state, const Command& command, std::string file) {
    if (file.rfind("save/", 0) == 0) file.erase(0, 5);
    const bool unsafeName = file.size() <= 4 || file.size() > 255 ||
        file.find('/') != std::string::npos || file.find('\\') != std::string::npos ||
        std::any_of(file.begin(), file.end(), [](unsigned char c) { return c < 32 || c == 127; });
    if (unsafeName || lowerAscii(file.substr(file.size() - 4)) != ".png")
        return Reply::error("invalid screenshot name");
    // A save must never implicitly capture the menu over a missing snapshot.
    if (state.screenshot.empty())
        return Reply::error("takessタグを実行せずにsavessタグが実行されました。");
    const auto sw = state.screenshotWidth, sh = state.screenshotHeight;
    const auto w = command.number("width", sw), h = command.number("height", sh);
    if (!(w >= 1 && w <= 4096 && h >= 1 && h <= 4096) || sw <= 0 || sh <= 0 ||
        std::uint64_t(sw) * sh > 16777216) return Reply::error("invalid screenshot size");
    const int width = int(w), height = int(h);
    const std::uint64_t captureBytes = std::uint64_t(sw) * sh * 4;
    if (state.screenshot.size() != captureBytes) return Reply::error("invalid screenshot capture");
    const auto& pixels = state.screenshot;
    const std::uint64_t outputBytes = std::uint64_t(width) * height * 4;
    if (outputBytes > (64ull << 20)) return Reply::error("invalid screenshot size");
    Bytes rgba(static_cast<std::size_t>(outputBytes));
    for (int y = 0; y < height; ++y) {
        const int sy = sh - 1 - (2 * y + 1LL) * sh / (2 * height);
        for (int x = 0; x < width; ++x) {
            const int sx = (2 * x + 1LL) * sw / (2 * width);
            std::copy_n(pixels.data() + 4 * (sy * sw + sx), 4,
                        rgba.data() + 4 * (y * width + x));
        }
    }
    Bytes png;
    std::string error;
    const std::map<std::string, std::string> metadata;
    if (!image::encodePngRgbaWithMetadata(rgba.data(), width, height, metadata, png, error))
        return Reply::error(error.empty() ? "cannot encode screenshot" : error);
    if (!state.host->files().save(file, png, error)) return Reply::error(error);
    trace("renderer", "savess", file, png.size());
    return Reply::ok();
}

Reply saveScreenshot(SceneState& state, const Command& command) {
    // The surface key is the script's file argument, not the storage
    // basename. Only savess asks the cache to remove an idle surface.
    const auto key = normalizeResourcePath(command.get("file"));
    auto result = writeCapture(state, command, key);
    if (result.status == Status::ok) state.images.evictIdle(key);
    return result;
}

Reply saveLayer(SceneState& state, const Command& command) {
    const auto group = command.get("id", command.get("layer"));
    if (group.empty() || !findLayerConst(state, group)) return Reply::error("missing capture layer: " + group);
    // This is a separate capture. Keep an outstanding menu screenshot intact
    // and never feed this temporary group image to a running transition.
    struct Restore {
        SceneState& scene;
        Bytes pixels;
        int width, height;
        ~Restore() {
            scene.screenshot = std::move(pixels);
            scene.screenshotWidth = width;
            scene.screenshotHeight = height;
            scene.captureGroup.clear();
        }
    } restore{state, std::move(state.screenshot), state.screenshotWidth, state.screenshotHeight};
    state.captureGroup = group;
    auto result = takeScreenshot(state);
    if (result.status != Status::ok) return result;
    return writeCapture(state, command, normalizeResourcePath(command.get("file")));
}
} // namespace artemis::scene
