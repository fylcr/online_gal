// Scene compositor: layers (color/image/text/surface), clipping, shake and transitions.
#include "scene_internal.hpp"

#include <GLES2/gl2.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace artemis::scene {

double Transition::tweenProgress(double monotonicMs) const noexcept {
    // The start sample precedes the endpoint test, even for a zero-length fade.
    if (pendingTweenClock) return 0.0;
    const double elapsed = std::floor(monotonicMs) - std::floor(startMs);
    if (elapsed <= 0.0) return 0.0;
    return elapsed >= durationMs ? 1.0 : elapsed / durationMs;
}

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

// A retained image may next be painted on the stage or on a resized window.
// Freeze each local pose once, in parent-first order. Composing the viewport
// after flattening the stage corners loses the rounding at each pivot.
struct WindowPoses {
    struct Step {
        std::size_t parent;
        GlyphPose pose;
        float ax, ay;
        bool flipH, flipV;
    };
    std::vector<Step> steps;
    float shakeX = 0, shakeY = 0;

    std::size_t sample(std::size_t parent, const Layer& layer) {
        steps.push_back({parent, {layer.x, layer.y, 1, layer.scaleX, layer.scaleY, layer.rotationDegrees},
                         layer.anchorX, layer.anchorY, layer.flipH, layer.flipV});
        return steps.size(); // slot zero is the viewport
    }

    using Matrices = std::vector<LayerTransform>;
    Matrices project(const Frame& frame) const {
        if (steps.empty()) return {};
        const auto view = frame.projection();
        Matrices out;
        out.reserve(steps.size() + 1);
        out.push_back({view.scale, 0, view.left + view.scale * shakeX,
                       0, view.scale, view.top + view.scale * shakeY});
        for (const auto& step : steps) {
            auto matrix = out[step.parent];
            matrix.append(step.pose, step.ax, step.ay, step.flipH, step.flipV);
            out.push_back(matrix);
        }
        return out;
    }
};

// Keep the submitted values, not pointers into the next working page.
// Texture leases distinguish a replacement from a reused numeric GL name.
struct PageQuad {
    std::vector<Vertex> vertices;
    ImageLease image;
    float opacity = 1;
    std::size_t windowPose = 0;
    std::vector<Vertex> localVertices{};

    // Stage reuse depends only on logical pixels, never the display size.
    bool operator==(const PageQuad& other) const {
        return image == other.image && opacity == other.opacity &&
            std::equal(vertices.begin(), vertices.end(), other.vertices.begin(), other.vertices.end(),
                [](const Vertex& a, const Vertex& b) {
                    return a.x == b.x && a.y == b.y && a.u == b.u && a.v == b.v &&
                           a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
                });
    }
    void paint(SceneState& state, const WindowPoses::Matrices& window) const {
        if (vertices.empty()) return;
        const unsigned texture = image ? image->textureId(state.drawError) : state.whiteTexture;
        if (!texture) return;
        if (windowPose && state.projectToWindow) {
            auto projected = localVertices;
            window[windowPose].project(projected);
            drawTargetTriangles(state, projected, texture, BlendMode::normal, opacity);
            return;
        }
        drawTriangles(state, vertices, texture, BlendMode::normal, opacity);
    }
};

struct PagePass {
    Surface target;
    std::vector<PageQuad> inputs;
    // A moving group can repaint into storage transferred by recycleTargets.
    // Its geometry is new, but neither the framebuffer nor a sampled file
    // may need allocation on this first full window frame.
    bool canRepaintFrom(const PagePass& prior, int width, int height) const {
        return target.texture && target.fbo && target.width == width && target.height == height &&
            std::equal(inputs.begin(), inputs.end(), prior.inputs.begin(), prior.inputs.end(),
                [](const PageQuad& next, const PageQuad& old) {
                    return next.image == old.image && (!next.image || next.vertices.empty() || !old.vertices.empty());
                });
    }
    ~PagePass() { target.releaseTarget(); }
};

struct PresentedPage {
    struct Item {
        PageQuad quad;
        std::shared_ptr<PagePass> pass;
        std::unique_ptr<TextPage> text;
    };
    std::vector<Item> items;
    WindowPoses windowPoses;
    int width = 0, height = 0;
    std::uint64_t pixels = 0;
    bool replayable = true;

    bool canReplay(int w, int h) const { return replayable && width == w && height == h; }

    // Keep the two sides of a moving wipe independently writable. Transfer
    // storage only after the replacement page is complete, never from a
    // group still referenced by a sibling, the other page or a cache hit.
    void recycleTargets(const std::shared_ptr<PresentedPage>& previous) {
        if (!previous || previous.use_count() != 1 || previous->width != width || previous->height != height) return;
        const auto count = std::min(items.size(), previous->items.size());
        for (std::size_t i = 0; i < count; ++i) {
            auto& next = items[i].pass;
            const auto& prior = previous->items[i].pass;
            if (!next || next->target.texture || !prior || prior.use_count() != 1) continue;
            std::swap(next->target, prior->target);
            next->target.dirty = true;
        }
    }

    // A layout between glyphs submits no ink, but remains a live input
    // to the grouped page. Do not freeze the stage around it.
    bool liveLayout = false;

    // Flat image stacks also qualify for retention without a group.
    bool imageStack() const {
        return items.size() > 1 && std::all_of(items.begin(), items.end(), [](const Item& item) {
            return !item.pass && !item.text && item.quad.image && !item.quad.image->privatePixels;
        });
    }
    bool imageGroups() const {
        if (!pixels || liveLayout) return false;
        const auto imageInput = [](const PageQuad& q) {
            // A container can contribute no quad of its own.
            return q.vertices.empty() || (q.image && !q.image->privatePixels);
        };
        return std::all_of(items.begin(), items.end(), [&](const Item& item) {
            if (item.text) return false;
            if (!item.pass) return imageInput(item.quad);
            const auto& inputs = item.pass->inputs;
            return std::all_of(inputs.begin(), inputs.end(), imageInput);
        });
    }
    // Keep the old window until any new uploads, targets or text have
    // succeeded. A pose change alone does not invalidate the resources.
    bool readyForWindow(const PresentedPage& prepared) const {
        return width == prepared.width && height == prepared.height &&
            std::equal(items.begin(), items.end(), prepared.items.begin(), prepared.items.end(),
                [this](const Item& next, const Item& prior) {
                    if (next.text || prior.text || next.quad.image != prior.quad.image) return false;
                    if (next.pass == prior.pass) return !next.pass || !next.pass->target.dirty;
                    return next.pass && prior.pass && next.pass->canRepaintFrom(*prior.pass, width, height);
                });
    }
    bool sameComposition(const PresentedPage& previous, bool fade) const {
        if (width != previous.width || height != previous.height) return false;
        if (!imageStack() && !(fade && imageGroups() && !previous.liveLayout)) return false;
        // matchingPass only shares a clean target with identical ordered
        // inputs. Compare its resolve separately, including tint and alpha.
        return std::equal(items.begin(), items.end(), previous.items.begin(), previous.items.end(),
            [](const Item& a, const Item& b) {
                return a.pass == b.pass && a.quad == b.quad;
            });
    }
};

void SceneState::flipPage() {
    if (!layers.flip() || !presentedPage || !presentedPage->replayable) return;
    // A registered back sampler can still require a logical copy of the window.
    for (const auto& entry : shaders)
        if (entry.second.uniforms.count("textureBack")) return;
    // The committed tree supplies the next transition source. Drop direct
    // draws before a rule read can suspend, but keep pass slots and inputs
    // intact so unchanged groups do not need another offscreen draw.
    presentedPage->replayable = false;
    for (auto& item : presentedPage->items)
        if (!item.pass) item = {};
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

std::vector<Vertex> localImageVertices(const Layer& layer, const Plane& plane, const Modulation& tint) {
    const auto& tex = plane.texture;
    if (!tex.valid() || plane.width <= 0 || plane.height <= 0) return {};
    float u0 = 0, v0 = 0, u1 = tex.uExtent(), v1 = 1;
    if (layer.uvX || layer.uvY || layer.uvW || layer.uvH) {
        const float ow = layer.originW > 0 ? layer.originW : static_cast<float>(tex.width);
        const float oh = layer.originH > 0 ? layer.originH : static_cast<float>(tex.height);
        const float stored = ow == tex.width ? float(tex.storageWidth()) : ow / tex.uExtent();
        u0 = layer.uvX / stored; v0 = layer.uvY / oh;
        u1 = (layer.uvX + (layer.uvW != 0 ? layer.uvW : ow)) / stored;
        v1 = (layer.uvY + (layer.uvH != 0 ? layer.uvH : oh)) / oh;
    }
    return makeQuad(0, 0, plane.width, plane.height, u0, v0, u1, v1,
                    tint.r, tint.g, tint.b, tint.a, 0, 0, 0, 1, 1, 0, 0);
}

void drawLayerImage(SceneState& state, const Layer& layer, const Plane& plane, const Modulation& tint,
                    const LayerTransform* window) {
    auto verts = localImageVertices(layer, plane, tint);
    if (verts.empty()) return;
    (window ? *window : plane.transform).project(verts);
    trace("renderer", "image", layer.file, layer.insertOrder);
    const auto submit = window ? drawTargetTriangles : drawTriangles;
    const auto texture = plane.texture.textureId(state.drawError);
    if (texture) submit(state, verts, texture, layer.blend, quantizeLayerOpacity(tint.opacity));
}

std::vector<Vertex> colorVertices(const Layer& layer, const LayerTransform& transform, const Modulation& tint) {
    if (layer.w <= 0 || layer.h <= 0) return {};
    auto verts = makeQuad(0, 0, layer.w, layer.h, 0, 0, 1, 1,
                          tint.r, tint.g, tint.b, tint.a, 0, 0, 0, 1, 1, 0, 0);
    transform.project(verts);
    return verts;
}

void drawLayerColor(SceneState& state, const Layer& layer, const LayerTransform& transform,
                    const Modulation& tint) {
    drawTriangles(state, colorVertices(layer, transform, tint), state.whiteTexture, layer.blend,
                  quantizeLayerOpacity(tint.opacity));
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
        "uniform float u_screen; uniform float u_screen_h; uniform float u_topDown;"
        "varying highp vec2 v_uv;"
        "void main(){ vec2 p = vec2(a_pos.x / u_screen, a_pos.y / u_screen_h);"
        "float y = p.y * 2.0 - 1.0;"
        "gl_Position = vec4(p.x * 2.0 - 1.0, u_topDown > 0.5 ? y : -y, 0.0, 1.0);"
        "v_uv = a_uv; }";
    static const char* kTransitionFS =
        "precision mediump float;"
        "varying highp vec2 v_uv;"
        "uniform sampler2D u_page; uniform sampler2D u_rule; uniform float u_pageTopDown;"
        "uniform bool u_revealPage;"
        "uniform float u_progress; uniform float u_mode; uniform float u_direction;"
        "uniform highp float u_step, u_vague, u_ruleUScale; uniform float u_ruleAlpha;"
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
        // Single-channel rules use alpha. Color rules keep their red input.
        "    highp vec4 mask = texture2D(u_rule, vec2(v_uv.x * u_ruleUScale, v_uv.y));"
        "    highp float gray = u_ruleAlpha > 0.5 ? mask.a : mask.r;"
        "    if (u_revealPage) {"
        "      highp float delta = u_step + u_vague - gray;"
        "      highp float coverage = u_vague > 0.0 ? clamp(delta / (2.0 * u_vague), 0.0, 1.0)"
        "                                            : step(gray, u_step);"
        "      highp vec4 page = texture2D(u_page, v_uv);"
        "      gl_FragColor = vec4(page.rgb, page.a * coverage); return;"
        "    }"
        "    float distanceToEdge = gray - u_step;"
        "    if (u_vague > 0.0)"
        "      a = clamp(0.5 + 0.5 * distanceToEdge / u_vague, 0.0, 1.0);"
        "    else a = distanceToEdge > 0.0 ? 1.0 : 0.0;"
        "  }"
        "  vec4 prev = texture2D(u_page, u_pageTopDown > 0.5 ? uv : vec2(uv.x, 1.0 - uv.y));"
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

void drawTransitionQuad(SceneState& state, int screenW, int screenH, const Transition& t,
                        const std::string& kind, std::vector<Vertex>&& quad,
                        bool revealPage) {
    const GLuint program = state.transitionProgram;
    if (!program) return;
    // Own the upload across GL calls: unwinding a uniform update must
    // release it here, inside the loader's invoke_vif exception boundary.
    const auto verts = std::move(quad);
    const bool useRule = kind == "rule";
    const float sw = static_cast<float>(screenW > 0 ? screenW : 1280);
    const float sh = static_cast<float>(screenH > 0 ? screenH : 720);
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
    // A resize or a save capture can change the destination without
    // changing the row order of the frozen source.
    glUniform1f(glGetUniformLocation(program, "u_topDown"), state.topDownTarget ? 1.f : 0.f);
    glUniform1f(glGetUniformLocation(program, "u_pageTopDown"), revealPage || state.historyTopDown ? 1.f : 0.f);
    glUniform1i(glGetUniformLocation(program, "u_revealPage"), revealPage);
    glUniform1f(glGetUniformLocation(program, "u_progress"), static_cast<float>(t.sampledProgress));
    const auto* rule = useRule ? t.ruleImage.get() : nullptr;
    if (useRule) {
        // Keep the lead-in negative and the tail above 255. Quantize before
        // normalization so the shader sees the same signed gray levels.
        const int step = static_cast<int>((255 + 2 * t.ruleVague) * t.sampledProgress - t.ruleVague);
        glUniform1f(glGetUniformLocation(program, "u_ruleUScale"), rule ? rule->uExtent() : 1.f);
        glUniform1f(glGetUniformLocation(program, "u_step"), step / 255.f);
        glUniform1f(glGetUniformLocation(program, "u_vague"), t.ruleVague / 255.f);
        trace("animation", "rule-step", t.file, step);
    }
    const float mode = kind == "blinds" ? 5.f : kind == "curtain" ? 4.f : kind == "slide" ? 3.f :
                       kind == "wipe" ? 2.f : useRule ? 1.f : 0.f;
    glUniform1f(glGetUniformLocation(program, "u_mode"), mode);
    glUniform1f(glGetUniformLocation(program, "u_direction"), static_cast<float>(t.direction));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, revealPage ? state.stage.texture : state.historyTexture);
    glUniform1i(glGetUniformLocation(program, "u_page"), 0);
    // Resolving the rule can bind on unit 1 even before the draw.
    state.whiteMaskBound = false;
    glActiveTexture(GL_TEXTURE1);
    bool sampleAlpha = false;
    const unsigned ruleTexture = rule && rule->valid() ? rule->ruleTextureId(state.drawError, sampleAlpha) : state.whiteTexture;
    if (!ruleTexture) {
        glActiveTexture(GL_TEXTURE0);
        return;
    }
    glBindTexture(GL_TEXTURE_2D, ruleTexture);
    glUniform1i(glGetUniformLocation(program, "u_rule"), 1);
    if (useRule) glUniform1f(glGetUniformLocation(program, "u_ruleAlpha"), sampleAlpha ? 1.f : 0.f);
    glDisable(GL_SCISSOR_TEST);
    if (revealPage) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA, GL_ONE);
    else glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    drawBoundQuad();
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

void sampleTransition(const SceneState& state, Transition& t) {
    if (!t.active) return;
    if (t.usesTweenClock()) {
        t.sampledProgress = t.tweenProgress(state.host->frame().monotonicMs);
    } else {
        const double elapsed = state.timeMs - t.startMs;
        t.sampledProgress = t.durationMs > 0 ? std::clamp(elapsed / t.durationMs, 0.0, 1.0) : 1.0;
    }
}

bool needsOverlay(const Transition& t) {
    return t.active && t.sampledProgress < 1.0;
}

void commitTransition(SceneState& state, Transition& t) {
    if (!t.active) return;
    if (t.pendingTweenClock && state.host->frame().monotonicMs > t.startMs) {
        t.startMs = state.host->frame().monotonicMs;
        t.pendingTweenClock = false;
    }
    if (t.sampledProgress >= 1.0) {
        // At completion the freshly rendered scene stays on screen; the next
        // capture will store it as the new history frame.
        t.active = false;
        t.ruleImage.reset();
        t.movingSource.reset();
        if (&t == &state.transition) trace("animation", "transition-end", t.kind);
        return;
    }
    trace("animation", "progress-ppm", t.kind, static_cast<std::int64_t>(t.sampledProgress * 1000000));
}

void drawTransitionOverlay(SceneState& state, Transition& t, int screenW, int screenH) {
    sampleTransition(state, t);
    commitTransition(state, t);
    if (!t.active) return;
    const std::string kind = lowerAscii(t.kind);
    if (kind == "color") {
        drawColorOverlay(state, screenW, screenH, t, static_cast<float>(t.sampledProgress));
    } else if (ensureTransitionProgram(state)) {
        auto quad = makeQuad(0, 0, screenW, screenH, 0, 0, 1, 1,
                             1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
        drawTransitionQuad(state, screenW, screenH, t, kind, std::move(quad), false);
    } else {
        state.drawError = "cannot initialize transition shader: " + kind;
    }
}

// Only remember the window, never a recyclable framebuffer name. Passes
// set their own viewport (including cropped origins) after binding, and
// may fail between the bind and the first draw.
void bindPassTarget(SceneState& state, unsigned target) {
    state.windowTargetSize.reset();
    glBindFramebuffer(GL_FRAMEBUFFER, target);
}

void activateWindow(SceneState& state, const Frame& frame) {
    const std::pair size{frame.outputWidth, frame.outputHeight};
    if (state.windowTargetSize == size) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, frame.outputWidth, frame.outputHeight);
    state.windowTargetSize = size;
}

bool bindSurface(SceneState& state, Surface& target, int w, int h) {
    // Reusing an old image on resize can leave a complete framebuffer at
    // the wrong size if allocation fails. Attach a fresh image instead.
    if (target.width != w || target.height != h) target.releaseTarget();
    if (!target.texture) glGenTextures(1, &target.texture);
    if (!target.fbo) glGenFramebuffers(1, &target.fbo);
    if (!target.texture || !target.fbo) {
        target.releaseTarget();
        return false;
    }
    bindPassTarget(state, target.fbo);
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

    // Cropped textures grow from logical row zero, whereas glReadPixels
    // and the window grow from the bottom of the logical stage.
    int rowOffset(int screenH, bool topDown) const {
        return topDown ? y : screenH - y - height;
    }
    void activate(SceneState& state, int screenW, int screenH, bool topDown) const {
        state.topDownTarget = topDown;
        glViewport(-x, -rowOffset(screenH, topDown), screenW, screenH);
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

// A prepared blank can have a real advance without submitting a glyph.
// Only a settled, measured layout entirely outside the logical page is
// inert. An empty line has no such bounds, and reflow is not published.
bool settledOutside(const TextSubmission& text, const Layer& layer, const PassRegion& stage) {
    if (text.current != &layer || text.departing || layer.textBusy() || layer.pendingPrint || layer.changes())
        return false;
    PassBounds bounds;
    text.collect(bounds);
    return !bounds.empty && !bounds.full && (bounds.right <= 0 || bounds.bottom <= 0 ||
        bounds.left >= stage.width || bounds.top >= stage.height);
}

constexpr std::size_t maxPassDepth = 12;
constexpr std::uint64_t maxPassPixels = (128ull * 1024 * 1024) / 4;

// The stage and all active ancestors are pinned. Discard only deeper
// cached targets, or a previous screenshot's idle logical stage.
bool reserveTarget(SceneState& state, const PassRegion& area, std::size_t level, bool fitted) {
    const auto pixels = [](const Surface& s) { return std::uint64_t(s.width) * s.height; };
    auto total = area.pixels() + (state.presentedPage ? state.presentedPage->pixels : 0);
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
    return bindSurface(state, level ? state.passes[level - 1] : state.stage, area.width, area.height);
}

void clearSceneTarget() {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
}

bool startPass(SceneState& state, std::size_t depth, const PassRegion& area,
               int screenW, int screenH, bool fitted) {
    if (!reserveTarget(state, area, depth + 1, fitted)) return false;
    area.activate(state, screenW, screenH, true);
    clearSceneTarget();
    return true;
}

// Restore the page target even if a nested effect or resource read fails.
struct RestoreWindow {
    SceneState& state;
    const Frame& frame;
    ~RestoreWindow() {
        state.projectToWindow = false;
        state.topDownTarget = false;
        activateWindow(state, frame);
    }
};

enum class PageTarget { window, transitionBase, logicalStage, ruleSource, fadeSource };

// Window bars are independent of the stage transform and drawn last.
void drawBars(SceneState& state, const Frame& frame, PageTarget target = PageTarget::window) {
    const auto view = frame.projection();
    const int x = std::max(0, int(std::lround(view.left)));
    const int y = std::max(0, int(std::lround(view.top)));
    if (!x && !y) return;
    const int w = x ? x : frame.outputWidth, h = y ? y : frame.outputHeight;
    auto& bar = state.letterbox;
    if (bar.width != w || bar.height != h) {
        Bytes pixels(std::size_t(w) * h * 4);
        for (std::size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
        glActiveTexture(GL_TEXTURE0);
        if (!uploadImageTexture(pixels.data(), w, h, bar, ImagePadding::transparent) ||
            !textureTransferSucceeded()) {
            state.drawError = "cannot upload window bars";
            return;
        }
    }
    // Fail the source submission on an upload error, before publishing it.
    if (target == PageTarget::ruleSource || target == PageTarget::fadeSource) return;
    state.projectToWindow = true;
    auto paint = [&](int left, int top) {
        auto quad = makeQuad(left, top, w, h, 0, 0, bar.uExtent(), 1, 1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
        drawTargetTriangles(state, quad, bar.id, BlendMode::normal, 1.f);
    };
    paint(0, 0);
    paint(frame.outputWidth - w, frame.outputHeight - h);
    state.projectToWindow = false;
}

// A resolved group has no decoded alpha mask, even when it has holes.
// Only an immutable, opaque image can replace everything underneath it.
bool coversPage(const PresentedPage::Item& item, int width, int height) {
    const auto& q = item.quad;
    if (item.pass || item.text || !q.image || !q.image->valid() || q.image->privatePixels ||
        q.image->hitAlpha || q.image->padding || q.opacity != 1.f) return false;
    const auto& v = q.vertices;
    auto corner = [&](int i, float x, float y) { return v[i].x == x && v[i].y == y && v[i].a == 1.f; };
    return v.size() == 4 && corner(0, 0, 0) && corner(1, width, 0) &&
        corner(2, width, height) && corner(3, 0, height);
}

bool coversWindow(const PresentedPage& page, const Frame& frame) {
    if (page.items.empty() || page.width != frame.width || page.height != frame.height ||
        !coversPage(page.items.front(), page.width, page.height)) return false;

    // drawBars rounds to physical pixels. Keep the clear if that would
    // leave a fractional gap between a bar and the projected backdrop.
    const auto view = frame.projection();
    return view.left <= std::lround(view.left) && view.top <= std::lround(view.top);
}

// A retained group owns a distinct target; a later sibling must not
// overwrite it. Only a new or changed group needs an offscreen pass.
void paintPage(SceneState& state, const PresentedPage& page, PageTarget target) {
    const bool window = target != PageTarget::logicalStage;
    const auto& frame = state.host->frame();
    auto activate = [&] {
        if (window) activateWindow(state, frame);
        else {
            bindPassTarget(state, state.stage.fbo);
            glViewport(0, 0, page.width, page.height);
        }
        state.projectToWindow = window;
        state.topDownTarget = !window;
    };
    state.activeLayer = nullptr;
    state.maskTexture = 0;
    // Depth stays disabled after initialization. Clipped draws restore
    // scissoring locally; the retained path never enters a clip.
    glEnable(GL_BLEND);
    const bool prepareOnly = target == PageTarget::ruleSource || target == PageTarget::fadeSource;
    if (!prepareOnly) {
        activate();
        if (target != PageTarget::window || !coversWindow(page, frame)) clearSceneTarget();
    }
    const auto poses = window && !prepareOnly ? page.windowPoses.project(frame) : WindowPoses::Matrices{};
    for (const auto& item : page.items) {
        // Build new groups before acknowledging the flip. Leave the window
        // untouched until the incoming stage is ready to reveal them.
        if (item.pass && item.pass->target.dirty) {
            auto& pass = *item.pass;
            if (!bindSurface(state, pass.target, page.width, page.height)) {
                state.drawError = "cannot create retained page target";
                break;
            }
            // Validate storage before publishing the flip. The first fade
            // presentation builds this group in order, after its backdrop.
            if (target == PageTarget::fadeSource) continue;
            state.projectToWindow = false;
            state.topDownTarget = true;
            glViewport(0, 0, page.width, page.height);
            clearSceneTarget();
            for (const auto& input : pass.inputs) input.paint(state, {});
            activate();
            if (!state.drawError.empty()) break;
            pass.target.dirty = false;
        }
        if (prepareOnly) continue;
        if (item.pass) {
            // A retained group is an ordinary page layer at resolve time.
            // The shader scales coverage; SRC_ALPHA applies it to RGB once.
            drawTriangles(state, item.quad.vertices, item.pass->target.texture,
                          BlendMode::normal, item.quad.opacity);
        } else if (item.text) {
            item.text->paint(state, BlendMode::normal);
        } else {
            item.quad.paint(state, poses);
        }
        if (!state.drawError.empty()) break;
    }
    state.projectToWindow = false;
}

void presentStage(SceneState& state, const Frame& frame, const Transition& transition, float pageAlpha,
                  bool basePainted = false) {
    state.topDownTarget = false;
    activateWindow(state, frame);
    const bool revealing = basePainted || pageAlpha < 1.f || (needsOverlay(transition) && transition.kind == "rule");
    const bool retained = revealing && state.presentedPage && state.presentedPage->canReplay(frame.width, frame.height);
    if (retained && !basePainted) {
        paintPage(state, *state.presentedPage, PageTarget::transitionBase);
        if (!state.drawError.empty()) return;
    } else if (!retained) {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    // Only the bars stay opaque. Even an empty stage must replace the
    // window's clear alpha inside the fitted rectangle.
    const bool revealRule = needsOverlay(transition) && transition.kind == "rule";
    const float sw = static_cast<float>(frame.width), sh = static_cast<float>(frame.height);
    const auto view = frame.projection();
    // The vertex shader normalizes by the logical stage dimensions.
    // Leave clipping to GL so the input inverse uses the same fractional edges.
    const float x = sw * (view.left / frame.outputWidth);
    const float y = sh * (view.top / frame.outputHeight);
    auto quad = makeQuad(x, y, sw - 2 * x, sh - 2 * y, 0, 0, 1, 1,
                         1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
    state.activeLayer = nullptr;
    glDisable(GL_BLEND);
    if (revealing) {
        // Project each page separately. Blending into the logical stage
        // first would quantize the colors before bilinear sampling.
        const auto& window = state.windowHistory;
        if (retained) {
            // The old layers have already been submitted to the window.
        } else if (revealRule && window.texture && window.width == frame.outputWidth &&
            window.height == frame.outputHeight && state.historyW == frame.width &&
            state.historyH == frame.height) {
            // This copy already contains the fitted background and bars.
            // One texel per window pixel, with GL's lower-left origin.
            const auto history = makeQuad(0, 0, sw, sh, 0, 1, 1, 0,
                                          1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
            drawTriangles(state, history, window.texture, BlendMode::premultiplied, 1.f);
        } else {
            auto history = quad;
            if (!state.historyTopDown)
                for (auto& vertex : history) vertex.v = 1.f - vertex.v;
            drawTriangles(state, history, state.historyTexture, BlendMode::premultiplied, 1.f);
        }
        glEnable(GL_BLEND);
        if (revealRule) {
            if (!ensureTransitionProgram(state)) {
                state.drawError = "cannot initialize transition shader: rule";
                return;
            }
            drawTransitionQuad(state, frame.width, frame.height, transition, transition.kind, std::move(quad), true);
        } else if (pageAlpha != 0.f ||
                   (frame.outputWidth == frame.width && frame.outputHeight == frame.height)) {
            // With normal blending a zero-alpha projection leaves RGBA unchanged.
            // Omit only the scaled resolve; keep the native-size transition sequence.
            drawTriangles(state, quad, state.stage.texture, BlendMode::normal, pageAlpha);
        }
    } else {
        drawTriangles(state, quad, state.stage.texture, BlendMode::premultiplied, 1.f);
        glEnable(GL_BLEND);
    }
    if (retained) drawBars(state, frame);
    trace("renderer", "fit-stage", {}, frame.number);
}

// Copy from the currently bound framebuffer. Only set the sampler on
// creation: changing the texture's storage does not reset its parameters.
bool copyHistoryTexture(unsigned& texture, int width, int height, GLint filter) {
    const bool create = !texture;
    if (create) glGenTextures(1, &texture);
    if (!texture) return false;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    if (create) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, width, height, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

// A split presentation has a front that cannot be reconstructed by
// scaling the logical history. Save it before the browser discards the
// default framebuffer; a rule may start on another animation frame.
void captureWindowHistory(SceneState& state, const Frame& frame) {
    auto& window = state.windowHistory;
    activateWindow(state, frame);
    if (!copyHistoryTexture(window.texture, frame.outputWidth, frame.outputHeight, GL_NEAREST) ||
        !textureTransferSucceeded()) {
        window.releaseTarget();
        state.drawError = "cannot copy window history texture";
        return;
    }
    window.width = frame.outputWidth;
    window.height = frame.outputHeight;
}

void captureHistoryFrame(SceneState& state, int screenW, int screenH) {
    if (!copyHistoryTexture(state.historyTexture, screenW, screenH, GL_LINEAR)) {
        trace("scene", "history_texture_failed", {}, 0);
        state.drawError = "cannot allocate transition history texture";
        return;
    }
    state.historyW = screenW;
    state.historyH = screenH;
    state.historyTopDown = state.topDownTarget;
}

} // namespace

bool prepareStage(SceneState& state) {
    const Frame& frame = state.host->frame();
    if (frame.width <= 0 || frame.height <= 0) return false;
    // Allocate in the current GL context before the first iteration. Do not
    // clear, publish or mark the stage as reusable until the first paint.
    const bool ready = reserveTarget(state, {0, 0, frame.width, frame.height}, 0, true);
    bindPassTarget(state, 0);
    return ready;
}

Reply renderMovie(SceneState& state, const MovieFrame& movie) {
    const auto& frame = state.host->frame();
    if (!ensureInit(state)) return Reply::error("WebGL renderer initialization failed");
    const RestoreWindow restore{state, frame};
    activateWindow(state, frame);
    glDisable(GL_SCISSOR_TEST);
    // Movies bypass the stage pass, so uncovered pixels stay transparent.
    clearSceneTarget();
    glEnable(GL_BLEND);
    state.activeLayer = nullptr;
    state.maskTexture = 0;
    state.topDownTarget = false;
    state.projectToWindow = true;

    // Fit the decoded image in logical units, then apply the window projection once.
    const float sw = frame.width, sh = frame.height;
    const bool wide = float(movie.width) / movie.height >= sw / sh;
    const float scale = wide ? sw / movie.width : sh / movie.height;
    const float width = movie.width * scale, height = movie.height * scale;
    const float x = wide ? 0.f : (sw - width) * .5f;
    const float y = wide ? (sh - height) * .5f : 0.f;
    const auto quad = makeQuad(x, y, width, height, 0, 0, 1, 1,
                               1, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0);
    drawTriangles(state, quad, movie.texture, BlendMode::normal, movie.alpha / 255.f);
    if (!textureTransferSucceeded()) return Reply::error("cannot draw video texture");
    return Reply::ok();
}

static void renderPage(SceneState& state, Transition& transition, RenderPurpose purpose,
                       LayerSet::Visit* submission) {
    const bool captureOnly = purpose == RenderPurpose::capture;
    const Frame& frame = state.host->frame();
    const int screenW = frame.width > 0 ? frame.width : 1280;
    const int screenH = frame.height > 0 ? frame.height : 720;
    state.drawError.clear();
    if (!ensureInit(state)) { state.drawError = "WebGL initialization failed"; return; }
    const RestoreWindow restore{state, frame};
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
        std::size_t windowPose = 0;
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
        std::size_t windowPose = 0;
    };
    WindowPoses windowPoses;
    windowPoses.shakeX = shakeX;
    windowPoses.shakeY = shakeY;
    std::vector<Branch> stack(1);
    bool unsampledTextChanges = false;
    if (captureTarget) stack.front().inherited = resolveInheritedLayer(state, *captureTarget);
    for (const auto& entry : order) {
        stack.resize(entry.depth + 1);
        auto [inherited, owner, parentPose] = stack.back();
        const auto& layer = page[entry.slot];
        const bool pass = hasPass(layer);
        stack.push_back({forChildren(inherited, layer, pass), pass ? &layer : owner});
        if (!inherited.visible || !layer.displayable()) {
            // Hidden text bypasses preparation and publish(). A clean blank
            // elsewhere cannot certify that this scene has settled.
            if (layer.kind == LayerKind::text && !unsampledTextChanges)
                unsampledTextChanges = layer.textBusy() || layer.pendingPrint || layer.changes();
            continue;
        }
#ifdef ARTEMIS_DIAGNOSTICS
        // Record the visible path before preparation flattens it. Depth, not
        // a filename or a GL name, distinguishes siblings from ancestors.
        if (!owner && !captureTarget) {
            const auto recordPose = [&](const Layer& node, const char* operation) {
                std::string fields;
                for (float v : {node.x, node.y, node.anchorX, node.anchorY, node.scaleX, node.scaleY,
                                node.rotationDegrees, node.width(), node.height(),
                                node.image ? float(node.image->width) : 0.f,
                                node.image ? float(node.image->height) : 0.f})
                    fields += std::to_string(v) + ' ';
                fields += std::to_string(node.flipH) + ' ' + std::to_string(node.flipV);
                trace("page", operation, fields, entry.depth);
            };
            recordPose(layer, pass ? "group-pose" : "layer-pose");
            if (layer.displayFrame) recordPose(*layer.displayFrame, "key-pose");
        }
#endif
        std::size_t windowPose = 0;
        if (!owner && !pass && !captureOnly && !captureTarget) {
            windowPose = windowPoses.sample(parentPose, layer);
            stack.back().windowPose = windowPose;
            // The key draws on its owner but never parents the next child.
            if (layer.displayFrame) windowPose = windowPoses.sample(windowPose, *layer.displayFrame);
        }
        inherited.transform.tx += shakeX;
        inherited.transform.ty += shakeY;
        const auto tint = pass ? Modulation{} : modulate(layer, inherited.alpha);
        groups[owner].push_back({&layer, inherited, tint, {}, {}, {}, windowPose});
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
    // On the first fully revealed frame the front layers already belong
    // on the window. Keep the rule and wait state alive through composition.
    const bool pageBlend = transition.active && transition.usesTweenClock();
    if (pageBlend && !captureOnly && !captureTarget) sampleTransition(state, transition);
    const bool overlay = needsOverlay(transition);
    const bool fitted = captureOnly || (pageBlend && overlay) ||
        frame.outputWidth != screenW || frame.outputHeight != screenH;
    auto publish = [&] {
        if (!submission || !state.drawError.empty()) return;
        for (const auto& group : groups)
            for (const auto& item : group.second)
                if (item.text.current == item.layer) item.layer->acknowledge();
        submission->publish();
    };
    const auto& retained = state.presentedPage;
    const bool oldPage = retained && retained->canReplay(screenW, screenH);
    const bool reveal = overlay && pageBlend && oldPage && purpose == RenderPurpose::present && submission;
    const bool fade = overlay && pageBlend && transition.kind == "crossfade" && oldPage;
    // Any other use of the stage (including a screenshot) invalidates the
    // last composition. Reacquire only matching groups before allocating.
    auto incoming = std::move(state.incomingPage);
    // A reveal owns two pages, even when their first sampled poses agree.
    // A source refresh still belongs to the window. The first fully revealed
    // submission promotes the destination, not a matching outgoing group.
    const bool destination = submission && (reveal || incoming);
    const auto& previous = destination ? incoming : retained;
    // Resolve ordinary whole-page groups independently. A clipped, masked,
    // nested or effect-dependent subtree still needs the general compositor.
    auto retain = [&]() -> std::shared_ptr<PresentedPage> {
        // The GL import stack identifies a fallback but not the decision that
        // caused it. Keep the first rejection with its owner in diagnostic builds.
        auto reject = [&](std::string_view reason, const Item* item = nullptr,
                          const PageQuad* quad = nullptr) -> std::shared_ptr<PresentedPage> {
#ifdef ARTEMIS_DIAGNOSTICS
            std::string detail = oldPage ? "prior" : "no-prior";
            if (overlay) detail += ":" + transition.kind;
            if (item) {
                const auto& l = *item->layer;
                detail += " owner=" + l.id;
                if (item->inherited.maskOwner) detail += " inherited-mask";
                auto describe = [&](const Layer& layer) {
                    if (layer.hasClip) detail += " clip";
                    if (!layer.shader.empty()) detail += " shader";
                    if (layer.negative || layer.grayscale) detail += " filter";
                    if (!layer.surfaceId.empty()) detail += " surface";
                    if (layer.maskImage) detail += " mask";
                    if (layer.blend != BlendMode::normal) detail += " blend";
                    if (layer.image && layer.image->privatePixels) detail += " private";
                    if (layer.image && layer.image->hitAlpha) detail += " alpha";
                    if (layer.image && layer.image->padding) detail += " padded";
                };
                describe(l);
                if (l.displayFrame) describe(*l.displayFrame);
                detail += " size=" + std::to_string(item->plane.width) + "x" + std::to_string(item->plane.height);
                if (hasPass(l)) detail += " pass=" + std::to_string(item->region.pixels());
            }
            if (quad) {
                if (!quad->image) detail += " no-image";
                if (quad->image && quad->image->hitAlpha) detail += " alpha";
                if (quad->image && quad->image->padding) detail += " padded";
                if (quad->image && quad->image->privatePixels) detail += " private";
                detail += " opacity=" + std::to_string(quad->opacity);
                if (quad->vertices.size() == 4) for (int i : {0, 2}) {
                    const auto& v = quad->vertices[i];
                    detail += " (" + std::to_string(v.x) + "," + std::to_string(v.y) + "," + std::to_string(v.a) + ")";
                }
            }
            trace("page", reason, detail, frame.number);
#else
            (void)reason;
            (void)item;
            (void)quad;
#endif
            return {};
        };
        if (!fitted || captureOnly || captureTarget || (overlay && !fade && !reveal)) return reject("mode");
        auto next = std::make_shared<PresentedPage>();
        next->width = screenW;
        next->height = screenH;
        if (!groups.count(nullptr)) {
            // Before the first drawable, transparent logical content and
            // opaque window bars need no history texture. Retain the empty
            // page so an actual offscreen consumer can materialize it later.
            if (groups.empty() && purpose == RenderPurpose::present && submission && !transition.active &&
                !state.historyW && (!retained || retained->items.empty())) return next;
            return reject("mode");
        }
        const auto& roots = groups.at(nullptr);
        auto simple = [](const Item& item) {
            auto plain = [](const Layer& l) {
                return l.shader.empty() && !l.maskImage && !l.hasClip && !l.negative && !l.grayscale &&
                    l.blend == BlendMode::normal && l.surfaceId.empty();
            };
            const auto& l = *item.layer;
            return !item.inherited.maskOwner && plain(l) && (!l.displayFrame || plain(*l.displayFrame));
        };
        auto quad = [](const Item& item) {
            const auto& l = *item.layer;
            const auto& image = l.displayFrame ? *l.displayFrame : l;
            const auto tint = l.displayFrame ? modulate(image, item.tint.opacity) : item.tint;
            PageQuad q;
            q.opacity = quantizeLayerOpacity(tint.opacity);
            if (!l.displayFrame && (l.kind == LayerKind::color || l.kind == LayerKind::shape)) {
                q.vertices = colorVertices(l, item.plane.transform, tint);
            } else {
                q.vertices = localImageVertices(image, item.plane, tint);
                q.image = image.image;
                if (item.windowPose && q.image && !q.vertices.empty()) {
                    q.windowPose = item.windowPose;
                    q.localVertices = q.vertices;
                }
                item.plane.transform.project(q.vertices);
            }
            return q;
        };
        auto text = [&](const Item& item, const TextPage* source) {
            if (!source || source->layout.empty()) return;
            const bool drawable = source->hasDrawableCells();
            if (!next->liveLayout)
                next->liveLayout = drawable || unsampledTextChanges || !settledOutside(item.text, *item.layer, stage);
            if (!drawable) return;
            // Only the sampled layout and ink are frozen. Never resample an
            // animation, start a text clock or acknowledge an old page.
            auto copy = std::make_unique<TextPage>();
            copy->layout = source->layout;
            copy->links = source->links;
            copy->parentTransform = source->parentTransform;
            next->items.push_back({{}, {}, std::move(copy)});
        };
        std::uint64_t live = retained ? retained->pixels : 0;
        for (const auto& item : roots) {
            const auto& layer = *item.layer;
            // As in the general compositor, an empty intermediate subtree
            // submits nothing and cannot turn a flat page into a stage copy.
            if (hasPass(layer) && !item.region.pixels()) continue;
            if (!simple(item)) return reject("root-effect", &item);
            if (!hasPass(layer)) {
                if (layer.kind == LayerKind::text) {
                    text(item, item.text.departing);
                    text(item, item.text.current);
#ifdef ARTEMIS_DIAGNOSTICS
                    // Record layout state, never strings from the message itself.
                    auto describeText = [&](const TextPage* page, const char* operation) {
                        if (!page || page->layout.empty()) return;
                        std::size_t blocks = 0;
                        for (const auto& line : page->layout) blocks += line.entries.size();
                        trace("page", operation, layer.id + " lines=" + std::to_string(page->layout.size()) +
                            " blocks=" + std::to_string(blocks) + " runs=" + std::to_string(page->textRuns.size()) +
                            " ink=" + std::to_string(page->hasDrawableCells()), frame.number);
                    };
                    describeText(item.text.departing, "departing-layout");
                    describeText(item.text.current, "current-layout");
#endif
                } else {
                    auto q = quad(item);
                    if (!q.vertices.empty()) next->items.push_back({std::move(q), {}, {}});
                }
                continue;
            }
            if ((overlay && !reveal) || layer.kind == LayerKind::text || item.region.pixels() != stage.pixels())
                return reject("group-region", &item);
            auto pass = std::make_shared<PagePass>();
            pass->inputs.push_back(quad(item));
            const auto children = groups.find(&layer);
            if (children != groups.end()) {
                for (const auto& child : children->second) {
                    if (hasPass(*child.layer) || child.layer->kind == LayerKind::text || !simple(child))
                        return reject("group-input", &child);
                    pass->inputs.push_back(quad(child));
                }
            }
            // Compare every ordered input, including transformed corners,
            // crop, tint, opacity and texture lifetime. Never cache by id alone.
            const auto slot = next->items.size();
            auto matchingPass = [&](const std::shared_ptr<PresentedPage>& page) -> std::shared_ptr<PagePass> {
                if (!page || page->width != screenW || page->height != screenH || slot >= page->items.size()) return {};
                const auto& prior = page->items[slot].pass;
                // A prepared moving source has this tick's vertices but has
                // not painted them yet. It is not a reusable input texture.
                return prior && !prior->target.dirty && prior->inputs == pass->inputs ? prior : nullptr;
            };
            auto cached = matchingPass(previous);
            // Only the outgoing page is already included in live.
            if (destination || !cached) live += stage.pixels();
            if (cached) pass = std::move(cached);
            next->pixels += stage.pixels();
            if (live + stage.pixels() > maxPassPixels) return reject("budget", &item);
            const auto alpha = quantizeLayerOpacity(item.inherited.alpha *
                (layer.alpha / 255.f) * (layer.colorA / 255.f));
            auto vertices = makeQuad(0, 0, screenW, screenH, 0, 0, 1, 1,
                layer.colorR / 255.f, layer.colorG / 255.f, layer.colorB / 255.f,
                1, 0, 0, 0, 1, 1, 0, 0);
            next->items.push_back({{std::move(vertices), {}, alpha}, std::move(pass), {}});
        }
        if (next->pixels && !overlay) return next;
        if (overlay && !fade && !next->pixels) return reject("flat-rule");
        // A flat page needs no attachment. Keep the ordered quads as history
        // instead of flattening and copying the stage on each idle frame.
        const auto& items = next->items;
        if (items.empty()) return reject("empty");
        if (!coversPage(items.front(), screenW, screenH)) return reject("backdrop", nullptr, &items.front().quad);
        for (const auto& item : items) {
            if (item.quad.image && item.quad.image->privatePixels)
                return reject("private-image", nullptr, &item.quad);
            // Grouped reveals paint the sampled text on its own target every
            // frame. Only the group's image inputs are eligible for reuse.
            if (item.text && !next->pixels) return reject("flat-text");
        }
        if (fade && !next->pixels && !coversPage(items.back(), screenW, screenH) &&
            !(reveal && next->imageStack())) return reject("cover", nullptr, &items.back().quad);
        return next;
    };
    auto next = retain();
    if (next) next->windowPoses = std::move(windowPoses);
    const bool reuseStage = next && reveal && incoming && state.stage.texture &&
        state.stage.width == screenW && state.stage.height == screenH && next->sameComposition(*incoming, fade);
#ifdef ARTEMIS_DIAGNOSTICS
    if (next && (overlay || purpose == RenderPurpose::fadeSource || purpose == RenderPurpose::transitionSource)) {
        // A clean group does not imply that the enclosing scene is idle.
        // Include hidden clocks and layers omitted from the submitted quads.
        std::size_t texts = 0, busy = 0, hidden = 0, empty = 0, handlers = 0;
        for (const auto& entry : order) {
            const auto& layer = page[entry.slot];
            handlers += layer.handlers.size();
            if (layer.kind != LayerKind::text) continue;
            const bool shown = layer.displayable() && resolveInheritedLayer(state, layer).visible;
            trace("page", "text-state", layer.id + " shown=" + std::to_string(shown) +
                " changes=" + std::to_string(layer.changes()) + " lines=" + std::to_string(layer.layout.size()) +
                " pending=" + std::to_string(layer.pendingPrint.has_value()), frame.number);
            ++texts;
            if (layer.textBusy()) ++busy;
            if (layer.layout.empty()) ++empty;
            if (!shown) ++hidden;
        }
        trace("page", "scene", "layers=" + std::to_string(page.size()) + " text=" + std::to_string(texts) +
            " busy=" + std::to_string(busy) + " hidden=" + std::to_string(hidden) + " empty=" + std::to_string(empty) +
            " tweens=" + std::to_string(state.tweens.size()) + " animations=" + std::to_string(state.animations.size()) +
            " handlers=" + std::to_string(handlers), frame.number);
        for (const auto& track : state.tweens) {
            if (track.active) trace("page", "tween", track.layer + " " + track.property, frame.number);
        }
        for (const auto& animation : state.animations) {
            if (animation.active) trace("page", "animation", animation.layer, frame.number);
        }
        // Compare ordered inputs independently from eligibility. A stable
        // set of attachments alone does not mean the composition is static.
        const bool stable = incoming && std::equal(next->items.begin(), next->items.end(),
            incoming->items.begin(), incoming->items.end(), [](const auto& a, const auto& b) {
                return a.pass == b.pass && a.quad == b.quad;
            });
        auto kind = [](const PageQuad& q) {
            if (q.vertices.empty()) return '-';
            if (!q.image) return 'C';
            return q.image->privatePixels ? 'P' : 'I';
        };
        std::string shape;
        for (const auto& item : next->items) {
            if (item.text) shape += 'T';
            else if (!item.pass) shape += kind(item.quad);
            else {
                shape += item.pass->target.dirty ? '[' : '(';
                for (const auto& q : item.pass->inputs) shape += kind(q);
                shape += item.pass->target.dirty ? ']' : ')';
            }
        }
        trace("page", purpose == RenderPurpose::fadeSource ? "fade-source" :
            purpose == RenderPurpose::transitionSource ? "source" : transition.kind,
            shape + " layout=" + std::to_string(next->liveLayout) + " eligible=" + std::to_string(next->imageGroups()) +
            " cover=" + std::to_string(!next->items.empty() && coversPage(next->items.front(), screenW, screenH)) +
            " previous=" + std::to_string(bool(incoming)) + " stable=" + std::to_string(stable) +
            " reuse=" + std::to_string(reuseStage), frame.number);
    }
#endif
    // A changed pose invalidates the pixels, not the page's storage. Never
    // borrow the target from the other side of the transition.
    if (next) next->recycleTargets(previous);
    if (next && !submission) {
        // renderScene prepares the moving source without touching the stage.
        // Leave the other side for the ensuing, real page submission.
        state.incomingPage = std::move(incoming);
    }
    // The last partial frame still needs both pages. On the first full
    // window frame retire only the outgoing page, not the incoming passes
    // retained by next. Captures and source refreshes never advance history.
    if (next && incoming && submission && purpose == RenderPurpose::present &&
        pageBlend && !overlay && next->readyForWindow(*incoming))
        state.presentedPage.reset();
    incoming.reset(); // unmatched attachments must not outlive the budget check
    if (next) {
        for (auto& pass : state.passes) pass.releaseTarget();
        state.passes.clear();
        if (reveal && (next->pixels || next->imageStack())) {
            if (!reuseStage && !reserveTarget(state, stage, 0, true)) {
                state.drawError = "logical stage framebuffer unavailable";
                return;
            }
            // Submit the outgoing layers first. The incoming page owns its
            // own attachments until it can be promoted to the window.
            paintPage(state, *retained, PageTarget::window);
            if (!state.drawError.empty()) return;
            if (!reuseStage) {
                paintPage(state, *next, PageTarget::logicalStage);
                if (!state.drawError.empty()) return;
            }
            const float alpha = fade ? static_cast<float>(transition.sampledProgress) : 1.f;
            presentStage(state, frame, transition, alpha, true);
            if (!state.drawError.empty()) return;
            state.incomingPage = std::move(next);
            commitTransition(state, transition);
            publish();
            return;
        }
        if (fade) {
            // The incoming page is completely hidden by its top image. Fade
            // that image once over the frozen source, not every layer. Keep
            // the old history until the first fully revealed presentation.
            paintPage(state, *retained, PageTarget::transitionBase);
            if (!state.drawError.empty()) return;
            auto& cover = next->items.back().quad;
            cover.opacity = static_cast<float>(transition.sampledProgress);
            if (cover.opacity > 0.f) {
                state.projectToWindow = true;
                cover.paint(state, next->windowPoses.project(frame));
                state.projectToWindow = false;
            }
            if (!state.drawError.empty()) return;
            drawBars(state, frame);
            if (!state.drawError.empty()) return;
            commitTransition(state, transition);
            publish();
            return;
        }
        // Moving sources are painted by the reveal itself, never twice.
        if (submission) {
            auto target = purpose == RenderPurpose::ruleSource ? PageTarget::ruleSource : PageTarget::window;
            if (purpose == RenderPurpose::fadeSource && next->imageGroups() && coversPage(next->items.front(), screenW, screenH))
                target = PageTarget::fadeSource;
            paintPage(state, *next, target);
            if (!state.drawError.empty()) return;
            drawBars(state, frame, target);
            if (!state.drawError.empty()) return;
        }
        state.presentedPage = std::move(next);
        state.windowHistory.releaseTarget();
        state.historyW = state.historyH = 0;
        if (pageBlend) commitTransition(state, transition);
        publish();
        return;
    }
    // Offscreen consumers require a genuine logical, top-down page. Never
    // downsample a letterboxed window or bind a stale textureBack.
    const bool needsHistory = (overlay && transition.kind != "color" && (captureOnly || !pageBlend)) ||
        std::any_of(order.begin(), order.end(), [&](const auto& entry) {
            const auto& layer = page[entry.slot];
            return !layer.shader.empty() || (layer.displayFrame && !layer.displayFrame->shader.empty());
        });
    if (oldPage && needsHistory && (!state.historyW || !state.historyH)) {
        if (!reserveTarget(state, stage, 0, true)) {
            state.drawError = "logical history framebuffer unavailable";
            return;
        }
        paintPage(state, *retained, PageTarget::logicalStage);
        if (!state.drawError.empty()) return;
        captureHistoryFrame(state, screenW, screenH);
        if (!state.drawError.empty()) return;
    }
    if (!fitted) bindPassTarget(state, 0);
    if (fitted && (stage.pixels() > maxPassPixels - peak || !reserveTarget(state, stage, 0, true))) {
        state.drawError = "logical stage framebuffer unavailable";
        return;
    }
    const unsigned root = fitted ? state.stage.fbo : 0;
    const bool sampledRoot = fitted && !captureOnly;
    stage.activate(state, screenW, screenH, sampledRoot);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_SCISSOR_TEST);
    clearSceneTarget();
    // A transition can be requested before the first presented frame. Use
    // the actual cleared background as its source, including for rule wipes.
    struct TemporaryHistory {
        SceneState& scene;
        unsigned texture;
        int width, height;
        bool topDown;
        bool restore = false;
        ~TemporaryHistory() {
            if (!restore) return;
            if (scene.historyTexture) glDeleteTextures(1, &scene.historyTexture);
            scene.historyTexture = texture;
            scene.historyW = width;
            scene.historyH = height;
            scene.historyTopDown = topDown;
        }
    } history{state, state.historyTexture, state.historyW, state.historyH, state.historyTopDown};
    if (!oldPage && state.captureGroup.empty() && overlay && transition.kind != "color" &&
        (!state.historyTexture || state.historyW != screenW || state.historyH != screenH)) {
        if (captureOnly) {
            history.restore = true;
            state.historyTexture = 0;
        }
        if (!captureOnly) state.windowHistory.releaseTarget();
        captureHistoryFrame(state, screenW, screenH);
        if (!state.drawError.empty()) return;
    }
    auto paint = [&](const Item& item, const PassRegion& target, const WindowPoses::Matrices& poses) {
        const auto& layer = *item.layer;
        const auto& inherited = item.inherited;
        const auto& tint = item.tint;
        const bool inPass = hasPass(layer);
        const Layer& drawable = layer.displayFrame ? *layer.displayFrame : layer;
        if (!drawable.displayable()) return;
        state.screenMask = !drawable.maskImage && !layer.maskImage;
        const auto* owner = state.screenMask ? inherited.maskOwner : drawable.maskImage ? &drawable : &layer;
        state.maskTexture = owner ? owner->maskImage->textureId(state.drawError) : 0;
        if (owner) {
            if (!state.maskTexture) return;
            // Local masks share the foreground's UVs; screen masks start
            // in normalized window coordinates. Each has its own row pitch.
            const float extent = state.screenMask ? 1.f : item.plane.texture.uExtent();
            state.maskUScale = owner->maskImage->uExtent() / extent;
        }
        if (layer.hasClip) {
            int cx = static_cast<int>(std::lround(layer.clipX));
            int cy = static_cast<int>(std::lround(layer.clipY));
            int cw = static_cast<int>(std::lround(layer.clipW));
            int ch = static_cast<int>(std::lround(layer.clipH));
            glEnable(GL_SCISSOR_TEST);
            const int bottom = std::max(0, screenH - (cy + static_cast<int>(shakeY) + ch));
            const int row = state.topDownTarget ? screenH - bottom - ch : bottom;
            setScissorRect(std::max(0, cx + static_cast<int>(shakeX)) - target.x,
                           row - target.rowOffset(screenH, state.topDownTarget),
                           std::max(0, cw), std::max(0, ch));
        }
        state.activeLayer = inPass ? nullptr : &layer;
        if (layer.displayFrame && (!drawable.shader.empty() || drawable.negative || drawable.grayscale))
            state.activeLayer = &drawable;
        const auto* window = !poses.empty() && item.windowPose ? &poses[item.windowPose] : nullptr;
        if (layer.kind == LayerKind::text) {
            item.text.paint(state, layer.blend);
        } else if (layer.displayFrame) {
            drawLayerImage(state, drawable, item.plane, modulate(drawable, tint.opacity), window);
        } else if (layer.kind == LayerKind::color || layer.kind == LayerKind::shape) {
            drawLayerColor(state, layer, item.plane.transform, tint);
        } else drawLayerImage(state, layer, item.plane, tint, window);
        state.activeLayer = nullptr;
        if (layer.hasClip) glDisable(GL_SCISSOR_TEST);
    };
    // A resolved page is a texture, but its ordinary front siblings are
    // independent window draws. Filtering the flattened page would resample
    // both the glyphs and the translucent UI after the blend.
    const Item* windowFront = nullptr;
    if (sampledRoot && !overlay && !captureTarget) {
        const auto found = groups.find(nullptr);
        if (found != groups.end()) {
            const auto& items = found->second;
            const auto lastPage = std::find_if(items.rbegin(), items.rend(),
                [&](const Item& item) { return hasPass(*item.layer); });
            const auto simple = [](const Item& item) {
                const auto& layer = *item.layer;
                const auto& image = layer.displayFrame ? *layer.displayFrame : layer;
                return !layer.hasClip && layer.shader.empty() && image.shader.empty() &&
                    !layer.maskImage && !image.maskImage && !item.inherited.maskOwner &&
                    layer.blend == BlendMode::normal && image.blend == BlendMode::normal;
            };
            if (lastPage != items.rend() && lastPage.base() != items.end() &&
                std::all_of(lastPage.base(), items.end(), simple))
                windowFront = &*lastPage.base();
        }
    }
    auto compose = [&](auto& self, const Layer* owner, std::size_t depth, const PassRegion& target) -> void {
        const auto found = groups.find(owner);
        if (found == groups.end()) return;
        const auto& items = found->second;
        for (auto current = items.begin(); current != items.end(); ++current) {
            if (!state.drawError.empty()) break;
            const auto& item = *current;
            const auto* layer = item.layer;
            if (&item == windowFront) {
                state.maskTexture = 0;
                presentStage(state, frame, transition, 1.f);
                const auto view = frame.projection();
                const int barsX = std::max(0, int(std::lround(view.left)));
                const int barsY = std::max(0, int(std::lround(view.top)));
                if (barsX || barsY) {
                    glEnable(GL_SCISSOR_TEST);
                    setScissorRect(barsX, barsY, std::max(0, frame.outputWidth - 2 * barsX),
                                   std::max(0, frame.outputHeight - 2 * barsY));
                }
                const auto frontPoses = windowPoses.project(frame);
                state.projectToWindow = true;
                for (auto i = current; i != items.end(); ++i) {
                    paint(*i, stage, frontPoses);
                    if (!state.drawError.empty()) break;
                }
                state.projectToWindow = false;
                glDisable(GL_SCISSOR_TEST);
                bindPassTarget(state, root);
                stage.activate(state, screenW, screenH, true);
                if (!state.drawError.empty()) break;
                // Keep the complete logical page for the next transition.
                // The normal traversal paints the same prepared front there
                // without another update, clock advance or page retirement.
            }
            if (!hasPass(*layer)) { paint(item, target, {}); continue; }
            const auto& area = item.region;
            if (!area.pixels()) continue;
            if (!startPass(state, depth, area, screenW, screenH, fitted)) {
                state.drawError = "intermediate render target unavailable: " + layer->id;
                break;
            }
            paint(item, area, {});
            self(self, layer, depth + 1, area);
            bindPassTarget(state, depth ? state.passes[depth - 1].fbo : root);
            target.activate(state, screenW, screenH, depth != 0 || sampledRoot);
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
            auto quad = makeQuad(area.x, area.y, area.width, area.height, 0, 0, 1, 1,
                                 tintR, tintG, tintB, 1, 0, 0, 0, 1, 1, 0, 0);
            drawTriangles(state, quad, state.passes[depth].texture,
                          BlendMode::premultiplied, passAlpha);
            state.activeLayer = nullptr;
        }
    };
    compose(compose, nullptr, 0, stage);
    bindPassTarget(state, root);
    glDisable(GL_SCISSOR_TEST);
    state.maskTexture = 0;
    if (!state.drawError.empty() || !state.captureGroup.empty()) return;
    if (captureOnly) {
        // A screenshot samples the transition but does not start the next
        // clock, finish a wipe, or replace the previously displayed frame.
        auto sample = transition;
        drawTransitionOverlay(state, sample, screenW, screenH);
        glActiveTexture(GL_TEXTURE0);
        return;
    }
    float pageAlpha = 1.f;
    if (pageBlend) {
        commitTransition(state, transition);
        if (transition.kind == "crossfade")
            pageAlpha = static_cast<float>(transition.sampledProgress);
    } else drawTransitionOverlay(state, transition, screenW, screenH);
    glActiveTexture(GL_TEXTURE0);
    if (!state.drawError.empty()) return;
    // A moving source refreshes history before the incoming page samples it.
    // The combined result must never feed back into the next frame.
    if (!transition.active) {
        captureHistoryFrame(state, screenW, screenH);
        if (!state.drawError.empty()) return;
        state.presentedPage.reset();
        if (windowFront) captureWindowHistory(state, frame);
        else state.windowHistory.releaseTarget();
    }
    if (fitted && !windowFront && state.drawError.empty()) presentStage(state, frame, transition, pageAlpha);
    publish();
}

void renderScene(SceneState& state, RenderPurpose purpose) {
    auto& transition = state.transition;
    if (purpose == RenderPurpose::present && transition.movingSource &&
        transition.tweenProgress(state.host->frame().monotonicMs) < 1.0) {
        // Repaint the old page with this tick's pose, without advancing
        // another clock, publishing it or acknowledging text a second time.
        LayerSet::Visit source(state.layers, transition.movingSource);
        Transition plain;
        renderPage(state, plain, purpose, nullptr);
        if (!state.drawError.empty()) return;
    }
    LayerSet::Visit visit(state.layers, purpose);
    renderPage(state, transition, purpose, &visit);
}

} // namespace artemis::scene
