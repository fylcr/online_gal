#include "diagnostics.hpp"
#include <artemis/presentation.hpp>
#include "platform.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <emscripten/emscripten.h>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <memory>

namespace artemis {
namespace {
// A waiting component suspends only its own script work. The other components
// still see the same clock and input batch and must finish the current frame.
template<class Callback>
Reply invoke(std::string_view module, std::string_view operation, Callback callback) {
    diagnostics::Span span(module, operation);
    Reply reply = callback();
    if (reply.status == Status::error) trace(module, "error", reply.value);
    else if (reply.status != Status::unhandled) trace(module, "result", operation, reply.value.size());
    span.finish(reply.status);
    return reply;
}

bool stopped(const Reply& r) { return r.status == Status::error || r.status == Status::exit; }

class Runtime final : public Host {
    Frame frame_;
    std::vector<Event> pending_;
    std::unique_ptr<Resources> files_;
    std::unique_ptr<Script> script_;
    std::optional<std::string> pendingEntry_;
    std::unique_ptr<SceneComponent> scene_;
    std::unique_ptr<Media> media_;
    HttpClient http_{*this};
    GLFWwindow* window_ = nullptr;
    bool initialized_ = false, listening_ = false, local_ = false;
    double startMs_ = 0;

    bool fitWindow() {
        // A full-window stage owns the letterbox, even when it is inside an
        // iframe. Only a bounded embed leaves scaling to the page.
        const char* size = emscripten_run_script_string(R"JS((() => {
            const c = Module.canvas;
            if (!c) return '';
        )JS"
#ifdef ARTEMIS_ORIGINAL_LOADER
        R"JS(
            const cssW = Math.max(1, innerWidth), cssH = Math.max(1, innerHeight);
            c.style.width = cssW + 'px';
            c.style.height = cssH + 'px';
        )JS"
#else
        R"JS(
            const stage = c.parentElement;
            const box = stage?.getBoundingClientRect();
            // A fixed inset:0 stage may span fractional CSS pixels. Compare
            // its edges in the same integer CSS units as the window API.
            const fillsWindow = box && box.left === 0 && box.top === 0 &&
                Math.round(box.width) === innerWidth && Math.round(box.height) === innerHeight &&
                getComputedStyle(stage).position === 'fixed';
            let cssW, cssH;
            if (fillsWindow) {
                // The host normally aspect-fits the canvas in CSS. Fill the
                // stage instead so rendering, input and video share one fit.
                if (!Module.artemisRestoreViewport) {
                    const { width, height } = c.style;
                    Module.artemisRestoreViewport = () => {
                        Object.assign(c.style, { width, height });
                        delete Module.artemisRestoreViewport;
                    };
                }
                // Soft fullscreen sizes the canvas from the window, not from
                // 100% of the flex box. Keep the resulting subpixel centering.
                cssW = Math.max(1, innerWidth);
                cssH = Math.max(1, innerHeight);
                if (c.style.width !== cssW + 'px') c.style.width = cssW + 'px';
                if (c.style.height !== cssH + 'px') c.style.height = cssH + 'px';
            } else {
                Module.artemisRestoreViewport?.();
                if (!document.fullscreenElement) return 'embedded';
                ({width: cssW, height: cssH} = c.getBoundingClientRect());
            }
        )JS"
#endif
        R"JS(
            const dpr = globalThis.devicePixelRatio || 1;
            return Math.max(1, Math.floor(cssW * dpr)) + ',' + Math.max(1, Math.floor(cssH * dpr));
        })())JS");
        if (!size || !*size) return false;
        int w = frame_.width, h = frame_.height;
        const bool wasFullWindow = frame_.fullWindow;
        frame_.fullWindow = std::string_view(size) != "embedded";
        if (frame_.fullWindow && (std::sscanf(size, "%d,%d", &w, &h) != 2 || w <= 0 || h <= 0))
            return false;
        if (w != frame_.outputWidth || h != frame_.outputHeight || wasFullWindow != frame_.fullWindow) {
            trace("renderer", "output-size", size);
            const auto resize = "((w,h)=>{const c=Module.canvas;"
                "if(c.width!==w)c.width=w;if(c.height!==h)c.height=h;"
                "if(globalThis.__artemisMediaLayout)for(const s of Object.values(globalThis.__artemisMediaOverlays||{}))"
                "globalThis.__artemisMediaLayout(s);return ''})(" + std::to_string(w) + "," + std::to_string(h) + ")";
            emscripten_run_script_string(resize.c_str());
            frame_.outputWidth = w;
            frame_.outputHeight = h;
        }
        return true;
    }

public:
    HttpClient& http() { return http_; }
    Resources& files() override { return *files_; }
    MessageSlots& messageSlots() override { return *scene_; }
    MessageLayerBinding* messageLayerBinding() override { return script_.get(); }
    void capture(slot::Presentation& out) const override {
        scene_->capture(out);
        media_->capture(out);
    }
    std::unique_ptr<slot::Publication> prepare(const slot::Presentation& data) override {
        auto scene = scene_->prepare(data);
        if (!scene) return {};
        auto media = media_->prepare(data);
        if (!media) return {};
        return slot::onPublish([scene = std::move(scene), media = std::move(media)] {
            // Only the sound device can reject activation. The scene plan
            // has already acquired every lease and cannot fail at this point.
            return media->publish() && scene->publish();
        });
    }
    std::optional<Fields> layerInfo(const std::string& id) const override {
        return scene_->layerInfo(id);
    }
    Fields soundInfo(const std::optional<std::string>& id) const override {
        return media_->soundInfo(id);
    }
    const Frame& frame() const override { return frame_; }
    SkipMode skipMode() const override {
        return script_ ? script_->skipMode() : SkipMode::none;
    }
    std::optional<std::string> setting(const std::string& name) const override {
        if (!script_) return std::nullopt;
        return script_->setting(name);
    }

    std::vector<Event> pointerActions(const Event& input) override {
        return recordActions(scene_->pointerActions(input));
    }

    std::vector<Event> layerActions(const PointerFrame& pointer) override {
        return recordActions(scene_->layerActions(pointer));
    }

    std::optional<DragRequest> startLayerDrag(const std::string& id, float x, float y) override {
        auto request = scene_->startLayerDrag(id, x, y);
        if (request) request->actions = recordActions(std::move(request->actions));
        return request;
    }

    void finishDragStart(std::uint64_t ticket) override { scene_->finishDragStart(ticket); }

    static std::vector<Event> recordActions(std::vector<Event> actions) {
#ifdef ARTEMIS_DIAGNOSTICS
        for (auto& action : actions) {
            diagnostics::posted(action);
            trace("events", "post", action.name, 0);
        }
#endif
        return actions;
    }

    void post(Event event) override {
        diagnostics::posted(event);
        trace("events", "post", event.name, pending_.size());
        pending_.push_back(std::move(event));
    }

    Reply dispatch(const Command& cmd) override {
        diagnostics::Span span("dispatch", cmd.name);
        trace("dispatch", "arguments", cmd.name, cmd.args.size());
        auto reply = invoke("scene", cmd.name, [&] { return scene_->command(cmd); });
        if (reply.status == Status::unhandled) {
            reply = invoke("media", cmd.name, [&] { return media_->command(cmd); });
            if (reply.status == Status::ok && cmd.name == "voice")
                scene_->recordVoice(cmd);
        }
        if (reply.status == Status::unhandled)
            reply = invoke("platform", cmd.name, [&] { return platformCommand(*this, http_, cmd, local_); });
        if (reply.status == Status::unhandled) trace("dispatch", "unhandled", cmd.name);
        span.finish(reply.status);
        return reply;
    }

    Reply replayVoice(Fields args, std::int32_t line) override {
        const Command voice{"voice", std::move(args), line};
        return invoke("media", voice.name, [&] { return media_->command(voice); });
    }

    Reply start(int argc, char** argv) {
#ifdef ARTEMIS_ORIGINAL_LOADER
        // The archived JS allocates 12 + Asyncify.StackSize on every sleep.
        // Its 4 KiB default does not come from our link flags. Reserve the
        // same unwind space as the standalone build, before the first read.
        // Never change a suspended stack or patch the loader on disk.
        const std::string reserve = std::string(R"JS((() => {
            const required = )JS") + std::to_string(ARTEMIS_UNWIND_BYTES) + R"JS(;
            if (typeof Asyncify === 'undefined' || Asyncify.currData != null ||
                Asyncify.state !== Asyncify.State.Normal ||
                !Number.isSafeInteger(Asyncify.StackSize)) return '';
            const before = Asyncify.StackSize;
            Asyncify.StackSize = Math.max(before, required);
            return Asyncify.StackSize >= required ? before + '->' + Asyncify.StackSize : '';
        })())JS";
        const auto* stack = emscripten_run_script_string(reserve.c_str());
        if (!stack || !*stack) return Reply::error("cannot reserve loader Asyncify unwind space");
        trace("scheduler", "asyncify-stack-bytes", stack);
#endif
        files_ = makeResources();
        if (!files_) return Reply::error("cannot initialize resources");
        local_ = argc > 1 && std::string_view(argv[1]) == "--local";
        std::string error;
        if (argc <= 1) {
            if (!files_->mount("/root.pfs", error)) return Reply::error(error);
        } else {
            if (local_ && argc < 3) return Reply::error("missing local resource directory");
            for (int i = local_ ? 2 : 1; i < argc; ++i) {
                if (!files_->mount(argv[i], error)) return Reply::error(error);
            }
        }
        WindowSettings settings;
        if (!readSettings(*files_, settings, error)) return Reply::error(error);
        if (local_) settings.assets = {};
        if (!files_->openCatalog(settings.assets, error)) return Reply::error(error);
        frame_.width = settings.width;
        frame_.height = settings.height;
        frame_.sideCut = settings.sideCut;
        if (!glfwInit()) return Reply::error("GLFW initialization failed");
        initialized_ = true;
        window_ = glfwCreateWindow(frame_.width, frame_.height, "Artemis", nullptr, nullptr);
        if (!window_) return Reply::error("WebGL context creation failed");
        glfwMakeContextCurrent(window_);
        glfwSwapInterval(1);
        frame_.outputWidth = frame_.width;
        frame_.outputHeight = frame_.height;
#ifdef ARTEMIS_ORIGINAL_LOADER
        // The archived page has body margins and a loading-status element.
        emscripten_run_script_string(
            "Object.assign(Module.canvas.style,{position:'fixed',left:'0',top:'0',margin:'0'});''");
#endif
        if (!fitWindow()) return Reply::error("cannot size the browser drawing buffer");
        listening_ = true; // Unregister even a partially installed set on startup failure.
        if (!registerInput(*this)) return Reply::error("input callback registration failed");
        scene_ = makeScene(*this, settings.surfaceCacheBytes);
        media_ = makeMedia(*this);
        if (!scene_ || !media_) return Reply::error("cannot initialize output components");
        script_ = makeScript(*this, settings.debug, settings.charset);
        if (!script_) return Reply::error("cannot create script state");
        pendingEntry_ = std::move(settings.entry);
        files_->beginSaveOpen();
        return Reply::ok();
    }

    Reply advance() {
        glfwPollEvents();
        if (pendingEntry_) {
            // Once the open settles, even an error goes through the normal
            // system-slot read and its existing unavailable-slot handling.
            if (files_->saveOpenPending()) return {Status::wait, {}};
            // Loading the system slot and entry can suspend. Leave input queued
            // and don't count, update or present a scene on this iteration.
            frame_.monotonicMs = emscripten_get_now();
            auto result = invoke("script", "start", [&] { return script_->start(*pendingEntry_); });
            if (!stopped(result)) {
                pendingEntry_.reset();
                startMs_ = emscripten_get_now();
            }
            return result;
        }
        diagnostics::frame(++frame_.number);
        diagnostics::Span span("scheduler", "tick");
        frame_.monotonicMs = std::max(frame_.monotonicMs, emscripten_get_now());
        const double elapsed = frame_.monotonicMs - startMs_;
        frame_.deltaMs = elapsed - frame_.nowMs;
        frame_.nowMs = elapsed;
        if constexpr (diagnostics::enabled) {
            trace("scheduler", "elapsed-us", {}, static_cast<std::int64_t>(elapsed * 1000));
            trace("scheduler", "delta-us", {}, static_cast<std::int64_t>(frame_.deltaMs * 1000));
        }
        if (!fitWindow()) {
            span.finish(Status::error);
            return Reply::error("cannot resize the browser drawing buffer");
        }
        collectWindowEvents(*this);
        frame_.events.clear();
        frame_.events.swap(pending_);
        projectPointerEvents(frame_);
#ifdef ARTEMIS_DIAGNOSTICS
        for (const auto& e : frame_.events) diagnostics::delivered(e);
#endif
        auto result = invoke("script", "update", [&] { return script_->update(); });
        if (!stopped(result)) result = invoke("media", "update", [&] { return media_->update(); });
        if (!stopped(result)) result = invoke("scene", "update", [&] {
            auto movie = media_->presentFullscreen(*scene_);
            return movie.status == Status::unhandled ? scene_->update() : movie;
        });
        if (!stopped(result)) {
            glfwSwapBuffers(window_);
            trace("renderer", "present", {}, frame_.number);
#ifndef ARTEMIS_ORIGINAL_LOADER
            if (frame_.number == 1)
                emscripten_run_script_string("Module['onArtemisState']?.('running');''");
#endif
        }
        span.finish(result.status);
        return result;
    }

    ~Runtime() override {
        http_.close();
        if (listening_) {
            platformCommand(*this, http_, {"capture", {{"enabled", "0"}}}, local_);
            unregisterInput();
        }
        script_.reset();
        media_.reset();
        scene_.reset();
#ifndef ARTEMIS_ORIGINAL_LOADER
        if (window_) emscripten_run_script_string("Module.artemisRestoreViewport?.();''");
#endif
        if (initialized_) glfwTerminate();
    }
};

std::unique_ptr<Runtime> runtime;

int finish(const Reply& result) {
    if (result.status == Status::error) {
        trace("scheduler", "fatal", result.value);
        std::fprintf(stderr, "Artemis: %s\n", result.value.c_str());
    }
    runtime.reset();
#ifndef ARTEMIS_ORIGINAL_LOADER
    if (result.status != Status::error)
        emscripten_run_script_string("Module['onArtemisState']?.('stopped');''");
#endif
    return result.status == Status::error ? 1 : 0;
}

void update() {
    if (!runtime) return;
    try {
        const auto reply = runtime->advance();
        if (!stopped(reply)) return;
        finish(reply);
    } catch (const std::exception& ex) {
        finish(Reply::error(ex.what()));
    }
    // Both generations of the Emscripten loader expose pause in their own
    // lexical scope. The older wire ABI has no cancel_main_loop import.
    emscripten_run_script_string(
        "(typeof MainLoop !== 'undefined' ? MainLoop : Browser.mainLoop).pause();''");
}
} // namespace

HttpClient* HttpClient::current() {
    return runtime ? &runtime->http() : nullptr;
}

int run(int argc, char** argv) {
    try {
        runtime = std::make_unique<Runtime>();
        const auto reply = invoke("scheduler", "start", [&] { return runtime->start(argc, argv); });
        if (stopped(reply)) return finish(reply);
        emscripten_set_main_loop(update, 0, false);
        return 0;
    } catch (const std::exception& ex) {
        return finish(Reply::error(ex.what()));
    }
}
} // namespace artemis

int main(int argc, char** argv) { return artemis::run(argc, argv); }
