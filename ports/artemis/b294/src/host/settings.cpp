#include "platform.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace artemis {
namespace {
std::string trim(const std::string& s) {
    const auto begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

// The INI getter accepts a decimal prefix, accumulating in i32. The manager
// receives the sign-extended result and compares as unsigned, without scaling.
std::uint64_t surfaceBudget(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n\v\f");
    if (first == text.npos) return 0;
    text.remove_prefix(first);
    const bool negative = text.front() == '-';
    if (negative || text.front() == '+') text.remove_prefix(1);
    std::uint32_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') break;
        value = value * 10u + (c - '0');
    }
    if (negative) value = 0u - value;
    return value & 0x80000000u ? 0xffffffff00000000ull | value : value;
}

bool dimension(const std::string& text, int& size) {
    const char* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, size);
    return parsed.ec == std::errc{} && parsed.ptr == end && size > 0 && size <= 16384;
}
} // namespace

std::uint32_t decimalWord(const std::string& text) {
    // Decimal prefix, with defined modulo-2^32 behaviour even for long input.
    const char* p = text.c_str();
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) ++p;
    const bool negative = *p == '-';
    if (negative || *p == '+') ++p;
    std::uint32_t value = 0;
    while (*p >= '0' && *p <= '9') value = value * 10u + (*p++ - '0');
    return negative ? 0u - value : value;
}

std::string Command::get(const std::string& key, std::string fallback) const {
    const auto it = args.find(key);
    return it != args.end() ? it->second : std::move(fallback);
}

double Command::number(const std::string& key, double fallback) const {
    const auto it = args.find(key);
    if (it == args.end()) return fallback;
    const auto& text = it->second;
    char* end = nullptr;
    const double result = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(result)) return fallback;
    while (*end == ' ' || *end == '\t') ++end;
    return end == text.data() + text.size() ? result : fallback;
}

bool Command::flag(const std::string& key, bool fallback) const {
    const auto it = args.find(key);
    if (it == args.end()) return fallback;
    const auto text = lower(trim(it->second));
    if (text == "true" || text == "on" || text == "yes") return true;
    if (text == "false" || text == "off" || text == "no" || text.empty()) return false;
    return number(key, fallback ? 1 : 0) != 0;
}

bool readSettings(Resources& files, WindowSettings& settings, std::string& error) {
    Bytes bytes;
    if (!files.read("system.ini", bytes, error)) return false;
    std::istringstream stream(std::string(bytes.begin(), bytes.end()));
    Fields fields;
    bool selected = false;
    for (std::string line; std::getline(stream, line);) {
        if (line.compare(0, 3, "\xef\xbb\xbf") == 0) line.erase(0, 3);
        line = trim(line.substr(0, line.find(';')));
        if (line.empty() || line.front() == '#') continue;
        if (line.front() == '[') {
            selected = lower(line) == "[wasm]";
            continue;
        }
        const auto eq = line.find('=');
        if (!selected || eq == std::string::npos) continue;
        fields[lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
    }
    if (!dimension(fields["width"], settings.width) || !dimension(fields["height"], settings.height)) {
        error = "system.ini: invalid or missing [WASM] resolution";
        return false;
    }
    if (!fields["boot"].empty()) settings.entry = fields["boot"];
    settings.surfaceCacheBytes = surfaceBudget(fields["surface_cache_size"]);
    settings.sideCut = decimalWord(fields["sidecut"]) != 0;
    settings.debug.enabled = decimalWord(fields["debugmode"]) != 0;
    settings.debug.level = static_cast<std::int32_t>(decimalWord(fields["debuglevel"]));
    const auto charset = lower(fields["charset"]);
    if (charset == "sjis" || charset == "shift_jis" || charset == "shift-jis" || charset == "cp932") {
        settings.charset = ScriptCharset::cp932;
    } else if (charset.empty() || charset == "utf-8" || charset == "utf8") {
        settings.charset = ScriptCharset::utf8;
    } else {
        error = "system.ini: unsupported script charset: " + fields["charset"];
        return false;
    }
    trace("config", "boot", settings.entry);
    // Local packages discard both locations before a catalog is opened.
    settings.assets = {fields["asyncify_url"], fields["asyncify_hash_list_url"]};
    trace("config", "width", "WASM", settings.width);
    trace("config", "height", "WASM", settings.height);
    return true;
}
} // namespace artemis
