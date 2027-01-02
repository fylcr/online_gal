#include "script_internal.hpp"
#include "keyboard.hpp"
#include "../host/wall_clock.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace artemis {
namespace script_detail {

namespace {

// Touch installs exactly these keys in the release-confirm set. Ordinary
// keys confirm on the initial press, never on a repeated keydown.
bool confirmOnRelease(unsigned key) {
    return (key >= 138 && key <= 140) || key == 143 || (key >= 151 && key <= 154);
}

double numField(const Fields& f, const char* key, double fallback = 0.0) {
    auto it = f.find(key);
    if (it == f.end()) return fallback;
    char* end = nullptr;
    double v = std::strtod(it->second.c_str(), &end);
    if (end == it->second.c_str()) return fallback;
    return v;
}

} // namespace

void ScriptImpl::KeyBinding::add(std::uint32_t key) {
    if (key == 136) wheelUp = true;
    else if (key == 137) wheelDown = true;
    else keys.insert(key);
}

void ScriptImpl::KeyConfig::replace(std::uint32_t role, KeyBinding binding) {
    if (binding.keys.empty()) ordinary.erase(role);
    else ordinary.insert_or_assign(role, std::move(binding.keys));
    if (binding.wheelUp) upRoles.insert(role);
    else upRoles.erase(role);
    if (binding.wheelDown) downRoles.insert(role);
    else downRoles.erase(role);
}

std::uint16_t ScriptImpl::nextScriptRandom() {
    // The script distribution is inclusive [0, 65535]. One draw, low 16
    // bits, even when the caller will reduce the result to a smaller range.
    return static_cast<std::uint16_t>(rng_());
}

ScriptImpl::ScriptImpl(Host& host) : host_(host), rng_(wallClockSecondsWord()) {
    // The input constructor installs these bindings before the first script.
    // A keyconfig replaces one row, never a shared default or another role.
    const KeyBinding cancel{2, 27, 139};
    const KeyBinding previous{38, 136, 151};
    const KeyBinding interrupt{2, 27, 32, 38, 40, 65, 16, 17, 136, 139, 154, 151, 153, 143, 152, 140};
    auto interruptWithClick = interrupt;
    for (auto key : {1, 13, 137, 138}) interruptWithClick.add(key);
    std::pair<std::uint32_t, KeyBinding> defaults[] = {
        {0, {1, 13, 137, 138}}, {1, cancel}, {2, cancel}, {3, {32, 154}},
        {4, interruptWithClick}, {5, previous}, {6, cancel}, {7, previous},
        {8, {40, 137, 153}}, {9, {65, 143}}, {10, interruptWithClick},
        {11, interrupt}, {12, {16, 152}}, {13, interruptWithClick}, {14, {17, 140}},
    };
    for (auto& row : defaults) keyConfig_.replace(row.first, std::move(row.second));
    trace("construct", "script", 0);
}

ScriptImpl::~ScriptImpl() {
    closeLua();
    discardFrames();
    trace("destroy", "script", 0);
}

void ScriptImpl::fail(const std::string& msg) {
    if (fatal_.empty()) fatal_ = msg;
    lastError_ = msg;
    trace("error", msg, 0);
}

// Lua strings, script variables and filters retain the package encoding.
// Only the browser and renderer consume UTF-8. Never transcode binary fields.
bool ScriptImpl::convertText(std::string& value, TextTarget target) {
    if (charset_ == ScriptCharset::utf8 || value.empty()) return true;
    const bool output = target == TextTarget::host;
    auto result = host_.dispatch({"convertEncoding", {{"source", value},
                                 {"from", output ? "sjis" : "utf8"},
                                 {"to", output ? "utf8" : "sjis"}}});
    if (result.status != Status::ok) {
        lastError_ = result.value.empty() ? "script text conversion unavailable" : result.value;
        trace("text-conversion-error", lastError_);
        return false;
    }
    value = std::move(result.value);
    return true;
}

bool ScriptImpl::prepareDisplayText(Command& cmd) {
    if (charset_ == ScriptCharset::utf8) return true;
    const auto output = [&](const char* key) {
        auto it = cmd.args.find(key);
        return it == cmd.args.end() || convertText(it->second, TextTarget::host);
    };
    if (cmd.name == "dialog") return output("title") && output("message");
    if (cmd.name == "ruby" || cmd.name == "lyedit") return output("data") && output("text");
    if (cmd.name == "print" || cmd.name == "text")
        return output("data") && output("text") && output("1");
    return true;
}

void ScriptImpl::cacheScript(const std::string& key, const Runner& runner) {
    // An event-only frame is never a resource, not even under an empty key.
    if (runner.kind == Runner::Kind::Commands) return;
    // Publish only after validating the label or saved instruction offset.
    if (runner.asb) {
        asbCache_[key] = runner.asb;
        ietCache_.erase(key);
    } else {
        ietCache_[key] = runner.iet;
        asbCache_.erase(key);
    }
}

bool ScriptImpl::loadRunner(const std::string& file, Runner& r) {
    r.path = file;
    const auto key = resolvePath(file);
    if (const auto asb = asbCache_.find(key); asb != asbCache_.end()) r.asb = asb->second;
    else if (const auto iet = ietCache_.find(key); iet != ietCache_.end()) r.iet = iet->second;
    else {
        Bytes bytes;
        const auto priorError = lastError_;
        if (!readResource(file, bytes, false)) {
            // The loader tries the supplied name first, then the .iet suffix.
            if (key.size() >= 4 && key.compare(key.size() - 4, 4, ".iet") == 0) {
                trace("read-failed", file);
                return false;
            }
            if (!readResource(file + ".iet", bytes, true)) return false;
            lastError_ = priorError;
        }
        if (bytes.empty()) { lastError_ = "empty script: " + file; return false; }
        if (bytes.size() >= 4 && std::memcmp(bytes.data(), "ASB\0", 4) == 0) {
            if (!loadAsbFile(file, bytes, r.asb)) return false;
        } else if (!loadIetFile(file, bytes, r.iet)) return false;
    }
    r.kind = r.asb ? Runner::Kind::Asb : Runner::Kind::Iet;
    return true;
}

bool ScriptImpl::prepareRunner(Runner& r, const std::string& file, const std::string& label,
                               bool requireLabel) {
    if (!loadRunner(file, r)) return false;
    r.label = label;
    const auto& labels = r.asb ? r.asb->labels : r.iet->labels;
    if (const auto it = labels.find(label); it != labels.end()) r.pos = it->second;
    else if (requireLabel || label != "top") { lastError_ = "missing label: " + file + ":" + label; return false; }
    return true;
}

bool ScriptImpl::enterScript(const std::string& fileIn, const std::string& labelIn,
                             Transfer mode, const Fields& parameters, AsbTag handler) {
    std::string file = fileIn;
    if (file.empty() && mode != Transfer::listener) {
        // A command-only listener has no file of its own. A relative
        // transfer still targets the innermost suspended script.
        auto caller = stack_.rbegin();
        while (caller != stack_.rend() && caller->path.empty()) ++caller;
        file = caller == stack_.rend() ? entry_ : caller->path;
    }
    Runner next;
    // Resolve before modifying the active frame, wait or pending commands.
    // A macro named "top" still requires a real label in the candidate.
    if (mode == Transfer::listener) {
        next.kind = Runner::Kind::Commands;
        next.restoreStop = runnerStopped_;
    } else {
        if (!prepareRunner(next, file, labelIn.empty() ? "top" : labelIn, mode == Transfer::macro))
            return false;
        if (mode == Transfer::macro) *next.locals = parameters;
        cacheScript(resolvePath(file), next);
    }
    // Publish the handler with its owner, before any wait-exit callback.
    if (!handler.name.empty()) next.reserved.push_back(std::move(handler));
    if constexpr (diagnostics::enabled) trace("runner", next.path + ":" + next.label, next.pos);
    if (mode == Transfer::reset || mode == Transfer::start) discardFrames();
    if (mode == Transfer::jump && !stack_.empty()) {
        next.restoreStop = stack_.back().restoreStop;
        next.programRevision = stack_.back().programRevision + 1;
        next.locals = std::move(stack_.back().locals);
        stack_.back() = std::move(next);
    } else stack_.push_back(std::move(next));
    runnerStopped_ = false;
    if (mode == Transfer::jump || mode == Transfer::reset) {
        // A jump during normal dispatch replaces the instruction cursor.
        // Continue under the same budget and status checks. Never cancel
        // an earlier yield or run an input listener's target inline.
        if (mode == Transfer::reset || !dispatchingScript_) yieldRunner_ = true;
        if (mode == Transfer::reset) scriptStatus_ = 0;
        // An exit callback may replace the new frame or install a wait.
        clearWait(mode == Transfer::reset);
    }
    return true;
}

bool ScriptImpl::invokeFileMacro(const std::string& name, const Fields& parameters) {
    if (macroFiles_.empty()) return false;
    const auto previous = lastError_;
    // File loading can suspend or invoke a diagnostic callback. Do not
    // retain iterators into the live registration list across that boundary.
    const auto files = macroFiles_;
    for (auto it = files.rbegin(); it != files.rend(); ++it) {
        if (enterScript(*it, name, Transfer::macro, parameters)) {
            lastError_ = previous;
            trace("file-macro", name, stack_.size());
            return true;
        }
        // A missing file or label is a lookup miss, not a failed call.
        if (!fatal_.empty() || exiting_) return false;
    }
    lastError_ = previous;
    return false;
}

bool ScriptImpl::leaveScript() {
    if (!stack_.empty()) {
        const bool stop = stack_.back().restoreStop;
        stack_.pop_back();
        runnerStopped_ = stop || stack_.empty();
        if (!stack_.empty() && stack_.back().suspendedClick) {
            auto& saved = stack_.back().suspendedClick;
            wait_ = std::move(*saved);
            saved.reset();
            scriptStatus_ = 1;
            clickWait_ = true;
            host_.messageSlots().setClickMarker(wait_.marker);
        }
    } else runnerStopped_ = true;
    return !runnerStopped_;
}

void ScriptImpl::discardFrames() {
    // Unwind from the active callee to the suspended caller. A frame owns
    // its queued commands and scope, not the script cache. Unlike return,
    // bulk retirement must not resume callers or restore their stop flags.
    while (!stack_.empty()) stack_.pop_back();
    idleCommands_.clear();
}

void ScriptImpl::replaceFrames(std::vector<Runner> frames) {
    discardFrames();
    stack_ = std::move(frames);
    runnerStopped_ = false;
    yieldRunner_ = true;
    // The wait-exit handler may install its own wait or replace the stack.
    clearWait(false);
}

void ScriptImpl::stopRunner() {
    runnerStopped_ = true;
    if constexpr (diagnostics::enabled) trace("runner-stop", stack_.empty() ? "" : stack_.back().path, 0);
}

void ScriptImpl::clearWait(bool keepStatus) {
    if (wait_.active || clickWait_) trace("wait-clear", wait_.reason, 0);
    // Detach before onClickWaitOut: that callback may enter another wait.
    if (clickWait_) host_.messageSlots().setClickMarker(MessageSlots::ClickMarker::hidden);
    const auto previous = std::move(wait_);
    wait_ = WaitState{};
    clickWait_ = false;
    // Lua can change status while the text is running. Decide which exit to
    // send before publishing status zero and exposing the old reason.
    const bool notify = previous.showingText() ? !keepStatus && scriptStatus_ == 1
                                               : previous.notifyClick;
    if (!keepStatus && (previous.showingText() || scriptStatus_ == 1 || scriptStatus_ == 2 ||
                        (previous.active && scriptStatus_ == 4))) scriptStatus_ = 0;
    if (notify) {
        const auto* outer = endingWait_;
        endingWait_ = &previous;
        callHandler("onClickWaitOut", nullptr);
        endingWait_ = outer;
    }
}

void ScriptImpl::setFrameWait(int frames, const std::string& reason) {
    wait_ = WaitState{};
    wait_.active = true;
    wait_.kind = "frame";
    wait_.frames = frames > 0 ? frames : 1;
    wait_.reason = reason;
    yieldRunner_ = true;
    trace("wait", reason, wait_.frames);
}

void ScriptImpl::setTimeWait(double ms, const std::string& reason) {
    wait_ = WaitState{};
    wait_.active = true;
    wait_.kind = "time";
    wait_.untilMs = std::floor(clockMs_) + ms;
    wait_.reason = reason;
    yieldRunner_ = true;
    trace("wait", reason, static_cast<std::int64_t>(ms));
}

void ScriptImpl::setInputWait(bool click, const std::string& reason) {
    wait_ = WaitState{};
    wait_.active = true;
    wait_.kind = click ? "click" : "input";
    wait_.input = !click;
    wait_.click = click;
    wait_.startedMs = clockMs_;
    clickWait_ = click;
    if (click) {
        // Both runners advance pos before executing @. Inspect one instruction
        // only; looking through a jump or executing a Lua expression changes it.
        bool page = false;
        if (!stack_.empty()) {
            const auto& r = stack_.back();
            if (r.kind == Runner::Kind::Asb) {
                page = r.asb && r.pos < r.asb->tags.size() && r.asb->tags[r.pos].name == "rp";
            } else if (r.iet && r.pos < r.iet->code.size()) {
                const auto& next = r.iet->code[r.pos];
                page = next.op == IetInstr::Op::Tag && next.name == "rp";
            }
        }
        wait_.marker = page ? MessageSlots::ClickMarker::page : MessageSlots::ClickMarker::advance;
        host_.messageSlots().setClickMarker(wait_.marker);
    }
    wait_.reason = reason.empty() ? "waitClick" : reason;
    scriptStatus_ = 1;
    yieldRunner_ = true;
    trace("wait", wait_.reason, click ? 1 : 0);
}

bool ScriptImpl::runTag(const std::string& name, const Fields& args, bool fromIet, int line) {
    lastError_.clear();
    if (processTag(name, args, fromIet, false, line)) return true;
    if (fatal_.empty()) fail("script tag " + name + ": " + (lastError_.empty() ? "not handled" : lastError_));
    return false;
}

bool ScriptImpl::execIetInstr(const IetInstr& in) {
    switch (in.op) {
        case IetInstr::Op::Lua:
            return execLuaChunk(in.luaSource, "@iet");
        case IetInstr::Op::JumpIfFalse: {
            std::string expr;
            auto it = in.args.find("estimate");
            if (it != in.args.end()) expr = it->second;
            if (expr.empty()) {
                it = in.args.find("cond");
                if (it != in.args.end()) expr = it->second;
            }
            if (expr.empty()) {
                it = in.args.find("0");
                if (it != in.args.end()) expr = it->second;
            }
            // A Lua condition may call, jump, reset or restore the stack.
            // Never apply an offset from the old program to its replacement.
            const auto owner = activeProgram();
            if (!evalCondition(expr) && owner.first && activeProgram() == owner && !yieldRunner_)
                stack_.back().pos = in.target;
            return true;
        }
        case IetInstr::Op::Jump:
            if (!stack_.empty()) stack_.back().pos = in.target;
            return true;
        case IetInstr::Op::Tag: {
            Fields args = in.args;
            for (auto& kv : args) {
                if (kv.second.find('$') != std::string::npos) {
                    kv.second = expandDollar(kv.second, false);
                }
            }
            return runTag(in.name, args, true, in.line);
        }
    }
    return true;
}

bool ScriptImpl::execRunnerStep() {
    if (stack_.empty()) {
        runnerStopped_ = true;
        return false;
    }
    Runner& r = stack_.back();
    if (!r.reserved.empty()) return false;
    if (r.kind == Runner::Kind::Commands) return leaveScript();
    trace(r.kind == Runner::Kind::Asb ? "asb-step" : "iet-step", r.path, r.pos);
    if (r.pos >= r.size()) {
        trace("return-eof", r.path, 0);
        return leaveScript();
    }
    if (r.kind == Runner::Kind::Asb) {
        AsbTag tag = r.asb->tags[r.pos++];
        for (auto& kv : tag.args) {
            if (kv.second.find('$') != std::string::npos) {
                kv.second = expandDollar(kv.second, false);
            }
        }
        return runTag(tag.name, tag.args, false, tag.line);
    }
    IetInstr in = r.iet->code[r.pos++];
    return execIetInstr(in);
}

void ScriptImpl::updateInputStates(const Event& ev) {
    const Fields& a = ev.args;
    const std::string& n = ev.name;
    auto setMouseFrom = [&]() {
        if (ev.canvasMouse && host_.frame().fullWindow) {
            // Button edges do not reposition the live cursor. Keep the raw
            // event fields intact for callbacks that use release coordinates.
            if (n == "mousemove") {
                const auto view = host_.frame().projection();
                mouseX_ = (float(ev.deviceX) - view.left) * view.inputScale;
                mouseY_ = (float(ev.deviceY) - view.top) * view.inputScale;
            }
            return;
        }
        auto xi = a.find("x");
        if (xi != a.end()) mouseX_ = numField(a, "x", mouseX_);
        auto yi = a.find("y");
        if (yi != a.end()) mouseY_ = numField(a, "y", mouseY_);
    };
    if (n == "mousedown" || n == "mouseup") {
        setMouseFrom();
        const int btn = static_cast<int>(numField(a, "button", 0));
        if (btn < 0 || btn > 2) return;
        anyInput_ = true;
        const bool down = n == "mousedown";
        keySamples_[btn == 0 ? 1 : btn == 2 ? 2 : 4].change(down);
        if (btn == 0) mouseDown_ = down;
    } else if (n == "mousemove") {
        setMouseFrom();
    } else if (n == "wheel") {
        // Direction latches overwrite unread presses, without a release.
        keySamples_[numField(a, "delta") < 0 ? 136 : 137].phase = KeyPhase::press;
        anyInput_ = true;
    } else if (n == "keydown" || n == "keyup") {
        const int key = static_cast<int>(numField(a, "keyCode"));
        if (key <= 0 || key >= static_cast<int>(keySamples_.size())) return;
        anyInput_ = true;
        const bool down = n == "keydown";
        const bool repeat = down && numField(a, "repeat") != 0;
        auto submit = [&](unsigned code) {
            auto& sample = keySamples_[code];
            sample.change(down);
            sample.repeatRequested |= repeat;
        };
        submit(key);
        // The generic key receives each edge, not an OR of left and right.
        if (const auto group = input::modifierGroup(key)) submit(group);
    } else if (n == "visibilitychange") {
        auto it = a.find("visible");
        if (it != a.end()) {
            visible_ = !(it->second == "0" || it->second == "false" || it->second == "hidden" || it->second.empty());
        } else {
            auto st = a.find("state");
            if (st != a.end()) visible_ = st->second != "hidden";
        }
        if (!visible_) {
            contactRefs_.clear();
            touches_.clear();
            touchChord_ = 0;
            touchProcessed_ = false;
            mouseDown_ = false;
            keySamples_.fill({});
        }
        trace("visibility", visible_ ? "visible" : "hidden", 0);
    }
}

// Resting states only ever occur at the tail: every producer removes one
// before appending. Compare against the previous tail even when removed,
// and never drop intervening presses or releases from the same batch.
void ScriptImpl::KeySample::change(bool down) {
    const auto last = pending.empty() ? phase : pending.back();
    // An immediate browser repeat must not discard the pending hold: the
    // next frame would otherwise still expose a press instead of a repeat.
    if (down ? (last == KeyPhase::press || last == KeyPhase::hold)
             : (last == KeyPhase::release || last == KeyPhase::idle)) return;
    if (!pending.empty() && (last == KeyPhase::idle || last == KeyPhase::hold)) pending.pop_back();
    pending.push_back(down ? KeyPhase::press : KeyPhase::release);
    pending.push_back(down ? KeyPhase::hold : KeyPhase::idle);
}

void ScriptImpl::KeySample::pulse() {
    if (!pending.empty() && (pending.back() == KeyPhase::idle || pending.back() == KeyPhase::hold))
        pending.pop_back();
    pending.push_back(KeyPhase::press);
    pending.push_back(KeyPhase::release);
    pending.push_back(KeyPhase::idle);
}

void ScriptImpl::KeySample::cancel() {
    pending.clear();
    pending.push_back(KeyPhase::idle);
    repeatRequested = false;
}

bool ScriptImpl::KeySample::advance() {
    if (pending.empty()) return false;
    phase = pending.front();
    pending.pop_front();
    return phase == KeyPhase::press;
}

bool ScriptImpl::keyActive(unsigned key, KeyFlag flag) {
    const auto test = [&](unsigned code) {
        if (code >= keyOverrides_.size()) return false;
        const auto mask = keyOverrides_[code];
        if (mask & overridden) return (mask & flag) != 0;
        if (code >= keySamples_.size()) return false;
        auto& sample = keySamples_[code];
        const auto phase = sample.phase;
        const auto query = flag == decide ? (confirmOnRelease(code) ? upEdge : downEdge) : flag;
        bool active = false;
        switch (query) {
        case pushed:   active = phase == KeyPhase::press || phase == KeyPhase::repeat; break;
        case held:     active = phase == KeyPhase::press || phase == KeyPhase::hold || phase == KeyPhase::repeat; break;
        case downEdge: active = phase == KeyPhase::press; break;
        case upEdge:   active = phase == KeyPhase::release; break;
        default:       break;
        }
        if (active && (code == 136 || code == 137) && query != upEdge)
            sample.phase = KeyPhase::idle;
        return active;
    };
    // Only the outermost query for the primary mouse button tries touch.
    // In particular, decide(1) falls back to decide(138), not downEdge(138).
    return test(key) || (key == 1 && test(138));
}

bool ScriptImpl::roleActive(std::uint32_t role, KeyFlag flag) {
    const bool up = keyConfig_.upRoles.count(role) && keyActive(136, flag);
    const bool down = keyConfig_.downRoles.count(role) && keyActive(137, flag);
    if (up || down) return true;
    const auto it = keyConfig_.ordinary.find(role);
    return it != keyConfig_.ordinary.end() && std::any_of(it->second.begin(), it->second.end(),
        [&](auto key) { return keyActive(key, flag); });
}

Reply ScriptImpl::start(const std::string& entry) {
    if (started_) return Reply::ok();
    entry_ = entry;
    started_ = true;
    // Script-visible compatibility values from the target, not the version
    // of the compiler or the date this replacement happened to be built.
    setVar("s.engineversion", "3198");
    setVar("s.minimumsupportversion", "1103");
    setVar("s.savedataversion", "1003");
    setVar("s.builddate", "Tue Apr 2 13:28:41 2024");
    for (const char* key : {"automode", "commandskip", "controlskip", "alreadyread", "avoid"})
        setVar(std::string("s.status.") + key, "0");
    openLua();
    if (!L_) {
        fail("lua state allocation failed");
        return Reply::error(lastError_);
    }
    const Frame& fr = host_.frame();
    frameNo_ = fr.number;
    // Original #335 returns integer monotonic milliseconds; wait thresholds
    // (#2725 at state+2772) compare those absolute samples directly.
    clockMs_ = std::floor(fr.monotonicMs);
    // A missing system slot on a new profile is normal. Never merge a partial read.
    std::string saveError;
    if (!loadVars(systemSlot, &saveError)) trace("system-slot-unavailable", saveError);
    if (!enterScript(entry_, "top", Transfer::start)) {
        fail(entry_ + ": " + (lastError_.empty() ? "cannot load boot script" : lastError_));
        return Reply::error(fatal_);
    }
    clearWait(true);
    scriptStatus_ = 0;
    yieldRunner_ = false;

    // The first command uses the same frame dispatch and wait rules as all
    // following commands. Loading the entry only prepares its cursor.
    if (!fatal_.empty()) return Reply::error(fatal_);
    if (exiting_) return {Status::exit, {}};
    trace("started", entry_);
    return Reply::ok();
}

bool ScriptImpl::consumePlaybackInput() {
    // A stop owns this tick, even if another mode or the click wait shares
    // the binding. In particular, check this before consuming a wheel pulse.
    if (autoMode_.active && roleActive(autoMode_.stopOnClick ? 10 : 11, decide)) {
        setPlayback(autoMode_, false);
        return true;
    }
    if (skipMode_.active && roleActive(13, decide)) {
        setPlayback(skipMode_, false);
        return true;
    }
    setControlSkip(roleActive(14, held));
    if (!clickWait_ || exiting_ || !fatal_.empty()) return false;
    // The first matching start role wins, including a rejected request.
    // Command skip can advance the wait on the following tick, not this one.
    if (roleActive(9, decide)) {
        setPlayback(autoMode_, true);
        return true;
    }
    if (roleActive(12, decide)) {
        setPlayback(skipMode_, true);
        return true;
    }
    return false;
}

void ScriptImpl::setDebugSkip(bool enabled) {
    const bool leaving = debugSkip_ && !enabled;
    debugSkip_ = enabled;
    debugSkipIndex_.reset();
    trace("debugSkip", enabled ? "1" : "0", 0);
    // The exit handler may start a new seek or replace the script stack.
    if (leaving) callHandler("onDebugSkipOut", nullptr);
}

bool ScriptImpl::debugSkipReached() const {
    if (!debugSkipIndex_) return false;
    // STOP ends a seek unconditionally. Click and system waits compare
    // the next instruction index; a transition has its own polling path.
    if (scriptStatus_ == 3) return true;
    if (scriptStatus_ != 1 && scriptStatus_ != 4) return false;
    if (stack_.empty()) return false;
    const int target = *debugSkipIndex_;
    return target < 0 || static_cast<std::size_t>(target) <= stack_.back().pos;
}

Reply ScriptImpl::update() {
    if (!started_) return Reply::error("script update before start");
    const Frame& fr = host_.frame();
    frameNo_ = fr.number ? fr.number : (frameNo_ + 1);
    ++localFrame_;
    clockMs_ = std::floor(fr.monotonicMs);

    yieldRunner_ = false;
    keyOverrides_.fill(0);
    anyInput_ = false;
    const auto globalActions = handleEvents();
    const auto edges = advanceKeys();

    if (pointerKnown_ && !exiting_ && fatal_.empty()) {
        // Touch cancellation has a release edge for gesture/role consumers
        // but must not turn into a layer click.
        const bool cancel = !visible_ || touchCancelled_;
        const PointerFrame pointer{static_cast<float>(mouseX_), static_cast<float>(mouseY_),
            keyActive(1, downEdge), keyActive(1, held), keyActive(1, decide), cancel};
        dispatchPointerActions(host_.layerActions(pointer));
        if (!visible_) pointerKnown_ = false;
    }
    // A layer's click handler selects the button consumed by the global
    // push handler on this same edge. Do not re-sample the device queue.
    dispatchPushes(edges);
    // A queued listener runs after the frame handler. Its synthetic confirm
    // is translated into a role override on the following update.
    if (!exiting_ && fatal_.empty()) callHandler("onEnterFrame", nullptr);
    for (const auto& action : globalActions) {
        if (exiting_ || !fatal_.empty()) break;
        fire(action.name, action.args);
    }

    if (!fatal_.empty()) return Reply::error(fatal_);
    if (exiting_) return {Status::exit, {}};
    // onEnterFrame can override the physical state before any role reads it.
    if (consumePlaybackInput()) return finishFrame();
    if (!fatal_.empty()) return Reply::error(fatal_);
    if (exiting_) return {Status::exit, {}};
    if (movieWait_.active(scriptStatus_)) {
        // Media presents after script, so EOF becomes visible on the next tick.
        const Reply busy = host_.dispatch(movieWait_.condition);
        if (busy.status != Status::ok) return Reply::error("movie wait: " + busy.value);
        if (busy.value == "1") {
            const bool skip = movieWait_.skip == 1 ? roleActive(0, decide) || playbackSkipping()
                            : movieWait_.skip == 2 && roleActive(1, decide);
            if (!skip) return finishFrame();
            const Reply result = host_.dispatch({"media.video_skip", {}});
            if (result.status != Status::ok) return Reply::error("movie skip: " + result.value);
        }
        scriptStatus_ = movieWait_.previousStatus;
        // A nested play restores movie status. Keep its condition so the
        // next dispatch still handles that status, after frame callbacks.
        if (scriptStatus_ != MovieWait::status) movieWait_ = {};
        // Restoring the suspended status consumes this dispatch. Keep queued
        // tags and the previous wait from running on the movie's final edge.
        yieldRunner_ = true;
        return finishFrame();
    }
    if (debugSkipReached()) {
        setDebugSkip(false);
        if (!fatal_.empty()) return Reply::error(fatal_);
        if (exiting_ || yieldRunner_) return finishFrame();
    }
    const bool clickArrived = (clickWait_ || wait_.input) && roleActive(0, decide);
    if constexpr (diagnostics::enabled) {
        if (clickArrived) trace("role-press", "0", clickWait_);
    }
    if (scriptStatus_ == 1 && !wait_.active && !clickWait_ && anyInput_) {
        scriptStatus_ = 0;
        trace("status-resume", "click", 0);
    }
    const bool skipping = playbackSkipping();
    if (clickWait_) {
        bool advance = clickArrived || skipping;
        if (!advance && autoMode_.active) {
            const auto result = autoAdvance();
            if (result.status != Status::ok) return result;
            advance = result.value == "1";
        }
        if (advance) clearWait(false);
    } else if (wait_.active && !(wait_.showingText() && scriptStatus_ == 13)) {
        bool done = false;
        if (wait_.kind == "condition") {
            const Reply state = host_.dispatch(wait_.condition);
            if (state.status != Status::ok) return Reply::error("wait: " + wait_.condition.name + ": " + state.value);
            // #2725 skips when until==0 or until>=now (unsigned).
            done = state.value == "0" || (wait_.untilMs != 0 && clockMs_ > wait_.untilMs);
        } else if (wait_.kind == "frame") {
            done = --wait_.frames <= 0;
        } else if (wait_.kind == "time") {
            done = wait_.untilMs != 0 && clockMs_ > wait_.untilMs;
        }
        if (!done && wait_.input && (clickArrived || skipping)) {
            if (wait_.condition.name == "scene.text-busy") {
                const auto result = host_.dispatch({"scene.finish-text", wait_.condition.args});
                if (result.status != Status::ok) return result;
            } else if (wait_.condition.name == "scene.transition") {
                const Reply skip = host_.dispatch({"scene.finish-transition", {}});
                if (skip.status != Status::ok) return Reply::error("cannot finish transition: " + skip.value);
                setVar("s.clickskip", "1");
            }
            done = true;
        }
        // A wait installed by onClickWaitOut must not consume this same input.
        if (done) clearWait(false);
    }

    dispatchingScript_ = true;
    drainPending();

    if (!runnerStopped_ && !wait_.active && !clickWait_ && !yieldRunner_ && pendingCommands().empty() &&
        scriptStatus_ != 1 && scriptStatus_ != 2 && scriptStatus_ != 3 && scriptStatus_ != 4) {
        int ietSteps = 0, asbSteps = 0, total = 0;
        while (!stack_.empty() && fatal_.empty() && !exiting_ && !runnerStopped_ && total < 128) {
            Runner::Kind k = stack_.back().kind;
            if (k == Runner::Kind::Asb && asbSteps >= 64) break;
            if (k == Runner::Kind::Iet && ietSteps >= 64) break;
            yieldRunner_ = false;
            bool cont = execRunnerStep();
            ++total;
            if (k == Runner::Kind::Asb) ++asbSteps;
            else if (k == Runner::Kind::Iet) ++ietSteps;
            drainPending();
            if (yieldRunner_ || wait_.active || clickWait_ || scriptStatus_ != 0 || !pendingCommands().empty()) break;
            if (!cont || stack_.empty()) break;
        }
    }
    dispatchingScript_ = false;
    return finishFrame();
}

Reply ScriptImpl::finishFrame() {
    drainPending();
    yieldRunner_ = false;
    if (!fatal_.empty()) return Reply::error(fatal_);
    // Coalesce global writes at a frame boundary, never mid-Lua callback.
    // A rejected IDB write stays dirty but must not suspend every later frame.
    if (autosave_ && globalsDirty_ && (exiting_ || clockMs_ >= nextSaveMs_)) {
        std::string error;
        const bool saved = saveVars(systemSlot, &error);
        nextSaveMs_ = clockMs_ + (saved ? 1000 : 10000);
        if (!saved) {
            lastError_ = "autosave: " + error;
            trace("storage-error", lastError_);
        }
    }
    if (exiting_) return {Status::exit, {}};
    return Reply::ok();
}

bool ScriptImpl::dispatchGeneric(const std::string& name, const Fields& args,
                                 std::string& out, bool& ok) {
    Command cmd;
    cmd.name = name;
    cmd.args = args;
    ok = false;
    if (!prepareDisplayText(cmd)) return false;
    Reply r = host_.dispatch(cmd);
    if (r.status == Status::ok && (name == "callnative" || name == "dialog" ||
        (name == "scene.get" && cmd.get("property") == "text")) &&
        !convertText(r.value, TextTarget::script)) return false;
    ok = (r.status == Status::ok || r.status == Status::wait);
    out = r.value;
    trace("dispatch", name, static_cast<int>(r.status));
    if (r.status == Status::error) {
        lastError_ = r.value;
        if constexpr (diagnostics::enabled) trace("dispatch-error", name + " :: " + r.value, 0);
    }
    return ok;
}

namespace {
class ScriptAdapter final : public Script {
public:
    ScriptAdapter(Host& host, ScriptDebug debug, ScriptCharset charset) : impl_(host) {
        impl_.debug_ = debug;
        impl_.charset_ = charset;
    }
    SkipMode skipMode() const override {
        if (impl_.debugSkip_) return SkipMode::debug;
        return impl_.playbackSkipping() ? SkipMode::playback : SkipMode::none;
    }
    std::optional<std::string> setting(const std::string& name) const override {
        bool present = false;
        auto value = impl_.getVar(name, &present);
        if (!present) return std::nullopt;
        return value;
    }
    std::string makeMessageLayerId() override {
        return std::to_string(impl_.nextScriptRandom());
    }
    void publishMessageLayer(const std::string& id) override {
        impl_.setVar("s.current_message_layer", id);
    }
    Reply start(const std::string& entry) override { return impl_.start(entry); }
    Reply update() override { return impl_.update(); }
private:
    ScriptImpl impl_;
};
} // namespace

std::unique_ptr<Script> makeScriptImpl(Host& host, ScriptDebug debug, ScriptCharset charset) {
    return std::make_unique<ScriptAdapter>(host, debug, charset);
}

} // namespace script_detail

std::unique_ptr<Script> makeScript(Host& host, ScriptDebug debug, ScriptCharset charset) {
    return script_detail::makeScriptImpl(host, debug, charset);
}

} // namespace artemis
