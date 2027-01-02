// Exactly one implementation of each rasterizer, shared by all scene clients.
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_ONLY_GIF
#define STBI_MAX_DIMENSIONS 16384
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include "jpeg.hpp"
#include "png_metadata.hpp"
#include "../resources/resource_codec.hpp"

#include <algorithm>
#include <climits>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace artemis::image {
void PixelRelease::operator()(std::uint8_t* pixels) const { stbi_image_free(pixels); }

namespace {

constexpr std::size_t kMaxTextBytes = 4u << 20;
constexpr std::size_t kMaxChunks = 4096;

struct Chunk {
    const std::uint8_t* type = nullptr;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
};

bool isChunk(const Chunk& chunk, const char (&tag)[5]) {
    return std::equal(chunk.type, chunk.type + 4, tag);
}

bool validKeyword(const std::uint8_t* keyword, std::size_t length) {
    if (length == 0 || length > 79) return false;
    for (std::size_t i = 0; i < length; ++i) {
        const std::uint8_t c = keyword[i];
        if (c < 32 || (c >= 127 && c <= 160)) return false;
    }
    if (keyword[0] == 32 || keyword[length - 1] == 32) return false;
    for (std::size_t i = 1; i < length; ++i) {
        if (keyword[i] == 32 && keyword[i - 1] == 32) return false;
    }
    return true;
}

bool inflateText(const std::uint8_t* data, std::size_t size, std::string& text) {
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) return false;
    std::vector<std::uint8_t> out;
    std::uint8_t buffer[8192];
    const std::size_t inSize = std::min<std::size_t>(size, std::numeric_limits<uInt>::max());
    stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    stream.avail_in = static_cast<uInt>(inSize);
    int status = Z_OK;
    while (status == Z_OK || status == Z_BUF_ERROR) {
        stream.next_out = buffer;
        stream.avail_out = sizeof(buffer);
        status = inflate(&stream, Z_NO_FLUSH);
        const std::size_t produced = sizeof(buffer) - stream.avail_out;
        if (out.size() > kMaxTextBytes - produced) {
            inflateEnd(&stream);
            return false;
        }
        out.insert(out.end(), buffer, buffer + produced);
        if (status == Z_STREAM_END) break;
        if (status == Z_BUF_ERROR && produced == 0) break;
        if (status != Z_OK) break;
    }
    const bool complete = status == Z_STREAM_END && stream.avail_in == 0 && inSize == size;
    inflateEnd(&stream);
    if (!complete) return false;
    text.assign(out.begin(), out.end());
    return true;
}

bool parseTextChunk(const Chunk& chunk, PngComments& out, std::size_t& remaining) {
    if (!isChunk(chunk, "tEXt") && !isChunk(chunk, "zTXt") && !isChunk(chunk, "iTXt")) return false;
    const std::uint8_t* data = chunk.data;
    const std::size_t size = chunk.size;
    std::size_t separator = 0;
    while (separator < size && data[separator] != 0) ++separator;
    if (separator >= size || !validKeyword(data, separator)) return true; // skip invalid ancillary
    const std::string key(reinterpret_cast<const char*>(data), separator);
    std::size_t pos = separator + 1;
    std::string text;
    if (isChunk(chunk, "tEXt")) {
        if (pos > size || size - pos > kMaxTextBytes) return true;
        text.assign(reinterpret_cast<const char*>(data + pos), size - pos);
    } else if (isChunk(chunk, "zTXt")) {
        if (pos >= size || data[pos] != 0) return true;
        ++pos;
        if (pos >= size) return true;
        if (!inflateText(data + pos, size - pos, text)) return true;
    } else {
        if (pos + 2 > size) return true;
        const std::uint8_t compressed = data[pos];
        const std::uint8_t method = data[pos + 1];
        if (compressed > 1 || method != 0) return true;
        pos += 2;
        std::size_t languageEnd = pos;
        while (languageEnd < size && data[languageEnd] != 0) ++languageEnd;
        if (languageEnd >= size) return true;
        pos = languageEnd + 1;
        std::size_t translatedEnd = pos;
        while (translatedEnd < size && data[translatedEnd] != 0) ++translatedEnd;
        if (translatedEnd >= size) return true;
        pos = translatedEnd + 1;
        if (compressed == 0) {
            if (size - pos > kMaxTextBytes) return true;
            text.assign(reinterpret_cast<const char*>(data + pos), size - pos);
        } else if (!inflateText(data + pos, size - pos, text)) {
            return true;
        }
    }
    if (text.size() > remaining) return false;
    remaining -= text.size();
    out[key] = std::move(text);
    return true;
}

} // namespace

bool readPngMetadata(const std::uint8_t* data, std::size_t size, PngComments& out, std::string& error) {
    res::StreamReader source(data, size);
    return readPngMetadata(source, out, error);
}

bool readPngMetadata(ResourceStream& source, PngComments& out, std::string& error) {
    out.clear();
    error.clear();
    PngComments pending;
    static constexpr std::uint8_t signature[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    std::uint8_t header[8];
    if (!source.readBytes(header, sizeof header) || !std::equal(header, header + 8, signature)) {
        error = "not a PNG file";
        return false;
    }
    bool sawHeader = false, sawPalette = false, sawData = false, endOfData = false;
    std::uint8_t colorType = 0, bitDepth = 0;
    std::size_t chunks = 0;
    std::size_t remaining = kMaxTextBytes;
    Bytes block;
    while (source.remaining()) {
        if (++chunks > kMaxChunks || source.remaining() < 12 || !source.readBytes(header, sizeof header)) {
            error = "truncated PNG chunk";
            return false;
        }
        const auto length = res::loadBE32(header);
        if (length > 0x7fffffffu || length > source.remaining() - 4) {
            error = "PNG chunk exceeds input";
            return false;
        }
        Chunk chunk{header + 4, nullptr, length};
        if (!sawHeader && (!isChunk(chunk, "IHDR") || length != 13)) {
            error = "missing IHDR";
            return false;
        }
        const bool text = isChunk(chunk, "tEXt") || isChunk(chunk, "zTXt") || isChunk(chunk, "iTXt");
        // Only IHDR and text need contiguous data. In particular do not
        // buffer IDAT or allocate a chunk-sized block just to check the CRC.
        if (text && length > 2 * kMaxTextBytes) {
            error = "PNG text exceeds memory limit";
            return false;
        }
        const bool retain = !sawHeader || text;
        const auto capacity = retain ? length : std::min<std::uint32_t>(length, 16384);
        block.resize(capacity);
        auto crc = crc32(0, chunk.type, 4);
        for (auto left = length; left;) {
            const auto take = std::min(left, capacity);
            if (!source.readBytes(block.data(), take)) {
                error = "truncated PNG payload";
                return false;
            }
            crc = crc32(crc, block.data(), take);
            left -= take;
        }
        chunk.data = block.data();
        std::uint8_t crcBytes[4];
        if (!source.readBytes(crcBytes, sizeof crcBytes)) {
            error = "truncated PNG CRC";
            return false;
        }
        const bool critical = (chunk.type[0] & 0x20) == 0;
        if (sawData && !isChunk(chunk, "IDAT")) endOfData = true;
        if (res::loadBE32(crcBytes) != crc) {
            if (critical) {
                error = "PNG critical chunk CRC mismatch";
                return false;
            }
            continue;
        }
        if (!sawHeader) {
            const auto width = res::loadBE32(chunk.data);
            const auto height = res::loadBE32(chunk.data + 4);
            const std::uint8_t depth = chunk.data[8];
            const std::uint8_t color = chunk.data[9];
            bool validDepth = depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
            if (color == 2 || color == 4 || color == 6) validDepth = validDepth && (depth == 8 || depth == 16);
            else if (color == 3) validDepth = validDepth && depth != 16;
            else if (color != 0 && color != 3) validDepth = false;
            if (width == 0 || height == 0 || !validDepth ||
                chunk.data[10] != 0 || chunk.data[11] != 0 || chunk.data[12] > 1) {
                error = "invalid IHDR";
                return false;
            }
            sawHeader = true;
            colorType = color;
            bitDepth = depth;
        } else if (isChunk(chunk, "PLTE")) {
            if (sawPalette || sawData || colorType == 0 || colorType == 4 ||
                !length || length > 768 || length % 3 ||
                (colorType == 3 && length / 3 > (1u << bitDepth))) {
                error = "invalid PNG palette";
                return false;
            }
            sawPalette = true;
        } else if (isChunk(chunk, "IDAT")) {
            if (endOfData || (colorType == 3 && !sawPalette)) {
                error = "misplaced IDAT or missing palette";
                return false;
            }
            sawData = true;
        } else if (text) {
            if (!parseTextChunk(chunk, pending, remaining)) {
                error = "PNG text exceeds memory limit";
                return false;
            }
        } else if (isChunk(chunk, "IEND")) {
            if (length == 0 && sawData) {
                out.swap(pending);
                return true;
            }
            error = sawData ? "invalid IEND" : "missing IDAT";
            return false;
        } else if (isChunk(chunk, "IHDR")) {
            error = "duplicate IHDR";
            return false;
        } else if (critical) {
            error = "unrecognized critical PNG chunk";
            return false;
        }
    }
    error = "truncated PNG";
    return false;
}

bool encodePngRgbaWithMetadata(const std::uint8_t* rgba, std::uint32_t width,
                               std::uint32_t height,
                               const std::map<std::string, std::string>& textChunks,
                               std::vector<std::uint8_t>& png, std::string& error) {
    error.clear();
    if (!artemis::res::encodePngRgbaWithText(rgba, width, height, png, textChunks)) {
        error = "cannot encode PNG";
        return false;
    }
    if (textChunks.empty()) return true;
    PngComments decoded;
    if (!readPngMetadata(png.data(), png.size(), decoded, error)) return false;
    for (const auto& entry : textChunks) {
        if (entry.first.size() > 79 || decoded.find(entry.first) == decoded.end() ||
            decoded.at(entry.first) != entry.second) {
            error = "PNG metadata verification failed";
            return false;
        }
    }
    return true;
}

} // namespace artemis::image
