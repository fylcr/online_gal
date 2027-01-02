#include "script_internal.hpp"
#include "diagnostics.hpp"

namespace artemis::script_detail {

bool ScriptImpl::dispatchListener(Command action) {
    const auto file = action.get("file"), label = action.get("label");
    const auto handler = action.get("handler");
    const bool transfer = action.args.count("file") || action.args.count("label");
    // A registered push command interrupts an idle runner or an @ wait.
    // Keep the filter synchronous but dispatch the command on its own frame.
    const bool stopped = runnerStopped_ && scriptStatus_ == 0 && !wait_.active && !clickWait_;
    const bool atClick = scriptStatus_ == 1 && clickWait_ && wait_.click && !stack_.empty();
    const bool pushCommand = !transfer && action.name == "setonpush" && !handler.empty() &&
        (stopped || atClick);
    if (!transfer && !pushCommand && (handler.empty() || handler == "calllua")) {
        // A plain Lua notification can be delivered during a wait. It is
        // not a script transfer and must not strand a callback behind it.
        const auto fn = action.get("function", action.get("callback"));
        if (!fn.empty()) return callLuaGlobal(fn, &action.args);
        if (handler.empty()) return true;
    }
    // The layer id identifies the source, not a fallback script label.
    // Missing call and the single byte "0" both select replacement.
    const bool call = action.args.count("call") && action.get("call") != "0";
    const auto transferMode = !transfer ? Transfer::listener : call ? Transfer::call : Transfer::jump;
    AsbTag command;
    if (!handler.empty()) {
        command.name = handler;
        command.args = std::move(action.args);
    }
    if (!enterScript(file, label, transferMode, {}, std::move(command))) return false;
    if (pushCommand && atClick) {
        // The listener is now on top. Park the wait with its caller,
        // without issuing a wait-exit callback for a temporary suspension.
        auto& caller = stack_[stack_.size() - 2];
        caller.suspendedClick = std::exchange(wait_, WaitState{});
        clickWait_ = false;
        scriptStatus_ = 0;
        host_.messageSlots().setClickMarker(MessageSlots::ClickMarker::hidden);
    }
    if (pushCommand) yieldRunner_ = true;
    return true;
}

// Copy the event attributes: the invoked Lua code may change its own listener
// or replace the active script. No iterator into the listener maps survives it.
void ScriptImpl::deliver(const std::string& source, Fields args) {
    if (!L_ || !fatal_.empty() || exiting_) return;
    if (luaDepth_ > 0) { queueEvent({source, std::move(args)}); return; }
    diagnostics::Span span("events", source);
    if (source == "lyevent" && args.count("type") && args.at("type") == "slider" &&
        args.count("var_name") && !args.at("var_name").empty() && args.count("value"))
        setVar(args.at("var_name"), args.at("value"));
    if (source == "httpresponse") {
        const Command response{source, args};
        const auto code = response.get("varname_code"), data = response.get("varname_data");
        if (!code.empty()) setVar(code, response.get("code"));
        if (!data.empty()) setVar(data, response.get("data", response.get("error")));
        // A callback can change its own registration while handling this response.
        const auto fn = httpCallback_;
        if (!fn.empty() && !callLuaGlobal(fn, &args)) fail("missing callback: " + fn);
    }
    if (fatal_.empty() && !exiting_) {
        const int result = callEventFilter(source, args);
        if (result == 1 || result == 2) {
            trace("filtered-event", source, result);
            span.finish(Status::ok);
            return;
        }
        if (exiting_ || !fatal_.empty()) {
            span.finish(fatal_.empty() ? Status::exit : Status::error);
            return;
        }
        // Only registered actions carry script destinations. For instance,
        // surfacefinish.file is a resource name, never an executable script.
        if (source == "lyevent" || source == "rclick" || source.rfind("seton", 0) == 0) {
            lastError_.clear();
            if (!dispatchListener({source, std::move(args)}) && fatal_.empty())
                fail("listener " + source + ": " + (lastError_.empty() ? "not handled" : lastError_));
        } else {
            const Command action{source, args};
            const auto fn = action.get("function", action.get("callback"));
            if (!fn.empty() && !callLuaGlobal(fn, &args)) fail("cannot call " + fn + " for " + source);
        }
    }
    span.finish(fatal_.empty() ? Status::ok : Status::error);
}

void ScriptImpl::fire(const std::string& type, const Fields& args) {
    const auto name = "seton" + type;
    Fields action;
    // An unqualified window binding is a fallback, not button zero.
    auto capture = [&](auto& table, const auto& key) {
        const auto found = table.find(key);
        if (found == table.end()) return false;
        action = found->second.args;
        if (Command{name, action}.flag("once")) table.erase(found);
        return true;
    };
    const auto button = args.find("button");
    const bool targeted = type == "windowbutton" && button != args.end() &&
        capture(listeners_.buttons, static_cast<std::int32_t>(decimalWord(button->second)));
    if (!targeted && !capture(listeners_.named, name)) return;
    for (const auto& [key, value] : args) {
        if (key == "function" || key == "handler" || key == "label" || key == "callback" ||
            key == "file" || key == "call") continue;
        action[key] = value;
    }
    deliver(name, std::move(action));
}

ScriptImpl::KeyEdges ScriptImpl::advanceKeys() {
    // Sample every device before any push handler can inspect another key.
    // Browser repeat opts a handler in; it does not create a new down edge.
    KeyEdges edges;
    auto& [pressed, repeated] = edges;
    for (unsigned key = 0; key < keySamples_.size(); ++key) {
        auto& sample = keySamples_[key];
        pressed[key] = sample.advance();
        repeated[key] = sample.repeatRequested && sample.phase == KeyPhase::hold;
        sample.repeatRequested = false;
        if (key && (pressed[key] || repeated[key])) anyInput_ = true;
    }
    pressed[1] = pressed[1] || pressed[138];
    return edges;
}

void ScriptImpl::dispatchPushes(const KeyEdges& edges) {
    // Dispatch the entire down-edge table before the repeat table. Re-read
    // membership after each callback: Lua can delete, rebind or load a slot.
    auto dispatch = [&](const ScriptListeners::Indexed& table, bool allowRepeat) {
        for (unsigned key = 1; key < keySamples_.size(); ++key) {
            if (exiting_ || !fatal_.empty()) break;
            const bool wheel = key == 136 || key == 137;
            if (wheel ? keySamples_[key].phase != KeyPhase::press
                      : !edges.pressed[key] && !(allowRepeat && edges.repeated[key])) continue;
            anyInput_ = true;
            const auto found = table.find(key);
            if (found == table.end()) continue;
            if (wheel) keySamples_[key].phase = KeyPhase::idle;
            const bool wasYielding = yieldRunner_;
            deliver("setonpush", found->second.args);
            // Once a listener takes control, do not stack a second push
            // above its command or re-dispatch this edge as a repeat.
            if (!wasYielding && yieldRunner_) return false;
        }
        return true;
    };
    if (dispatch(listeners_.presses, false)) dispatch(listeners_.repeats, true);
}

void ScriptImpl::dispatchPointerActions(std::vector<Event> actions) {
    for (auto& action : actions) {
        if (exiting_ || !fatal_.empty()) break;
        diagnostics::delivered(action);
        diagnostics::EventScope layerScope(action);
        if (action.name == "slider-variable") {
            // The image widget binds the integer setter directly. This is
            // neither a script-facing layer event nor a named Lua callback.
            const auto& variable = action.args.at("name");
            setVar(variable, action.args.at("value"));
            trace("slider-variable", variable, static_cast<std::int32_t>(decimalWord(action.args.at("value"))));
        } else if (action.name == "rollover" || action.name == "rollout")
            fire(action.name, action.args);
        else if (luaDepth_ > 0)
            queueEvent(std::move(action));
        else {
            deliver(action.name, std::move(action.args));
            if (action.dragStart) host_.finishDragStart(action.dragStart);
        }
    }
}

std::vector<Event> ScriptImpl::handleEvents() {
    // Defer the global hooks until the layer callbacks have run. Keep the
    // original wire attributes and ordering, including multiple edges.
    std::vector<Event> globalActions;
    bool touchIntercepted = false;
    for (const auto& event : host_.frame().events) {
        if (exiting_ || !fatal_.empty()) break;
        diagnostics::EventScope eventScope(event);
        const auto& name = event.name;
        if (name != "mousedown" && name != "mouseup" && name != "mousemove" &&
            name != "wheel" && name != "keydown" && name != "keyup" &&
            name != "visibilitychange" && name.rfind("touch", 0) != 0) {
            if (name == "lyedit" && charset_ == ScriptCharset::cp932) {
                auto fields = event.args;
                for (const auto key : {"data", "text"}) {
                    auto it = fields.find(key);
                    if (it != fields.end() && !convertText(it->second, TextTarget::script)) {
                        fail("lyedit: " + lastError_);
                        return globalActions;
                    }
                }
                deliver(name, std::move(fields));
            } else if (name == "windowbutton") fire(name, event.args);
            else if (name == "hidein" || name == "hideout" || name == "dirchg" ||
                     name == "backlogin" || name == "backlogout" ||
                     name == "rollover" || name == "rollout") fire(name, event.args);
            else deliver(name, event.args);
            continue;
        }
        if (event.touchMs >= 0) {
            if (!event.touchContinuation) touchIntercepted = interceptInput(event);
            if (touchIntercepted || !event.touchCount) continue;
        } else if (event.canvasMouse && interceptInput(event)) continue;
        const Command input{name, event.args};
        const bool wasDown = mouseDown_, wasVisible = visible_;
        if (name.rfind("touch", 0) == 0) {
            // Always advance the gesture state, but don't send duplicate
            // scene hits or Lua input events for unchanged DOM contacts.
            if (!updateTouch(event) || !event.touchChanged) continue;
        } else {
            updateInputStates(event);
        }
        callHandler("onInputEvent", &event);
        if (name == "mousemove" || name == "mousedown" || name == "mouseup" ||
            name.rfind("touch", 0) == 0) {
            pointerKnown_ = true;
            if (name == "touchcancel") touchCancelled_ = true;
            else if (name == "touchstart" || name == "mousedown" || name == "mousemove") touchCancelled_ = false;
            dispatchPointerActions(host_.pointerActions(event));
            if (exiting_ || !fatal_.empty()) break;
        }
        if (wasVisible != visible_) fire(visible_ ? "hideout" : "hidein", event.args);
        if (!listeners_.named.empty() && (name == "mousedown" || name == "mouseup" || name == "mousemove" ||
                                 name.rfind("touch", 0) == 0) && input.number("button") == 0) {
            const auto blocked = host_.dispatch({"scene.inputBlocked", event.args});
            if (blocked.value != "1") {
                if (!wasDown && mouseDown_) {
                    globalActions.push_back({"click", event.args});
                    globalActions.push_back({"dragin", event.args});
                } else if (wasDown && mouseDown_) globalActions.push_back({"drag", event.args});
                else if (wasDown && !mouseDown_) globalActions.push_back({"dragout", event.args});
            }
        }
    }
    processPendingEvents();
    pollTouchHold();
    return globalActions;
}
} // namespace artemis::script_detail
