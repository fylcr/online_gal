#include "script_internal.hpp"
#include <artemis/slot_io.hpp>

namespace artemis::script_detail {
namespace {
// Use the same depth limit as setScriptStack and the slot entry budget
// for queued tags, including all their parameters.
constexpr unsigned maxFrames = 1024;
constexpr unsigned maxCommands = 65536;
}

bool ScriptImpl::encodeFrames(std::string& bytes, bool withClicks) const {
    // A parked caller is script data. An active wait or Lua VM is not.
    if (stack_.empty() || runnerStopped_ || scriptStatus_ != 0 || wait_.active ||
        clickWait_ || !idleCommands_.empty()) return false;
    slot::Writer out;
    // Keep the clock in the capture: a separate double argument here adds
    // an exception trampoline to the standalone Emscripten loader ABI.
    const auto writeClick = [&](const WaitState& wait) {
        using Marker = MessageSlots::ClickMarker;
        if (!wait.active || !wait.click || !wait.notifyClick || wait.kind != "click" ||
            wait.reason != "waitClick" || (wait.marker != Marker::advance && wait.marker != Marker::page) ||
            wait.startedMs < 0 || wait.startedMs > clockMs_) return false;
        return out.word(wait.marker == Marker::page) && out.number(clockMs_ - wait.startedMs);
    };
    if (!out.count(stack_.size(), maxFrames)) return false;
    for (std::size_t i = 0; i < stack_.size(); ++i) {
        const auto& frame = stack_[i];
        if (frame.pos > frame.size() || frame.size() > UINT32_MAX ||
            !out.string(frame.path) || !out.string(frame.label) ||
            !out.word(frame.kind == Runner::Kind::Asb) || !out.word(frame.size()) ||
            !out.word(frame.pos) || !out.word(frame.restoreStop) ||
            !out.fields(*frame.locals) || !out.count(frame.reserved.size(), maxCommands)) return false;
        for (const auto& tag : frame.reserved) {
            if (tag.name.empty() || !out.string(tag.name) || !out.word(tag.line) ||
                !out.fields(tag.args)) return false;
        }
        if (withClicks && !out.word(frame.suspendedClick.has_value())) return false;
        if (frame.suspendedClick && (!withClicks || i + 1 == stack_.size() ||
            stack_[i + 1].restoreStop || !writeClick(*frame.suspendedClick))) return false;
    }
    bytes.swap(out.bytes);
    return true;
}

bool ScriptImpl::decodeFrames(std::string_view bytes, std::vector<Runner>& frames, bool withClicks) const {
    if (bytes.size() > slot::maxSection || movieWait_.active(scriptStatus_)) return false;
    slot::Reader in(bytes);
    const auto readClick = [&](WaitState& wait) {
        bool page;
        double elapsed;
        if (!in.flag(page) || !in.number(elapsed) || elapsed < 0 || elapsed > clockMs_ ||
            std::floor(elapsed) != elapsed) return false;
        wait.active = wait.click = wait.notifyClick = true;
        wait.kind = "click";
        wait.reason = "waitClick";
        wait.marker = page ? MessageSlots::ClickMarker::page : MessageSlots::ClickMarker::advance;
        // Preserve the age at capture. leaveScript restores the caller's marker.
        wait.startedMs = clockMs_ - elapsed;
        return true;
    };
    std::uint32_t count;
    if (!in.count(count, maxFrames) || !count) return false;
    frames.reserve(count);
    bool foundClick = false;
    for (unsigned i = 0; i < count; ++i) {
        auto& frame = frames.emplace_back();
        bool binary;
        std::uint32_t size, pos, commands;
        if (!in.string(frame.path) || !in.string(frame.label) || !in.flag(binary) ||
            !in.word(size) || !in.word(pos) || !in.flag(frame.restoreStop) ||
            !in.fields(*frame.locals) || !in.count(commands, maxCommands)) return false;
        // The source belongs to this player's script cache. Never execute
        // a loader, diagnostic hook or user script while checking a frame.
        const auto key = resolvePath(frame.path);
        if (frame.path.empty()) {
            if (binary || !frame.label.empty()) return false;
            frame.kind = Runner::Kind::Commands;
        } else if (binary) {
            auto it = asbCache_.find(key);
            if (it == asbCache_.end()) return false;
            frame.asb = it->second;
            frame.kind = Runner::Kind::Asb;
        } else {
            auto it = ietCache_.find(key);
            if (it == ietCache_.end()) return false;
            frame.iet = it->second;
        }
        if (size != frame.size() || pos > size) return false;
        frame.pos = pos;
        for (unsigned j = 0; j < commands; ++j) {
            auto& tag = frame.reserved.emplace_back();
            std::int32_t line;
            if (!in.string(tag.name) || tag.name.empty() || !in.signedWord(line) ||
                !in.fields(tag.args)) return false;
            tag.line = line;
        }
        if (withClicks) {
            bool parked;
            if (!in.flag(parked) || (frame.restoreStop && i && frames[i - 1].suspendedClick)) return false;
            if (parked) {
                if (i + 1 == count || !readClick(frame.suspendedClick.emplace())) return false;
                foundClick = true;
            }
        }
    }
    return in.rest.empty() && foundClick == withClicks;
}
} // namespace artemis::script_detail
