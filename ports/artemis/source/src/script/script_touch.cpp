#include "script_internal.hpp"
#include "../host/platform.hpp"

#include <cmath>
#include <cstdlib>
#include <limits>

namespace artemis::script_detail {
namespace {
std::uint32_t tick(double ms) {
    return static_cast<std::uint32_t>(static_cast<std::uint64_t>(std::floor(ms)));
}

int logicalPixel(float pixel, float offset, float scale) {
    const float result = std::floor((pixel - offset) * scale + 0.5f);
    return std::abs(result) < 0x1p31f ? static_cast<int>(result) : std::numeric_limits<int>::min();
}
} // namespace

std::vector<ScriptImpl::TouchPoint> ScriptImpl::touchPoints() const {
    // Snapshot only the fields exposed by Lua, in signed contact-id order.
    // History stays private. A retained table must not follow later moves.
    std::vector<TouchPoint> points;
    if (touches_.empty()) return points;
    points.reserve(touches_.size());
    const auto projection = touchProjection(host_.frame());
    for (const auto& [id, touch] : touches_) {
        const auto& p = touch.current;
        points.push_back({id, p.logical ? p.x : logicalPixel(p.x, projection.left, projection.scaleX),
                              p.logical ? p.y : logicalPixel(p.y, projection.top, projection.scaleY)});
    }
    return points;
}

void ScriptImpl::Touch::move(TouchSample next) {
    // Every move saves the previous point. The sample at the front of the
    // rolling history, not necessarily the start, anchors a flick.
    history.push_back(current);
    if (history.size() >= 100) history.pop_front();
    current = next;
}

int ScriptImpl::Touch::flickKey(std::uint32_t now, int threshold) const {
    if (threshold < 0 || now - origin.time > 500u || history.empty()) return 0;
    const auto first = history.front();
    if (first.x < 0 || first.y < 0) return 0;
    const auto dx = static_cast<std::int64_t>(current.x) - first.x;
    const auto dy = static_cast<std::int64_t>(current.y) - first.y;
    if (std::abs(dx) > std::abs(dy) && std::abs(dx) > threshold) return dx > 0 ? 152 : 154;
    if (std::abs(dy) > threshold) return dy > 0 ? 153 : 151;
    return 0;
}

void ScriptImpl::selectTouchChord(unsigned count) {
    touchChord_ = count;
    // Changing chords cancels the old key rather than confirming it.
    for (unsigned fingers = 1; fingers <= 3; ++fingers) {
        if (count != fingers) keySamples_[137 + fingers].cancel();
    }
    if (count >= 1 && count <= 3) keySamples_[137 + count].change(true);
}

bool ScriptImpl::updateTouch(const Event& event) {
    const Command input{event.name, event.args};
    const int id = static_cast<int>(input.number("id"));
    const auto now = tick(event.touchMs >= 0 ? event.touchMs : clockMs_);
    const double x = input.number("x"), y = input.number("y");
    const TouchSample point = event.touchMs >= 0
        ? TouchSample{event.deviceX, event.deviceY, now}
        : TouchSample{logicalPixel(x, 0, 1), logicalPixel(y, 0, 1), now, true};
    const bool starting = event.name == "touchstart";
    // Lifting the limit while a contact is down must not turn a repeated
    // wire entry for that id into a fresh press.
    if (starting && ++contactRefs_[id] == 1) {
        if (touchLimit_ >= 0 && touchChord_ >= static_cast<unsigned>(touchLimit_)) return false;
        auto& touch = touches_[id];
        touch.origin = touch.current = point;
        mouseDown_ = anyInput_ = true;
        const auto count = static_cast<unsigned>(touches_.size());
        if (!touchProcessed_) {
            if (count == 1) {
                mouseX_ = x;
                mouseY_ = y;
                selectTouchChord(1);
            } else if (now - lastTouchStart_ < 500u) {
                mouseX_ = mouseY_ = -1;
                selectTouchChord(count);
            }
            lastTouchStart_ = now;
        }
        return true;
    }
    const bool ending = event.name == "touchend" || event.name == "touchcancel";
    if (!starting && !ending && event.name != "touchmove") return false;
    auto ref = contactRefs_.find(id);
    const bool released = ending && ref != contactRefs_.end() && --ref->second == 0;
    if (released) contactRefs_.erase(ref);
    const auto it = touches_.find(id);
    bool handled = it != touches_.end();
    if (handled && released) {
        releaseTouch(id, now);
    } else if (handled) {
        it->second.move(point);
        if (!touchProcessed_ && touches_.size() == 1) {
            mouseX_ = x;
            mouseY_ = y;
        }
    }
    // The last wire record can name an already-released finger. Drain the
    // remaining identifiers in map order, irrespective of their refcounts.
    if (ending && event.touchCount == 1) {
        handled = handled || !touches_.empty();
        while (!touches_.empty()) releaseTouch(touches_.begin()->first, now);
        contactRefs_.clear();
    }
    return handled;
}

void ScriptImpl::releaseTouch(int id, std::uint32_t now) {
    const auto it = touches_.find(id);
    // End and cancel share the gesture path. The scene still sees the
    // original DOM event, so a cancel is not converted into a layer click.
    const int flick = !touchProcessed_ && touchChord_ == 1
        ? it->second.flickKey(now, flickThreshold_) : 0;
    touches_.erase(it);
    mouseDown_ = !touches_.empty();
    if (flick) {
        keySamples_[138].cancel();
        keySamples_[139].cancel();
        keySamples_[flick].pulse();
    }
    if (!mouseDown_) {
        if (!touchProcessed_ && !flick && touchChord_ >= 1 && touchChord_ <= 3)
            keySamples_[137 + touchChord_].change(false);
        touchChord_ = 0;
        touchProcessed_ = false;
    }
}

void ScriptImpl::pollTouchHold() {
    if (!touchHold_ || touchProcessed_ || touchChord_ != 1 || touches_.empty()) return;
    const auto& touch = touches_.begin()->second;
    if (tick(clockMs_) - touch.origin.time < 1001u) return;
    for (const auto& point : touch.history) {
        if (std::abs(static_cast<std::int64_t>(touch.origin.x) - point.x) > 10 ||
            std::abs(static_cast<std::int64_t>(touch.origin.y) - point.y) > 10) return;
    }
    touchProcessed_ = true;
    touchChord_ = 0;
    keySamples_[138].cancel();
    keySamples_[143].pulse();
}
} // namespace artemis::script_detail
