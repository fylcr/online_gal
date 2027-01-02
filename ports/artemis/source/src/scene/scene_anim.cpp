// Tween interpolation, frame animation, easing and transition descriptors.
#include "scene_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>

namespace artemis::scene {

float easeValue(Ease ease, double t) {
    t = std::clamp(t, 0.0, 1.0);
    const double pi = 3.14159265358979323846;
    switch (ease) {
        case Ease::inQuad: return static_cast<float>(t * t);
        case Ease::outQuad: return static_cast<float>(1.0 - (1.0 - t) * (1.0 - t));
        case Ease::inOutQuad: return static_cast<float>(t < 0.5 ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2) / 2);
        case Ease::inCubic: return static_cast<float>(t * t * t);
        case Ease::outCubic: return static_cast<float>(1.0 - std::pow(1.0 - t, 3));
        case Ease::inOutCubic: return static_cast<float>(t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2);
        case Ease::inQuart: return t*t*t*t;
        case Ease::outQuart: return 1 - std::pow(1 - t, 4);
        case Ease::inOutQuart: return t < .5 ? 8*t*t*t*t : 1 - std::pow(2 - 2*t, 4)/2;
        case Ease::inQuint: return t*t*t*t*t;
        case Ease::outQuint: return 1 - std::pow(1 - t, 5);
        case Ease::inOutQuint: return t < .5 ? 16*t*t*t*t*t : 1 - std::pow(2 - 2*t, 5)/2;
        case Ease::inSine: return t == 1 ? 1 : 1 - std::cos(t*pi/2);
        case Ease::outSine: return std::sin(t*pi/2);
        case Ease::inOutSine: return (1 - std::cos(t*pi))/2;
        case Ease::inCirc: return 1 - std::sqrt(1 - t*t);
        case Ease::outCirc: return std::sqrt(t*(2 - t));
        case Ease::inOutCirc: return t < .5 ? (1 - std::sqrt(1 - 4*t*t))/2
                                            : (1 + std::sqrt(1 - 4*(1-t)*(1-t)))/2;
        case Ease::inOutExpo: return t == 0 || t == 1 ? t : t < .5 ? std::exp2(20*t - 11)
                                                                      : 1 - std::exp2(9 - 20*t);
        case Ease::inOutBack: {
            const double c = 1.70158 * 1.525, x = t < .5 ? 2*t : 2 - 2*t;
            const double y = x*x*((c + 1)*x - c)/2;
            return t < .5 ? y : 1 - y;
        }
        case Ease::inOutElastic: {
            if (t == 0 || t == 1) return t;
            const double x = 20*t - 10;
            const double y = std::exp2(-std::abs(x))*std::sin((x - 1.125)*2*pi/4.5)/2;
            return t < .5 ? -y : 1 + y;
        }
        case Ease::inBounce: return 1 - easeValue(Ease::bounce, 1-t);
        case Ease::inOutBounce: return t < .5 ? (1 - easeValue(Ease::bounce, 1-2*t))/2
                                              : (1 + easeValue(Ease::bounce, 2*t-1))/2;
        case Ease::inExpo: return static_cast<float>(t == 0 ? 0 : std::pow(2, 10 * t - 10));
        case Ease::outExpo: return static_cast<float>(t == 1 ? 1 : 1 - std::pow(2, -10 * t));
        case Ease::inBack: { const double c1 = 1.70158, c3 = c1 + 1; return static_cast<float>(c3 * t * t * t - c1 * t * t); }
        case Ease::outBack: { const double c1 = 1.70158, c3 = c1 + 1; return static_cast<float>(1 + c3 * std::pow(t - 1, 3) + c1 * std::pow(t - 1, 2)); }
        case Ease::inElastic: {
            if (t == 0 || t == 1) return static_cast<float>(t);
            const double c4 = (2 * pi) / 3;
            return static_cast<float>(-std::pow(2, 10 * t - 10) * std::sin((t * 10 - 10.75) * c4));
        }
        case Ease::outElastic: {
            if (t == 0 || t == 1) return static_cast<float>(t);
            const double c4 = (2 * pi) / 3;
            return static_cast<float>(std::pow(2, -10 * t) * std::sin((t * 10 - 0.75) * c4) + 1);
        }
        case Ease::bounce: {
            const double n1 = 7.5625, d1 = 2.75;
            double x = t;
            if (x < 1 / d1) return static_cast<float>(n1 * x * x);
            if (x < 2 / d1) { x -= 1.5 / d1; return static_cast<float>(n1 * x * x + 0.75); }
            if (x < 2.5 / d1) { x -= 2.25 / d1; return static_cast<float>(n1 * x * x + 0.9375); }
            x -= 2.625 / d1;
            return static_cast<float>(n1 * x * x + 0.984375);
        }
        case Ease::linear:
        default: return static_cast<float>(t);
    }
}

TweenBinding TweenBinding::resolve(const std::string& name) {
    const auto key = lowerAscii(name);
    if (key == "x" || key == "left") return {Track::x};
    if (key == "y" || key == "top") return {Track::y};
    if (key == "w" || key == "width") return {Track::width};
    if (key == "h" || key == "height") return {Track::height};
    if (key == "alpha" || key == "opacity") return {Track::alpha};
    if (key == "rotation" || key == "rotate" || key == "angle") return {Track::rotation};
    if (key == "xscale") return {Track::scaleX, true};
    if (key == "yscale") return {Track::scaleY, true};
    if (key == "scalex" || key == "scale_x") return {Track::scaleX};
    if (key == "scaley" || key == "scale_y") return {Track::scaleY};
    if (key == "scale") return {Track::scale};
    if (key == "anchorx") return {Track::anchorX};
    if (key == "anchory") return {Track::anchorY};
    if (key == "z" || key == "order") return {Track::order};
    if (key == "visible") return {Track::visible};
    return {};
}

double TweenBinding::read(const Layer& layer) const {
    switch (track) {
    case Track::x: return layer.x;
    case Track::y: return layer.y;
    case Track::width: return layer.width();
    case Track::height: return layer.height();
    case Track::alpha: return layer.alpha;
    case Track::rotation: return layer.rotationDegrees;
    case Track::scaleX: return percent ? layer.scaleX * 100.f : layer.scaleX;
    case Track::scaleY: return percent ? layer.scaleY * 100.f : layer.scaleY;
    case Track::scale: return layer.scaleX;
    case Track::anchorX: return layer.anchorX;
    case Track::anchorY: return layer.anchorY;
    case Track::order: return layer.z;
    case Track::visible: return layer.visible;
    case Track::invalid: return 0;
    }
    return 0;
}

void TweenBinding::write(Layer& layer, double value) const {
    const float v = static_cast<float>(value);
    switch (track) {
    case Track::x: layer.x = v; break;
    case Track::y: layer.y = v; break;
    case Track::width:
    case Track::height:
        if (value > 0) {
            const bool horizontal = track == Track::width;
            const float old = horizontal ? layer.width() : layer.height();
            const float other = horizontal ? layer.height() : layer.width();
            auto& extent = horizontal ? layer.w : layer.h;
            extent = static_cast<float>(value);
            (horizontal ? layer.fitTextWidth : layer.fitTextHeight) = false;
            if (old > 0 && other > 0 && other != old) {
                (horizontal ? layer.h : layer.w) = extent * (other / old);
                (horizontal ? layer.fitTextHeight : layer.fitTextWidth) = false;
            }
        }
        break;
    case Track::alpha: layer.alpha = static_cast<float>(std::clamp(value, 0.0, 255.0)); break;
    case Track::rotation: layer.rotationDegrees = displayDegrees(v); break;
    case Track::scaleX: layer.scaleX = percent ? v / 100.f : v; break;
    case Track::scaleY: layer.scaleY = percent ? v / 100.f : v; break;
    case Track::scale: layer.scaleX = layer.scaleY = v; break;
    case Track::anchorX: layer.anchorX = v; break;
    case Track::anchorY: layer.anchorY = v; break;
    case Track::order: layer.z = static_cast<int>(std::lround(value)); break;
    case Track::visible: layer.visible = value != 0.0; break;
    case Track::invalid: break;
    }
}

void applyTweens(SceneState& state, const Frame& frame, std::vector<std::string>& deletedLayers) {
    const double tickMs = std::floor(frame.monotonicMs);
    std::vector<Tween> kept;
    kept.reserve(state.tweens.size());
    for (Tween& tween : state.tweens) {
        if (!tween.active) continue;
        double ageMs = frame.nowMs - tween.startMs;
        if (auto& clock = tween.scriptClock) {
            // Script dispatch has already set the initial pose. The first
            // subsequent update starts the clock, including any delay.
            if (clock->queuedFrame == frame.number) {
                kept.push_back(std::move(tween));
                continue;
            }
            if (!clock->firstUpdateMs) clock->firstUpdateMs = tickMs;
            ageMs = tickMs - *clock->firstUpdateMs;
        }
        const double elapsed = ageMs - tween.delayMs;
        if (elapsed < 0.0) { kept.push_back(std::move(tween)); continue; }
        const double duration = tween.durationMs > 0.0 ? tween.durationMs : 1.0;
        const double span = duration + tween.loopDelayMs;
        const bool finished = tween.loop >= 0 && elapsed >= duration + tween.loop * span;
        const double cycle = finished ? static_cast<double>(tween.loop) : std::floor(elapsed / span);
        // Hold the previous endpoint through each inter-cycle delay. A long
        // suspended frame may cross several cycles or the last endpoint.
        double local = finished ? 1.0 : std::clamp((elapsed - cycle * span) / duration, 0.0, 1.0);
        if (tween.yoyo && std::fmod(cycle, 2.) == 1.) local = 1.0 - local;
        if (tween.yoyo && tween.loop == 0 && finished) local = 0.0;
        if (Layer* layer = findLayer(state, tween.layer)) {
            // A preceding segment may finish on this same tick. Read its
            // endpoint in the new segment's units, not the declaration's.
            if (tween.sampleOnStart) {
                tween.from = tween.binding.read(*layer);
                if (!tween.args.count("to")) tween.to = tween.from;
                tween.sampleOnStart = false;
            }
            // The quadratic pan rounds only the final position to float.
            const double delta = tween.to - tween.from;
            const double value = tween.ease == Ease::outQuad
                ? tween.from - local * delta * (local - 2.0)
                : tween.from + delta * easeValue(tween.ease, local);
            tween.binding.write(*layer, value);
            if (tween.scriptClock) {
                if (auto source = tween.scriptClock->departingTarget.lock())
                    tween.binding.write(*source, value);
            }
        }
        if (!finished) kept.push_back(std::move(tween));
        else {
            if (tween.eraseLayer) deletedLayers.push_back(tween.layer);
            if (tween.notifyOnFinish) {
                Fields out = tween.args;
                out["id"] = tween.layer;
                out["layer"] = tween.layer;
                out["property"] = tween.property;
                if (!tween.callback.empty()) out["function"] = tween.callback;
                issueEvent(state, tween.callback.empty() ? "tweenend" : "calllua", out);
            }
        }
    }
    state.tweens.swap(kept);
}

void killTweens(SceneState& state, const std::string& layer, std::optional<TweenBinding::Track> track) {
    state.tweens.erase(std::remove_if(state.tweens.begin(), state.tweens.end(), [&](const Tween& t) {
        return (layer.empty() || t.layer == layer) && (!track || t.binding.track == *track);
    }), state.tweens.end());
}

static void advanceSequence(SceneState& state, Animation& anim, const Layer& layer) {
    const auto now = static_cast<std::uint32_t>(std::fmod(state.host->frame().monotonicMs, 0x1p32));
    const auto stopped = anim.stoppedAt;
    const auto* key = anim.advance(now);
    if (anim.stoppedAt && anim.stoppedAt != stopped)
        issueEvent(state, "animend", {{"layer", anim.layer}});
    if (key && layer.displayFrame != key->frame) {
        // Leave a stationary frame on the published page shared.
        state.layers.findForEdit(anim.layer)->displayFrame = key->frame;
        if (key->frame) trace("animation", "keyframe", anim.layer, key->time);
    }
}

Reply applyAnimations(SceneState& state, double nowMs) {
    // Compact in place. In the common case no timeline changes ownership.
    auto out = state.animations.begin();
    const auto keep = [&](Animation& anim) {
        if (&*out != &anim) *out = std::move(anim);
        ++out;
    };
    Reply result = Reply::ok();
    for (Animation& anim : state.animations) {
        if (!anim.active) continue;
        if (!anim.keys.empty()) {
            const auto* current = state.layers.current().find(anim.layer);
            if (!current) continue;
            advanceSequence(state, anim, *current);
            keep(anim);
            continue;
        }
        Layer* layer = findLayer(state, anim.layer);
        if (!layer) continue;
        const double frameMs = std::max(1., anim.frameMs);
        const double elapsed = std::max(0.0, nowMs - anim.startMs);
        const int count = anim.frames.empty() ? anim.frameCount : static_cast<int>(anim.frames.size());
        if (count <= 0) continue;
        const int period = anim.pingPong && count > 1 ? (count - 1) * 2 : count;
        const double step = std::floor(elapsed / frameMs);
        const bool done = anim.loop >= 0 && step >= period * (1.0 + anim.loop);
        int index = done ? (anim.pingPong ? 0 : count - 1) : static_cast<int>(std::fmod(step, period));
        if (index >= count) index = period - index;
        if (anim.reversed) index = count - index - 1;
        if (!anim.frames.empty()) {
            const auto& path = anim.frames[static_cast<std::size_t>(index)];
            if (anim.current != index || layer->file != path || !layer->image) {
                ImageLease texture;
                std::string error;
                if (!loadImageTexture(state, path, texture, error)) {
                    trace("animation", "frame_missing", path, index);
                    // renderScene clears drawError at the start of a pass.
                    if (result.status == Status::ok) result = Reply::error(error);
                    continue;
                }
                anim.current = index;
                layer->file = path;
                layer->setImage(std::move(texture));
                layer->originW = layer->image->width;
                layer->originH = layer->image->height;
                layer->clearCrop();
                trace("animation", "frame", path, index);
            }
        } else if (!anim.sheet.empty() && anim.frameW > 0 && anim.frameH > 0) {
            const int cols = std::max(1, layer->originW > 0 ? static_cast<int>(layer->originW) / anim.frameW : 1);
            const int col = index % cols, row = index / cols;
            layer->file = anim.sheet;
            if (layer->image != anim.sheetImage) layer->setImage(anim.sheetImage);
            layer->setCrop(col * anim.frameW, row * anim.frameH, anim.frameW, anim.frameH);
            if (layer->w <= 0) layer->w = static_cast<float>(anim.frameW);
            if (layer->h <= 0) layer->h = static_cast<float>(anim.frameH);
        }
        if (done) {
            issueEvent(state, "animend", {{"layer", anim.layer}});
            continue;
        }
        keep(anim);
    }
    state.animations.erase(out, state.animations.end());
    return result;
}

std::string transitionName(const std::string& kind) {
    const std::string k = lowerAscii(trimAscii(kind));
    if (k == "fade" || k == "fadeout" || k == "fadein" || k == "bg_fade") return "fade";
    if (k == "cross" || k == "crossfade") return "crossfade";
    if (k == "wipe" || k == "wipein" || k == "wipeout") return "wipe";
    if (k == "color" || k == "flash" || k == "white") return "color";
    if (k == "slide" || k == "push") return "slide";
    if (k == "curtain") return "curtain";
    if (k == "blinds" || k == "blind") return "blinds";
    return "fade";
}

Transition parseTransition(const std::string& kind, double nowMs) {
    Transition t;
    t.kind = transitionName(kind);
    t.startMs = nowMs;
    t.durationMs = 300.0;
    t.active = true;
    return t;
}

// ---------------------------------------------------------------------------
// Coverage remediation wave-1 (scene-animation): additive helpers for the
// gap functions in coverage-r1/backlog.tsv. Existing behaviour is unchanged.

// 488 blend_flagged_15bit_arrays: blends two flagged 15-bit fixed-point arrays.
// dst[i] = ((65536 - w) * (a & 0x7fff) + w * (b & 0x7fff) + 32768) >> 16, and
// the 0x8000 flag is preserved only when both sources carry it.
std::uint32_t* blendFlagged15BitArrays(int count, std::uint32_t* dst,
                                       const std::uint32_t* a, const std::uint32_t* b,
                                       std::int32_t weight) {
    if (!dst || !a || !b || count <= 0) return dst;
    const std::int64_t inverse = 65536 - static_cast<std::int64_t>(weight);
    for (int i = 0; i < count; ++i) {
        const std::int64_t blended =
            (inverse * static_cast<std::int64_t>(a[i] & 32767) +
             static_cast<std::int64_t>(weight) * static_cast<std::int64_t>(b[i] & 32767) + 32768) >> 16;
        std::uint32_t value = static_cast<std::uint32_t>(static_cast<std::int32_t>(blended));
        if (((a[i] >> 8) & 0x80) && ((b[i] >> 8) & 0x80)) value |= 0x8000u;
        dst[i] = value;
    }
    return dst;
}

// 631 advance_render_state_by_delta / 634 reset_render_state_to_base: incremental
// int16 coordinate and frame counters with derived pointer recomputation. Field
// names follow the original object offsets annotated in comments.
struct RenderStateDelta {
    std::uint8_t flags16 = 0;          // +16
    std::int16_t coord20 = 0;          // +20
    std::int16_t coord22 = 0;          // +22
    std::int32_t base24 = 0;           // +24
    std::int32_t base28 = 0;           // +28
    std::int32_t base32 = 0;           // +32
    std::int32_t base40 = 0;           // +40
    std::int32_t base44 = 0;           // +44
    std::int32_t frame48 = 0;          // +48
    std::int32_t base52 = 0;           // +52
    std::int16_t delta56 = 0;          // +56
    std::int16_t delta58 = 0;          // +58
    std::int32_t ptr60 = 0;            // +60
    std::int32_t ptr64 = 0;            // +64
    std::int32_t ptr68 = 0;            // +68
    std::int32_t ptr72 = 0;            // +72
    std::int32_t ptr76 = 0;            // +76
    std::int32_t ptr80 = 0;            // +80
    std::int32_t delta84 = 0;          // +84
    std::int32_t ptr88 = 0;            // +88
    std::int16_t* frameDeltaTable = nullptr; // +68 target array for frame increments

    void resetToBase() {
        coord20 = 0;
        frame48 = 0;
        base24 = 0;
        base28 = 0;
        base32 = 0;
        base40 = 0;
        base44 = 0;
        base52 = 0;
    }

    void advance() {
        const std::int16_t dx = delta56;
        const std::int16_t dy = delta58;
        coord20 = static_cast<std::int16_t>(coord20 + dx);
        coord22 = static_cast<std::int16_t>(coord22 + dy);
        frame48 += delta84;
        if (dx != 0 && frameDeltaTable) {
            std::int32_t accum = dy;
            for (int i = 0; i < dx; ++i) {
                accum = static_cast<std::int16_t>(accum + frameDeltaTable[i]);
                frameDeltaTable[i] = static_cast<std::int16_t>(accum);
            }
        }
        const std::int16_t cx = coord20;
        const std::int16_t cy = coord22;
        delta84 = 0;
        delta56 = 0;
        delta58 = 0;
        ptr64 = base28 + cy;
        ptr60 = base24 + (static_cast<std::int32_t>(cy) << 3);
        ptr68 = base32 + static_cast<std::int32_t>(cx) * 2;
        if (flags16) {
            ptr76 = base40 + (static_cast<std::int32_t>(cy) << 3);
            ptr80 = base44 + (static_cast<std::int32_t>(cy) << 3);
        }
        ptr88 = base52 + (frame48 << 5);
    }
};

// 2199 interpolate_keyed_range_table: find the record with matching first field,
// return 6 when the table is missing, clamp/lerp [entry.startKey, entry.endKey].
struct KeyedRangeEntry {
    std::int32_t key = 0;
    std::int32_t startKey = 0;
    std::int32_t startValue = 0;
    std::int32_t endKey = 0;
    std::int32_t endValue = 0;
};
struct KeyedRangeTable {
    std::vector<KeyedRangeEntry> entries;
};

int interpolateKeyedRangeTable(const KeyedRangeTable* table, std::int32_t value,
                               std::int32_t key, std::int32_t& out) {
    if (!table) return 6;
    for (const KeyedRangeEntry& entry : table->entries) {
        if (entry.key != key) continue;
        if (value < entry.startKey) { out = entry.startValue; return 0; }
        if (value > entry.endKey) { out = entry.endValue; return 0; }
        const std::int32_t span = entry.endKey - entry.startKey;
        const double t = span != 0 ? static_cast<double>(value - entry.startKey) / span : 0.0;
        out = entry.startValue + static_cast<std::int32_t>(std::llround(
                  static_cast<double>(entry.endValue - entry.startValue) * t));
        return 0;
    }
    return 0;
}

// 2152 / 2167: callback supplied fixed-point transform components.
struct FixedTransform {
    float x = 0, y = 0, scaleX = 1, scaleY = 1, rotation = 0, alpha = 1;
};

template <typename Callback>
void updateObjectTransformFromCallback(FixedTransform& out, Callback callback) {
    float values[6] = {0, 0, 1, 1, 0, 1};
    if (!callback(6, values)) return;
    out.x = values[0];
    out.y = values[1];
    out.scaleX = values[2];
    out.scaleY = values[3];
    out.rotation = values[4];
    out.alpha = values[5];
}

template <typename Callback>
bool updateIndexedTransformFromCallback(std::vector<FixedTransform>& table, int index, Callback callback) {
    if (index < 0) return false;
    if (static_cast<std::size_t>(index) >= table.size()) table.resize(static_cast<std::size_t>(index) + 1);
    float values[6] = {0, 0, 1, 1, 0, 1};
    if (!callback(6, values)) return false;
    FixedTransform& out = table[static_cast<std::size_t>(index)];
    out.x = values[0];
    out.y = values[1];
    out.scaleX = values[2];
    out.scaleY = values[3];
    out.rotation = values[4];
    out.alpha = values[5];
    return true;
}

// 3516 tag[lytween]: extra descriptors parsed in the original command handler.
void parseLytweenExtraFields(const Fields& args, Tween& tween) {
    const auto read = [&](const char* key, double& out) {
        const auto it = args.find(key);
        if (it == args.end()) return;
        double value = 0.0;
        if (parseDouble(it->second, value) && value >= 0.0) out = value;
    };
    read("randomdelay", tween.randomDelayMs);
    read("loopdelay", tween.loopDelayMs);
    double gray = 0.0;
    read("gray", gray);
    if (args.find("gray") != args.end()) {
        tween.gray = gray;
        tween.hasGray = true;
    }
}

// The saved field is numeric, but the script value is a switch. Only
// absence and the exact one-byte string "0" select the ordered queue.
double parseScetweenRandomDelay(const Fields& args) {
    const auto it = args.find("randomdelay");
    return it != args.end() && it->second != "0" ? 1.0 : 0.0;
}

// Steps at different times may share a track and an event name.
bool scheduleUniqueFloatTween(std::vector<Tween>& tweens, Tween tween) {
    tweens.erase(std::remove_if(tweens.begin(), tweens.end(), [&](const Tween& existing) {
        return existing.active && existing.layer == tween.layer && existing.id == tween.id &&
               existing.startMs + existing.delayMs == tween.startMs + tween.delayMs &&
               existing.binding.track == tween.binding.track;
    }), tweens.end());
    tweens.push_back(std::move(tween));
    return true;
}

// ---------------------------------------------------------------------------
// Coverage remediation wave-2 (scene-animation): additive standalone models
// for wave-2 ids 1608/2152/2167/3516/3548/3993/4176.

template <typename Callback>
void updateIndexedTransformFromCallbackStrided(std::vector<FixedTransform>& table, int strideBytes,
                                               int index, int limit, Callback callback) {
    if (strideBytes <= 0) return;
    if (index < 0 || index >= limit) return;
    if (static_cast<std::size_t>(index) >= table.size()) table.resize(static_cast<std::size_t>(index) + 1);
    float values[6] = {0, 0, 1, 1, 0, 1};
    if (!callback(6, values)) return;
    FixedTransform& out = table[static_cast<std::size_t>(index)];
    out.x = values[0]; out.y = values[1];
    out.scaleX = values[2]; out.scaleY = values[3];
    out.rotation = values[4]; out.alpha = values[5];
}

// 2152: 6-component fixed-point callback read; the third buffer component is
// taken absolute and divided to obtain the stored ratio.
float fixedTransformRatioAbs(std::int32_t fixedComponent) {
    const std::int64_t magnitude = fixedComponent < 0 ? -static_cast<std::int64_t>(fixedComponent)
                                                      : static_cast<std::int64_t>(fixedComponent);
    return static_cast<float>(static_cast<double>(magnitude) / 65536.0);
}

// 1608: Boost unordered table lookup by hash key; on miss insert an empty node
// and update the count. On hit, ratios are multiplied as integer thousandths
// (ratio / 1000.0) and rounded into the callback output.
struct BoostUnorderedTable {
    std::unordered_map<std::uint64_t, std::vector<std::int32_t>> nodes;
    std::size_t count = 0;
};
bool lookupAndApplyScaledTreeValue(BoostUnorderedTable& table, std::uint64_t hashKey,
                                   const std::vector<std::int32_t>& ratios,
                                   double& out, const std::function<void(double)>& deliver) {
    const auto it = table.nodes.find(hashKey);
    if (it == table.nodes.end()) {
        table.nodes.emplace(hashKey, std::vector<std::int32_t>{});
        ++table.count;
        return false;
    }
    double product = 1.0;
    const std::vector<std::int32_t>& values = it->second.empty() ? ratios : it->second;
    for (std::int32_t ratio : values) product *= static_cast<double>(ratio) / 1000.0;
    out = static_cast<double>(std::llround(product));
    if (deliver) deliver(out);
    return true;
}

// 3516: lytween settings beyond the wave-1 extra fields (ease, time, from/to,
// alpha, scale, rotation). Returns true when a tween was modified.
bool applyLytweenAnimationSettings(const Fields& args, Tween& tween) {
    bool touched = false;
    auto readNumber = [&](const char* key, double& out) {
        const auto it = args.find(key);
        if (it == args.end()) return false;
        double value = 0.0;
        if (!parseDouble(it->second, value)) return false;
        out = value;
        return true;
    };
    touched |= readNumber("from", tween.from);
    touched |= readNumber("to", tween.to);
    touched |= readNumber("time", tween.durationMs);
    const auto easeIt = args.find("ease");
    if (easeIt != args.end()) {
        const std::string e = lowerAscii(easeIt->second);
        if (e == "linear") tween.ease = Ease::linear;
        else if (e == "input" || e == "inquad") tween.ease = Ease::inQuad;
        else if (e == "outquad") tween.ease = Ease::outQuad;
        else if (e == "inoutquad") tween.ease = Ease::inOutQuad;
        else if (e == "outcubic") tween.ease = Ease::outCubic;
        else if (e == "outback") tween.ease = Ease::outBack;
        else if (e == "outelastic") tween.ease = Ease::outElastic;
        else if (e == "bounce") tween.ease = Ease::bounce;
        touched = true;
    }
    for (const char* key : {"alpha", "opa", "opacity", "xscale", "yscale", "rotation", "angle"}) {
        if (args.find(key) == args.end()) continue;
        tween.args[key] = args.at(key);
        touched = true;
    }
    return touched;
}

// 3548: scetween config descriptors pushed as 0x24-byte records into the
// config vector; mode/type/ease strings map to enums, numeric fields parse
// time/diff/param/randomdelay.
struct ScetweenConfigEntry {
    int mode = 0;
    int type = 0;
    Ease ease = Ease::linear;
    double timeMs = 0.0;
    double diff = 0.0;
    double param = 0.0;
    double randomDelayMs = 0.0;
};
ScetweenConfigEntry parseScetweenConfig(const Fields& args) {
    ScetweenConfigEntry entry;
    const auto modeIt = args.find("mode");
    if (modeIt != args.end()) {
        const std::string m = lowerAscii(modeIt->second);
        if (m == "fade" || m == "out") entry.mode = 1;
        else if (m == "in") entry.mode = 2;
    }
    const auto typeIt = args.find("type");
    if (typeIt != args.end()) {
        const std::string t = lowerAscii(typeIt->second);
        if (t == "ch" || t == "char") entry.type = 1;
        else if (t == "line") entry.type = 2;
        else if (t == "word") entry.type = 3;
    }
    const auto easeIt = args.find("ease");
    if (easeIt != args.end()) {
        const std::string e = lowerAscii(easeIt->second);
        if (e == "input" || e == "inquad") entry.ease = Ease::inQuad;
        else if (e == "outquad") entry.ease = Ease::outQuad;
        else if (e == "inoutquad") entry.ease = Ease::inOutQuad;
        else if (e == "outcubic") entry.ease = Ease::outCubic;
        else if (e == "outback") entry.ease = Ease::outBack;
    }
    auto read = [&](const char* key, double& out) {
        const auto it = args.find(key);
        double value = 0.0;
        if (it != args.end() && parseDouble(it->second, value)) out = value;
    };
    read("time", entry.timeMs);
    read("diff", entry.diff);
    read("param", entry.param);
    entry.randomDelayMs = parseScetweenRandomDelay(args);
    return entry;
}

// 3993: iterate index blocks, schedule one float tween per object whose +0x7c
// field is non-zero, and keep the unique table single-entry per id.
std::size_t scheduleUniqueFloatTweensFromBlocks(std::vector<Tween>& uniqueTable,
                                                const std::vector<float>& factors,
                                                const std::vector<int>& objectIndices,
                                                const std::vector<std::uint8_t>& activeFlags,
                                                const std::string& layer, const std::string& property,
                                                double nowMs, double durationMs) {
    std::size_t scheduled = 0;
    const std::size_t limit = std::min({factors.size(), objectIndices.size(), activeFlags.size()});
    for (std::size_t i = 0; i < limit; ++i) {
        if (!activeFlags[i]) continue;
        Tween tween(property);
        tween.id = layer + "." + property + "." + std::to_string(objectIndices[i]);
        tween.layer = layer;
        tween.from = factors[i];
        tween.to = factors[i];
        tween.startMs = nowMs;
        tween.durationMs = durationMs;
        tween.active = true;
        scheduleUniqueFloatTween(uniqueTable, std::move(tween));
        ++scheduled;
    }
    return scheduled;
}

// 4176: timed sequence state (+0x20/+0x24/+0x40/+0x44). Interval 0 keeps the
// previous start time; index is floor((now - start)/interval), clamped to the
// last element derived from (end - begin)/0xc - 1. Completion/loop clears the
// interval to zero and updates the stored start time to now.
struct TimedSequenceState {
    std::uint32_t beginMs = 0;   // +0x20
    std::uint32_t endMs = 0;     // +0x24
    std::uint32_t startMs = 0;   // +0x40
    std::uint32_t intervalMs = 0;// +0x44
    std::uint32_t index = 0;
    bool completed = false;
};
int updateTimedSequence(TimedSequenceState& state, std::uint32_t nowMs, std::uint32_t elementBytes) {
    if (state.intervalMs == 0) return -1;
    if (state.startMs == 0) state.startMs = nowMs;
    const std::uint32_t elapsed = nowMs - state.startMs;
    const std::uint32_t rawIndex = elapsed / state.intervalMs;
    const std::uint32_t maxIndex = elementBytes > 0 && state.endMs > state.beginMs
        ? (state.endMs - state.beginMs) / 0xc - 1u : 0u;
    if (rawIndex > maxIndex) {
        state.index = maxIndex;
        state.completed = true;
        state.intervalMs = 0;
    } else {
        state.index = rawIndex;
    }
    state.startMs = nowMs;
    return static_cast<int>(state.index);
}

} // namespace artemis::scene
