#pragma once

#include <string_view>

namespace artemis::input {

// The loader supplies KeyboardEvent.code. KeyboardEvent.key is text in the
// active layout and keyCode is a browser-dependent legacy value. Neither
// selects a second virtual key, even if code is absent or unrecognised.
inline unsigned physicalKey(std::string_view code) {
    if (code.size() == 4 && code.substr(0, 3) == "Key" && code[3] >= 'A' && code[3] <= 'Z')
        return code[3];
    if (code.size() == 6 && code.substr(0, 5) == "Digit" && code[5] >= '0' && code[5] <= '9')
        return code[5];
    if (code.size() == 7 && code.substr(0, 6) == "Numpad" && code[6] >= '0' && code[6] <= '9')
        return 96 + code[6] - '0';
    if ((code.size() == 2 || code.size() == 3) && code[0] == 'F' && code[1] >= '1' && code[1] <= '9') {
        unsigned n = code[1] - '0';
        if (code.size() == 3) {
            if (code[2] < '0' || code[2] > '9') return 0;
            n = 10 * n + code[2] - '0';
        }
        return n <= 24 ? 111 + n : 0;
    }
    struct Binding { std::string_view name; unsigned key; };
    static constexpr Binding bindings[] = {
        {"Backspace", 8}, {"Tab", 9}, {"NumpadClear", 12}, {"Enter", 13}, {"NumpadEnter", 13},
        {"Pause", 19}, {"CapsLock", 20}, {"KanaMode", 21}, {"Lang1", 23}, {"Lang2", 25},
        {"Escape", 27}, {"Convert", 28}, {"NonConvert", 29}, {"Space", 32},
        {"PageUp", 33}, {"PageDown", 34}, {"End", 35}, {"Home", 36}, {"ArrowLeft", 37},
        {"ArrowUp", 38}, {"ArrowRight", 39}, {"ArrowDown", 40}, {"Select", 41},
        {"PrintScreen", 44}, {"Insert", 45}, {"Delete", 46}, {"Help", 47},
        {"OSLeft", 91}, {"OSRight", 92}, {"ContextMenu", 93}, {"Sleep", 95},
        {"NumpadMultiply", 106}, {"NumpadAdd", 107}, {"NumpadComma", 108},
        {"NumpadSubtract", 109}, {"NumpadDecimal", 110}, {"NumpadDivide", 111},
        {"NumLock", 144}, {"ScrollLock", 145}, {"ShiftLeft", 160}, {"ShiftRight", 161},
        {"ControlLeft", 162}, {"ControlRight", 163}, {"AltLeft", 164}, {"AltRight", 165},
        {"BrowserBack", 166}, {"BrowserForward", 167}, {"BrowserRefresh", 168},
        {"BrowserStop", 169}, {"BrowserSearch", 170}, {"BrowserFavorites", 171},
        {"BrowserHome", 172}, {"AudioVolumeMute", 173}, {"AudioVolumeDown", 174},
        {"AudioVolumeUp", 175}, {"MediaTrackNext", 176}, {"MediaTrackPrevious", 177},
        {"MediaStop", 178}, {"MediaPlayPause", 179}, {"LaunchMail", 180},
        {"MediaSelect", 181}, {"LaunchApp1", 182}, {"LaunchApp2", 183},
        {"Quote", 186}, {"Semicolon", 187}, {"Comma", 188}, {"Minus", 189}, {"Period", 190},
        {"Slash", 191}, {"BracketLeft", 192}, {"BracketRight", 219}, {"IntlYen", 220},
        {"Backslash", 221}, {"Equal", 222}, {"IntlRo", 226}, {"Copy", 242},
    };
    for (const auto& binding : bindings) if (binding.name == code) return binding.key;
    return 0;
}

inline unsigned modifierGroup(unsigned key) {
    return key >= 160 && key <= 165 ? 16 + (key - 160) / 2 : 0;
}

} // namespace artemis::input
