#pragma once

#include "scene_internal.hpp"
#include <array>
#include <deque>
#include <map>

namespace artemis::scene {

struct FontState {
    Fields live;
    // Only explicit overrides relative to the backlog's own base font.
    Fields history;
};
bool historyFontKey(std::string_view key);

struct MessageIcon {
    bool enabled = false;
    std::string layer;
};
struct MessageMarker : MessageIcon {
    std::int32_t left = 0, top = 0;
};

// Definitions belong to the message target. The current wait attachment
// and the playback mode are transient, not part of these records.
struct MessageCues {
    bool homing = false;
    MessageMarker marker, pageMarker;
    MessageIcon automatic;
};

using EffectTrack = std::vector<GlyphEffect>;

// Definitions belong to the history object, not the current message or
// the layer used to display a page. Order is significant in the archive.
struct PageTurns {
    enum Direction { downIn, downOut, upIn, upOut };
    static constexpr std::array<std::string_view, 4> names{
        "backlog_down_in", "backlog_down_out", "backlog_up_in", "backlog_up_out"
    };
    std::array<EffectTrack, names.size()> tracks;

    EffectTrack* find(std::string_view type) {
        for (std::size_t i = 0; i < names.size(); ++i)
            if (names[i] == type) return &tracks[i];
        return nullptr;
    }
    bool empty() const {
        for (const auto& track : tracks) if (!track.empty()) return false;
        return true;
    }
};

// A page owns its replay commands and their font overrides. The live
// window and the archive must not have independent queues or byte counts.
class Backlog {
    std::deque<HistoryPage> pages_;
    std::size_t bytes_ = 0;
public:
    static constexpr std::size_t pageLimit = 101, legacyPageLimit = 256;
    PageTurns turns; // clearing captured pages does not reset effect definitions
    bool empty() const { return pages_.empty(); }
    std::size_t size() const { return pages_.size(); }
    auto begin() const { return pages_.begin(); }
    auto end() const { return pages_.end(); }
    const HistoryPage& operator[](std::size_t i) const { return pages_[i]; }
    void clear();
    float position(float top, float gap);
    // Live capture may evict pages. Restore must accept every page or fail.
    std::size_t remember(HistoryPage page);
    bool restore(HistoryPage page);
    void restoreBounds(std::size_t i, PageBounds bounds) { pages_.at(i).bounds = bounds; }
    std::size_t remaining() const { return HistoryPage::limit - bytes_; }
};

// Logical state for future prints. A live page, its GL atlas and an open
// backlog window are presentation objects, not part of the message archive.
struct MessageState {
    using TextEffects = std::map<std::string, EffectTrack>;

    // Voice boundaries can precede the first drawable on a message target.
    // Only completed pages enter the archive, never these live captures.
    struct Capture {
        HistoryPage page;
        bool printed = false;
    };
    std::map<std::string, Capture> captures;
    Backlog history;
    std::string historyLayer = "backlog";
    bool recording = true, includeFont = true;
    Fields defaults;
    std::string currentTarget = "message";
    std::deque<std::string> savedTargets;
    std::map<std::string, std::vector<FontState>> styles;
    std::map<std::string, TextEffects> effects;
    std::map<std::string, MessageCues> cues;

    bool encode(std::string& output) const;
    bool decode(std::string_view data);
};
bool validEffectKind(std::string_view kind);
} // namespace artemis::scene
