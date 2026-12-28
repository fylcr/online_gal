// Independent Ogg Theora decoder (libogg + libtheoradec) with optional
// in-container Vorbis audio track extraction.
#include "media_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <ogg/ogg.h>
#include <theora/theoradec.h>

namespace artemis {
namespace media {
namespace {

struct Pkt {
    Bytes data;
    ogg_int64_t granulepos = 0;
    long packetno = 0;
    bool bos = false;
    bool eos = false;
};

ogg_packet makeOp(const Pkt& p) {
    ogg_packet op{};
    op.packet = const_cast<unsigned char*>(p.data.empty() ? nullptr : p.data.data());
    op.bytes = static_cast<long>(p.data.size());
    op.b_o_s = p.bos ? 1 : 0;
    op.e_o_s = p.eos ? 1 : 0;
    op.granulepos = p.granulepos;
    op.packetno = p.packetno;
    return op;
}

inline std::uint8_t clampByte(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<std::uint8_t>(v);
}

} // namespace

struct VideoPlayer::Impl {
    Bytes source;
    std::vector<Pkt> videoPackets;
    std::size_t nextPacket = 0;
    std::uint64_t sequentialFrame = 0;

    bool hasInfo = false;
    th_info info{};
    th_comment comment{};
    th_dec_ctx* decoder = nullptr;

    int width = 0;
    int height = 0;
    double fpsNum = 30.0;
    double fpsDen = 1.0;
    int keyShift = 0;

    bool hasAudio = false;
    DecodedClip audio;
    std::string audioError;

    void reset() {
        if (decoder) {
            th_decode_free(decoder);
            decoder = nullptr;
        }
        if (hasInfo) {
            th_info_clear(&info);
            th_comment_clear(&comment);
            hasInfo = false;
        }
        videoPackets.clear();
        nextPacket = 0;
        sequentialFrame = 0;
        width = height = 0;
        hasAudio = false;
        audio = DecodedClip{};
        audioError.clear();
        source.clear();
    }

    bool parse(const Bytes& data, std::string& error);
    bool convert(const th_ycbcr_buffer ycbcr, Frame& out);
};

bool VideoPlayer::Impl::parse(const Bytes& data, std::string& error) {
    source = data;
    if (data.empty()) {
        error = "theora: empty input";
        return false;
    }
    ogg_sync_state oy{};
    if (ogg_sync_init(&oy) != 0) {
        error = "theora: ogg_sync_init failed";
        return false;
    }
    std::map<int, std::unique_ptr<ogg_stream_state>> streams;
    std::map<int, std::vector<Pkt>> packets;
    std::map<int, Bytes> rawPages;

    std::size_t pos = 0;
    while (pos < data.size()) {
        const std::size_t chunk = std::min<std::size_t>(data.size() - pos, 8192);
        char* buf = ogg_sync_buffer(&oy, static_cast<long>(chunk));
        if (!buf) {
            ogg_sync_clear(&oy);
            error = "theora: ogg_sync_buffer failed";
            return false;
        }
        std::memcpy(buf, data.data() + pos, chunk);
        ogg_sync_wrote(&oy, static_cast<long>(chunk));
        pos += chunk;
        for (;;) {
            ogg_page og{};
            const int r = ogg_sync_pageout(&oy, &og);
            if (r == 0) break;
            if (r < 0) continue; // resync after garbage
            const int serial = ogg_page_serialno(&og);
            auto it = streams.find(serial);
            if (it == streams.end()) {
                auto st = std::make_unique<ogg_stream_state>();
                if (ogg_stream_init(st.get(), serial) != 0) {
                    ogg_sync_clear(&oy);
                    error = "theora: ogg_stream_init failed";
                    return false;
                }
                it = streams.emplace(serial, std::move(st)).first;
            }
            Bytes& raw = rawPages[serial];
            raw.insert(raw.end(), og.header, og.header + og.header_len);
            raw.insert(raw.end(), og.body, og.body + og.body_len);
            if (ogg_stream_pagein(it->second.get(), &og) != 0) continue;
            ogg_packet op{};
            while (ogg_stream_packetout(it->second.get(), &op) == 1) {
                Pkt p;
                if (op.packet && op.bytes > 0) {
                    p.data.assign(op.packet, op.packet + op.bytes);
                }
                p.granulepos = op.granulepos;
                p.packetno = op.packetno;
                p.bos = op.b_o_s != 0;
                p.eos = op.e_o_s != 0;
                packets[serial].push_back(std::move(p));
            }
        }
    }
    // Drain remaining pages (already handled by pageout loop above).
    ogg_sync_clear(&oy);
    for (auto& kv : streams) {
        if (kv.second) ogg_stream_clear(kv.second.get());
    }
    streams.clear();

    int theoraSerial = -1;
    int vorbisSerial = -1;
    for (const auto& kv : packets) {
        if (kv.second.empty()) continue;
        const Bytes& first = kv.second.front().data;
        if (first.size() >= 7 && first[0] == 0x80 && std::memcmp(first.data() + 1, "theora", 6) == 0) {
            if (theoraSerial < 0) theoraSerial = kv.first;
        } else if (first.size() >= 7 && first[0] == 0x01 && std::memcmp(first.data() + 1, "vorbis", 6) == 0) {
            if (vorbisSerial < 0) vorbisSerial = kv.first;
        }
    }
    if (theoraSerial < 0) {
        error = "theora: no Theora logical stream found";
        return false;
    }
    videoPackets = std::move(packets[theoraSerial]);

    // Parse the three Theora headers.
    th_info_init(&info);
    th_comment_init(&comment);
    hasInfo = true;
    th_setup_info* setup = nullptr;
    std::size_t idx = 0;
    while (idx < videoPackets.size() && !setup) {
        ogg_packet op = makeOp(videoPackets[idx]);
        const int r = th_decode_headerin(&info, &comment, &setup, &op);
        ++idx;
        if (r < 0) {
            error = "theora: invalid header packet";
            reset();
            return false;
        }
    }
    if (!setup) {
        error = "theora: missing setup header";
        reset();
        return false;
    }
    decoder = th_decode_alloc(&info, setup);
    th_setup_free(setup);
    if (!decoder) {
        error = "theora: decoder allocation failed";
        reset();
        return false;
    }
    width = static_cast<int>(info.pic_width);
    height = static_cast<int>(info.pic_height);
    if (width <= 0 || height <= 0) {
        width = static_cast<int>(info.frame_width);
        height = static_cast<int>(info.frame_height);
    }
    if (width <= 0 || height <= 0) {
        error = "theora: invalid picture dimensions";
        reset();
        return false;
    }
    fpsNum = info.fps_numerator > 0 ? static_cast<double>(info.fps_numerator) : 30.0;
    fpsDen = info.fps_denominator > 0 ? static_cast<double>(info.fps_denominator) : 1.0;
    keyShift = info.keyframe_granule_shift;
    nextPacket = idx;

    // Optional audio track in the same Ogg file.
    if (vorbisSerial >= 0) {
        auto rawIt = rawPages.find(vorbisSerial);
        if (rawIt != rawPages.end() && !rawIt->second.empty()) {
            DecodedClip clip;
            std::string audioErr;
            if (decodeAudio(rawIt->second, clip, audioErr)) {
                audio = std::move(clip);
                hasAudio = true;
            } else {
                audioError = audioErr;
            }
        }
    }
    return true;
}

bool VideoPlayer::Impl::convert(const th_ycbcr_buffer ycbcr, Frame& out) {
    out.width = width;
    out.height = height;
    out.rgba.assign(static_cast<std::size_t>(width) * height * 4, 255);
    const th_img_plane& yp = ycbcr[0];
    const th_img_plane& up = ycbcr[1];
    const th_img_plane& vp = ycbcr[2];
    int sx = 2, sy = 2;
    if (info.pixel_fmt == TH_PF_422) { sx = 2; sy = 1; }
    else if (info.pixel_fmt == TH_PF_444) { sx = 1; sy = 1; }
    const int picX = static_cast<int>(info.pic_x);
    const int picY = static_cast<int>(info.pic_y);
    const int yH = static_cast<int>(yp.height);
    const int cW = static_cast<int>(up.width);
    const int cH = static_cast<int>(up.height);
    const int yStride = static_cast<int>(yp.stride);
    const int uStride = static_cast<int>(up.stride);
    const int vStride = static_cast<int>(vp.stride);
    if (!yp.data || !up.data || !vp.data) return false;

    for (int py = 0; py < height; ++py) {
        const int yRow = picY + py;
        const int cy = std::min(cH - 1, std::max(0, yRow / sy));
        for (int px = 0; px < width; ++px) {
            const int xCol = picX + px;
            const int cx = std::min(cW - 1, std::max(0, xCol / sx));
            const int yy = std::min(yH - 1, std::max(0, yRow));
            const int yv = yp.data[yy * yStride + xCol];
            const int uv = up.data[cy * uStride + cx];
            const int vv = vp.data[cy * vStride + cx];
            const int c = yv - 16;
            const int d = uv - 128;
            const int e = vv - 128;
            const std::size_t o = (static_cast<std::size_t>(py) * width + px) * 4;
            out.rgba[o + 0] = clampByte((298 * c + 409 * e + 128) >> 8);
            out.rgba[o + 1] = clampByte((298 * c - 100 * d - 208 * e + 128) >> 8);
            out.rgba[o + 2] = clampByte((298 * c + 516 * d + 128) >> 8);
            out.rgba[o + 3] = 255;
        }
    }
    return true;
}

VideoPlayer::VideoPlayer() : impl_(std::make_unique<Impl>()) {}
VideoPlayer::~VideoPlayer() {
    if (impl_) impl_->reset();
}

bool VideoPlayer::open(const Bytes& data, std::string& error) {
    impl_->reset();
    return impl_->parse(data, error);
}

void VideoPlayer::close() {
    impl_->reset();
}

void VideoPlayer::rewind() {
    if (impl_->source.empty()) return;
    Bytes copy = impl_->source;
    std::string ignored;
    impl_->reset();
    impl_->parse(copy, ignored);
}

bool VideoPlayer::hasAudio() const { return impl_->hasAudio; }

bool VideoPlayer::takeAudio(DecodedClip& out, std::string& error) const {
    if (!impl_->hasAudio) {
        error = impl_->audioError.empty() ? "theora: no audio track" : impl_->audioError;
        return false;
    }
    out = impl_->audio;
    return true;
}

int VideoPlayer::width() const { return impl_->width; }
int VideoPlayer::height() const { return impl_->height; }

double VideoPlayer::frameDurationMs() const {
    if (impl_->fpsNum <= 0.0) return 1000.0 / 30.0;
    return 1000.0 * impl_->fpsDen / impl_->fpsNum;
}

bool VideoPlayer::nextFrame(Frame& out, std::string& error) {
    if (!impl_->decoder) {
        error = "theora: decoder not open";
        return false;
    }
    while (impl_->nextPacket < impl_->videoPackets.size()) {
        const Pkt& p = impl_->videoPackets[impl_->nextPacket++];
        ogg_packet op = makeOp(p);
        ogg_int64_t granule = op.granulepos;
        const int r = th_decode_packetin(impl_->decoder, &op, &granule);
        if (r < 0) {
            error = "theora: frame decode failed (" + std::to_string(r) + ")";
            return false;
        }
        if (r > 0) continue; // need more / duplicate packet
        th_ycbcr_buffer ycbcr;
        if (th_decode_ycbcr_out(impl_->decoder, ycbcr) != 0) continue;
        if (!impl_->convert(ycbcr, out)) {
            error = "theora: plane conversion failed";
            return false;
        }
        double frameNo = static_cast<double>(impl_->sequentialFrame);
        if (granule >= 0) {
            const ogg_int64_t key = granule >> impl_->keyShift;
            const ogg_int64_t delta = granule - (key << impl_->keyShift);
            frameNo = static_cast<double>(key + delta);
        }
        impl_->sequentialFrame = static_cast<std::uint64_t>(frameNo) + 1;
        out.ptsMs = frameNo * 1000.0 * impl_->fpsDen / impl_->fpsNum;
        if (out.ptsMs < 0.0) out.ptsMs = 0.0;
        return true;
    }
    return false;
}

} // namespace media
} // namespace artemis
