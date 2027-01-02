#pragma once

#include "media_internal.hpp"

namespace artemis::media {

// Indexed image stream. Offsets refer to the owned file, not pointers into the
// JS heap: the resource read can suspend and grow memory before ownership moves.
class MjaSequence {
public:
    enum class Result { unchanged, presented, finished, error };

    bool open(Bytes source, VideoPlayer::Frame& first, std::string& error);
    Result update(double monotonicMs, bool loop, VideoPlayer::Frame& frame, std::string& error);
    void pause(double monotonicMs, bool paused);
    int index() const { return current_; }

private:
    struct Record { std::uint32_t offset, imageSize, maskSize; };
    bool decode(std::size_t index, VideoPlayer::Frame& frame, std::string& error) const;
    Bytes source_;
    std::vector<Record> records_;
    float intervalMs_ = 0;
    std::uint32_t start_ = 0, pausedAt_ = 0;
    bool started_ = false, paused_ = false;
    int current_ = 0;
};

} // namespace artemis::media
