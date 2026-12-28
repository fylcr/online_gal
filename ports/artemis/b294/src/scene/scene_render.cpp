// Scene compositor: layers (color/image/text/surface), clipping, shake and transitions.
#include "scene_internal.hpp"

#include <GLES2/gl2.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace artemis::scene {

// Compute one edge at a time, in the same order for display and input.
// An intermediate layer resolves its inherited alpha at composition, but
// does not interrupt the world transform, visibility or nearest mask.
static InheritedLayer forChildren(InheritedLayer inherited, const Layer& layer, bool isolate) {
    inherited.visible = inherited.visible && layer.displayable();
    inherited.alpha = isolate ? 1.f :
        inherited.alpha * std::clamp(layer.alpha / 255.f, 0.f, 1.f);
    if (layer.maskImage) inherited.maskOwner = &layer;
    inherited.transform.append(layer);
    return inherited;
}

InheritedLayer resolveInheritedLayer(const SceneState& state, const Layer& layer) {
    InheritedLayer out;
    std::vector<const Layer*> chain;
    const Layer* current = &layer;
    while (!current->parent.empty()) {
        const auto& id = current->parent;
        current = findLayerConst(state, id);
        if (!current) {
            trace("scene", "layer_parent_missing", id, 0);
            break;
        }
        if (current == &layer || chain.size() >= state.layers.view().size()) {
            trace("scene", "layer_parent_cycle", layer.id, 0);
            out.visible = false;
            return out;
        }
        chain.push_back(current);
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it)
        out = forChildren(out, **it, false);
    return out;
}

void PassBounds::include(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) { full = true; return; }
    if (empty) {
        left = right = x;
        top = bottom = y;
        empty = false;
    } else {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x);
        bottom = std::max(bottom, y);
    }
}

void PassBounds::include(const LayerTransform& matrix, float x, float y, float w, float h) {
    if (full || w <= 0 || h <= 0) return;
    auto corner = [&](float u, float v) {
        matrix.project(u, v);
        include(u, v);
    };
    corner(x, y);
    corner(x + w, y);
    corner(x + w, y + h);
    corner(x, y + h);
}

void PassBounds::merge(const PassBounds& child) {
    full |= child.full;
    if (child.empty || full) return;
    include(child.left, child.top);
    include(child.right, child.bottom);
}

namespace {
// The original loader does not import glScissor. Drive GLctx.scissor from JS
// with decimal numbers only; the surrounding C++ control flow owns the state.
void setScissorRect(int x, int y, int width, int height) {
#ifdef __EMSCRIPTEN__
    const std::string code = "GLctx.scissor(" + std::to_string(x) + "," + std::to_string(y) + "," +
        std::to_string(width) + "," + std::to_string(height) + ");''";
    emscripten_run_script_string(code.c_str());
#else
    (void)x;
    (void)y;
    (void)width;
    (void)height;
#endif
}

// CLayer's software blend stores global opacity as an RGBA byte first.
static float quantizeLayerOpacity(float opacity) {
    return std::floor(opacity * 255.0f + 0.5f) / 255.0f;
}

// A pass applies its owner's tint once, at resolve time. Paint from the
// pinned page even inside a pass: the text tree remains live through publish.
struct Modulation {
    float r = 1, g = 1, b = 1, a = 1, opacity = 1;
};

Modulation modulate(const Layer& layer, float inherited) {
    return {layer.colorR / 255.f, layer.colorG / 255.f, layer.colorB / 255.f,
            layer.colorA / 255.f, (layer.alpha / 255.f) * inherited};
}

TextureRef imageTexture(const SceneState& state, const Layer& layer) {
    TextureRef tex;
    if (!layer.surfaceId.empty()) {
        auto sit = state.surfaces.find(layer.surfaceId);
        if (sit != state.surfaces.end() && sit->second.texture) {
            tex.id = sit->second.texture;
            tex.width = sit->second.width;
            tex.height = sit->second.height;
        }
    } else if (layer.image) {
        tex = *layer.image;
    }
    return tex;
}

// Resolve the displayed animation key once. Bounds and paint must never
// disagree about whether to use the first key, the current key or a crop.
struct Plane {
    LayerTransform transform;
    TextureRef texture;
    float width = 0, height = 0;

    void prepare(const SceneState& state, const Layer& layer, LayerTransform parent) {
        parent.append(layer);
        if (layer.displayFrame) parent.append(*layer.displayFrame);
        transform = parent;
        if (!layer.displayFrame && (layer.kind == LayerKind::color || layer.kind == LayerKind::shape)) {
            width = layer.w;
            height = layer.h;
        } else {
            const Layer& drawable = layer.displayFrame ? *layer.displayFrame : layer;
            texture = imageTexture(state, drawable);
            if (!texture.valid()) return;
            width = drawable.width() != 0 ? drawable.width() : float(texture.width);
            height = drawable.height() != 0 ? drawable.height() : float(texture.height);
        }
    }
};

void drawLayerImage(SceneState& state, const Layer& layer, const Plane& plane, const Modulation& tint) {
    const auto& tex = plane.texture;
    if (!tex.valid() || plane.width <= 0 || plane.height <= 0) return;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    if (layer.uvX || layer.uvY || layer.uvW || layer.uvH) {
        const float ow = layer.originW > 0 ? layer.originW : static_cast<float>(tex.width);
        const float oh = layer.originH > 0 ? layer.originH : static_cast<float>(tex.height);
        u0 = layer.uvX / ow; v0 = layer.uvY / oh;
        u1 = (layer.uvX + (layer.uvW != 0 ? layer.uvW : ow)) / ow;
        v1 = (layer.uvY + (layer.uvH != 0 ? layer.uvH : oh)) / oh;
    }
    auto verts = makeQuad(0, 0, plane.width, plane.height, u0, v0, u1, v1,
                          tint.r, tint.g, tint.b, tint.a, 0, 0, 0, 1, 1, 0, 0);
    plane.transform.project(verts);
    trace("renderer", "image", layer.file, layer.insertOrder);
    drawTriangles(state, verts, tex.id, layer.blend, quantizeLayerOpacity(tint.opacity));
}

void drawLayerColor(SceneState& state, const Layer& layer, const LayerTransform& transform,
                    const Modulation& tint) {
    if (layer.w <= 0 || layer.h <= 0) return;
    auto verts = makeQuad(0, 0, layer.w, layer.h, 0, 0, 1, 1,
                          tint.r, tint.g, tint.b, tint.a, 0, 0, 0, 1, 1, 0, 0);
    transform.project(verts);
    drawTriangles(state, verts, state.whiteTexture, layer.blend, quantizeLayerOpacity(tint.opacity));
}

unsigned compileTransitionShader(GLenum type, const char* src) {
    const GLuint sh = glCreateShader(type);
    if (!sh) return 0;
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[256] = {};
        glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
        trace("scene", "transition_shader_compile_failed", log, 0);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

bool ensureTransitionProgram(SceneState& state) {
    if (state.transitionProgram) return true;
    static const char* kTransitionVS =
        "attribute vec2 a_pos; attribute vec2 a_uv;"
        "uniform float u_screen; uniform float u_screen_h;"
        "varying vec2 v_uv;"
        "void main(){ vec2 p = vec2(a_pos.x / u_screen, a_pos.y / u_screen_h);"
        "gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);"
        "v_uv = a_uv; }";
    static const char* kTransitionFS =
        "precision mediump float;"
        "varying vec2 v_uv;"
        "uniform sampler2D u_history; uniform sampler2D u_rule;"
        "uniform float u_progress; uniform float u_mode; uniform float u_direction;"
        "uniform float u_step; uniform float u_vague;"
        "void main(){"
        "  vec2 uv = v_uv;"
        "  float p = clamp(u_progress, 0.0, 1.0);"
        "  float a = 1.0 - p;"
        "  if (u_mode > 1.5) {"
        "    vec2 dir = u_direction < 0.5 ? vec2(1.,0.) : u_direction < 1.5 ? vec2(0.,1.) : "
        "               u_direction < 2.5 ? vec2(-1.,0.) : vec2(0.,-1.);"
        "    float coord = dot(uv - 0.5, dir) + 0.5;"
        "    if (u_mode > 4.5) coord = fract(coord * 12.0);"
        "    else if (u_mode > 3.5) coord = abs(2.0 * coord - 1.0);"
        "    else if (u_mode > 2.5) uv -= dir * p;"
        "    a = smoothstep(p * 1.02 - 0.02, p * 1.02, coord);"
        "  } else if (u_mode > 0.5) {"
        // Grayscale rule images expand to R=G=B in loadImageTexture.
        // This pass overlays the old scene, so use the unrevealed fraction.
        "    float distanceToEdge = texture2D(u_rule, v_uv).r - u_step;"
        "    if (u_vague > 0.0)"
        "      a = clamp(0.5 + 0.5 * distanceToEdge / u_vague, 0.0, 1.0);"
        "    else a = distanceToEdge > 0.0 ? 1.0 : 0.0;"
        "  }"
        "  vec4 prev = texture2D(u_history, vec2(uv.x, 1.0 - uv.y));"
        "  gl_FragColor = vec4(prev.rgb, prev.a * a);"
        "}";
    const GLuint vs = compileTransitionShader(GL_VERTEX_SHADER, kTransitionVS);
    const GLuint fs = compileTransitionShader(GL_FRAGMENT_SHADER, kTransitionFS);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        trace("scene", "transition_program_failed", "shader", 0);
        return false;
    }
    state.transitionProgram = glCreateProgram();
    if (!state.transitionProgram) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        trace("scene", "transition_program_failed", "program", 0);
        return false;
    }
    glAttachShader(state.transitionProgram, vs);
    glAttachShader(state.transitionProgram, fs);
    glLinkProgram(state.transitionProgram);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(state.transitionProgram, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[256] = {};
        glGetProgramInfoLog(state.transitionProgram, sizeof(log), nullptr, log);
        trace("scene", "transition_program_link_failed", log, 0);
        glDeleteProgram(state.transitionProgram);
        state.transitionProgram = 0;
        return false;
    }
    trace("scene", "transition_program_ready", {}, 0);
    return true;
}

void drawHistoryTransition(SceneState& state, int screenW, int screenH, const Transition& t,
                           const std::string& kind, const TextureRef& ruleTex, bool useRule, double progress) {
    const GLuint program = state.transitionProgram;
    if (!program) return;
    const float sw = static_cast<float>(screenW > 0 ? screenW : 1280);
    const float sh = static_cast<float>(screenH > 0 ? screenH : 720);
    std::vector<Vertex> verts = makeQuad(0.0f, 0.0f, sw, sh, 0.0f, 0.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f);
    glUseProgram(program);
    glBindBuffer(GL_ARRAY_BUFFER, state.vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(Vertex)), verts.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, state.ibo);
    const GLint aPos = glGetAttribLocation(program, "a_pos");
    const GLint aUv = glGetAttribLocation(program, "a_uv");
    const GLsizei stride = static_cast<GLsizei>(sizeof(Vertex));
    if (aPos >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(aPos));
        glVertexAttribPointer(static_cast<GLuint>(aPos), 2, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(Vertex, x)));
    }
    if (aUv >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(aUv));
        glVertexAttribPointer(static_cast<GLuint>(aUv), 2, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(Vertex, u)));
    }
    glUniform1f(glGetUniformLocation(program, "u_screen"), sw);
    glUniform1f(glGetUniformLocation(program, "u_screen_h"), sh);
    glUniform1f(glGetUniformLocation(program, "u_progress"), static_cast<float>(progress));
    if (useRule) {
        // Keep the lead-in negative and the tail above 255. Quantize before
        // normalization so the shader sees the same signed gray levels.
        const int step = static_cast<int>((255 + 2 * t.ruleVague) * progress - t.ruleVague);
        glUniform1f(glGetUniformLocation(program, "u_step"), step / 255.f);
        glUniform1f(glGetUniformLocation(program, "u_vague"), t.ruleVague / 255.f);
        trace("animation", "rule-step", t.file, step);
    }
    const float mode = kind == "blinds" ? 5.f : kind == "curtain" ? 4.f : kind == "slide" ? 3.f :
                       kind == "wipe" ? 2.f : useRule ? 1.f : 0.f;
    glUniform1f(glGetUniformLocation(program, "u_mode"), mode);
    glUniform1f(glGetUniformLocation(program, "u_direction"), static_cast<float>(t.direction));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, state.historyTexture);
    glUniform1i(glGetUniformLocation(program, "u_history"), 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, useRule && ruleTex.valid() ? ruleTex.id : state.whiteTexture);
    glUniform1i(glGetUniformLocation(program, "u_rule"), 1);
    glDisable(GL_SCISSOR_TEST);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, nullptr);
    state.submitted = true;
    // Always leave the pipeline on texture unit 0 for the regular layer shader.
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void drawColorOverlay(SceneState& state, int screenW, int screenH, const Transition& t, float p) {
    float alpha = t.fromTransparent ? (1.0f - p) : p;
    const float sw = static_cast<float>(screenW > 0 ? screenW : 1280);
    const float sh = static_cast<float>(screenH > 0 ? screenH : 720);
    const float r = t.r / 255.0f, g = t.g / 255.0f, b = t.b / 255.0f;
    std::vector<Vertex> verts = makeQuad(0, 0, sw, sh, 0, 0, 1, 1, r, g, b, 1.0f, 0, 0, 0, 1, 1, 0, 0);
    drawTriangles(state, verts, state.whiteTexture, BlendMode::normal, alpha);
}

void drawTransitionOverlay(SceneState& state, Transition& t, int screenW, int screenH) {
    if (!t.active) return;
    const bool ruleKind = t.kind == "rule";
    const double nowMs = ruleKind ? state.host->frame().monotonicMs : state.timeMs;
    double elapsed = nowMs - t.startMs;
    if (ruleKind) {
        // The capture frame shows the initial mask. The first subsequent
        // update starts the clock, even at a variable display cadence.
        if (t.pendingRuleClock && nowMs > t.startMs) {
            t.startMs = nowMs;
            t.pendingRuleClock = false;
        }
        // Quantize both host timestamps before subtraction. Rebasing to a
        // fractional startup time shifts the millisecond boundaries.
        elapsed = std::floor(nowMs) - std::floor(t.startMs);
    }
    double progress = t.durationMs > 0 ? elapsed / t.durationMs : 1.0;
    if (progress >= 1.0) {
        // At completion the freshly rendered scene stays on screen; the next
        // capture will store it as the new history frame.
        t.active = false;
        t.ruleImage.reset();
        if (&t == &state.transition) trace("animation", "transition-end", t.kind);
        return;
    }
    if (progress < 0.0) progress = 0.0;
    const float p = static_cast<float>(progress);
    const std::string kind = lowerAscii(t.kind);
    trace("animation", "progress-ppm", kind, static_cast<std::int64_t>(progress * 1000000));
    const TextureRef ruleTex = t.ruleImage ? *t.ruleImage : TextureRef{};
    if (kind == "color") {
        drawColorOverlay(state, screenW, screenH, t, p);
    } else if (ensureTransitionProgram(state)) {
        drawHistoryTransition(state, screenW, screenH, t, kind, ruleTex, ruleKind, progress);
    } else {
        state.drawError = "cannot initialize transition shader: " + kind;
    }
}

bool bindSurface(Surface& target, int w, int h) {
    // Reusing an old image on resize can leave a complete framebuffer at
    // the wrong size if allocation fails. Attach a fresh image instead.
    if (target.width != w || target.height != h) target.releaseTarget();
    if (!target.texture) glGenTextures(1, &target.texture);
    if (!target.fbo) glGenFramebuffers(1, &target.fbo);
    if (!target.texture || !target.fbo) {
        target.releaseTarget();
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    if (target.width != w || target.height != h) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, target.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.texture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            target.releaseTarget();
            return false;
        }
        target.width = w;
        target.height = h;
    }
    return true;
}

struct PassRegion {
    int x = 0, y = 0, width = 0, height = 0;

    // Keep projection and vertices in logical coordinates. GL's viewport
    // origin is at the lower left; the stage origin is at the upper left.
    int bottomOffset(int screenH) const { return screenH - y - height; }
    void activate(int screenW, int screenH) const {
        glViewport(-x, -bottomOffset(screenH), screenW, screenH);
    }
    std::uint64_t pixels() const { return std::uint64_t(width) * height; }

    PassRegion crop(const PassBounds& b) const {
        if (b.full) return *this;
        if (b.empty) return {};
        // Clip before integer conversion, even for enormous finite poses.
        auto edge = [](float value, int limit) {
            return int(std::clamp(double(value), 0., double(limit)));
        };
        const int left = edge(std::floor(b.left), width), top = edge(std::floor(b.top), height);
        const int right = edge(std::ceil(b.right), width), bottom = edge(std::ceil(b.bottom), height);
        return {left, top, right - left, bottom - top};
    }
};

constexpr std::size_t maxPassDepth = 12;
constexpr std::uint64_t maxPassPixels = (128ull * 1024 * 1024) / 4;

// The stage and all active ancestors are pinned. Discard only deeper
// cached targets, or a previous screenshot's idle logical stage.
bool reserveTarget(SceneState& state, const PassRegion& area, std::size_t level, bool fitted) {
    const auto pixels = [](const Surface& s) { return std::uint64_t(s.width) * s.height; };
    auto total = area.pixels();
    if (level) total += pixels(state.stage);
    for (std::size_t i = 0; i < state.passes.size(); ++i)
        if (i + 1 != level) total += pixels(state.passes[i]);
    while (total > maxPassPixels && state.passes.size() > level) {
        auto& idle = state.passes.back();
        total -= pixels(idle);
        idle.releaseTarget();
        state.passes.pop_back();
    }
    if (total > maxPassPixels && !fitted && level) {
        total -= pixels(state.stage);
        state.stage.releaseTarget();
    }
    if (total > maxPassPixels) return false;
    if (state.passes.size() < level) state.passes.resize(level);
    return bindSurface(level ? state.passes[level - 1] : state.stage, area.width, area.height);
}

bool startPass(SceneState& state, std::size_t depth, const PassRegion& area,
               int screenW, int screenH, bool fitted) {
    if (!reserveTarget(state, area, depth + 1, fitted)) return false;
    area.activate(screenW, screenH);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    return true;
}

// Restore the page target even if a nested effect or resource read fails.
struct RestoreWindow {
    const Frame& frame;
    ~RestoreWindow() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, frame.outputWidth, frame.outputHeight);
        glDisable(GL_SCISSOR_TEST);
    }
};

void presentStage(SceneState& state, const Frame& frame) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, frame.outputWidth, frame.outputHeight);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    // A clear-only black startup frame has no scene content to composite.
    if (!state.submitted && !state.clearColorSet) return;
    const float sw = static_cast<float>(frame.width), sh = static_cast<float>(frame.height);
    const auto view = frame.projection();
    // The vertex shader normalizes by the logical stage dimensions.
    // Leave clipping to GL so the input inverse uses the same fractional edges.
    const float x = sw * (view.left / frame.outputWidth);
    const float y = sh * (view.top / frame.outputHeight);
    auto quad = makeQuad(x, y, sw - 2 * x, sh - 2 * y, 0, 1, 1, 0,
                         1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
    state.activeLayer = nullptr;
    glDisable(GL_BLEND);
    drawTriangles(state, quad, state.stage.texture, BlendMode::premultiplied, 1.f);
    glEnable(GL_BLEND);
    trace("renderer", "fit-stage", {}, frame.number);
}

void captureHistoryFrame(SceneState& state, int screenW, int screenH) {
    if (!state.historyTexture) {
        glGenTextures(1, &state.historyTexture);
        if (!state.historyTexture) {
            trace("scene", "history_texture_failed", {}, 0);
            state.drawError = "cannot allocate transition history texture";
            return;
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, state.historyTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, screenW, screenH, 0);
    state.historyW = screenW;
    state.historyH = screenH;
    glBindTexture(GL_TEXTURE_2D, 0);
}

} // namespace

void renderScene(SceneState& state, RenderPurpose purpose) {
    LayerSet::Visit visit(state.layers);
    const bool captureOnly = purpose == RenderPurpose::capture;
    const Frame& frame = state.host->frame();
    const int screenW = frame.width > 0 ? frame.width : 1280;
    const int screenH = frame.height > 0 ? frame.height : 720;
    state.drawError.clear();
    if (!ensureInit(state)) { state.drawError = "WebGL initialization failed"; return; }
    const RestoreWindow restore{frame};
    state.submitted = false;
    float shakeX = 0, shakeY = 0;
    if (state.timeMs < state.shakeUntilMs && state.shakeAmp > 0) {
        const float amp = static_cast<float>(state.shakeAmp);
        shakeX = amp * std::sin(static_cast<float>(state.timeMs * 0.07));
        shakeY = amp * std::cos(static_cast<float>(state.timeMs * 0.091));
    }
    // Keep each subtree contiguous. Only intermediate layers introduce
    // a new framebuffer; ordinary groups still own their children's order.
    struct Item {
        const Layer* layer;
        InheritedLayer inherited;
        Modulation tint;
        TextSubmission text;
        Plane plane;
        PassRegion region;
    };
    using Group = std::vector<Item>;
    std::unordered_map<const Layer*, Group> groups;
    auto hasPass = [](const Layer& l) { return l.intermediate; };
    const auto& page = state.layers.view();
    const auto* captureTarget = state.captureGroup.empty() ? nullptr : page.find(state.captureGroup);
    if (!captureTarget && !state.captureGroup.empty()) {
        state.drawError = "missing capture layer: " + state.captureGroup;
        return;
    }
    const auto order = page.order(captureTarget);
    if (captureTarget ? order.empty() : order.size() != page.size()) {
        std::vector<bool> seen(page.size());
        for (const auto& entry : order) seen[entry.slot] = true;
        const auto first = std::find(seen.begin(), seen.end(), false) - seen.begin();
        state.drawError = "cyclic parent of layer " + (captureTarget ? captureTarget->id : page[first].id);
        return;
    }

    // Use a copy per depth, not a mutable accumulator shared by siblings.
    // Capture starts with the external world pose but never submits a
    // sibling or enters an intermediate target outside the requested tree.
    struct Branch {
        InheritedLayer inherited;
        const Layer* owner = nullptr;
    };
    std::vector<Branch> stack(1);
    if (captureTarget) stack.front().inherited = resolveInheritedLayer(state, *captureTarget);
    for (const auto& entry : order) {
        stack.resize(entry.depth + 1);
        auto [inherited, owner] = stack.back();
        const auto& layer = page[entry.slot];
        const bool pass = hasPass(layer);
        stack.push_back({forChildren(inherited, layer, pass), pass ? &layer : owner});
        if (!inherited.visible || !layer.displayable()) continue;
        inherited.transform.tx += shakeX;
        inherited.transform.ty += shakeY;
        const auto tint = pass ? Modulation{} : modulate(layer, inherited.alpha);
        groups[owner].push_back({&layer, inherited, tint, {}, {}, {}});
    }

    // Complete the update traversal before clearing the target. In particular,
    // a missing face in a later pass must not leave a half-painted frame.
    const PassRegion stage{0, 0, screenW, screenH};
    auto prepare = [&](auto& self, const Layer* owner, std::size_t depth,
                       PassBounds* parent, std::uint64_t& peak) -> void {
        auto found = groups.find(owner);
        if (found == groups.end()) return;
        for (auto& item : found->second) {
            const auto& layer = *item.layer;
            if (hasPass(layer) && depth >= maxPassDepth) {
                state.drawError = "intermediate render target unavailable: " + layer.id;
                return;
            }
            if (layer.kind == LayerKind::sequence && !layer.displayFrame) {
                state.drawError = "missing animation frame: " + layer.id;
                return;
            }
            PassBounds subtree;
            auto* bounds = hasPass(layer) ? &subtree : parent;
            const Layer& drawable = layer.displayFrame ? *layer.displayFrame : layer;
            // A shader can sample outside the object's quad. An inherited mask
            // uses gl_FragCoord, which would change on a translated target.
            if (bounds && (!layer.shader.empty() || !drawable.shader.empty() ||
                (!drawable.maskImage && !layer.maskImage && item.inherited.maskOwner)))
                bounds->full = true;
            if (drawable.displayable()) {
                if (layer.kind == LayerKind::text) {
                    item.text.prepare(state, layer, item.tint.opacity, item.inherited.transform);
                    if (!state.drawError.empty()) return;
                    if (bounds && !bounds->full) item.text.collect(*bounds);
                } else {
                    item.plane.prepare(state, layer, item.inherited.transform);
                    if (bounds) bounds->include(item.plane.transform, 0, 0, item.plane.width, item.plane.height);
                }
            }
            if (hasPass(layer)) {
                std::uint64_t below = 0;
                self(self, &layer, depth + 1, &subtree, below);
                if (!state.drawError.empty()) return;
                item.region = stage.crop(subtree);
                if (parent) parent->merge(subtree);
                // Only one sibling needs a target at a time. Check the
                // deepest live chain before modifying the displayed frame.
                if (item.region.pixels() > maxPassPixels - below) {
                    state.drawError = "intermediate render target unavailable: " + layer.id;
                    return;
                }
                peak = std::max(peak, item.region.pixels() + below);
            }
        }
    };
    std::uint64_t peak = 0;
    prepare(prepare, nullptr, 0, nullptr, peak);
    if (!state.drawError.empty()) return;
    const bool fitted = captureOnly || frame.outputWidth != screenW || frame.outputHeight != screenH;
    if (fitted && (stage.pixels() > maxPassPixels - peak || !reserveTarget(state, stage, 0, true))) {
        state.drawError = "logical stage framebuffer unavailable";
        return;
    }
    const unsigned root = fitted ? state.stage.fbo : 0;
    glViewport(0, 0, screenW, screenH);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    float cr = state.clearR, cg = state.clearG, cb = state.clearB, ca = state.clearA;
    if (state.captureGroup.empty()) glClearColor(cr, cg, cb, ca);
    else glClearColor(0, 0, 0, 0);
    glDisable(GL_SCISSOR_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
    // A transition can be requested before the first presented frame. Use
    // the actual cleared background as its source, including for rule wipes.
    struct TemporaryHistory {
        SceneState& scene;
        unsigned texture;
        int width, height;
        bool restore = false;
        ~TemporaryHistory() {
            if (!restore) return;
            if (scene.historyTexture) glDeleteTextures(1, &scene.historyTexture);
            scene.historyTexture = texture;
            scene.historyW = width;
            scene.historyH = height;
        }
    } history{state, state.historyTexture, state.historyW, state.historyH};
    if (state.captureGroup.empty() && state.transition.active && state.transition.kind != "color" &&
        (!state.historyTexture || state.historyW != screenW || state.historyH != screenH)) {
        if (captureOnly) {
            history.restore = true;
            state.historyTexture = 0;
        }
        captureHistoryFrame(state, screenW, screenH);
        if (!state.drawError.empty()) return;
    }
    auto paint = [&](const Item& item, const PassRegion& target) {
        const auto& layer = *item.layer;
        const auto& inherited = item.inherited;
        const auto& tint = item.tint;
        const bool inPass = hasPass(layer);
        const Layer& drawable = layer.displayFrame ? *layer.displayFrame : layer;
        if (!drawable.displayable()) return;
        state.screenMask = !drawable.maskImage && !layer.maskImage;
        const auto* owner = state.screenMask ? inherited.maskOwner : drawable.maskImage ? &drawable : &layer;
        state.maskTexture = owner ? owner->maskImage->id : 0;
        if (layer.hasClip) {
            int cx = static_cast<int>(std::lround(layer.clipX));
            int cy = static_cast<int>(std::lround(layer.clipY));
            int cw = static_cast<int>(std::lround(layer.clipW));
            int ch = static_cast<int>(std::lround(layer.clipH));
            glEnable(GL_SCISSOR_TEST);
            setScissorRect(std::max(0, cx + static_cast<int>(shakeX)) - target.x,
                           std::max(0, screenH - (cy + static_cast<int>(shakeY) + ch)) - target.bottomOffset(screenH),
                           std::max(0, cw), std::max(0, ch));
        }
        state.activeLayer = inPass ? nullptr : &layer;
        if (layer.displayFrame && (!drawable.shader.empty() || drawable.negative || drawable.grayscale))
            state.activeLayer = &drawable;
        if (layer.kind == LayerKind::text) {
            item.text.paint(state, layer.blend);
        } else if (layer.displayFrame) {
            drawLayerImage(state, drawable, item.plane, modulate(drawable, tint.opacity));
        } else if (layer.kind == LayerKind::color || layer.kind == LayerKind::shape) {
            drawLayerColor(state, layer, item.plane.transform, tint);
        } else drawLayerImage(state, layer, item.plane, tint);
        state.activeLayer = nullptr;
        if (layer.hasClip) glDisable(GL_SCISSOR_TEST);
    };
    auto compose = [&](auto& self, const Layer* owner, std::size_t depth, const PassRegion& target) -> void {
        const auto found = groups.find(owner);
        if (found == groups.end()) return;
        for (const auto& item : found->second) {
            if (!state.drawError.empty()) break;
            const auto* layer = item.layer;
            if (!hasPass(*layer)) { paint(item, target); continue; }
            const auto& area = item.region;
            if (!area.pixels()) continue;
            if (!startPass(state, depth, area, screenW, screenH, fitted)) {
                state.drawError = "intermediate render target unavailable: " + layer->id;
                break;
            }
            paint(item, area);
            self(self, layer, depth + 1, area);
            glBindFramebuffer(GL_FRAMEBUFFER, depth ? state.passes[depth - 1].fbo : root);
            target.activate(screenW, screenH);
            if (!state.drawError.empty()) break;
            state.maskTexture = 0;
            state.activeLayer = layer;
            const float passAlpha = quantizeLayerOpacity(
                (layer->alpha / 255.0f) * (layer->colorA / 255.0f) * item.inherited.alpha);
            // The pass texture is premultiplied. Scale RGB in the vertex
            // color together with the group alpha; u_alpha scales coverage.
            const float tintR = layer->colorR / 255.0f * passAlpha;
            const float tintG = layer->colorG / 255.0f * passAlpha;
            const float tintB = layer->colorB / 255.0f * passAlpha;
            auto quad = makeQuad(area.x, area.y, area.width, area.height, 0, 1, 1, 0,
                                 tintR, tintG, tintB, 1, 0, 0, 0, 1, 1, 0, 0);
            drawTriangles(state, quad, state.passes[depth].texture,
                          BlendMode::premultiplied, passAlpha);
            state.activeLayer = nullptr;
        }
    };
    compose(compose, nullptr, 0, stage);
    glBindFramebuffer(GL_FRAMEBUFFER, root);
    glDisable(GL_SCISSOR_TEST);
    state.maskTexture = 0;
    if (!state.drawError.empty() || !state.captureGroup.empty()) return;
    if (captureOnly) {
        // A screenshot samples the transition but does not start the next
        // clock, finish a wipe, or replace the previously displayed frame.
        auto transition = state.transition;
        drawTransitionOverlay(state, transition, screenW, screenH);
        glActiveTexture(GL_TEXTURE0);
        return;
    }
    drawTransitionOverlay(state, state.transition, screenW, screenH);
    glActiveTexture(GL_TEXTURE0);
    if (!state.drawError.empty()) return;
    // Only refresh the snapshot when no transition is running; an active
    // transition must keep reading the frame that preceded it.
    if (!state.transition.active) captureHistoryFrame(state, screenW, screenH);
    if (fitted && state.drawError.empty()) presentStage(state, frame);
    if (state.drawError.empty()) {
        // Only current, persistent pages retire their sampled changes.
        // Neither the departing view nor a temporary reflow owns that state.
        for (const auto& group : groups)
            for (const auto& item : group.second)
                if (item.text.current == item.layer) item.layer->acknowledge();
        visit.publish();
    }
}

} // namespace artemis::scene
