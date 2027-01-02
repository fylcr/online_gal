#pragma once

#include <emscripten/html5.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace artemis::input {
#ifdef ARTEMIS_ORIGINAL_LOADER
// In the archived JS loader EM_BOOL fields use HEAP32. Modern SDK structs
// instead use one byte. Do not let the modern declarations choose offsets.
struct Mouse {
    double timestamp;
    int screenX, screenY, clientX, clientY, ctrlKey, shiftKey, altKey, metaKey;
    std::uint16_t button, buttons;
    int movementX, movementY, targetX, targetY, canvasX, canvasY;
};
struct Wheel {
    Mouse mouse;
    double deltaX, deltaY, deltaZ;
    unsigned deltaMode;
};
struct Key {
    double timestamp;
    int location, ctrlKey, shiftKey, altKey, metaKey, repeat;
    unsigned charCode, keyCode, which;
    char key[32], code[32], charValue[32], locale[32];
};
struct TouchPoint {
    int identifier, screenX, screenY, clientX, clientY, pageX, pageY;
    int isChanged, onTarget, targetX, targetY, canvasX, canvasY;
};
struct Touch {
    double timestamp;
    int numTouches, ctrlKey, shiftKey, altKey, metaKey;
    TouchPoint touches[32];
};
struct Visibility { int hidden, visibilityState; };
static_assert(sizeof(Mouse) == 72 && offsetof(Mouse, targetX) == 52);
static_assert(sizeof(Wheel) == 104 && offsetof(Wheel, deltaY) == 80);
static_assert(sizeof(Key) == 176 && offsetof(Key, key) == 44);
static_assert(sizeof(Touch) == 1696 && offsetof(Touch, touches) == 28);

template<class Wire>
Wire copy(const void* event) {
    Wire result;
    std::memcpy(&result, event, sizeof(result));
    return result;
}
inline auto read(const EmscriptenKeyboardEvent* p) { return copy<Key>(p); }
inline auto read(const EmscriptenMouseEvent* p) { return copy<Mouse>(p); }
inline auto read(const EmscriptenWheelEvent* p) { return copy<Wheel>(p); }
inline auto read(const EmscriptenTouchEvent* p) { return copy<Touch>(p); }
inline auto read(const EmscriptenVisibilityChangeEvent* p) { return copy<Visibility>(p); }
#else
template<class Event>
const Event& read(const Event* p) { return *p; }
#endif

// Host-side Q16.16 layout scale cache and input gesture helpers. These are
// header-only so host and scene code can share the fixed-point arithmetic
// without changing the existing WASM ABI or event shapes.
using Q16 = std::int32_t;

constexpr double q16ToDouble(Q16 value) { return static_cast<double>(value) / 65536.0; }

inline Q16 q16FromDouble(double value) {
    if (!std::isfinite(value)) return 0;
    const double scaled = value * 65536.0;
    if (scaled >= static_cast<double>(std::numeric_limits<Q16>::max()))
        return std::numeric_limits<Q16>::max();
    if (scaled <= static_cast<double>(std::numeric_limits<Q16>::min()))
        return std::numeric_limits<Q16>::min();
    return static_cast<Q16>(std::llround(scaled));
}

inline Q16 q16Mul(Q16 a, Q16 b) {
    return static_cast<Q16>((static_cast<std::int64_t>(a) * static_cast<std::int64_t>(b)) >> 16);
}

// One entry in the 32-byte Q16 layout scale table: design size -> scale and
// translation. The cache matches an entry when both dimensions differ by less
// than 64 Q16 raw units (1/1024 px), mirroring function 1104's lookup loop.
struct LayoutScaleEntry {
    Q16 width = 0, height = 0;
    Q16 scale = 0, offsetX = 0, offsetY = 0;
    std::uint32_t revision = 0, flags = 0, reserved = 0;
};
static_assert(sizeof(LayoutScaleEntry) == 32, "layout scale table entry is 32 bytes");

class LayoutScaleCache {
public:
    static constexpr std::size_t kCapacity = 64;
    static constexpr Q16 kTolerance = 64;

    LayoutScaleEntry* find(Q16 width, Q16 height) {
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& e = entries_[i];
            const std::int64_t dw = static_cast<std::int64_t>(width) - e.width;
            const std::int64_t dh = static_cast<std::int64_t>(height) - e.height;
            const std::int64_t aw = dw < 0 ? -dw : dw;
            const std::int64_t ah = dh < 0 ? -dh : dh;
            if (aw < kTolerance && ah < kTolerance) return &entries_[i];
        }
        return nullptr;
    }

    LayoutScaleEntry& rebuild(Q16 width, Q16 height, Q16 scale, Q16 offsetX = 0, Q16 offsetY = 0) {
        LayoutScaleEntry* slot = find(width, height);
        if (!slot) {
            if (count_ < kCapacity) slot = &entries_[count_++];
            else {
                slot = &entries_[next_];
                next_ = (next_ + 1) % kCapacity;
            }
        }
        *slot = LayoutScaleEntry{width, height, scale, offsetX, offsetY, ++revision_, 0, 0};
        return *slot;
    }

    void clear() { count_ = 0; next_ = 0; }
    std::size_t size() const { return count_; }

private:
    LayoutScaleEntry entries_[kCapacity]{};
    std::size_t count_ = 0, next_ = 0;
    std::uint32_t revision_ = 0;
};

inline Q16 layoutScale(Q16 viewWidth, Q16 viewHeight, Q16 designWidth, Q16 designHeight) {
    if (viewWidth <= 0 || viewHeight <= 0 || designWidth <= 0 || designHeight <= 0) return 0;
    const std::int64_t sx = (static_cast<std::int64_t>(viewWidth) << 16) / designWidth;
    const std::int64_t sy = (static_cast<std::int64_t>(viewHeight) << 16) / designHeight;
    return static_cast<Q16>(std::min(sx, sy));
}

// Accumulate a one-dimensional layout run. axis 0 is horizontal (total width,
// max height), axis 1 is vertical (total height, max width).
struct AxisLayoutResult {
    Q16 total = 0;
    Q16 cross = 0;
    int direction = 1;
};

inline AxisLayoutResult layoutAxis(const Q16* main, const Q16* crossSizes, std::size_t count,
                                   int axis, Q16 gap = 0) {
    AxisLayoutResult result;
    result.direction = axis == 1 ? 1 : -1;
    if (!main || !crossSizes || !count) return result;
    for (std::size_t i = 0; i < count; ++i) {
        if (main[i] > 0) result.total += main[i];
        if (crossSizes[i] > result.cross) result.cross = crossSizes[i];
    }
    if (count > 1 && gap > 0) result.total += gap * static_cast<Q16>(count - 1);
    return result;
}

} // namespace artemis::input
