#include "scene_internal.hpp"

#include <algorithm>
#include <cstdlib>

namespace artemis::scene {

void Layer::beginLink(std::string key, const Command& command) {
    // A second opener ends the previous scope. Entries already printed keep
    // their original key across wrapping, ruby layout and later font changes.
    const auto type = command.get("type", "0");
    if (type != "0" && type != "1") return;
    openLink.clear();
    TextLink link;
    link.action = command.args;
    if (type == "1") {
        const auto color = [&](const char* name) {
            return static_cast<std::uint32_t>(std::strtoul(command.get(name).c_str(), nullptr, 16));
        };
        link.hoverInk = TextLink::Ink{color("color"), color("shadowcolor"), color("outlinecolor")};
    }
    openLink = std::move(key);
    links.emplace(openLink, std::move(link));
}

bool Layer::beginVoiceLink(std::string key, VoiceCue cue) {
    // The callback owns its arguments independently of the saved page.
    TextLink link;
    link.action = std::move(cue);
    if (!links.emplace(key, std::move(link)).second) return false;
    openLink = std::move(key);
    return true;
}

void Layer::discardVoiceLinks() {
    for (auto it = links.begin(); it != links.end();) {
        if (!std::holds_alternative<VoiceCue>(it->second.action)) {
            ++it;
            continue;
        }
        if (hoveredLink == it->first) hoveredLink.clear();
        if (openLink == it->first) openLink.clear();
        it = links.erase(it);
    }
}

std::optional<float> TextLink::Pulse::sample(double nowMs) {
    constexpr double legMs = 500;
    const double end = startMs + legMs;
    if (nowMs >= end) {
        if (returning && stopping) return std::nullopt;
        // Carry a partial overshoot into the next leg. If a whole leg
        // was missed, restart at this tick rather than skipping cycles.
        startMs = nowMs - end < legMs ? end : nowMs;
        returning = !returning;
    }
    const double value = (.5 / legMs) * std::max(0., nowMs - startMs);
    return static_cast<float>(returning ? .5 - value : value);
}

void TextLink::updateHover(bool wasInside, bool inside, double nowMs) {
    if (hoverInk || !enabled) return;
    if (inside && !wasInside) pulse = Pulse{nowMs};
    if (!pulse) return;
    // Leaving on the upstroke still owes one return leg. Re-entering
    // replaces that pending return, even if it has not reached zero.
    if (!inside) pulse->stopping = true;
    auto opacity = pulse->sample(nowMs);
    if (!opacity) pulse.reset();
    highlight = opacity.value_or(0.f);
}

void TextLink::setEnabled(bool value) {
    enabled = value;
    if (!enabled) {
        pulse.reset();
        highlight = 0;
    }
}

void Layer::enableLinks(bool enabled) {
    // This is a broadcast to the current page, not a default for new links.
    for (auto& [key, link] : links) link.setEnabled(enabled);
    if (!enabled) hoveredLink.clear();
}

namespace {
// Convert canvas coordinates back to the same line coordinates as text preparation.
// Editing the hit layer can retire the source map. Own the key across that edit.
std::optional<std::string> linkAt(SceneState& state, const Layer& l, float x, float y) {
    if (l.links.empty() || !l.displayable() || l.kind != LayerKind::text ||
        l.layout.empty() || l.originH <= 0) return std::nullopt;
    const auto parent = resolveInheritedLayer(state, l);
    if (!parent.visible || parent.alpha <= 0) return std::nullopt;
    const float w = l.w > 0 ? l.w : l.originW;
    auto transform = parent.transform;
    transform.append(l);
    if (!transform.unproject(x, y)) return std::nullopt;
    // Ruby can sit above the line, and a moving glyph can cross rows.
    // Equalization and ruby spacing are not clickable character surfaces.
    for (const auto& line : l.layout) {
        auto pen = line.cursor(l.alignment, w);
        for (const auto& part : line.entries) {
            const auto block = pen.place(part);
            if (part.link.empty()) continue;
            const auto it = l.links.find(part.link);
            if (it != l.links.end() && it->second.enabled && hitLinkBlock(l, part, block, state.textTimeMs(), x, y))
                return it->first;
        }
    }
    return std::nullopt;
}
} // namespace

Reply dispatchTextLinks(SceneState& state, const Frame& frame) {
    // Sample even on a stationary pointer: the text or an ancestor can move.
    const auto& pointer = state.linkPointer;
    bool available = pointer && !pointer->cancelled && !inputBlocked(state, pointer->x, pointer->y);
    for (auto i = state.layers.size(); i-- > 0;) {
        const auto& before = state.layers[i];
        if (before.links.empty()) continue;
        const auto key = available ? linkAt(state, before, pointer->x, pointer->y) : std::nullopt;
        if (!key && before.hoveredLink.empty() && std::none_of(before.links.begin(), before.links.end(),
                [](const auto& item) { return item.second.pulse.has_value(); })) continue;
        auto& layer = state.layers.edit(i);
        for (auto& [id, link] : layer.links)
            link.updateHover(id == layer.hoveredLink, key && *key == id, state.timeMs);
        if (key) {
            layer.hoveredLink = *key;
            available = false;
        } else layer.hoveredLink.clear();
    }
    if (pointer && pointer->cancelled) return Reply::ok();
    for (const auto& event : frame.events) {
        if (event.name != "mouseup" && !(event.name == "touchend" && event.touchChanged)) continue;
        const Command input{event.name, event.args};
        if (input.number("button") != 0) continue;
        const float x = input.number("x", -1), y = input.number("y", -1);
        if (inputBlocked(state, x, y)) continue;
        for (auto i = state.layers.size(); i-- > 0;) {
            const auto key = linkAt(state, state.layers[i], x, y);
            if (!key) continue;
            auto& layer = state.layers.edit(i);
            const auto& binding = layer.links.at(*key).action;
            if (const auto* cue = std::get_if<VoiceCue>(&binding)) {
                // Keep the callback payload alive independently of the link
                // map while the layer-wide disable and media call run.
                const VoiceCue replay = *cue;
                layer.enableLinks(false);
                auto result = state.host->replayVoice(replay.args, replay.line);
                // WAT 3057 restores the owning layer after a normal callback
                // return. Keep this cleanup on the C++ return path as well;
                // the host call is synchronous and media-only.
                layer.enableLinks(true);
                if (result.status != Status::ok) return result;
                break;
            }
            Fields action = std::get<Fields>(binding);
            // Disable siblings before queuing the callback, including when a
            // second release is already waiting in this frame's input batch.
            layer.enableLinks(false);
            action["type"] = "click";
            action["id"] = layer.id;
            action["x"] = input.get("x");
            action["y"] = input.get("y");
            issueEvent(state, "lyevent", action);
            trace("text", "link", layer.id, frame.number);
            break;
        }
    }
    return Reply::ok();
}
} // namespace artemis::scene
