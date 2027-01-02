// Independent layered and flattened readers for 8-bit PSD (8BPS version 1).
// Scope is intentionally narrow: RGB mode (3) with 3 or 4 channels and
// CMYK mode (4) with 4 channels (converted to RGB using the PSD inverted-ink
// convention), depth 8, raw (compression 0) and PackBits RLE (compression 1).
// Other modes, bit depths, channel counts, ZIP compression and PSB (version 2)
// are rejected with an explicit error rather than misdecoded.
#include "emote.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include <utility>

namespace artemis::emote {

namespace {

constexpr std::uint32_t kPsdErrorBadSignature = 1;
constexpr std::uint32_t kPsdErrorUnsupported = 2;
constexpr std::uint32_t kPsdErrorFormat = 3;
constexpr std::uint32_t kPsdErrorLimit = 4;
constexpr std::uint32_t kPsdErrorMemory = 5;

constexpr std::uint32_t kMaxDimension = 16384;
constexpr std::uint64_t kMaxPixels = 16ull * 1024ull * 1024ull;
constexpr std::size_t kMaxRgbaBytes = 64u * 1024u * 1024u;

std::uint32_t fail(PsdDocument& out, std::string* error, std::uint32_t code,
                   const std::string& message) {
    out.error = message;
    if (error) *error = message;
    return code;
}

// Decode one PackBits row. `encodedLen` is bounded by the row length table;
// the decoder must produce exactly `width` bytes and consume the whole row.
bool decodePackBitsRow(ByteCursor& in, std::size_t encodedLen, std::size_t width,
                       std::uint8_t* dst) {
    if (in.pos > in.size || encodedLen > in.size - in.pos) return false;
    const std::size_t end = in.pos + encodedLen;
    std::size_t produced = 0;
    while (in.pos < end) {
        const std::int8_t n = static_cast<std::int8_t>(in.data[in.pos++]);
        if (n >= 0) {
            const std::size_t count = static_cast<std::size_t>(n) + 1u;
            if (count > end - in.pos || count > width - produced) return false;
            std::memcpy(dst + produced, in.data + in.pos, count);
            in.pos += count;
            produced += count;
        } else if (n != -128) {
            const std::size_t count = static_cast<std::size_t>(1 - static_cast<int>(n));
            if (in.pos >= end || count > width - produced) return false;
            const std::uint8_t value = in.data[in.pos++];
            std::memset(dst + produced, value, count);
            produced += count;
        }
    }
    if (produced != width) return false;
    in.pos = end;
    return true;
}

// Photoshop's flattened RGB composite is matted against white. The loader's
// default flag removes that matte with integer division (scale 256, not 255).
// Zero-alpha samples keep their stored RGB; an entirely empty alpha channel
// means there was no transparency information in the composite.
void restoreCompositeAlpha(Bytes& rgba) {
    bool anyVisible = false;
    for (std::size_t p = 0; p < rgba.size(); p += 4) {
        const unsigned alpha = rgba[p + 3];
        if (!alpha) continue;
        anyVisible = true;
        if (alpha == 255) continue;
        for (std::size_t c = p; c < p + 3; ++c) {
            const unsigned ink = ((255u - rgba[c]) << 8) / alpha;
            rgba[c] = static_cast<std::uint8_t>(255u - std::min(ink, 255u));
        }
    }
    if (!anyVisible) {
        for (std::size_t p = 3; p < rgba.size(); p += 4) rgba[p] = 255;
    }
}

struct ChannelRecord {
    std::int16_t id = 0;
    std::uint32_t bytes = 0;
};

std::int32_t beI32(ByteCursor& in) { return static_cast<std::int32_t>(in.be32()); }

bool readFixed(ByteCursor& in, std::size_t count, std::string& out) {
    if (!in.need(count)) return false;
    out.assign(reinterpret_cast<const char*>(in.data + in.pos), count);
    in.pos += count;
    return true;
}

std::uint64_t readBE64(ByteCursor& in) {
    const std::uint64_t hi = in.be32();
    const std::uint64_t lo = in.be32();
    return (hi << 32) | lo;
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7f) out.push_back(static_cast<char>(cp));
    else if (cp <= 0x7ff) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0xffff) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

bool readUnicodeName(ByteCursor& block, std::string& out) {
    const std::uint32_t units = block.be32();
    if (!block.ok || units > 65535 || units > block.remaining() / 2u) return false;
    std::string decoded;
    decoded.reserve(static_cast<std::size_t>(units) * 3u);
    for (std::uint32_t i = 0; i < units; ++i) {
        std::uint32_t cp = block.be16();
        if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < units) {
            const std::uint32_t lo = readBE16(block.data + block.pos);
            if (lo >= 0xdc00 && lo <= 0xdfff) {
                block.pos += 2;
                ++i;
                cp = 0x10000u + ((cp - 0xd800u) << 10) + lo - 0xdc00u;
            } else cp = 0xfffdu;
        } else if (cp >= 0xd800 && cp <= 0xdfff) cp = 0xfffdu;
        appendUtf8(decoded, cp);
    }
    if (!block.ok) return false;
    out = std::move(decoded);
    return true;
}

bool parseAdditionalInfo(ByteCursor& extra, PsdLayerChunk& layer) {
    while (extra.remaining()) {
        if (extra.remaining() < 12) {
            while (extra.remaining()) if (extra.u8() != 0) return false;
            return extra.ok;
        }
        const std::size_t start = extra.pos;
        std::string signature, key;
        if (!readFixed(extra, 4, signature) || !readFixed(extra, 4, key) ||
            (signature != "8BIM" && signature != "8B64")) return false;
        const std::uint64_t length = signature == "8B64" ? readBE64(extra) : extra.be32();
        if (!extra.ok || length > extra.remaining() || length > 0x7fffffffu) return false;
        const auto* bytes = extra.data + extra.pos;
        ByteCursor block{bytes, static_cast<std::size_t>(length)};
        if (key == "luni") {
            if (!readUnicodeName(block, layer.name)) return false;
        } else if (key == "lyid") {
            if (length < 4) return false;
            layer.id = block.be32();
        }
        extra.pos += static_cast<std::size_t>(length);
        const std::size_t consumed = extra.pos - start;
        const std::size_t pad = (4u - (consumed & 3u)) & 3u;
        if (!extra.skip(pad)) return false;
    }
    return extra.ok;
}

bool layerMaskBounds(const PsdLayerChunk& layer, int channelId, int& x, int& y, int& width, int& height) {
    if (channelId != -2 && channelId != -3) return true;
    const auto& b = layer.maskData;
    if (b.size() < 18) return false;
    std::size_t off = 0;
    if (channelId == -3) {
        off = 18;
        const std::uint8_t flags = b[17];
        if (flags & 0x10u) {
            if (off >= b.size()) return false;
            const auto params = b[off++];
            if (params & 1u) ++off;
            if (params & 2u) off += 8;
            if (params & 4u) ++off;
            if (params & 8u) off += 8;
        }
        if (off + 18 > b.size()) return false;
        off += 2; // real mask flags and default colour precede its rectangle
    }
    const std::int64_t top = static_cast<std::int32_t>(readBE32(b.data() + off));
    const std::int64_t left = static_cast<std::int32_t>(readBE32(b.data() + off + 4));
    const std::int64_t bottom = static_cast<std::int32_t>(readBE32(b.data() + off + 8));
    const std::int64_t right = static_cast<std::int32_t>(readBE32(b.data() + off + 12));
    if (right < left || bottom < top || right - left > 16384 || bottom - top > 16384) return false;
    x = static_cast<int>(left); y = static_cast<int>(top);
    width = static_cast<int>(right - left); height = static_cast<int>(bottom - top);
    return true;
}

bool decodePsdChannel(const std::uint8_t* data, std::size_t length, int width, int height,
                      Bytes& pixels, std::string& error) {
    pixels.clear();
    if (width < 0 || height < 0 || width > int(kMaxDimension) || height > int(kMaxDimension)) {
        error = "PSD layer channel dimensions are invalid";
        return false;
    }
    const std::uint64_t count64 = static_cast<std::uint64_t>(width) * height;
    if (count64 > kMaxPixels) {
        error = "PSD layer channel exceeds the memory limit";
        return false;
    }
    if ((!width || !height) && !length) return true;
    ByteCursor in{data, length};
    const auto compression = in.be16();
    if (!in.ok) { error = "PSD layer channel header is truncated"; return false; }
    if (compression > 1) { error = "unsupported PSD layer channel compression"; return false; }
    if (!count64) return true;
    const auto count = static_cast<std::size_t>(count64);
    pixels.resize(count);
    if (compression == 0) {
        if (in.remaining() < count) { error = "PSD raw layer channel is truncated"; return false; }
        std::memcpy(pixels.data(), in.data + in.pos, count);
        return true;
    }
    const std::size_t rows = static_cast<std::size_t>(height);
    if (rows > in.remaining() / 2u) { error = "PSD layer RLE table is truncated"; return false; }
    const auto* counts = in.data + in.pos;
    in.skip(rows * 2);
    for (std::size_t y = 0; y < rows; ++y) {
        if (!decodePackBitsRow(in, readBE16(counts + 2*y), width, pixels.data() + y*width)) {
            error = "PSD layer RLE row is malformed";
            return false;
        }
    }
    return true;
}

bool parseLayerMaskSection(ByteCursor& section, PsdDocument& out, std::string& error) {
    if (!section.remaining()) return true;
    const std::uint32_t infoLength = section.be32();
    if (!section.ok || infoLength > section.remaining()) { error = "PSD layer info section is truncated"; return false; }
    ByteCursor info{section.data + section.pos, infoLength};
    section.pos += infoLength;
    if (infoLength) {
        const auto signedCount = info.bei16();
        if (!info.ok || signedCount == std::numeric_limits<std::int16_t>::min()) {
            error = "PSD layer count is invalid"; return false;
        }
        const int count = signedCount < 0 ? -signedCount : signedCount;
        if (count > 4096) { error = "PSD layer count exceeds the supported limit"; return false; }
        std::vector<std::vector<ChannelRecord>> records(static_cast<std::size_t>(count));
        out.layers.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            PsdLayerChunk layer;
            const std::int32_t top = beI32(info);
            const std::int32_t left = beI32(info);
            const std::int32_t bottom = beI32(info);
            const std::int32_t right = beI32(info);
            const auto channels = info.be16();
            const std::int64_t h = static_cast<std::int64_t>(bottom) - top;
            const std::int64_t w = static_cast<std::int64_t>(right) - left;
            if (!info.ok || h < 0 || w < 0 || h > 16384 || w > 16384 || channels > 64) {
                error = "PSD layer record has invalid bounds or channels"; return false;
            }
            layer.x = left; layer.y = top; layer.width = static_cast<int>(w); layer.height = static_cast<int>(h);
            layer.channels.reserve(channels);
            records[static_cast<std::size_t>(i)].reserve(channels);
            for (std::uint32_t c = 0; c < channels; ++c) {
                ChannelRecord r;
                r.id = info.bei16();
                r.bytes = info.be32();
                if (!info.ok) { error = "PSD layer channel record is truncated"; return false; }
                records[static_cast<std::size_t>(i)].push_back(r);
            }
            std::string signature;
            if (!readFixed(info, 4, signature) || (signature != "8BIM" && signature != "8B64") ||
                !readFixed(info, 4, layer.blendMode)) {
                error = "PSD layer blend record is malformed"; return false;
            }
            layer.opacity = info.u8();
            layer.clipping = info.u8();
            layer.flags = info.u8();
            info.u8();
            const auto extraLength = info.be32();
            if (!info.ok || extraLength > info.remaining()) { error = "PSD layer extra data is truncated"; return false; }
            ByteCursor extra{info.data + info.pos, extraLength};
            info.pos += extraLength;
            const auto maskLength = extra.be32();
            if (!extra.ok || maskLength > extra.remaining()) { error = "PSD layer mask data is truncated"; return false; }
            layer.maskData.assign(extra.data + extra.pos, extra.data + extra.pos + maskLength);
            extra.pos += maskLength;
            const auto rangesLength = extra.be32();
            if (!extra.ok || rangesLength > extra.remaining()) { error = "PSD layer blend ranges are truncated"; return false; }
            layer.blendingRanges.assign(extra.data + extra.pos, extra.data + extra.pos + rangesLength);
            extra.pos += rangesLength;
            const auto nameLength = extra.u8();
            if (!extra.ok || nameLength > extra.remaining()) { error = "PSD layer name is truncated"; return false; }
            layer.name.assign(reinterpret_cast<const char*>(extra.data + extra.pos), nameLength);
            extra.pos += nameLength;
            const std::size_t pascalBytes = static_cast<std::size_t>(nameLength) + 1u;
            const std::size_t pad = (4u - (pascalBytes & 3u)) & 3u;
            if (!extra.skip(pad) || !parseAdditionalInfo(extra, layer)) { error = "PSD layer additional info is malformed"; return false; }
            layer.visible = (layer.flags & 2u) == 0;
            if (!layer.maskData.empty()) {
                if (layer.maskData.size() < 18) { error = "PSD layer mask header is truncated"; return false; }
                layer.maskDefaultColor = layer.maskData[16];
                layer.maskFlags = layer.maskData[17];
            }
            out.layers.push_back(std::move(layer));
        }
        std::uint64_t remainingBytes = kMaxRgbaBytes;
        for (std::size_t i = 0; i < out.layers.size(); ++i) {
            auto& layer = out.layers[i];
            for (const auto& record : records[i]) {
                if (record.bytes > info.remaining()) { error = "PSD layer channel data is truncated"; return false; }
                PsdChannel channel{record.id, layer.x, layer.y, layer.width, layer.height, {}};
                if (!layerMaskBounds(layer, record.id, channel.x, channel.y, channel.width, channel.height)) {
                    error = "PSD layer mask bounds are malformed"; return false;
                }
                const auto bytes = std::uint64_t(channel.width) * channel.height;
                if (bytes > remainingBytes) { error = "PSD layer data exceeds the memory limit"; return false; }
                remainingBytes -= bytes;
                if (!decodePsdChannel(info.data + info.pos, record.bytes, channel.width, channel.height,
                                      channel.samples, error)) return false;
                layer.channels.push_back(std::move(channel));
                info.pos += record.bytes;
            }
        }
    }
    if (section.remaining()) {
        const auto globalMaskLength = section.be32();
        if (!section.ok || globalMaskLength > section.remaining() || !section.skip(globalMaskLength)) {
            error = "PSD global layer mask is truncated"; return false;
        }
        while (section.remaining()) {
            if (section.remaining() < 12) { error = "PSD global layer info is malformed"; return false; }
            std::string signature, key;
            if (!readFixed(section, 4, signature) || (signature != "8BIM" && signature != "8B64") || !readFixed(section, 4, key)) {
                error = "PSD global layer info signature is invalid"; return false;
            }
            const std::uint64_t length = signature == "8B64" ? readBE64(section) : section.be32();
            if (!section.ok || length > section.remaining() || length > 0x7fffffffu) {
                error = "PSD global layer info is truncated"; return false;
            }
            section.skip(static_cast<std::size_t>(length));
            const auto pad = (4u - (static_cast<std::size_t>(length) & 3u)) & 3u;
            if (!section.skip(pad)) { error = "PSD global layer info padding is truncated"; return false; }
        }
    }
    return true;
}

enum class ImagePart { composite, layers };

std::uint32_t loadPsd(const Bytes& psd, PsdDocument& out, std::string* error, ImagePart part) {
    out = PsdDocument{};
    if (error) error->clear();

    if (psd.size() < 26) return fail(out, error, kPsdErrorBadSignature, "PSD header is truncated");
    if (std::memcmp(psd.data(), "8BPS", 4) != 0)
        return fail(out, error, kPsdErrorBadSignature, "not a PSD/PSB file (missing 8BPS signature)");

    ByteCursor in{psd.data(), psd.size(), 4, true};
    out.signature = "8BPS";
    out.version = in.be16();
    if (!in.ok) return fail(out, error, kPsdErrorFormat, "PSD version is truncated");
    if (out.version == 2)
        return fail(out, error, kPsdErrorUnsupported,
                    "PSB (8BPS version 2) is not supported; only 8-bit RGB/RGBA/CMYK PSD is supported");
    if (out.version != 1)
        return fail(out, error, kPsdErrorUnsupported, "unsupported PSD version");
    if (!in.skip(6)) return fail(out, error, kPsdErrorFormat, "PSD reserved header field is truncated");

    const std::uint32_t channels = in.be16();
    const std::uint32_t height = in.be32();
    const std::uint32_t width = in.be32();
    const std::uint32_t depth = in.be16();
    const std::uint32_t colorMode = in.be16();
    if (!in.ok) return fail(out, error, kPsdErrorFormat, "PSD header fields are truncated");
    if (width == 0 || height == 0)
        return fail(out, error, kPsdErrorLimit, "PSD has zero width or height");
    if (width > kMaxDimension || height > kMaxDimension)
        return fail(out, error, kPsdErrorLimit, "PSD dimensions exceed the supported limit");
    const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
    if (pixels > kMaxPixels)
        return fail(out, error, kPsdErrorLimit, "PSD pixel count exceeds the supported limit");
    if (depth != 8)
        return fail(out, error, kPsdErrorUnsupported, "only 8-bit PSD images are supported");
    if (colorMode != 3 && colorMode != 4)
        return fail(out, error, kPsdErrorUnsupported,
                    "only RGB (mode 3) and CMYK (mode 4) PSD images are supported");
    if (colorMode == 3) {
        if (channels != 3 && channels != 4)
            return fail(out, error, kPsdErrorUnsupported,
                        "only 3 (RGB) or 4 (RGBA) channels are supported in RGB mode");
    } else if (channels != 4) {
        return fail(out, error, kPsdErrorUnsupported,
                    "only 4 (CMYK) channels are supported in CMYK mode");
    }
    if (pixels * 4u > kMaxRgbaBytes)
        return fail(out, error, kPsdErrorLimit, "PSD decoded image exceeds the memory limit");

    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.channels = static_cast<int>(channels);
    out.depth = static_cast<int>(depth);
    out.colorMode = static_cast<int>(colorMode);

    // Color-mode data and image resources precede the nested layer/mask block.
    for (int section = 0; section < 2; ++section) {
        if (!in.need(4)) return fail(out, error, kPsdErrorFormat, "PSD section length is truncated");
        const std::uint32_t len = in.be32();
        if (!in.skip(len)) return fail(out, error, kPsdErrorFormat, "PSD section extends past end of file");
    }
    if (!in.need(4)) return fail(out, error, kPsdErrorFormat, "PSD layer/mask section length is truncated");
    const std::uint32_t layerMaskLength = in.be32();
    if (!in.ok || layerMaskLength > in.remaining())
        return fail(out, error, kPsdErrorFormat, "PSD layer/mask section extends past end of file");
    if (part == ImagePart::layers) {
        ByteCursor layerMask{in.data + in.pos, layerMaskLength};
        std::string layerError;
        if (!parseLayerMaskSection(layerMask, out, layerError)) {
            out.layers.clear();
            return fail(out, error, kPsdErrorFormat, layerError);
        }
        return 0;
    }
    if (!in.skip(layerMaskLength)) return fail(out, error, kPsdErrorFormat, "PSD layer/mask section is truncated");
    if (!in.need(2)) return fail(out, error, kPsdErrorFormat, "PSD image data is missing");
    out.sourceCompression = in.be16();
    if (out.sourceCompression > 1)
        return fail(out, error, kPsdErrorUnsupported, "unsupported PSD compression (expected raw or PackBits)");
    const std::size_t planeBytes = static_cast<std::size_t>(pixels);
    if (out.sourceCompression == 0) {
        const std::size_t needed = planeBytes * channels;
        if (in.remaining() < needed)
            return fail(out, error, kPsdErrorFormat, "PSD raw image data is truncated");
        out.rgba.assign(planeBytes * 4u, 0xffu);
        const std::uint8_t* planes = in.data + in.pos;
        if (colorMode == 4) {
            // PSD stores CMYK inverted: 0 = 100% ink, 255 = 0% ink. The stored
            // value is therefore the "no ink" amount, so R/G/B = C/M/Y * K / 255.
            const std::uint8_t* k = planes + planeBytes * 3;
            for (std::size_t i = 0; i < planeBytes; ++i) {
                const std::uint32_t vk = k[i];
                out.rgba[i * 4 + 0] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(planes[i]) * vk + 127u) / 255u);
                out.rgba[i * 4 + 1] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(planes[planeBytes + i]) * vk + 127u) / 255u);
                out.rgba[i * 4 + 2] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(planes[planeBytes * 2 + i]) * vk + 127u) / 255u);
            }
        } else {
            for (std::size_t i = 0; i < planeBytes; ++i) {
                out.rgba[i * 4 + 0] = planes[i];
                out.rgba[i * 4 + 1] = planes[planeBytes + i];
                out.rgba[i * 4 + 2] = planes[planeBytes * 2 + i];
                if (channels == 4) out.rgba[i * 4 + 3] = planes[planeBytes * 3 + i];
            }
        }
        if (colorMode == 3 && channels == 4) restoreCompositeAlpha(out.rgba);
        return 0;
    }

    // PackBits RLE: channels * height 16-bit row byte counts, then rows.
    const std::uint64_t rowCount = static_cast<std::uint64_t>(channels) * height;
    if (rowCount > (std::numeric_limits<std::size_t>::max() / 2u))
        return fail(out, error, kPsdErrorLimit, "PSD RLE row table is too large");
    const std::size_t tableBytes = static_cast<std::size_t>(rowCount) * 2u;
    if (in.remaining() < tableBytes)
        return fail(out, error, kPsdErrorFormat, "PSD RLE row length table is truncated");
    std::vector<std::uint16_t> rowCounts(static_cast<std::size_t>(rowCount));
    std::uint64_t encodedBytes = 0;
    for (auto& count : rowCounts) {
        count = in.be16();
        if (!count) return fail(out, error, kPsdErrorFormat, "PSD RLE row has zero encoded length");
        encodedBytes += count;
    }
    if (!in.ok || encodedBytes > in.remaining())
        return fail(out, error, kPsdErrorFormat, "PSD PackBits row is malformed or truncated");

    out.rgba.assign(planeBytes * 4u, 0xffu);
    std::vector<std::uint8_t> plane(planeBytes);
    for (std::uint32_t c = 0; c < channels; ++c) {
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::size_t count = rowCounts[static_cast<std::size_t>(c) * height + y];
            std::uint8_t* row = plane.data() + static_cast<std::size_t>(y) * width;
            if (!decodePackBitsRow(in, count, width, row))
                return fail(out, error, kPsdErrorFormat, "PSD PackBits row is malformed or truncated");
        }
        if (colorMode == 4 && c == 3) {
            // First three planes already hold stored C/M/Y values in RGBA slots.
            for (std::size_t i = 0; i < planeBytes; ++i) {
                const std::uint32_t vk = plane[i];
                out.rgba[i * 4 + 0] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(out.rgba[i * 4 + 0]) * vk + 127u) / 255u);
                out.rgba[i * 4 + 1] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(out.rgba[i * 4 + 1]) * vk + 127u) / 255u);
                out.rgba[i * 4 + 2] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(out.rgba[i * 4 + 2]) * vk + 127u) / 255u);
            }
        } else {
            for (std::size_t i = 0; i < planeBytes; ++i) {
                out.rgba[i * 4 + c] = plane[i];
            }
        }
    }
    if (colorMode == 3 && channels == 4) restoreCompositeAlpha(out.rgba);
    return 0;
}

} // namespace

std::uint32_t cpPsdLoaderLoad(const Bytes& psd, PsdDocument& out, std::string* error) {
    return loadPsd(psd, out, error, ImagePart::composite);
}

std::uint32_t loadPsdLayers(const Bytes& psd, PsdDocument& out, std::string* error) {
    return loadPsd(psd, out, error, ImagePart::layers);
}

} // namespace artemis::emote
