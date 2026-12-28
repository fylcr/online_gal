#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <emscripten/html5.h>

namespace artemis {
// Whole Unix seconds truncate toward zero. Test the signed 64-bit range
// before conversion so that NaN and overflow also produce the time sentinel.
inline std::int64_t wholeUnixSeconds(double seconds) {
    if (!(std::fabs(seconds) < 0x1p63)) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(seconds);
}

inline std::int64_t wallClockSeconds() {
    return wholeUnixSeconds(emscripten_date_now() / 1000.0);
}

// Script variables, the random seed and multipart boundaries only use
// the low word, which is zero for the invalid time sentinel.
inline std::uint32_t wallClockSecondsWord() {
    return static_cast<std::uint32_t>(wallClockSeconds());
}
} // namespace artemis
