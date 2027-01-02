#include "mja.hpp"

#include "../host/jpeg.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace artemis::media {
namespace {

std::uint32_t milliseconds(double now) {
    return static_cast<std::uint32_t>(std::fmod(std::floor(now), 4294967296.0));
}

} // namespace

bool MjaSequence::open(Bytes source, VideoPlayer::Frame& first, std::string& error) {
    *this = MjaSequence{};
    if (source.size() < 8 || source[0] != 'M' || source[1] != 'J' || source[2] != 'A' ||
        source.size() > std::numeric_limits<std::uint32_t>::max()) {
        error = "MJA: invalid header";
        return false;
    }
    std::size_t cursor = 4;
    auto word = [&](std::uint32_t& value) {
        if (source.size() - cursor < 4) return false;
        const auto* p = source.data() + cursor;
        value = p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
        cursor += 4;
        return true;
    };
    std::uint32_t rate;
    if (!word(rate) || !rate) { error = "MJA: invalid frame rate"; return false; }
    const bool hasMask = (source[3] & 1) != 0;
    // Each length precedes its own payload. Only a clean record boundary is EOF.
    while (cursor < source.size()) {
        Record record{};
        auto payload = [&](std::uint32_t& size) {
            if (!word(size) || !size || size > source.size() - cursor ||
                size > std::numeric_limits<int>::max()) return false;
            cursor += size;
            return true;
        };
        if (!payload(record.imageSize)) { error = "MJA: invalid image length"; return false; }
        record.offset = static_cast<std::uint32_t>(cursor - record.imageSize);
        if (hasMask && !payload(record.maskSize)) { error = "MJA: invalid mask length"; return false; }
        if (records_.size() >= 1000000) { error = "MJA: frame limit exceeded"; return false; }
        records_.push_back(record);
    }
    if (records_.empty()) { error = "MJA: empty stream"; return false; }
    source_ = std::move(source);
    intervalMs_ = 1000.f / static_cast<float>(rate);
    return decode(0, first, error);
}

bool MjaSequence::decode(std::size_t index, VideoPlayer::Frame& frame, std::string& error) const {
    const auto& record = records_[index];
    const auto* color = source_.data() + record.offset;
    const auto* mask = record.maskSize ? color + record.imageSize + 4 : nullptr;
    VideoPlayer::Frame next;
    image::JpegFailure failure;
    auto pixels = image::decodeJpeg(color, record.imageSize, next.width, next.height,
                                    mask, record.maskSize, {16u * 1024 * 1024, &failure});
    if (!pixels) {
        error = failure == image::JpegFailure::mask ? "MJA: invalid frame mask" : "MJA: invalid frame image";
        return false;
    }
    next.rgba.assign(pixels.get(), pixels.get() + 4 * next.width * next.height);
    next.ptsMs = index * static_cast<double>(intervalMs_);
    frame = std::move(next);
    return true;
}

void MjaSequence::pause(double monotonicMs, bool paused) {
    if (paused == paused_) return;
    if (paused) pausedAt_ = milliseconds(monotonicMs);
    else if (started_) start_ += milliseconds(monotonicMs) - pausedAt_;
    paused_ = paused;
}

MjaSequence::Result MjaSequence::update(double monotonicMs, bool loop, VideoPlayer::Frame& frame,
                                        std::string& error) {
    if (paused_ || !intervalMs_) return Result::unchanged;
    const auto now = milliseconds(monotonicMs);
    if (!started_) {
        started_ = true;
        start_ = now;
        return Result::unchanged; // open already presented frame zero
    }
    // The original uses an unsigned millisecond difference, then f32 division.
    // A late tick selects one indexed frame, not all intermediate images.
    const float position = std::floor(static_cast<float>(now - start_) / intervalMs_);
    const auto last = records_.size() - 1;
    const bool boundary = position >= static_cast<float>(last);
    const int target = boundary ? static_cast<int>(last) : static_cast<int>(position);
    const bool changed = target != current_;
    if (changed && !decode(target, frame, error)) return Result::error;
    current_ = target;
    if (boundary) {
        if (!loop) { intervalMs_ = 0; return Result::finished; }
        start_ = now;
    }
    return changed ? Result::presented : Result::unchanged;
}

} // namespace artemis::media
