#pragma once

#include "artemis/runtime.hpp"

namespace artemis::media {
// One active browser-decoded MP4. The media component delivers completion
// events; this class owns the element, Blob URL and fullscreen texture.
class BrowserVideo {
public:
    enum class State { playing, ended, failed };
    BrowserVideo() = default;
    ~BrowserVideo() { close(); }
    BrowserVideo(const BrowserVideo&) = delete;
    BrowserVideo& operator=(const BrowserVideo&) = delete;

    bool open(const Bytes& data, int overlayId, bool loop, int volume, bool fullscreen,
              bool replacingFullscreen, std::string& error);
    void close();
    void pause();
    void play();
    void setVolume(int volume);
    Reply unmuteAt(double volume);
    State update(int& width, int& height, int& presented, std::string& error);
    State updateFullscreen(int& width, int& height, std::string& error);
    unsigned texture() const { return texture_; }

private:
    int id_ = 0;
    unsigned texture_ = 0;
};
} // namespace artemis::media
