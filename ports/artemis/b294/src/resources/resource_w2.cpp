#include "resource_w2.hpp"

#include "resource_codec.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

namespace artemis::res::w2 {
namespace {

constexpr std::uint64_t kMaxPackedPayload = (1ull << 34);

std::uint16_t readBe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) |
                                      static_cast<std::uint16_t>(p[1]));
}

} // namespace

bool parsePackedStreamLengthHeader(const std::uint8_t* data, std::size_t len,
                                   ByteVector* payload,
                                   PackedStreamLengthHeader& out) {
    out = PackedStreamLengthHeader{};
    if (data == nullptr || len < 3) {
        return false;
    }
    const std::uint16_t fieldCount = readBe16(data);
    const std::uint8_t width = data[2];
    // WAT accepts width values 1..4 (excludes 0 and >=5 after modulo 256).
    if (width < 1 || width > 4) {
        return false;
    }
    const std::uint64_t count = fieldCount;
    const std::uint64_t skipped = count * static_cast<std::uint64_t>(width);
    const std::uint64_t header = 3ull + skipped + static_cast<std::uint64_t>(width);
    if (header > len) {
        return false;
    }
    std::uint64_t raw = 0;
    std::size_t p = static_cast<std::size_t>(3ull + skipped);
    for (std::uint8_t i = 0; i < width; ++i) {
        raw = (raw << 8) | data[p + i];
    }
    const std::uint64_t payloadLen = raw == 0 ? 0 : raw - 1;
    if (payloadLen > kMaxPackedPayload ||
        payloadLen > static_cast<std::uint64_t>(len) - header) {
        return false;
    }
    out.fieldCount = fieldCount;
    out.width = width;
    out.payloadLength = payloadLen;
    out.headerBytes = header;
    if (payload != nullptr) {
        payload->assign(data + header,
                        data + header + static_cast<std::size_t>(payloadLen));
    }
    return true;
}

bool decodeCompressedU16Sequence(const std::uint8_t* data, std::size_t len,
                                 std::vector<std::uint16_t>& out,
                                 std::size_t maxElements) {
    out.clear();
    if (data == nullptr || len == 0) {
        return false;
    }
    std::size_t pos = 0;
    const std::uint8_t first = data[pos++];
    if (first == 0) {
        return false;
    }
    std::size_t count = 0;
    if ((first & 0x80u) != 0) {
        if (pos >= len) {
            return false;
        }
        count = (static_cast<std::size_t>(first & 0x7fu) << 8) |
                static_cast<std::size_t>(data[pos++]);
    } else {
        count = first;
    }
    if (count == 0 || count > maxElements) {
        return false;
    }
    out.assign(count, 0);
    std::size_t index = 0;
    bool eof = false;
    auto read8 = [&]() -> std::uint16_t {
        if (pos >= len) {
            eof = true;
            return 0;
        }
        return data[pos++];
    };
    auto read16 = [&]() -> std::uint16_t {
        if (pos + 2 > len) {
            pos = len;
            eof = true;
            return 0;
        }
        const std::uint16_t v = readBe16(data + pos);
        pos += 2;
        return v;
    };
    while (index < count && pos < len && !eof) {
        const std::uint8_t control = data[pos++];
        if ((control & 0x80u) != 0) {
            const std::size_t extra = control & 0x7fu;
            std::uint16_t value = read16();
            if (eof) {
                break;
            }
            out[index++] = value;
            for (std::size_t i = 0; i < extra && index < count && !eof; ++i) {
                const std::uint16_t delta = read16();
                value = static_cast<std::uint16_t>(value + delta);
                out[index++] = value;
            }
        } else {
            const std::size_t extra = control;
            std::uint16_t value = read8();
            if (eof) {
                break;
            }
            out[index++] = value;
            for (std::size_t i = 0; i < extra && index < count && !eof; ++i) {
                const std::uint16_t delta = read8();
                value = static_cast<std::uint16_t>(value + delta);
                out[index++] = value;
            }
        }
    }
    // Truncated streams retain zero-filled tail entries, matching the bounded
    // original decoder.
    return true;
}

bool initConfigEntries(const ConfigValueGetter& getter, ConfigEntries& out) {
    static const char* const keys[] = {
        "dev.nonstat",    "gpu_shader",         "save.file.path",
        "save.thumbnail.path", "output.whole",   "dryrun",
        "resources.path", "user.folder",        "user.download.folder",
        "audio.device",   "video.bitrate",      "media.volume",
        "profiler.enabled", "stats.enabled",    "log.level"
    };
    if (!getter) {
        return false;
    }
    for (const char* key : keys) {
        const std::optional<std::string> value = getter(key);
        if (value.has_value()) {
            out[key] = *value;
        }
    }
    return true;
}

std::string sha1HexDigest(const std::uint8_t* data, std::size_t len) {
    const std::array<std::uint8_t, 20> digest =
        sha1Digest(data, len);
    static const char hex[] = "0123456789abcdef";
    std::string out;
    out.resize(40);
    for (std::size_t i = 0; i < digest.size(); ++i) {
        out[i * 2] = hex[(digest[i] >> 4) & 0x0fu];
        out[i * 2 + 1] = hex[digest[i] & 0x0fu];
    }
    return out;
}

bool verifySha1HexDigest(const std::uint8_t* data, std::size_t len,
                         const std::string& expectedHexLower) {
    if (expectedHexLower.size() != 40) {
        return false;
    }
    std::string normalized = expectedHexLower;
    for (char& c : normalized) {
        if (c >= 'A' && c <= 'F') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        const bool isHex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!isHex) {
            return false;
        }
    }
    return sha1HexDigest(data, len) == normalized;
}

int queryIdbfsSyncStatus(int status,
                         const std::function<bool()>& isSyncing) {
    if (status == 1 || status == 2) {
        if (isSyncing && isSyncing()) {
            return status;
        }
        return 0;
    }
    return status;
}

int updateNonblockingFlag(NonblockingFdState& state, bool enable,
                          const std::function<int(int, int, int)>& fcntlCall) {
    state.nonblocking = enable ? 1u : 0u;
    if (state.fd == -1) {
        return 0;
    }
    const int base = state.flags;
    const int set = base | 0x800;
    const int selected = enable ? set : base;
    const int nextFlags = state.forceFlag != 0 ? set : selected;
    if (!fcntlCall) {
        return 0;
    }
    return fcntlCall(state.fd, 4, nextFlags);
}

bool releaseStrongReference(SharedControlBlock* block) {
    if (block == nullptr || block->strongCount == 0) {
        return false;
    }
    const std::uint32_t old = block->strongCount;
    block->strongCount = old - 1;
    if (old == 1 && block->destroyObject) {
        block->destroyObject();
    }
    return true;
}

bool releaseWeakReference(SharedControlBlock* block) {
    if (block == nullptr || block->weakCount == 0) {
        return false;
    }
    const std::uint32_t old = block->weakCount;
    block->weakCount = old - 1;
    if (old == 1 && block->destroyControl) {
        block->destroyControl();
    }
    return true;
}

int resetStreamSharedState(bool validFlag, SharedControlBlock* block,
                           std::uint64_t& slot2c, std::uint64_t& slot34) {
    if (!validFlag) {
        return -1;
    }
    slot2c = 0;
    if (block != nullptr) {
        releaseStrongReference(block);
        releaseWeakReference(block);
    }
    slot34 = 0;
    return 0;
}

std::string appendResourceForkDirectorySuffix(const std::string& path) {
    static const std::string suffix = "resource.frk/";
    if (path.size() >= suffix.size() &&
        path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return path;
    }
    if (path.empty()) {
        return suffix;
    }
    const char last = path.back();
    if (last == '/' || last == '\\') {
        return path + suffix;
    }
    return path + "/" + suffix;
}

std::uint8_t softThresholdByte(std::uint8_t source, int center, int radius) {
    if (radius <= 0) {
        return source <= center ? 255u : 0u;
    }
    const int src = static_cast<int>(source);
    const int lower = center - radius;
    const int upper = center + radius;
    if (src <= lower) {
        return 255u;
    }
    if (src >= upper) {
        return 0u;
    }
    const int scale = 256 / (2 * radius);
    const int value = scale * (upper - src);
    if (value <= 0) {
        return 0u;
    }
    if (value >= 255) {
        return 255u;
    }
    return static_cast<std::uint8_t>(value);
}

bool applySoftThresholdToImage(const std::uint8_t* src, std::size_t srcStride,
                               std::uint8_t* dst, std::size_t dstStride,
                               std::size_t width, std::size_t height,
                               int center, int radius) {
    if (src == nullptr || dst == nullptr || width == 0 || height == 0 ||
        radius < 1 || radius > 128 || srcStride < width || dstStride < width) {
        return false;
    }
    for (std::size_t y = 0; y < height; ++y) {
        const std::uint8_t* srow = src + y * srcStride;
        std::uint8_t* drow = dst + y * dstStride;
        for (std::size_t x = 0; x < width; ++x) {
            drow[x] = softThresholdByte(srow[x], center, radius);
        }
    }
    return true;
}

bool constructSharedDimensionsState(
    SharedDimensionsState& out, SharedControlBlock* control,
    std::uint32_t width, std::uint32_t height,
    const std::function<void()>& callSourceVirtual,
    const std::function<bool()>& childAvailable,
    const std::function<void(std::uint32_t, std::uint32_t)>& initChild,
    const std::function<void()>& finishChild) {
    std::uint64_t* const globalBytes = out.globalPixelBytes;
    out = SharedDimensionsState{};
    out.globalPixelBytes = globalBytes;
    if (callSourceVirtual) {
        callSourceVirtual();
    }
    if (control == nullptr) {
        return false;
    }
    // Retains a strong reference and records the object fields.
    ++control->strongCount;
    out.control = control;
    out.width = width;
    out.height = height;
    if (out.globalPixelBytes != nullptr) {
        const std::uint64_t pixels =
            static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
        *out.globalPixelBytes += pixels * 4ull;
    }
    if (childAvailable && childAvailable()) {
        if (initChild) {
            initChild(width, height);
        }
        if (finishChild) {
            finishChild();
        }
    }
    return true;
}

bool classifySelectedRowsByPeakAndMean(
    const RowClassifyConfig& config,
    const std::vector<const std::int32_t*>& items,
    const std::vector<std::int32_t>& mask,
    std::vector<std::vector<std::int32_t>>& result) {
    result.clear();
    if (mask.size() < items.size()) {
        return false;
    }
    std::vector<const std::int32_t*> selected;
    selected.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (mask[i] != 0) {
            selected.push_back(items[i]);
        }
    }
    if (selected.empty()) {
        return false;
    }
    if (config.stride <= 0 || config.rowEnd < config.rowBegin) {
        return false;
    }
    const std::int32_t rows = (config.rowEnd - config.rowBegin) / config.stride;
    if (rows <= 0) {
        return false;
    }
    if (config.bucketCount < 2) {
        result.assign(selected.size(), std::vector<std::int32_t>(
                                           static_cast<std::size_t>(rows), 0));
        return true;
    }
    result.resize(selected.size());
    for (std::size_t item = 0; item < selected.size(); ++item) {
        if (selected[item] == nullptr) {
            result.clear();
            return false;
        }
        std::vector<std::int32_t> buckets(static_cast<std::size_t>(rows), 0);
        for (std::int32_t r = 0; r < rows; ++r) {
            const std::int32_t* row =
                selected[item] + config.rowBegin + r * config.stride;
            std::int64_t sumAbs = 0;
            std::uint32_t maxAbs = 0;
            for (std::int32_t j = 0; j < config.stride; ++j) {
                const std::int32_t v = row[j];
                const std::uint32_t a =
                    v < 0 ? static_cast<std::uint32_t>(-static_cast<std::int64_t>(v))
                          : static_cast<std::uint32_t>(v);
                maxAbs = std::max(maxAbs, a);
                sumAbs += static_cast<std::int64_t>(a);
            }
            const double scaled =
                (100.0 / static_cast<double>(config.stride)) *
                static_cast<double>(sumAbs);
            std::int32_t chosen = config.bucketCount - 1;
            for (std::int32_t k = 0; k < config.bucketCount - 1; ++k) {
                const std::int32_t maxThreshold =
                    static_cast<std::size_t>(k) < config.maxAbsThresholds.size()
                        ? config.maxAbsThresholds[static_cast<std::size_t>(k)]
                        : std::numeric_limits<std::int32_t>::max();
                const std::int32_t meanThreshold =
                    static_cast<std::size_t>(k) <
                            config.scaledMeanThresholds.size()
                        ? config.scaledMeanThresholds[static_cast<std::size_t>(k)]
                        : -1;
                const bool maxOk =
                    static_cast<std::uint32_t>(maxThreshold) >= maxAbs &&
                    maxThreshold >= 0;
                const bool meanOk =
                    meanThreshold < 0 || scaled < static_cast<double>(meanThreshold);
                if (maxOk && meanOk) {
                    chosen = k;
                    break;
                }
            }
            buckets[static_cast<std::size_t>(r)] = chosen;
        }
        result[item] = std::move(buckets);
    }
    return true;
}

std::size_t compactNonZeroMask(std::int32_t* values,
                               const std::int32_t* mask,
                               std::size_t count) {
    if (values == nullptr || mask == nullptr) {
        return 0;
    }
    std::size_t write = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (mask[i] != 0) {
            values[write++] = values[i];
        }
    }
    return write;
}

int runCompactNonZeroMaskAndCall(
    std::int32_t* values, const std::int32_t* mask, std::size_t count,
    const std::function<void(std::int32_t*, std::size_t, std::int32_t)>& call1848) {
    const std::size_t retained = compactNonZeroMask(values, mask, count);
    if (retained > 0 && call1848) {
        call1848(values, retained, 0x2ee);
    }
    return 0;
}

} // namespace artemis::res::w2
