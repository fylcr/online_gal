// Single implementation unit for stb_vorbis plus RIFF/WAVE PCM decoding.
#include "media_internal.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "stb_vorbis.c"

namespace artemis {
namespace media {
namespace {

std::uint16_t rd16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint32_t rd32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

bool decodeVorbis(const Bytes& data, DecodedClip& out, std::string& error) {
    if (data.empty() || data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        error = "vorbis: invalid or oversized input";
        return false;
    }
    int vErr = 0;
    stb_vorbis* v = stb_vorbis_open_memory(data.data(), static_cast<int>(data.size()), &vErr, nullptr);
    if (!v) {
        error = "vorbis: open failed (" + std::to_string(vErr) + ")";
        return false;
    }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    if (info.channels < 1 || info.channels > 2) {
        stb_vorbis_close(v);
        error = "vorbis: unsupported channel count " + std::to_string(info.channels);
        return false;
    }
    if (info.sample_rate <= 0) {
        stb_vorbis_close(v);
        error = "vorbis: invalid sample rate";
        return false;
    }
    out.sampleRate = static_cast<std::uint32_t>(info.sample_rate);
    out.channels = static_cast<std::uint32_t>(info.channels);
    out.samples.clear();

    const int chunkFrames = 4096;
    std::vector<short> chunk(static_cast<std::size_t>(chunkFrames) * out.channels);
    for (;;) {
        int got = stb_vorbis_get_samples_short_interleaved(
            v, static_cast<int>(out.channels), chunk.data(),
            static_cast<int>(chunk.size()));
        if (got <= 0) break;
        const std::size_t count = static_cast<std::size_t>(got) * out.channels;
        out.samples.insert(out.samples.end(), chunk.begin(), chunk.begin() + count);
    }
    stb_vorbis_close(v);
    if (out.samples.empty()) {
        error = "vorbis: no PCM decoded";
        return false;
    }
    return true;
}

bool decodeWav(const Bytes& data, DecodedClip& out, std::string& error) {
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0 ||
        std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
        error = "wav: not a RIFF/WAVE file";
        return false;
    }
    std::size_t pos = 12;
    std::uint16_t format = 0, channels = 0, bits = 0, blockAlign = 0;
    std::uint32_t rate = 0;
    const std::uint8_t* pcm = nullptr;
    std::size_t pcmBytes = 0;
    while (pos + 8 <= data.size()) {
        const std::uint8_t* hdr = data.data() + pos;
        const std::uint32_t size = rd32(hdr + 4);
        const std::size_t body = pos + 8;
        if (std::memcmp(hdr, "fmt ", 4) == 0) {
            if (size < 16 || body + 16 > data.size()) {
                error = "wav: truncated fmt chunk";
                return false;
            }
            format = rd16(data.data() + body);
            channels = rd16(data.data() + body + 2);
            rate = rd32(data.data() + body + 4);
            blockAlign = rd16(data.data() + body + 12);
            bits = rd16(data.data() + body + 14);
        } else if (std::memcmp(hdr, "data", 4) == 0) {
            pcm = data.data() + body;
            pcmBytes = std::min<std::size_t>(size, data.size() - body);
            break;
        }
        const std::size_t advance = static_cast<std::size_t>(size) + (size & 1u);
        if (advance > data.size() - body) break;
        pos = body + advance;
    }
    if (!pcm || format != 1 || (channels != 1 && channels != 2) ||
        (bits != 8 && bits != 16) || rate == 0) {
        error = "wav: unsupported format (PCM 8/16-bit mono/stereo only)";
        return false;
    }
    const std::size_t bytesPer = bits / 8u;
    const std::size_t frameBytes = bytesPer * channels;
    if (blockAlign != 0 && blockAlign != frameBytes) {
        error = "wav: unsupported block alignment";
        return false;
    }
    const std::size_t frames = pcmBytes / frameBytes;
    out.sampleRate = rate;
    out.channels = channels;
    out.samples.resize(frames * channels);
    for (std::size_t i = 0; i < out.samples.size(); ++i) {
        if (bits == 8) {
            out.samples[i] = static_cast<std::int16_t>(
                (static_cast<int>(pcm[i]) - 128) * 256);
        } else {
            const std::uint8_t* s = pcm + i * 2;
            out.samples[i] = static_cast<std::int16_t>(rd16(s));
        }
    }
    if (out.samples.empty()) {
        error = "wav: no PCM samples";
        return false;
    }
    return true;
}

// Only leaves advertise suffixes. In particular the dispatcher cannot be
// inserted as a child of itself. Each attempt starts at byte zero.
struct ClipLoader {
    std::array<const char*, 2> suffixes;
    bool (*decode)(const Bytes&, DecodedClip&, std::string&);
};

constexpr ClipLoader loaders[] = {
    {{"ogg", "OGG"}, decodeVorbis},
    {{"wav", "WAV"}, decodeWav},
};

bool decodeFile(const Bytes& data, const std::string& path, DecodedClip& out, std::string& error) {
    const auto dot = path.find_last_of('.');
    const auto suffix = dot == std::string::npos ? std::string_view{}
                                                : std::string_view(path).substr(dot + 1);
    const ClipLoader* preferred = nullptr;
    for (const auto& loader : loaders) {
        for (const auto* name : loader.suffixes) {
            if (suffix == name) preferred = &loader;
        }
    }
    auto attempt = [&](const ClipLoader& loader) {
        DecodedClip clip;
        std::string why;
        if (!loader.decode(data, clip, why)) {
            if (error.empty()) error = std::move(why);
            return false;
        }
        out = std::move(clip);
        error.clear();
        return true;
    };
    if (preferred && attempt(*preferred)) return true;
    for (const auto& loader : loaders) {
        if (&loader != preferred && attempt(loader)) return true;
    }
    return false;
}

} // namespace

bool loadAudio(Resources& files, const std::string& path, DecodedClip& out, std::string& error) {
    out = {};
    error.clear();
    Bytes data;
    std::string readError;
    bool missing = false;
    if (files.read(path, data, readError, &missing)) return decodeFile(data, path, out, error);

    auto readFailed = [&](const std::string& name) {
        trace("media", "read-failed", name);
        error = "media: " + (readError.empty() ? ("cannot read " + name) : readError);
        return false;
    };
    const auto leaf = std::string_view(path).substr(path.find_last_of("/\\") + 1);
    if (!missing || leaf.empty() || leaf == "." || leaf == "..") return readFailed(path);

    // A missing exact name permits appending (not replacing) suffixes.
    // A failed transfer, invalid path or corrupt resource must not be hidden.
    std::string originalError = std::move(readError);
    for (const auto& loader : loaders) {
        for (const auto* suffix : loader.suffixes) {
            const auto name = path + "." + suffix;
            if (!files.read(name, data, readError, &missing)) {
                if (!missing) return readFailed(name);
                continue;
            }
            trace("media", "suffix-open", name);
            DecodedClip clip;
            if (!loader.decode(data, clip, error)) return false;
            out = std::move(clip);
            return true;
        }
    }
    readError = std::move(originalError);
    return readFailed(path);
}

bool decodeAudio(const Bytes& data, DecodedClip& out, std::string& error) {
    out = DecodedClip{};
    if (data.size() >= 4 && std::memcmp(data.data(), "RIFF", 4) == 0) {
        return decodeWav(data, out, error);
    }
    return decodeVorbis(data, out, error);
}

} // namespace media
} // namespace artemis
