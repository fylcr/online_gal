// Font selection, rasterization, text layout and drawing.
#include "font_provider.hpp"

#include <GLES2/gl2.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_BITMAP_H

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <tuple>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace artemis::scene {
namespace {
constexpr int kInitialAtlasSize = 512;
constexpr int kMaxAtlasSize = 2048;
}

// The glyph slot and size are mutable. Only the backing bytes are shared.
struct FontRaster {
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    ~FontRaster() {
        if (face) FT_Done_Face(face);
        if (library) FT_Done_FreeType(library);
    }
    FT_Error open(const Bytes& bytes) {
        if (auto error = FT_Init_FreeType(&library)) return error;
        return FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face);
    }
    bool selectSize(float height) {
        if (FT_IS_SCALABLE(face)) {
            if (!face->units_per_EM || face->ascender <= face->descender) return false;
        } else {
            // WinFNT exposes an 8-bit character map, not a Unicode one. Let
            // the driver reject sizes other than an actual bitmap strike.
            if (!FT_HAS_FIXED_SIZES(face) || height != std::floor(height)) return false;
            if (!face->charmap && (face->num_charmaps != 1 || FT_Set_Charmap(face, face->charmaps[0]))) return false;
        }
        // The scalable request is a height-only cell in 26.6 pixels.
        // WinFNT instead requires an exact real-dimension strike match.
        FT_Size_RequestRec size{};
        size.type = FT_IS_SCALABLE(face) ? FT_SIZE_REQUEST_TYPE_CELL : FT_SIZE_REQUEST_TYPE_REAL_DIM;
        size.height = static_cast<FT_Long>(std::lround(64 * height));
        if (FT_Request_Size(face, &size)) return false;
        if (FT_IS_SCALABLE(face)) return true;
        const auto& metrics = face->size->metrics;
        return metrics.ascender >= 0 && metrics.ascender <= size.height &&
               metrics.descender == metrics.ascender - size.height;
    }
};

// FreeType advances are signed 26.6. The player discards the low six
// bits, including for negative advances, before positioning the next glyph.
static int pixelAdvance(FT_Pos value) {
    return static_cast<int>(value / 64 - (value % 64 < 0));
}

// Match FT_Load_Char: a face without a selected charmap (notably CID
// Type 1) takes a glyph ID directly. A miss in a real cmap still maps to 0.
static FT_UInt glyphIndexFor(FT_Face face, std::uint32_t codepoint) {
    return face->charmap ? FT_Get_Char_Index(face, codepoint) : static_cast<FT_UInt>(codepoint);
}

static bool loadGlyph(FT_Face face, FT_UInt index, bool bold, bool paint) {
    const auto flags = FT_LOAD_NO_HINTING | ((paint || bold) ? FT_LOAD_RENDER : 0);
    if (FT_Load_Glyph(face, index, flags)) return false;
    auto slot = face->glyph;
    if (!bold || !slot->bitmap.buffer || !slot->bitmap.width || !slot->bitmap.rows) return true;
    // Weight is applied to the rendered bitmap, not to the outline. Use
    // the face's actual scale rather than the rounded nominal ppem value.
    const auto em = FT_MulFix(face->units_per_EM, face->size->metrics.y_scale);
    const FT_Pos vertical = em / 24 / 64 * 64;
    const FT_Pos horizontal = std::max<FT_Pos>(64, vertical);
    if (FT_GlyphSlot_Own_Bitmap(slot) ||
        FT_Bitmap_Embolden(face->glyph->library, &slot->bitmap, horizontal, vertical)) return false;
    slot->bitmap_top += static_cast<int>(vertical / 64);
    if (slot->advance.x) slot->advance.x += horizontal;
    return true;
}

// A face can be measured, or draw entirely from imported pages, without
// ever allocating a writable texture. The last owner debits only storage
// that was actually published to GL, not the size of a pending resize.
struct GlyphAtlas {
    explicit GlyphAtlas(std::shared_ptr<FontSurfaces> owner) : surfaces(std::move(owner)) {}
    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;
    ~GlyphAtlas() {
        if (texture.id) glDeleteTextures(1, &texture.id);
        surfaces->atlasBytes -= residentBytes();
    }

    std::shared_ptr<FontSurfaces> surfaces;
    // A composed surface is specific to both the stroke geometry and ink.
    // Opacity and the display transform still belong to the draw.
    using Key = std::tuple<std::uint32_t, int, int, std::uint32_t, std::uint32_t, std::uint32_t>;
    std::map<Key, Glyph> glyphs;
    TextureRef texture;
    Bytes pixels;
    int size = 0;
    int cursorX = 0, cursorY = 0, rowHeight = 0;
    bool dirty = false;

    std::uint64_t residentBytes() const {
        return std::uint64_t(texture.width) * texture.height * 4;
    }
    void grow() {
        const int next = size ? std::min(kMaxAtlasSize, size * 2) : kInitialAtlasSize;
        Bytes expanded(std::size_t(next) * next * 4, 0);
        for (int row = 0; row < size; ++row)
            std::memcpy(expanded.data() + std::size_t(row) * next * 4,
                        pixels.data() + std::size_t(row) * size * 4, std::size_t(size) * 4);
        pixels.swap(expanded);
        size = next;
        dirty = true;
    }
    bool upload() {
        if (!dirty) return texture.id != 0;
        auto pending = texture;
        if (!uploadFontTexture(pixels.data(), size, size, pending)) {
            if (!texture.id && pending.id) glDeleteTextures(1, &pending.id);
            return false;
        }
        surfaces->atlasBytes -= residentBytes();
        texture = std::move(pending);
        surfaces->atlasBytes += residentBytes();
        dirty = false;
        trace("scene", "font_atlas_bytes", "", surfaces->atlasBytes);
        return true;
    }
};

FontFace::FontFace() = default;
FontFace::~FontFace() = default;
FontFace::FontFace(FontFace&&) noexcept = default;

static FT_Face fontInfo(const FontFace& face) {
    return face.raster ? face.raster->face : nullptr;
}

std::uint32_t decodeUtf8(const char*& p, const char* end) {
    if (!p || p >= end) return 0;
    const unsigned char lead = static_cast<unsigned char>(*p);
    if (lead < 0x80) { ++p; return lead; }
    int extra = 0;
    std::uint32_t cp = 0;
    std::uint32_t minimum = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        extra = 1; cp = lead & 0x1F; minimum = 0x80;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        extra = 2; cp = lead & 0x0F; minimum = 0x800;
        if (lead == 0xE0) lo = 0xA0;
        else if (lead == 0xED) hi = 0x9F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        extra = 3; cp = lead & 0x07; minimum = 0x10000;
        if (lead == 0xF0) lo = 0x90;
        else if (lead == 0xF4) hi = 0x8F;
    } else {
        ++p;
        return '?';
    }
    // Consume one maximal ill-formed subsequence so each invalid UTF-8
    // sequence becomes one replacement character instead of one per byte.
    int consumed = 1;
    for (int i = 1; i <= extra; ++i) {
        if (p + i >= end) { p += consumed; return '?'; }
        const unsigned char next = static_cast<unsigned char>(p[i]);
        const unsigned char boundLo = i == 1 ? lo : 0x80;
        const unsigned char boundHi = i == 1 ? hi : 0xBF;
        if (next < boundLo || next > boundHi) { p += consumed; return '?'; }
        cp = (cp << 6) | (next & 0x3F);
        ++consumed;
    }
    if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        p += consumed;
        return '?';
    }
    p += consumed;
    return cp;
}

std::vector<std::string> splitUtf8(const std::string& text) {
    std::vector<std::string> out;
    const char* p = text.data();
    const char* end = p + text.size();
    while (p < end) {
        const char* start = p;
        decodeUtf8(p, end);
        out.emplace_back(start, static_cast<std::size_t>(p - start));
    }
    return out;
}



std::string stripMarkup(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '<') {
            const std::size_t close = text.find('>', i + 1);
            if (close != std::string::npos) {
                const std::string tag = lowerAscii(text.substr(i + 1, close - i - 1));
                if (tag == "br" || tag == "br/" || tag == "br /") out.push_back('\n');
                i = close + 1;
                continue;
            }
        }
        out.push_back(text[i++]);
    }
    return out;
}

void parseTextMarkup(Layer& layer) {
    layer.richText.clear();
    const std::string raw = stripMarkup(layer.text);
    const std::vector<std::string> chars = splitUtf8(raw);
    TextEntry entry;
    entry.r = layer.colorR; entry.g = layer.colorG; entry.b = layer.colorB; entry.a = layer.colorA;
    entry.link = layer.openLink;
    for (const std::string& ch : chars) {
        if (ch == "\n") {
            if (!entry.text.empty()) { layer.richText.push_back(entry); entry.text.clear(); }
            TextEntry br;
            br.text = "\n";
            br.r = entry.r; br.g = entry.g; br.b = entry.b; br.a = entry.a;
            br.link = entry.link;
            layer.richText.push_back(br);
        } else {
            entry.text += ch;
        }
    }
    if (!entry.text.empty()) layer.richText.push_back(entry);
    if (layer.richText.empty() && !layer.text.empty()) {
        TextEntry e;
        e.text = stripMarkup(layer.text);
        layer.richText.push_back(e);
    }
}

std::string rasterKey(const std::string& family, float pixelHeight, bool bold) {
    return family + "#" + std::to_string(static_cast<int>(std::lround(pixelHeight))) + (bold ? ":bold" : "");
}

namespace {
constexpr std::uint32_t kAppleSingle = 0x00051600;
constexpr std::uint32_t kAppleDouble = 0x00051607;

// FT_New_Memory_Face can open a resource map, but unlike the pathname
// API it doesn't probe AppleSingle/Double directories or sibling files.
bool fontPayload(FontFile& file, bool requireDouble) {
    auto& bytes = file.bytes;
    const auto word = [&](std::size_t at) {
        return (std::uint32_t(bytes[at]) << 24) | (std::uint32_t(bytes[at + 1]) << 16) |
               (std::uint32_t(bytes[at + 2]) << 8) | bytes[at + 3];
    };
    if (bytes.size() < 4) return false;
    const auto magic = word(0);
    file.appleDouble = magic == kAppleDouble;
    if (requireDouble && !file.appleDouble) return false;
    if (magic != kAppleSingle && magic != kAppleDouble) return true;
    constexpr std::size_t header = 26, entry = 12;
    if (bytes.size() < header) return false;
    const std::size_t count = (bytes[24] << 8) | bytes[25];
    if (count > (bytes.size() - header) / entry) return false;
    const auto tableEnd = header + count * entry;
    for (std::size_t at = header; at < tableEnd; at += entry) {
        if (word(at) != 2) continue; // resource fork, not data fork
        const std::size_t start = word(at + 4), length = word(at + 8);
        if (start < tableEnd || start > bytes.size() || length < 16 || length > bytes.size() - start)
            return false;
        // The entry is a resource map, not an arbitrary standalone face.
        // Bound both regions before letting FreeType follow map references.
        const auto data = word(start), map = word(start + 4);
        if (data < 16 || map < 16 || data > length || map > length ||
            word(start + 8) > length - data || word(start + 12) > length - map) return false;
        std::memmove(bytes.data(), bytes.data() + start, length);
        bytes.resize(length);
        return true;
    }
    return false;
}

struct FontSource {
    std::string path;
    bool requireDouble = false;
};

std::vector<FontSource> fontSources(const std::string& path, const std::string& fallback) {
    std::vector<FontSource> sources;
    auto add = [&](const std::string& name, bool requireDouble = false) {
        if (name.empty()) return;
        for (const auto& src : sources) if (src.path == name) return;
        sources.push_back({name, requireDouble});
    };
    add(path);
    add("system/font/" + path);
    add("font/" + path);
    add("fonts/" + path);
    add(pathWithDirectory(fallback, path));
    const auto normalCount = sources.size();
    for (std::size_t i = 0; i < normalCount; ++i) {
        const auto base = sources[i].path;
        if (base.rfind("save/", 0) == 0) continue;
        const auto leaf = base.find_last_of('/') + 1;
        if (leaf == base.size()) continue;
        const auto dir = base.substr(0, leaf), file = base.substr(leaf);
        add(dir + "._" + file, true);
        add(base + "/..namedfork/rsrc");
        add(base + "/rsrc");
        add(dir + "resource.frk/" + file);
        add(dir + ".resource/" + file);
        add(dir + "%" + file, true);
        add(dir + ".AppleDouble/" + file, true);
    }
    return sources;
}
} // namespace

class FreeTypeFonts final : public FontProvider {
    std::unordered_map<std::string, std::shared_ptr<FontFile>> files_;
public:
    FontOpen open(Resources& files, const std::string& fontPath, const std::string& fallback,
                  float pixelHeight, bool bold, FontFace& face,
                  std::string& rejected, std::string& error) override;
};

FontOpen FreeTypeFonts::open(Resources& files, const std::string& fontPath, const std::string& fallback,
                             float pixelHeight, bool bold, FontFace& face,
                             std::string& rejected, std::string& error) {
    std::shared_ptr<FontFile> file;
    for (const auto& source : fontSources(fontPath, fallback)) {
        const auto& candidate = source.path;
        const auto cached = files_.find(candidate);
        if (cached != files_.end()) {
            if (source.requireDouble && !cached->second->appleDouble) continue;
            file = cached->second;
        } else {
            if (!files.exists(candidate)) continue;
            file = std::make_shared<FontFile>();
            file->path = candidate;
            auto& data = file->bytes;
            if (!files.read(candidate, data, error)) {
                if (error.empty()) error = "cannot read font " + candidate;
                return FontOpen::failed;
            }
            if (data.size() > static_cast<std::size_t>(INT_MAX) || !fontPayload(*file, source.requireDouble)) {
                if (rejected.empty()) rejected = candidate;
                file.reset();
                continue;
            }
        }
        face.file = file;
        face.raster = std::make_unique<FontRaster>();
        const auto status = face.raster->open(file->bytes);
        if (!status) break;
        if (status == FT_Err_Out_Of_Memory || !face.raster->library) {
            error = "cannot initialize font " + candidate;
            trace("scene", "font_init_failed", candidate, status);
            return FontOpen::failed;
        }
        face.raster.reset();
        face.file.reset();
        file.reset();
        if (rejected.empty()) rejected = candidate;
    }
    if (!file) return FontOpen::missing;
    const auto& chosen = file->path;
    if (!face.raster->selectSize(pixelHeight)) {
        // This provider already opened the face. A bad strike must report
        // that face, not a previous candidate or a provider miss.
        error = "cannot initialize font " + chosen;
        trace("scene", "font_init_failed", chosen, 0);
        return FontOpen::failed;
    }
    files_.emplace(chosen, file);
    auto* info = fontInfo(face);
#ifdef ARTEMIS_DIAGNOSTICS
    // Inspect the selected face, not the requested alias. Reading the public
    // fields does not request another service or select a different charmap.
    trace("font", "family", info->family_name ? info->family_name : "", info->num_glyphs);
    trace("font", "style", info->style_name ? info->style_name : "", info->units_per_EM);
#endif
    face.bold = bold;
    face.pixelHeight = pixelHeight;
    const auto& metrics = info->size->metrics;
    if (FT_IS_SCALABLE(info)) {
        // The baseline uses the rounded y_ppem, not the requested height
        // or FreeType's ceiling-rounded metrics.ascender.
        face.baseline = int(metrics.y_ppem) * info->ascender / info->units_per_EM;
        face.lineHeight = pixelHeight * info->height / (info->ascender - info->descender);
    } else {
        face.baseline = metrics.ascender / 64.f;
        face.lineHeight = std::max(metrics.height, metrics.ascender - metrics.descender) / 64.f;
    }
    return FontOpen::ready;
}

struct FontRenderer {
    using Providers = std::vector<std::shared_ptr<FontProvider>>;
    const Providers providers;
    const std::shared_ptr<FontSurfaces> surfaces;

    FontRenderer(const Providers& sources, const std::shared_ptr<FontSurfaces>& textures)
        : providers(sources), surfaces(textures) {}

    bool load(SceneState& state, const std::string& key, const std::string& fontPath,
              float pixelHeight, bool bold, std::string& error) const {
        std::string rejected;
        for (const auto& provider : providers) {
            FontFace face;
            const auto result = provider->open(state.host->files(), fontPath, state.defaultFont,
                                               pixelHeight, bold, face, rejected, error);
            if (result == FontOpen::failed) return false;
            if (result == FontOpen::missing) continue;
            face.family = key;
            surfaces->bindPages(face);
            face.atlas = std::make_unique<GlyphAtlas>(surfaces);
            const auto loaded = state.fonts.emplace(key, std::move(face)).first;
            trace("scene", "font_loaded", loaded->second.file->path, static_cast<std::int64_t>(pixelHeight));
            return true;
        }
        error = rejected.empty() ? "cannot read font " + fontPath : "cannot initialize font " + rejected;
        trace("scene", rejected.empty() ? "font_read_failed" : "font_init_failed",
              rejected.empty() ? fontPath : rejected, 0);
        return false;
    }
};

bool ensureFont(SceneState& state, const std::string& name, float pixelHeight, bool bold, std::string& error) {
    if (!std::isfinite(pixelHeight) || pixelHeight > kMaxAtlasSize) {
        error = "invalid font height";
        return false;
    }
    if (pixelHeight < 1.0f) pixelHeight = 16.0f;
    const std::string key = rasterKey(name, pixelHeight, bold);
    auto found = state.fonts.find(key);
    if (found != state.fonts.end()) return true;
    std::string fontPath = normalizeResourcePath(name);
    if (fontPath.empty()) fontPath = state.defaultFont;
    if (fontPath.empty()) {
        error = "no font face configured";
        return false;
    }
    if (!state.fontRenderer) {
        // Restored glyph pages supplement a face; they cannot open one.
        FontRenderer::Providers sources{renderedFonts(), std::make_shared<FreeTypeFonts>()};
        state.fontRenderer = std::make_shared<FontRenderer>(sources, state.fontSurfaces);
    }
    return state.fontRenderer->load(state, key, fontPath, pixelHeight, bold, error);
}

static const CachedGlyph* restoredGlyph(const FontFace& face, std::uint32_t cp, int decoration) {
    if (!face.restored) return nullptr;
    const auto it = face.restored->find(cp);
    if (it == face.restored->end()) return nullptr;
    // Imported pages contain only plain glyphs. A decorated native run
    // must measure and paint the same styled glyph, even on a partial hit.
    // Rendered fonts and missing native glyphs still need the page.
    if (const auto info = fontInfo(face); decoration && info && info->num_glyphs > 0) {
        const auto index = glyphIndexFor(info, cp);
        if (index && index < static_cast<FT_UInt>(info->num_glyphs)) return nullptr;
    }
    return &it->second;
}

namespace {
struct GlyphPaint {
    int outline, shadow;
    TextLink::Ink ink;
};

TextLink::Ink normalInk(const TextEntry& entry) {
    return {(std::uint32_t(entry.r) << 16) | (entry.g << 8) | entry.b,
            entry.shadowColor, entry.outlineColor};
}

GlyphPaint surfacePaint(const FontFace& face, const TextEntry& entry, float scale, bool ruby,
                        const TextLink::Ink& ink) {
    const int outline = ruby ? entry.spacing.rubyOutline : entry.outline;
    const int shadow = ruby ? entry.spacing.rubyShadow : entry.shadow;
    // Imported surfaces and scaled readings do not have a native-sized
    // coverage mask here. Keep those on the independent offset path.
    if (face.rendered || scale != 1 || outline <= 0 || shadow < 0) return {};
    return {outline, shadow, ink};
}

// Compose straight RGBA before filtering or applying character opacity.
// Nonzero coverage mixes the face and stroke colors on an opaque pixel;
// outside the face the strongest sample in the square supplies stroke alpha.
void outlineGlyph(const FT_Bitmap& bitmap, const GlyphPaint& paint, Glyph& glyph, Bytes& rgba) {
    const int radius = paint.outline, shift = paint.shadow;
    const int width = glyph.w + 2 * radius + shift, height = glyph.h + 2 * radius + shift;
    rgba.resize(std::size_t(width) * height * 4);
    const std::ptrdiff_t pitch = bitmap.pitch;
    const auto* top = bitmap.buffer - (glyph.h - 1) * std::min<std::ptrdiff_t>(pitch, 0);
    auto sample = [&](int x, int y) -> std::uint8_t {
        if (x < 0 || x >= glyph.w || y < 0 || y >= glyph.h) return 0;
        const auto* row = top + y * pitch;
        if (bitmap.pixel_mode == FT_PIXEL_MODE_MONO)
            return row[x / 8] & (0x80 >> (x % 8)) ? 255 : 0;
        return row[x];
    };
    auto channel = [](std::uint32_t rgb, int i) { return float((rgb >> (16 - i * 8)) & 255); };
    auto pixel = [&](int x, int y) { return rgba.data() + (std::size_t(y) * width + x) * 4; };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto* dst = pixel(x, y);
            const float coverage = sample(x - radius, y - radius) / 255.f;
            for (int i = 0; i < 3; ++i)
                dst[i] = static_cast<std::uint8_t>(channel(paint.ink.outline, i) * (1 - coverage) +
                                                   channel(paint.ink.body, i) * coverage);
            if (coverage > 0) {
                dst[3] = 255;
            } else {
                std::uint8_t edge = 0;
                for (int sy = std::max(0, y - radius * 2); sy <= y && sy < glyph.h; ++sy)
                    for (int sx = std::max(0, x - radius * 2); sx <= x && sx < glyph.w; ++sx)
                        edge = std::max(edge, sample(sx, sy));
                dst[3] = edge;
            }
        }
    }
    // Read the pre-shadow alpha bottom-up so the shadow never casts itself.
    if (shift > 0) {
        for (int y = height - 1; y >= shift; --y) {
            for (int x = shift; x < width; ++x) {
                auto* dst = pixel(x, y);
                const auto mask = pixel(x - shift, y - shift)[3];
                if (!mask || dst[3] == 255) continue;
                const float back = mask / 255.f, front = dst[3] / 255.f;
                const float alpha = front + back * (1 - front);
                for (int i = 0; i < 3; ++i) {
                    const float color = (back * channel(paint.ink.shadow, i) * (1 - front) +
                                         front * dst[i]) / alpha;
                    dst[i] = static_cast<std::uint8_t>(std::min(255.f, color));
                }
                dst[3] = static_cast<std::uint8_t>(alpha * 255.f);
            }
        }
    }
    glyph.w = width;
    glyph.h = height;
    glyph.composed = true;
}
} // namespace

static bool ensureGlyph(FontFace& face, std::uint32_t codepoint, const GlyphPaint& paint, Glyph& out) {
    auto& atlas = *face.atlas;
    const GlyphAtlas::Key key{codepoint, paint.outline, paint.shadow, paint.ink.body,
                              paint.ink.shadow, paint.ink.outline};
    auto it = atlas.glyphs.find(key);
    if (it != atlas.glyphs.end()) { out = it->second; return true; }
    Glyph g;
    FT_Bitmap bitmap{};
    Bytes rgba;
    if (face.rendered) {
        if (!face.rendered->rasterize(codepoint, g, rgba)) {
            trace("scene", "font_render_failed", face.family, codepoint);
            return false;
        }
    } else {
        auto* info = fontInfo(face);
        if (!info) return false;
        const auto glyphIndex = glyphIndexFor(info, codepoint);
        if (!loadGlyph(info, glyphIndex, face.bold, true) || info->glyph->format != FT_GLYPH_FORMAT_BITMAP) {
            trace("scene", "font_render_failed", face.family, codepoint);
            return false;
        }
        const auto& slot = *info->glyph;
        bitmap = slot.bitmap;
        if (bitmap.width > INT_MAX - 1 || bitmap.rows > INT_MAX - 1) return false;
        g.advance = pixelAdvance(slot.advance.x);
        g.w = static_cast<int>(bitmap.width);
        g.h = static_cast<int>(bitmap.rows);
        g.xOff = slot.bitmap_left;
        g.yOff = -slot.bitmap_top;
        g.valid = glyphIndex != 0 || (g.w > 0 && g.h > 0);
    }
    if (g.w <= 0 || g.h <= 0) {
        atlas.glyphs.emplace(key, g);
        out = g;
        return true;
    }
    if (g.w + 1 > kMaxAtlasSize || g.h + 1 > kMaxAtlasSize) {
        g.valid = false;
        if (!face.warnedGlyphTooLarge) {
            face.warnedGlyphTooLarge = true;
            trace("scene", "font_glyph_too_large", face.family, g.w);
        }
        auto inserted = atlas.glyphs.emplace(key, g);
        out = inserted.first->second;
        return true;
    }
    const bool mono = bitmap.pixel_mode == FT_PIXEL_MODE_MONO;
    const std::ptrdiff_t pitch = bitmap.pitch;
    if (!face.rendered) {
        if (!bitmap.buffer || (!mono && bitmap.pixel_mode != FT_PIXEL_MODE_GRAY)) return false;
        const int rowBytes = mono ? (g.w + 7) / 8 : g.w;
        if (pitch > -rowBytes && pitch < rowBytes) return false;
    }
    const int padding = 2 * paint.outline + paint.shadow;
    if (paint.outline && std::max(g.w, g.h) + padding < kMaxAtlasSize)
        outlineGlyph(bitmap, paint, g, rgba);
    while (g.w + 1 > atlas.size || g.h + 1 > atlas.size) atlas.grow();
    if (atlas.cursorX + g.w + 1 > atlas.size) {
        atlas.cursorX = 0;
        atlas.cursorY += atlas.rowHeight + 1;
        atlas.rowHeight = 0;
    }
    while (atlas.cursorY + g.h + 1 > atlas.size) {
        if (atlas.size < kMaxAtlasSize) {
            atlas.grow();
        } else {
            std::fill(atlas.pixels.begin(), atlas.pixels.end(), 0);
            atlas.cursorX = atlas.cursorY = atlas.rowHeight = 0;
            atlas.glyphs.clear();
            trace("scene", "font_atlas_reset", face.family, atlas.size);
        }
    }
    g.x = atlas.cursorX;
    g.y = atlas.cursorY;
    // FreeType's negative pitch stores the bottom row first.
    const auto* scan = bitmap.buffer;
    if (!g.composed && pitch < 0) scan -= (g.h - 1) * pitch;
    for (int row = 0; row < g.h; ++row) {
        if (face.rendered || g.composed) {
            const auto dest = (static_cast<std::size_t>(g.y + row) * atlas.size + g.x) * 4;
            const auto stride = std::size_t(g.w) * 4;
            std::memcpy(atlas.pixels.data() + dest, rgba.data() + row * stride, stride);
            continue;
        }
        const auto* line = scan + row * pitch;
        for (int col = 0; col < g.w; ++col) {
            const std::uint8_t a = mono ? ((line[col / 8] & (0x80 >> (col % 8))) ? 255 : 0) : line[col];
            const std::size_t idx = (static_cast<std::size_t>(g.y + row) * atlas.size + (g.x + col)) * 4;
            atlas.pixels[idx + 0] = 255;
            atlas.pixels[idx + 1] = 255;
            atlas.pixels[idx + 2] = 255;
            atlas.pixels[idx + 3] = a;
        }
    }
    atlas.cursorX += g.w + 1;
    atlas.rowHeight = std::max(atlas.rowHeight, g.h);
    atlas.dirty = true;
    auto inserted = atlas.glyphs.emplace(key, g);
    out = inserted.first->second;
    return true;
}

static float advanceFor(FontFace& face, std::uint32_t cp, std::uint32_t prev, const CachedGlyph* cached) {
    if (cached) return cached->advance;
    if (face.rendered) {
        // Cross-run lookahead can precede validation of the following run.
        const auto* record = face.rendered->measure(cp);
        return record ? record->advance : 0;
    }
    auto* info = fontInfo(face);
    if (!info) return face.pixelHeight * 0.5f;
    const auto index = glyphIndexFor(info, cp);
    auto it = face.advances.find(cp);
    if (it == face.advances.end()) {
        if (!loadGlyph(info, index, face.bold, false)) return face.pixelHeight * 0.5f;
        it = face.advances.emplace(cp, pixelAdvance(info->glyph->advance.x)).first;
    }
    FT_Vector adjust{};
    if (prev && FT_HAS_KERNING(info))
        FT_Get_Kerning(info, glyphIndexFor(info, prev), index, FT_KERNING_DEFAULT, &adjust);
    return it->second + adjust.x / 64.f;
}

namespace {
// Keep atlas metrics independent of style. A zero-advance character does
// not acquire a step just because the surrounding run has extra spacing.
float textStep(float advance, float scale, float spacing) {
    return advance > 0 ? advance * scale + spacing : 0.f;
}

float bodyStep(FontFace& face, std::uint32_t cp, std::uint32_t prev, const TextEntry& entry) {
    const auto padding = entry.bodyPadding();
    const auto* cached = restoredGlyph(face, cp, padding);
    return textStep(advanceFor(face, cp, prev, cached), 1.f, padding + entry.spacing.body);
}

// A continuation uses the last accepted pen position. Keep the float
// queue independent of the closing character's representation.
class IndentStops {
    std::deque<float> positions;
    std::deque<std::string> closers;
public:
    bool empty() const { return positions.empty(); }
    std::size_t size() const { return positions.size(); }
    float continuation() const { return positions.back(); }
    void push(const std::string& close, float x) {
        positions.push_back(x);
        closers.push_back(close);
    }
    void pop() {
        closers.pop_back();
        positions.pop_back();
    }
    void closeIfMatched(std::string_view token) {
        if (!empty() && std::string_view(closers.back()) == token) pop();
    }
    void unindent(int count) {
        if (count < 0) {
            // A full reset recenters both libc++ deques for the next opener.
            // A counted pop, even down to zero, keeps the existing front.
            closers.clear();
            positions.clear();
            return;
        }
        while (count > 0 && !empty()) {
            pop();
            --count;
        }
    }
};

using BreakSet = std::unordered_set<std::uint32_t>;

BreakSet breakSet(std::string_view text) {
    BreakSet result;
    const char* p = text.data();
    const char* end = p + text.size();
    while (p < end) result.insert(decodeUtf8(p, end));
    return result;
}
} // namespace

PunctuationRules::PunctuationRules(std::string_view start, std::string_view end)
    : head(breakSet(start)), foot(breakSet(end)) {}

namespace {
// Commit metrics and the line tree together. A missing face must not publish
// a partial line list to hit testing, history capture or the next dispatch.
struct TextLayout {
    std::vector<TextLayoutLine> lines;
    std::size_t characters = 0, indentDepth = 0;
    float lineWidth = 0, width = 0, height = 0;

    void install(Layer& layer) && {
        layer.layout = std::move(lines);
        layer.characterCount = characters;
        layer.indentDepth = indentDepth;
        layer.lineWidth = lineWidth;
        layer.originW = width;
        layer.originH = height;
        if (layer.fitTextWidth || layer.w <= 0) layer.w = width;
        if (layer.fitTextHeight || layer.h <= 0) layer.h = height;
    }
};

// Kerning depends on the final line boundary. Materialize only after the
// hanging/punctuation pass has finished moving blocks between lines.
Reply buildCharacters(SceneState& state, TextLayoutLine& line, std::size_t& next) {
    FontFace* previous = nullptr;
    std::uint32_t last = 0;
    for (auto& block : line.entries) {
        auto& face = state.fonts.at(block.faceKey);
        block.firstCharacter = next;
        auto build = [&](const std::string& text, std::vector<TextCharacter>& row,
                         std::uint32_t& prev, bool ruby) {
            const float scale = ruby ? block.rubyScale() : 1.f;
            const float gap = ruby ? block.rubyGap : block.bodyGap;
            const float spacing = ruby ? block.spacing.ruby : block.spacing.body;
            const int padding = ruby ? block.spacing.rubyPadding() : block.bodyPadding();
            const auto paint = surfacePaint(face, block, scale, ruby, normalInk(block));
            const auto* p = text.data();
            const auto* end = p + text.size();
            float local = gap;
            while (p < end) {
                const auto cp = decodeUtf8(p, end);
                if (cp == '\r' || cp == '\n') continue;
                const auto* cached = restoredGlyph(face, cp, padding);
                // A print can be cleared before the next draw. It still reserves
                // its glyphs in order, but eviction can invalidate their UVs.
                Glyph glyph;
                if (!cached && !ensureGlyph(face, cp, paint, glyph))
                    return Reply::error("cannot rasterize glyph " + std::to_string(cp) +
                                        " in " + face.family);
                const float advance = advanceFor(face, cp, 0, cached);
                const float adjusted = prev ? advanceFor(face, cp, prev, cached) : advance;
                const float width = advance > 0 ? std::ceil(advance * scale) + padding : 0.f;
                TextCharacter cell{cp, local + (adjusted - advance) * scale, width};
                if (cached) cell.cached = std::shared_ptr<const CachedGlyph>(face.restored, cached);
                row.push_back(std::move(cell));
                local += gap + textStep(adjusted, scale, padding + spacing);
                prev = cp;
            }
            next += row.size();
            return Reply::ok();
        };
        if (previous != &face) last = 0;
        auto body = build(block.text, block.body, last, false);
        if (body.status != Status::ok) return body;
        if (!block.ruby.empty()) {
            std::uint32_t reading = 0;
            auto ruby = build(block.ruby, block.annotation, reading, true);
            if (ruby.status != Status::ok) return ruby;
        }
        previous = &face;
    }
    return Reply::ok();
}

// Read the suffix backwards, but transfer whole blocks in reading order.
// The queue only borrows entries. Finish its allocations before moving any
// block, and drain it before shortening the source or rebuilding either line.
std::vector<TextBlock> takeWrapPrefix(TextLayoutLine& line, bool avoidClosingMark) {
    auto& blocks = line.entries;
    std::deque<TextBlock*> pending;
    for (auto end = blocks.size(); end > 1; --end) {
        auto& tail = blocks[end - 1];
        if (!tail.keepWithNext) break;
        pending.push_front(&tail);
    }

    std::vector<TextBlock> prefix;
    if (pending.empty()) {
        // A closing mark only needs a predecessor if no opener moved with it.
        if (avoidClosingMark && blocks.size() > 1) {
            prefix.push_back(std::move(blocks.back()));
            blocks.pop_back();
        }
        return prefix;
    }
    prefix.reserve(pending.size());
    for (auto* block : pending) prefix.push_back(std::move(*block));
    pending.clear();
    blocks.erase(blocks.end() - prefix.size(), blocks.end());
    return prefix;
}

Reply typeset(SceneState& state, const Layer& layer, float maxWidth, TextLayout& result) {
    const auto& family = layer.fontFamily.empty() ? state.defaultFont : layer.fontFamily;
    const float defaultSize = layer.fontSize > 0 ? layer.fontSize : 24.f;
    const auto defaultKey = rasterKey(family, defaultSize, layer.fontBold);
    FontFace* face = nullptr;
    TextLayoutLine line;
    float cursorX = 0.0f;
    std::uint32_t prev = 0;
    // Each empty set restores its own default, including on a new text layer.
    static const auto defaultHead = breakSet("!?%)]},.:;、。，．・：；！？」』）｝〕］】");
    static const auto defaultFoot = breakSet("([{「『（｛〔［【");
    bool afterHardBreak = false;
    IndentStops stops;
    std::size_t physicalCount = 0, logicalCount = 0;
    const auto parts = breakSet(layer.wordParts);
    const auto word = [&](std::uint32_t cp) {
        // A non-empty parts table replaces the ASCII scanner.
        if (!parts.empty()) return parts.count(cp) != 0;
        return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
    };
    float totalH = 0, maxW = 0;
    auto flush = [&](const TextEntry* hardBreak = nullptr, bool useStop = true) {
        if (!hardBreak && line.entries.empty()) return;
        // Lines bottom-align whole blocks. An explicit empty line has only
        // the style at the break, not a glyph from the preceding line.
        if (line.entries.empty()) line.height = hardBreak->height(face->pixelHeight);
        line.top = totalH;
        line.width = cursorX;
        maxW = std::max(maxW, cursorX);
        totalH += line.height;
        result.lines.push_back(std::move(line));
        line = TextLayoutLine{};
        physicalCount = 0;
        if (hardBreak) logicalCount = 0;
        afterHardBreak = hardBreak != nullptr;
        line.hasIndent = useStop && !stops.empty();
        line.indent = cursorX = line.hasIndent ? stops.continuation() : 0.f;
        prev = 0;
    };
    // A reading belongs to one indivisible block. The narrower row gets
    // equal margins and inter-character gaps; neither row adds delay steps
    // to the other. Measure in local coordinates before choosing a line.
    auto measure = [](FontFace& raster, const std::string& text, std::uint32_t last,
                      float scale, int padding, float spacing, std::size_t& count) {
        float width = 0;
        const char* p = text.data();
        const char* end = p + text.size();
        count = 0;
        while (p < end) {
            const auto cp = decodeUtf8(p, end);
            if (cp == '\r' || cp == '\n') continue;
            const auto* cached = restoredGlyph(raster, cp, padding);
            width += textStep(advanceFor(raster, cp, last, cached), scale, padding + spacing);
            last = cp;
            ++count;
        }
        return width;
    };
    auto measureReading = [&](FontFace& raster, TextBlock& block, const std::string& text,
                              std::uint32_t previous) {
        std::size_t count, rubyCount;
        const auto& spacing = block.spacing;
        const float base = measure(raster, text, previous, 1.f, block.bodyPadding(), spacing.body, count);
        const float ruby = measure(raster, block.ruby, 0, block.rubyScale(),
                                   spacing.rubyPadding(), spacing.ruby, rubyCount);
        // Ignore the final tracking increment only for the comparison and
        // gap distribution. Ties keep the full advance of the body.
        const float difference = (ruby - spacing.ruby) - (base - spacing.body);
        block.advance = difference > 0 ? ruby : base;
        block.bodyGap = difference > 0 ? difference / float(count + 1) : 0.f;
        block.rubyGap = difference < 0 ? -difference / float(rubyCount + 1) : 0.f;
    };
    // A font change breaks kerning, not a word. Walk across style/link/print
    // boundaries for line breaking, preserving each run's own advance metrics.
    auto lookAhead = [&](std::size_t index, const char* p, std::uint32_t cp, float advance) {
        const bool startWord = word(cp) && !word(prev);
        if (!startWord) return advance;
        float width = advance;
        auto* raster = face;
        auto last = cp;
        for (; index < layer.richText.size(); ++index) {
            const auto& part = layer.richText[index];
            if (!p) {
                if (!part.ruby.empty()) return width;
                p = part.text.data();
                const auto it = state.fonts.find(part.faceKey.empty() ? defaultKey : part.faceKey);
                if (it == state.fonts.end()) return advance; // Reported by the layout pass.
                if (raster != &it->second) last = 0;
                raster = &it->second;
            }
            const auto* end = part.text.data() + part.text.size();
            while (p < end) {
                const auto next = decodeUtf8(p, end);
                if (next == '\r') continue;
                if (next == '\n') return width;
                const bool joins = word(next);
                if (!joins) return width;
                width += bodyStep(*raster, next, last, part);
                // An overlong word may break inside the word on the current line.
                if (width > maxWidth) return advance;
                last = next;
            }
            p = nullptr;
        }
        return width;
    };
    // Moving a block changes the neighbouring glyphs and can remove the
    // tallest block from the line. Rebuild both metrics before placing it.
    auto rebuild = [&] {
        line.height = 0;
        physicalCount = prev = 0;
        cursorX = line.indent;
        FontFace* last = nullptr;
        for (auto& block : line.entries) {
            auto& raster = state.fonts.at(block.faceKey);
            if (last != &raster) prev = 0;
            last = &raster;
            const float start = cursorX;
            if (!block.ruby.empty()) measureReading(raster, block, block.text, prev);
            const auto* p = block.text.data();
            const auto* end = p + block.text.size();
            while (p < end) {
                const auto cp = decodeUtf8(p, end);
                ++physicalCount;
                cursorX += bodyStep(raster, cp, prev, block);
                prev = cp;
            }
            if (block.ruby.empty()) block.advance = cursorX - start;
            else cursorX = start + block.advance;
            line.height = std::max(line.height, block.blockHeight);
        }
        return last;
    };
    for (std::size_t index = 0; index < layer.richText.size(); ++index) {
        const auto& entry = layer.richText[index];
        const auto& key = entry.faceKey.empty() ? defaultKey : entry.faceKey;
        const auto found = state.fonts.find(key);
        if (found == state.fonts.end()) return Reply::error("font not initialized: " + key);
        const bool changedFace = face != &found->second;
        face = &found->second;
        if (face->rendered) {
            // Reject a malformed entry before publishing new line positions.
            // Do not require an embedded glyph when a restored page owns it.
            for (const auto* run : {&entry.text, &entry.ruby}) {
                const char* p = run->data();
                const auto* end = p + run->size();
                while (p < end) {
                    const auto cp = decodeUtf8(p, end);
                    if (cp != '\r' && cp != '\n' && !restoredGlyph(*face, cp, 0) && !face->rendered->measure(cp))
                        return Reply::error("invalid rendered glyph " + std::to_string(cp) + " in " + face->file->path);
                }
            }
        }
        auto kernFrom = changedFace ? 0u : prev;
        if (entry.unindent) stops.unindent(entry.unindent);
        const auto* rules = entry.indentRules.get();
        const auto* punctuation = entry.punctuation.get();
        const auto& noHead = punctuation && !punctuation->head.empty() ? punctuation->head : defaultHead;
        const auto& noFoot = punctuation && !punctuation->foot.empty() ? punctuation->foot : defaultFoot;
        if (entry.text == "\n") { flush(&entry); continue; }
        const char* p = entry.text.data();
        const char* end = p + entry.text.size();
        TextBlock piece(entry);
        piece.faceKey = key;
        piece.rowHeight = face->pixelHeight;
        piece.baseline = face->baseline;
        piece.blockHeight = piece.height(piece.rowHeight);
        // parseTextMarkup has already separated hard breaks. Never duplicate
        // a reading across a soft break, even for an overlong block.
        const bool splitBlocks = entry.ruby.empty();
        piece.text.clear();
        float start = cursorX;
        auto finishPiece = [&] {
            if (piece.text.empty()) return;
            if (splitBlocks) piece.advance = cursorX - start;
            else cursorX = start + piece.advance;
            line.entries.push_back(piece);
            piece.text.clear();
            line.height = std::max(line.height, piece.blockHeight);
        };
        while (p < end) {
            const char* before = p;
            const std::uint32_t cp = decodeUtf8(p, end);
            if (cp == '\r') continue;
            if (cp == '\n') {
                finishPiece();
                flush(&entry);
                kernFrom = 0;
                start = cursorX;
                continue;
            }
            const auto bytes = static_cast<std::size_t>(p - before);
            if (splitBlocks && !piece.text.empty() &&
                (!word(prev) || !word(cp) || piece.text.size() + bytes > 1023)) {
                finishPiece();
                start = cursorX;
            }
            float adv = bodyStep(*face, cp, kernFrom, piece);
            auto widthFrom = [&](std::uint32_t previous) {
                if (splitBlocks) return maxWidth > 0 ? lookAhead(index, p, cp, adv) : adv;
                if (piece.text.empty()) measureReading(*face, piece, entry.text, previous);
                return piece.advance;
            };
            const float required = widthFrom(kernFrom);
            const bool single = splitBlocks && piece.text.empty() && required == adv;
            const bool prohibited = !afterHardBreak && single && noHead.count(cp);
            // A line that already overhangs cannot accept another hanging
            // character. Forced breaks never take a block from the prior line.
            const bool hang = prohibited && entry.hanging && cursorX <= maxWidth;
            if ((splitBlocks || piece.text.empty()) && maxWidth > 0 &&
                cursorX > line.indent && cursorX + required > maxWidth && !hang) {
                finishPiece();
                auto carry = takeWrapPrefix(line, prohibited);
                if (!carry.empty()) rebuild();
                adv = bodyStep(*face, cp, 0, piece);
                prev = 0;
                const float firstWidth = carry.empty() ? widthFrom(0) : carry.front().advance;
                const bool discard = !stops.empty() && stops.continuation() + firstWidth > maxWidth;
                if (discard) stops.pop();
                flush(nullptr, !discard);
                if (!carry.empty()) {
                    line.entries = std::move(carry);
                    const auto* last = rebuild();
                    adv = bodyStep(*face, cp, last == face ? prev : 0, piece);
                    if (cursorX + widthFrom(last == face ? prev : 0) > maxWidth &&
                        !(prohibited && entry.hanging && cursorX <= maxWidth)) {
                        flush();
                        adv = bodyStep(*face, cp, 0, piece);
                        if (!splitBlocks) widthFrom(0);
                    }
                }
                start = cursorX;
            }
            piece.keepWithNext = single && noFoot.count(cp);
            afterHardBreak = false;
            piece.text.append(before, bytes);
            cursorX += adv;
            ++physicalCount;
            ++logicalCount;
            // Openers take precedence over a matching closer. Popping a
            // stop changes future lines, never the origin of this line.
            if (rules && rules->pairs.count(cp)) {
                const auto count = rules->logicalRange ? logicalCount : physicalCount;
                if ((stops.empty() || rules->nest) &&
                    (!rules->range || (rules->range > 0 && count <= std::size_t(rules->range))))
                    stops.push(rules->pairs.at(cp), cursorX);
            } else {
                stops.closeIfMatched(std::string_view(before, bytes));
            }
            kernFrom = prev = cp;
        }
        finishPiece();
    }
    // flush() resets the pen. A final hard break has already opened the
    // next line at its continuation stop, even if it contains no blocks.
    result.lineWidth = cursorX;
    result.indentDepth = stops.size();
    flush();
    for (auto& completed : result.lines) {
        auto status = buildCharacters(state, completed, result.characters);
        if (status.status != Status::ok) return status;
    }
    result.width = maxW;
    result.height = result.lines.empty() ? defaultSize : totalH;
    return Reply::ok();
}
} // namespace

Reply layoutText(SceneState& state, Layer& layer, float maxWidth) {
    if (layer.richText.empty()) parseTextMarkup(layer);
    TextLayout result;
    auto status = typeset(state, layer, maxWidth, result);
    if (status.status == Status::ok) std::move(result).install(layer);
    return status;
}

Reply reflowTextLayers(SceneState& state) {
    // Reuse the original wrap limit, not the width of the last painted line.
    // Keep pending dispatches, link state and frozen animation orders intact.
    std::vector<std::pair<Layer*, TextLayout>> pending;
    for (std::size_t i = 0; i < state.layers.size(); ++i) {
        if (state.layers[i].kind != LayerKind::text || state.layers[i].richText.empty()) continue;
        auto& layer = state.layers.edit(i);
        auto& next = pending.emplace_back(&layer, TextLayout{}).second;
        auto status = typeset(state, layer, layer.wrapWidth, next);
        if (status.status != Status::ok) return status;
    }
    for (auto& [layer, next] : pending) std::move(next).install(*layer);
    return Reply::ok();
}

std::pair<float, float> Layer::markerAnchor(float markerWidth) const {
    const float available = w > 0 ? w : originW;
    // A trailing hard break leaves an open, empty line. Its block has no
    // advance; do not attach to the last glyph on the preceding line.
    if (layout.empty() || (!text.empty() && text.back() == '\n')) {
        const float x = alignment == "right" ? available : alignment == "center" ? available * .5f : 0;
        return {x, originH};
    }
    const auto& line = layout.back();
    auto pen = line.cursor(alignment, available);
    if (line.entries.empty()) return {pen.x, line.top};

    // Test unaligned advances, not the final painted edge. Hanging allows
    // the marker to protrude, but not if the text already overflows.
    const float limit = wrapWidth > 0 ? wrapWidth : available;
    const bool fits = line.width + (hanging ? 0.f : markerWidth) <= limit;
    if (!fits) {
        // Overflow is attached below the first block, not a new text run.
        if (line.hasIndent) return {0, line.top + line.height};
        const auto& first = line.entries.front();
        const auto pos = pen.place(first);
        return {pos.left, pos.top + first.blockHeight};
    }
    TextBlockPosition pos{};
    for (const auto& entry : line.entries) pos = pen.place(entry);
    return {pos.left + line.entries.back().advance, pos.top};
}

namespace {
// Layout owns the resting pose. Sample from it every time, never from the
// last draw: a page can be captured, queried and painted at the same clock.
struct CharacterCell {
    LayerTransform transform;
    float width, height, alpha;

    bool contains(float x, float y) const {
        return alpha > 0 && transform.unproject(x, y) &&
               x >= 0 && x < width && y >= 0 && y < height;
    }
};

GlyphPose samplePose(const TextPage& page, double nowMs, std::size_t& track,
                     std::size_t index, std::size_t annotation, bool ruby,
                     bool entire, float x, float y) {
    GlyphPose pose{x, y};
    while (track < page.textRuns.size() && page.textRuns[track].end <= index) ++track;
    if (track == page.textRuns.size()) return pose;
    const auto& run = page.textRuns[track];
    if (index < run.first) return pose;
    for (const auto& effect : run.effects) {
        if (effect.entire != entire) continue;
        const auto elapsed = nowMs - run.startMs.value_or(nowMs) - run.delay(effect, index, annotation, ruby);
        const double t = elapsed < 0 ? 0 : effect.durationMs > 0 ? std::min(1., elapsed / effect.durationMs) : 1;
        // Keep linear interpolation in double until the property is stored.
        const double eased = effect.easing == Ease::linear ? t : easeValue(effect.easing, t);
        effect.apply(pose, effect.difference * (run.leaving ? eased : 1 - eased));
    }
    pose.alpha = std::clamp(pose.alpha, 0.f, 1.f);
    return pose;
}

CharacterCell placeBlock(const TextPage& page, const TextBlock& entry, TextBlockPosition block,
                         double nowMs, std::size_t& track, LayerTransform parent) {
    // The whole-word pose belongs to the block, not its individual cells.
    // Its translation includes the line pen; scaling must not scale that pen.
    const auto pose = samplePose(page, nowMs, track, entry.firstCharacter, 0, false,
                                 true, block.left, block.top);
    parent.append(pose);
    return {parent, entry.advance, entry.blockHeight, pose.alpha};
}

// Pose sampling, input and bounds always follow logical ordinals. The
// two display passes below use the same samples in a different order.
template<class Visitor>
bool visitPoses(const TextBlock& entry, const TextPage& page,
                double nowMs, std::size_t& track, Visitor visit) {
    auto ordinal = entry.firstCharacter;
    auto run = [&](const std::vector<TextCharacter>& row, float top, float scale, bool ruby) {
        std::size_t annotation = 0;
        for (const auto& character : row) {
            const auto pose = samplePose(page, nowMs, track, ordinal++, annotation++, ruby,
                                         false, character.x, top);
            if (visit(character, scale, pose)) return true;
        }
        return false;
    };
    return run(entry.body, entry.spacing.bodyTop(), 1.f, false) ||
           run(entry.annotation, entry.spacing.top, entry.rubyScale(), true);
}

template<class Visitor>
bool visitCharacters(const TextBlock& entry, const CharacterCell& group,
                     const TextPage& page, double nowMs, std::size_t& track, Visitor visit) {
    return visitPoses(entry, page, nowMs, track,
        [&](const TextCharacter& character, float scale, const GlyphPose& pose) {
            CharacterCell cell{group.transform, character.width, std::ceil(entry.rowHeight * scale),
                               group.alpha * pose.alpha};
            cell.transform.append(pose);
            return visit(character, scale, cell);
        });
}

template<class Visitor>
void visitDisplay(const TextBlock& block, Visitor visit) {
    for (const auto& character : block.annotation) visit(character, block.rubyScale(), true);
    for (const auto& character : block.body) visit(character, 1.f, false);
}

// Page-local, closed contours. Use the same order for a logical block
// and its cells; a rotated cell's extrema need not be opposite corners.
// Only extrema survive page capture, so reduce in bounded batches instead
// of retaining the outlines of an arbitrarily long print.
class PageGeometry {
    struct Point { float x, y; };
    std::deque<Point> points_;
    float left_ = INFINITY, top_ = INFINITY, right_ = -INFINITY, bottom_ = -INFINITY;

    void reduce() {
        for (const auto& p : points_) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
            left_ = std::min(left_, p.x);
            right_ = std::max(right_, p.x);
            top_ = std::min(top_, p.y);
            bottom_ = std::max(bottom_, p.y);
        }
        points_.clear();
    }
public:
    void append(const CharacterCell& cell) {
        if (!cell.width || !cell.height) return;
        const auto project = [&](float x, float y) {
            cell.transform.project(x, y);
            return Point{x, y};
        };
        const float right = cell.width - 1, bottom = cell.height - 1;
        const Point origin = project(0, 0);
        points_.push_back(origin);
        points_.push_back(project(right, 0));
        points_.push_back(project(right, bottom));
        points_.push_back(project(0, bottom));
        points_.push_back(origin);
        if (points_.size() >= 512) reduce();
    }

    PageBounds bounds() {
        reduce();
        if (!std::isfinite(right_ - left_) || !std::isfinite(bottom_ - top_)) return {};
        return {right_ - left_, bottom_ - top_};
    }
};
} // namespace

std::optional<PageBounds> measurePage(SceneState& state, const std::string& id) {
    // rp may run before the first flip, or while another page is selected.
    // Pin the working page only for this query. Do not publish or re-sort it.
    LayerSet::Visit visit(state.layers);
    const auto* target = state.layers.view().find(id);
    if (!target || target->kind != LayerKind::text) return std::nullopt;
    const auto& layer = *target;
    // Skip the screen and parent transforms. Include the logical block
    // (padding/advance) as well as children outside it, not atlas ink.
    PageGeometry geometry;
    const double now = state.textTimeMs();
    std::size_t track = 0;
    for (const auto& line : layer.layout) {
        auto pen = line.cursor(layer.alignment, layer.w > 0 ? layer.w : layer.originW);
        for (const auto& entry : line.entries) {
            const auto block = pen.place(entry);
            const auto group = placeBlock(layer, entry, block, now, track, {});
            geometry.append(group);
            visitCharacters(entry, group, layer, now, track,
                [&](const TextCharacter&, float, const CharacterCell& cell) {
                    geometry.append(cell);
                    return false;
                });
        }
    }
    return geometry.bounds();
}

bool hitLinkBlock(const Layer& layer, const TextBlock& part, TextBlockPosition block,
                  double nowMs, float x, float y) {
    std::size_t track = std::upper_bound(layer.textRuns.begin(), layer.textRuns.end(), part.firstCharacter,
        [](std::size_t index, const TextRun& run) { return index < run.end; }) - layer.textRuns.begin();
    const auto group = placeBlock(layer, part, block, nowMs, track, {});
    return visitCharacters(part, group, layer, nowMs, track,
        [&](const TextCharacter&, float, const CharacterCell& cell) {
            return cell.contains(x, y);
        });
}

namespace {
constexpr float displayEpsilon = 0x1p-23f;

// The automatic pivot belongs to the whole page, including lines that
// are shorter than the longest line and the indent on wrapped lines.
TextBlockPosition pagePivot(const TextPage& page, const std::string& alignment, float width) {
    float widest = 0, height = 0;
    for (const auto& line : page.layout) {
        widest = std::max(widest, line.width);
        height += line.height;
    }
    float x = widest * .5f;
    if (alignment == "right") x = width - x;
    else if (alignment == "center" || alignment == "equalize") x = width * .5f;
    return {x, height * .5f};
}

void sampleText(const TextPage& page, const std::string& alignment, float width, double now,
                const LayerTransform& parent, float alpha) {
    const auto& old = page.parentTransform;
    auto differs = [](float x, float y) { return std::abs(x - y) >= displayEpsilon; };
    if (differs(parent.xx, old.xx) || differs(parent.xy, old.xy) ||
        differs(parent.yx, old.yx) || differs(parent.yy, old.yy))
        page.damage.mark(TextDamage::matrix | TextDamage::basis);
    else if (differs(parent.tx, old.tx) || differs(parent.ty, old.ty))
        page.damage.mark(TextDamage::matrix);
    if (page.damage.pending & TextDamage::matrix) page.parentTransform = parent;
    if (page.parentAlpha != alpha) {
        page.parentAlpha = alpha;
        page.damage.mark(TextDamage::opacity);
    }

    const auto pivot = pagePivot(page, alignment, width);
    std::size_t track = 0;
    for (const auto& line : page.layout) {
        auto pen = line.cursor(alignment, width);
        if (line.start != pen.x || line.gap != pen.gap) {
            line.start = pen.x;
            line.gap = pen.gap;
            line.damage.mark(TextDamage::matrix);
        }
        for (const auto& entry : line.entries) {
            const auto block = pen.place(entry);
            entry.pivotX = pivot.left - block.left;
            entry.pivotY = pivot.top - block.top;
            entry.display.sample(samplePose(page, now, track, entry.firstCharacter, 0, false,
                                            true, block.left, block.top));
            float strength = 0;
            if (!entry.link.empty()) {
                const auto link = page.links.find(entry.link);
                if (link != page.links.end())
                    strength = link->second.hoverInk ? float(page.hoveredLink == entry.link)
                                                     : link->second.highlight;
            }
            visitPoses(entry, page, now, track,
                [&](const TextCharacter& character, float, const GlyphPose& pose) {
                    character.display.sample(pose);
                    if (character.linkStrength != strength) {
                        character.linkStrength = strength;
                        character.alternate.mark(TextDamage::opacity);
                    }
                    return false;
                });
        }
    }
}

// A zero-area glyph is a successful lookup. A failed lookup, including
// a reload after atlas eviction, must prevent this frame's retirement.
bool resolveInk(SceneState& state, FontFace& face, const TextCharacter& character,
                const GlyphPaint& paint, Glyph& glyph) {
    if (character.cached || ensureGlyph(face, character.codepoint, paint, glyph)) return true;
    state.drawError = "cannot rasterize glyph " + std::to_string(character.codepoint) +
                      " in " + face.family;
    return false;
}

// Refresh the display tree even for a zero-opacity cell. The ink and
// optional link surface are independent of which one will be painted.
void prepareTextPage(SceneState& state, const TextPage& page) {
    if (!page.changes()) return;
    page.damage.use();
    for (const auto& line : page.layout) {
        const unsigned inherited = page.damage.pending | line.damage.pending;
        line.damage.use();
        for (const auto& entry : line.entries) {
            auto it = state.fonts.find(entry.faceKey);
            if (it == state.fonts.end()) {
                state.drawError = "font not initialized: " + entry.faceKey;
                return;
            }
            entry.display.compose(page.parentTransform, page.parentAlpha, inherited);
            const auto childFlags = inherited | entry.display.damage.pending;
            visitDisplay(entry, [&](const TextCharacter& character, float scale, bool ruby) {
                if (!state.drawError.empty()) return;
                character.display.compose(entry.display.world, entry.display.alpha, childFlags);
                if (character.ink.pending) {
                    Glyph resolved;
                    const auto paint = surfacePaint(it->second, entry, scale, ruby, normalInk(entry));
                    if (!resolveInk(state, it->second, character, paint, resolved)) return;
                    if (const auto* glyph = character.cached.get()) {
                        character.inkBox = {glyph->xOff, glyph->yOff, float(glyph->w), float(glyph->h)};
                    } else if (resolved.valid) {
                        character.inkBox = {float(resolved.xOff), float(resolved.yOff),
                                            float(resolved.w), float(resolved.h), resolved.composed};
                    } else character.inkBox = {};
                    character.ink.use();
                }
                if (character.alternate.pending) {
                    character.displayedStrength = character.linkStrength;
                    character.alternate.use();
                }
            });
            if (!state.drawError.empty()) return;
        }
    }
}

bool hiddenPlacement(const TextPlacement& display) {
    return display.pose.sx <= 0 || display.pose.sy <= 0 || display.alpha < displayEpsilon;
}

void drawTextPage(SceneState& state, const TextPage& layer, BlendMode blend) {
    // Window ink uses the already sampled block and cell poses, not a
    // rescaled logical image. A retained page can use either target.
    const bool window = state.projectToWindow;
    LayerTransform windowPage;
    if (window) {
        const auto view = state.host->frame().projection();
        const auto& page = layer.parentTransform;
        windowPage = {view.scale * page.xx, view.scale * page.xy, view.left + view.scale * page.tx,
                      view.scale * page.yx, view.scale * page.yy, view.top + view.scale * page.ty};
    }
    for (const auto& line : layer.layout) {
        for (const auto& entry : line.entries) {
            if (hiddenPlacement(entry.display)) continue;
            auto windowBlock = windowPage;
            if (window) {
                const auto& pose = entry.display.pose;
                // Even without a basis change, adding and removing the pivot
                // rounds the window translation before the ink is placed.
                if (pose.sx == 1 && pose.sy == 1 && pose.degrees == 0)
                    windowBlock.append(pose, entry.pivotX, entry.pivotY);
                else
                    windowBlock.append(pose);
            }
            const auto faceIt = state.fonts.find(entry.faceKey);
            if (faceIt == state.fonts.end()) {
                state.drawError = "font not initialized: " + entry.faceKey;
                return;
            }
            auto& face = faceIt->second;
            const float entryAlpha = entry.a / 255.f;
            const auto normal = normalInk(entry);
            const auto link = layer.links.find(entry.link);
            // A draw can outlive the source page's link registration.
            const auto replacement = link != layer.links.end() ? link->second.hoverInk : std::nullopt;
            visitDisplay(entry,
                [&](const TextCharacter& character, float scale, bool ruby) {
                    if (!state.drawError.empty() || scale <= 0) return;
                    const int shadow = ruby ? entry.spacing.rubyShadow : entry.shadow;
                    const int outline = ruby ? entry.spacing.rubyOutline : entry.outline;
                    const auto& display = character.display;
                    if (hiddenPlacement(display)) return;
                    CharacterCell cell{display.world, character.width,
                        std::ceil(entry.rowHeight * scale), display.alpha};
                    if (window) {
                        cell.transform = windowBlock;
                        cell.transform.append(display.pose);
                    }
                    const auto& ink = replacement && character.displayedStrength > 0 ? *replacement : normal;
                    const float highlight = replacement ? 0 : character.displayedStrength;
                    const float opacity = entryAlpha * cell.alpha;
                    Glyph g;
                    const auto cp = character.codepoint;
                    const auto* cached = character.cached.get();
                    const auto paint = surfacePaint(face, entry, scale, ruby, ink);
                    if (!resolveInk(state, face, character, paint, g)) return;
                    if (cached || (g.valid && g.w > 0 && g.h > 0)) {
                        if (cached) {
                            g.x = cached->x; g.y = cached->y; g.w = cached->w; g.h = cached->h;
                            trace("text", "cached-glyph", face.family, cp);
                        } else if (!face.atlas->upload()) {
                            // Keep the page dirty for retry, including after eviction.
                            state.drawError = "cannot upload font atlas " + face.file->path;
                            trace("scene", "font_atlas_failed", face.file->path, face.atlas->size);
                            return;
                        }
                        const auto& page = cached ? *cached->page : face.atlas->texture;
                        const float u = 1.0f / page.width, v = 1.0f / page.height;
                        const float xOff = cached ? cached->xOff : g.xOff;
                        const float yOff = cached ? cached->yOff : g.yOff;
                        const float inset = g.composed ? 0 : outline + std::max(0, -shadow);
                        auto draw = [&](float ox, float oy, unsigned color) {
                            // Bearings and decoration offsets are local to the
                            // same character as the highlight and hit surface.
                            const float qx = xOff * scale + inset + ox;
                            const float qy = (entry.baseline + yOff) * scale + inset + oy;
                            // On screen the ink has its own translated origin.
                            // Add the extent after projecting the bearing.
                            auto verts = makeQuad(window ? 0.f : qx, window ? 0.f : qy,
                                g.w * scale, g.h * scale, g.x * u, g.y * v,
                                (g.x + g.w) * u, (g.y + g.h) * v, ((color >> 16) & 255) / 255.f,
                                ((color >> 8) & 255) / 255.f, (color & 255) / 255.f, 1.f, 0,
                                0, 0, 1, 1, 0, 0);
                            auto surface = cell.transform;
                            if (window) surface.append(GlyphPose{qx, qy});
                            surface.project(verts);
                            drawTargetTriangles(state, verts, page.id, blend, opacity);
                        };
                        if (!g.composed && shadow) draw(shadow, shadow, ink.shadow);
                        if (!g.composed && outline) {
                            for (int d = 0; d < 8; ++d) {
                                const float angle = d * .7853981634f;
                                draw(std::cos(angle) * outline, std::sin(angle) * outline, ink.outline);
                            }
                        }
                        draw(0, 0, g.composed ? 0xffffffu : ink.body);
                    }
                    // Normal links draw their white child after the ink. It
                    // has its own extent, even if there was no ink to draw.
                    if (highlight > 0 && cell.width > 0 && cell.height > 0) {
                        auto vertices = makeQuad(0, 0, cell.width, cell.height,
                            0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
                        cell.transform.project(vertices);
                        drawTargetTriangles(state, vertices, state.whiteTexture, blend, opacity * highlight);
                    }
                });
            if (!state.drawError.empty()) return;
        }
    }
}
} // namespace

void TextPage::releaseLinks() noexcept {
    hoveredLink.clear();
    if (links.empty()) return;
    links.clear();
    for (const auto& line : layout) {
        for (const auto& block : line.entries) {
            if (block.link.empty()) continue;
            // A pinned visit may already have prepared both rows for paint.
            visitDisplay(block, [](const TextCharacter& cell, float, bool) {
                cell.linkStrength = cell.displayedStrength = 0;
                cell.alternate = {};
            });
        }
    }
}

void TextSubmission::prepare(SceneState& state, const Layer& layer, float alpha, LayerTransform parent) {
    parent.append(layer);
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    const auto* old = layer.departingPage.get();
    const double now = state.textTimeMs();
    if (old && old->textFinished(now)) old = nullptr;
    const Layer* active = layer.text.empty() && layer.richText.empty() ? nullptr : &layer;
    if (active) {
        const auto& family = layer.fontFamily.empty() ? state.defaultFont : layer.fontFamily;
        const float size = layer.fontSize > 0 ? layer.fontSize : 24.f;
        std::string error;
        if (!ensureFont(state, family, size, layer.fontBold, error)) {
            trace("scene", "text_no_font", family, 0);
            state.drawError = error;
            return;
        }
    }
    if (active && layer.layout.empty()) {
        reflow = std::make_unique<Layer>(layer);
        auto result = layoutText(state, *reflow, layer.wrapWidth);
        if (result.status != Status::ok) {
            state.drawError = result.value;
            return;
        }
        active = reflow.get();
    }
    if (old) sampleText(*old, old->alignment, old->blockWidth, now, parent, alpha);
    if (active) sampleText(*active, active->alignment, active->textWidth(), now, parent, alpha);

    if (old) prepareTextPage(state, *old);
    if (active && state.drawError.empty()) prepareTextPage(state, *active);
    if (!state.drawError.empty() || alpha < displayEpsilon) return;
    departing = old;
    current = active;
}

void TextBlock::includeLogicalBounds(PassBounds& bounds) const {
    if (advance == 0 || blockHeight == 0) return;
    // The logical rectangle ends at the last local pixel. Convert to the
    // pass's half-open edges in stage space, after scaling and rotation.
    auto pixel = [&](float x, float y) {
        display.world.project(x, y);
        bounds.include(x, y);
        bounds.include(x + 1.f, y + 1.f);
    };
    const float lastX = advance - 1.f, lastY = blockHeight - 1.f;
    pixel(0, 0);
    pixel(lastX, 0);
    pixel(lastX, lastY);
    pixel(0, lastY);
}

void TextSubmission::collect(PassBounds& bounds) const {
    // Query the prepared transforms, not the raw pen or last frame's ink.
    // Logical bounds use current lines only. Include outgoing ink separately
    // so a long departing page is not clipped to a shorter replacement.
    auto collectPage = [&](const TextPage& page, bool logical) {
        for (const auto& line : page.layout) {
            for (const auto& block : line.entries) {
                if (logical) block.includeLogicalBounds(bounds);
                auto row = [&](const std::vector<TextCharacter>& cells, float scale, int shadow, int outline) {
                    const float inset = outline + std::max(0, -shadow);
                    const float lo = inset + std::min(-outline, shadow);
                    const float hi = inset + std::max(outline, shadow);
                    for (const auto& cell : cells) {
                        const auto& matrix = cell.display.world;
                        if (logical || cell.displayedStrength > 0)
                            bounds.include(matrix, 0, 0, cell.width, std::ceil(block.rowHeight * scale));
                        const auto& box = cell.inkBox;
                        if (box.width <= 0 || box.height <= 0) continue;
                        if (box.composed) {
                            bounds.include(matrix, box.x, block.baseline + box.y, box.width, box.height);
                            continue;
                        }
                        bounds.include(matrix, box.x * scale + lo,
                                       (block.baseline + box.y) * scale + lo,
                                       box.width * scale + hi - lo, box.height * scale + hi - lo);
                    }
                };
                row(block.body, 1.f, block.shadow, block.outline);
                row(block.annotation, block.rubyScale(), block.spacing.rubyShadow, block.spacing.rubyOutline);
            }
        }
    };
    if (current) collectPage(*current, true);
    if (departing) collectPage(*departing, false);
}

// Called after preparation for this submission only. A line break can
// occupy layout space without painting anything. A space with a link
// highlight, on the other hand, can paint even without a glyph bitmap.
bool TextPage::hasDrawableCells() const {
    for (const auto& line : layout) {
        for (const auto& entry : line.entries) {
            if (hiddenPlacement(entry.display)) continue;
            const auto drawable = [](const TextCharacter& cell) {
                return !hiddenPlacement(cell.display) && (cell.cached || cell.displayedStrength > 0 ||
                    (cell.inkBox.width > 0 && cell.inkBox.height > 0));
            };
            if (std::any_of(entry.body.begin(), entry.body.end(), drawable) ||
                (entry.rubyScale() > 0 && std::any_of(entry.annotation.begin(), entry.annotation.end(), drawable)))
                return true;
        }
    }
    return false;
}

void TextPage::paint(SceneState& state, BlendMode blend) const {
    drawTextPage(state, *this, blend);
}

void TextSubmission::paint(SceneState& state, BlendMode blend) const {
    if (departing) departing->paint(state, blend);
    if (current && state.drawError.empty()) current->paint(state, blend);
}

// ---------------------------------------------------------------------------
// Coverage remediation wave-1 (scene-text): faithful port helpers for the
// gap functions listed in coverage-r1/backlog.tsv. They are additive and do
// not alter the existing layout or public symbols.

// 1421 advance_be32_glyph_groups: advance across 12-byte glyph groups whose
// two leading u32 keys are stored big-endian. Mirrors the original state
// fields (+16 groups, +24 failed flag, +28 index, +32 span, +36 cursor,
// +40 end). Returns false and sets failed=1 when no group bounds are found.
struct Be32GlyphGroupState {
    const std::uint8_t* groups = nullptr; // +16
    std::uint8_t failed = 0;              // +24
    std::int32_t index = -1;              // +28
    std::int32_t span = 0;                // +32
    std::uint32_t cursor = 0;             // +36
    std::uint32_t end = 0;                // +40
};

static std::uint32_t readBe32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

bool advanceBe32GlyphGroups(Be32GlyphGroupState& state) {
    if (state.index == -1 || state.cursor >= state.end || !state.groups) {
        state.failed = 1;
        return false;
    }
    std::uint32_t best = static_cast<std::uint32_t>(state.index + 1);
    for (std::uint32_t c = state.cursor; c < state.end; ++c) {
        const std::uint8_t* record = state.groups + 20 + static_cast<std::size_t>(c) * 12;
        const std::uint32_t lo = readBe32(record - 4);
        const std::uint32_t hi = readBe32(record);
        if (lo < best) best = lo;
        if (hi >= best) {
            state.cursor = c;
            state.index = static_cast<std::int32_t>(best);
            state.span = static_cast<std::int32_t>(hi - lo);
            state.failed = 0;
            return true;
        }
    }
    state.failed = 1;
    return false;
}

// 1612 text_buffer_length_check_and_append: validate UTF-8 and append bytes
// while honouring the byte budget. Invalid sequences are replaced with '?'
// exactly like decodeUtf8; the original callback dispatch is not reproduced.
bool appendUtf8Checked(std::string& out, const std::string& text, std::size_t maxBytes) {
    if (text.size() > maxBytes || out.size() > maxBytes - text.size()) return false;
    const char* p = text.data();
    const char* end = p + text.size();
    std::string checked;
    checked.reserve(text.size());
    while (p < end) {
        const char* before = p;
        const std::uint32_t cp = decodeUtf8(p, end);
        if (cp == '?' && !(static_cast<std::uint8_t>(*before) == '?')) {
            checked.push_back('?');
        } else {
            checked.append(before, static_cast<std::size_t>(p - before));
        }
    }
    out.append(checked);
    return true;
}

// 1804 new_glyph_slot_and_link: allocate a free glyph slot, link it at the
// head of the intrusive list, and roll the allocation back on failure.
struct GlyphSlot {
    int next = -1;
    int prev = -1;
    bool used = false;
};

int newGlyphSlotAndLink(std::vector<GlyphSlot>& slots, int& head) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].used) continue;
        GlyphSlot& slot = slots[i];
        slot.used = true;
        slot.prev = -1;
        slot.next = head;
        if (head >= 0 && static_cast<std::size_t>(head) < slots.size())
            slots[static_cast<std::size_t>(head)].prev = static_cast<int>(i);
        head = static_cast<int>(i);
        return static_cast<int>(i);
    }
    return -1;
}
void releaseGlyphSlotAndUnlink(std::vector<GlyphSlot>& slots, int& head, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= slots.size()) return;
    GlyphSlot& slot = slots[static_cast<std::size_t>(index)];
    if (slot.prev >= 0) slots[static_cast<std::size_t>(slot.prev)].next = slot.next;
    else if (head == index) head = slot.next;
    if (slot.next >= 0) slots[static_cast<std::size_t>(slot.next)].prev = slot.prev;
    slot = GlyphSlot{};
}

// 4002 / 4003 field getters: original COneBlock f32 fields at +0x74 / +0x70.
float textBlockField74(const void* object) {
    if (!object) return 0.0f;
    float value = 0.0f;
    std::memcpy(&value, static_cast<const std::uint8_t*>(object) + 0x74, sizeof(value));
    return value;
}
float textBlockField70(const void* object) {
    if (!object) return 0.0f;
    float value = 0.0f;
    std::memcpy(&value, static_cast<const std::uint8_t*>(object) + 0x70, sizeof(value));
    return value;
}

// 4185 variant assignment: 12-byte slot operation, exact WAT 4185 branches.
// Slot layout matches the wasm object: +0 u32 pointer word, +4 u16 tag,
// +8 u32 second word. Mode is interpreted as unsigned (opcode 0x4d, le_u).
//  - mode 0/1: copy all 12 bytes from src to dst;
//  - mode 2: leave dst unchanged;
//  - mode 3: the word at dst+0 points to a type descriptor whose +4 word is
//    the type-name pointer; when that name equals targetTypeName (address
//    identity or strcmp == 0) store the source address at dst+0, else clear
//    dst+0; the tag and second word are untouched;
//  - every other mode (including 4): tag = 0 and dst+0 = placeholderTypeInfo,
//    second word untouched.
// The two literals (0xb0a70 name pointer / 0xb0ae8 placeholder descriptor)
// are supplied by the caller.
struct TextVariantTypeDescriptor {
    const void* vtable = nullptr;  // +0
    const char* name = nullptr;    // +4 in wasm32
};

struct TextVariant {
    const void* ptr = nullptr;      // +0
    std::uint16_t tag = 0;          // +4
    const void* second = nullptr;   // +8
};
static_assert(sizeof(TextVariant) == 3 * sizeof(void*), "wasm32 slot must be 12 bytes");

void textVariantAssign(TextVariant& dst, const TextVariant& src, std::uint32_t mode,
                       const char* targetTypeName, const void* placeholderTypeInfo) {
    if (mode == 4) {
        dst.tag = 0;
        dst.ptr = placeholderTypeInfo;
        return;
    }
    if (mode <= 1) {
        std::memcpy(&dst, &src, sizeof(dst));
        return;
    }
    if (mode == 2) return;
    if (mode == 3) {
        const char* stored = nullptr;
        if (dst.ptr != nullptr) {
            stored = static_cast<const TextVariantTypeDescriptor*>(dst.ptr)->name;
        }
        if (stored != targetTypeName &&
            !(stored && targetTypeName && std::strcmp(stored, targetTypeName) == 0)) {
            dst.ptr = nullptr;
        } else {
            dst.ptr = &src;
        }
        return;
    }
    dst.tag = 0;
    dst.ptr = placeholderTypeInfo;
}

// ---------------------------------------------------------------------------
// Coverage remediation wave-2 (scene-text): additive models for 1612/1804.

// 1612: NUL-terminated text stream dispatch. Processes bytes as UTF-8,
// keeps the byte budget, counts appended/failed bytes in +0x20/+0x24 slots,
// and dispatches line breaks and special characters through indirect
// character/line callbacks instead of appending them literally.
struct TextStreamDispatchState {
    std::size_t appendedBytes = 0;   // +0x20 (4/5 counters in original)
    std::size_t rejectedBytes = 0;   // +0x24
    std::string pending;
};
struct TextStreamCallbacks {
    std::function<void(const std::string&)> append;
    std::function<void(const std::string&)> onLineBreak;
    std::function<void(std::uint32_t, const std::string&)> onSpecialChar;
};
bool dispatchTextStream(TextStreamDispatchState& state, const char* text,
                        std::size_t maxBytes, const TextStreamCallbacks& callbacks) {
    if (!text) {
        ++state.rejectedBytes;
        return false;
    }
    const char* p = text;
    const char* end = text + std::strlen(text);
    while (p < end) {
        const char* before = p;
        const std::uint32_t cp = decodeUtf8(p, end);
        const std::size_t length = static_cast<std::size_t>(p - before);
        if (cp == '\n' || cp == '\r') {
            if (state.appendedBytes + state.pending.size() > maxBytes) {
                state.rejectedBytes += state.pending.size();
                state.pending.clear();
                return false;
            }
            state.appendedBytes += state.pending.size();
            if (callbacks.onLineBreak) callbacks.onLineBreak(state.pending);
            else if (callbacks.append) callbacks.append(state.pending);
            state.pending.clear();
            continue;
        }
        if (cp < 0x20 || cp == 0x7f) {
            if (callbacks.onSpecialChar) callbacks.onSpecialChar(cp, std::string(before, length));
            continue;
        }
        if (state.pending.size() + length > maxBytes - state.appendedBytes) {
            state.rejectedBytes += length;
            return false;
        }
        if (cp == '?' && *before != '?') state.pending.push_back('?');
        else state.pending.append(before, length);
    }
    if (!state.pending.empty() && callbacks.append) {
        state.appendedBytes += state.pending.size();
        callbacks.append(state.pending);
        state.pending.clear();
    }
    return true;
}

// 1804: allocate an object/sub-node, zero-init its 0x28/0x60 blocks, call the
// init callback, link at the head of the +0x54 list and write the result back
// to the out pointer; failures run the cleanup callback and return an error.
struct CreatedObject {
    std::uint8_t header[0x28] = {};
    std::uint8_t body[0x60] = {};
    CreatedObject* next = nullptr;
};
using ObjectAllocator = std::function<CreatedObject*()>;
using ObjectInitCallback = std::function<bool(CreatedObject*)>;
using ObjectCleanupCallback = std::function<void(CreatedObject*)>;
int createAndLinkObjectAsync(ObjectAllocator allocate, ObjectInitCallback init,
                             ObjectCleanupCallback cleanup, CreatedObject*& head,
                             CreatedObject*& out) {
    if (!allocate) return 1;
    CreatedObject* object = allocate();
    if (!object) return 1;
    std::memset(object->header, 0, sizeof(object->header));
    std::memset(object->body, 0, sizeof(object->body));
    if (init && !init(object)) {
        if (cleanup) cleanup(object);
        return 1;
    }
    object->next = head;
    head = object;
    out = object;
    return 0;
}

} // namespace artemis::scene
