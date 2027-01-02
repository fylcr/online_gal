// Independent C++17 implementation of the Artemis resource layer.
// Implements Resources::mount/read/exists/save/restore for PF8 containers,
// loose local files, and isolated save storage.

#include "artemis/runtime.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <sys/stat.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include <zlib.h>

#include "resource_codec.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include "remote_catalog.hpp"
#endif

namespace artemis {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kChunkBytes = 64u * 1024u;
// Limit allocations, not the length of a seekable package. PF8 offsets and
// sizes are separate uint32 fields; a package can extend past the 4 GiB mark.
constexpr std::uint64_t kMaxFileBytes = 1ull << 30;
constexpr std::uint64_t kMaxPackBytes = 2ull * UINT32_MAX;
constexpr std::uint64_t kMaxInflateBytes = 512ull << 20;
constexpr std::size_t kMaxNameBytes = 1u << 20;
#ifdef __EMSCRIPTEN__
constexpr const char* kSaveDatabase = "artemis-cpp-trial-v1";
#endif

inline std::uint32_t readLE32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::string asciiLower(std::string s) {
    for (char& c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
    }
    return s;
}

// Normalize a resource/slot path: slashes unified, duplicate separators and
// "." removed, ".." resolved only while staying inside the virtual root.
// Returns false on invalid input or an escape above root.
bool normalizeRelative(const std::string& input, std::string& out, bool slot) {
    out.clear();
    if (input.empty()) return false;
    if (input.find('\0') != std::string::npos) return false;
    std::vector<std::string> parts;
    std::string part;
    auto flush = [&]() -> bool {
        if (part.empty() || part == ".") {
            part.clear();
            return true;
        }
        if (part == "..") {
            if (parts.empty()) return false;
            parts.pop_back();
            part.clear();
            return true;
        }
        if (slot) {
            for (unsigned char c : part) {
                if (c < 0x20 || c == ':') return false;
            }
        }
        parts.push_back(part);
        part.clear();
        return true;
    };
    for (char ch : input) {
        if (ch == '\\' || ch == '/') {
            if (!flush()) return false;
        } else {
            part.push_back(ch);
        }
    }
    if (!flush()) return false;
    if (parts.empty()) return false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) out.push_back('/');
        out += parts[i];
    }
    return true;
}

// Convert a pack entry name to a canonical relative key. Entry names in the
// shipped pack use backslashes; treat them like slashes and keep UTF-8 intact.
bool normalizePackName(const std::string& name, std::string& out) {
    return normalizeRelative(name, out, false);
}

inline std::uint32_t rotl32(std::uint32_t x, unsigned n) {
    return (x << n) | (x >> (32u - n));
}

// SHA-1 used by the PF8 key derivation: key = SHA1(index bytes [7, dataStart)).
void sha1(const std::uint8_t* data, std::size_t len, std::array<std::uint8_t, 20>& out) {
    std::uint32_t h0 = 0x67452301u;
    std::uint32_t h1 = 0xefcdab89u;
    std::uint32_t h2 = 0x98badcfeu;
    std::uint32_t h3 = 0x10325476u;
    std::uint32_t h4 = 0xc3d2e1f0u;

    auto process = [&](const std::uint8_t* block) {
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<std::uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        std::uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5a827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ed9eba1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8f1bbcdcu;
            } else {
                f = b ^ c ^ d;
                k = 0xca62c1d6u;
            }
            const std::uint32_t temp = rotl32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    };

    std::size_t pos = 0;
    while (len - pos >= 64) {
        process(data + pos);
        pos += 64;
    }
    std::array<std::uint8_t, 128> tail{};
    const std::size_t rem = len - pos;
    if (rem != 0) std::memcpy(tail.data(), data + pos, rem);
    tail[rem] = 0x80;
    const std::size_t total = (rem + 1 + 8 <= 64) ? 64 : 128;
    const std::uint64_t bits = static_cast<std::uint64_t>(len) * 8u;
    for (int i = 0; i < 8; ++i) {
        tail[total - 1 - static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(bits >> (8 * i));
    }
    process(tail.data());
    if (total == 128) process(tail.data() + 64);

    const std::uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 4; ++j) {
            out[static_cast<std::size_t>(i * 4 + j)] =
                static_cast<std::uint8_t>(hs[i] >> (24 - 8 * j));
        }
    }
}

// The standalone page registers immutable File / HTTP sources and creates only
// namespace entries in MEMFS. The original loader supplies a real /root.pfs.
#if defined(__EMSCRIPTEN__) && !defined(ARTEMIS_ORIGINAL_LOADER)
constexpr std::size_t kMaxMappedSlice = 4u << 20;

EM_JS(double, mappedSize, (const char* path), {
    const file = Module['artemisFiles']?.get(UTF8ToString(path));
    if (!file) return -1;
    return Number.isSafeInteger(file.size) && file.size >= 0 ? file.size : -2;
});

EM_ASYNC_JS(int, mappedRead, (const char* path, double offset, unsigned length, void* out), {
    try {
        const file = Module['artemisFiles'].get(UTF8ToString(path));
        if (!file || offset + length > file.size) return 0;
        const bytes = await file.read(offset, length);
        if (!(bytes instanceof Uint8Array) || bytes.length !== length) return 0;
        // Do not retain a view across suspension: an intervening allocation may grow memory.
        HEAPU8.set(bytes, out >>> 0);
        return 1;
    } catch (ex) {
        console.error('Artemis range read:', ex);
        return 0;
    }
});
#endif

std::uintmax_t fileSize(const fs::path& path, std::error_code& error) {
#if defined(__EMSCRIPTEN__) && !defined(ARTEMIS_ORIGINAL_LOADER)
    const double size = mappedSize(path.c_str());
    if (size >= 0) {
        error.clear();
        return static_cast<std::uintmax_t>(size);
    }
    if (size != -1) {
        error = std::make_error_code(std::errc::value_too_large);
        return 0;
    }
#endif
    return fs::file_size(path, error);
}

bool readFileRange(const fs::path& path, std::uint64_t offset, std::uint64_t length,
                   Bytes& out, std::string& error) {
    out.clear();
    if (length > kMaxFileBytes ||
        length > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "local file range too large: " + path.u8string();
        return false;
    }
    if (length == 0) return true;
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        error = "local file offset out of range: " + path.u8string();
        return false;
    }
#if defined(__EMSCRIPTEN__) && !defined(ARTEMIS_ORIGINAL_LOADER)
    const double mapped = mappedSize(path.c_str());
    if (mapped != -1) {
        if (mapped < 0 || offset > mapped || length > mapped - offset) {
            error = "range outside mapped file: " + path.u8string();
            return false;
        }
        out.resize(static_cast<std::size_t>(length));
        for (std::size_t pos = 0; pos < out.size();) {
            const auto count = std::min(kMaxMappedSlice, out.size() - pos);
            trace("resources", "range-offset", path.native(), offset + pos);
            if (!mappedRead(path.c_str(), offset + pos, count, out.data() + pos)) {
                error = "range read failed: " + path.u8string();
                out.clear();
                return false;
            }
            trace("resources", "range-read", path.native(), count);
            pos += count;
        }
        return true;
    }
#endif
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open local file: " + path.u8string();
        return false;
    }
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in) {
        error = "cannot seek local file: " + path.u8string();
        return false;
    }
    out.resize(static_cast<std::size_t>(length));
    std::size_t pos = 0;
    while (pos < out.size()) {
        const std::size_t chunk = std::min<std::size_t>(kChunkBytes, out.size() - pos);
        in.read(reinterpret_cast<char*>(out.data() + pos), static_cast<std::streamsize>(chunk));
        if (in.gcount() != static_cast<std::streamsize>(chunk)) {
            error = "short read on local file: " + path.u8string();
            out.clear();
            return false;
        }
        pos += chunk;
    }
    return true;
}

bool readLocalFile(const fs::path& path, Bytes& out, std::string& error) {
    std::error_code ec;
    const auto size = fileSize(path, ec);
    if (ec) {
        error = "cannot determine local file size: " + path.u8string();
        return false;
    }
    return readFileRange(path, 0, size, out, error);
}

bool inflateBuffer(const Bytes& in, Bytes& out, std::string& error) {
    z_stream zs{};
    if (inflateInit2(&zs, 15 + 32) != Z_OK) {
        error = "zlib inflateInit2 failed";
        return false;
    }
    out.clear();
    std::array<std::uint8_t, kChunkBytes> buffer{};
    std::size_t inPos = 0;
    bool finished = false;
    while (!finished) {
        if (zs.avail_in == 0 && inPos < in.size()) {
            const std::size_t chunk = std::min<std::size_t>(kChunkBytes, in.size() - inPos);
            zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(in.data() + inPos));
            zs.avail_in = static_cast<uInt>(chunk);
            inPos += chunk;
        }
        zs.next_out = reinterpret_cast<Bytef*>(buffer.data());
        zs.avail_out = static_cast<uInt>(buffer.size());
        const int ret = inflate(&zs, Z_NO_FLUSH);
        const std::size_t produced = buffer.size() - static_cast<std::size_t>(zs.avail_out);
        if (produced != 0) {
            if (static_cast<std::uint64_t>(out.size()) + produced > kMaxInflateBytes) {
                inflateEnd(&zs);
                error = "decompressed resource exceeds size limit";
                return false;
            }
            out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(produced));
        }
        if (ret == Z_STREAM_END) {
            finished = true;
        } else if (ret == Z_OK) {
            if (produced == 0 && zs.avail_in == 0 && inPos >= in.size()) {
                inflateEnd(&zs);
                error = "truncated compressed resource";
                return false;
            }
        } else if (ret == Z_BUF_ERROR) {
            if (zs.avail_in == 0 && inPos >= in.size() && produced == 0) {
                inflateEnd(&zs);
                error = "truncated compressed resource";
                return false;
            }
        } else {
            inflateEnd(&zs);
            error = "zlib inflate failed: " + std::string(zs.msg ? zs.msg : "corrupt stream");
            return false;
        }
    }
    inflateEnd(&zs);
    return true;
}

bool looksLikeGzip(const Bytes& data) {
    return data.size() >= 2 && data[0] == 0x1f && data[1] == 0x8b;
}

bool looksLikeZlib(const Bytes& data) {
    if (data.size() < 2) return false;
    const unsigned int cmf = data[0];
    const unsigned int flg = data[1];
    if ((cmf & 0x0f) != 8) return false;
    if ((cmf >> 4) > 7) return false;
    return ((cmf * 256u + flg) % 31u) == 0;
}

bool hasSuffixFolded(const std::string& path, const char* suffix) {
    const std::string lower = asciiLower(path);
    const std::size_t n = std::strlen(suffix);
    return lower.size() >= n && lower.compare(lower.size() - n, n, suffix) == 0;
}

// Transparently expand gzip/zlib payloads when clearly signalled. Raw game
// assets are otherwise returned byte-for-byte unchanged.
bool postProcessPayload(const std::string& path, Bytes& data, std::string& error) {
    const bool gz = looksLikeGzip(data) || hasSuffixFolded(path, ".gz");
    const bool zl = !gz && (hasSuffixFolded(path, ".zlib") || hasSuffixFolded(path, ".zz"));
    if (!gz && !zl) return true;
    if (zl && !looksLikeZlib(data)) {
        error = "resource has compressed extension but invalid zlib header";
        return false;
    }
    Bytes expanded;
    if (!inflateBuffer(data, expanded, error)) return false;
    data.swap(expanded);
    return true;
}

struct PackEntry {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::string name;
};

struct Pack {
    bool inMemory = false;
    fs::path filePath;          // local pack: seek/read on demand
    Bytes container;            // network-mounted pack: kept as delivered bytes
    std::uint64_t fileSize = 0;
    std::uint64_t dataStart = 0;
    std::array<std::uint8_t, 20> key{};
    std::string source;
    std::unordered_map<std::string, PackEntry> exact;
    std::unordered_map<std::string, PackEntry> folded;
};

// Parse the PF8 index region bytes [7, 7 + index_size) and validate separation
// from the payload region. Trailing directory bytes inside the hashed index
// are allowed; record names and payloads must stay within their own regions.
bool parsePackIndex(const std::uint8_t* index, std::size_t indexLen,
                    std::uint64_t baseOffset, std::uint64_t dataStart,
                    std::uint64_t totalSize, const std::string& source,
                    Pack& pack, std::string& error) {
    if (index == nullptr || indexLen < 4) {
        error = "pack index too small: " + source;
        return false;
    }
    const std::uint32_t count = readLE32(index);
    if (count == 0 || static_cast<std::uint64_t>(count) > 10000000ull) {
        error = "invalid pack entry count: " + source;
        return false;
    }
    if (static_cast<std::uint64_t>(count) * 16ull > static_cast<std::uint64_t>(indexLen - 4)) {
        error = "pack entry table overruns index: " + source;
        return false;
    }
    Pack parsed;
    parsed.source = source;
    parsed.dataStart = dataStart;
    parsed.fileSize = totalSize;
    sha1(index, indexLen, parsed.key);
    parsed.exact.reserve(count);
    parsed.folded.reserve(count);
    std::size_t pos = 4;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (pos + 4 > indexLen) {
            error = "truncated pack entry name length: " + source;
            return false;
        }
        const std::uint32_t nameLen = readLE32(index + pos);
        pos += 4;
        if (nameLen > kMaxNameBytes ||
            static_cast<std::uint64_t>(nameLen) + 12ull > static_cast<std::uint64_t>(indexLen - pos)) {
            error = "truncated pack entry record: " + source;
            return false;
        }
        std::string rawName(reinterpret_cast<const char*>(index + pos), nameLen);
        pos += nameLen;
        if (rawName.find('\0') != std::string::npos) {
            error = "pack entry name contains NUL: " + source;
            return false;
        }
        const std::uint32_t flags = readLE32(index + pos);
        (void)flags; // observed 0; kept for format compatibility
        const std::uint32_t offset = readLE32(index + pos + 4);
        const std::uint32_t size = readLE32(index + pos + 8);
        pos += 12;
        const std::uint64_t relativeEnd = static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(size);
        const std::uint64_t packSize = totalSize - baseOffset;
        if (relativeEnd < offset || relativeEnd > packSize ||
            static_cast<std::uint64_t>(offset) > std::numeric_limits<std::uint64_t>::max() - baseOffset) {
            error = "pack entry out of bounds: " + rawName;
            return false;
        }
        if (size != 0 && baseOffset + static_cast<std::uint64_t>(offset) < dataStart) {
            error = "pack payload overlaps index/header: " + rawName;
            return false;
        }
        if (static_cast<std::uint64_t>(size) > kMaxFileBytes) {
            error = "pack entry too large: " + rawName;
            return false;
        }
        std::string key;
        if (!normalizePackName(rawName, key)) {
            error = "invalid pack entry name: " + rawName;
            return false;
        }
        PackEntry entry;
        entry.offset = baseOffset + static_cast<std::uint64_t>(offset);
        entry.size = size;
        entry.name = rawName;
        parsed.exact[key] = entry;
        parsed.folded[asciiLower(key)] = entry;
    }
    pack = std::move(parsed);
    return true;
}

bool parsePackFile(const fs::path& path, const std::string& source, Pack& pack, std::string& error) {
    std::error_code ec;
    const std::uintmax_t rawSize = fileSize(path, ec);
    if (ec) {
        error = "cannot determine pack size: " + path.u8string();
        return false;
    }
    if (rawSize > kMaxPackBytes) {
        error = "pack file too large: " + source;
        return false;
    }
    const std::uint64_t totalSize = static_cast<std::uint64_t>(rawSize);
    if (totalSize < 11) {
        error = "pack too small: " + source;
        return false;
    }
    Bytes prefix;
    const std::uint64_t prefixSize = std::min<std::uint64_t>(totalSize, 32);
    if (prefixSize < 2 || !readFileRange(path, 0, prefixSize, prefix, error)) return false;
    std::uint64_t baseOffset = 0;
    if (prefix[0] == 'M' && prefix[1] == 'Z') {
        if (totalSize < 32) {
            error = "truncated MZ pack wrapper: " + source;
            return false;
        }
        baseOffset = readLE32(prefix.data() + 28);
        if (baseOffset == 0) {
            if (!readFileRange(path, totalSize - 4, 4, prefix, error)) return false;
            baseOffset = readLE32(prefix.data());
        }
    }
    if (baseOffset > totalSize || totalSize - baseOffset < 11) {
        error = "embedded pack offset outside container: " + source;
        return false;
    }
    Bytes header;
    if (!readFileRange(path, baseOffset, 11, header, error)) return false;
    if (header[0] != 'p' || header[1] != 'f' || header[2] != '8') {
        error = "unsupported pack header (expected pf8): " + source;
        return false;
    }
    const std::uint64_t indexSize = readLE32(header.data() + 3);
    if (indexSize < 4) {
        error = "invalid pack index size: " + source;
        return false;
    }
    const std::uint64_t relativeDataStart = 7ull + indexSize;
    const std::uint64_t dataStart = baseOffset + relativeDataStart;
    if (relativeDataStart < 11ull || relativeDataStart > totalSize - baseOffset ||
        indexSize > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "pack index overruns container: " + source;
        return false;
    }
    Bytes index;
    if (!readFileRange(path, baseOffset + 7, indexSize, index, error)) return false;
    Pack parsed;
    if (!parsePackIndex(index.data(), index.size(), baseOffset, dataStart, totalSize,
                        source, parsed, error)) {
        return false;
    }
    parsed.inMemory = false;
    parsed.filePath = path;
    pack = std::move(parsed);
    return true;
}

bool parsePackMemory(Bytes&& bytes, const std::string& source, Pack& pack, std::string& error) {
    const std::uint64_t totalSize = static_cast<std::uint64_t>(bytes.size());
    if (totalSize < 11) {
        error = "pack too small: " + source;
        return false;
    }
    std::uint64_t baseOffset = 0;
    if (bytes[0] == 'M' && bytes[1] == 'Z') {
        if (totalSize < 32) {
            error = "truncated MZ pack wrapper: " + source;
            return false;
        }
        baseOffset = readLE32(bytes.data() + 28);
        if (baseOffset == 0) baseOffset = readLE32(bytes.data() + bytes.size() - 4);
    }
    if (baseOffset > totalSize || totalSize - baseOffset < 11) {
        error = "embedded pack offset outside container: " + source;
        return false;
    }
    const std::uint8_t* header = bytes.data() + static_cast<std::size_t>(baseOffset);
    if (header[0] != 'p' || header[1] != 'f' || header[2] != '8') {
        error = "unsupported pack header (expected pf8): " + source;
        return false;
    }
    if (totalSize > kMaxFileBytes) {
        error = "pack too large: " + source;
        return false;
    }
    const std::uint64_t indexSize = readLE32(header + 3);
    if (indexSize < 4) {
        error = "invalid pack index size: " + source;
        return false;
    }
    const std::uint64_t relativeDataStart = 7ull + indexSize;
    const std::uint64_t dataStart = baseOffset + relativeDataStart;
    if (relativeDataStart < 11ull || relativeDataStart > totalSize - baseOffset ||
        indexSize > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "pack index overruns container: " + source;
        return false;
    }
    Pack parsed;
    if (!parsePackIndex(bytes.data() + static_cast<std::size_t>(baseOffset) + 7,
                        static_cast<std::size_t>(indexSize), baseOffset, dataStart,
                        totalSize, source, parsed, error)) {
        return false;
    }
    parsed.inMemory = true;
    parsed.container = std::move(bytes);
    pack = std::move(parsed);
    return true;
}

// The original loader keeps the root package resident. In local directory
// mode retain only one bounded script span, so a chapter change need not
// suspend the frame for another File.slice(). Pack objects live until teardown.
class LocalScriptWindow {
public:
#if defined(__EMSCRIPTEN__) && !defined(ARTEMIS_ORIGINAL_LOADER)
    bool copy(const Pack& pack, const PackEntry& entry, Bytes& out) {
        if (!entry.size || pack.source.rfind("/local/", 0) != 0 ||
            !hasSuffixFolded(entry.name, ".ast")) return false;
        if (owner_ != &pack) {
            owner_ = &pack;
            Bytes{}.swap(bytes_);
            if (mappedSize(pack.filePath.c_str()) < 0) return false;
            begin_ = entry.offset;
            auto end = entry.offset + entry.size;
            for (const auto& item : pack.exact) {
                const auto& script = item.second;
                if (!script.size || !hasSuffixFolded(script.name, ".ast")) continue;
                begin_ = std::min(begin_, script.offset);
                end = std::max(end, script.offset + script.size);
            }
            if (end - begin_ > kMaxMappedSlice || end - begin_ == entry.size) return false;
            // A speculative range may fail even when the individual read succeeds.
            std::string problem;
            Bytes window;
            if (!readFileRange(pack.filePath, begin_, end - begin_, window, problem)) {
                trace("resources", "script-window-miss", problem, 0);
                return false;
            }
            bytes_.swap(window);
        }
        if (entry.offset < begin_) return false;
        const auto start = entry.offset - begin_;
        if (start > bytes_.size() || entry.size > bytes_.size() - start) return false;
        out.assign(bytes_.data() + start, bytes_.data() + start + entry.size);
        return true;
    }

private:
    const Pack* owner_ = nullptr;
    std::uint64_t begin_ = 0;
    Bytes bytes_;
#else
    bool copy(const Pack&, const PackEntry&, Bytes&) { return false; }
#endif
};

bool decodePackEntry(const Pack& pack, const PackEntry& entry, Bytes& out, std::string& error,
                     LocalScriptWindow* scripts = nullptr) {
    const std::uint64_t totalSize = pack.inMemory
        ? static_cast<std::uint64_t>(pack.container.size())
        : pack.fileSize;
    if (entry.offset > totalSize || entry.size > totalSize - entry.offset) {
        error = "pack entry out of bounds at read: " + entry.name;
        return false;
    }
    if (entry.size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "pack entry exceeds addressable size: " + entry.name;
        return false;
    }
    const std::size_t size = static_cast<std::size_t>(entry.size);
    if (pack.inMemory) {
        out.resize(size);
        const std::uint8_t* base = pack.container.data() + static_cast<std::size_t>(entry.offset);
        for (std::size_t i = 0; i < size; ++i) {
            out[i] = static_cast<std::uint8_t>(base[i] ^ pack.key[i % pack.key.size()]);
        }
        return true;
    }
    if ((!scripts || !scripts->copy(pack, entry, out)) &&
        !readFileRange(pack.filePath, entry.offset, entry.size, out, error)) return false;
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>(out[i] ^ pack.key[i % pack.key.size()]);
    }
    return true;
}

bool isPackPathName(const std::string& path) {
    return hasSuffixFolded(path, ".pfs");
}

bool looksLikePackHeader(const Bytes& head) {
    return head.size() >= 2 && head[0] == 'p' && head[1] == 'f';
}

struct LooseLayer {
    fs::path root;
    std::string singleFile; // empty means directory layer
    std::uint64_t order = 0;
};

#ifdef __EMSCRIPTEN__
// Non-overlapping with all payload keys (pack digest or "loose/"). Keep
// ACS1–ACS3 and image payloads intact, including saves made before timestamps.
std::string timeKey(const std::string& payloadKey) {
    return "mtime/" + payloadKey;
}

bool idbStoreBytes(const std::string& key, const Bytes& data, std::string& error) {
    if (data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        error = "save data too large for IndexedDB";
        return false;
    }
    int idbError = 0;
    std::uint8_t dummy = 0;
    void* ptr = data.empty()
        ? &dummy
        : const_cast<std::uint8_t*>(data.data());
    emscripten_idb_store(kSaveDatabase, key.c_str(), ptr,
                         static_cast<int>(data.size()), &idbError);
    if (idbError != 0) {
        error = "IndexedDB store failed: " + key;
        return false;
    }
    return true;
}

bool idbLoadBytes(const std::string& key, Bytes& out, std::string& error) {
    out.clear();
    void* buffer = nullptr;
    int numBytes = 0;
    int idbError = 0;
    emscripten_idb_load(kSaveDatabase, key.c_str(), &buffer, &numBytes, &idbError);
    std::unique_ptr<void, decltype(&std::free)> guard(buffer, &std::free);
    if (idbError != 0) {
        error = "IndexedDB load failed: " + key;
        return false;
    }
    if (numBytes < 0) {
        error = "IndexedDB returned negative size: " + key;
        return false;
    }
    if (numBytes == 0) return true;
    if (buffer == nullptr) {
        error = "IndexedDB returned empty buffer for non-zero size: " + key;
        return false;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(buffer);
    out.assign(bytes, bytes + static_cast<std::size_t>(numBytes));
    return true;
}
#endif

struct ReadGuard {
    bool& active;
    explicit ReadGuard(bool& flag) : active(flag) { active = true; }
    ~ReadGuard() { active = false; }
};

// The caller owns this cursor only while parsing the file. Keep the path
// and buffer here, never a borrowed pointer into a JS view across a refill.
class LooseStream final : public ResourceStream {
public:
    LooseStream(fs::path path, std::uint64_t size, Bytes first, std::shared_ptr<bool> active)
        : path_(std::move(path)), size_(size), buffer_(std::move(first)), active_(std::move(active)) {}

    std::uint64_t remaining() const override { return size_ - position_; }

    bool readBytes(std::uint8_t* dst, std::size_t count) override {
        if (failed_ || *active_ || count > remaining() || (count && !dst)) {
            failed_ = true;
            return false;
        }
        ReadGuard guard(*active_);
        while (count) {
            if (next_ == buffer_.size()) {
                std::string error;
                const auto n = std::min<std::uint64_t>(remaining(), kChunkBytes);
                if (!readFileRange(path_, position_, n, buffer_, error)) {
                    failed_ = true;
                    trace("resources", "stream-error", error, position_);
                    return false;
                }
                next_ = 0;
            }
            const auto take = std::min(count, buffer_.size() - next_);
            std::memcpy(dst, buffer_.data() + next_, take);
            dst += take;
            next_ += take;
            position_ += take;
            count -= take;
        }
        return true;
    }

private:
    fs::path path_;
    std::uint64_t size_, position_ = 0;
    Bytes buffer_;
    std::size_t next_ = 0;
    std::shared_ptr<bool> active_;
    bool failed_ = false;
};

class ResourcesImpl final : public Resources {
public:
    bool openCatalog(const AssetSource& source, std::string& error) override {
#ifdef __EMSCRIPTEN__
        return catalog_.open(source, error);
#else
        error = source.root.empty() ? "" : "remote assets require the web host";
        return source.root.empty();
#endif
    }

    bool mount(const std::string& path, std::string& error) override {
        error.clear();
        trace("resources", "mount-enter", path, 0);
        if (path.empty()) {
            error = "empty mount path";
            trace("resources", "mount-fail", path, 0);
            return false;
        }
        const fs::path local = fs::u8path(path);
        std::error_code ec;
        if (fs::is_directory(local, ec)) {
            LooseLayer layer;
            layer.root = local;
            layer.order = ++order_;
            loose_.push_back(std::move(layer));
            trace("resources", "mount-dir", path, 0);
            return true;
        }
        if (fs::is_regular_file(local, ec)) {
            std::error_code sizeEc;
            const std::uintmax_t rawSize = fileSize(local, sizeEc);
            if (sizeEc) {
                error = "cannot determine file size: " + local.u8string();
                trace("resources", "mount-fail", path, 0);
                return false;
            }
            if (rawSize > kMaxPackBytes) {
                error = "file too large to mount: " + path;
                trace("resources", "mount-fail", path, 0);
                return false;
            }
            Bytes head;
            if (rawSize >= 2) {
                if (!readFileRange(local, 0, 2, head, error)) {
                    trace("resources", "mount-fail", path, 0);
                    return false;
                }
            }
            if (isPackPathName(path) || looksLikePackHeader(head)) {
                auto pack = std::make_unique<Pack>();
                if (!parsePackFile(local, path, *pack, error)) {
                    trace("resources", "mount-error", path, 0);
                    return false;
                }
                const std::size_t count = pack->exact.size();
                packs_.push_back(std::move(pack));
                // Same-directory loose resources are searched after packs.
                // Never register a filesystem root (e.g. parent "/" of /root.pfs).
                const fs::path parent = local.parent_path();
                if (!parent.empty() && parent != parent.root_path()) {
                    std::error_code dirEc;
                    if (fs::is_directory(parent, dirEc) && !dirEc) {
                        LooseLayer layer;
                        layer.root = parent;
                        layer.order = ++order_;
                        loose_.push_back(std::move(layer));
                    }
                }
                trace("resources", "mount-pack", path, static_cast<std::int64_t>(count));
                return true;
            }
            // Single loose file mounted explicitly: defer reading to read().
            const std::string name = local.filename().u8string();
            if (name.empty()) {
                error = "cannot determine mounted file name: " + path;
                trace("resources", "mount-error", path, 0);
                return false;
            }
            LooseLayer layer;
            layer.root = local.parent_path();
            layer.singleFile = name;
            layer.order = ++order_;
            loose_.push_back(std::move(layer));
            trace("resources", "mount-file", path, static_cast<std::int64_t>(rawSize));
            return true;
        }
#ifdef __EMSCRIPTEN__
        {
            std::string remoteKey;
            if (normalizeRelative(path, remoteKey, false)) {
                Bytes fetched;
                std::string fetchError;
                if (catalog_.fetch(remoteKey, fetched, fetchError)) {
                    Bytes head;
                    if (fetched.size() >= 2) {
                        head.assign(fetched.begin(), fetched.begin() + 2);
                    }
                    if (isPackPathName(path) || looksLikePackHeader(head)) {
                        auto pack = std::make_unique<Pack>();
                        if (!parsePackMemory(std::move(fetched), path, *pack, error)) {
                            trace("resources", "mount-error", path, 0);
                            return false;
                        }
                        const std::size_t count = pack->exact.size();
                        packs_.push_back(std::move(pack));
                        trace("resources", "mount-pack", path, static_cast<std::int64_t>(count));
                        return true;
                    }
                    // Non-pack remote file: expose by basename as a single entry.
                    const std::string base = local.filename().u8string();
                    if (!base.empty()) {
                        remoteMounted_[asciiLower(base)] = std::move(fetched);
                        trace("resources", "mount-remote", path, 1);
                        return true;
                    }
                    error = "cannot determine remote file name: " + path;
                } else if (!fetchError.empty()) {
                    error = fetchError;
                }
            }
        }
#endif
        if (error.empty()) error = "cannot open mount path: " + path;
        trace("resources", "mount-fail", path, 0);
        return false;
    }

    std::unique_ptr<ResourceStream> openLooseStream(const std::string& path,
                                                    std::string& error) override {
        error.clear();
        std::string key;
        if (!normalizeRelative(path, key, false) || key.rfind("save/", 0) == 0 ||
            hasSuffixFolded(key, ".gz") || hasSuffixFolded(key, ".zlib") || hasSuffixFolded(key, ".zz"))
            return {};
        if (*readInFlight_) {
            error = "resource read already in flight";
            return {};
        }
        ReadGuard guard(*readInFlight_);
        // Never let an optimization bypass an overriding pack or a transform.
        for (auto it = packs_.rbegin(); it != packs_.rend(); ++it)
            if (findInPack(**it, key)) return {};
        const auto local = loosePath(key);
        if (local.empty()) return {};
        std::error_code ec;
        const auto size = fileSize(local, ec);
        if (ec || size <= kChunkBytes || size > kMaxFileBytes) return {};
        Bytes first;
        if (!readFileRange(local, 0, kChunkBytes, first, error) || looksLikeGzip(first)) return {};
        trace("resources", "open-stream", key, size);
        return std::make_unique<LooseStream>(local, size, std::move(first), readInFlight_);
    }

    bool readAttachment(const std::string& path, std::size_t limit, Bytes& out,
                        std::string& error) override {
        error.clear();
        out.clear();
        std::string key;
        if (!normalizeRelative(path, key, false) || path != key ||
            asciiLower(key).rfind("save/", 0) == 0 || key.find(':') != std::string::npos) {
            error = "invalid attachment path";
            return false;
        }
        if (*readInFlight_) {
            error = "resource read already in flight";
            return false;
        }
        ReadGuard guard(*readInFlight_);
        for (auto it = packs_.rbegin(); it != packs_.rend(); ++it) {
            const PackEntry* entry = findInPack(**it, key);
            if (!entry) continue;
            if (entry->size > limit) {
                error = "HTTP attachment exceeds request limit";
                return false;
            }
            // Send the entry bytes, not an expanded gzip or a decoded image.
            return decodePackEntry(**it, *entry, out, error);
        }
        error = "attachment not found in mounted packs";
        return false;
    }

    bool read(const std::string& path, Bytes& out, std::string& error,
              bool* missing = nullptr) override {
        if (missing) *missing = false;
        error.clear();
        out.clear();
        std::string key;
        if (!normalizeRelative(path, key, false)) {
            error = "invalid resource path: " + path;
            trace("resources", "read-invalid", path, 0);
            return false;
        }
        // This object stays live on the Asyncify stack through a range read,
        // download or save restore. Never nest a second read into its buffers.
        if (*readInFlight_) {
            error = "resource read already in flight";
            trace("resources", "read-reentrant", key, 0);
            return false;
        }
        ReadGuard guard(*readInFlight_);
        if (key.rfind("save/", 0) == 0) return restore(key.substr(5), out, error);
        trace("resources", "read-enter", key, 0);
        // 1. Packs, newest mount first.
        for (auto it = packs_.rbegin(); it != packs_.rend(); ++it) {
            const PackEntry* entry = findInPack(**it, key);
            if (!entry) continue;
            Bytes data;
            if (!decodePackEntry(**it, *entry, data, error, &scripts_)) {
                trace("resources", "read-error", key, 0);
                return false;
            }
            if (!postProcessPayload(key, data, error)) {
                trace("resources", "decode-error", key, 0);
                return false;
            }
            out.swap(data);
            trace("resources", "read-pack", key, static_cast<std::int64_t>(out.size()));
            return true;
        }
        // 2. Loose local layers, newest mount first.
        if (const auto filePath = loosePath(key); !filePath.empty()) {
            Bytes data;
            if (!readLocalFile(filePath, data, error)) {
                trace("resources", "read-error", key, 0);
                return false;
            }
            if (!postProcessPayload(key, data, error)) {
                trace("resources", "decode-error", key, 0);
                return false;
            }
            out.swap(data);
            trace("resources", "read-loose", key, static_cast<std::int64_t>(out.size()));
            return true;
        }
        // 3. Remote single-file mounts.
        auto remoteIt = remoteMounted_.find(asciiLower(key));
        if (remoteIt != remoteMounted_.end()) {
            Bytes data = remoteIt->second;
            if (!postProcessPayload(key, data, error)) {
                trace("resources", "decode-error", key, 0);
                return false;
            }
            out.swap(data);
            trace("resources", "read-remote-mounted", key, static_cast<std::int64_t>(out.size()));
            return true;
        }
        // 4. Missing resource: ask the WASM host for network/remote delivery.
        // The normalized key is passed; fetched data is not kept in an
        // unbounded cache (only explicit remote mounts are retained).
#ifdef __EMSCRIPTEN__
        {
            Bytes fetched;
            std::string fetchError;
            if (catalog_.fetch(key, fetched, fetchError)) {
                if (!postProcessPayload(key, fetched, error)) {
                    trace("resources", "decode-error", key, 0);
                    return false;
                }
                out.swap(fetched);
                trace("resources", "read-fetch", key, static_cast<std::int64_t>(out.size()));
                return true;
            }
            if (!fetchError.empty()) error = fetchError;
            if (missing) *missing = !catalog_.contains(key);
        }
#else
        if (missing) *missing = true;
#endif
        if (error.empty()) error = "resource not found: " + key;
        trace("resources", "read-miss", key, 0);
        return false;
    }

    bool exists(const std::string& path) override {
        std::string key;
        if (!normalizeRelative(path, key, false)) {
            trace("resources", "exists-invalid", path, 0);
            return false;
        }
        trace("resources", "exists-enter", key, 0);
        if (key.rfind("save/", 0) == 0) return saveExists(key.substr(5));
        bool found = false;
        for (auto it = packs_.rbegin(); it != packs_.rend(); ++it) {
            if (findInPack(**it, key)) {
                found = true;
                break;
            }
        }
        if (!found) found = !loosePath(key).empty();
        if (!found) {
            found = remoteMounted_.find(asciiLower(key)) != remoteMounted_.end();
        }
#ifdef __EMSCRIPTEN__
        if (!found) {
            found = catalog_.contains(key);
        }
#endif
        trace("resources", "exists", key, found ? 1 : 0);
        return found;
    }

    void beginSaveOpen() override {
#ifdef __EMSCRIPTEN__
        // A cached connection may open synchronously. Wait for the package
        // directory to be readable without copying slot contents into JS.
        const auto prefix = storageKey("");
        auto limit = prefix;
        ++limit.back(); // The trailing slash has a successor: [prefix, limit).
        const auto request = std::string(R"JS((() => {
            const ticket = Module.artemisSaveOpen = {};
            const finish = error => {
                if (Module.artemisSaveOpen !== ticket) return;
                delete Module.artemisSaveOpen;
                if (error) console.warn("Cannot read save directory", error);
            };
            IDBStore.getDB(")JS") + kSaveDatabase + R"JS(", (error, db) => {
                if (error) return finish(error);
                if (Module.artemisSaveOpen !== ticket) return;
                try {
                    const range = IDBKeyRange.bound(")JS" + prefix + R"JS(", ")JS" + limit + R"JS(", false, true);
                    const store = IDBStore.DB_STORE_NAME;
                    const tx = db.transaction([store], "readonly");
                    tx.onabort = () => finish(tx.error || new Error("Save directory read aborted"));
                    const scan = tx.objectStore(store).count(range);
                    scan.onerror = event => {
                        event.preventDefault();
                        finish(scan.error);
                    };
                    // An empty mount has nothing to restore. Otherwise the
                    // request can succeed before a later transaction abort.
                    scan.onsuccess = () => {
                        if (scan.result === 0) finish();
                        else tx.oncomplete = () => finish();
                    };
                } catch (failure) {
                    finish(failure);
                }
            });
            return '';
        })())JS";
        emscripten_run_script_string(request.c_str());
#endif
    }

    bool saveOpenPending() const override {
#ifdef __EMSCRIPTEN__
        const char* state = emscripten_run_script_string("Module.artemisSaveOpen ? 'pending' : ''");
        return state && *state;
#else
        return false;
#endif
    }

    bool saveExists(const std::string& slot) override {
        std::string key;
        if (!normalizeRelative(slot, key, true)) return false;
#ifdef __EMSCRIPTEN__
        int found = 0, err = 0;
        emscripten_idb_exists(kSaveDatabase, storageKey(key).c_str(), &found, &err);
        if (err) trace("resources", "exists-error", "save/" + key, err);
        return !err && found;
#else
        std::error_code ec;
        return fs::is_regular_file(saveRoot() / fs::u8path(key), ec);
#endif
    }

    std::int64_t saveModificationTime(const std::string& slot) override {
        std::string key;
        if (!normalizeRelative(slot, key, true)) {
            trace("resources", "mtime-invalid", slot);
            return 0;
        }
        std::int64_t seconds = 0;
#ifdef __EMSCRIPTEN__
        // Never fetch the slot contents. Check the payload key first: an
        // interrupted deletion can leave an orphaned timestamp.
        const auto payload = storageKey(key);
        int found = 0, err = 0;
        emscripten_idb_exists(kSaveDatabase, payload.c_str(), &found, &err);
        if (!err && found) {
            Bytes meta;
            std::string error;
            if (idbLoadBytes(timeKey(payload), meta, error) && !meta.empty() && meta.size() <= 16) {
                const auto* begin = reinterpret_cast<const char*>(meta.data());
                const auto* end = begin + meta.size();
                const auto parsed = std::from_chars(begin, end, seconds);
                if (parsed.ec != std::errc{} || parsed.ptr != end ||
                    seconds < -8640000000000LL || seconds > 8640000000000LL) seconds = 0;
            }
        }
#else
        const auto target = saveRoot() / fs::u8path(key);
        struct stat info{};
        if (::stat(target.u8string().c_str(), &info) == 0 && S_ISREG(info.st_mode))
            seconds = info.st_mtime;
#endif
        trace("resources", seconds ? "mtime" : "mtime-miss", key, seconds);
        return seconds;
    }

    bool save(const std::string& slot, const Bytes& data, std::string& error) override {
        error.clear();
        std::string key;
        if (!normalizeRelative(slot, key, true)) {
            error = "invalid save slot: " + slot;
            trace("resources", "save-invalid", slot, 0);
            return false;
        }
        trace("resources", "save-enter", key, static_cast<std::int64_t>(data.size()));
        if (static_cast<std::uint64_t>(data.size()) > kMaxFileBytes) {
            error = "save data too large";
            trace("resources", "save-error", key, 0);
            return false;
        }
#ifdef __EMSCRIPTEN__
        const auto payload = storageKey(key);
        if (!idbStoreBytes(payload, data, error)) {
            trace("resources", "save-error", key, 0);
            return false;
        }
        // The guest filesystem uses Date.now() in milliseconds and stat
        // floors to seconds. Record the write, not the later query time.
        const double now = std::floor(emscripten_date_now() / 1000.);
        const auto stamp = std::to_string(static_cast<std::int64_t>(
            std::abs(now) <= 8640000000000. ? now : 0.));
        const auto meta = timeKey(payload);
        if (!idbStoreBytes(meta, Bytes(stamp.begin(), stamp.end()), error)) {
            // Two IDB requests are not atomic. Do not return the previous
            // generation's time or try to roll back an already written slot.
            int err = 0;
            emscripten_idb_delete(kSaveDatabase, meta.c_str(), &err);
            trace("resources", "save-time-error", key, err);
            return false;
        }
        trace("resources", "save-idb", key, static_cast<std::int64_t>(data.size()));
        return true;
#else
        if (!saveLocal(key, data, error)) {
            trace("resources", "save-error", key, 0);
            return false;
        }
        saves_[key] = data;
        trace("resources", "save", key, static_cast<std::int64_t>(data.size()));
        return true;
#endif
    }

    bool restore(const std::string& slot, Bytes& out, std::string& error) override {
        error.clear();
        out.clear();
        std::string key;
        if (!normalizeRelative(slot, key, true)) {
            error = "invalid save slot: " + slot;
            trace("resources", "restore-invalid", slot, 0);
            return false;
        }
        trace("resources", "restore-enter", key, 0);
#ifdef __EMSCRIPTEN__
        if (!idbLoadBytes(storageKey(key), out, error)) {
            trace("resources", "restore-error", key, 0);
            return false;
        }
        trace("resources", "restore-idb", key, static_cast<std::int64_t>(out.size()));
        return true;
#else
        auto it = saves_.find(key);
        if (it != saves_.end()) {
            out = it->second;
            trace("resources", "restore-memory", key, static_cast<std::int64_t>(out.size()));
            return true;
        }
        const fs::path root = saveRoot();
        if (root.empty()) {
            error = "save root is empty";
            trace("resources", "restore-error", key, 0);
            return false;
        }
        const fs::path filePath = root / fs::u8path(key);
        std::error_code ec;
        const bool regular = fs::is_regular_file(filePath, ec);
        if (ec) {
            error = "cannot inspect save slot: " + ec.message();
            trace("resources", "restore-error", key, 0);
            return false;
        }
        if (!regular) {
            error = "save slot not found: " + key;
            trace("resources", "restore-miss", key, 0);
            return false;
        }
        Bytes data;
        if (!readLocalFile(filePath, data, error)) {
            trace("resources", "restore-error", key, 0);
            return false;
        }
        out.swap(data);
        trace("resources", "restore-disk", key, static_cast<std::int64_t>(out.size()));
        return true;
#endif
    }

    bool removeSave(const std::string& slot, std::string& error) override {
        std::string key;
        error.clear();
        if (!normalizeRelative(slot, key, true)) {
            error = "invalid save slot: " + slot;
            return false;
        }
#ifdef __EMSCRIPTEN__
        int err = 0;
        const auto payload = storageKey(key);
        emscripten_idb_delete(kSaveDatabase, payload.c_str(), &err);
        if (!err) emscripten_idb_delete(kSaveDatabase, timeKey(payload).c_str(), &err);
        if (err) error = "IndexedDB delete failed: " + key;
#else
        std::error_code ec;
        fs::remove(saveRoot() / fs::u8path(key), ec);
        if (ec) error = ec.message();
        else saves_.erase(key);
#endif
        trace("resources", "remove-save", key, error.empty());
        return error.empty();
    }

private:
    // Separate installations by package index, independent of the URL and
    // local file name. A directory without packages has a distinct namespace.
    std::string storageKey(const std::string& slot) const {
        static constexpr char hex[] = "0123456789abcdef";
        std::string result;
        for (const auto& pack : packs_) {
            for (auto byte : pack->key) {
                result += hex[byte >> 4];
                result += hex[byte & 15];
            }
            result += '/';
        }
        return (result.empty() ? "loose/" : result) + slot;
    }

    bool saveLocal(const std::string& key, const Bytes& data, std::string& error) {
        const fs::path root = saveRoot();
        if (root.empty()) {
            error = "save root is empty";
            return false;
        }
        const fs::path target = root / fs::u8path(key);
        const fs::path parent = target.parent_path();
        if (parent.empty()) {
            error = "invalid save target path: " + target.u8string();
            return false;
        }
        std::error_code ec;
        fs::create_directories(parent, ec);
        if (ec) {
            error = "cannot create save directory: " + ec.message();
            return false;
        }
        ec.clear();
        if (!fs::is_directory(parent, ec) || ec) {
            error = "save directory is not accessible: " + parent.u8string();
            return false;
        }
        ec.clear();
        const bool targetIsDir = fs::is_directory(target, ec);
        if (ec) {
            error = "cannot inspect save target: " + ec.message();
            return false;
        }
        if (targetIsDir) {
            error = "save target is a directory: " + target.u8string();
            return false;
        }
        const std::uint64_t seq = ++saveSeq_;
        fs::path temp = target;
        temp += ".tmp." + std::to_string(seq);
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) {
                error = "cannot open save temp file: " + temp.u8string();
                return false;
            }
            bool writeOk = true;
            if (!data.empty()) {
                out.write(reinterpret_cast<const char*>(data.data()),
                          static_cast<std::streamsize>(data.size()));
                if (!out) writeOk = false;
            }
            if (writeOk) {
                out.flush();
                if (!out) writeOk = false;
            }
            out.close();
            if (!writeOk || out.fail()) {
                error = "cannot write save file: " + target.u8string();
                std::error_code rmEc;
                fs::remove(temp, rmEc);
                return false;
            }
        }
        ec.clear();
        fs::rename(temp, target, ec);
        if (ec) {
            // Platforms that cannot rename over an existing target: preserve
            // the old file as a backup until the replacement succeeds.
            std::error_code existsEc;
            const bool targetExists = fs::exists(target, existsEc);
            if (existsEc) {
                error = "cannot inspect existing save file: " + existsEc.message();
                std::error_code rmEc;
                fs::remove(temp, rmEc);
                return false;
            }
            if (!targetExists) {
                error = "cannot rename save file: " + ec.message();
                std::error_code rmEc;
                fs::remove(temp, rmEc);
                return false;
            }
            fs::path backup = target;
            backup += ".bak." + std::to_string(seq);
            std::error_code backupEc;
            fs::rename(target, backup, backupEc);
            if (backupEc) {
                error = "cannot preserve existing save file: " + backupEc.message();
                std::error_code rmEc;
                fs::remove(temp, rmEc);
                return false;
            }
            std::error_code replaceEc;
            fs::rename(temp, target, replaceEc);
            if (replaceEc) {
                std::error_code restoreEc;
                fs::rename(backup, target, restoreEc);
                std::error_code rmEc;
                fs::remove(temp, rmEc);
                error = "cannot replace save file: " + replaceEc.message();
                if (restoreEc) {
                    error += "; cannot restore previous save: " + restoreEc.message();
                }
                return false;
            }
            std::error_code rmEc;
            fs::remove(backup, rmEc);
            if (rmEc) {
                error = "save succeeded but backup cleanup failed: " + rmEc.message();
                return false;
            }
        }
        return true;
    }

    const PackEntry* findInPack(const Pack& pack, const std::string& key) const {
        auto exact = pack.exact.find(key);
        if (exact != pack.exact.end()) return &exact->second;
        auto folded = pack.folded.find(asciiLower(key));
        if (folded != pack.folded.end()) return &folded->second;
        return nullptr;
    }

    fs::path loosePath(const std::string& key) const {
        for (auto it = loose_.rbegin(); it != loose_.rend(); ++it) {
            if (!it->singleFile.empty() && asciiLower(it->singleFile) != asciiLower(key)) continue;
            auto path = it->root / fs::u8path(it->singleFile.empty() ? key : it->singleFile);
            std::error_code ec;
            if (fs::is_regular_file(path, ec)) return path;
        }
        return {};
    }

    fs::path saveRoot() const {
        const char* env = std::getenv("ARTEMIS_SAVE_DIR");
        if (env && *env) return fs::u8path(env);
#ifdef __EMSCRIPTEN__
        return fs::u8path("/artemis-save");
#else
        return fs::u8path("artemis-isolated-saves");
#endif
    }

#ifdef __EMSCRIPTEN__
    RemoteCatalog catalog_;
#endif
    std::uint64_t order_ = 0;
    std::uint64_t saveSeq_ = 0;
    std::vector<std::unique_ptr<Pack>> packs_;
    LocalScriptWindow scripts_;
    std::vector<LooseLayer> loose_;
    std::unordered_map<std::string, Bytes> remoteMounted_;
    std::unordered_map<std::string, Bytes> saves_;
    std::shared_ptr<bool> readInFlight_ = std::make_shared<bool>(false);
};

} // namespace

std::unique_ptr<Resources> makeResources() {
    return std::make_unique<ResourcesImpl>();
}

} // namespace artemis
