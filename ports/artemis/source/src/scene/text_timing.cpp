#include "scene_internal.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace artemis::scene {
namespace {
// The original walks forwards, choosing from the remaining suffix with
// rejection on the low bits. std::shuffle need not consume the same draws.
template<class T>
void permute(std::deque<T>& values, std::mt19937& random) {
    for (std::size_t i = 0; i + 1 < values.size(); ++i) {
        const auto remaining = values.size() - i;
        std::uint32_t mask = 1;
        while (mask < remaining - 1) mask = (mask << 1) | 1;
        std::uint32_t offset;
        do { offset = random() & mask; } while (offset >= remaining);
        std::swap(values[i], values[i + offset]);
    }
}

// Saved effects from older builds may hold fractional or wide doubles.
std::uint32_t interval(const GlyphEffect& effect) {
    return static_cast<std::uint32_t>(std::clamp(effect.intervalMs, 0., 4294967295.));
}

std::uint32_t rubyDelay(float position, std::uint32_t step) {
    const float ms = position * static_cast<float>(step);
    return ms >= 0 && ms < 0x1p32f ? static_cast<std::uint32_t>(ms) : 0;
}
} // namespace

// Bind once on script input or restore, never on each character sample.
// A copy of a live run must target the destination pose rather than retain a
// pointer into the original layer. Failed binding leaves the old pair intact.
bool GlyphEffect::bind(std::string key) {
    Setter next;
    if (key == "alpha") next = [](GlyphPose& p, double d) { p.alpha += d / 255; };
    else if (key == "left") next = [](GlyphPose& p, float d) { p.x += d; };
    else if (key == "top") next = [](GlyphPose& p, float d) { p.y += d; };
    else if (key == "xscale") next = [](GlyphPose& p, float d) { p.sx += d / 100; };
    else if (key == "yscale") next = [](GlyphPose& p, float d) { p.sy += d / 100; };
    else if (key == "rotate") next = [](GlyphPose& p, float d) { p.degrees = displayDegrees(p.degrees + d); };
    else return false;
    setter_.swap(next);
    property_.swap(key);
    return true;
}

void TextRun::prepare(const std::vector<TextLayoutLine>& lines, std::mt19937& random) {
    std::uint32_t prefix = 0;
    for (const auto& line : lines) for (const auto& part : line.entries) {
        const auto glyphCount = part.body.size(), rubyCount = part.annotation.size();
        if (!glyphCount) continue;
        // Block delays count the entire page's base glyphs. The dispatch
        // threshold instead addresses characters, including earlier ruby.
        ordered.blocks.push_back(prefix);
        prefix += glyphCount;
        const auto begin = part.firstCharacter;
        if (begin < first || begin >= end) continue;
        const auto offset = ordered.body.size();
        starts.push_back({begin - first, ordered.ruby.size()});
        ordered.body.resize(offset + glyphCount);
        if (!rubyCount) continue;
        // Repeated binary32 addition is observable before the unsigned
        // conversion to milliseconds, especially for non-integral ratios.
        float position = static_cast<float>(offset);
        const float stride = float(glyphCount) / float(rubyCount);
        for (std::size_t j = 0; j < rubyCount; ++j) {
            ordered.ruby.push_back(position);
            position += stride;
        }
    }
    std::iota(ordered.body.begin(), ordered.body.end(), 0u);
    // One set of permutations per dispatch, shared by all random properties.
    // The stream advances even when only the ordered variant is selected.
    shuffled = ordered;
    permute(shuffled.body, random);
    permute(shuffled.ruby, random);
    permute(shuffled.blocks, random);

    // Only consumed ordinals contribute to the deadline. An annotation
    // longer than the base can outlast every body character.
    for (const auto& effect : effects) {
        const auto step = interval(effect);
        std::uint32_t last = 0;
        const auto& ordinals = effect.entire ? ordered.blocks : ordered.body;
        if (effect.entire && step && starts.size() < ordinals.size()) {
            const auto& blocks = effect.randomDelayMs ? shuffled.blocks : ordered.blocks;
            for (std::size_t i = 0; i < starts.size(); ++i) last = std::max(last, blocks[i] * step);
        } else if (!ordinals.empty() && step) {
            if (ordinals.back() <= UINT32_MAX / step) last = ordinals.back() * step;
            else for (auto index : ordinals) last = std::max(last, index * step);
        }
        if (!effect.entire && step) for (float pos : ordered.ruby)
            last = std::max(last, rubyDelay(pos, step));
        durationMs = std::max(durationMs, last + effect.durationMs);
    }
}

double SceneState::textTimeMs() const {
    return std::floor(host->frame().monotonicMs);
}

void TextPage::startTextClocks(std::uint64_t frame, double now) {
    // Runs are appended in dispatch order. A print or flip during this
    // frame may sample the initial pose but cannot start its own clock.
    for (auto run = textRuns.rbegin(); run != textRuns.rend() && !run->startMs; ++run) {
        if (run->queuedFrame == frame) continue;
        run->startMs = now;
        textFinishMs = std::max(textFinishMs, now + run->durationMs);
    }
}

double TextRun::delay(const GlyphEffect& effect, std::size_t glyph, std::size_t rubyIndex, bool ruby) const {
    const auto step = interval(effect);
    if (!step) return 0;
    const auto& order = effect.randomDelayMs ? shuffled : ordered;
    auto index = glyph - first;
    if (effect.entire || !order.ruby.empty()) {
        auto after = std::upper_bound(starts.begin(), starts.end(), index,
            [](std::size_t pos, const TextPosition& item) { return pos < item.glyph; });
        if (after == starts.begin()) return 0;
        const auto block = static_cast<std::size_t>(after - starts.begin() - 1);
        if (effect.entire) return order.blocks[block] * step;
        if (ruby) {
            const auto annotation = starts[block].ruby + rubyIndex;
            const auto limit = after == starts.end() ? order.ruby.size() : after->ruby;
            return annotation < limit ? rubyDelay(order.ruby[annotation], step) : 0;
        }
        index -= starts[block].ruby;
    }
    if (index >= order.body.size()) return 0;
    return order.body[index] * step;
}
} // namespace artemis::scene
