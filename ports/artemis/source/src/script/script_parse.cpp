#include "script_internal.hpp"
#include "script_compat.hpp"
#include <artemis/presentation.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <zlib.h>

namespace artemis {
namespace script_detail {

namespace {

std::uint32_t rd32(const std::string& s, std::size_t& p) {
    if (s.size() - p < 4) return 0;
    std::uint32_t v = static_cast<unsigned char>(s[p]) |
                      (static_cast<unsigned char>(s[p + 1]) << 8) |
                      (static_cast<unsigned char>(s[p + 2]) << 16) |
                      (static_cast<std::uint32_t>(static_cast<unsigned char>(s[p + 3])) << 24);
    p += 4;
    return v;
}

// ASB strings have a length prefix and a separate mandatory terminator.
bool readString(const std::string& data, std::size_t& pos, std::string& result) {
    if (data.size() - pos < 4) return false;
    const auto n = rd32(data, pos);
    if (n >= data.size() - pos || data[pos + n] != '\0') return false;
    result.assign(data, pos, n);
    pos += n + 1;
    return true;
}

std::string luaQuote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c < 32 || c >= 127) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\%03u", static_cast<unsigned>(c));
            out += buf;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out += "\"";
    return out;
}

bool isNumberLiteral(const std::string& v) {
    if (v.empty()) return false;
    char* end = nullptr;
    std::strtod(v.c_str(), &end);
    return end && *end == '\0';
}

struct RawIet {
    enum class Kind { Tag, Lua, If, Loop, Label } kind = Kind::Tag;
    std::string name;
    Fields args;
    std::string luaSource;
    std::string label;
    int line = -1;
    std::vector<RawIet> kids;
    std::vector<RawIet> elseKids;
};

void addRaw(std::vector<RawIet>& out, RawIet&& n) { out.push_back(std::move(n)); }

// The section is the command and each decimal key names a positional
// argument. Keep the table local to one parse, including debug reloads.
std::map<std::string, Fields> lineTagKeys(const Bytes& bytes) {
    std::map<std::string, Fields> result;
    std::string section;
    std::string row;
    auto trim = [](std::string s) {
        const auto first = s.find_first_not_of(" \t\r");
        if (first == std::string::npos) return std::string{};
        return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
    };
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    while (std::getline(input, row)) {
        if (row.compare(0, 3, "\xef\xbb\xbf") == 0) row.erase(0, 3);
        row = trim(row);
        if (row.empty() || row[0] == ';') continue;
        if (row[0] == '[') {
            const auto end = row.find(']');
            section = end == std::string::npos ? "" : row.substr(1, end - 1);
            continue;
        }
        const auto split = row.find('=');
        if (section.empty() || split == std::string::npos) continue;
        auto value = trim(row.substr(split + 1));
        if (!value.empty()) result[section][trim(row.substr(0, split))] = std::move(value);
    }
    return result;
}

// IET uses an escape prefix, not C string escapes. ASCII delimiters cannot
// split UTF-8, but a CP932 trail byte can look like a backslash, @, [ or ].
struct IetSource {
    const std::string& text;
    const std::map<std::string, Fields>& lineKeys;
    ScriptCharset charset;
    std::vector<int> unmappedLines;
    std::size_t pos = 0;
    int line = 1;
    bool lineHead = true;
    bool implicitLines = true;
    char prefix = '*';

    char peek() const { return text[pos]; } // text[size()] is the NUL sentinel

    char take() {
        const char c = text[pos++];
        if (c == '\n') {
            ++line;
            lineHead = true;
        } else if (c != '\r' && c != '\t') {
            lineHead = false;
        }
        return c;
    }

    bool skip(bool spaces, bool newlines) {
        const auto start = pos;
        while (peek()) {
            if (peek() == '\t' || peek() == '\r' || (spaces && peek() == ' ') ||
                (newlines && peek() == '\n')) {
                take();
            } else if (peek() == ';' || text.compare(pos, 2, "//") == 0) {
                while (peek() && peek() != '\n') take();
            } else if (text.compare(pos, 2, "/*") == 0) {
                take();
                take();
                while (peek() && text.compare(pos, 2, "*/") != 0) take();
                if (peek()) { take(); take(); }
            } else break;
        }
        return pos != start;
    }

    void appendCharacter(std::string& out) {
        const auto lead = static_cast<unsigned char>(take());
        out.push_back(static_cast<char>(lead));
        if (charset == ScriptCharset::cp932 && compat::cp932Pair(lead, peek())) out.push_back(take());
    }

    std::string scan(std::string_view delimiters, bool comments) {
        std::string value;
        while (peek() && delimiters.find(peek()) == std::string_view::npos) {
            if (comments && skip(false, false)) break;
            if (peek() == '\\') {
                take();
                if (!peek()) break;
            }
            appendCharacter(value);
        }
        return value;
    }

    bool attributes(Fields& args) {
        unsigned positional = 0;
        for (;;) {
            skip(true, true);
            if (!peek()) return false;
            if (peek() == ']') { take(); return true; }
            if (peek() == '/') { take(); continue; }
            auto key = scan(" \n=]", true);
            if (key.empty()) return false;
            skip(true, true);
            if (peek() != '=') {
                args[std::to_string(positional++)] = std::move(key);
                continue;
            }
            take();
            skip(true, true);
            if (peek() == '"') {
                take();
                args[key] = scan("\"", false);
                if (!peek()) return false;
                take();
            } else {
                args[key] = scan(" \n]", true);
            }
        }
    }

    bool lineTag(RawIet& node) {
        if (peek() == prefix) take();
        skip(true, false);
        node.name = scan(" \n", true);
        skip(true, false);
        const auto section = lineKeys.find(node.name);
        bool mapped = true;
        for (unsigned index = 0; peek() && peek() != '\n' && peek() != '\r'; ++index) {
            auto value = scan(",\r\n", false);
            const auto number = std::to_string(index);
            if (section == lineKeys.end() || !section->second.count(number)) mapped = false;
            else if (mapped) node.args[section->second.at(number)] = std::move(value);
            if (peek() != ',') break;
            take();
        }
        // Dispatch follows consumption of the terminator: LF advances the
        // parser's line counter, whereas CR (including CRLF) and EOF do not.
        if (peek() == '\n' || peek() == '\r') take();
        if (!mapped) unmappedLines.push_back(line);
        return mapped && !node.name.empty();
    }

    bool beginsLineTag() const {
        const char c = peek();
        return lineHead && (c == prefix || (implicitLines &&
            ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '&')));
    }

    std::string printData() {
        std::string data;
        bool leading = true;
        while (peek() && peek() != '\n' && peek() != '[' && peek() != '@') {
            if (skip(false, false)) continue;
            if (peek() == '\\') {
                take();
                if (!peek()) break;
            } else if (leading && peek() == ' ') {
                take();
                continue;
            }
            leading = false;
            appendCharacter(data);
        }
        return data;
    }

    void configureLines(const Fields& args) {
        const auto allow = args.find("allow"), mark = args.find("prefix");
        prefix = '*';
        implicitLines = allow != args.end() && std::atoi(allow->second.c_str()) != 0;
        if (implicitLines && mark != args.end() && !mark->second.empty()) {
            prefix = mark->second.front();
            implicitLines = false;
        }
    }
};

bool parseIetNodes(IetSource& src, std::vector<RawIet>& out, const std::string& stop,
                   RawIet& branch, unsigned depth = 0) {
    if (depth > 128) return false;
    const auto& text = src.text;
    const auto& i = src.pos;
    while (src.peek()) {
        src.skip(false, true);
        if (!src.peek()) break;
        RawIet n;
        n.line = src.line;
        if (src.peek() == '@') {
            n.name = src.take();
        } else if (src.peek() == '[') {
            src.take();
            src.skip(true, false);
            n.name = src.scan(" \n]", true);
            if (!n.name.empty() && n.name.back() == '/') n.name.pop_back();
            if (!src.attributes(n.args)) return false;
            if (n.name.empty()) continue;
        } else if (src.beginsLineTag()) {
            const bool label = src.peek() == '*';
            if (!src.lineTag(n)) {
                // An incomplete parameter map discards the entire line, not
                // just the missing parameter, and never executes its suffix.
                artemis::trace("script", "line-tag-ignored", n.name, n.line);
                continue;
            }
            if (label) {
                n.kind = RawIet::Kind::Label;
                n.label = std::move(n.name);
                addRaw(out, std::move(n));
                continue;
            }
        } else {
            auto data = src.printData();
            if (data.empty()) continue;
            n.name = "print";
            n.args.emplace("data", std::move(data));
        }
        if (n.name == "&linetag") {
            src.configureLines(n.args);
            continue;
        }
        if (!stop.empty() && n.name == "/" + stop && n.args.empty()) return true;
        if (n.name == "else" || n.name == "elseif") {
            if (stop != "if") return false;
            branch = std::move(n);
            return true;
        }
        if (n.name == "lua" || n.name == "LUA") {
            // Lua blocks close with a case-insensitive [/lua] tag; skip
            // optional spaces before ']' as in other tag closers.
            std::size_t end = std::string::npos;
            std::size_t closeLen = 0;
            for (std::size_t k = i; k + 6 <= text.size(); ++k) {
                if (text[k] != '[' || text[k + 1] != '/') continue;
                std::size_t m = k + 2;
                static const char kLua[] = "lua";
                std::size_t n = 0;
                while (n < 3 && m + n < text.size() &&
                       std::tolower(static_cast<unsigned char>(text[m + n])) == kLua[n]) ++n;
                if (n != 3) continue;
                m += 3;
                while (m < text.size() && std::isspace(static_cast<unsigned char>(text[m]))) ++m;
                if (m < text.size() && text[m] == ']') {
                    end = k;
                    closeLen = m + 1 - k;
                    break;
                }
            }
            if (end == std::string::npos) return false;
            n.kind = RawIet::Kind::Lua;
            n.luaSource = text.substr(i, end - i);
            while (i < end + closeLen) src.take();
        } else if (n.name == "loop" || n.name == "if") {
            n.kind = n.name == "if" ? RawIet::Kind::If : RawIet::Kind::Loop;
            unsigned level = depth + 1;
            RawIet next;
            if (!parseIetNodes(src, n.kids, n.name, next, level)) return false;
            auto* arm = &n;
            while (next.name == "elseif") {
                next.kind = RawIet::Kind::If;
                next.name = "if";
                arm->elseKids.push_back(std::move(next));
                arm = &arm->elseKids.back();
                next = {};
                if (!parseIetNodes(src, arm->kids, "if", next, ++level)) return false;
            }
            if (next.name == "else") {
                next = {};
                if (!parseIetNodes(src, arm->elseKids, "if", next, level) || !next.name.empty())
                    return false;
            }
        }
        addRaw(out, std::move(n));
    }
    return stop.empty();
}

void compileIet(const std::vector<RawIet>& nodes, IetFile& file) {
    for (const RawIet& n : nodes) {
        if (n.kind == RawIet::Kind::Label) {
            file.labels[n.label] = file.code.size();
        } else if (n.kind == RawIet::Kind::Lua) {
            IetInstr in;
            in.op = IetInstr::Op::Lua;
            in.luaSource = n.luaSource;
            file.code.push_back(std::move(in));
        } else if (n.kind == RawIet::Kind::Loop) {
            // Both the condition and back edge are scheduled instructions. A
            // non-yielding loop therefore cannot escape the per-frame budget.
            const auto start = file.code.size();
            IetInstr test;
            test.op = IetInstr::Op::JumpIfFalse;
            test.name = n.name;
            test.args = n.args;
            if (test.args.empty()) test.args["estimate"] = "1";
            file.code.push_back(std::move(test));
            compileIet(n.kids, file);
            IetInstr back;
            back.op = IetInstr::Op::Jump;
            back.target = start;
            file.code.push_back(std::move(back));
            file.code[start].target = file.code.size();
        } else if (n.kind == RawIet::Kind::If) {
            IetInstr jif;
            jif.op = IetInstr::Op::JumpIfFalse;
            jif.name = "if";
            jif.args = n.args;
            std::size_t jifIndex = file.code.size();
            file.code.push_back(jif);
            compileIet(n.kids, file);
            if (!n.elseKids.empty()) {
                IetInstr jmp;
                jmp.op = IetInstr::Op::Jump;
                std::size_t jmpIndex = file.code.size();
                file.code.push_back(jmp);
                file.code[jifIndex].target = file.code.size();
                compileIet(n.elseKids, file);
                file.code[jmpIndex].target = file.code.size();
            } else {
                file.code[jifIndex].target = file.code.size();
            }
        } else {
            IetInstr in;
            in.op = IetInstr::Op::Tag;
            in.line = n.line;
            in.name = n.name;
            in.args = n.args;
            file.code.push_back(std::move(in));
        }
    }
}

} // namespace

std::string ScriptImpl::resolvePath(const std::string& in) const {
    std::string p = in;
    if (p.empty()) return p;
    std::size_t start = 0;
    if (p.size() >= 2 && p[0] == '.' && (p[1] == '/' || p[1] == '\\')) start = 2;
    p = p.substr(start);
    if (!p.empty() && p[0] == ':') {
        std::size_t slash = p.find_first_of("/\\", 1);
        std::string key = slash == std::string::npos ? p.substr(1) : p.substr(1, slash - 1);
        auto it = magicPaths_.find(key);
        if (it != magicPaths_.end()) {
            std::string base = it->second;
            for (char& c : base) if (c == '\\') c = '/';
            while (!base.empty() && base.back() == '/') base.pop_back();
            std::string rest = slash == std::string::npos ? std::string() : p.substr(slash + 1);
            for (char& c : rest) if (c == '\\') c = '/';
            p = rest.empty() ? base : base + "/" + rest;
        }
    }
    for (char& c : p) if (c == '\\') c = '/';
    while (p.size() > 2 && p[0] == '.' && p[1] == '/') p = p.substr(2);
    return p;
}

bool ScriptImpl::readResource(const std::string& path, Bytes& out, bool log) {
    std::string r = resolvePath(path);
    std::vector<std::string> cands;
    auto add = [&](std::string c) {
        if (c.empty()) return;
        if (std::find(cands.begin(), cands.end(), c) == cands.end()) cands.push_back(c);
    };
    add(path);
    add(r);
    if (!path.empty() && path[0] == '/') add(path.substr(1));
    if (!r.empty() && r[0] == '/') add(r.substr(1));
    std::string err;
    for (const std::string& c : cands) {
        std::string e;
        if (host_.files().read(c, out, e)) return true;
        if (err.empty()) err = e;
    }
    if (log) trace("read-failed", path, 0);
    lastError_ = err.empty() ? ("read failed: " + path) : err;
    return false;
}

bool ScriptImpl::existsResource(const std::string& path) {
    std::string r = resolvePath(path);
    std::vector<std::string> cands;
    auto add = [&](std::string c) {
        if (c.empty()) return;
        if (std::find(cands.begin(), cands.end(), c) == cands.end()) cands.push_back(c);
    };
    add(path);
    add(r);
    if (!path.empty() && path[0] == '/') add(path.substr(1));
    if (!r.empty() && r[0] == '/') add(r.substr(1));
    for (const std::string& c : cands) {
        if (host_.files().exists(c)) return true;
    }
    for (const std::string& c : cands) {
        Bytes tmp;
        std::string e;
        if (host_.files().read(c, tmp, e)) return true;
    }
    return false;
}

bool ScriptImpl::loadAsbFile(const std::string& path, const Bytes& bytes, std::shared_ptr<AsbFile>& out) {
    if (bytes.size() < 9 || std::memcmp(bytes.data(), "ASB\0", 4) != 0) {
        trace("asb-bad-magic", path, static_cast<std::int64_t>(bytes.size()));
        return false;
    }
    std::string s(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::size_t p = 4;
    ++p; // header flag byte
    std::uint32_t count = rd32(s, p);
    auto f = std::make_shared<AsbFile>();
    auto invalid = [&]() {
        lastError_ = "invalid ASB: " + path + " at byte " + std::to_string(p);
        trace("asb-invalid", path, p);
        return false;
    };
    if (count > (s.size() - p) / 9) return invalid();
    for (std::uint32_t n = 0; n < count; ++n) {
        if (s.size() - p < 4) return invalid();
        const auto type = rd32(s, p);
        std::string name;
        if (!readString(s, p, name) || name.empty()) return invalid();
        if (type == 1) {
            f->labels[name] = f->tags.size();
            continue;
        }
        if (type != 0 || s.size() - p < 8) return invalid();
        const auto line = static_cast<std::int32_t>(rd32(s, p));
        const auto argc = rd32(s, p);
        if (argc > (s.size() - p) / 10) return invalid();
        AsbTag tag{std::move(name), {}, line};
        for (std::uint32_t a = 0; a < argc; ++a) {
            std::string k, v;
            if (!readString(s, p, k) || !readString(s, p, v)) return invalid();
            tag.args[std::move(k)] = std::move(v);
        }
        f->tags.push_back(std::move(tag));
    }
    if (p != s.size()) return invalid();
    out = f;
    trace("asb-loaded", path, static_cast<std::int64_t>(f->tags.size()));
    return true;
}

bool ScriptImpl::loadIetFile(const std::string& path, const Bytes& bytes, std::shared_ptr<IetFile>& out) {
    std::string text(bytes.begin(), bytes.end());
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text = text.substr(3);
    }
    const std::size_t nul = text.find('\0');
    if (nul != std::string::npos) text.resize(nul);
    Bytes config;
    const bool configured = host_.files().exists("tag.ini");
    if (configured && !readResource("tag.ini", config)) return false;
    const auto keys = lineTagKeys(config);
    IetSource src{text, keys, charset_, {}};
    std::vector<RawIet> raw;
    RawIet branch;
    if (!parseIetNodes(src, raw, "", branch)) {
        lastError_ = "invalid script syntax or nesting in " + path + ":" + std::to_string(src.line);
        return false;
    }
    auto f = std::make_shared<IetFile>();
    compileIet(raw, *f);
    // Deliver in parse order, before the new runner is on the stack. The
    // filter can run Lua, so use the loaded file's name, not the caller's.
    if (!src.unmappedLines.empty()) {
        std::string warning = configured
            ? "スクリプト内にラインタグを見つけましたが、タグ設定ファイルに該当のタグの設定が見つからないか、不足しているため、無視されます。"
            : "スクリプト内にラインタグを見つけましたが、タグ設定ファイルが見つからないため、無視されます。";
        // This diagnostic originates in the UTF-8 engine, unlike file text.
        if (debug_.accepts(1) && !convertText(warning, TextTarget::script)) return false;
        for (const int line : src.unmappedLines) {
            if (debug_.accepts(1)) debugPrint(1, line, warning, path);
            if (!fatal_.empty()) return false;
        }
    }
    out = f;
    trace("iet-loaded", path, static_cast<std::int64_t>(f->code.size()));
    return true;
}

bool ScriptImpl::saveVars(const std::string& slot, std::string* err, bool withMessages) {
    if (withMessages && slot == systemSlot) {
        if (err) *err = "message state exceeds save limits";
        return false;
    }
    const auto kind = withMessages ? Snapshot::game :
        slot == systemSlot ? Snapshot::globals : Snapshot::variables;
    std::string out;
    if (!encodeSnapshot(kind, out, err)) return false;
    Bytes data(out.begin(), out.end());
    std::string e;
    bool ok = host_.files().save(slot, data, e);
    if (!ok && err) *err = e;
    if (ok && slot == systemSlot) globalsDirty_ = false;
    trace("var-save", slot, static_cast<std::int64_t>(vars_.size()));
    return ok;
}

bool ScriptImpl::encodeSnapshot(Snapshot kind, std::string& out, std::string* err) {
    const bool memory = kind == Snapshot::memory;
    const bool withMessages = memory || kind == Snapshot::game;
    const bool withClicks = memory && std::any_of(stack_.begin(), stack_.end(),
        [](const Runner& frame) { return frame.suspendedClick.has_value(); });
    out = memory ? (withClicks ? "ACM2" : "ACM1") : withMessages ? "ACS4" : "ACS1";
    auto append = [&](std::uint32_t word) {
        for (unsigned b = 0; b < 32; b += 8) out.push_back(static_cast<char>(word >> b));
    };
    if (withMessages) {
        std::string section;
        if (memory) {
            if (!encodeFrames(section, withClicks)) {
                if (err) *err = "cannot snapshot current script frames";
                return false;
            }
            append(section.size());
            out += section;
        }
        if (!host_.messageSlots().saveMessages(section)) {
            if (err) *err = "message state exceeds save limits";
            return false;
        }
        append(section.size());
        out += section;
        if (!listeners_.save(section)) {
            if (err) *err = "listener state exceeds save limits";
            return false;
        }
        append(section.size());
        out += section;
        artemis::slot::Presentation records;
        host_.capture(records);
        if (!records.encode(section)) {
            if (err) *err = "presentation exceeds save limits";
            return false;
        }
        append(section.size());
        out += section;
    }
    for (const auto& [key, value] : vars_) {
        if ((key.rfind("g.", 0) == 0) != (kind == Snapshot::globals)) continue;
        append(key.size());
        out += key;
        append(value.size());
        out += value;
    }
    append(crc32_z(0, reinterpret_cast<const Bytef*>(out.data()), out.size()));
    return true;
}

bool ScriptImpl::loadVars(const std::string& slot, std::string* err, bool withMessages) {
    Bytes data;
    std::string e;
    if (!host_.files().restore(slot, data, e)) {
        if (err) *err = e;
        trace("var-load-failed", slot, 0);
        return false;
    }
    const auto kind = slot == systemSlot ? Snapshot::globals :
        withMessages ? Snapshot::game : Snapshot::variables;
    if (!restoreSnapshot(kind, std::string(data.begin(), data.end()), err)) {
        trace("var-load-invalid", slot, data.size());
        return false;
    }
    trace("var-load", slot, static_cast<std::int64_t>(vars_.size()));
    return true;
}

bool ScriptImpl::restoreSnapshot(Snapshot kind, const std::string& s, std::string* err) {
    const bool memory = kind == Snapshot::memory;
    const bool globals = kind == Snapshot::globals;
    auto badSave = [&]() {
        if (err) *err = "corrupt or unsupported save data";
        return false;
    };
    const bool withClicks = s.compare(0, 4, "ACM2") == 0;
    if (memory != (withClicks || s.compare(0, 4, "ACM1") == 0)) return badSave();
    const bool hasPresentation = memory || !s.compare(0, 4, "ACS4");
    const bool hasListeners = hasPresentation || !s.compare(0, 4, "ACS3");
    const bool extended = hasListeners || !s.compare(0, 4, "ACS2");
    if (s.size() < 8 || (extended ? globals : s.compare(0, 4, "ACS1") != 0))
        return badSave();
    const auto end = s.size() - 4;
    std::size_t checksum = end;
    if (rd32(s, checksum) != crc32_z(0, reinterpret_cast<const Bytef*>(s.data()), end)) return badSave();
    std::size_t p = 4;
    auto section = [&](std::string_view& result) {
        if (end - p < 4) return false;
        const auto size = rd32(s, p);
        if (!size || size > end - p) return false;
        result = std::string_view(s).substr(p, size);
        p += size;
        return true;
    };
    std::vector<Runner> restored;
    std::string_view frames, messages, bindings;
    if (memory && (!section(frames) || !decodeFrames(frames, restored, withClicks))) return badSave();
    ScriptListeners next;
    if (extended && !section(messages)) return badSave();
    if (hasListeners && (!section(bindings) || !next.restore(bindings))) return badSave();
    artemis::slot::Presentation records;
    std::string_view presentation;
    if (hasPresentation && (!section(presentation) || !records.decode(presentation))) return badSave();
    Fields nv;
    while (p < end) {
        if (end - p < 8) return badSave();
        const auto kl = rd32(s, p);
        if (!kl || kl > end - p - 4) return badSave();
        auto k = s.substr(p, kl); p += kl;
        const auto vl = rd32(s, p);
        if (vl > end - p || (globals != (k.rfind("g.", 0) == 0))) return badSave();
        if (!nv.emplace(std::move(k), s.substr(p, vl)).second) return badSave();
        p += vl;
    }
    // Never replace progress/settings from a newer session with a slot's older globals.
    for (const auto& [key, value] : vars_) {
        if ((key.rfind("g.", 0) == 0) != globals) nv[key] = value;
    }
    // Keep borrowed bytes and the new resource leases local until every
    // section is ready. Legacy slots do not own the new tables.
    if (extended && (memory || kind == Snapshot::game)) {
        // Validate all serialized state before resolving any assets. A bad
        // message section must not start a download or touch the audio device.
        auto messagePlan = host_.messageSlots().prepareMessages(messages);
        if (!messagePlan) return badSave();
        auto plan = hasPresentation ? host_.prepare(records) : nullptr;
        if (hasPresentation && !plan) {
            if (err) *err = "unable to restore presentation";
            return false;
        }
        if (plan && !plan->publish()) return badSave();
        messagePlan->publish(); // Already decoded; no I/O or callbacks.
        if (hasListeners) listeners_ = std::move(next);
    }
    vars_.swap(nv);
    if (globals) globalsDirty_ = false;
    if (memory) replaceFrames(std::move(restored));
    return true;
}

std::string ScriptImpl::getVar(const std::string& name, bool* found) const {
    if (name == "s.savepath") {
        if (found) *found = true;
        return "save";
    }
    if (const auto locals = activeLocals()) {
        const auto item = locals->find(name);
        if (item != locals->end()) {
            if (found) *found = true;
            return item->second;
        }
    }
    auto it = vars_.find(name);
    if (it == vars_.end()) {
        if (found) *found = false;
        return {};
    }
    if (found) *found = true;
    return it->second;
}

void ScriptImpl::setVar(const std::string& name, const std::string& value) {
    auto [it, inserted] = vars_.try_emplace(name, value);
    if (!inserted && it->second == value) return;
    if (!inserted) it->second = value;
    if (name.rfind("g.", 0) == 0) globalsDirty_ = true;
}

std::string ScriptImpl::expandDollar(const std::string& s, bool forCondition) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '$' && i + 1 < s.size()) {
            std::size_t j = i + 1;
            if (s[j] == '{') {
                ++j;
                std::size_t k = j;
                while (k < s.size() && s[k] != '}') ++k;
                if (k < s.size()) {
                    std::string nm = s.substr(j, k - j);
                    bool found = false;
                    std::string v = getVar(nm, &found);
                    if (forCondition) {
                        if (!found) out += "0";
                        else if (isNumberLiteral(v)) out += v;
                        else if (v == "true" || v == "false") out += v;
                        else out += luaQuote(v);
                    } else out += v;
                    i = k + 1;
                    continue;
                }
            }
            while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) ||
                                    s[j] == '_' || s[j] == '.')) ++j;
            if (j > i + 1) {
                std::string nm = s.substr(i + 1, j - i - 1);
                bool found = false;
                std::string v = getVar(nm, &found);
                if (forCondition) {
                    if (!found) out += "0";
                    else if (isNumberLiteral(v)) out += v;
                    else if (v == "true" || v == "false") out += v;
                    else out += luaQuote(v);
                } else {
                    out += found ? v : "";
                }
                i = j;
                continue;
            }
        }
        out.push_back(s[i++]);
    }
    return out;
}

} // namespace script_detail
} // namespace artemis
