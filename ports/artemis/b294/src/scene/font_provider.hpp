#pragma once

#include "scene_internal.hpp"

namespace artemis::scene {
// Only a provider miss permits another backend. An I/O or format error on
// a selected asset must not silently change the face or its metrics.
enum class FontOpen { ready, missing, failed };

struct FontProvider {
    virtual ~FontProvider() = default;
    virtual FontOpen open(Resources& files, const std::string& fontPath, const std::string& fallback,
                          float pixelHeight, bool bold, FontFace& face,
                          std::string& rejected, std::string& error) = 0;
};

// The character directory is independent of atlas residency. Measurement
// reads the dimensions but does not decompress a bitmap or allocate a page.
struct RenderedFont {
    struct Record {
        std::uint32_t offset = 0, length = 0;
        int width = 0, height = 0, advance = 0;
    };
    std::shared_ptr<const FontFile> source;
    std::unordered_map<std::uint32_t, Record> records;
    unsigned version = 0;
    bool unicode = false, color = false;
    int height = 0;

    bool initialize(std::string& error);
    const Record* measure(std::uint32_t cp);
    bool rasterize(std::uint32_t cp, Glyph& glyph, Bytes& rgba);
};

std::shared_ptr<FontProvider> renderedFonts();
} // namespace artemis::scene
