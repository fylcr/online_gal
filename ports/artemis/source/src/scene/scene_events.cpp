// Pointer / keyboard / visibility event routing for scene layers.
#include "interaction.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>
#include <utility>
#include <vector>

namespace artemis::scene {

struct AvoidRect {
    float x = 0, y = 0, w = 0, h = 0;
    std::string owner;
};

struct SliderState {
    double minValue = 0.0, maxValue = 100.0, value = 0.0;
    bool vertical = false;
    bool integerSteps = false;
    bool imageWidget = false;
    bool captured = false;
    float previousAxis = 0;
    std::int32_t span = 0;
    std::string track, variable;
    float trackX = 0, trackY = 0, travel = 0;
    float knobW = 0, knobH = 0;
    std::string function;
    Fields args;
};

struct InteractionState {
    std::unordered_map<std::string, SliderState> sliders;
    std::vector<AvoidRect> avoidRects;
    std::unordered_set<std::string> avoidLayers;
    Fields rightClick;
};

namespace {
InteractionState& stateOf(SceneState& state) {
    if (!state.interaction) state.interaction = std::make_shared<InteractionState>();
    return *state.interaction;
}

bool belongsId(const std::string& key, const std::string& group) {
    return key == group || (key.size() > group.size() && key[group.size()] == '.' &&
                            key.compare(0, group.size(), group) == 0);
}

std::string formatNumber(double value) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f", value);
    std::string text(buf);
    while (text.size() > 1 && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    if (text == "-0") text = "0";
    return text;
}

bool blockedByAvoid(const SceneState& state, float x, float y) {
    const auto* st = state.interaction.get();
    if (!st) return false;
    for (const AvoidRect& r : st->avoidRects)
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return true;
    if (st->avoidLayers.empty()) return false;
    for (std::size_t i = 0; i < state.layers.size(); ++i) {
        const auto& layer = state.layers[i];
        if (!st->avoidLayers.count(layer.id) || !layer.visible) continue;
        const auto parent = resolveInheritedLayer(state, layer);
        if (!parent.visible) continue;
        if (pointInLayer(layer, parent.transform, x, y)) return true;
    }
    return false;
}

// An explicit track owns the slider coordinate system. Resolve it again on
// every frame: both the track and knob may have animated ancestors.
bool sliderBasis(const SceneState& state, const SliderState& s, LayerTransform& basis) {
    if (s.track.empty()) return true;
    const Layer* track = findLayerConst(state, s.track);
    if (!track || !track->displayable()) return false;
    auto parent = resolveInheritedLayer(state, *track);
    if (!parent.visible) return false;
    basis = parent.transform;
    basis.append(*track);
    return true;
}

bool placeKnob(Layer& knob, const LayerTransform& parent, const LayerTransform& basis,
               const SliderState& s, float fraction) {
    float x = knob.x, y = knob.y;
    parent.project(x, y);
    if (!basis.unproject(x, y)) return false;
    if (s.vertical) y = s.trackY + fraction * s.travel;
    else x = s.trackX + fraction * s.travel;
    basis.project(x, y);
    if (!parent.unproject(x, y)) return false;
    knob.x = x;
    knob.y = y;
    return true;
}

void emitSlider(SceneState& state, std::vector<Event>& actions, const std::string& id,
                SliderState& s, float x, float y) {
    LayerTransform basis;
    auto* knob = findLayer(state, id);
    if (!knob || !knob->visible || !sliderBasis(state, s, basis)) return;
    auto parent = resolveInheritedLayer(state, *knob);
    float u = x, v = y;
    if (!parent.visible || !basis.unproject(u, v) || !(s.travel > 0)) return;
    const float center = (s.vertical ? s.knobH : s.knobW) * 0.5f;
    const float dist = std::clamp((s.vertical ? v - s.trackY : u - s.trackX) - center, 0.f, s.travel);
    const float t = dist / s.travel;
    const float oldX = knob->x, oldY = knob->y;
    if (!placeKnob(*knob, parent.transform, basis, s, t)) return;
    if (oldX == knob->x && oldY == knob->y) return;
    const double range = s.maxValue - s.minValue;
    s.value = s.minValue + (s.integerSteps ? std::trunc(dist * static_cast<float>(range) / s.travel) : t * range);
    Fields out = s.args;
    out["id"] = id;
    out["type"] = "slider";
    out["value"] = formatNumber(s.value);
    out.try_emplace("x", std::to_string(static_cast<int>(std::lround(x))));
    out.try_emplace("y", std::to_string(static_cast<int>(std::lround(y))));
    if (!s.function.empty()) {
        out["function"] = s.function;
        if (!out.count("handler")) out["handler"] = "calllua";
    }
    actions.push_back({"lyevent", std::move(out)});
}

bool sliderContains(const SliderState& s, float x, float y) {
    if (s.vertical)
        return x >= s.trackX - std::max(1.0f, s.knobW) && x <= s.trackX + s.knobW + 1.0f &&
               y >= s.trackY && y <= s.trackY + s.travel + s.knobH;
    return x >= s.trackX && x <= s.trackX + s.travel + s.knobW &&
           y >= s.trackY - std::max(1.0f, s.knobH) && y <= s.trackY + s.knobH + 1.0f;
}

void moveLayerDrag(SceneState& state, Layer& layer, float x, float y) {
    const auto& drag = *layer.drag;
    const auto parent = resolveInheritedLayer(state, layer);
    float a = drag.startX, b = drag.startY;
    if (!parent.transform.unproject(a, b) || !parent.transform.unproject(x, y)) return;
    layer.x = drag.originX + (x - a);
    layer.y = drag.originY + (y - b);
    const auto& bounds = layer.dragArea;
    if (bounds.bounded()) {
        layer.x = std::min(bounds.right, std::max(bounds.left, layer.x));
        layer.y = std::min(bounds.bottom, std::max(bounds.top, layer.y));
    }
}

// Measure the images in their common parent's coordinates. Compare the
// unclamped leading edge: two samples beyond the same stop can both notify.
void sampleImageSlider(const SceneState& state, Layer& knob, SliderState& s,
                       const PointerFrame& pointer, std::vector<Event>& actions) {
    const auto* track = findLayerConst(state, s.track);
    if (!track || !track->displayable()) return;
    const auto parent = resolveInheritedLayer(state, *track);
    float u = pointer.x + .5f, v = pointer.y + .5f;
    if (!parent.visible || !parent.transform.unproject(u, v)) return;
    // A destination resize must not change the thumb's pickup point or stop.
    const float extent = s.vertical ? knob.sourceHeight() : knob.sourceWidth();
    float& axis = s.vertical ? v : u;
    axis -= extent * .5f;
    if (!s.captured) {
        s.captured = u >= track->x && v >= track->y &&
                     u <= track->right() && v <= track->bottom();
        return;
    }
    if (s.previousAxis == axis) return;
    s.previousAxis = axis;
    const float start = s.vertical ? track->y : track->x;
    const float end = s.vertical ? track->bottom() : track->right();
    const float position = axis < start ? start : axis < start + s.travel ? axis : end - extent + 1.f;
    // The scene graph represents the controller as a child of the track.
    const float distance = position - start;
    (s.vertical ? knob.y : knob.x) = distance;
    // Only initialization subtracts var_min. The bound setter receives
    // the truncated offset itself, even for a negative range.
    const float step = distance * static_cast<float>(s.span) / s.travel;
    const auto value = std::abs(step) < 0x1p31f ? static_cast<std::int32_t>(step) : INT32_MIN;
    actions.push_back({"slider-variable", {{"name", s.variable}, {"value", std::to_string(value)}}});
}

bool sampleSliders(SceneState& state, const PointerFrame& pointer, bool blocked,
                   std::vector<Event>& actions) {
    if (!state.interaction || state.interaction->sliders.empty()) return false;
    auto& sliders = state.interaction->sliders;
    if (pointer.cancelled || !pointer.held) {
        for (auto& entry : sliders) entry.second.captured = false;
        return false;
    }
    bool captured = false;
    for (auto i = state.layers.size(); i-- > 0;) {
        const auto& knob = state.layers[i];
        auto found = sliders.find(knob.id);
        if (found == sliders.end() || !knob.displayable()) continue;
        auto& s = found->second;
        if (!s.captured && (!pointer.pressed || blocked)) continue;
        if (s.imageWidget) {
            sampleImageSlider(state, state.layers.edit(i), s, pointer, actions);
        } else if (s.captured) {
            emitSlider(state, actions, knob.id, s, pointer.x, pointer.y);
        } else {
            // Layer-bound controls can also use an explicit track rectangle.
            const auto parent = resolveInheritedLayer(state, knob);
            LayerTransform basis;
            float u = pointer.x, v = pointer.y;
            if (parent.visible && sliderBasis(state, s, basis) && basis.unproject(u, v))
                s.captured = pointInLayer(knob, parent.transform, pointer.x, pointer.y) || sliderContains(s, u, v);
        }
        captured |= s.captured;
    }
    return captured;
}

} // namespace

static std::string argOf(const Fields& args, const char* key) {
    auto it = args.find(key);
    return it == args.end() ? std::string{} : it->second;
}

static std::string normalizeEventType(const std::string& value) {
    const std::string t = lowerAscii(trimAscii(value));
    if (t == "over" || t == "enter" || t == "mouseover") return "rollover";
    if (t == "out" || t == "leave" || t == "mouseout") return "rollout";
    if (t == "drag" || t == "dragin" || t == "dragout" || t == "click" ||
        t == "rollover" || t == "rollout" || t == "wheel" || t == "key") return t;
    return t.empty() ? std::string("click") : t;
}

static std::string handlerType(const ClickHandler& handler) {
    if (!handler.type.empty()) return normalizeEventType(handler.type);
    if (handler.handler == "wheel") return "wheel";
    if (handler.handler == "key" || handler.handler == "keyboard") return "key";
    return handler.onEnter ? "rollover" : "click";
}

static bool sameType(const ClickHandler& handler, const char* type) {
    return handler.enabled && handlerType(handler) == type;
}

static bool layerHas(const Layer& layer, const char* type) {
    for (const ClickHandler& h : layer.handlers) {
        if (sameType(h, type)) return true;
    }
    return false;
}

static void emitHandler(std::vector<Event>& actions, Layer& layer, ClickHandler& handler,
                        const std::string& type, float x, float y) {
    Fields out = handler.args;
    out["id"] = layer.id;
    out["type"] = type;
    if (!handler.handler.empty()) out["handler"] = handler.handler;
    if (!handler.function.empty()) out["function"] = handler.function;
    if (!handler.argument.empty() && !out.count("argument")) out["argument"] = handler.argument;
    out.try_emplace("x", std::to_string(static_cast<int>(std::lround(x))));
    out.try_emplace("y", std::to_string(static_cast<int>(std::lround(y))));
    actions.push_back({handler.source, std::move(out)});
    if (handler.once) handler.enabled = false;
}

static void emitType(std::vector<Event>& actions, Layer& layer, const std::string& type, float x, float y) {
    for (ClickHandler& handler : layer.handlers) {
        if (sameType(handler, type.c_str())) emitHandler(actions, layer, handler, type, x, y);
    }
}

void startDrag(SceneState& state, Layer& layer, float x, float y, std::vector<Event>& actions) {
    const auto before = actions.size();
    emitType(actions, layer, "dragin", x, y);
    if (x == -1 && y == -1) {
        layer.drag.reset();
        return;
    }
    layer.drag = DragOrigin{x, y, layer.x, layer.y};
    // Sample the layer origin only after dragin has run. A subsequent
    // capture supersedes this one even if the layer has the same id.
    if (actions.size() != before)
        actions.back().dragStart = layer.drag->pending = ++state.dragSerial;
}

static bool hit(const SceneState& state, const Layer& layer, float x, float y) {
    const auto parent = resolveInheritedLayer(state, layer);
    return parent.visible && pointInLayer(layer, parent.transform, x, y);
}

// Resolve the frame against live layers, then deliver owned actions. In
// particular a stationary hold is not a sequence of synthetic mouse moves:
// slider tracking and layer delivery share the same logical sample.
std::vector<Event> sampleLayers(SceneState& state, const PointerFrame& pointer) {
    std::vector<Event> actions;
    const auto [x, y, pressed, held, confirm, cancelled] = pointer;
    const bool avoided = cancelled || blockedByAvoid(state, x, y);
    const bool blocked = sampleSliders(state, pointer, avoided, actions) || avoided;
    bool claimed = false;
    for (auto i = state.layers.size(); i-- > 0;) {
        const auto& before = state.layers[i];
        if (cancelled) {
            if (!before.pointerInside && !before.drag) continue;
            auto& layer = state.layers.edit(i);
            layer.pointerInside = false;
            layer.drag.reset();
            continue;
        }
        if (!before.draggable && before.handlers.empty()) continue;
        const bool active = before.draggable || layerHas(before, "click") ||
            layerHas(before, "rollover") || layerHas(before, "rollout");
        if (!active) continue;
        const bool inside = !blocked && !claimed && hit(state, before, x, y);
        if (inside) claimed = true;
        if (inside == before.pointerInside && !before.drag &&
            !(inside && (before.draggable ? pressed : confirm))) continue;
        auto& layer = state.layers.edit(i);
        if (inside && !layer.draggable && confirm)
            emitType(actions, layer, "click", x, y);
        if (inside != layer.pointerInside) {
            const char* change = inside ? "rollover" : "rollout";
            emitType(actions, layer, change, x, y);
            actions.push_back({change, {{"id", layer.id}, {"x", formatNumber(x)}, {"y", formatNumber(y)}}});
            layer.pointerInside = inside;
        }
        if (!layer.draggable) continue;
        if (!layer.drag) {
            if (inside && pressed) startDrag(state, layer, x, y, actions);
            continue;
        }
        if (layer.drag->pending) continue;
        // Apply the final sample even when the button was released without
        // an intervening move, then end capture regardless of handler flags.
        moveLayerDrag(state, layer, x, y);
        emitType(actions, layer, held ? "drag" : "dragout", x, y);
        if (!held) layer.drag.reset();
    }
    return actions;
}

bool inputBlocked(const SceneState& state, float x, float y) {
    return blockedByAvoid(state, x, y);
}

std::vector<Event> routePointer(SceneState& state, const Event& input) {
    std::vector<Event> actions;
    // Right-click retains raw release coordinates. Primary input is
    // sampled once per frame, before the global press callbacks.
    if (input.name == "mouseup" && argOf(input.args, "button") == "2" && state.interaction &&
        !state.interaction->rightClick.empty()) {
        double x = 0, y = 0;
        parseDouble(argOf(input.args, "x"), x);
        parseDouble(argOf(input.args, "y"), y);
        if (!blockedByAvoid(state, x, y)) {
            auto action = state.interaction->rightClick;
            action["x"] = argOf(input.args, "x");
            action["y"] = argOf(input.args, "y");
            actions.push_back({"rclick", std::move(action)});
        }
    }
    return actions;
}

void dispatchInputEvents(SceneState& state, const Frame& frame) {
    for (const Event& ev : frame.events) {
        const std::string n = lowerAscii(ev.name);
        if (n == "wheel") {
            double x = 0, y = 0;
            parseDouble(argOf(ev.args, "x"), x);
            parseDouble(argOf(ev.args, "y"), y);
            for (std::size_t i = 0; i < state.layers.size(); ++i) {
                if (!state.layers[i].visible || !layerHas(state.layers[i], "wheel")) continue;
                auto& layer = state.layers.edit(i);
                for (ClickHandler& h : layer.handlers) {
                    if (sameType(h, "wheel") &&
                        (x == 0 && y == 0 ? true : hit(state, layer, static_cast<float>(x), static_cast<float>(y)))) {
                        Fields out = h.args;
                        for (const auto& kv : ev.args) if (kv.first == "delta") out["delta"] = kv.second;
                        out["id"] = layer.id;
                        out["type"] = "wheel";
                        out["x"] = std::to_string(static_cast<int>(std::lround(x)));
                        out["y"] = std::to_string(static_cast<int>(std::lround(y)));
                        if (!h.function.empty()) out["function"] = h.function;
                        issueEvent(state, "lyevent", out);
                        if (h.once) h.enabled = false;
                    }
                }
            }
        } else if (n == "keydown" || n == "keyup") {
            for (std::size_t i = 0; i < state.layers.size(); ++i) {
                if (!state.layers[i].visible || !layerHas(state.layers[i], "key")) continue;
                auto& layer = state.layers.edit(i);
                for (ClickHandler& h : layer.handlers) {
                    if (!sameType(h, "key")) continue;
                    Fields out = h.args;
                    out["id"] = layer.id;
                    out["type"] = "key";
                    out["phase"] = n;
                    for (const auto& kv : ev.args) if (!out.count(kv.first)) out[kv.first] = kv.second;
                    if (!h.function.empty()) out["function"] = h.function;
                    issueEvent(state, "lyevent", out);
                    if (h.once) h.enabled = false;
                }
            }
        } else if (n == "visibilitychange") {
            if (argOf(ev.args, "visible") == "hidden" || argOf(ev.args, "visible") == "0") {
                trace("scene", "visibility_hidden", {}, 0);
            }
        }
    }
}

Reply Interaction::command(SceneState& state, const Command& cmd) {
    const auto op = lowerAscii(cmd.name);
    if (op != "slider" && op != "uidel" && op != "rclick" &&
        op != "avoid") return {};

    InteractionState& st = stateOf(state);

    if (op == "rclick") {
        if (cmd.flag("allow", true) && cmd.get("mode") != "delete" && cmd.get("mode") != "0")
            st.rightClick = cmd.args;
        else st.rightClick.clear();
        return Reply::ok();
    }

    if (op == "slider") {
        const auto id = cmd.get("id", cmd.get("layer"));
        if (id.empty()) return Reply::error("slider: missing id");
        if (id.size() > 512) return Reply::error("layer id too long");
        const auto mode = lowerAscii(cmd.get("mode"));
        const bool allow = cmd.flag("allow", true);
        if (mode == "delete" || !allow) {
            st.sliders.erase(id);
            const auto child = st.sliders.find(id + ".controller");
            if (child != st.sliders.end() && child->second.imageWidget) st.sliders.erase(child);
            return Reply::ok();
        }
        Layer* knob = findLayer(state, id);
        if (!knob) return Reply::error("no such layer: " + id);
        SliderState s;
        s.imageWidget = cmd.args.count("controller_path");
        if (s.imageWidget) {
            s.track = cmd.get("track");
            s.variable = cmd.get("var_name");
            s.vertical = cmd.flag("vertical");
            const auto* track = findLayerConst(state, s.track);
            if (!track) return Reply::error("slider: missing background");
            s.track = track->id;
            s.travel = s.vertical ? track->sourceHeight() - knob->sourceHeight()
                                  : track->sourceWidth() - knob->sourceWidth();
            const auto minimum = decimalWord(cmd.get("var_min"));
            s.span = static_cast<std::int32_t>(decimalWord(cmd.get("var_max")) - minimum);
            if (!s.span || s.travel <= 0.f) return Reply::error("slider: invalid range");
            const auto now = static_cast<std::int32_t>(decimalWord(cmd.get("var_now")) - minimum);
            const float start = s.vertical ? track->y : track->x;
            const float position = start + s.travel * static_cast<float>(now) / static_cast<float>(s.span);
            (s.vertical ? knob->y : knob->x) = position - start;
            st.sliders[id] = std::move(s);
            return Reply::ok();
        }
        s.integerSteps = cmd.args.count("var_min") || cmd.args.count("var_max") ||
                         cmd.args.count("var_now") || cmd.args.count("var_name");
        s.minValue = cmd.number("var_min", cmd.number("min", 0.0));
        s.maxValue = cmd.number("var_max", cmd.number("max", s.minValue + 100.0));
        if (!(s.maxValue > s.minValue)) s.maxValue = s.minValue + 100.0;
        s.args = cmd.args;
        s.function = cmd.get("onslide", cmd.get("function"));
        s.vertical = cmd.flag("vertical") || lowerAscii(cmd.get("axis")) == "y" ||
                     lowerAscii(cmd.get("direction")) == "vertical";
        const auto kp = resolveInheritedLayer(state, *knob);
        float kx = knob->x, ky = knob->y;
        kp.transform.project(kx, ky);
        float tx = kx, ty = ky, tw = 0, th = 0;
        bool haveRect = false;
        const auto trackId = cmd.get("track", cmd.get("bar", cmd.get("base")));
        if (!trackId.empty()) {
            if (Layer* track = findLayer(state, trackId)) {
                s.track = track->id;
                tx = ty = 0;
                tw = track->width();
                th = track->height();
                haveRect = true;
            }
        }
        if (!haveRect && (cmd.args.count("left") || cmd.args.count("top") || cmd.args.count("width") ||
                          cmd.args.count("height") || cmd.args.count("right") || cmd.args.count("bottom") ||
                          cmd.args.count("x") || cmd.args.count("y"))) {
            const double fw = state.host ? state.host->frame().width : 0.0;
            const double fh = state.host ? state.host->frame().height : 0.0;
            tx = static_cast<float>(cmd.number("left", cmd.number("x", kx)));
            ty = static_cast<float>(cmd.number("top", cmd.number("y", ky)));
            tw = static_cast<float>(cmd.number("width", cmd.number("right", fw) - tx));
            th = static_cast<float>(cmd.number("height", cmd.number("bottom", fh) - ty));
            haveRect = true;
        }
        if (!haveRect) {
            const double fw = state.host ? state.host->frame().width : 0.0;
            const double fh = state.host ? state.host->frame().height : 0.0;
            tx = kx;
            ty = ky;
            tw = std::max(0.0f, static_cast<float>(fw - tx));
            th = std::max(0.0f, static_cast<float>(fh - ty));
        }
        s.knobW = knob->width();
        s.knobH = knob->height();
        s.trackX = tx;
        s.trackY = ty;
        s.travel = s.vertical ? std::max(0.0f, th - s.knobH) : std::max(0.0f, tw - s.knobW);
        if (s.travel <= 0.0f) s.travel = s.vertical ? th : tw;
        s.value = std::clamp(cmd.number("var_now", cmd.number("value", s.minValue)), s.minValue, s.maxValue);
        const double t = (s.value - s.minValue) / (s.maxValue - s.minValue);
        LayerTransform basis;
        if (!sliderBasis(state, s, basis) || !placeKnob(*knob, kp.transform, basis, s, static_cast<float>(t)))
            return Reply::error("slider: unavailable coordinate system");
        st.sliders[id] = s;
        return Reply::ok();
    }

    if (op == "avoid") {
        const auto id = cmd.get("id", cmd.get("layer"));
        const auto mode = lowerAscii(cmd.get("mode"));
        const bool allow = cmd.flag("allow", true);
        if (mode == "delete" || !allow) {
            if (id.empty()) {
                st.avoidLayers.clear();
                st.avoidRects.clear();
            } else {
                st.avoidLayers.erase(id);
                st.avoidRects.erase(std::remove_if(st.avoidRects.begin(), st.avoidRects.end(),
                    [&](const AvoidRect& r) { return r.owner == id; }), st.avoidRects.end());
            }
            return Reply::ok();
        }
        const bool hasRect = cmd.args.count("left") || cmd.args.count("top") ||
                             cmd.args.count("width") || cmd.args.count("height") ||
                             cmd.args.count("x") || cmd.args.count("y");
        if (hasRect) {
            AvoidRect r;
            r.owner = id;
            r.x = static_cast<float>(cmd.number("left", cmd.number("x", 0.0)));
            r.y = static_cast<float>(cmd.number("top", cmd.number("y", 0.0)));
            r.w = static_cast<float>(cmd.number("width", cmd.number("w", 0.0)));
            r.h = static_cast<float>(cmd.number("height", cmd.number("h", 0.0)));
            if (r.w > 0 && r.h > 0) st.avoidRects.push_back(r);
        }
        if (!id.empty()) {
            if (id.size() > 512) return Reply::error("layer id too long");
            if (!findLayerConst(state, id)) return Reply::error("no such layer: " + id);
            st.avoidLayers.insert(id);
        } else if (!hasRect) {
            return Reply::error("avoid: missing id or rect");
        }
        return Reply::ok();
    }

    // uidel
    const auto id = cmd.get("id", cmd.get("layer"));
    if (id.empty()) {
        // With no target only interaction bindings are discarded; lyclear owns
        // wholesale layer removal.
        st.rightClick.clear();
        st.sliders.clear();
        for (std::size_t i = 0; i < state.layers.size(); ++i) {
            if (!state.layers[i].draggable && !state.layers[i].drag) continue;
            auto& layer = state.layers.edit(i);
            layer.draggable = false;
            layer.drag.reset();
        }
        st.avoidLayers.clear();
        st.avoidRects.clear();
        return Reply::ok();
    }
    if (id.size() > 512) return Reply::error("layer id too long");
    auto match = [&](const std::string& key) { return belongsId(key, id); };
    state.layers.removeTree(id, state.images);
    state.tweens.erase(std::remove_if(state.tweens.begin(), state.tweens.end(),
        [&](const Tween& t) { return match(t.layer); }), state.tweens.end());
    state.animations.erase(std::remove_if(state.animations.begin(), state.animations.end(),
        [&](const Animation& a) { return match(a.layer); }), state.animations.end());
    for (auto it = st.sliders.begin(); it != st.sliders.end();) {
        if (match(it->first)) it = st.sliders.erase(it);
        else ++it;
    }
    for (auto it = st.avoidLayers.begin(); it != st.avoidLayers.end();) {
        if (match(*it)) it = st.avoidLayers.erase(it);
        else ++it;
    }
    st.avoidRects.erase(std::remove_if(st.avoidRects.begin(), st.avoidRects.end(),
        [&](const AvoidRect& r) { return !r.owner.empty() && match(r.owner); }), st.avoidRects.end());
    return Reply::ok();
}

void Interaction::renameLayers(SceneState& state, const std::string& from, const std::string& to) {
    if (!state.interaction) return;
    auto& st = *state.interaction;
    const auto rename = [&](std::string& path) {
        if (belongsId(path, from)) path.replace(0, from.size(), to);
    };
    // Preserve an active capture and the track reference even when only
    // one of the two layers belongs to the renamed subtree.
    decltype(st.sliders) sliders;
    for (auto& [id, slider] : st.sliders) {
        auto knob = id;
        rename(knob);
        rename(slider.track);
        sliders.emplace(std::move(knob), std::move(slider));
    }
    st.sliders.swap(sliders);
    decltype(st.avoidLayers) avoided;
    for (auto id : st.avoidLayers) {
        rename(id);
        avoided.insert(std::move(id));
    }
    st.avoidLayers.swap(avoided);
    for (auto& rect : st.avoidRects) rename(rect.owner);
}

void Interaction::update(SceneState& state) {
    if (!state.interaction) return;
    InteractionState& st = *state.interaction;
    for (auto it = st.sliders.begin(); it != st.sliders.end();) {
        if (!findLayerConst(state, it->first)) it = st.sliders.erase(it);
        else ++it;
    }
    for (auto it = st.avoidLayers.begin(); it != st.avoidLayers.end();) {
        if (!findLayerConst(state, *it)) it = st.avoidLayers.erase(it);
        else ++it;
    }
}

} // namespace artemis::scene
