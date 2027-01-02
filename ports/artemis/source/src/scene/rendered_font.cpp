#include "font_provider.hpp"
#include "../host/platform.hpp"
#include "../host/png_metadata.hpp"
#include "../resources/resource_codec.hpp"

#include <stb_image.h>
#include <climits>
#include <cmath>
#include <cstring>

namespace artemis::scene {
namespace {
// These are ranges of packed codes, not the number of assigned characters.
// Holes inside a range still occupy directory entries. Version zero omits
// the full-width space; version three reserves entry zero for the FONT INI.
struct Range { unsigned first, last; };
constexpr Range legacy[] = {{0x21, 0x7e}, {0xa1, 0xdf}, {0x8140, 0x9ffc},
                            {0xe040, 0xeaa4}, {0xf040, 0xf9fc}};
constexpr Range unicodeBmp[] = {{0x21, 0x7e}, {0x80, 0xd7ff}, {0xe000, 0xffff}};

bool readEntry(const Bytes& data, std::size_t index, RenderedFont::Record& record) {
    if (data.size() < 4 || index >= (data.size() - 4) / 8) return false;
    const auto* slot = data.data() + 4 + index * 8;
    record.offset = res::loadLE32(slot);
    record.length = res::loadLE32(slot + 4);
    if (!record.offset && !record.length) return true; // empty slot, not a corrupt range
    return record.offset >= 4 + (index + 1) * 8 && record.offset <= data.size() &&
           record.length != 0 && record.length <= data.size() - record.offset;
}

bool findGlyph(const RenderedFont& font, std::uint32_t cp, RenderedFont::Record& record) {
    // Only a missing space can synthesize an advance. A malformed directory
    // entry for the same code must fail just like any other glyph.
    if (cp == ' ' || (cp == 0x3000 && font.version == 0)) return true;
    unsigned code = cp;
    if (!font.unicode && cp > 127) {
        const auto packed = shiftJisUnit(cp);
        if (!packed) return false;
        code = *packed;
    }
    const auto* ranges = font.unicode ? unicodeBmp : legacy;
    const auto count = font.unicode ? std::size(unicodeBmp) : std::size(legacy);
    std::size_t index = font.version == 3 ? 1 : 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto first = ranges[i].first + (font.version == 0 && i == 2 ? 1 : 0);
        if (code < first) return false;
        if (code <= ranges[i].last)
            return readEntry(font.source->bytes, index + code - first, record);
        index += ranges[i].last - first + 1;
    }
    return false;
}

class RenderedFonts final : public FontProvider {
    std::unordered_map<std::string, std::shared_ptr<FontFile>> files_;
public:
    FontOpen open(Resources& files, const std::string& path, const std::string&, float pixelHeight,
                  bool bold, FontFace& face, std::string&, std::string& error) override {
        if (path.size() < 4 || lowerAscii(path.substr(path.size() - 4)) != ".rft") return FontOpen::missing;
        auto it = files_.find(path);
        if (it == files_.end()) {
            if (!files.exists(path)) return FontOpen::missing;
            auto file = std::make_shared<FontFile>();
            file->path = path;
            if (!files.read(path, file->bytes, error)) {
                if (error.empty()) error = "cannot read rendered font " + path;
                return FontOpen::failed;
            }
            face.file = std::move(file);
        } else face.file = it->second;
        auto strike = std::make_unique<RenderedFont>();
        strike->source = face.file;
        strike->height = int(std::lround(pixelHeight));
        if (!strike->initialize(error)) {
            error += ": " + path;
            return FontOpen::failed;
        }
        files_.emplace(path, face.file);
        face.rendered = std::move(strike);
        face.bold = bold;
        face.pixelHeight = face.lineHeight = face.baseline = pixelHeight;
        trace("font", "rendered-strike", path, face.rendered->version);
        return FontOpen::ready;
    }
};
} // namespace

std::shared_ptr<FontProvider> renderedFonts() { return std::make_shared<RenderedFonts>(); }

bool RenderedFont::initialize(std::string& error) {
    const auto& data = source->bytes;
    if (data.size() < 4 || std::memcmp(data.data(), "rft", 3) || data[3] < '0' || data[3] > '3') {
        error = "invalid rendered font signature";
        return false;
    }
    version = data[3] - '0';
    color = version == 2;
    if (version == 3) {
        Record ini;
        if (!readEntry(data, 0, ini) || !ini.length || ini.length > 65536) {
            error = "invalid rendered font settings";
            return false;
        }
        std::string text(reinterpret_cast<const char*>(data.data() + ini.offset), ini.length);
        if (auto end = text.find('\0'); end != std::string::npos) text.resize(end);
        Fields settings;
        res::parseIniEntries(text, settings);
        unicode = settings["FONT.CHARSET"] == "UTF-8";
        color = decimalWord(settings["FONT.COLOR_32"]) != 0;
    } else if (!measure('A')) {
        error = "invalid rendered font probe glyph";
        return false;
    }
    return true;
}

const RenderedFont::Record* RenderedFont::measure(std::uint32_t cp) {
    if (auto it = records.find(cp); it != records.end()) return &it->second;
    Record record;
    if (!findGlyph(*this, cp, record)) return nullptr;
    if (!record.length) {
        if (cp == ' ') record.advance = (height + 1) / 2;
        else if (cp == 0x3000) record.advance = height;
        else return nullptr;
    } else {
        const auto* bytes = source->bytes.data() + record.offset;
        int channels = 0;
        image::PngComments metadata;
        std::string error;
        if (record.length > INT_MAX || !image::readPngMetadata(bytes, record.length, metadata, error) ||
            !stbi_info_from_memory(bytes, int(record.length), &record.width, &record.height, &channels) ||
            record.width < 1 || record.height < 1 || record.width > 2047 || record.height > 2047)
            return nullptr;
        record.advance = record.width;
    }
    return &records.emplace(cp, record).first->second;
}

bool RenderedFont::rasterize(std::uint32_t cp, Glyph& glyph, Bytes& rgba) {
    const auto* record = measure(cp);
    if (!record) return false;
    glyph.advance = record->advance;
    glyph.valid = true;
    if (!record->length) return true; // advance only
    int w = 0, h = 0, channels = 0;
    const auto* data = source->bytes.data() + record->offset;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(data, int(record->length), &w, &h, &channels, 4), stbi_image_free);
    if (!pixels || w != record->width || h != record->height) return false;
    glyph.w = w;
    glyph.h = h;
    glyph.yOff = -height;
    rgba.assign(pixels.get(), pixels.get() + std::size_t(w) * h * 4);
    if (!color) {
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            if (channels == 1 || channels == 3) rgba[i + 3] = rgba[i];
            rgba[i] = rgba[i + 1] = rgba[i + 2] = 255;
        }
    }
    return true;
}
} // namespace artemis::scene
