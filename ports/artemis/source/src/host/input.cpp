#include "platform.hpp"
#include "diagnostics.hpp"

#include "input_layout.hpp"
#include "keyboard.hpp"
#include <emscripten/emscripten.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace artemis {
namespace {
constexpr char canvas[] = "#canvas";

bool canvasSize(double& width, double& height) {
    const char* size = emscripten_run_script_string(
        "(()=>{const r=document.getElementById('canvas').getBoundingClientRect();"
        "return r.width+','+r.height})()");
    return size && std::sscanf(size, "%lf,%lf", &width, &height) == 2 && width > 0 && height > 0;
}

Event pointerEvent(const char* name, int x, int y) {
    Event event{name, {}};
    double width, height;
    if (canvasSize(width, height)) event.canvasPoint = Event::CanvasPoint{x, y, width, height};
    else event.args = {{"x", std::to_string(x)}, {"y", std::to_string(y)}};
    return event;
}

void queue(Host& host, Event event) {
    diagnostics::Span span("input", "enqueue");
    trace("input", "receive", event.name, event.args.size() + (event.canvasPoint ? 2 : 0));
    host.post(std::move(event));
    span.finish(Status::ok);
}

int devicePixel(int css, double ratio) {
    const double scaled = css * ratio;
    return std::abs(scaled) < 0x1p31 ? static_cast<int>(scaled) : std::numeric_limits<int>::min();
}

bool mouse(int type, const EmscriptenMouseEvent* raw, void* data) {
    const auto& decoded = input::read(raw);
    const auto* event = &decoded;
    auto& host = *static_cast<Host*>(data);
    const bool down = type == EMSCRIPTEN_EVENT_MOUSEDOWN;
    const bool up = type == EMSCRIPTEN_EVENT_MOUSEUP;
    auto sample = pointerEvent(down ? "mousedown" : up ? "mouseup" : "mousemove", event->targetX, event->targetY);
    sample.canvasMouse = true;
    if (!down && !up) {
        const double ratio = emscripten_get_device_pixel_ratio();
        sample.deviceX = devicePixel(event->targetX, ratio);
        sample.deviceY = devicePixel(event->targetY, ratio);
    }
    sample.args["button"] = std::to_string(event->button);
    sample.args["buttons"] = std::to_string(event->buttons);
    queue(host, std::move(sample));
    return true;
}

bool wheel(int, const EmscriptenWheelEvent* raw, void* data) {
    const auto& decoded = input::read(raw);
    const auto* event = &decoded;
    auto& host = *static_cast<Host*>(data);
    auto sample = pointerEvent("wheel", event->mouse.targetX, event->mouse.targetY);
    auto& args = sample.args;
    args["delta"] = std::to_string(event->deltaY);
    args["deltaX"] = std::to_string(event->deltaX);
    args["deltaMode"] = std::to_string(event->deltaMode);
    queue(host, std::move(sample));
    return true;
}

bool key(int type, const EmscriptenKeyboardEvent* raw, void* data) {
    const auto& decoded = input::read(raw);
    const auto* event = &decoded;
    const std::string_view keyName = event->key;
    if (keyName == "Zenkaku" || keyName == "Hankaku") return false;
    const unsigned keyCode = input::physicalKey(event->code);
    queue(*static_cast<Host*>(data), {type == EMSCRIPTEN_EVENT_KEYDOWN ? "keydown" : "keyup",
          {{"key", event->key}, {"code", event->code}, {"keyCode", std::to_string(keyCode)},
           {"repeat", event->repeat ? "1" : "0"}, {"ctrl", event->ctrlKey ? "1" : "0"},
           {"alt", event->altKey ? "1" : "0"}, {"shift", event->shiftKey ? "1" : "0"}}});
    return true;
}

bool touch(int type, const EmscriptenTouchEvent* raw, void* data) {
    const auto& decoded = input::read(raw);
    const auto* event = &decoded;
    auto& host = *static_cast<Host*>(data);
    const char* name = type == EMSCRIPTEN_EVENT_TOUCHSTART ? "touchstart" :
                       type == EMSCRIPTEN_EVENT_TOUCHMOVE ? "touchmove" :
                       type == EMSCRIPTEN_EVENT_TOUCHEND ? "touchend" : "touchcancel";
    // Both loaders marshal the union of touches and changedTouches. Each
    // entry contributes to the contact reference counts, even on end.
    const int count = std::min(32, event->numTouches);
    if (count == 0) {
        // A named edge callback precedes the contact loop, even for an empty list.
        Event edge{name, {}};
        edge.touchMs = emscripten_get_now();
        edge.touchCount = 0;
        queue(host, std::move(edge));
        return true;
    }
    const double ratio = emscripten_get_device_pixel_ratio();
    for (int i = 0; i < count; ++i) {
        const auto& p = event->touches[i];
        auto sample = pointerEvent(name, p.targetX, p.targetY);
        sample.args["id"] = std::to_string(p.identifier);
        sample.touchMs = emscripten_get_now();
        sample.deviceX = devicePixel(p.targetX, ratio);
        sample.deviceY = devicePixel(p.targetY, ratio);
        sample.touchCount = count;
        sample.touchContinuation = i != 0;
        sample.touchChanged = p.isChanged;
        queue(host, std::move(sample));
    }
    return true;
}

bool visibility(int, const EmscriptenVisibilityChangeEvent* raw, void* data) {
    const auto& decoded = input::read(raw);
    const auto* event = &decoded;
    queue(*static_cast<Host*>(data), {"visibilitychange", {{"hidden", event->hidden ? "1" : "0"}, {"visible", event->hidden ? "0" : "1"}}});
    return false;
}

bool bind(Host* target) {
    const EMSCRIPTEN_RESULT results[] = {
        // Mouse coordinates are viewport-relative. Capture releases outside
        // the canvas too; touch contacts stay relative to the canvas.
        emscripten_set_mousedown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, target, true, target ? mouse : nullptr),
        emscripten_set_mousemove_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, target, true, target ? mouse : nullptr),
        emscripten_set_mouseup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, target, true, target ? mouse : nullptr),
        emscripten_set_wheel_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, target, true, target ? wheel : nullptr),
        emscripten_set_touchstart_callback(canvas, target, true, target ? touch : nullptr),
        emscripten_set_touchmove_callback(canvas, target, true, target ? touch : nullptr),
        emscripten_set_touchend_callback(canvas, target, true, target ? touch : nullptr),
        emscripten_set_touchcancel_callback(canvas, target, true, target ? touch : nullptr),
        emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, target, true, target ? key : nullptr),
        emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, target, true, target ? key : nullptr),
        emscripten_set_visibilitychange_callback(target, true, target ? visibility : nullptr)
    };
    for (auto result : results) {
        if (result != EMSCRIPTEN_RESULT_SUCCESS) {
            trace("input", "registration-error", {}, result);
            return false;
        }
    }
    return true;
}
} // namespace

void projectPointerEvents(Frame& frame) {
    const auto view = frame.projection();
    for (auto& e : frame.events) {
        if (!e.canvasPoint) continue;
        const auto coordinate = [&](double pixel, float offset) {
            const double result = std::floor((pixel - offset) / view.scale);
            return std::to_string(std::abs(result) < 0x1p31 ? static_cast<int>(result) : std::numeric_limits<int>::min());
        };
        const auto& p = *e.canvasPoint;
        e.args["x"] = coordinate(double(p.x) * frame.outputWidth / p.width, view.left);
        e.args["y"] = coordinate(double(p.y) * frame.outputHeight / p.height, view.top);
        e.canvasPoint.reset();
    }
}

TouchProjection touchProjection(const Frame& frame) {
    const auto view = frame.projection();
    float pixelWidth = 1, pixelHeight = 1;
#ifndef ARTEMIS_ORIGINAL_LOADER
    // Embedded CSS can resize independently of the drawing buffer.
    // Fullscreen follows the same device-pixel rule as the original loader.
    double width, height;
    if (!frame.fullWindow && canvasSize(width, height)) {
        const double ratio = emscripten_get_device_pixel_ratio();
        if (ratio > 0) {
            pixelWidth = static_cast<float>(width * ratio / frame.outputWidth);
            pixelHeight = static_cast<float>(height * ratio / frame.outputHeight);
        }
    }
#endif
    return {view.left * pixelWidth, view.top * pixelHeight,
            1.f / (view.scale * pixelWidth), 1.f / (view.scale * pixelHeight)};
}

bool registerInput(Host& host) {
    if (!bind(&host)) return false;
    // The web page has no native close/maximize/minimize controls. An
    // embedding shell can forward those signals, never arbitrary script.
    emscripten_run_script_string(R"js((()=>{
        const messages = [];
        Module.artemisWindowButton = button => {
            if (!Number.isInteger(button) || button < 0 || button > 2 || messages.length >= 64) return false;
            messages.push('b' + button);
            return true;
        };
        const direction = () => screen.orientation?.angle ?? window.orientation ?? 0;
        let angle = direction();
        Module.artemisWindowEvents = () => {
            const next = direction();
            if (next !== angle) { messages.push('d' + next); angle = next; }
            if (!messages.length) return '';
            return messages.splice(0).join(',');
        };
        return '';
    })())js");
    return true;
}

void collectWindowEvents(Host& host) {
    const char* value = emscripten_run_script_string("Module.artemisWindowEvents()");
    if (!value || !*value) return;
    const std::string events(value);
    for (std::size_t at = 0; at < events.size();) {
        auto end = events.find(',', at);
        if (end == std::string::npos) end = events.size();
        auto arg = events.substr(at + 1, end - at - 1);
        if (events[at] == 'b') queue(host, {"windowbutton", {{"button", arg}}});
        if (events[at] == 'd') queue(host, {"dirchg", {{"angle", arg}, {"direction", arg}}});
        at = end + 1;
    }
}

void unregisterInput() {
    bind(nullptr);
    emscripten_run_script_string("delete Module.artemisWindowEvents;delete Module.artemisWindowButton;''");
}
} // namespace artemis
