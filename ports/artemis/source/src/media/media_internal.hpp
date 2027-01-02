// Independent C++17 media module internals for the Artemis engine.
// Audio: Vorbis (stb_vorbis) / WAV PCM decoded to signed 16-bit, mixed in
// software at 48 kHz stereo and submitted to Emscripten OpenAL.
// Video: Ogg Theora via libogg/libtheoradec, presented on a transparent
// overlay canvas aligned with Module.canvas, with optional Vorbis audio track.
#pragma once

#include "artemis/runtime.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace artemis {
namespace media {

struct DecodedClip {
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    std::vector<std::int16_t> samples; // interleaved, native rate

    std::uint64_t frames() const {
        if (channels == 0) return 0;
        return static_cast<std::uint64_t>(samples.size()) / channels;
    }
};

// Decodes Ogg Vorbis or RIFF/WAVE PCM from memory. Returns false with a
// diagnostic on unsupported or corrupt input.
bool decodeAudio(const Bytes& data, DecodedClip& out, std::string& error);
// File-based clips use the ordered loader list; video demux owns its bytes.
bool loadAudio(Resources& files, const std::string& path, DecodedClip& out, std::string& error);

// Streaming Ogg Theora decoder. Frames are decoded on demand; the current
// frame is kept in `Frame::rgba` (cropped display picture, RGBA8).
class VideoPlayer {
public:
    struct Frame {
        std::vector<std::uint8_t> rgba;
        int width = 0;
        int height = 0;
        double ptsMs = 0.0;
    };

    VideoPlayer();
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    // Opens an Ogg Theora file, parses the three headers and locates an
    // optional Vorbis audio track in the same Ogg physical stream.
    bool open(const Bytes& data, std::string& error);
    void close();
    void rewind();

    bool hasAudio() const;
    // Copies the decoded audio track (valid after open()).
    bool takeAudio(DecodedClip& out, std::string& error) const;

    int width() const;
    int height() const;
    double frameDurationMs() const;

    // Decodes the next video frame. Returns false at end of stream (or on
    // error, with `error` set). On a duplicate/need-more packet it advances
    // internally and continues.
    bool nextFrame(Frame& out, std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Transparent overlay canvas aligned to Module.canvas (WASM browser only;
// no-ops elsewhere). Coordinates are in logical frame pixels.
namespace overlay {
void create(int id, int x, int y, int dw, int dh, int alpha, int frameW, int frameH, bool sideCut);
void submit(int id, const std::uint8_t* rgba, int width, int height);
void setAlpha(int id, int alpha);
void release(int id);
} // namespace overlay

} // namespace media
} // namespace artemis
