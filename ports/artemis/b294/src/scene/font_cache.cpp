#include "scene_internal.hpp"
#include "../resources/resource_codec.hpp"

#include <GLES2/gl2.h>
#include <stb_image.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace artemis::scene {
bool uploadFontTexture(const std::uint8_t* rgba, int w, int h, TextureRef& out) {
    return uploadTexture(rgba, w, h, out, false) && textureTransferSucceeded();
}

namespace {
// Preserve the flat index's existing sizing and metric limits for both formats.
constexpr std::uint32_t maxCachedFontSize = 65536;
constexpr float maxCachedMetric = 65536.0f;

// Native archives end in a directory of scopes followed by its byte offset.
// Font fields are all sequential, so no scope or field key changes the cursor.
// Check each table extent without allocating a map per scope.
bool validIndexDirectory(const Bytes& bytes, std::size_t start) {
    constexpr auto wordBytes = sizeof(std::uint32_t);
    constexpr auto fieldBytes = 2 * wordBytes; // field key and stream offset
    if (bytes.size() < wordBytes || start > bytes.size() - wordBytes) return false;
    const auto footer = bytes.size() - wordBytes;
    if (res::loadLE32(bytes.data() + footer) != start) return false;
    res::StreamReader directory(bytes.data() + start, footer - start);
    std::uint32_t scopes;
    // The reader creates its root separately. The saved scope list can be empty.
    if (!directory.readLE32(scopes)) return false;
    for (std::uint32_t i = 0; i < scopes; ++i) {
        std::uint32_t fields;
        if (!directory.skip(wordBytes) || !directory.readLE32(fields) ||
            fields > directory.remaining() / fieldBytes || !directory.skip(fields * fieldBytes))
            return false;
    }
    return directory.atEnd();
}

struct FontIndex {
    static constexpr std::size_t styleWords = 6;
    static constexpr std::size_t maxFaceBytes = 4096; // existing font cache limit
    std::uint32_t count = 0;
    res::StreamReader records; // borrows the index file for the duration of restoreFontCache

    // Find the end of the glyphs before any page I/O. A legacy flat index
    // ends there; its last float must never be mistaken for a footer.
    const char* open(const Bytes& data) {
        constexpr std::size_t maxGlyphs = 262144; // existing font cache limit
        constexpr auto wordBytes = sizeof(std::uint32_t);
        constexpr auto body = (1 + styleWords + 2 + 7) * wordBytes; // size, style, code point/page, metrics
        res::StreamReader scan(data);
        if (!scan.readLE32(count)) return "missing font cache count";
        if (count > maxGlyphs || count > scan.remaining() / (wordBytes + body))
            return "invalid font cache count";
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint32_t length;
            if (!scan.readLE32(length) || scan.remaining() < body) return "truncated font cache record";
            if (length > maxFaceBytes || !scan.skip(length + body)) return "invalid cached face name length";
        }
        if (!scan.atEnd() && !validIndexDirectory(data, scan.tell())) return "trailing font cache data";
        records = res::StreamReader(data.data() + wordBytes, scan.tell() - wordBytes);
        return nullptr;
    }
};

bool readMetric(res::ArchiveReader& input, float& value) {
    std::uint32_t bits;
    static_assert(sizeof(value) == sizeof(bits));
    if (!input.readU32(bits)) return false;
    std::memcpy(&value, &bits, sizeof(value));
    return std::isfinite(value) && std::abs(value) <= maxCachedMetric;
}

// The live scene owns its pages separately from the evictable image cache.
// A snapshot can outlive a cache replacement. The last index/character
// releases its page; the page table also retains unreferenced variants.
struct FontPage : TextureRef {
    ~FontPage() { if (id) glDeleteTextures(1, &id); }
};
struct PageSet : FontSurfaces {
    std::size_t pixelsLeft = 32 * 1024 * 1024;

    bool read(Resources& files, const std::string& dir, std::uint32_t id, std::string& error) {
        if (pages.count(id)) return true;
        const auto file = dir + std::to_string(id) + ".png";
        Bytes bytes;
        if (!files.read(file, bytes, error)) return false;
        int w = 0, h = 0, channels = 0;
        if (pages.size() >= 256 || bytes.empty() || bytes.size() > INT_MAX ||
            !stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels) ||
            w <= 0 || h <= 0 || w > 8192 || h > 8192 || std::size_t(w) * h > pixelsLeft) {
            error = "invalid or oversized font page: " + file;
            return false;
        }
        auto* rgba = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels, 4);
        if (!rgba) { error = "cannot decode font page: " + file; return false; }
        auto page = std::make_shared<FontPage>();
        const bool ok = uploadFontTexture(rgba, w, h, *page);
        stbi_image_free(rgba);
        if (!ok) { error = "cannot upload font page: " + file; return false; }
        pages.emplace(id, std::move(page));
        pixelsLeft -= std::size_t(w) * h;
        return true;
    }
};
} // namespace

std::string cacheFontKey(const std::string& family, int size) {
    auto name = lowerAscii(normalizeResourcePath(family));
    // Index records store the bare face name while ensureFont keys faces by
    // the resolved candidate path ("font/", "fonts/", "system/font/" or the
    // default font directory). Normalize both routes to the same basename.
    const auto slash = name.rfind('/');
    if (slash != std::string::npos) name.erase(0, slash + 1);
    if (name.size() > 4 && (name.substr(name.size() - 4) == ".otf" || name.substr(name.size() - 4) == ".ttf"))
        name.resize(name.size() - 4);
    return name + "#" + std::to_string(size);
}

void FontSurfaces::bindPages(FontFace& face) const {
    face.restored.reset();
    if (face.bold) return;
    const auto it = index.find(cacheFontKey(face.file->path, int(std::lround(face.pixelHeight))));
    if (it != index.end()) face.restored = it->second;
}

Reply restoreFontCache(SceneState& state, std::string path) {
    path = normalizeResourcePath(path);
    if (!path.empty() && path.back() != '/') path += '/';
    std::string error;
    Bytes bytes;
    if (!state.host->files().read(path + "index.dat", bytes, error)) return Reply::error(error);
    FontIndex index;
    if (const char* reason = index.open(bytes)) return Reply::error(reason);
    res::ArchiveLimits limits;
    limits.maxStringBytes = FontIndex::maxFaceBytes;
    res::ArchiveReader input(index.records, limits);
    PageSet staged;
    std::uint32_t matched = 0;
    for (std::uint32_t i = 0; i < index.count; ++i) {
        std::string family;
        if (!input.readString(family)) return Reply::error("invalid cached face name length");
        if (!family.empty() && !family.back()) family.pop_back();
        if (family.find('\0') != std::string::npos) return Reply::error("invalid cached face name");
        std::uint32_t size, cp, pageId;
        std::array<std::uint32_t, FontIndex::styleWords> style;
        if (!input.readU32(size)) return Reply::error("truncated font cache record");
        for (auto& value : style)
            if (!input.readU32(value)) return Reply::error("truncated font cache record");
        if (!input.readU32(cp) || !input.readU32(pageId)) return Reply::error("truncated font cache record");
        float xOff, yOff, advance, left, top, right, bottom;
        if (!readMetric(input, xOff) || !readMetric(input, yOff) || !readMetric(input, advance) ||
            !readMetric(input, left) || !readMetric(input, top) || !readMetric(input, right) || !readMetric(input, bottom))
            return Reply::error("invalid cached glyph metrics");
        if (!staged.read(state.host->files(), path, pageId, error)) return Reply::error(error);
        const auto page = staged.pages.at(pageId);
        if (left < 0 || top < 0 || right < left || bottom < top || right >= page->width || bottom >= page->height)
            return Reply::error("cached glyph outside font page");
        // This cache index contains plain glyphs only. Styled faces keep
        // their own rasterized metrics and must never bind this page.
        if (std::any_of(style.begin(), style.end(), [](auto v){ return v != 0; })) continue;
        if (!size || size > maxCachedFontSize || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            return Reply::error("invalid cached glyph key");
        auto& glyphs = staged.index[cacheFontKey(family, int(size))];
        if (!glyphs) glyphs = std::make_shared<GlyphPageIndex>();
        (*glyphs)[cp] = {page, int(left), int(top), int(right - left + 1), int(bottom - top + 1), xOff, yOff, advance};
        ++matched;
    }
    if (!index.records.atEnd()) return Reply::error("trailing font cache data");
    if (index.count && !matched) return Reply::error("no plain glyphs in font cache");
    auto& surfaces = *state.fontSurfaces;
    for (auto& pair : state.fonts) staged.bindPages(pair.second);
    auto result = reflowTextLayers(state);
    if (result.status != Status::ok) {
        for (auto& pair : state.fonts) surfaces.bindPages(pair.second);
        return result;
    }
    surfaces.index.swap(staged.index);
    surfaces.pages.swap(staged.pages);
    trace("text", "restore-font-cache", path, matched);
    trace("text", "font-cache-variants-skipped", path, index.count - matched);
    return Reply::ok("1");
}
} // namespace artemis::scene
