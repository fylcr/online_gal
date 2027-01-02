#include "message_state.hpp"

#include <artemis/slot_io.hpp>
#include <cmath>
#include <cstring>
#include <limits>

namespace artemis::scene {
bool validEffectKind(std::string_view kind) {
    return kind == "in" || kind == "out" || kind == "show" || kind == "hide";
}

bool historyFontKey(std::string_view key) {
    return key == "face" || key == "size" || key == "bold" || key == "color" ||
           key == "shadow" || key == "outline" || key == "shadowcolor" || key == "outlinecolor" ||
           key == "rubysize" || key == "rubyoutline" || key == "rubyshadow" ||
           key == "kerning" || key == "rubykerning" || key == "spacetop" ||
           key == "spacemiddle" || key == "spacebottom";
}

void HistoryPage::invalidate() {
    runs.clear();
    bytes = limit + 1;
}

bool HistoryPage::setAnnotation(std::string value) {
    const auto used = bytes - annotation.size();
    if (used > limit || value.size() > limit - used) return false;
    bytes = used + value.size();
    annotation = std::move(value);
    return true;
}

bool HistoryPage::charge(std::size_t amount) {
    if (bytes > limit) return false;
    if (amount > limit - bytes) {
        // Reject the whole page, not just the oversize record or its prefix.
        invalidate();
        return false;
    }
    bytes += amount;
    return true;
}

bool HistoryPage::chargeRecord(const Fields& fields) {
    if (fields.size() > slot::maxFields) {
        invalidate();
        return false;
    }
    // Keep the original history budget units for run and field overhead.
    constexpr std::size_t runCost = 64, fieldCost = 32;
    if (!charge(runCost)) return false;
    for (const auto& [key, value] : fields)
        if (!charge(fieldCost) || !charge(key.size()) || !charge(value.size())) return false;
    return true;
}

bool HistoryPage::appendVoice(VoiceCue cue) {
    if (!chargeRecord(cue.args)) return false;
    runs.emplace_back(std::move(cue));
    return true;
}

bool HistoryPage::endVoice() {
    if (!chargeRecord({})) return false;
    runs.emplace_back(EndVoice{});
    return true;
}

bool HistoryPage::append(const std::string& text, const std::string& ruby, const Fields& font,
                         bool continueRuby, HistoryBreak lineBreak) {
    if (bytes > limit) return false;
    const bool printing = lineBreak == HistoryBreak::none;
    if (printing && text.empty()) return true;
    // Breaks and voice boundaries both separate equal-looking runs.
    if (!charge(text.size())) return false;
    auto* tail = runs.empty() ? nullptr : std::get_if<HistoryRun>(&runs.back());
    if (printing && (ruby.empty() || continueRuby) && tail && tail->lineBreak == HistoryBreak::none &&
        tail->ruby == ruby && tail->font == font) {
        tail->text += text;
        return true;
    }
    if (!printing || !ruby.empty() || !font.empty() || !runs.empty()) {
        if (!chargeRecord(font) || !charge(ruby.size())) return false;
    }
    runs.emplace_back(HistoryRun{text, ruby, font, lineBreak});
    return true;
}

void Backlog::clear() {
    pages_.clear();
    bytes_ = 0;
}

float Backlog::position(float top, float gap) {
    for (auto& page : pages_) {
        page.offset = top;
        top += gap + (page.bounds.bottom + 1.f);
    }
    return top;
}

std::size_t Backlog::remember(HistoryPage page) {
    if (page.bytes > HistoryPage::limit) return 0;
    // Acquire storage before evicting anything. A restored legacy history
    // may need more than one eviction on its first live append.
    pages_.push_back(std::move(page));
    bytes_ += pages_.back().bytes;
    const auto count = pages_.size();
    while (pages_.size() > pageLimit || bytes_ > HistoryPage::limit) {
        bytes_ -= pages_.front().bytes;
        pages_.pop_front();
    }
    return count - pages_.size();
}

bool Backlog::restore(HistoryPage page) {
    if (size() >= legacyPageLimit || page.bytes > remaining()) return false;
    pages_.push_back(std::move(page));
    bytes_ += pages_.back().bytes;
    return true;
}

namespace {
using slot::maxSection;
using slot::Writer;
// Orthogonal to the run format: keep decoding v1-v5, including slots
// without geometry. The flag requires exactly one bounds pair per page.
constexpr std::uint32_t pageExtents = 0x100;
constexpr unsigned maxLayers = 4096, maxDepth = 256, maxEffects = 64;

struct Reader : slot::Reader {
    using slot::Reader::Reader;
    bool historyFont(Fields& font) {
        if (!fields(font)) return false;
        for (const auto& [key, value] : font)
            if (!historyFontKey(key)) return false;
        return true;
    }
};

// Sequential CTextLayer archive records (B261). The property order and
// units come from scetween. In older player slots the first word was a
// property name length; no supported name has length zero or one.
struct TextProperty {
    const char* name;
    float scriptUnits;
};
constexpr std::array<TextProperty, 6> textProperties{{
    {"left", 1}, {"top", 1}, {"alpha", 255},
    {"xscale", 100}, {"yscale", 100}, {"rotate", 1}
}};
constexpr std::uint32_t integerTween = 0, floatTween = 1;
// scetween clears this argument; the player cannot restore other schedules.
constexpr std::uint32_t defaultScheduleArgument = 0;

bool writeSwitch(Writer& w, bool value) {
    if (w.bytes.size() >= maxSection) return false;
    w.bytes.push_back(static_cast<char>(value));
    return true;
}

bool readSwitch(Reader& r, bool& value) {
    if (r.rest.empty() || static_cast<unsigned char>(r.rest.front()) > 1) return false;
    value = r.rest.front() != 0;
    r.rest.remove_prefix(1);
    return true;
}

bool wholeMilliseconds(double ms) {
    return ms >= 0 && ms <= std::numeric_limits<std::uint32_t>::max() && ms == std::trunc(ms);
}

bool leavingTrack(std::string_view kind) { return kind == "out" || kind == "hide"; }

bool writeTextTween(Writer& w, const GlyphEffect& e, std::string_view kind) {
    std::size_t property = 0;
    while (property < textProperties.size() && e.property() != textProperties[property].name) ++property;
    if (property == textProperties.size() || !std::isfinite(e.difference) ||
        e.durationMs < 0 || e.intervalMs < 0 || e.randomDelayMs < 0) return false;

    // Page turns keep the v6 history layout. Old double-valued slots can
    // also carry fractional times and deltas not representable in this row.
    if (!kind.empty() && wholeMilliseconds(e.durationMs) && wholeMilliseconds(e.intervalMs) &&
        (e.randomDelayMs == 0 || e.randomDelayMs == 1) &&
        std::abs(e.difference) <= std::numeric_limits<float>::max()) {
        const auto units = textProperties[property].scriptUnits;
        const float delta = static_cast<float>(e.difference) / units;
        if (delta * units == e.difference) {
            std::uint32_t bits;
            static_assert(sizeof(bits) == sizeof(delta));
            std::memcpy(&bits, &delta, sizeof(bits));
            return w.word(floatTween) && w.word(static_cast<std::uint32_t>(property)) &&
                   writeSwitch(w, e.entire) && w.word(static_cast<unsigned>(e.easing)) &&
                   w.word(bits) && w.word(static_cast<std::uint32_t>(e.durationMs)) &&
                   w.word(static_cast<std::uint32_t>(e.intervalMs)) && writeSwitch(w, e.randomDelayMs != 0) &&
                   w.word(defaultScheduleArgument) && writeSwitch(w, leavingTrack(kind));
        }
    }
    return w.string(e.property()) && w.number(e.durationMs) && w.number(e.intervalMs) &&
           w.number(e.difference) && w.word(static_cast<unsigned>(e.easing)) &&
           w.number(e.randomDelayMs) && w.word(e.entire);
}

float legacyTweenDelta(const TextProperty& property, std::int32_t raw) {
    const std::string_view name = property.name;
    if (name == "alpha") return static_cast<float>(raw) / property.scriptUnits;
    if (name != "xscale" && name != "yscale") return static_cast<float>(raw);
    // Legacy 16.16 scales truncate the signed remainder separately. Both
    // arithmetic shifts round down, even for negative non-integral scales.
    constexpr std::int32_t one = 1 << 16;
    const auto whole = std::floor(double(raw) / one);
    const auto fraction = std::floor(double(raw % one) * property.scriptUnits / one);
    return static_cast<float>(whole * property.scriptUnits + fraction) / property.scriptUnits;
}

bool readTextTween(Reader& r, GlyphEffect& e, std::string_view kind, std::uint32_t version) {
    std::uint32_t property, ease, duration, interval, scheduleArgument;
    bool shuffled, leaving;
    if (!r.word(property) || property >= textProperties.size() || !readSwitch(r, e.entire) ||
        !r.word(ease) || ease > static_cast<unsigned>(Ease::inOutBounce)) return false;
    const auto& binding = textProperties[property];
    float delta;
    if (version == integerTween) {
        std::int32_t raw;
        if (!r.signedWord(raw)) return false;
        delta = legacyTweenDelta(binding, raw);
    } else {
        std::uint32_t bits;
        if (!r.word(bits)) return false;
        std::memcpy(&delta, &bits, sizeof(delta));
    }
    if (!std::isfinite(delta) || !r.word(duration) || !r.word(interval) || !readSwitch(r, shuffled) ||
        !r.word(scheduleArgument) || scheduleArgument != defaultScheduleArgument || !readSwitch(r, leaving) ||
        leaving != leavingTrack(kind) || !e.bind(binding.name)) return false;
    e.difference = delta * binding.scriptUnits;
    e.durationMs = duration;
    e.intervalMs = interval;
    e.randomDelayMs = shuffled;
    e.easing = static_cast<Ease>(ease);
    return std::isfinite(e.difference);
}

bool writeTrack(Writer& w, const EffectTrack& track, std::string_view kind = {}) {
    if (!w.count(track.size(), maxEffects)) return false;
    for (const auto& e : track) if (!writeTextTween(w, e, kind)) return false;
    return true;
}

bool readTrack(Reader& r, EffectTrack& track, std::string_view kind = {}) {
    std::uint32_t size;
    if (!r.count(size, maxEffects)) return false;
    track.resize(size);
    for (auto& e : track) {
        if (!kind.empty()) {
            const auto start = r.rest;
            std::uint32_t prefix;
            if (!r.word(prefix)) return false;
            if (prefix == integerTween || prefix == floatTween) {
                if (!readTextTween(r, e, kind, prefix)) return false;
                continue;
            }
            r.rest = start;
        }
        std::uint32_t ease, entire;
        std::string property;
        if (!r.string(property, 6) || !e.bind(std::move(property)) ||
            !r.number(e.durationMs) || e.durationMs < 0 || !r.number(e.intervalMs) || e.intervalMs < 0 ||
            !r.number(e.difference) || !r.word(ease) || ease > static_cast<unsigned>(Ease::inOutBounce) ||
            !r.number(e.randomDelayMs) || e.randomDelayMs < 0 || !r.word(entire) || entire > 1) return false;
        e.easing = static_cast<Ease>(ease);
        e.entire = entire != 0;
    }
    return true;
}

// Grouped archives align the font and command sequences. Voice boundaries
// consume empty font entries. This is a player format, not a Boost stream.
constexpr unsigned groupedHistory = 6, voiceHistory = 7;
bool writeHistoryObject(Writer& w, const Backlog& history) {
    const auto countPages = [&] { return w.count(history.size(), Backlog::legacyPageLimit); };
    if (!countPages()) return false;
    std::size_t remaining = HistoryPage::limit;
    for (const auto& page : history) {
        if (page.bytes > remaining || !w.endpoint(0) || !w.endpoint(0) ||
            !w.endpoint(page.bounds.right) || !w.endpoint(page.bounds.bottom) ||
            !w.string(page.annotation, remaining)) return false;
        remaining -= page.bytes;
    }
    if (remaining != history.remaining() || !countPages()) return false;
    for (const auto& page : history) {
        if (!w.count(page.runs.size(), 16384)) return false;
        for (const auto& item : page.runs) {
            const auto* run = std::get_if<HistoryRun>(&item);
            if (run ? !w.fields(run->font) : !w.fields({})) return false;
        }
    }
    if (!countPages()) return false;
    for (const auto& page : history) {
        // A command consumes its matching font entry, not a second allocation.
        if (!w.word(page.runs.size())) return false;
        for (const auto& item : page.runs) {
            if (const auto* cue = std::get_if<VoiceCue>(&item)) {
                if (!w.string("voice") || !w.word(cue->line) || !w.fields(cue->args)) return false;
            } else if (std::holds_alternative<EndVoice>(item)) {
                if (!w.string("/voice")) return false;
            } else {
                const auto& run = std::get<HistoryRun>(item);
                if (run.lineBreak == HistoryBreak::none) {
                    if (run.text.empty() || !w.string("print") || !w.string(run.text) || !w.string(run.ruby))
                        return false;
                } else if (!w.string("rt") || !w.word(run.lineBreak == HistoryBreak::ifOccupied))
                    return false;
            }
        }
    }
    unsigned tag = 3;
    for (const auto& track : history.turns.tracks)
        if (!w.word(tag++) || !writeTrack(w, track)) return false;
    return true;
}

bool readHistoryObject(Reader& r, Backlog& history, unsigned version) {
    std::uint32_t count, pages;
    if (!r.count(pages, Backlog::legacyPageLimit)) return false;
    std::vector<HistoryPage> records(pages);
    std::size_t remaining = HistoryPage::limit;
    for (auto& page : records) {
        float left, top;
        std::string note;
        if (!r.endpoint(left) || !r.endpoint(top) || left != 0 || top != 0 ||
            !r.endpoint(page.bounds.right) || !r.endpoint(page.bounds.bottom) ||
            !r.string(note, remaining) || !page.setAnnotation(std::move(note))) return false;
        remaining -= page.bytes;
    }
    if (!r.count(count, pages) || count != pages) return false;
    std::vector<std::vector<Fields>> fonts(pages);
    for (auto& sequence : fonts) {
        if (!r.count(count, 16384)) return false;
        sequence.resize(count);
        for (auto& font : sequence) if (!r.historyFont(font)) return false;
    }
    Backlog staged;
    if (!r.count(count, pages) || count != pages) return false;
    for (unsigned i = 0; i < pages; ++i) {
        auto& page = records[i];
        if (!r.word(count) || count != fonts[i].size()) return false;
        for (const auto& font : fonts[i]) {
            std::string op, text, ruby;
            if (!r.string(op, std::string_view("/voice").size())) return false;
            if (version == voiceHistory && op == "voice") {
                VoiceCue cue;
                if (!font.empty() || !r.signedWord(cue.line) || !r.fields(cue.args) ||
                    !page.appendVoice(std::move(cue))) return false;
            } else if (version == voiceHistory && op == "/voice") {
                if (!font.empty() || !page.endVoice()) return false;
            } else if (op == "rt") {
                bool omit;
                if (!r.flag(omit) || !page.append({}, {}, font, false,
                    omit ? HistoryBreak::ifOccupied : HistoryBreak::always)) return false;
            } else if (op != "print" || !r.string(text, staged.remaining()) || text.empty() ||
                       !r.string(ruby, staged.remaining()) || !page.append(text, ruby, font)) return false;
            if (page.bytes > staged.remaining()) return false;
        }
        if (!staged.restore(std::move(page))) return false;
    }
    unsigned tag = 3;
    for (auto& track : staged.turns.tracks) {
        std::uint32_t key;
        if (!r.word(key) || key != tag++ || !readTrack(r, track)) return false;
    }
    history = std::move(staged);
    return true;
}

// Legacy message sections keep the extent pairs at the end.
bool writeBacklog(Writer& w, const Backlog& history, unsigned version) {
    if (!w.count(history.size(), Backlog::legacyPageLimit)) return false;
    std::size_t remaining = HistoryPage::limit;
    for (const auto& page : history) {
        if (page.bytes > remaining) return false;
        if (version >= 3 && !w.string(page.annotation, HistoryPage::limit)) return false;
        if (version >= 2 && !w.count(page.runs.size(), 16384)) return false;
        for (const auto& item : page.runs) {
            const auto& run = std::get<HistoryRun>(item);
            if (run.lineBreak != HistoryBreak::none) {
                if (!w.string("rt") || !w.word(run.lineBreak == HistoryBreak::ifOccupied) ||
                    !w.fields(run.font)) return false;
                continue;
            }
            if (version >= 5 && !w.string("print")) return false;
            if (run.text.empty() || !w.string(run.text)) return false;
            if (version >= 2 && (!w.string(run.ruby) || !w.fields(run.font))) return false;
        }
        remaining -= page.bytes;
    }
    return remaining == history.remaining();
}

bool readBacklog(Reader& r, Backlog& history, unsigned version) {
    std::uint32_t n;
    if (!r.count(n, Backlog::legacyPageLimit)) return false;
    Backlog staged;
    for (unsigned i = 0; i < n; ++i) {
        HistoryPage page;
        if (version >= 3) {
            std::string note;
            if (!r.string(note, staged.remaining()) || !page.setAnnotation(std::move(note))) return false;
        }
        std::uint32_t runs = 1;
        if (version >= 2 && !r.count(runs, 16384)) return false;
        for (unsigned j = 0; j < runs; ++j) {
            HistoryRun run;
            if (version >= 5) {
                std::string op;
                if (!r.string(op, 5)) return false;
                if (op == "rt") {
                    bool omit;
                    if (!r.flag(omit) || !r.historyFont(run.font) ||
                        !page.append({}, {}, run.font, false, omit ? HistoryBreak::ifOccupied : HistoryBreak::always) ||
                        page.bytes > staged.remaining()) return false;
                    continue;
                }
                if (op != "print") return false;
            }
            if (!r.string(run.text, staged.remaining()) || run.text.empty()) return false;
            if (version >= 2 && (!r.string(run.ruby, staged.remaining()) || !r.historyFont(run.font))) return false;
            if (!page.append(run.text, run.ruby, run.font) || page.bytes > staged.remaining())
                return false;
        }
        if (!staged.restore(std::move(page))) return false;
    }
    history = std::move(staged);
    return true;
}
} // namespace

bool MessageState::encode(std::string& output) const {
    Writer w;
    // Preserve v1 bytes for plain pages. V2 adds bounded visual runs and
    // the separate stack needed to resume inside an excluded font scope.
    // V3 stores the font capture switch and the owned annotation of each
    // page. Keep unannotated v1/v2 sections byte-identical.
    // V4 appends message-local glyph and playback definitions only when used.
    // V5 distinguishes rt from literal newlines in print data. Older
    // sections have already resolved their breaks and are read as text.
    bool commands = false, rich = false;
    // V7 adds the two voice boundaries to V6. Older pages keep their format.
    bool voices = false;
    bool extended = !history.turns.empty() || !includeFont || !cues.empty();
    for (const auto& page : history) {
        for (const auto& item : page.runs) {
            if (const auto* run = std::get_if<HistoryRun>(&item)) {
                if (run->lineBreak != HistoryBreak::none) commands = true;
                if (!run->ruby.empty() || !run->font.empty()) rich = true;
            } else voices = true;
        }
        if (commands || !page.annotation.empty()) extended = true;
        if (page.runs.size() != 1) rich = true;
    }
    const bool grouped = voices || !history.turns.empty();
    extended |= voices;
    for (const auto& [id, stack] : styles)
        for (const auto& style : stack)
            if (!style.history.empty()) rich = true;
    rich |= extended;
    const unsigned version = voices ? voiceHistory : grouped ? groupedHistory :
                             commands ? 5 : !cues.empty() ? 4 : extended ? 3 : rich ? 2 : 1;
    const bool hasExtents = !grouped && !history.empty();
    if (!w.word(hasExtents ? version | pageExtents : version) || !w.word(recording) ||
        (extended && !w.word(includeFont)) || historyLayer.empty() || !w.string(historyLayer, 512) ||
        !(grouped ? writeHistoryObject(w, history) : writeBacklog(w, history, version))) return false;
    // Existing slots store the current target last, after all return targets.
    if (!w.fields(defaults) || !w.count(savedTargets.size() + 1, maxDepth)) return false;
    for (const auto& id : savedTargets) if (!w.string(id, 512)) return false;
    if (!w.string(currentTarget, 512)) return false;
    if (!w.count(styles.size(), maxLayers)) return false;
    for (const auto& [id, stack] : styles) {
        if (!w.string(id, 512) || !w.count(stack.size(), maxDepth)) return false;
        for (const auto& style : stack)
            if (!w.fields(style.live) || (rich && !w.fields(style.history))) return false;
    }
    if (!w.count(effects.size(), maxLayers)) return false;
    for (const auto& [id, tracks] : effects) {
        if (!w.string(id, 512) || !w.count(tracks.size(), 4)) return false;
        for (const auto& [kind, track] : tracks) {
            if (!validEffectKind(kind) || !w.string(kind) || !writeTrack(w, track, kind)) return false;
        }
    }
    if (version >= 4) {
        if (!w.count(cues.size(), maxLayers)) return false;
        for (const auto& [owner, cue] : cues) {
            const auto& normal = cue.marker;
            const auto& page = cue.pageMarker;
            if (!w.string(owner, 512) || !w.word(cue.homing) || !w.word(normal.enabled) || !w.word(page.enabled) ||
                !w.string(normal.layer, 512) || !w.string(page.layer, 512) ||
                !w.word(normal.left) || !w.word(normal.top) || !w.word(page.left) || !w.word(page.top) ||
                !w.word(cue.automatic.enabled) || !w.string(cue.automatic.layer, 512)) return false;
        }
    }
    if (hasExtents) {
        for (const auto& page : history)
            if (!w.endpoint(page.bounds.right) || !w.endpoint(page.bounds.bottom)) return false;
    }
    output.swap(w.bytes);
    return true;
}

bool MessageState::decode(std::string_view data) {
    if (data.size() > maxSection) return false;
    Reader r(data);
    MessageState next;
    std::uint32_t version, enabled, n;
    std::uint32_t include = 1;
    if (!r.word(version)) return false;
    const bool hasExtents = (version & pageExtents) != 0;
    version &= ~pageExtents;
    const bool grouped = version >= groupedHistory;
    if (version < 1 || version > voiceHistory || (grouped && hasExtents) ||
        !r.word(enabled) || enabled > 1 ||
        (version >= 3 && (!r.word(include) || include > 1)) ||
        !r.string(next.historyLayer, 512) || next.historyLayer.empty() ||
        !(grouped ? readHistoryObject(r, next.history, version) : readBacklog(r, next.history, version))) return false;
    next.recording = enabled != 0;
    next.includeFont = include != 0;
    if (!r.fields(next.defaults) || !r.count(n, maxDepth) || !n) return false;
    for (unsigned i = 1; i < n; ++i) {
        std::string id;
        if (!r.string(id, 512)) return false;
        next.savedTargets.push_back(std::move(id));
    }
    if (!r.string(next.currentTarget, 512)) return false;
    if (!r.count(n, maxLayers)) return false;
    for (unsigned i = 0; i < n; ++i) {
        std::string id;
        std::uint32_t depth;
        if (!r.string(id, 512) || !r.count(depth, maxDepth)) return false;
        auto [it, inserted] = next.styles.try_emplace(std::move(id), depth);
        if (!inserted) return false;
        for (auto& style : it->second)
            if (!r.fields(style.live) || (version >= 2 && !r.historyFont(style.history))) return false;
    }
    if (!r.count(n, maxLayers)) return false;
    for (unsigned i = 0; i < n; ++i) {
        std::string id;
        std::uint32_t kinds;
        if (!r.string(id, 512) || !r.count(kinds, 4)) return false;
        auto [it, inserted] = next.effects.try_emplace(std::move(id));
        if (!inserted) return false;
        for (unsigned j = 0; j < kinds; ++j) {
            std::string kind;
            if (!r.string(kind, 4) || !validEffectKind(kind)) return false;
            auto [slot, unique] = it->second.try_emplace(std::move(kind));
            if (!unique || !readTrack(r, slot->second, slot->first)) return false;
        }
    }
    if (version >= 4) {
        if (!r.count(n, maxLayers)) return false;
        for (unsigned i = 0; i < n; ++i) {
            std::string owner;
            if (!r.string(owner, 512)) return false;
            auto [it, inserted] = next.cues.try_emplace(std::move(owner));
            if (!inserted) return false;
            auto& cue = it->second;
            auto& normal = cue.marker;
            auto& page = cue.pageMarker;
            if (!r.flag(cue.homing) || !r.flag(normal.enabled) || !r.flag(page.enabled) ||
                !r.string(normal.layer, 512) || !r.string(page.layer, 512) ||
                !r.signedWord(normal.left) || !r.signedWord(normal.top) ||
                !r.signedWord(page.left) || !r.signedWord(page.top) ||
                !r.flag(cue.automatic.enabled) || !r.string(cue.automatic.layer, 512)) return false;
            for (const auto* marker : {&normal, &page})
                if (marker->enabled && (marker->layer.empty() || marker->layer == it->first)) return false;
        }
    }
    if (hasExtents) {
        if (next.history.empty()) return false;
        for (std::size_t i = 0; i < next.history.size(); ++i) {
            PageBounds bounds;
            if (!r.endpoint(bounds.right) || !r.endpoint(bounds.bottom)) return false;
            next.history.restoreBounds(i, bounds);
        }
    }
    if (!r.rest.empty()) return false;
    *this = std::move(next);
    return true;
}
} // namespace artemis::scene
