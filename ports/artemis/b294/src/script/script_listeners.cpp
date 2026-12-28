#include "script_internal.hpp"
#include <artemis/slot_io.hpp>

namespace artemis::script_detail {

bool ScriptListeners::pointer(std::string_view type) {
    return type == "click" || type == "rollover" || type == "rollout" ||
           type == "dragin" || type == "drag" || type == "dragout";
}

bool ScriptListeners::supported(std::string_view type) {
    return pointer(type) || type == "push" || type == "windowbutton" ||
           type == "hidein" || type == "hideout" || type == "backlogin" ||
           type == "backlogout" || type == "dirchg" ||
           type == "controlskipin" || type == "controlskipout" ||
           type == "commandskipin" || type == "commandskipout" ||
           type == "automodein" || type == "automodeout";
}

bool ScriptListeners::repeating(const Fields& args) {
    const auto attribute = args.find("keyrepeat");
    return attribute != args.end() && attribute->second != "0";
}

bool ScriptListeners::change(const std::string& type, const Fields& args, int line, bool add) {
    const auto name = "seton" + type;
    if (type == "push") {
        const auto key = args.find("key");
        if (key == args.end()) return false;
        const auto index = static_cast<std::int32_t>(decimalWord(key->second));
        if (add) {
            auto& table = repeating(args) ? repeats : presses;
            table[index] = {name, args, line};
        } else {
            presses.erase(index);
            repeats.erase(index);
        }
        return true;
    }
    if (type == "windowbutton") {
        const auto button = args.find("button");
        if (button != args.end()) {
            const auto index = static_cast<std::int32_t>(decimalWord(button->second));
            if (add) buttons[index] = {name, args, line};
            else buttons.erase(index);
            return true;
        }
    }
    if (add) named[name] = {name, args, line};
    else named.erase(name);
    return true;
}

namespace {
constexpr unsigned maxBindings = 4096;

bool writeTag(slot::Writer& w, const AsbTag& tag) {
    return w.string(tag.name, 64) && w.word(tag.line) && w.fields(tag.args);
}

bool readTag(slot::Reader& r, AsbTag& tag) {
    std::int32_t line;
    if (!r.string(tag.name, 64) || !r.signedWord(line) || !r.fields(tag.args)) return false;
    tag.line = line;
    return true;
}
} // namespace

bool ScriptListeners::save(std::string& out) const {
    slot::Writer w;
    auto indexed = [&](const Indexed& bindings) {
        if (!w.count(bindings.size(), maxBindings)) return false;
        for (const auto& [index, tag] : bindings)
            if (!w.word(index) || !writeTag(w, tag)) return false;
        return true;
    };
    if (!indexed(presses) || !indexed(repeats) || !indexed(buttons) ||
        !w.count(named.size(), maxBindings)) return false;
    for (const auto& [name, tag] : named)
        if (!w.string(name, 64) || !writeTag(w, tag)) return false;
    out.swap(w.bytes);
    return true;
}

bool ScriptListeners::restore(std::string_view data) {
    if (data.size() > slot::maxSection) return false;
    slot::Reader r(data);
    ScriptListeners next;
    auto indexed = [&](Indexed& bindings, bool window, bool repeat) {
        std::uint32_t count;
        if (!r.count(count, maxBindings)) return false;
        for (unsigned i = 0; i < count; ++i) {
            std::int32_t index;
            AsbTag tag;
            if (!r.signedWord(index) || !readTag(r, tag)) return false;
            const auto key = tag.args.find(window ? "button" : "key");
            if (tag.name != (window ? "setonwindowbutton" : "setonpush") ||
                key == tag.args.end() || static_cast<std::int32_t>(decimalWord(key->second)) != index ||
                (!window && repeating(tag.args) != repeat) ||
                !bindings.emplace(index, std::move(tag)).second) return false;
        }
        return true;
    };
    std::uint32_t count;
    if (!indexed(next.presses, false, false) || !indexed(next.repeats, false, true) ||
        !indexed(next.buttons, true, false) || !r.count(count, maxBindings)) return false;
    for (unsigned i = 0; i < count; ++i) {
        std::string name;
        AsbTag tag;
        if (!r.string(name, 64) || name.compare(0, 5, "seton") || !readTag(r, tag) ||
            name != tag.name) return false;
        const auto type = std::string_view(name).substr(5);
        const auto id = tag.args.find("id");
        if (!supported(type) || type == "push" ||
            (type == "windowbutton" && tag.args.count("button")) ||
            (pointer(type) && id != tag.args.end() && !id->second.empty()) ||
            !next.named.emplace(std::move(name), std::move(tag)).second) return false;
    }
    if (!r.rest.empty()) return false;
    *this = std::move(next);
    return true;
}

} // namespace artemis::script_detail
