#include "script_compat.hpp"

#include "script_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace artemis {
namespace script_detail {
namespace compat {

namespace {

bool isSpaceCh(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int utf8Width(unsigned char c) {
    if ((c & 0x80u) == 0) return 1;
    if ((c & 0xE0u) == 0xC0u) return 2;
    if ((c & 0xF0u) == 0xE0u) return 3;
    if ((c & 0xF8u) == 0xF0u) return 4;
    return 1;
}

bool isHexDigit(char c) { return hexDigit(c) >= 0; }

// Unlike a byte slice, character operations and URL transforms stop at NUL.
std::string_view textPrefix(std::string_view input) {
    return input.substr(0, input.find('\0'));
}

std::size_t nextCharacter(std::string_view text, std::size_t at, ScriptCharset charset) {
    if (charset == ScriptCharset::cp932)
        return at + (at + 1 < text.size() && cp932Pair(text[at], text[at + 1]) ? 2 : 1);
    const auto width = static_cast<std::size_t>(utf8Width(static_cast<unsigned char>(text[at])));
    if (width > text.size() - at) return at + 1;
    for (std::size_t i = 1; i < width; ++i) {
        if ((static_cast<unsigned char>(text[at + i]) & 0xc0u) != 0x80u) return at + 1;
    }
    return at + width;
}

}  // namespace

std::string urlEncode(std::string_view input) {
    constexpr char hex[] = "0123456789ABCDEF";
    input = textPrefix(input);
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

std::string urlDecode(std::string_view input) {
    input = textPrefix(input);
    std::string out;
    out.reserve(input.size());
    while (!input.empty()) {
        const char c = input.front();
        input.remove_prefix(1);
        if (c != '%') {
            out.push_back(c == '+' ? ' ' : c);
            continue;
        }
        // The script decoder parses a two-byte field with base 16, not a
        // strict pair of hex digits. Bound the final field to the input.
        char field[3]{};
        const auto count = input.copy(field, 2);
        input.remove_prefix(count);
        out.push_back(static_cast<char>(std::strtol(field, nullptr, 16)));
    }
    return out;
}

bool cp932Pair(unsigned char lead, unsigned char trail) {
    return ((lead >= 0x81 && lead <= 0x9f) || (lead >= 0xe0 && lead <= 0xfc)) &&
           trail >= 0x40 && trail <= 0xfc && trail != 0x7f;
}

std::size_t characterCount(std::string_view input, ScriptCharset charset) {
    input = textPrefix(input);
    std::size_t count = 0;
    for (std::size_t at = 0; at < input.size(); at = nextCharacter(input, at, charset)) ++count;
    return count;
}

std::string characterSlice(std::string_view input, std::size_t start, std::size_t length, ScriptCharset charset) {
    input = textPrefix(input);
    std::size_t begin = 0;
    for (std::size_t i = 0; i < start && begin < input.size(); ++i) begin = nextCharacter(input, begin, charset);
    auto end = begin;
    for (std::size_t i = 0; i < length && end < input.size(); ++i) end = nextCharacter(input, end, charset);
    return std::string(input.substr(begin, end - begin));
}

const char* skipSpaceAndPercentComment(const char* p, const char* end) {
    while (p < end) {
        if (isSpaceCh(*p)) { ++p; continue; }
        if (*p == '%') {
            while (p < end && *p != '\n' && *p != '\r') ++p;
            continue;
        }
        break;
    }
    return p;
}

bool parseUnsignedDecimal(const char*& p, const char* end, std::uint64_t& out) {
    const char* start = p;
    std::uint64_t v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10u + static_cast<std::uint64_t>(*p - '0');
        ++p;
    }
    if (p == start) {
        p = start;
        return false;
    }
    out = v;
    return true;
}

bool parseNumberLiteral(const char*& p, const char* end, double& out) {
    const char* start = p;
    const char* q = p;
    if (q < end && (*q == '+' || *q == '-')) ++q;
    bool digits = false;
    while (q < end && *q >= '0' && *q <= '9') { ++q; digits = true; }
    if (q < end && *q == '.') {
        ++q;
        while (q < end && *q >= '0' && *q <= '9') { ++q; digits = true; }
    }
    if (!digits) { p = start; return false; }
    if (q < end && (*q == 'e' || *q == 'E')) {
        const char* e = q + 1;
        if (e < end && (*e == '+' || *e == '-')) ++e;
        if (e < end && *e >= '0' && *e <= '9') {
            while (e < end && *e >= '0' && *e <= '9') ++e;
            q = e;
        }
    }
    std::string lit(start, q);
    out = std::strtod(lit.c_str(), nullptr);
    p = q;
    return true;
}

bool nextTableEntry(const std::uint16_t* table, std::uint32_t count,
                    std::uint16_t& outEntry, std::uint32_t& outIndex) {
    if (!table || count > 254u) return false;
    std::uint32_t idx = count;
    for (;;) {
        if (idx >= 255u) return false;
        ++idx;
        const std::uint16_t v = table[idx];
        if (v == 0) continue;
        outEntry = v;
        outIndex = idx;
        return true;
    }
}

// --- 494 set_length_and_clamp_end ---
std::int64_t setLengthAndClampEnd(std::int64_t requested, std::int64_t field04,
                                  std::int64_t field08, std::int64_t field2c,
                                  std::int64_t& out70, std::int64_t& out78,
                                  std::int64_t& out68) {
    out70 = requested;
    out78 = field2c - field04;
    std::int64_t v = field08;
    if (requested != 0) {
        const std::int64_t span = static_cast<std::int64_t>(
            static_cast<std::int32_t>(field08) - static_cast<std::int32_t>(field04));
        if (span > requested) {
            v = static_cast<std::int64_t>(static_cast<std::int32_t>(field04) +
                                          static_cast<std::int32_t>(requested));
        }
    }
    out68 = v;
    return v;
}

const void* pushLStringInternedPointerAndPop(lua_State* L, const char* data, std::size_t len) {
    if (!L) return nullptr;
    if (lua_checkstack(L, 1) == 0) return nullptr;
    lua_pushlstring(L, data ? data : "", len);
    const void* interned = lua_topointer(L, -1);
    lua_pop(L, 1);
    return interned;
}

void RegistryTableIterator::reset() {
    if (L) {
        if (tableRef != LUA_NOREF && tableRef >= 0) luaL_unref(L, LUA_REGISTRYINDEX, tableRef);
        if (keyRef != LUA_NOREF && keyRef >= 0) luaL_unref(L, LUA_REGISTRYINDEX, keyRef);
    }
    tableRef = LUA_NOREF;
    keyRef = LUA_NOREF;
    L = nullptr;
}

void registryTableIteratorInit(lua_State* L, int registryKey, RegistryTableIterator& it) {
    it.reset();
    if (!L) return;
    lua_pushinteger(L, static_cast<lua_Integer>(registryKey));
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_pushnil(L);
    if (lua_next(L, -2) == 0) {
        lua_pop(L, 1);
        return;
    }
    // stack: table, key, value
    lua_pop(L, 1);  // drop value, keep table, key
    it.keyRef = luaL_ref(L, LUA_REGISTRYINDEX);    // pops key
    it.tableRef = luaL_ref(L, LUA_REGISTRYINDEX);  // pops table
    it.L = L;
}

bool registryTableIteratorNext(RegistryTableIterator& it, int& keyRefOut, int& valueRefOut) {
    if (!it.valid()) return false;
    lua_State* L = it.L;
    const int base = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, it.tableRef);
    lua_rawgeti(L, LUA_REGISTRYINDEX, it.keyRef);
    if (lua_next(L, -2) == 0) {
        lua_settop(L, base);
        it.reset();
        return false;
    }
    // stack: table, nextKey, value
    lua_pushvalue(L, -2);
    const int newKeyRef = luaL_ref(L, LUA_REGISTRYINDEX);  // pops key copy
    const int valueRef = luaL_ref(L, LUA_REGISTRYINDEX);   // pops value
    if (it.keyRef >= 0) luaL_unref(L, LUA_REGISTRYINDEX, it.keyRef);
    it.keyRef = newKeyRef;
    lua_settop(L, base);
    keyRefOut = newKeyRef;
    valueRefOut = valueRef;
    return true;
}

ScanStatus scanBalancedParentheses(const std::string& text, std::size_t& cursor,
                                   std::size_t end, std::size_t* closedAt) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* p = base + std::min(cursor, limit);
    const char* pend = base + limit;
    int depth = 0;
    bool opened = false;
    while (p < pend) {
        const char c = *p;
        if (c == '(') { ++depth; opened = true; ++p; continue; }
        if (c == ')') {
            ++p;
            if (depth > 0) --depth;
            if (opened && depth == 0) {
                cursor = static_cast<std::size_t>(p - base);
                if (closedAt) *closedAt = cursor;
                return ScanStatus::Ok;
            }
            continue;
        }
        if (c == '\\') {
            ++p;
            if (p >= pend) break;
            const char e = *p;
            if (e == '(' || e == ')' || e == '\\' || e == '[' || e == ']' || e == '{' || e == '}' ||
                e == '<' || e == '>' || e == '%') {
                ++p;
                continue;
            }
            if (e >= '0' && e <= '7') {
                int n = 0;
                while (p < pend && n < 3 && *p >= '0' && *p <= '7') { ++p; ++n; }
                continue;
            }
            ++p;
            continue;
        }
        ++p;
    }
    cursor = static_cast<std::size_t>(p - base);
    return ScanStatus::Error;
}

TokenStep scanScriptTokenStepImpl(const std::string& text, std::size_t& cursor, std::size_t end) {
    TokenStep step;
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = skipSpaceAndPercentComment(base + std::min(cursor, limit), pend);
    if (p >= pend) {
        cursor = static_cast<std::size_t>(p - base);
        return step;
    }
    step.begin = static_cast<std::size_t>(p - base);
    step.valid = true;
    const char c = *p;
    std::size_t next = step.begin;
    if (c == '(') {
        step.kind = TokenStep::Kind::Paren;
        const ScanStatus st = scanBalancedParentheses(text, next, limit);
        if (st != ScanStatus::Ok) step.valid = false;
    } else if (c == '{') {
        step.kind = TokenStep::Kind::Brace;
        const ScanStatus st = scanScriptBlockToMatchingBrace(text, next, limit);
        if (st != ScanStatus::Ok) step.valid = false;
    } else if (c == '[') {
        step.kind = TokenStep::Kind::Bracket;
        int depth = 0;
        const char* q = p;
        bool closed = false;
        while (q < pend) {
            if (*q == '[') ++depth;
            else if (*q == ']') {
                --depth;
                ++q;
                if (depth == 0) { closed = true; break; }
                continue;
            }
            ++q;
        }
        next = static_cast<std::size_t>(q - base);
        if (!closed) step.valid = false;
    } else if (c == '<') {
        step.kind = TokenStep::Kind::Angle;
        const ScanStatus st = scanHexDigitsExpectGt(text, next, limit);
        if (st != ScanStatus::Ok) step.valid = false;
    } else if (c == '/') {
        step.kind = TokenStep::Kind::Slash;
        const char* q = p + 1;
        while (q < pend && !isSpaceCh(*q) && *q != '(' && *q != ')' && *q != '{' && *q != '}' &&
               *q != '[' && *q != ']' && *q != '<' && *q != '>' && *q != '%') {
            ++q;
        }
        next = static_cast<std::size_t>(q - base);
    } else {
        step.kind = TokenStep::Kind::Plain;
        const char* q = p;
        while (q < pend && !isSpaceCh(*q) && *q != '(' && *q != ')' && *q != '{' && *q != '}' &&
               *q != '[' && *q != ']' && *q != '<' && *q != '>' && *q != '%') {
            ++q;
        }
        if (q == p) ++q;
        next = static_cast<std::size_t>(q - base);
    }
    step.end = next;
    cursor = next;
    return step;
}

bool scanScriptTokenStep(const std::string& text, std::size_t& cursor, std::size_t end,
                         TokenStep& out) {
    out = scanScriptTokenStepImpl(text, cursor, end);
    return out.valid;
}

bool scanNextTagScriptSpan(const std::string& text, std::size_t& cursor, std::size_t end,
                           TagScriptSpan& out) {
    out = TagScriptSpan{};
    const std::size_t limit = std::min(end, text.size());
    const std::size_t before = cursor;
    TokenStep step;
    if (!scanScriptTokenStep(text, cursor, limit, step)) {
        cursor = before;
        return false;
    }
    out.begin = step.begin;
    out.end = step.end;
    out.valid = true;
    switch (step.kind) {
        case TokenStep::Kind::Paren: out.open = '('; break;
        case TokenStep::Kind::Brace: out.open = '{'; break;
        case TokenStep::Kind::Bracket: out.open = '['; break;
        default: out.open = 0; break;
    }
    return true;
}

ScanStatus scanHexDigitsExpectGt(const std::string& text, std::size_t& cursor,
                                 std::size_t end) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    if (cursor >= limit) return ScanStatus::Error;
    const char* p = base + cursor + 1;
    for (;;) {
        p = skipSpaceAndPercentComment(p, pend);
        if (p >= pend) {
            cursor = static_cast<std::size_t>(p - base);
            return ScanStatus::Ok;
        }
        if (isHexDigit(*p)) { ++p; continue; }
        if (*p == '>') {
            ++p;
            cursor = static_cast<std::size_t>(p - base);
            return ScanStatus::Ok;
        }
        cursor = static_cast<std::size_t>(p - base);
        return ScanStatus::Error;
    }
}

ScanStatus scanScriptBlockToMatchingBrace(const std::string& text, std::size_t& cursor,
                                          std::size_t end) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = base + std::min(cursor, limit);
    int depth = 0;
    bool opened = false;
    while (p < pend) {
        const char c = *p;
        if (c == '{') { ++depth; opened = true; ++p; continue; }
        if (c == '}') {
            ++p;
            if (depth > 0) --depth;
            if (opened && depth == 0) {
                cursor = static_cast<std::size_t>(p - base);
                return ScanStatus::Ok;
            }
            continue;
        }
        if (c == '(') {
            std::size_t sub = static_cast<std::size_t>(p - base);
            if (scanBalancedParentheses(text, sub, limit) != ScanStatus::Ok) {
                cursor = sub;
                return ScanStatus::Error;
            }
            p = base + sub;
            continue;
        }
        if (c == '<') {
            std::size_t sub = static_cast<std::size_t>(p - base);
            if (scanHexDigitsExpectGt(text, sub, limit) != ScanStatus::Ok) {
                cursor = sub;
                return ScanStatus::Error;
            }
            p = base + sub;
            continue;
        }
        if (c == '%') {
            while (p < pend && *p != '\n' && *p != '\r') ++p;
            continue;
        }
        ++p;
    }
    cursor = static_cast<std::size_t>(p - base);
    return ScanStatus::Error;
}

namespace {

// Keep token identity separate from precedence. A second byte of '=', '&'
// or '|' selects a two-byte operator or fails as a pair (e.g. *= is not *).
enum class Operator : std::uint32_t {
    None = 0, Multiply = 4, Divide = 8, Modulo = 16, Add = 32, Subtract = 64,
    Less = 512, Greater = 1024, LessEqual = 2048, GreaterEqual = 4096,
    Equal = 8192, NotEqual = 16384, And = 262144, Or = 524288
};

Operator readOperator(char a, char b) {
    if (b == '&') return a == '&' ? Operator::And : Operator::None;
    if (b == '|') return a == '|' ? Operator::Or : Operator::None;
    if (b == '=') {
        switch (a) {
            case '<': return Operator::LessEqual;
            case '>': return Operator::GreaterEqual;
            case '=': return Operator::Equal;
            case '!': return Operator::NotEqual;
            default: return Operator::None;
        }
    }
    switch (a) {
        case '*': return Operator::Multiply;
        case '/': return Operator::Divide;
        case '%': return Operator::Modulo;
        case '+': return Operator::Add;
        case '-': return Operator::Subtract;
        case '<': return Operator::Less;
        case '>': return Operator::Greater;
        default: return Operator::None;
    }
}

int precedence(Operator op) {
    switch (op) {
        case Operator::Or: return 1;
        case Operator::And: return 2;
        case Operator::Equal: case Operator::NotEqual: return 3;
        case Operator::Less: case Operator::Greater:
        case Operator::LessEqual: case Operator::GreaterEqual: return 4;
        case Operator::Add: case Operator::Subtract: return 5;
        case Operator::Multiply: case Operator::Divide: case Operator::Modulo: return 6;
        default: return 0;
    }
}

struct NumericExpression {
    const char* p;
    const char* end;

    void spaces() {
        while (p < end && isSpaceCh(*p)) ++p;
    }

    bool primary(double& value, unsigned depth) {
        if (depth > 64) return false;
        spaces();
        if (p == end) return false;
        if (*p == '(') {
            ++p;
            if (!binary(value, 1, depth + 1)) return false;
            return p < end && *p++ == ')';
        }
        if (*p == '+' || *p == '-') {
            const bool negative = *p++ == '-';
            if (!primary(value, depth + 1)) return false;
            if (negative) value = -value;
            return true;
        }
        if (end - p >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            p += 2;
            const auto* digits = p;
            value = 0;
            while (p < end && isHexDigit(*p)) value = value * 16 + hexDigit(*p++);
            return p != digits && std::isfinite(value);
        }
        return parseNumberLiteral(p, end, value) && std::isfinite(value);
    }

    bool binary(double& lhs, int minPrecedence, unsigned depth) {
        if (!primary(lhs, depth)) return false;
        for (;;) {
            spaces();
            if (p == end) return true;
            const auto op = readOperator(*p, end - p > 1 ? p[1] : '\0');
            const int prec = precedence(op);
            if (prec < minPrecedence) return true;
            p += op >= Operator::LessEqual ? 2 : 1;
            double rhs;
            if (!binary(rhs, prec + 1, depth + 1)) return false;
            switch (op) {
                case Operator::Multiply: lhs *= rhs; break;
                case Operator::Divide:
                    if (!rhs) return false;
                    lhs /= rhs;
                    break;
                case Operator::Modulo:
                    if (!rhs) return false;
                    lhs = std::fmod(lhs, rhs);
                    break;
                case Operator::Add: lhs += rhs; break;
                case Operator::Subtract: lhs -= rhs; break;
                case Operator::Less: lhs = lhs < rhs; break;
                case Operator::Greater: lhs = lhs > rhs; break;
                case Operator::LessEqual: lhs = lhs <= rhs; break;
                case Operator::GreaterEqual: lhs = lhs >= rhs; break;
                case Operator::Equal: lhs = lhs == rhs; break;
                case Operator::NotEqual: lhs = lhs != rhs; break;
                case Operator::And: lhs = lhs != 0 && rhs != 0; break;
                case Operator::Or: lhs = lhs != 0 || rhs != 0; break;
                default: return false;
            }
            if (!std::isfinite(lhs)) return false;
        }
    }
};
} // namespace

bool evaluateNumericExpression(const std::string& text, double& result) {
    // Do not reinterpret ordinary Lua expressions, including Lua's own
    // comparisons. Only the C-style operators require the IET evaluator.
    if (text.find("&&") == std::string::npos && text.find("||") == std::string::npos &&
        text.find("!=") == std::string::npos) return false;
    NumericExpression input{text.data(), text.data() + text.size()};
    return input.binary(result, 1, 0) && input.p == input.end;
}

std::uint32_t parseUniHexOrLookupTrie(
    std::string_view token,
    const std::function<std::uint32_t(std::string_view)>& trieLookup) {
    auto tryHexSequence = [&](std::size_t start, std::size_t minDigits, std::size_t maxDigits) -> std::uint32_t {
        if (token.size() < start + minDigits) return 0;
        std::uint32_t value = 0;
        std::size_t count = 0;
        while (start + count < token.size() && count < maxDigits) {
            const int d = hexDigit(token[start + count]);
            if (d < 0) break;
            value = (value << 4) | static_cast<std::uint32_t>(d);
            ++count;
        }
        if (count < minDigits) return 0;
        const std::size_t next = start + count;
        if (next == token.size()) return value;
        if (token[next] == '.') return value | 0x80000000u;
        return 0;
    };
    if (token.size() >= 2 && token[0] == 'u') {
        if (token.size() >= 3 && token[1] == 'n' && token[2] == 'i') {
            const std::uint32_t v = tryHexSequence(3, 4, 4);
            if (v != 0) return v;
        } else {
            const std::uint32_t v = tryHexSequence(1, 4, 6);
            if (v != 0) return v;
        }
    }
    std::size_t stop = 0;
    while (stop < token.size() && token[stop] != '.' && token[stop] != '\0') ++stop;
    const std::uint32_t v = trieLookup ? trieLookup(token.substr(0, stop)) : 0u;
    if (stop < token.size() && token[stop] == '.') return v | 0x80000000u;
    return v;
}

std::int32_t CachedStringIntTable::parseCachedInt(const std::string& raw) {
    // The radix check precedes whitespace/sign processing. The original
    // unsigned conversion has a 32-bit limit (including overflow handling).
    const bool hex = raw.size() >= 2 && raw[0] == '0' && (raw[1] == 'x' || raw[1] == 'X');
    return static_cast<std::int32_t>(std::strtoul(raw.c_str(), nullptr, hex ? 16 : 10));
}

std::int32_t CachedStringIntTable::get(const std::string& key) {
    auto it = nodes_.find(key);
    if (it == nodes_.end()) return 0;
    Node& node = it->second;
    if (!node.parsed) {
        node.cached = parseCachedInt(node.raw);
        node.parsed = true;
    }
    return node.cached;
}

void CachedStringIntTable::put(const std::string& key, const std::string& raw) {
    Node n;
    n.raw = raw;
    nodes_[key] = std::move(n);
}

int parseTypedScriptValueArray(const std::string& text, std::size_t& cursor, std::size_t end,
                               const std::vector<TypedValueSlot>& slots,
                               std::vector<std::string>& outValues) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = base + std::min(cursor, limit);
    std::vector<std::string> values;
    for (const TypedValueSlot& slot : slots) {
        p = skipSpaceAndPercentComment(p, pend);
        if (p >= pend) { cursor = static_cast<std::size_t>(p - base); return 3; }
        switch (slot.type) {
            case ScriptValueType::Boolean: {
                if (pend - p >= 4 && std::strncmp(p, "true", 4) == 0) { values.emplace_back("true"); p += 4; }
                else if (pend - p >= 5 && std::strncmp(p, "false", 5) == 0) { values.emplace_back("false"); p += 5; }
                else {
                    double v = 0.0;
                    if (!parseNumberLiteral(p, pend, v)) { cursor = static_cast<std::size_t>(p - base); return 3; }
                    values.emplace_back(v != 0.0 ? "true" : "false");
                }
                break;
            }
            case ScriptValueType::Integer:
            case ScriptValueType::Fixed: {
                double v = 0.0;
                if (!parseNumberLiteral(p, pend, v)) { cursor = static_cast<std::size_t>(p - base); return 3; }
                if (slot.type == ScriptValueType::Integer) {
                    values.emplace_back(std::to_string(static_cast<long long>(v)));
                } else {
                    const std::int32_t fixed = static_cast<std::int32_t>(std::llround(v * 65536.0));
                    values.emplace_back(std::to_string(fixed));
                }
                break;
            }
            case ScriptValueType::String: {
                std::string s;
                if (p < pend && *p == '"') {
                    ++p;
                    while (p < pend && *p != '"') {
                        if (*p == '\\' && p + 1 < pend) { ++p; s.push_back(*p++); continue; }
                        s.push_back(*p++);
                    }
                    if (p < pend && *p == '"') ++p;
                } else {
                    while (p < pend && !isSpaceCh(*p) && *p != ',' && *p != ';') s.push_back(*p++);
                }
                if (s.empty() && p >= pend) { cursor = static_cast<std::size_t>(p - base); return 3; }
                values.push_back(std::move(s));
                break;
            }
            case ScriptValueType::NumberList: {
                std::vector<double> nums;
                std::size_t cur = static_cast<std::size_t>(p - base);
                const int count = parseDelimitedNumberList(text, cur, limit, &nums, 4);
                if (count < 0) { cursor = static_cast<std::size_t>(p - base); return 3; }
                p = base + cur;
                std::string joined;
                for (std::size_t i = 0; i < nums.size() && i < 4; ++i) {
                    if (!joined.empty()) joined.push_back(',');
                    joined += std::to_string(nums[i]);
                }
                values.push_back(std::move(joined));
                break;
            }
        }
    }
    cursor = static_cast<std::size_t>(p - base);
    outValues = std::move(values);
    return 0;
}

int parseDelimitedNumberList(const std::string& text, std::size_t& cursor, std::size_t end,
                             std::vector<double>* out, std::size_t capacity) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = base + std::min(cursor, limit);
    if (p >= pend) {
        cursor = static_cast<std::size_t>(p - base);
        return 0;
    }
    const char c = *p;
    if (c == '[' || c == '{') {
        const char close = c == '[' ? ']' : '}';
        ++p;
        int count = 0;
        for (;;) {
            p = skipSpaceAndPercentComment(p, pend);
            if (p >= pend) break;
            if (*p == close) { ++p; break; }
            double v = 0.0;
            const char* before = p;
            if (!parseNumberLiteral(p, pend, v)) { p = before; break; }
            if (out && static_cast<std::size_t>(count) < capacity) out->push_back(v);
            ++count;
        }
        cursor = static_cast<std::size_t>(p - base);
        return count;
    }
    double v = 0.0;
    const char* before = p;
    if (!parseNumberLiteral(p, pend, v)) {
        cursor = static_cast<std::size_t>(before - base);
        return p >= pend ? 0 : -1;
    }
    if (out) out->push_back(v);
    cursor = static_cast<std::size_t>(p - base);
    return 1;
}

int parseNumberListAfterWhitespace(const std::string& text, std::size_t& cursor,
                                   std::size_t end, std::vector<double>* out,
                                   std::size_t capacity) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = skipSpaceAndPercentComment(base + std::min(cursor, limit), pend);
    cursor = static_cast<std::size_t>(p - base);
    return parseDelimitedNumberList(text, cursor, limit, out, capacity);
}

int parseFixedPointNumberListToI16(const std::string& text, std::size_t& cursor,
                                   std::size_t end, std::size_t capacity,
                                   std::vector<std::int16_t>* out) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = skipSpaceAndPercentComment(base + std::min(cursor, limit), pend);
    if (p >= pend) {
        cursor = static_cast<std::size_t>(p - base);
        return 0;
    }
    auto pushFixed = [&](double v, int count) {
        const std::int32_t fixed = static_cast<std::int32_t>(std::llround(v * 65536.0));
        const std::int16_t high = static_cast<std::int16_t>(fixed >> 16);
        if (out && static_cast<std::size_t>(count) < capacity) out->push_back(high);
    };
    const char c = *p;
    if (c == '[' || c == '{') {
        const char close = c == '[' ? ']' : '}';
        ++p;
        int count = 0;
        for (;;) {
            p = skipSpaceAndPercentComment(p, pend);
            if (p >= pend) break;
            if (*p == close) { ++p; break; }
            double v = 0.0;
            const char* before = p;
            if (!parseNumberLiteral(p, pend, v)) { p = before; break; }
            pushFixed(v, count);
            ++count;
        }
        cursor = static_cast<std::size_t>(p - base);
        return count;
    }
    double v = 0.0;
    const char* before = p;
    if (!parseNumberLiteral(p, pend, v)) {
        cursor = static_cast<std::size_t>(before - base);
        return p >= pend ? 0 : -1;
    }
    pushFixed(v, 0);
    cursor = static_cast<std::size_t>(p - base);
    return 1;
}

std::int32_t parseDecimalWithOptionalHashRadix(const std::string& text, std::size_t& cursor) {
    const char* base = text.data();
    const char* pend = base + text.size();
    const char* p = skipSpaceAndPercentComment(base + std::min(cursor, text.size()), pend);
    std::uint64_t firstVal = 0;
    if (!parseUnsignedDecimal(p, pend, firstVal)) {
        cursor = static_cast<std::size_t>(p - base);
        return 0;
    }
    std::int32_t result = static_cast<std::int32_t>(firstVal);
    if (p < pend && *p == '#') {
        const int radix = static_cast<int>(firstVal);
        ++p;
        if (radix >= 2 && radix <= 36) {
            std::uint64_t v = 0;
            bool any = false;
            while (p < pend) {
                const char ch = *p;
                int d = -1;
                if (ch >= '0' && ch <= '9') d = ch - '0';
                else if (ch >= 'a' && ch <= 'z') d = ch - 'a' + 10;
                else if (ch >= 'A' && ch <= 'Z') d = ch - 'A' + 10;
                if (d < 0 || d >= radix) break;
                v = v * static_cast<std::uint64_t>(radix) + static_cast<std::uint64_t>(d);
                any = true;
                ++p;
            }
            if (any) result = static_cast<std::int32_t>(v);
        }
    }
    cursor = static_cast<std::size_t>(p - base);
    return result;
}

bool scanTokenStream(TokenStreamState& state, const char* end,
                     const std::vector<TokenTableEntry>& table12,
                     const std::vector<TokenTableEntry>& table24, bool resetColumnOnSpace,
                     bool bumpLineOnNewline) {
    if (!state.cursor) return state.consumed;
    const char* p = state.cursor;
    while (p < end) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == 0) break;
        bool matched = false;
        for (const auto& entry : table12) {
            if (!entry.text || entry.length == 0) continue;
            if (static_cast<std::size_t>(end - p) < entry.length) continue;
            if (std::memcmp(p, entry.text, entry.length) == 0) {
                p += entry.length;
                matched = true;
                state.consumed = true;
                break;
            }
        }
        if (!matched) {
            for (const auto& entry : table24) {
                if (!entry.text || entry.length == 0) continue;
                if (static_cast<std::size_t>(end - p) < entry.length) continue;
                if (std::memcmp(p, entry.text, entry.length) == 0) {
                    p += entry.length;
                    matched = true;
                    state.consumed = true;
                    break;
                }
            }
        }
        if (!matched) break;
        if (c == ' ') {
            if (resetColumnOnSpace) state.column = 0;
        } else if (c == '\n') {
            if (bumpLineOnNewline) ++state.line;
        }
    }
    state.cursor = p;
    return state.consumed;
}

std::vector<std::uint8_t>& KeyCacheTree::node(const std::string& key) {
    ++hits_;
    return nodes_[key];
}

bool parseValueWithKeyCache(const std::string& text, std::size_t& cursor, std::size_t end,
                            KeyCacheTree& tree, std::string* outValue, bool* sawEquals) {
    const std::size_t limit = std::min(end, text.size());
    const char* base = text.data();
    const char* pend = base + limit;
    const char* p = base + std::min(cursor, limit);
    std::string key;
    while (p < pend && *p != '=' && *p != '"' && *p != ']' && *p != '\n' && *p != '\r') {
        key.push_back(*p++);
    }
    while (!key.empty() && isSpaceCh(key.back())) key.pop_back();
    std::size_t k = 0;
    while (k < key.size() && isSpaceCh(key[k])) ++k;
    if (k > 0) key.erase(0, k);
    if (p >= pend && key.empty()) return false;
    auto& slot = tree.node(key);
    std::string value;
    if (p < pend && *p == '=') {
        if (sawEquals) *sawEquals = true;
        ++p;
        while (p < pend && (*p == ' ' || *p == '\t')) ++p;
    }
    if (p < pend && *p == '"') {
        ++p;
        while (p < pend && *p != '"') {
            if (*p == '\\' && p + 1 < pend) { ++p; value.push_back(*p++); continue; }
            value.push_back(*p++);
        }
        if (p < pend && *p == '"') ++p;
    } else if (p < pend && *p == ']') {
        // closing bracket: value stays empty
    } else {
        while (p < pend && !isSpaceCh(*p) && *p != '\n' && *p != '\r') value.push_back(*p++);
    }
    slot.assign(value.begin(), value.end());
    if (outValue) *outValue = value;
    cursor = static_cast<std::size_t>(p - base);
    return true;
}

void readTextStreamLines(const std::string& text,
                         const std::function<void(const std::string&)>& onLine,
                         int* outLineCount) {
    int lines = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && onLine) onLine(line);
        ++lines;
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (outLineCount) *outLineCount = lines;
}

std::string formatNat64FromDottedQuad(const std::string& input) {
    unsigned octets[4] = {0, 0, 0, 0};
    const char* p = input.c_str();
    for (int i = 0; i < 4; ++i) {
        if (*p < '0' || *p > '9') return std::string();
        unsigned v = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10u + static_cast<unsigned>(*p - '0');
            if (v > 0xffu) return std::string();
            ++p;
            ++digits;
        }
        if (digits == 0) return std::string();
        octets[i] = v;
        if (i < 3) {
            if (*p != '.') return std::string();
            ++p;
        }
    }
    if (*p != '\0' && *p != '\n' && *p != '\r') return std::string();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "64:ff9b::%02x%02x:%02x%02x",
                  octets[0], octets[1], octets[2], octets[3]);
    return std::string(buf);
}

std::vector<std::string> splitStringIntoVector(const std::string& input,
                                               const std::string& match,
                                               char delimiter, int mode) {
    std::vector<std::string> out;
    std::string current;
    std::size_t i = 0;
    const bool keepEmpty = (mode & 1) != 0;
    while (i < input.size()) {
        if (!match.empty() && input.compare(i, match.size(), match) == 0) {
            if (keepEmpty || !current.empty()) out.push_back(current);
            current.clear();
            i += match.size();
            continue;
        }
        if (delimiter != 0 && input[i] == delimiter) {
            if (keepEmpty || !current.empty()) out.push_back(current);
            current.clear();
            ++i;
            continue;
        }
        current.push_back(input[i++]);
    }
    if (keepEmpty || !current.empty()) out.push_back(current);
    return out;
}

int parseAndAppendPackedRecords(const std::uint8_t* data, std::size_t size,
                                std::vector<PackedRecord>& out) {
    if (!data || size < 5) return 8;
    const std::uint8_t flags = data[3];
    const std::size_t count = data[4];
    auto widthFor = [&](int bit) -> std::size_t {
        switch ((flags >> bit) & 0x3u) {
            case 0: return 1;
            case 1: return 2;
            default: return 4;
        }
    };
    const std::size_t w0 = widthFor(0);
    const std::size_t w1 = widthFor(2);
    const std::size_t w2 = widthFor(4);
    auto readLe = [](const std::uint8_t* p, std::size_t w) -> std::int32_t {
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < w; ++i) v |= static_cast<std::uint32_t>(p[i]) << (8u * i);
        if (w == 1) return static_cast<std::int8_t>(v & 0xffu);
        if (w == 2) return static_cast<std::int16_t>(v & 0xffffu);
        return static_cast<std::int32_t>(v);
    };
    std::size_t pos = 5;
    for (std::size_t i = 0; i < count; ++i) {
        if (pos + w0 + w1 + w2 + 1 > size) return 8;
        PackedRecord rec;
        rec.a = readLe(data + pos, w0); pos += w0;
        rec.b = readLe(data + pos, w1); pos += w1;
        rec.c = readLe(data + pos, w2); pos += w2;
        const std::size_t textLen = data[pos++];
        if (pos + textLen > size) return 8;
        rec.text.assign(reinterpret_cast<const char*>(data + pos), textLen);
        pos += textLen;
        rec.id = static_cast<std::int32_t>(i);
        out.push_back(std::move(rec));
    }
    return 0;
}

std::string assignEncodingAwarePrefix(const std::string& src, int encodingMode) {
    std::size_t firstNonWs = std::string::npos;
    for (std::size_t i = 0; i < src.size();) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (c == 0) break;
        if (c < 0x80 && isSpaceCh(static_cast<char>(c))) {
            i += 1;
            continue;
        }
        firstNonWs = i;
        break;
    }
    if (firstNonWs == std::string::npos) return std::string();
    std::size_t lastAsciiTokenStart = std::string::npos;
    std::size_t tokenStart = std::string::npos;
    for (std::size_t i = firstNonWs; i < src.size();) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (c == 0) break;
        const bool ascii = c < 0x80;
        if (ascii && !isSpaceCh(static_cast<char>(c))) {
            if (tokenStart == std::string::npos) tokenStart = i;
            lastAsciiTokenStart = tokenStart;
            i += 1;
            continue;
        }
        tokenStart = std::string::npos;
        if (ascii) { i += 1; continue; }
        std::size_t w = 1;
        if (encodingMode == 1) w = static_cast<std::size_t>(utf8Width(c));
        else if (encodingMode == 2) w = 2;
        i += std::max<std::size_t>(1, w);
    }
    if (lastAsciiTokenStart != std::string::npos) {
        return src.substr(firstNonWs, lastAsciiTokenStart - firstNonWs);
    }
    return src.substr(firstNonWs);
}

int findStride12Entry(const std::vector<Stride12Entry>& table, const std::string& key,
                      std::uint8_t* outFlag, std::int64_t* outValue) {
    for (const Stride12Entry& entry : table) {
        if (entry.name && key == entry.name) {
            if (outFlag) *outFlag = entry.kindByte ? 1 : 2;
            if (outValue) *outValue = entry.value;
            return 0;
        }
    }
    return 6;
}

std::uint16_t lookupCharsetRange(CharsetLookup& lookup, const std::string& name) {
    auto it = lookup.registry.find(name);
    if (it == lookup.registry.end()) return 0;
    const std::uint16_t rangeStart = it->second;
    if (lookup.jsCharsetProbe && lookup.jsCharsetProbe(rangeStart, rangeStart)) return 0;
    return rangeStart;
}

void assignVariantCopy(VariantSlot& dst, const VariantSlot& src, int mode) {
    if (mode == 4) {
        dst.typeName = "void";
        dst.payload = nullptr;
        dst.tail = 0;
        return;
    }
    if (mode <= 1) {
        dst = src;
        return;
    }
    if (mode == 3) {
        if (dst.typeName && std::strcmp(dst.typeName, "target") == 0) {
            dst.payload = src.payload;
        } else {
            dst.payload = nullptr;
        }
        return;
    }
    // mode 2: no-op
}

VariantToggleResult applyVariantOperation(int mode, bool sourceResolved, std::uint8_t byte44,
                                          std::uint8_t currentFlag60, bool slotSet) {
    VariantToggleResult result;
    if (mode == 0) {
        if (sourceResolved) {
            result.wroteFlag = true;
            result.flag60 = static_cast<std::uint8_t>(byte44 ^ 1u);
        }
        return result;
    }
    if (mode == 1) {
        if (slotSet) result.clearedSlot = true;
        return result;
    }
    (void)currentFlag60;
    return result;
}

const char* luaRuntimeErrorMessage() { return "lua runtime error"; }

bool parseAfmFontMetrics(const std::string& text, AfmFontMetrics& out) {
    std::istringstream stream(text);
    std::string line;
    bool first = true;
    bool sawHeader = false;
    bool sawFooter = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string keyword;
        if (!(ls >> keyword)) continue;
        if (first) {
            first = false;
            if (keyword != "StartFontMetrics") return false;
            sawHeader = true;
            continue;
        }
        if (keyword == "EndFontMetrics") { sawFooter = true; break; }
        if (keyword == "FontName") { ls >> out.family; }
        else if (keyword == "FullName") { std::getline(ls, out.fullName); if (!out.fullName.empty() && out.fullName[0] == ' ') out.fullName.erase(0, 1); }
        else if (keyword == "Ascender") { ls >> out.ascender; }
        else if (keyword == "Descender") { ls >> out.descender; }
        else if (keyword == "CapHeight") { ls >> out.capHeight; }
        else if (keyword == "XHeight") { ls >> out.xHeight; }
        else if (keyword == "C") {
            AfmCharMetric metric;
            int w = 0;
            ls >> metric.code;
            std::string token;
            while (ls >> token) {
                if (token == "WX") { ls >> w; metric.width = static_cast<double>(w); }
                else if (token == "N" && metric.name.empty()) { ls >> metric.name; }
                else if (token == ";" ) break;
            }
            out.chars.push_back(std::move(metric));
        } else if (keyword == "K") {
            AfmKerningPair pair;
            ls >> pair.left >> pair.right >> pair.x;
            if (ls >> pair.y) {}
            out.kern.push_back(pair);
        }
    }
    return sawHeader && (sawFooter || !out.chars.empty());
}

namespace {
int luaErrorGuard(lua_State* L) {
    const char* msg = lua_tostring(L, 1);
    lua_pushstring(L, msg ? msg : "(error object is not a string)");
    return 1;
}
}  // namespace

int luaPcallWithGuard(lua_State* L, int nargs, int nresults, bool insertGuard) {
    if (!L) return -1;
    if (!insertGuard) return lua_pcall(L, nargs, nresults, 0);
    const int f = lua_gettop(L) - nargs;  // index of the function to call
    lua_pushcclosure(L, luaErrorGuard, 0);
    lua_insert(L, f);  // move guard below function and args
    const int rc = lua_pcall(L, nargs, nresults, f);
    lua_remove(L, f);  // drop the guard, leaving results/error object
    return rc;
}

int invokeRegistryHandlerWithStringAndCode(lua_State* L, int registryKey, const std::string& arg,
                                           int code, bool hasCode) {
    if (!L) return -1;
    const int base = lua_gettop(L);
    lua_pushinteger(L, static_cast<lua_Integer>(registryKey));
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_isfunction(L, -1)) {
        lua_settop(L, base);
        return -2;
    }
    lua_pushlstring(L, arg.data(), arg.size());
    if (hasCode) lua_pushinteger(L, static_cast<lua_Integer>(code));
    else lua_pushnil(L);
    const int rc = lua_pcall(L, 2, 0, 0);
    lua_settop(L, base);
    return rc;
}

std::string normalizeLuaChunkSource(const std::string& source) {
    if (!source.empty() && source[0] == '@') return source.substr(1);
    return source;
}

}  // namespace compat
}  // namespace script_detail
}  // namespace artemis
