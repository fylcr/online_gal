#include "script_internal.hpp"
#include "script_compat.hpp"
#include "../host/wall_clock.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <sstream>
#include <zlib.h>

namespace artemis {
namespace script_detail {

namespace {

struct DepthGuard {
    int& d;
    explicit DepthGuard(int& v) : d(v) { ++d; }
    ~DepthGuard() { --d; }
};

std::string getArg(const Fields& a, const char* k) {
    auto it = a.find(k);
    return it == a.end() ? std::string() : it->second;
}

bool hasArg(const Fields& a, const char* k) {
    return a.find(k) != a.end();
}

double argNum(const Fields& a, const char* k, double fb = 0.0) {
    auto it = a.find(k);
    if (it == a.end()) return fb;
    char* end = nullptr;
    double v = std::strtod(it->second.c_str(), &end);
    return end == it->second.c_str() ? fb : v;
}

// These keys compare as complete byte strings, not prefixes. For example
// the line width and the widest line are separate queries on the active layer.
bool messageQuery(std::string_view system) {
    return system == "get_message_layer_width" || system == "get_message_layer_height" ||
           system == "get_message_layer_line_width" || system == "get_message_layer_indent_nest" ||
           system == "get_backlog_size";
}

// File query switches test presence and exact string inequality with "0".
// In particular "00" and "false" are enabled, unlike a numeric flag.
bool fileSwitch(const Fields& args, const char* name) {
    const auto it = args.find(name);
    return it != args.end() && it->second != "0";
}

bool fileChecksum(Resources& files, const std::string& path, const Fields& args,
                  std::string& value, std::string& error) {
    constexpr std::size_t block = 1u << 20;
    std::uint32_t crc = 0;
    Bytes bytes;
    if (auto input = files.openLooseStream(path, error)) {
        bytes.resize(std::min<std::uint64_t>(block, input->remaining()));
        while (input->remaining()) {
            const auto n = std::min<std::uint64_t>(bytes.size(), input->remaining());
            if (!input->readBytes(bytes.data(), n)) {
                error = "file_crc: short read: " + path;
                return false;
            }
            crc = crc32_z(crc, bytes.data(), n);
        }
    } else {
        if (!error.empty()) return false;
        // Failure to open writes an empty string. A successfully opened
        // empty file still reaches the formatter and returns zero.
        if (!files.exists(path)) {
            value.clear();
            return true;
        }
        if (!files.read(path, bytes, error)) return false;
        crc = crc32_z(0, bytes.data(), bytes.size());
    }
    char digits[8];
    const auto end = std::to_chars(digits, digits + sizeof digits, crc, 16).ptr;
    if (fileSwitch(args, "caps"))
        for (auto p = digits; p != end; ++p)
            if (*p >= 'a' && *p <= 'f') *p -= 'a' - 'A';
    value = fileSwitch(args, "zerox") ? "0x" : "";
    value.append(digits, end);
    return true;
}

// Each field chooses one spelling for the entire template. For example,
// "MM/M/MM" replaces both pairs and leaves the intervening M literal.
std::string formatFileDate(std::string format, const std::tm& date) {
    if (format.empty()) format = "yyyy/MM/dd hh:mm:ss";
    auto field = [&](const char* wide, const char* narrow, int value, bool year = false) {
        const bool useWide = format.find(wide) != std::string::npos;
        const std::string_view token = useWide ? wide : narrow;
        const int number = year && !useWide ? value % 100 : value;
        auto digits = std::to_string(number);
        const bool padded = year ? !useWide : useWide;
        if (padded && number >= 0 && number < 10) digits.insert(0, 1, '0');
        std::size_t pos = 0;
        while ((pos = format.find(token, pos)) != std::string::npos) {
            format.replace(pos, token.size(), digits);
            pos += digits.size();
        }
    };
    field("yyyy", "yy", date.tm_year + 1900, true);
    field("MM", "M", date.tm_mon + 1);
    field("dd", "d", date.tm_mday);
    field("hh", "h", date.tm_hour);
    field("mm", "m", date.tm_min);
    field("ss", "s", date.tm_sec);
    return format;
}

} // namespace

void ScriptImpl::setPlayback(PlaybackMode& mode, bool active, PlaybackSource source) {
    // An explicit exec writes the status even when entry via a key is disabled.
    // These are separate flags; scripts decide when to leave the other mode.
    if (mode.active == active || (active && !mode.allowed && source == PlaybackSource::input) ||
        exiting_ || !fatal_.empty()) return;
    mode.active = active;
    const bool automatic = &mode == &autoMode_;
    if (automatic) {
        if (active && clickWait_) wait_.startedMs = clockMs_;
        host_.messageSlots().showAutoIcon(active);
    }
    notifyPlayback(automatic ? "automode" : "commandskip", active);
}

void ScriptImpl::setControlSkip(bool active) {
    if (statusControlSkip_ == active || (active && !skipMode_.allowed) || exiting_ || !fatal_.empty()) return;
    statusControlSkip_ = active;
    notifyPlayback("controlskip", active);
}

void ScriptImpl::notifyPlayback(const char* name, bool active) {
    setVar(std::string("s.status.") + name, active ? "1" : "0");
    const auto event = std::string("seton") + name + (active ? "in" : "out");
    trace("playback", event, active);
    auto handler = listeners_.named.find(event);
    if (handler != listeners_.named.end()) deliver(event, handler->second.args);
}

Reply ScriptImpl::autoAdvance() {
    const auto delay = getVar("s.automodewait");
    const double ms = delay.empty() ? 1000.0 : std::max(0.0, std::strtod(delay.c_str(), nullptr));
    if (clockMs_ - wait_.startedMs < ms) return Reply::ok("0");
    for (const auto& channel : syncChannels_) {
        // Auto-advance waits for one-shots, not indefinitely looping effects.
        if (host_.soundInfo(channel).at("playing") == "1") return Reply::ok("0");
    }
    return Reply::ok("1");
}

// The compiled ASB control tags address the instruction vector, not labels.
// #3491 takes the branch for a false estimate, #3587 always takes it. The
// index key includes a leading vertical tab in the original string table.
bool ScriptImpl::branch(const std::string& name, const Fields& args) {
    if (stack_.empty() || stack_.back().kind == Runner::Kind::Commands) return false;
    const auto owner = activeProgram();
    if (name != "\vgoto" && evalCondition(getArg(args, "estimate"))) return true;
    // A condition may call Lua, which can replace the entire script stack.
    if (activeProgram() != owner || yieldRunner_) return fatal_.empty();
    const auto& target = getArg(args, "\vindex");
    std::size_t index = 0;
    const auto end = target.data() + target.size();
    const auto result = std::from_chars(target.data(), end, index);
    auto& r = stack_.back();
    const auto count = r.size();
    if (result.ec != std::errc{} || result.ptr != end || index > count) {
        lastError_ = "invalid script branch index";
        trace("branch-error", name);
        return false;
    }
    r.pos = index;
    trace("branch", name, index);
    return true;
}

bool ScriptImpl::reloadScript(const Fields& args) {
    if (stack_.empty()) return false;
    const auto file = Command{"debugreload", args}.get("file", stack_.back().path);
    const auto key = resolvePath(file);
    const auto label = getArg(args, "label");
    const auto pos = stack_.back().pos;
    const auto owner = activeProgram();
    // Only replace a running frame once the new input has parsed and its
    // destination is known. Other stack frames retain their shared snapshot.
    Bytes data;
    if (!readResource(file, data, true) || data.empty() || activeProgram() != owner) return false;
    Runner next;
    next.path = file;
    if (data.size() >= 4 && std::equal(data.begin(), data.begin() + 4, "ASB\0")) {
        if (!loadAsbFile(file, data, next.asb)) return false;
        next.kind = Runner::Kind::Asb;
    } else {
        if (!loadIetFile(file, data, next.iet)) return false;
    }
    if (!label.empty()) {
        const auto& labels = next.asb ? next.asb->labels : next.iet->labels;
        const auto found = labels.find(label);
        if (found == labels.end()) { lastError_ = "missing reload label: " + label; return false; }
        next.pos = found->second;
        next.label = label;
    } else if (key == resolvePath(stack_.back().path)) {
        if (pos > next.size()) {
            lastError_ = "reload position exceeds script length";
            return false;
        }
        next.pos = pos;
        next.label = stack_.back().label;
    }
    cacheScript(key, next);
    next.restoreStop = stack_.back().restoreStop;
    next.programRevision = stack_.back().programRevision + 1;
    next.reserved = std::move(stack_.back().reserved);
    next.locals = std::move(stack_.back().locals);
    stack_.back() = std::move(next);
    yieldRunner_ = true;
    trace("reload", file, stack_.back().pos);
    return true;
}

bool ScriptImpl::processTag(const std::string& name, const Fields& argsIn,
                            bool fromIet, bool bypassFilter, int line) {
    if (name.empty()) return false;
    if (tagDepth_ > 48) {
        fail("tag/macro nesting limit: " + name);
        trace("tag-depth", name, 0);
        return false;
    }
    DepthGuard guard(tagDepth_);
    trace(bypassFilter ? "queued-tag" : "tag", name, argsIn.size());

    if (!bypassFilter) {
        bool filtered = false;
        callTagFilter(name, argsIn, filtered);
        if (!fatal_.empty()) return false;
        if (filtered) {
            trace("tag-filter", name, 0);
            return true;
        }
    }
    if (name == "tag") {
        // system/adv/func.lua:calltag passes name,key,value,...; empty values
        // (including the last field) are significant. This is not Lua source.
        const auto data = getArg(argsIn, "data");
        auto comma = data.find(',');
        const auto op = data.substr(0, comma);
        if (op.empty()) { lastError_ = "missing nested tag name"; return false; }
        Fields fields;
        while (comma != std::string::npos) {
            const auto start = comma + 1;
            const auto value = data.find(',', start);
            if (value == std::string::npos || value == start) {
                lastError_ = "invalid key/value list for tag: " + op;
                return false;
            }
            comma = data.find(',', value + 1);
            fields[data.substr(start, value - start)] = data.substr(value + 1, comma - (value + 1));
        }
        return processTag(op, fields, fromIet, bypassFilter, line);
    }
    if (name == "\vgoto" || name == "if" || name == "elseif" || name == "loop")
        return branch(name, argsIn);
    if (name == "debugreload") return reloadScript(argsIn);
    if (name == "alreadyread") {
        trackRead_ = Command{name, argsIn}.flag("mode", true);
        if (!trackRead_) {
            setVar("s.alreadyread", "0");
            setVar("s.status.alreadyread", "0");
        }
        return true;
    }
    if (name == "unison") {
        // This Web build looks up five attributes, then constructs an empty
        // response. Only a nonempty response reaches the s.result setter.
        // Never send the attributes to the host or log their values.
        unsigned supplied = 0;
        for (const auto* field : {"file", "server", "appname", "id", "pass"})
            supplied += argsIn.count(field);
        trace("platform-inactive", name, supplied);
        return true;
    }
    // These four names share the original empty WebAssembly function #521.
    // In particular never initiate a purchase or report a trophy to a host.
    if (name == "statusbar" || name == "ime" || name == "purchase" || name == "trophy") {
        trace("platform-inactive", name);
        return true;
    }
    if (name == "macroadd" || name == "macrodel") {
        if (auto file = argsIn.find("file"); file != argsIn.end()) {
            const auto found = std::find(macroFiles_.begin(), macroFiles_.end(), file->second);
            if (name == "macrodel") {
                if (found != macroFiles_.end()) macroFiles_.erase(found);
            } else if (found == macroFiles_.end()) macroFiles_.push_back(file->second);
            return true;
        }
        // Retain named templates separately from the ordered file search.
        const Command definition{name, argsIn};
        const auto id = definition.get("name", definition.get("id"));
        if (id.empty() || id == "macroadd" || id == "macrodel") return false;
        if (name == "macrodel") { macros_.erase(id); return true; }
        auto tag = definition.get("tag", definition.get("command"));
        if (tag.empty() && argsIn.count("function")) tag = "calllua";
        if (tag.empty() && argsIn.count("label")) tag = "call";
        if (tag.empty() || tag == id) return false;
        Fields defaults = argsIn;
        defaults.erase(argsIn.count("name") ? "name" : "id");
        defaults.erase(argsIn.count("tag") ? "tag" : "command");
        macros_[id] = {std::move(tag), std::move(defaults)};
        return true;
    }
    if (auto found = macros_.find(name); found != macros_.end()) {
        auto invocation = found->second;
        for (const auto& [key, value] : argsIn) invocation.args[key] = value;
        return processTag(invocation.name, invocation.args, fromIet, bypassFilter, line);
    }
    if (name == "lydrag") {
        // This is an explicit start, not a setter or a pointer hit test.
        // Only lyprop/creation configure the flag and the drag rectangle.
        const auto id = getArg(argsIn, "id");
        if (id.empty() || id.size() > 512) {
            lastError_ = id.empty() ? "lydrag: missing id" : "layer id too long";
            return false;
        }
        auto request = host_.startLayerDrag(id, mouseX_, mouseY_);
        if (!request) { lastError_ = "no such layer: " + id; return false; }
        if (request->started) {
            pointerKnown_ = true;
            dispatchPointerActions(std::move(request->actions));
        }
        return fatal_.empty();
    }
    // Register callbacks without invoking the event filter. The filter runs
    // when the action fires, with the original attributes, not at registration.
    if (name.rfind("seton", 0) == 0 || name.rfind("delon", 0) == 0) {
        const auto type = name.substr(5);
        const bool add = name[0] == 's';
        const bool pointer = ScriptListeners::pointer(type);
        const auto id = getArg(argsIn, "id");
        if (pointer && !id.empty()) {
            auto attrs = argsIn;
            attrs["type"] = type;
            attrs["mode"] = add ? "init" : "delete";
            return host_.dispatch({"scene.listener", std::move(attrs)}).status == Status::ok;
        }
        if (ScriptListeners::supported(type)) return listeners_.change(type, argsIn, line, add);
    }
    if (name == "automode" || name == "skip") {
        const Command cmd{name, argsIn};
        auto& mode = name == "automode" ? autoMode_ : skipMode_;
        if (name == "automode" && !host_.messageSlots().defineAutoIcon(cmd.get("layer"), argsIn.count("layer"))) {
            lastError_ = "invalid automode layer";
            return false;
        }
        if (name == "automode" && argsIn.count("syncse")) {
            std::istringstream channels(cmd.get("syncse"));
            syncChannels_.clear();
            for (std::string id; std::getline(channels, id, ','); )
                if (!id.empty()) syncChannels_.push_back(std::move(id));
        }
        mode.allowed = cmd.get("allow") != "0";
        if (name == "automode") {
            mode.stopOnClick = cmd.get("stopbyclick") != "0";
            mode.stopOnStop = cmd.get("stopbystop") != "0";
        }
        if (!mode.allowed) {
            // Both status transitions must be visible before the next tag,
            // even if no new key event arrives between disabling and enabling.
            setPlayback(mode, false);
            if (name == "skip") setControlSkip(false);
        }
        return true;
    }
    if (name == "exec") {
        const Command cmd{name, argsIn};
        const auto action = cmd.get("command");
        if (action == "backlog" || action == "hide") {
            auto args = argsIn;
            args.erase("command");
            if (!args.count("mode")) args["mode"] = "toggle";
            const auto result = host_.dispatch({action, std::move(args)});
            if (result.status == Status::error) lastError_ = result.value;
            return result.status == Status::ok;
        }
        if (action == "automode" || action == "skip") {
            auto& mode = action == "automode" ? autoMode_ : skipMode_;
            const bool enter = hasArg(argsIn, "mode") ? cmd.get("mode") != "0" :
                               action == "automode" || !mode.active;
            setPlayback(mode, enter, PlaybackSource::command);
            return fatal_.empty();
        }
    }
    if (name == "keyconfig") {
        if (!hasArg(argsIn, "role")) return false;
        const auto role = decimalWord(getArg(argsIn, "role"));
        KeyBinding binding;
        std::istringstream values(getArg(argsIn, "keys"));
        for (std::string token; std::getline(values, token, ',');) {
            if (token.empty()) continue;
            binding.add(decimalWord(token));
        }
        // Missing roles are inactive, not a request to reinstall defaults.
        // Clear both wheel flags and release the row even for an unknown id.
        keyConfig_.replace(role, std::move(binding));
        return true;
    }
    if (name == "calllua") {
        std::string fn = getArg(argsIn, "function");
        if (fn.empty()) fn = getArg(argsIn, "0");
        if (fn.empty()) {
            trace("calllua-missing", "function", 0);
            return false;
        }
        Fields extra = argsIn;
        extra.erase("function");
        if (!callLuaGlobal(fn, &extra)) {
            if (fromIet && fatal_.empty()) fail("cannot call Lua entry: " + fn);
            return false;
        }
        return true;
    }
    if (name == "lua") {
        std::string src = getArg(argsIn, "source");
        if (src.empty()) src = getArg(argsIn, "data");
        return src.empty() || execLuaChunk(src, "@tag-lua");
    }
    if (name == "jump") {
        std::string file = getArg(argsIn, "file");
        std::string label = getArg(argsIn, "label");
        if (label.empty()) label = getArg(argsIn, "id");
        if (label.empty()) label = getArg(argsIn, "block");
        if (label.empty()) label = "top";
        if (!enterScript(file, label, Transfer::jump)) { fail("jump: " + file + ":" + label); return false; }
        if constexpr (diagnostics::enabled) trace("jump", file + ":" + label, 0);
        return true;
    }
    if (name == "call") {
        std::string file = getArg(argsIn, "file");
        std::string label = getArg(argsIn, "label");
        if (label.empty()) label = getArg(argsIn, "id");
        if (label.empty()) label = "top";
        if (!enterScript(file, label, Transfer::call)) { fail("call: " + file + ":" + label); return false; }
        if constexpr (diagnostics::enabled) trace("call", file + ":" + label, 0);
        return true;
    }
    if (name == "return") {
        if (!stack_.empty()) trace("return", stack_.back().path, 0);
        // Restoring a stopped listener's caller is not an empty-stack return.
        // The stop still gates the runner, but the same Lua callback may
        // replace that caller with a runnable script before it returns.
        leaveScript();
        if (stack_.empty()) yieldRunner_ = true;
        return true;
    }
    if (name == "stop") {
        stopRunner();
        if (autoMode_.stopOnStop) setPlayback(autoMode_, false);
        if (skipMode_.stopOnStop) setPlayback(skipMode_, false);
        return true;
    }
    if (name == "exit") {
        stopRunner();
        exiting_ = true;
        scriptStatus_ = 3;
        trace("exit", "", 0);
        return true;
    }
    if (name == "reset") {
        std::string file = getArg(argsIn, "file");
        std::string label = getArg(argsIn, "label");
        if (file.empty()) file = entry_;
        if (label.empty()) label = "top";
        if (!enterScript(file, label, Transfer::reset)) { fail("reset: " + file + ":" + label); return false; }
        if constexpr (diagnostics::enabled) trace("reset", file + ":" + label, 0);
        return true;
    }
    if (name == "wait") {
        const Command cmd{name, argsIn};
        const auto scenario = cmd.number("scenario");
        const bool textWait = scenario == 1 || scenario == 2;
        std::string query;
        if (cmd.flag("transition") || cmd.flag("tween")) query = "scene.busy";
        else if (textWait) query = "scene.text-busy";
        for (const auto* type : {"se", "video", "voice", "bgm", "sound"}) {
            if (argsIn.count(type) || cmd.get("type") == type || cmd.get("reason") == type)
                query = "media.busy";
        }
        // A show-text wait selects the text predicate before looking up named
        // time. A short time must neither truncate the reveal nor leak into Lua.
        const bool showOnly = query == "scene.text-busy" && scenario == 1 && !argsIn.count("0");
        const double ms = showOnly ? 0. : std::floor(std::max(0., cmd.number("time", cmd.number("0"))));
        // An explicit zero still enters the timed wait. A later clock sample
        // releases it; neither the queue nor Lua should see a synchronous no-op.
        const bool timed = ms > 0 || (query.empty() && (argsIn.count("time") || argsIn.count("0")));
        auto reason = cmd.get("reason", query == "scene.text-busy" ? "scenario" : "wait");
        if (!query.empty()) {
            wait_ = WaitState{};
            wait_.active = yieldRunner_ = true;
            wait_.kind = "condition";
            wait_.condition = {query, argsIn};
            wait_.untilMs = ms ? std::floor(clockMs_) + ms : 0;
            wait_.reason = reason;
            trace("wait", query);
        } else if (timed) setTimeWait(ms, reason);
        else setFrameWait(1, reason);
        // Script waits distinguish input mode 1 from non-interruptible modes 0 and 2.
        wait_.input = cmd.number("input", 1) == 1;
        wait_.timed = timed;
        if (query == "scene.text-busy") wait_.text = scenario == 1 ? WaitState::Text::show : WaitState::Text::clear;
        wait_.sound = cmd.get("se", cmd.get("sound"));
        wait_.video = cmd.get("video");
        scriptStatus_ = wait_.input ? 1 : 4;
        wait_.notifyClick = wait_.input;
        if (wait_.notifyClick) callHandler("onClickWaitIn", nullptr);
        return true;
    }
    if (name == "@") {
        if (trackRead_ && !stack_.empty()) {
            const auto& runner = stack_.back();
            const auto key = "g.read:" + resolvePath(runner.path) + ":" + std::to_string(runner.pos);
            const char* seen = vars_.count(key) ? "1" : "0";
            setVar("s.alreadyread", seen);
            setVar("s.status.alreadyread", seen);
            setVar(key, "1");
        }
        setInputWait(true, "waitClick");
        wait_.notifyClick = true;
        callHandler("onClickWaitIn", nullptr);
        return true;
    }
    if (name == "wt" || name == "wt0") {
        setFrameWait(1, "time");
        return true;
    }
    if (name == "var") {
        std::string vname = getArg(argsIn, "name");
        if (vname.empty()) vname = getArg(argsIn, "0");
        if (vname.empty()) return false;
        std::string sys = getArg(argsIn, "system");
        // Freeze the destination before evaluating data: a Lua expression
        // may replace the active frame or push a nested call.
        const auto local = fileSwitch(argsIn, "writelocal") ? activeLocals() : nullptr;
        const auto assign = [&](const std::string& key, const std::string& value) {
            if (local) (*local)[key] = value;
            else setVar(key, value);
        };
        const auto erase = [&] {
            auto& vars = local ? *local : vars_;
            const auto prefix = vname + ".";
            for (auto it = vars.begin(); it != vars.end();) {
                if (it->first == vname || it->first.rfind(prefix, 0) == 0) {
                    if (!local && it->first.rfind("g.", 0) == 0) globalsDirty_ = true;
                    it = vars.erase(it);
                } else ++it;
            }
        };
        if (sys == "delete") { erase(); return true; }
        if (sys == "random") {
            const auto lower = argsIn.find("min");
            const auto upper = argsIn.find("max");
            if (lower == argsIn.end() && upper == argsIn.end()) {
                assign(vname, std::to_string(nextScriptRandom()));
                return true;
            }
            if (lower == argsIn.end() || upper == argsIn.end()) {
                lastError_ = "random: expected both min and max";
                return false;
            }
            // The inclusive width wraps as a word before signed remainder.
            // Do not swap reversed endpoints or draw a second random word.
            const auto minimum = decimalWord(lower->second);
            const auto width = static_cast<std::int32_t>(decimalWord(upper->second) - minimum + 1u);
            const std::int32_t sample = nextScriptRandom();
            if (width == 0) __builtin_trap(); // WASM integer remainder by zero
            const auto result = minimum + static_cast<std::uint32_t>(sample % width);
            assign(vname, std::to_string(static_cast<std::int32_t>(result)));
            return true;
        }
        if (sys == "var_exist") {
            const auto source = fileSwitch(argsIn, "local") ? activeLocals() : nullptr;
            const auto& vars = source ? *source : vars_;
            assign(vname, vars.count(getArg(argsIn, "target")) ? "1" : "0");
            return true;
        }
        if (sys == "save") {
            return saveVars(vname);
        }
        if (sys == "load") {
            return loadVars(vname);
        }
        if (!sys.empty()) {
            const Frame& fr = host_.frame();
            std::string v;
            if (sys == "os") v = "webassembly";
            else if (sys == "screen_width") v = std::to_string(fr.width > 0 ? fr.width : 1280);
            else if (sys == "screen_height") v = std::to_string(fr.height > 0 ? fr.height : 720);
            else if (sys == "fullscreen") v = host_.dispatch({"fullscreen", {}}).value;
            else if (messageQuery(sys)) {
                const auto result = host_.dispatch({"scene.message", {{"property", sys}}});
                if (result.status != Status::ok) return false;
                v = result.value;
            }
            else if (sys == "url_encode") v = compat::urlEncode(getArg(argsIn, "source"));
            else if (sys == "url_decode") v = compat::urlDecode(getArg(argsIn, "source"));
            else if (sys == "find") {
                const auto at = getArg(argsIn, "source").find(getArg(argsIn, "string"));
                v = at == std::string::npos ? "-1" : std::to_string(at);
            } else if (sys == "length" || sys == "substr") {
                const auto mode = argsIn.find("mode");
                const bool characters = mode != argsIn.end() && mode->second == "1";
                if (mode != argsIn.end() && !characters && mode->second != "0") {
                    lastError_ = sys + ": unsupported mode";
                    return false;
                }
                const auto source = getArg(argsIn, "source");
                if (sys == "length") {
                    v = std::to_string(characters ? compat::characterCount(source, charset_) : source.size());
                } else {
                    const auto start = decimalWord(getArg(argsIn, "position"));
                    const auto count = decimalWord(getArg(argsIn, "length"));
                    // Both modes validate against byte length before walking characters.
                    if ((start | count) > 0x7fffffffu || start > source.size() || count > source.size() - start) {
                        lastError_ = "substr: position or length out of range";
                        return false;
                    }
                    v = characters ? compat::characterSlice(source, start, count, charset_) : source.substr(start, count);
                }
            } else if (sys == "unixtime") {
                v = std::to_string(static_cast<std::int32_t>(wallClockSecondsWord()));
            } else if (sys == "date") {
                const auto input = argsIn.find("unixtime");
                const std::time_t stamp = input == argsIn.end() ? wallClockSecondsWord() : decimalWord(input->second);
                const auto* time = std::localtime(&stamp);
                if (!time) { lastError_ = "cannot convert local date"; return false; }
                assign(vname + ".year", std::to_string(time->tm_year + 1900));
                assign(vname + ".month", std::to_string(time->tm_mon + 1));
                assign(vname + ".day", std::to_string(time->tm_mday));
                assign(vname + ".hour", std::to_string(time->tm_hour));
                assign(vname + ".minute", std::to_string(time->tm_min));
                assign(vname + ".second", std::to_string(time->tm_sec));
            } else if (sys == "get_sound_info") {
                std::optional<std::string> id;
                if (argsIn.count("id")) id = getArg(argsIn, "id");
                for (const auto& [field, value] : host_.soundInfo(id))
                    assign(vname + "." + field, value);
                // This command writes individual fields, not a replacement
                // subtree. In particular a miss writes only .playing.
                return true;
            } else if (sys == "get_layer_info") {
                const auto info = host_.layerInfo(getArg(argsIn, "id"));
                if (!info) return false;
                for (const auto& [field, value] : *info)
                    assign(vname + "." + field, value);
            } else if (sys == "get_message_layer_size") {
                auto id = getArg(argsIn, "id");
                for (const auto* prop : {"left", "top", "width", "height", "alpha", "visible", "xscale", "yscale", "rotate"}) {
                    Reply r = host_.dispatch({"scene.get", {{"id", id}, {"property", prop}}});
                    if (r.status != Status::ok) {
                        erase();
                        return false;
                    }
                    assign(vname + "." + prop, r.value);
                }
            } else if (sys == "file_exists" || sys == "file_exist") {
                auto path = resolvePath(getArg(argsIn, "file"));
                const bool save = fileSwitch(argsIn, "save");
                if (save && path.rfind("save/", 0) == 0) path.erase(0, 5);
                // Normalize relative to the selected root, never let ".."
                // turn a save probe into a game resource lookup.
                const bool found = save ? host_.files().saveExists(path) : host_.files().exists(path);
                v = found ? "1" : "0";
            } else if (sys == "file_update_time") {
                // The original temporarily switches to SaveDataPath and
                // restores GameDataPath. Keep that scope local across IDB waits.
                auto slot = resolvePath(getArg(argsIn, "file"));
                if (slot.rfind("save/", 0) == 0) slot.erase(0, 5);
                const std::time_t modified = host_.files().saveModificationTime(slot);
                if (!modified) v = "noexist";
                else {
                    const auto* date = std::localtime(&modified);
                    if (!date) { lastError_ = "cannot convert file date"; return false; }
                    v = formatFileDate(getArg(argsIn, "format"), *date);
                }
            } else if (sys == "file_crc") {
                if (!fileChecksum(host_.files(), resolvePath(getArg(argsIn, "file")), argsIn, v, lastError_))
                    return false;
            } else {
                trace("unknown-system-variable", sys);
                return false;
            }
            assign(vname, v);
            if constexpr (diagnostics::enabled) trace("var-system", vname + "=" + sys, 0);
            return true;
        }
        if (hasArg(argsIn, "data")) {
            std::string data = getArg(argsIn, "data");
            if (!data.empty() && data[0] == '$') {
                bool eok = false;
                std::string ev = evalLuaExpression(data.substr(1), &eok);
                if (eok) data = ev;
            }
            assign(vname, data);
            return true;
        }
        return true;
    }
    if (name == "file" && getArg(argsIn, "command") == "delete") {
        const auto target = resolvePath(getArg(argsIn, "target"));
        // Deletion is never allowed on a mount or on the browser's original save database.
        if (target.rfind("save/", 0) != 0) {
            lastError_ = "not a save path: " + target;
            trace("storage-error", lastError_);
            return false;
        }
        if (!host_.files().removeSave(target.substr(5), lastError_)) {
            trace("storage-error", lastError_);
            return false;
        }
        if (target.size() >= 4 && target.compare(target.size() - 4, 4, ".png") == 0)
            host_.dispatch({"unbindSurface", {{"file", target}, {"invalidate", "1"}}});
        return true;
    }
    if (name == "autosave") {
        autosave_ = Command{name, argsIn}.flag("allow", true);
        trace("autosave", "allow", autosave_);
        return true;
    }
    if (name == "save" || name == "load") {
        std::string slot = getArg(argsIn, "slot");
        if (slot.empty()) slot = getArg(argsIn, "file");
        if (slot.empty()) slot = getArg(argsIn, "name");
        // An unqualified save persists g.* after syssave(). Calling store()
        // here would try to serialize an as-yet uninitialized game session.
        const bool system = slot.empty();
        if (system) slot = systemSlot;
        else {
            slot = resolvePath(slot);
            if (slot.rfind("save/", 0) == 0) slot.erase(0, 5);
            if (slot.empty() || slot == systemSlot || slot.find('/') != std::string::npos) {
                lastError_ = "invalid save slot: " + slot;
                trace("storage-error", lastError_);
                return false;
            }
        }
        Event event{name, argsIn};
        event.args["file"] = slot;
        if (!system && name == "save") callHandler("onSave", &event);
        if (!fatal_.empty()) return false;
        std::string error;
        bool ok = name == "save" ? saveVars(slot, &error, !system) : loadVars(slot, &error, !system);
        // Publish the new slot index only after its payload was stored.
        if (ok && !system && name == "save") ok = saveVars(systemSlot, &error);
        if (!ok) {
            lastError_ = name + " " + slot + ": " + error;
            trace("storage-error", lastError_);
            return false;
        }
        if (!system && name == "load") callHandler("onLoad", &event);
        return fatal_.empty();
    }
    if (name == "debug") {
        if (hasArg(argsIn, "mode")) debug_.enabled = decimalWord(getArg(argsIn, "mode")) != 0;
        if (hasArg(argsIn, "level")) debug_.level = static_cast<std::int32_t>(decimalWord(getArg(argsIn, "level")));
        trace("debug-tag", debug_.enabled ? "on" : "off", debug_.level);
        return true;
    }
    if (name == "debugprint") {
        const int level = static_cast<std::int32_t>(decimalWord(getArg(argsIn, "level")));
        if (debug_.accepts(level))
            debugPrint(level, line, getArg(argsIn, "data"), stack_.empty() ? entry_ : stack_.back().path);
        return fatal_.empty();
    }
    if (name == "debugSkip") {
        setDebugSkip(getArg(argsIn, "0") != "0" && getArg(argsIn, "mode") != "0");
        return true;
    }

    // Seeking suppresses page changes before rule lookup. Leave any
    // existing fade and its input policy in place for the next poll.
    if (debugSkip_ && (name == "trans" || name == "transition" || name == "flip")) return true;

    // Use the regular dispatch path for media and UI actions. In particular
    // sefadeout belongs to the SE bus, not the BGM stop handler.
    if (name == "halt") return invokeHalt();

    Command cmd;
    cmd.name = name;
    cmd.args = argsIn;
    cmd.line = line;
    if (!prepareDisplayText(cmd)) return false;
    // A page break snapshots the script variable, not an rp attribute.
    if (name == "rp") cmd.args["annotation"] = getVar("s.backlog.annotation");
    if (name == "uidel" && !cmd.args.count("id") && cmd.args.count("0"))
        cmd.args["id"] = cmd.get("0");
    if (name == "slider") {
        const auto variable = cmd.get("var_name");
        if (cmd.args.count("controller_path")) {
            // Image sliders read an integer variable, including the zero
            // returned for a missing entry. var_now is a derived field.
            const auto value = compat::CachedStringIntTable::parseCachedInt(getVar(variable));
            cmd.args["var_now"] = std::to_string(value);
        } else if (!variable.empty()) {
            bool found = false;
            auto current = getVar(variable, &found);
            if (found) cmd.args["var_now"] = std::move(current);
        }
    }
    for (const char* key : {"file", "path", "rule", "font", "mask", "intermediate_render_mask",
                            "background_path", "controller_path"}) {
        auto it = cmd.args.find(key);
        if (it != cmd.args.end() && !it->second.empty() && it->second.front() == ':')
            it->second = resolvePath(it->second);
    }
    if (name == "httppost") {
        // file (a response destination) and fileN (POST data) are distinct.
        for (std::size_t i = 0; ; ++i) {
            const auto suffix = std::to_string(i);
            if (!cmd.args.count("key" + suffix)) break;
            auto file = cmd.args.find("file" + suffix);
            if (file != cmd.args.end()) file->second = resolvePath(file->second);
        }
    }
    Reply r = host_.dispatch(cmd);
    trace("tag-dispatch", name, static_cast<int>(r.status));
    if (r.status == Status::error) {
        lastError_ = r.value;
        if constexpr (diagnostics::enabled) trace("tag-dispatch-error", name + " :: " + r.value, 0);
        return false;
    }
    if (r.status == Status::wait && name == "video") {
        if (scriptStatus_ != 13) {
            // There is one saved status, not a stack. A replacement issued
            // by a frame handler suspends the current movie wait itself.
            movieWait_.previousStatus = scriptStatus_;
            movieWait_.condition = {std::move(r.value), {}};
            movieWait_.skip = decimalWord(cmd.get("skip", "1"));
            scriptStatus_ = MovieWait::status;
            yieldRunner_ = true;
        }
        return true;
    }
    if (r.status == Status::wait) {
        wait_ = WaitState{};
        wait_.active = yieldRunner_ = true;
        wait_.kind = "condition";
        wait_.condition = {r.value, {}};
        wait_.input = cmd.flag("input");
        wait_.reason = name;
        // Lua polls WAIT_TRANS before the input decision. A fade is not a
        // click wait, and must not overwrite the protected exit status.
        if (r.value == "scene.transition" && scriptStatus_ != 13) scriptStatus_ = 2;
        trace("wait", r.value);
        return true;
    }
    if (r.status == Status::ok) {
        if (name == "backloglayer") {
            // Clear/configuration precedes both queries. Missing or invalid
            // page indices leave the destination untouched, unlike empty notes.
            const auto& history = host_.messageSlots();
            if (auto key = cmd.get("get_page_size"); !key.empty())
                setVar(key, std::to_string(history.historySize()));
            const auto view = history.historyView();
            const auto query = [&](const char* field, std::int32_t value) {
                if (auto key = cmd.get(field); !key.empty()) setVar(key, std::to_string(value));
            };
            const auto truncate = [](float value) {
                return std::abs(value) < 2147483648.f ? static_cast<std::int32_t>(value) : INT32_MIN;
            };
            query("get_displayed_page_min", view.first);
            query("get_displayed_page_max", view.last);
            query("get_scroll_max", truncate(view.scrollMax));
            if (cmd.args.count("page")) {
                const auto page = decimalWord(cmd.get("page"));
                if (auto key = cmd.get("get_page_annotation"); !key.empty()) {
                    if (auto note = history.pageAnnotation(page)) setVar(key, *note);
                }
                if (cmd.args.count("get_page_offset")) {
                    if (auto y = history.pageOffset(page)) query("get_page_offset", truncate(*y));
                }
            }
        }
        if (name == "dialog") {
            const auto flag = getArg(argsIn, "varname");
            const auto field = getArg(argsIn, "textfield");
            if (r.value.empty()) {
                lastError_ = "dialog: missing result flag";
                return false;
            }
            std::string submitted;
            if (!field.empty()) {
                const auto limit = decimalWord(getArg(argsIn, "textfieldsize"));
                const auto input = std::string_view(r.value).substr(1);
                submitted = limit ? compat::characterSlice(input, 0, limit) : std::string(input);
                if (!convertText(submitted, TextTarget::script)) return false;
            }
            if (!flag.empty()) setVar(flag, r.value.substr(0, 1));
            if (!field.empty()) setVar(field, submitted);
        }
        if (name == "callnative" && !cmd.get("result").empty()) {
            if (!convertText(r.value, TextTarget::script)) return false;
            setVar(cmd.get("result"), r.value);
        }
        return true;
    }
    return r.status == Status::unhandled && invokeFileMacro(name, argsIn);
}

void ScriptImpl::drainPending() {
    int budget = 128;
    while (!pendingCommands().empty() && !wait_.active && !clickWait_ && !yieldRunner_ &&
           !movieWait_.active(scriptStatus_) && (scriptStatus_ < 1 || scriptStatus_ > 4) &&
           fatal_.empty() && !exiting_ && budget-- > 0) {
        // A call suspends this queue. Re-select its owner after every dispatch.
        AsbTag t = std::move(pendingCommands().front());
        pendingCommands().pop_front();
        lastError_.clear();
        if (!processTag(t.name, t.args, false, true, t.line)) {
            fail("queued tag " + t.name + ": " + (lastError_.empty() ? "not handled" : lastError_));
            break;
        }
    }
}

} // namespace script_detail
} // namespace artemis
