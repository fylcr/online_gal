#pragma once

#include <artemis/runtime.hpp>
#include <cmath>
#include <cstring>
#include <map>

namespace artemis::slot {

// Each section in a player snapshot has independent byte and entry limits.
constexpr std::size_t maxSection = 8 * 1024 * 1024;
constexpr unsigned maxFields = 1024;
// Bound container overhead independently of the byte size: even an empty
// map or an empty string consumes storage in the player.
struct Budget {
    std::size_t entries = 65536;
    bool claim(std::size_t n, unsigned limit) {
        if (n > limit || n > entries) return false;
        entries -= n;
        return true;
    }
};
struct Writer : Budget {
    std::string bytes;
    bool word(std::uint32_t value) {
        if (maxSection - bytes.size() < 4) return false;
        for (int shift = 0; shift < 32; shift += 8) bytes.push_back(char(value >> shift));
        return true;
    }
    bool endpoint(float value) {
        if (!std::isfinite(value) || value < 0) return false;
        std::uint32_t bits;
        static_assert(sizeof(value) == sizeof(bits));
        std::memcpy(&bits, &value, sizeof(bits));
        return word(bits);
    }
    bool count(std::size_t size, unsigned limit) { return claim(size, limit) && word(size); }
    bool string(std::string_view s, std::size_t limit = maxSection) {
        if (s.size() > limit || !word(s.size()) || s.size() > maxSection - bytes.size()) return false;
        bytes += s;
        return true;
    }
    bool number(double value) {
        std::uint64_t bits;
        static_assert(sizeof(value) == sizeof(bits));
        std::memcpy(&bits, &value, sizeof(bits));
        return std::isfinite(value) && word(bits) && word(bits >> 32);
    }
    bool fields(const Fields& fields) {
        if (!count(fields.size(), maxFields)) return false;
        // Stable order even after loading into a fresh unordered_map.
        const std::map<std::string_view, std::string_view> ordered(fields.begin(), fields.end());
        for (const auto& [key, value] : ordered)
            if (!string(key) || !string(value)) return false;
        return true;
    }
};
struct Reader : Budget {
    std::string_view rest;
    explicit Reader(std::string_view data) : rest(data) {}
    bool word(std::uint32_t& value) {
        if (rest.size() < 4) return false;
        value = 0;
        for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t(std::uint8_t(rest[i])) << (8*i);
        rest.remove_prefix(4);
        return true;
    }
    bool count(std::uint32_t& n, unsigned limit) { return word(n) && claim(n, limit); }
    bool string(std::string& result, std::size_t limit = maxSection) {
        std::uint32_t n;
        if (!word(n) || n > limit || n > rest.size()) return false;
        result.assign(rest.data(), n);
        rest.remove_prefix(n);
        return true;
    }
    bool flag(bool& value) {
        std::uint32_t n;
        if (!word(n) || n > 1) return false;
        value = n != 0;
        return true;
    }
    bool endpoint(float& value) {
        std::uint32_t bits;
        if (!word(bits)) return false;
        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value) && value >= 0;
    }
    bool signedWord(std::int32_t& value) {
        std::uint32_t bits;
        if (!word(bits)) return false;
        std::memcpy(&value, &bits, sizeof(value));
        return true;
    }
    bool number(double& value) {
        std::uint32_t lo, hi;
        if (!word(lo) || !word(hi)) return false;
        const auto bits = (std::uint64_t(hi) << 32) | lo;
        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value);
    }
    bool fields(Fields& fields) {
        std::uint32_t n;
        if (!count(n, maxFields)) return false;
        for (unsigned i = 0; i < n; ++i) {
            std::string key, value;
            if (!string(key) || !string(value) || !fields.emplace(std::move(key), std::move(value)).second)
                return false;
        }
        return true;
    }
};

} // namespace artemis::slot
