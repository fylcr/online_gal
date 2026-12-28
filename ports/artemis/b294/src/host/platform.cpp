#include "platform.hpp"

#include <emscripten/emscripten.h>
#include <cstdio>

namespace artemis {
Reply convertEncoding(const Command& cmd);
namespace {
// Only decimal pointers and trusted source literals enter eval. Script-provided
// text is read as data in the host, never parsed as JavaScript or HTML.
std::string browser(const std::string& text, const char* operation, const std::string& initial = {}) {
    const auto address = reinterpret_cast<std::uintptr_t>(text.c_str());
    const auto initialAddress = reinterpret_cast<std::uintptr_t>(initial.c_str());
    const auto expression = "((text,initial)=>{" + std::string(operation) + "})(UTF8ToString(" +
                            std::to_string(address) + "),UTF8ToString(" + std::to_string(initialAddress) + "))";
    const char* value = emscripten_run_script_string(expression.c_str());
    return value ? value : "";
}
} // namespace

Reply showDialog(const Command& cmd) {
    // The two non-editing forms take just the message. In the editing form
    // the title and message are the prompt label and the initial contents.
    const auto message = cmd.get("message");
    std::string result;
    if (cmd.args.count("textfield")) {
        result = browser(cmd.get("title"),
            "try{const v=window.prompt(text,initial);return v===null?'0':'1'+v}catch{return ''}", message);
    } else if (cmd.args.count("varname")) {
        result = browser(message, "try{return window.confirm(text)?'1':'0'}catch{return ''}");
    } else {
        result = browser(message, "try{window.alert(text);return '1'}catch{return ''}");
    }
    if (result.empty()) return Reply::error("browser dialog unavailable");
    return Reply::ok(std::move(result));
}

Reply platformCommand(Host& host, HttpClient& http, const Command& cmd, bool local) {
    if (cmd.name == "convertEncoding") return convertEncoding(cmd);
    if (cmd.name == "callnative") {
        // The web script uses callnative as a small host API. Do not eval
        // methods supplied by packages or load native desktop plug-ins.
        if (!cmd.get("module").empty()) return Reply::error("desktop module unavailable on web");
        auto method = cmd.get("method");
        if (!method.empty() && method.back() == ';') method.pop_back();
        if (method == "navigator.platform") return Reply::ok(browser({}, "return navigator.platform??''"));
        if (method == "navigator.userAgent") return Reply::ok(browser({}, "return navigator.userAgent??''"));
        const std::string guard = "if(artemis_fullscreen_video!==null){artemis_fullscreen_video.";
        if (method == guard + "pause();artemis_fullscreen_video.src='';artemis_fullscreen_video=null;}")
            return host.dispatch({"media.browser_stop", {}});
        const auto volume = guard + "volume=";
        constexpr std::string_view suffix = ";artemis_fullscreen_video.muted=false;}";
        if (method.size() > volume.size() + suffix.size() && method.compare(0, volume.size(), volume) == 0 &&
            method.compare(method.size() - suffix.size(), suffix.size(), suffix) == 0) {
            auto value = method.substr(volume.size(), method.size() - volume.size() - suffix.size());
            // Only accept a numeric literal. Never interpolate the expression
            // into JS, even when it has the expected prefix and suffix.
            if (value.find_first_not_of("0123456789.eE+- \t") != value.npos)
                return Reply::error("invalid video volume");
            return host.dispatch({"media.browser_volume", {{"volume", std::move(value)}}});
        }
        return Reply::error("unknown web host operation");
    }
    if (cmd.name == "capture") {
        const auto result = browser(cmd.get("enabled"),
            "const c=Module.canvas;if(!c||!c.setPointerCapture)return '0';"
            "const key='__artemisCapture';"
            "if(c[key]){c.removeEventListener('pointerdown',c[key]);delete c[key];}"
            "if(text==='1'){c[key]=e=>{if(e.pointerType==='mouse')c.setPointerCapture(e.pointerId);};"
            "c.addEventListener('pointerdown',c[key]);}return '1'");
        return result == "1" ? Reply::ok(result) : Reply::error("pointer capture unavailable");
    }
    if (cmd.name == "fullscreen") return Reply::ok(browser({}, "return document.fullscreenElement?'1':'0'"));
    if (cmd.name == "dumpMemoryStatus") {
        const auto bytes = browser({}, "return String(HEAPU8.byteLength)");
        std::fprintf(stderr, "Artemis linear memory: %s bytes\n", bytes.c_str());
        return Reply::ok(bytes);
    }
    if (cmd.name == "exit") return {Status::exit, {}};
    if (cmd.name == "debug" || cmd.name == "debugprint") {
        const auto text = cmd.get("message", cmd.get("text", cmd.get("1")));
        std::fprintf(stderr, "%s\n", text.c_str());
        return Reply::ok();
    }
    if (cmd.name == "caption") {
        return Reply::ok(browser(cmd.get("title", cmd.get("text")), "document.title=text;return '1'"));
    }
    if (cmd.name == "mouse") {
        host.post({"mousemove", {{"x", cmd.get("left", "-1")}, {"y", cmd.get("top", "-1")},
                                {"buttons", "0"}}});
        return Reply::ok();
    }
    if (cmd.name == "httpget" || cmd.name == "httppost") {
        if (local) return Reply::error("HTTP disabled for local packages");
        return http.send(cmd);
    }
    if (cmd.name == "openbrowser" || cmd.name == "callShellExecute") {
        if (local) return Reply::error("navigation disabled for local packages");
        const auto url = cmd.get("url", cmd.get("file"));
        if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0)
            return Reply::error("only web links are supported");
        return Reply::ok(browser(url,
            "if(!window.confirm('Open link?\\n'+text)) return '0';"
            "const a=document.createElement('a');a.href=text;a.target='_blank';"
            "a.rel='noopener noreferrer';a.click();return '1'"));
    }
    if (cmd.name == "writeClipboard") {
        return Reply::ok(browser(cmd.get("text", cmd.get("1")),
            "const el=document.createElement('textarea');el.value=text;"
            "document.body.appendChild(el);el.select();try {"
            "return document.execCommand('copy')?'1':'0';}finally{el.remove()}"));
    }
    if (cmd.name == "vibrate") {
        return Reply::ok(browser(cmd.get("time", "0"),
            "return navigator.vibrate?.(Math.max(0,Math.min(10000,Number(text))))?'1':'0'"));
    }
    return {};
}
} // namespace artemis
