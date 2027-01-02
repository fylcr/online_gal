#include "scene_internal.hpp"
#include "interaction.hpp"
#include "message_state.hpp"
#include <artemis/presentation.hpp>
#include <artemis/slot_io.hpp>
#include "diagnostics.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <limits>
#include <map>
#include <set>
#include <sstream>

namespace artemis::scene {
namespace {

bool belongs(const std::string& key, const std::string& group) {
    return key == group || (key.size() > group.size() && key[group.size()] == '.' &&
                            key.compare(0, group.size(), group) == 0);
}

void setTint(Layer& layer, std::uint32_t color) {
    layer.tintHigh = color >> 24;
    layer.colorR = (color >> 16) & 255;
    layer.colorG = (color >> 8) & 255;
    layer.colorB = color & 255;
}

void setColor(Layer& layer, std::string value) {
    if (value.empty()) return;
    if (value.front() == '#') value.erase(0, 1);
    if (value.substr(0, 2) == "0x") value.erase(0, 2);
    unsigned color = 0;
    auto conv = std::from_chars(value.data(), value.data() + value.size(), color, 16);
    if (conv.ec != std::errc{} || conv.ptr != value.data() + value.size()) return;
    setTint(layer, color & 0xffffffu);
    if (value.size() == 8) layer.colorA = color >> 24;
}

Ease easing(std::string key) {
    key = lowerAscii(key);
    if (key.rfind("ease", 0) == 0) key.erase(0, 4);
    if (key == "in_quad") return Ease::inQuad;
    if (key == "out_quad") return Ease::outQuad;
    if (key == "inout_quad") return Ease::inOutQuad;
    if (key == "in_cubic") return Ease::inCubic;
    if (key == "out_cubic") return Ease::outCubic;
    if (key == "inout_cubic") return Ease::inOutCubic;
    if (key == "in_quart") return Ease::inQuart;
    if (key == "out_quart") return Ease::outQuart;
    if (key == "inout_quart") return Ease::inOutQuart;
    if (key == "in_quint") return Ease::inQuint;
    if (key == "out_quint") return Ease::outQuint;
    if (key == "inout_quint") return Ease::inOutQuint;
    if (key == "in_sine") return Ease::inSine;
    if (key == "out_sine") return Ease::outSine;
    if (key == "inout_sine") return Ease::inOutSine;
    if (key == "in_circ") return Ease::inCirc;
    if (key == "out_circ") return Ease::outCirc;
    if (key == "inout_circ") return Ease::inOutCirc;
    if (key == "inout_expo") return Ease::inOutExpo;
    if (key == "inout_back") return Ease::inOutBack;
    if (key == "inout_elastic") return Ease::inOutElastic;
    if (key == "in_bounce") return Ease::inBounce;
    if (key == "inout_bounce") return Ease::inOutBounce;
    if (key == "in_expo") return Ease::inExpo;
    if (key == "out_expo") return Ease::outExpo;
    if (key == "in_back") return Ease::inBack;
    if (key == "out_back") return Ease::outBack;
    if (key == "in_elastic") return Ease::inElastic;
    if (key == "out_elastic") return Ease::outElastic;
    if (key == "out_bounce") return Ease::bounce;
    return Ease::linear;
}

double property(const Layer& l, const std::string& key) {
    if (key == "right") return l.right();
    if (key == "bottom") return l.bottom();
    if (key == "flipx") return l.flipH;
    if (key == "flipy") return l.flipV;
    return TweenBinding::resolve(key).read(l);
}

// Layer switches compare the entire string to the single byte '0'. Other
// commands still use the general flag parser (which accepts false/off/no).
bool layerSwitch(const Command& c, const char* key, bool fallback) {
    const auto it = c.args.find(key);
    return it == c.args.end() ? fallback : it->second != "0";
}

// The command supplies two comma-separated lists: uniform names and the
// components of each named value. Keep empty components and duplicates;
// an absent key is not an empty value, nor a reference to a previous command.
void setShaderConstants(Layer& layer, const Command& cmd, const std::string& names) {
    layer.shaderConstants.clear();
    std::istringstream input(names);
    for (std::string name; std::getline(input, name, ',');) {
        const auto it = cmd.args.find(name);
        if (it == cmd.args.end()) continue;
        auto& entry = layer.shaderConstants.emplace_back();
        entry.name = name;
        const auto& values = it->second;
        std::size_t start = 0;
        for (;;) {
            const auto end = values.find(',', start);
            const auto part = values.substr(start, end - start);
            entry.data.push_back(static_cast<float>(std::strtod(part.c_str(), nullptr)));
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
}

void setShaderSurfaces(Layer& layer, const Command& cmd, const std::string& names) {
    layer.shaderSurfaces.clear();
    std::istringstream input(names);
    for (std::string uniform; std::getline(input, uniform, ',');) {
        uniform = trimAscii(uniform);
        if (uniform.empty()) continue;
        const auto it = cmd.args.find(uniform);
        if (it == cmd.args.end() || it->second.empty()) continue;
        layer.shaderSurfaces.push_back({uniform, it->second});
    }
}

// The style list replaces the face flags. Decoration keywords also reset
// both thicknesses, but a list with no decoration leaves them unchanged.
// Apply only the new command, not a list inherited from an older stack frame.
void applyFontFields(Fields& fields, const Command& cmd) {
    for (const auto& [key, value] : cmd.args) {
        if (key == "align" && value != "left" && value != "center" &&
            value != "right" && value != "equalize") continue;
        fields[key] = value;
    }
    const auto it = cmd.args.find("style");
    if (it == cmd.args.end()) return;
    bool bold = false, reset = false, shadow = false, outline = false;
    std::istringstream input(it->second);
    for (std::string token; std::getline(input, token, ',');) {
        if (token == "bold") bold = true;
        if (token == "single") reset = true;
        if (token == "shadow" || token == "outline_shadow") shadow = true;
        if (token == "outline" || token == "outline_shadow") outline = true;
    }
    fields["bold"] = bold ? "1" : "0";
    if (reset || shadow || outline) {
        fields["rubyshadow"] = fields["shadow"] = shadow ? "1" : "0";
        fields["rubyoutline"] = fields["outline"] = outline ? "1" : "0";
    }
}

bool voiceFontKey(std::string_view key) {
    // Voice playback fields share the font-property parser only for keys
    // whose meaning is already part of the text style model. Media payload
    // keys (file, gain, time, etc.) remain callback data, never layer state.
    return historyFontKey(key) || key == "style" || key == "align" || key == "hung";
}

void properties(Layer& l, const Command& c) {
    l.x = c.number("left", c.number("x", l.x));
    l.y = c.number("top", c.number("y", l.y));
    // Blur uniforms are texel steps, not the dimensions of the layer.
    const auto constants = "," + c.get("shaderconstant") + ",";
    if (constants.find(",width,") == std::string::npos && (c.args.count("width") || c.args.count("w"))) {
        l.w = c.number("width", c.number("w", l.w));
        l.fitTextWidth = l.w <= 0;
    }
    if (constants.find(",height,") == std::string::npos && (c.args.count("height") || c.args.count("h"))) {
        l.h = c.number("height", c.number("h", l.h));
        l.fitTextHeight = l.h <= 0;
    }
    l.alpha = std::clamp(c.number("alpha", l.alpha), 0., 255.);
    if (c.args.count("alpha")) l.configuredAlpha = l.alpha;
    l.visible = layerSwitch(c, "visible", l.visible);
    l.flipH = layerSwitch(c, "reversex", c.flag("flipx", l.flipH));
    l.flipV = layerSwitch(c, "reversey", c.flag("flipy", l.flipV));
    l.negative = layerSwitch(c, "negative", l.negative);
    l.grayscale = layerSwitch(c, "grayscale", l.grayscale);
    l.draggable = layerSwitch(c, "draggable", l.draggable);
    if (!l.draggable) l.drag.reset();
    applyDragArea(l, c);
    if (auto it = c.args.find("clickablethreshold"); it != c.args.end())
        l.clickableThreshold = decimalWord(it->second);
    l.z = static_cast<int>(std::clamp(c.number("z", c.number("order", l.z)), -1e8, 1e8));
    // Round to binary32 before the percentage division. An unrelated
    // command must not round-trip an already normalized scale.
    for (auto axis : {"xscale", "yscale"}) {
        const auto key = c.args.count(axis) ? axis : "zoom";
        if (!c.args.count(key)) continue;
        const auto scale = c.number(key, NAN);
        if (std::isfinite(scale)) TweenBinding::resolve(axis).write(l, scale);
    }
    if (c.args.count("rotate")) TweenBinding::resolve("rotate").write(l, c.number("rotate"));
    l.anchorX = c.number("anchorx", l.anchorX);
    l.anchorY = c.number("anchory", l.anchorY);
    if (c.args.count("parent")) l.parent = c.get("parent");
    if (c.args.count("shader")) {
        const auto shader = c.get("shader");
        if (shader != l.shader) {
            l.shaderTexture.clear();
            l.shaderSurfaces.clear();
            l.shaderConstants.clear();
            l.shaderImage.reset();
        }
        l.shader = shader;
    }
    if (auto it = c.args.find("intermediate_render"); it != c.args.end()) {
        l.intermediate = it->second != "0";
        if (it->second == "1") l.intermediateMode = 2;
        else if (it->second == "2") l.intermediateMode = 1;
    }
    if (auto it = c.args.find("shaderconstant"); it != c.args.end())
        setShaderConstants(l, c, it->second);
    if (auto it = c.args.find("shadertexture"); it != c.args.end())
        setShaderSurfaces(l, c, it->second);
    if (auto it = c.args.find("textureUser"); it != c.args.end()) {
        const auto surface = std::find_if(l.shaderSurfaces.begin(), l.shaderSurfaces.end(),
            [](const ShaderSurface& entry) { return entry.uniform == "textureUser"; });
        if (surface != l.shaderSurfaces.end()) {
            surface->layer = it->second;
        } else if (l.shaderTexture != it->second) {
            l.shaderImage.reset();
            l.shaderTexture = it->second;
        }
    }
    applyLayerCrop(l, c);
    const bool scriptMode = c.args.count("layermode");
    const auto mode = scriptMode ? c.get("layermode") : lowerAscii(c.get("blend"));
    if (mode == "add") l.blend = BlendMode::additive;
    else if (mode == "multiply" || (!scriptMode && mode == "mul")) l.blend = BlendMode::multiply;
    else if (mode == "screen") l.blend = BlendMode::screen;
    else if (!scriptMode && mode == "sub") l.blend = BlendMode::subtract;
    else if (mode == "normal") l.blend = BlendMode::normal;
    if (auto it = c.args.find("colormultiply"); it != c.args.end())
        setTint(l, static_cast<std::uint32_t>(std::strtoul(it->second.c_str(), nullptr, 16)));
    else setColor(l, c.get("color"));
}

class Scene final : public SceneComponent {
    SceneState state_;
    Interaction interaction_;
    MessageState messages_;
    std::set<std::string> hiddenWindowLayers_, hiddenBacklogLayers_;
    // The wait owns one attachment, not every layer with a glyph definition.
    // Store canonical ids, never addresses into the sortable layer vector.
    std::string waitingMessage_;
    MessageMarker activeMarker_;
    std::mt19937 textRandom_;
    std::size_t historyIndex_ = 0, nextLink_ = 0;
    std::string editing_;
    bool browsing_ = false;
    HistoryView view_;
    float marginTop_ = 0, marginMiddle_ = 0, marginBottom_ = 0;
    std::deque<std::string> prefetch_;
    int serial_ = 0;
    // A tweenset chains segments on the same property. Other tracks can run in parallel.
    using Tracks = std::map<std::pair<std::string, TweenBinding::Track>, double>;
    std::vector<Tracks> sequences_;

    Layer& layer(const std::string& id) {
        return state_.layers.ensure(id, serial_);
    }

    void fadeConfiguredLayers(const std::set<std::string>& ids, bool restore) {
        for (const auto& id : ids) {
            auto* target = findLayer(state_, id);
            if (!target) continue;
            // Names from hide/backlog are not passed through command(id).
            // Use the stored path so a numeric alias replaces the same tween.
            killTweens(state_, target->id, TweenBinding::Track::alpha);
            if (restore) {
                target->alpha = 0.0f;
                target->visible = true;
            }
            Tween tween("alpha");
            tween.id = "implicit-layer-alpha:" + target->id;
            tween.layer = target->id;
            tween.from = target->alpha;
            tween.to = restore ? target->configuredAlpha : 0.0f;
            tween.startMs = state_.timeMs;
            tween.durationMs = 1000.0;
            tween.ease = Ease::linear;
            tween.notifyOnFinish = false;
            state_.tweens.push_back(std::move(tween));
        }
    }

    template<class Removed>
    void discardLayerActivity(Removed removed) {
        auto discard = [&](auto& items) {
            items.erase(std::remove_if(items.begin(), items.end(), [&](const auto& item) {
                return removed(item.layer);
            }), items.end());
        };
        discard(state_.tweens);
        discard(state_.animations);
        // Open groups also retain a per-axis end time. A new layer with the
        // same name must not queue behind a segment owned by the old one.
        for (auto& tracks : sequences_) {
            for (auto it = tracks.begin(); it != tracks.end();) {
                if (removed(it->first.first)) it = tracks.erase(it);
                else ++it;
            }
        }
    }

    void erase(const std::string& id) {
        if (!activeMarker_.layer.empty() && (id.empty() || belongs(waitingMessage_, id) ||
                                             belongs(activeMarker_.layer, id)))
            setClickMarker(ClickMarker::hidden);
        auto eraseTargets = [&](auto& entries) {
            for (auto it = entries.begin(); it != entries.end();) {
                if (id.empty() || belongs(it->first, id)) it = entries.erase(it);
                else ++it;
            }
        };
        eraseTargets(messages_.captures);
        eraseTargets(messages_.styles);
        eraseTargets(messages_.effects);
        eraseTargets(messages_.cues);
        // Drop the working page's frame views before their timeline. A
        // displayed or pinned page keeps its own references until released.
        state_.layers.removeTree(id, state_.images);
        discardLayerActivity([&](const std::string& key) { return id.empty() || belongs(key, id); });
        // Drop captured widgets before this same script can reuse their ids.
        interaction_.update(state_);
    }

    // Creation validates the file before replacing a live layer. The surface
    // setter then checks the dimensions, independently of crop and zoom.
    static constexpr auto unsupportedMask = "指定されたファイルは見つからないか、非対応形式です。";

    bool readMask(const std::string& path, ImageLease& mask) {
        std::string error;
        if (loadImageTexture(state_, path, mask, error)) return true;
        trace("scene", "mask-error", error);
        return false;
    }

    static void recordImage(Layer& target, const Command& cmd, const std::string& op) {
        if (!target.declarations) return;
        if (!target.declarations.unique())
            target.declarations = std::make_shared<ImageDeclarations>(*target.declarations);
        auto& history = *target.declarations;
        // A long-running script may keep editing one layer. Bound retained
        // input even between saves; an incomplete sequence fails closed.
        if (history.commands.size() >= 1024 || history.bytes > slot::maxSection) {
            history.bytes = slot::maxSection + 1;
            return;
        }
        history.bytes += 16 + op.size() + target.id.size();
        for (const auto& [key, value] : cmd.args) history.bytes += 8 + key.size() + value.size();
        if (history.bytes > slot::maxSection) return;
        auto& block = history.commands.emplace_back(cmd);
        block.name = op;
        block.args["id"] = target.id;
    }

    Reply buildImage(Layer& l, const Command& cmd) {
        const auto file = normalizeResourcePath(cmd.get("file", cmd.get("storage")));
        ImageLease tex, mask;
        std::string error;
        if (!file.empty() && !loadImageTexture(state_, file, tex, error)) return Reply::error(error);
        if (cmd.args.count("mask") && (!readMask(cmd.get("mask"), mask) || !mask->monochrome))
            return Reply::error(unsupportedMask);
        l.kind = file.empty() ? LayerKind::color : LayerKind::image;
        l.file = file;
        l.setImage(std::move(tex));
        // The initial pivot belongs to the decoded image, not a later crop.
        // Apply tags afterwards so even an explicit zero wins on either axis.
        if (l.image) {
            l.anchorX = l.image->width * .5f;
            l.anchorY = l.image->height * .5f;
        }
        properties(l, cmd);
        l.originW = l.image ? static_cast<float>(l.image->width) : l.w;
        l.originH = l.image ? static_cast<float>(l.image->height) : l.h;
        if (mask) l.setMask(std::move(mask));
        return Reply::ok();
    }

    void applyImageProperties(Layer& target, const Command& cmd) {
        properties(target, cmd);
        if (auto it = cmd.args.find("intermediate_render_mask"); it != cmd.args.end()) {
            ImageLease mask;
            // Unlike lyc, this path passes a null lookup through to the
            // setter. A non-null but incompatible surface is ignored.
            if (!it->second.empty()) readMask(it->second, mask);
            target.setMask(std::move(mask));
        }
    }

    Reply image(const std::string& id, const Command& cmd) {
        Layer prepared;
        const auto* existing = findLayerConst(state_, id);
        prepared.z = existing ? existing->z : 10000;
        auto result = buildImage(prepared, cmd);
        if (result.status != Status::ok) return result;
        auto& live = layer(id);
        replaceAnimation(live);
        prepared.id = std::move(live.id);
        prepared.insertOrder = live.insertOrder;
        if (!cmd.args.count("parent")) prepared.parent = std::move(live.parent);
        // Internal image-slider components are not script declarations.
        if (!prepared.id.empty() && (cmd.args.count("id") || cmd.args.count("layer"))) {
            prepared.declarations = std::make_shared<ImageDeclarations>();
            recordImage(prepared, cmd, lowerAscii(cmd.name));
        }
        live = std::move(prepared);
        trace("scene", "layer", id, live.insertOrder);
        return Reply::ok();
    }

    Reply imageSlider(const std::string& id, const Command& cmd) {
        // A scripted widget owns both images. Keep the controller local to
        // the track so transforms and group deletion affect them together.
        const auto child = id + ".controller";
        if (id.empty() || child.size() > 512) return Reply::error("slider: invalid id");
        if (!cmd.args.count("width") && !cmd.args.count("height"))
            return Reply::error("パラメータが不足しているか、間違っています。");
        const auto background = normalizeResourcePath(cmd.get("background_path"));
        const auto controller = normalizeResourcePath(cmd.get("controller_path"));
        ImageLease back, thumb;
        std::string error;
        if (!loadImageTexture(state_, background, back, error) ||
            !loadImageTexture(state_, controller, thumb, error)) return Reply::error(error);

        // Width/height select the axis by presence. The two loaded surfaces,
        // not the integer tag arguments, supply the travel distance.
        const bool vertical = !cmd.args.count("width");
        if (vertical ? back->height <= thumb->height : back->width <= thumb->width)
            return Reply::error("slider: invalid track dimensions");
        if (decimalWord(cmd.get("var_min")) == decimalWord(cmd.get("var_max")))
            return Reply::error("slider: empty variable range");
        // Both resources have been decoded before replacing either layer.
        Command track{"image", {{"file", background}, {"x", cmd.get("x")}, {"y", cmd.get("y")}}};
        auto result = image(id, track);
        if (result.status != Status::ok) return result;
        result = image(child, {"image", {{"file", controller}, {"z", std::to_string(layer(id).z)}}});
        if (result.status != Status::ok) return result;
        auto binding = cmd;
        binding.args["track"] = id;
        binding.args["id"] = child;
        binding.args["vertical"] = vertical ? "1" : "0";
        return interaction_.command(state_, binding);
    }

    void cancelAnimation(const std::string& id) {
        auto& all = state_.animations;
        all.erase(std::remove_if(all.begin(), all.end(), [&](const Animation& a) {
            return a.layer == id;
        }), all.end());
    }

    void replaceAnimation(Layer& layer) {
        // These are views into the timeline. Leaving either alive during
        // reset would move that image to the tail of the cache queue.
        layer.declarations.reset();
        layer.firstFrame.reset();
        layer.displayFrame.reset();
        cancelAnimation(layer.id);
    }

    Reply sequence(Layer& l, const Command& cmd, const std::string& mode) {
        if (mode != "init" && mode != "add" && mode != "end")
            return Reply::error("unknown animation mode: " + mode);
        const bool start = mode == "init";
        auto& all = state_.animations;
        auto current = std::find_if(all.begin(), all.end(), [&](const auto& a) { return a.layer == l.id; });
        if (!start && (current == all.end() || current->keys.empty()))
            return Reply::error("no such animation: " + l.id);
        const auto time = start ? 0u : decimalWord(cmd.get("time"));
        if (!start && current->keys.size() >= 65536 && !current->keys.find(time))
            return Reply::error("too many animation frames");

        std::shared_ptr<Layer> frame;
        if (mode != "end") {
            frame = std::make_shared<Layer>();
            frame->file = normalizeResourcePath(cmd.get("file", l.firstFrame ? l.firstFrame->file : l.file));
            std::string error;
            if (!loadImageTexture(state_, frame->file, frame->image, error)) return Reply::error(error);
            frame->id = l.id;
            frame->insertOrder = l.insertOrder;
            frame->originW = frame->image->width;
            frame->originH = frame->image->height;
            frame->anchorX = frame->originW * .5f;
            frame->anchorY = frame->originH * .5f;
            properties(*frame, cmd);
            if (!cmd.get("clip").empty() && !frame->pixelCrop())
                return Reply::error("invalid animation clip");
            if (cmd.args.count("mask")) {
                ImageLease mask;
                if (!readMask(cmd.get("mask"), mask)) return Reply::error(unsupportedMask);
                frame->setMask(std::move(mask));
            }
        }
        if (start) {
            replaceAnimation(l);
            auto& sequence = all.emplace_back();
            sequence.layer = l.id;
            if (cmd.args.count("loop")) sequence.loop = static_cast<std::int32_t>(decimalWord(cmd.get("loop")));
            sequence.keys.assign(0, frame);
            l.kind = LayerKind::sequence;
            l.file.clear();
            l.surfaceId.clear();
            l.setImage({});
            l.clearCrop();
            l.w = l.h = l.originW = l.originH = 0;
            l.firstFrame = l.displayFrame = std::move(frame);
        } else if (time != 0) {
            // A repeated time replaces its payload without moving the key.
            current->keys.assign(time, frame);
            if (time == current->displayedAt) {
                // A flip, capture or hit query can run before the next tick.
                l.displayFrame = std::move(frame);
                if (l.displayFrame) trace("animation", "keyframe", l.id, time);
            }
            if (mode == "end") trace("animation", "sequence", l.id, current->keys.size());
        }
        return Reply::ok();
    }

    Reply animation(Layer& l, const Command& cmd) {
        const auto mode = lowerAscii(cmd.get("mode"));
        if (!mode.empty()) return sequence(l, cmd, mode);
        Animation a;
        a.layer = l.id;
        a.startMs = state_.timeMs;
        a.frameMs = std::max(1., cmd.number("interval", cmd.number("time", 100)));
        a.loop = std::clamp(cmd.number("loop", -1), -1., 100000.);
        a.pingPong = cmd.flag("yoyo");
        a.reversed = cmd.flag("reverse");
        std::istringstream names(cmd.get("frames"));
        for (std::string name; std::getline(names, name, ',');) if (!name.empty()) a.frames.push_back(name);
        if (a.frames.empty()) {
            a.sheet = cmd.get("file", l.file);
            std::string error;
            if (!loadImageTexture(state_, a.sheet, a.sheetImage, error)) return Reply::error(error);
            const auto& tex = *a.sheetImage;
            l.originW = tex.width; l.originH = tex.height;
            a.frameW = std::clamp(cmd.number("width", tex.width), 1., double(tex.width));
            a.frameH = std::clamp(cmd.number("height", tex.height), 1., double(tex.height));
            const auto cells = (tex.width / a.frameW) * (tex.height / a.frameH);
            a.frameCount = std::clamp(cmd.number("count", cells), 1., double(cells));
            l.w = a.frameW; l.h = a.frameH;
        }
        l.kind = LayerKind::image;
        replaceAnimation(l);
        state_.animations.push_back(std::move(a));
        return Reply::ok();
    }

    void finishText(Layer& l) {
        l.textRuns.clear();
        l.departingPage.reset();
        l.textFinishMs = 0;
        if (l.hideWhenDone) l.visible = false;
        l.hideWhenDone = false;
    }

    // Completing a run must not invalidate new prints on its final frame.
    // Only an explicit page change resets the pending character range.
    void clearPage(Layer& l) {
        finishText(l);
        l.pendingPrint.reset();
        l.text.clear();
        l.richText.clear(); l.layout.clear(); l.ruby.clear();
        l.links.clear(); l.openLink.clear(); l.hoveredLink.clear();
        l.originW = l.originH = 0;
        l.characterCount = 0;
        l.continueRuby = false;
        l.pendingUnindent = 0;
        l.indentDepth = 0;
        l.lineWidth = 0;
    }

    void schedule(Layer& l, const std::string& kind, std::size_t first) {
        l.pendingPrint.reset();
        l.continueRuby = false;
        if (kind != "in") {
            l.departingPage.reset();
            l.textRuns.clear();
            l.textFinishMs = 0;
        }
        if (first >= l.characterCount) return;
        const auto layerEffects = messages_.effects.find(l.id);
        if (layerEffects == messages_.effects.end()) return;
        const auto& effects = layerEffects->second;
        const auto it = effects.find(kind);
        if (it != effects.end()) startTextRun(l, kind, it->second, first, kind == "out" || kind == "hide");
    }

    void startTextRun(Layer& l, std::string_view kind, const EffectTrack& effects,
                      std::size_t first, bool leaving) {
        if (effects.empty() || first >= l.characterCount) return;
        TextRun run;
        run.first = first;
        run.end = l.characterCount;
        run.leaving = leaving;
        run.effects = effects;
        run.queuedFrame = state_.host->frame().number;
        run.prepare(l.layout, textRandom_);
        if (run.durationMs > 0) {
            trace("text", "first-character", kind, run.first);
            trace("text", "last-character", kind, run.end - 1);
            trace("text", "schedule", kind, run.ordered.body.size());
            l.textRuns.push_back(std::move(run));
        }
    }

    Reply defineMarkers(Layer& owner, const Command& cmd) {
        const auto normal = resolveLayerPath(state_, cmd.get("layer"));
        const auto page = resolveLayerPath(state_, cmd.get("rplayer", normal));
        for (const auto* id : {&normal, &page})
            if (id->size() > 512 || (!id->empty() && *id == owner.id))
                return Reply::error("invalid glyph layer");

        if (owner.id == waitingMessage_) setClickMarker(ClickMarker::hidden);
        auto& message = messages_.cues[owner.id];
        auto configure = [&](MessageMarker& target, const std::string& id,
                             const char* left, const char* top) {
            target.enabled = !id.empty();
            if (target.enabled) target.layer = id;
            if (cmd.args.count(left)) target.left = static_cast<std::int32_t>(decimalWord(cmd.get(left)));
            if (cmd.args.count(top)) target.top = static_cast<std::int32_t>(decimalWord(cmd.get(top)));
            if (!id.empty())
                if (auto* marker = findLayer(state_, id)) marker->visible = false;
        };
        configure(message.marker, normal, "left", "top");
        if (cmd.args.count("rplayer"))
            configure(message.pageMarker, page, "rpleft", "rptop");
        else
            message.pageMarker = message.marker;
        if (cmd.args.count("homing")) message.homing = cmd.get("homing") != "0";
        return Reply::ok();
    }

    void positionMarker() {
        if (activeMarker_.layer.empty()) return;
        auto* marker = findLayer(state_, activeMarker_.layer);
        const auto* message = findLayerConst(state_, waitingMessage_);
        if (!message || !marker) return;
        marker->visible = true;
        const auto definition = messages_.cues.find(waitingMessage_);
        if (definition == messages_.cues.end() || !definition->second.homing) return;

        const auto origin = resolveInheritedLayer(state_, *message);
        const auto parent = resolveInheritedLayer(state_, *marker);
        auto transform = origin.transform;
        transform.append(*message);
        auto [x, y] = message->markerAnchor(marker->width());
        x += activeMarker_.left;
        y += activeMarker_.top;
        transform.project(x, y);
        marker->visible = message->visible && origin.visible && parent.transform.unproject(x, y);
        if (marker->visible) { marker->x = x; marker->y = y; }
    }

    Reply configureEffect(const Command& cmd, const std::string& messageId) {
        const auto kind = cmd.get("type", "in");
        auto* turn = messages_.history.turns.find(kind);
        if (!turn && !validEffectKind(kind)) return Reply::error("invalid text animation: " + kind);
        auto& track = turn ? *turn : messages_.effects[messageId][kind];
        if (cmd.get("mode") == "init") { track.clear(); return Reply::ok(); }
        if (cmd.get("mode") != "add") return Reply::error("invalid scetween mode");
        auto param = cmd.get("param");
        const bool entire = param.rfind("entire", 0) == 0;
        if (entire) param.erase(0, 6);
        GlyphEffect effect;
        if (!effect.bind(param)) return Reply::error("invalid scetween property: " + param);
        if (track.size() >= 64) return Reply::error("too many text effects");
        effect.durationMs = decimalWord(cmd.get("time", cmd.get("msec")));
        effect.intervalMs = decimalWord(cmd.get("delay"));
        effect.difference = float(cmd.number("diff"));
        effect.easing = easing(cmd.get("ease"));
        effect.entire = entire;
        effect.randomDelayMs = parseScetweenRandomDelay(cmd.args);
        track.push_back(std::move(effect));
        return Reply::ok();
    }

    Reply changeMessageLayer(const Command& cmd, bool restore) {
        if (restore && messages_.savedTargets.empty()) {
            trace("text", "unmatched-chgmsg", messages_.currentTarget);
            return Reply::ok();
        }
        auto* script = state_.host->messageLayerBinding();
        if (!script) return Reply::error("message layer change without an active script");
        if (restore) {
            messages_.currentTarget = messages_.savedTargets.back();
            messages_.savedTargets.pop_back();
        } else {
            // Only the literal "0" suppresses saving the previous layer.
            if (cmd.get("stack") != "0") messages_.savedTargets.push_back(messages_.currentTarget);
            // Missing, not empty: evaluating a fallback eagerly would advance
            // the script's shared random stream even for a supplied id.
            const auto id = cmd.args.find("id");
            messages_.currentTarget = id == cmd.args.end() ? script->makeMessageLayerId() : id->second;
        }
        script->publishMessageLayer(messages_.currentTarget);
        return Reply::ok();
    }

    Reply text(const Command& cmd, const std::string& op) {
        if (op == "chgmsg" || op == "/chgmsg") return changeMessageLayer(cmd, op == "/chgmsg");
        const auto messageId = cmd.get("id", messages_.currentTarget);
        if (op == "scetween") return configureEffect(cmd, messageId);
        auto& stack = messages_.styles[messageId];
        if (op == "fontdefault") {
            messages_.defaults.clear();
            applyFontFields(messages_.defaults, cmd);
            messages_.defaults.erase("id");
            stack.assign(1, FontState{messages_.defaults, {}});
            return Reply::ok();
        }
        if (stack.empty()) stack.push_back({messages_.defaults, {}});
        if (op == "fontinit") {
            stack.assign(1, FontState{messages_.defaults, {}});
            messages_.effects.erase(messageId);
            return Reply::ok();
        }
        if (op == "font") {
            Fields style = stack.back().live;
            applyFontFields(style, cmd);
            Fields history = stack.back().history;
            // The original pushes a scope even when the new style isn't
            // applied to history. A matching pop must still restore its parent.
            const auto exclude = cmd.get("exclude_backlog");
            if (exclude.empty() || exclude == "0") {
                applyFontFields(history, cmd);
                for (auto it = history.begin(); it != history.end();) {
                    if (!historyFontKey(it->first)) it = history.erase(it);
                    else ++it;
                }
            }
            stack.push_back({std::move(style), std::move(history)});
            return Reply::ok();
        }
        if (op == "/font") { if (stack.size() > 1) stack.pop_back(); return Reply::ok(); }
        auto& l = layer(messageId);
        if (op == "glyph") return defineMarkers(l, cmd);
        if (op == "link") {
            l.beginLink(std::to_string(++nextLink_), cmd);
            return Reply::ok();
        }
        if (op == "/link") { l.openLink.clear(); return Reply::ok(); }
        if (op == "linkenable" || op == "linkreset" || op == "linkdisable") {
            l.enableLinks(op != "linkdisable");
            return Reply::ok();
        }
        if (op == "ruby" || op == "/ruby") {
            l.continueRuby = false;
            l.ruby = op == "ruby" ? cmd.get("text", cmd.get("data")) : "";
            return Reply::ok();
        }
        if (l.firstFrame) replaceAnimation(l);
        l.declarations.reset();
        l.kind = LayerKind::text;
        l.setImage({});
        if (op == "indent") {
            auto rules = std::make_shared<IndentRules>();
            const auto pairs = cmd.get("pair");
            const auto* p = pairs.data();
            const auto* end = p + pairs.size();
            while (p < end) {
                const auto open = decodeUtf8(p, end);
                if (p == end) break; // incomplete pair has no matching closer
                const auto* closer = p;
                decodeUtf8(p, end);
                rules->pairs[open].assign(closer, p);
            }
            rules->range = static_cast<std::int32_t>(decimalWord(cmd.get("range")));
            rules->logicalRange = layerSwitch(cmd, "logicalrange", false);
            rules->nest = layerSwitch(cmd, "nest", false);
            l.indentRules = std::move(rules);
            return Reply::ok();
        }
        if (op == "indentmodify") {
            const auto count = static_cast<std::int32_t>(decimalWord(cmd.get("unindent")));
            if (count < 0) l.pendingUnindent = -1;
            else if (l.pendingUnindent >= 0)
                l.pendingUnindent += std::min(count, INT32_MAX - l.pendingUnindent);
            return Reply::ok();
        }
        if (op == "wordparts") {
            l.wordParts = cmd.get("parts");
            return Reply::ok();
        }
        if (op == "prohibit") {
            l.punctuation = std::make_shared<PunctuationRules>(cmd.get("head"), cmd.get("foot"));
            return Reply::ok();
        }
        if (op == "scein" || op == "sceout" || op == "msgon" || op == "msgoff") {
            l.visible = true;
            l.hideWhenDone = op == "sceout" || op == "msgoff";
            schedule(l, l.hideWhenDone ? "hide" : "show", 0);
            if (l.textRuns.empty()) finishText(l);
            return Reply::ok();
        }
        if (op == "rp" || op == "cleartext") {
            auto capture = messages_.captures.find(messageId);
            if (op == "rp" && capture != messages_.captures.end() && capture->second.printed &&
                layerSwitch(cmd, "backlog", messages_.recording) &&
                !cmd.flag("exclude_backlog") && messageId != messages_.historyLayer) {
                const auto bounds = measurePage(state_, messageId);
                if (!bounds) return Reply::error("rp: message layer unavailable: " + messageId);
                remember(std::move(capture->second.page), cmd.get("annotation"), *bounds);
            }
            if (capture != messages_.captures.end()) messages_.captures.erase(capture);
            if (op == "rp") schedule(l, "out", 0);
            // Retire the page now, not when the next print arrives. The
            // snapshot only paints; it must not accept links, extend a ruby
            // span or donate its ordinals to the incoming page. schedule(out)
            // already discarded any older departure.
            auto outgoing = op == "rp" ? retireText(l) : nullptr;
            clearPage(l);
            l.departingPage = std::move(outgoing);
            return Reply::ok();
        }
        if (op == "text") {
            messages_.captures.erase(messageId);
            clearPage(l);
        } else if (l.hideWhenDone) finishText(l);
        Command style{"font", stack.back().live};
        applyFontFields(style.args, cmd);
        auto ready = setTextStyle(l, style);
        if (ready.status != Status::ok) return ready;
        const auto data = op == "rt" ? "\n" : cmd.get("data", cmd.get("text", cmd.get("1")));
        const auto first = l.characterCount;
        const bool record = messageId != messages_.historyLayer && !cmd.flag("exclude_backlog");
        if (op == "rt") {
            const bool omit = cmd.get("omitblankline", "0") != "0";
            if (record) messages_.captures[messageId].page.append({}, {}, stack.back().history, false,
                omit ? HistoryBreak::ifOccupied : HistoryBreak::always);
            if (omit && blankLine(l)) return Reply::ok();
        }
        const bool joined = appendText(l, data, l.ruby);
        if (record && op != "rt") {
            auto& capture = messages_.captures[messageId];
            if (op == "print") capture.printed = true;
            capture.page.append(data, l.ruby, stack.back().history, joined);
        }
        if (!data.empty()) l.continueRuby = !l.ruby.empty() && data.back() != '\n';
        return reflow(l, style, first);
    }

    Reply setTextStyle(Layer& l, const Command& style) {
        l.colorR = l.colorG = l.colorB = l.colorA = 255;
        l.tintHigh = 0;
        properties(l, style);
        l.fontSize = std::trunc(std::clamp(style.number("size", 24), 1., 256.));
        l.fontBold = style.flag("bold");
        l.alignment = style.get("align", "left");
        l.hanging = decimalWord(style.get("hung", "1")) != 0;
        // Font properties use the numeric prefix, unlike strict command numbers.
        const auto spacing = [&](const char* key) {
            const auto it = style.args.find(key);
            if (it == style.args.end()) return 0.f;
            const double value = std::strtod(it->second.c_str(), nullptr);
            return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max()
                ? static_cast<float>(value) : 0.f;
        };
        l.spacing = {spacing("kerning"), spacing("rubykerning"), spacing("spacetop"),
                     spacing("spacemiddle"), spacing("spacebottom"),
                     int(std::clamp(style.number("rubysize", 8), 0., 256.)),
                     int(std::clamp(style.number("rubyshadow"), 0., 16.)),
                     int(std::clamp(style.number("rubyoutline"), 0., 8.))};
        l.shadow = std::clamp(style.number("shadow"), -16., 16.);
        l.outline = std::clamp(style.number("outline"), 0., 8.);
        const auto tint = [&](const char* key) {
            Layer color;
            setColor(color, style.get(key, "000000"));
            return (color.colorR << 16) | (color.colorG << 8) | color.colorB;
        };
        l.outlineColor = tint("outlinecolor");
        l.shadowColor = tint("shadowcolor");
        auto font = lowerAscii(style.get("face", state_.defaultFont));
        if (font.find('/') == std::string::npos) font = "font/" + font;
        auto& files = state_.host->files();
        if (font.find('.', font.rfind('/') + 1) == std::string::npos) {
            const auto strike = font + "_" + std::to_string(int(l.fontSize)) + ".rft";
            font = files.exists(strike) ? strike : font + ".otf";
        }
        l.fontFamily = files.exists(font) ? font : state_.defaultFont;
        std::string error;
        if (!ensureFont(state_, l.fontFamily, l.fontSize, l.fontBold, error)) return Reply::error(error);
        return Reply::ok();
    }

    Reply messageValue(const std::string& key) {
        if (key == "get_backlog_size") return Reply::ok(std::to_string(messages_.history.size()));
        // The script queries the current message target, not the geometry of
        // the optional id field. An untouched page has no measured blocks.
        const auto* l = findLayerConst(state_, messages_.currentTarget);
        if (!l || l->kind != LayerKind::text || l->richText.empty()) return Reply::ok("0");
        if (key == "get_message_layer_indent_nest") {
            // Unindent only gets attached to richText at the next append.
            const auto removed = l->pendingUnindent < 0 ? l->indentDepth
                : std::min(l->indentDepth, static_cast<std::size_t>(l->pendingUnindent));
            return Reply::ok(std::to_string(l->indentDepth - removed));
        }
        const auto extent = key == "get_message_layer_line_width" ? l->lineWidth :
                            key == "get_message_layer_width" ? l->originW : l->originH;
        const auto result = std::abs(extent) < 2147483648.f
            ? static_cast<std::int32_t>(extent) : std::numeric_limits<std::int32_t>::min();
        return Reply::ok(std::to_string(result));
    }

    static bool blankLine(const Layer& layer) {
        // Markup may expand into a break, or contribute no characters.
        for (auto it = layer.richText.rbegin(); it != layer.richText.rend(); ++it)
            if (!it->text.empty()) return it->text == "\n";
        return true;
    }

    bool appendText(Layer& l, const std::string& data, const std::string& ruby) {
        bool joined = false;
        l.text += data;
        Layer segment;
        segment.text = data;
        segment.colorR = l.colorR; segment.colorG = l.colorG; segment.colorB = l.colorB;
        segment.colorA = l.colorA;
        parseTextMarkup(segment);
        for (auto& entry : segment.richText) {
            entry.indentRules = l.indentRules;
            entry.punctuation = l.punctuation;
            entry.hanging = l.hanging;
            entry.spacing = l.spacing;
            entry.unindent = l.pendingUnindent;
            l.pendingUnindent = 0;
            entry.link = l.openLink;
            entry.faceKey = rasterKey(l.fontFamily, l.fontSize, l.fontBold);
            entry.shadow = l.shadow; entry.shadowColor = l.shadowColor;
            entry.outline = l.outline; entry.outlineColor = l.outlineColor;
            if (!ruby.empty() && entry.text != "\n") {
                entry.ruby = ruby;
                // Never extend a ruby block whose ordinal range is already frozen.
                if (l.continueRuby && l.pendingPrint && !l.richText.empty()) {
                    auto& tail = l.richText.back();
                    if (!entry.unindent && tail.indentRules == entry.indentRules &&
                        tail.punctuation == entry.punctuation && tail.hanging == entry.hanging &&
                        tail.spacing == entry.spacing && tail.ruby == entry.ruby &&
                        tail.link == entry.link && tail.faceKey == entry.faceKey &&
                        tail.r == entry.r && tail.g == entry.g && tail.b == entry.b && tail.a == entry.a &&
                        tail.shadow == entry.shadow && tail.shadowColor == entry.shadowColor &&
                        tail.outline == entry.outline && tail.outlineColor == entry.outlineColor) {
                        joined = true;
                        tail.text += entry.text;
                        continue;
                    }
                }
            }
            l.richText.push_back(std::move(entry));
        }
        return joined;
    }

    Reply reflow(Layer& l, const Command& style, std::size_t first) {
        const double width = style.number("width", style.number("w", state_.host->frame().width - l.x));
        l.wrapWidth = std::max(0., width);
        l.fitTextWidth = !style.args.count("width") && !style.args.count("w");
        l.fitTextHeight = !style.args.count("height") && !style.args.count("h");
        auto status = layoutText(state_, l, l.wrapWidth);
        if (status.status != Status::ok) return status;
        // Consecutive print commands (including a multi-tag ruby span)
        // form one dispatch. Hard breaks alone do not advance the threshold.
        if (!l.pendingPrint && first < l.characterCount) l.pendingPrint = first;
        trace("text", "layout", l.id, l.layout.size());
        return Reply::ok();
    }

    Reply renameLayer(const std::string& from, const std::string& to) {
        if (from.empty() || to.empty() || to.size() > 512 || !findLayerConst(state_, from))
            return Reply::error("invalid layer rename");
        if (from == to) return Reply::ok();
        if (belongs(to, from) || belongs(from, to)) return Reply::error("overlapping layer names");
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            const auto& l = state_.layers[i];
            if (belongs(l.id, to)) return Reply::error("layer already exists: " + to);
            if (belongs(l.id, from) && to.size() + l.id.size() - from.size() > 512)
                return Reply::error("renamed layer id too long");
        }
        auto rename = [&](std::string& value) {
            if (belongs(value, from)) value.replace(0, from.size(), to);
        };
        const auto dot = to.rfind('.');
        const auto parent = dot == std::string::npos ? std::string{} : to.substr(0, dot);
        if (!parent.empty()) layer(parent);
        // Resolve explicit transform-parent aliases while the old path
        // index and the stored spellings still agree.
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            const auto& path = state_.layers[i].parent;
            if (path.empty()) continue;
            auto resolved = resolveLayerPath(state_, path);
            if (resolved != path) state_.layers.edit(i).parent = std::move(resolved);
        }
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            const auto& before = state_.layers[i];
            if (!belongs(before.id, from) && !belongs(before.parent, from) &&
                before.handlers.empty() && before.shaderSurfaces.empty()) continue;
            auto& l = state_.layers.edit(i);
            if (l.id == from) l.parent = parent;
            rename(l.id); rename(l.parent);
            if (l.declarations) {
                if (!l.declarations.unique()) l.declarations = std::make_shared<ImageDeclarations>(*l.declarations);
                for (auto& block : l.declarations->commands) {
                    block.args["id"] = l.id;
                    for (auto key : {"parent", "layer"})
                        if (auto it = block.args.find(key); it != block.args.end()) rename(it->second);
                }
            }
            for (auto& h : l.handlers) rename(h.layer);
            for (auto& binding : l.shaderSurfaces) rename(binding.layer);
        }
        state_.layers.rebuildPaths();
        interaction_.renameLayers(state_, from, to);
        for (auto& [id, cues] : messages_.cues) {
            rename(cues.marker.layer); rename(cues.pageMarker.layer);
            rename(cues.automatic.layer);
        }
        for (auto& a : state_.animations) rename(a.layer);
        for (auto& t : state_.tweens) rename(t.layer);
        rename(messages_.currentTarget);
        for (auto& m : messages_.savedTargets) rename(m);
        rename(editing_); rename(messages_.historyLayer);
        rename(waitingMessage_); rename(activeMarker_.layer);
        auto rekey = [&](auto& map) {
            for (auto it = map.begin(); it != map.end();) {
                if (!belongs(it->first, from)) { ++it; continue; }
                auto entry = map.extract(it++);
                rename(entry.key());
                // A target may already have style defaults without a layer.
                // Replacing its value must not invalidate the next iterator.
                map.insert_or_assign(std::move(entry.key()), std::move(entry.mapped()));
            }
        };
        rekey(messages_.captures); rekey(messages_.styles); rekey(messages_.effects); rekey(messages_.cues);
        for (auto& tracks : sequences_) {
            Tracks renamed;
            for (const auto& [key, end] : tracks) {
                auto target = key;
                rename(target.first);
                renamed[target] = end;
            }
            tracks.swap(renamed);
        }
        return Reply::ok();
    }

    void remember(HistoryPage page, std::string annotation, PageBounds bounds) {
        if (page.bytes > HistoryPage::limit) return;
        // The font switch is sampled at the page break, not at print time.
        // Ruby and hard breaks survive removal of explicit font overrides.
        if (!messages_.includeFont) {
            HistoryPage plain;
            for (const auto& item : page.runs) {
                if (const auto* run = std::get_if<HistoryRun>(&item)) {
                    if (!plain.append(run->text, run->ruby, {}, false, run->lineBreak)) return;
                } else if (const auto* cue = std::get_if<VoiceCue>(&item)) {
                    if (!plain.appendVoice(*cue)) return;
                } else if (!plain.endVoice()) return;
            }
            page = std::move(plain);
        }
        if (!page.setAnnotation(std::move(annotation))) return;
        page.bounds = bounds;
        const auto dropped = messages_.history.remember(std::move(page));
        historyIndex_ -= std::min(historyIndex_, dropped);
        view_ = {};
    }

    std::shared_ptr<DepartingText> retireText(Layer& page) {
        if (page.textRuns.empty()) return {};
        return std::make_shared<DepartingText>(std::move(page), page.alignment, page.textWidth());
    }

    void startDeparture(Layer& page, PageTurns::Direction direction) {
        finishText(page);
        page.pendingPrint.reset();
        startTextRun(page, PageTurns::names[direction], messages_.history.turns.tracks[direction], 0, true);
    }

    Reply replayPage(std::size_t index) {
        const auto& page = messages_.history[index];
        const auto& id = messages_.historyLayer;
        // Keep the displayed page and animation alive until the entire new
        // page has been laid out. A failed font lookup must not expose a
        // prefix of the next page or advance the navigation cursor.
        auto& live = layer(id);
        Layer target = live;
        target.firstFrame.reset();
        target.displayFrame.reset();
        const auto it = messages_.styles.find(id);
        const bool initializeFont = it == messages_.styles.end() || it->second.empty();
        const Command base{"font", initializeFont ? messages_.defaults : it->second.back().live};
        target.kind = LayerKind::text;
        target.setImage({});
        clearPage(target);
        // Voice and ordinary font commands share a local value stack during
        // replay. Links are a separate scope: ending a voice closes only the
        // link, then restores the parent font without reopening that link.
        Fields replayFont = base.args;
        std::vector<Fields> fontParents;
        for (const auto& item : page.runs) {
            if (const auto* cue = std::get_if<VoiceCue>(&item)) {
                Command voiceStyle{"font", {}};
                for (const auto& [key, value] : cue->args)
                    if (voiceFontKey(key)) voiceStyle.args.emplace(key, value);
                Fields next = replayFont;
                applyFontFields(next, voiceStyle);
                fontParents.push_back(std::move(replayFont));
                replayFont = std::move(next);
                if (!target.beginVoiceLink(std::to_string(++nextLink_), *cue))
                    return Reply::error("backlog: duplicate voice link");
                continue;
            }
            if (std::holds_alternative<EndVoice>(item)) {
                target.openLink.clear();
                if (!fontParents.empty()) {
                    replayFont = std::move(fontParents.back());
                    fontParents.pop_back();
                }
                continue;
            }
            const auto& stored = std::get<HistoryRun>(item);
            if (stored.lineBreak == HistoryBreak::ifOccupied && blankLine(target)) continue;
            // Recorded ordinary-font overrides are explicit at the print
            // boundary. Apply them over the active voice scope; absent keys
            // continue to inherit from the semantic replay stack.
            Fields effective = replayFont;
            for (const auto& [key, value] : stored.font) effective[key] = value;
            HistoryRun run = stored;
            Command style{"font", std::move(effective)};
            auto ready = setTextStyle(target, style);
            if (ready.status != Status::ok) return ready;
            if (run.lineBreak != HistoryBreak::none) appendText(target, "\n", {});
            else appendText(target, run.text, run.ruby);
        }
        target.openLink.clear();
        auto status = reflow(target, base, 0);
        if (status.status != Status::ok) return status;
        if (initializeFont) messages_.styles[id].push_back({messages_.defaults, {}});
        if (live.firstFrame) replaceAnimation(live);
        // The initial selection and a move to an older page both enter
        // downwards. A move to a newer page uses the other pair of tracks.
        const bool older = !browsing_ || index < historyIndex_;
        if (browsing_ && index != historyIndex_ && live.visible && live.kind == LayerKind::text) {
            const auto out = older ? PageTurns::downOut : PageTurns::upOut;
            if (!messages_.history.turns.tracks[out].empty()) {
                startDeparture(live, out);
                target.departingPage = retireText(live);
            }
        }
        if (!browsing_ || index != historyIndex_) {
            const auto in = older ? PageTurns::downIn : PageTurns::upIn;
            // A page entrance consumes the print batch. Otherwise flushPrints
            // would also start the backlog layer's ordinary "in" animation.
            if (!messages_.history.turns.tracks[in].empty()) {
                target.pendingPrint.reset();
                startTextRun(target, PageTurns::names[in], messages_.history.turns.tracks[in], 0, false);
            }
        }
        live = std::move(target);
        return status;
    }

    // Only the viewport moves into backlog coordinates. Page bounds were
    // already measured locally at capture, possibly on a different layer.
    float historyViewportHeight(const Frame& frame) const {
        const float fallback = float(frame.height);
        const auto* layer = findLayerConst(state_, messages_.historyLayer);
        if (!layer || frame.width <= 0 || frame.height <= 0) return fallback;
        auto transform = resolveInheritedLayer(state_, *layer).transform;
        transform.append(*layer);
        float low = std::numeric_limits<float>::max();
        float high = std::numeric_limits<float>::lowest();
        // With rotation the extrema can be on either diagonal. The last
        // logical pixel is included, not an outer edge at (width, height).
        for (float row : {0.f, float(frame.height - 1)}) {
            for (float column : {0.f, float(frame.width - 1)}) {
                float y = row;
                if (!transform.unproject(column, y)) return fallback;
                low = std::min(low, y);
                high = std::max(high, y);
            }
        }
        const float height = high - low + 1.f;
        return std::isfinite(height) ? height : fallback;
    }

    // Capture is per rp, but offsets are computed only when the backlog is
    // displayed. The display rectangle and page endpoints are inclusive.
    void layoutHistory(const Frame& frame) {
        if (!browsing_ || messages_.history.empty() || view_.first >= 0) return;
        const float height = historyViewportHeight(frame);
        const float y = messages_.history.position(marginTop_, marginMiddle_);
        view_.scrollMax = height - (y + marginBottom_);
        view_.first = view_.last = static_cast<std::int32_t>(messages_.history.size() - 1);
        const float top = -view_.scrollMax;
        const float bottom = top + height - 1;
        while (view_.first > 0) {
            const auto& prior = messages_.history[view_.first - 1];
            if (prior.offset + prior.bounds.bottom < top || prior.offset > bottom) break;
            --view_.first;
        }
    }

    void clearHistory() {
        if (browsing_)
            if (auto* page = findLayer(state_, messages_.historyLayer)) page->discardVoiceLinks();
        view_ = {};
        messages_.history.clear();
        historyIndex_ = 0;
    }

    Reply backlog(const Command& cmd, const std::string& op) {
        if (cmd.args.count("hide")) {
            hiddenBacklogLayers_.clear();
            std::istringstream names(cmd.get("hide"));
            for (std::string name; std::getline(names, name, ',');)
                if (!name.empty()) hiddenBacklogLayers_.insert(name);
        }
        if (op == "writebacklog") {
            messages_.recording = layerSwitch(cmd, "mode", false);
            return Reply::ok();
        }
        if (op == "backloglayer") {
            if (cmd.args.count("id") || cmd.args.count("layer")) {
                const auto id = cmd.get("id", cmd.get("layer"));
                if (id.empty() || id.size() > 512) return Reply::error("invalid history layer");
                if (auto* prev = findLayer(state_, messages_.historyLayer)) {
                    prev->discardVoiceLinks();
                    if (browsing_ || prev->hideWhenDone) finishText(*prev);
                    prev->visible = false;
                }
                messages_.historyLayer = id;
                auto& target = layer(id);
                properties(target, cmd);
                target.visible = browsing_;
            }
            if (cmd.args.count("write"))
                messages_.recording = !cmd.get("write").empty() && layerSwitch(cmd, "write", false);
            if (cmd.args.count("includefont"))
                messages_.includeFont = !cmd.get("includefont").empty() && layerSwitch(cmd, "includefont", false);
            if (!browsing_ && cmd.args.count("clear")) clearHistory();
            auto margin = [&](const char* key, float& value) {
                const auto it = cmd.args.find(key);
                if (it == cmd.args.end()) return;
                const auto number = std::strtod(it->second.c_str(), nullptr);
                value = std::abs(number) <= std::numeric_limits<float>::max() ? float(number) : 0;
            };
            margin("set_margin_top", marginTop_);
            margin("set_margin_middle", marginMiddle_);
            margin("set_margin_bottom", marginBottom_);
            return Reply::ok();
        }
        messages_.includeFont = layerSwitch(cmd, "includefont", messages_.includeFont);
        // Unlike backloglayer's presence test, backlog compares the value
        // against the single byte '0'. Configuration alone never navigates.
        if (layerSwitch(cmd, "clear", false)) clearHistory();
        if (!cmd.args.count("mode") && !cmd.args.count("index")) return Reply::ok();
        const auto mode = cmd.get("mode", "1");
        if (mode == "0" || mode == "close" || mode == "clear" || (mode == "toggle" && browsing_)) {
            if (mode == "clear") clearHistory();
            if (auto* l = findLayer(state_, messages_.historyLayer)) {
                l->discardVoiceLinks();
                if (browsing_ && l->visible && l->kind == LayerKind::text && mode != "clear") {
                    startDeparture(*l, PageTurns::upOut);
                    l->hideWhenDone = l->textBusy();
                    l->visible = l->hideWhenDone;
                } else {
                    if (browsing_ || l->hideWhenDone) finishText(*l);
                    l->visible = false;
                }
            }
            fadeConfiguredLayers(hiddenBacklogLayers_, false);
            view_ = {};
            if (browsing_) issueEvent(state_, "backlogout", cmd.args);
            browsing_ = false;
            return Reply::ok();
        }
        if (messages_.history.empty()) return Reply::ok("0");
        const auto last = messages_.history.size() - 1;
        auto index = browsing_ ? std::min(historyIndex_, last) : last;
        if (mode == "prev" && index) --index;
        if (mode == "next" && index < last) ++index;
        if (cmd.args.count("index")) index = static_cast<std::size_t>(
            std::clamp(cmd.number("index"), 0., double(last)));
        auto reply = replayPage(index);
        if (reply.status != Status::ok) return reply;
        historyIndex_ = index;
        layer(messages_.historyLayer).visible = true;
        if (!browsing_) {
            fadeConfiguredLayers(hiddenBacklogLayers_, true);
            issueEvent(state_, "backlogin", cmd.args);
        }
        browsing_ = true;
        return Reply::ok("1");
    }

    Reply editLayer(const std::string& id, const Command& cmd) {
        if (id.empty() || id.size() > 512) return Reply::error("invalid editable layer");
        if (const auto filter = pixelEdit(cmd)) {
            const auto* source = state_.layers.current().find(id);
            if (!source) return Reply::error("指定されたレイヤーが見つかりません。");
            if (source->kind == LayerKind::sequence)
                return Reply::error("lyedit: animated frame editing is unsupported");
            if (!source->image) return Reply::error("このレイヤーにはサーフェイスがありません。");
            if (!source->declarations || source->image->monochrome)
                return Reply::error("このレイヤーはピクセル操作できません。");
            auto edited = state_.images.editedCopy(*source->image, *filter);
            if (!edited) return Reply::error("lyedit: surface transfer failed");
            auto& working = state_.layers.replaceEditedSurface(id, std::move(edited));
            recordImage(working, cmd, "lyedit");
            return Reply::ok();
        }
        const auto mode = cmd.get("mode");
        if (mode == "add" || mode == "multiply" || mode == "blend")
            return Reply::error("lyedit: unsupported pixel operation: " + mode);
        // Keep the legacy text-input command separate from image operations.
        if (mode == "disable" || mode == "0") {
            if (editing_ == id) editing_.clear();
            layer(id).editAction.clear();
            return Reply::ok();
        }
        Command seed = cmd;
        seed.args["id"] = id;
        seed.args["data"] = cmd.get("data", cmd.get("text", layer(id).text));
        auto reply = text(seed, "text");
        if (reply.status != Status::ok) return reply;
        editing_ = id;
        layer(id).editAction = cmd.args;
        return Reply::ok();
    }

    Reply updateWidgets(const Frame& frame) {
        if (editing_.empty() && !browsing_) return Reply::ok();
        for (const auto& event : frame.events) {
            if (event.name != "keydown" && event.name != "wheel") continue;
            const Command input{event.name, event.args};
            const auto key = input.get("key");
            if (browsing_) {
                std::string action;
                if (key == "Escape") action = "close";
                if (key == "PageUp" || input.number("delta") < 0) action = "prev";
                if (key == "PageDown" || input.number("delta") > 0) action = "next";
                if (!action.empty()) {
                    auto reply = backlog({"backlog", {{"mode", action}}}, "backlog");
                    if (reply.status == Status::error) return reply;
                }
                continue;
            }
            if (editing_.empty() || key.empty() || input.flag("ctrl") || input.flag("alt")) continue;
            auto* l = findLayer(state_, editing_);
            if (!l) { editing_.clear(); continue; }
            Command change{"lyedit", l->editAction};
            auto value = l->text;
            if (key == "Enter" || key == "Escape") {
                change.args["data"] = value;
                change.args["cancel"] = key == "Escape" ? "1" : "0";
                issueEvent(state_, "lyedit", change.args);
                editing_.clear();
                continue;
            }
            if (key == "Backspace") {
                if (value.empty()) continue;
                auto end = value.size() - 1;
                while (end && (value[end] & 0xc0) == 0x80) --end;
                value.resize(end);
            } else {
                const char* p = key.data();
                decodeUtf8(p, p + key.size());
                if (p != key.data() + key.size() || value.size() + key.size() > 65536 ||
                    splitUtf8(value).size() >= change.number("maxlength", 4096)) continue;
                value += key;
            }
            change.args["id"] = editing_;
            change.args["data"] = std::move(value);
            auto reply = text(change, "text");
            if (reply.status != Status::ok) return reply;
        }
        return Reply::ok();
    }

public:
    Scene(Host& host, std::uint64_t budget) : state_(budget) {
        state_.host = &host;
        state_.defaultFont = "font/sourcehansans-medium.otf";
    }
    bool prepare() { return prepareStage(state_); }
    ~Scene() override { shutdownGl(state_); }

    void recordVoice(const Command& command) override {
        // The sound's id belongs to media. The message stack owns the page;
        // rp decides later whether that page is retained.
        if (messages_.currentTarget == messages_.historyLayer) return;
        messages_.captures[messages_.currentTarget].page.appendVoice({command.args, command.line});
    }

    void setClickMarker(ClickMarker kind) override {
        if (!activeMarker_.layer.empty()) {
            if (auto* old = findLayer(state_, activeMarker_.layer)) old->visible = false;
            trace("text", "marker-off", activeMarker_.layer);
            activeMarker_ = {};
            waitingMessage_.clear();
        }
        if (kind == ClickMarker::hidden) return;
        const auto* message = findLayerConst(state_, messages_.currentTarget);
        if (!message) return;
        const auto definition = messages_.cues.find(message->id);
        if (definition == messages_.cues.end()) return;
        const auto& cues = definition->second;
        const auto& next = kind == ClickMarker::page ? cues.pageMarker : cues.marker;
        if (!next.enabled) return;
        auto* marker = findLayer(state_, next.layer);
        if (!marker || marker == message) return;
        waitingMessage_ = message->id;
        activeMarker_ = next;
        activeMarker_.layer = marker->id;
        trace("text", "marker-on", activeMarker_.layer, kind == ClickMarker::page);
        positionMarker();
    }

    bool defineAutoIcon(const std::string& layer, bool enabled) override {
        const auto owner = resolveLayerPath(state_, messages_.currentTarget);
        const auto id = resolveLayerPath(state_, layer);
        if (owner.size() > 512 || id.size() > 512) return false;
        if (!enabled && !messages_.cues.count(owner)) return true;
        auto& icon = messages_.cues[owner].automatic;
        icon.enabled = enabled;
        // Omitting layer clears the entry gate, not the name used on exit.
        if (enabled) icon.layer = id;
        return true;
    }

    void showAutoIcon(bool active) override {
        const auto it = messages_.cues.find(resolveLayerPath(state_, messages_.currentTarget));
        if (it == messages_.cues.end()) return;
        const auto& icon = it->second.automatic;
        if ((active && !icon.enabled) || icon.layer.empty()) return;
        if (auto* indicator = findLayer(state_, icon.layer)) {
            indicator->visible = active;
            trace("text", "auto-icon", indicator->id, active);
        }
    }

    void flushPrints() override {
        state_.timeMs = state_.host->frame().nowMs;
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            if (!state_.layers[i].pendingPrint) continue;
            auto& l = state_.layers.edit(i);
            // Eager reflow measures each print, but the link spans the whole
            // batch. Seal it only when the pending layout becomes visible.
            l.openLink.clear();
            schedule(l, "in", *l.pendingPrint);
        }
    }

    std::optional<Fields> layerInfo(const std::string& id) const override {
        const auto* target = findLayerConst(state_, resolveLayerPath(state_, id));
        if (!target) return std::nullopt;
        return describeLayer(*target);
    }

    HistoryView historyView() const override { return view_; }

    std::optional<float> pageOffset(std::uint32_t index) const override {
        if (index >= historySize()) return std::nullopt;
        return messages_.history[index].offset;
    }

    std::size_t historySize() const override { return messages_.history.size(); }

    std::optional<std::string> pageAnnotation(std::uint32_t index) const override {
        if (index >= historySize()) return std::nullopt;
        return messages_.history[index].annotation;
    }

    void capture(slot::Presentation& out) const override {
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            const auto& l = state_.layers[i];
            if (!l.declarations) continue;
            auto& sequence = out.layers[l.id];
            // Empty groups are invalid, never silently truncate on overflow.
            if (l.declarations->bytes > slot::maxSection) continue;
            sequence = l.declarations->commands;
            // Recreating a named image inherits its old order and transform
            // parent. Neither needs to be present in the new declaration.
            // A later rename can also move the root without a lyprop tag.
            for (auto it = sequence.rbegin(); it != sequence.rend(); ++it) {
                if (it->name == "lyedit") continue; // Only creation and lyprop apply placement.
                it->args["z"] = std::to_string(l.z);
                it->args["parent"] = l.parent;
                break;
            }
        }
    }

    std::unique_ptr<slot::Publication> prepare(const slot::Presentation& data) override {
        std::unordered_set<std::string, LayerPathHash, LayerPathEqual> names;
        std::unordered_set<std::string> ancestors;
        for (const auto& [id, sequence] : data.layers) {
            // Numeric paths have aliases (e.g. 01 and 1). They cannot own
            // two different declarations in a single working page.
            if (!names.insert(id).second || sequence.empty()) return {};
            for (auto dot = id.find('.'); dot != id.npos; dot = id.find('.', dot + 1)) {
                ancestors.insert(id.substr(0, dot));
                if (ancestors.size() > 4096) return {};
            }
        }
        // Assemble a complete working page before the audio device can commit.
        // Keep the displayed page, pending edits and insertion counter intact
        // if any image, mask or later component rejects the plan.
        auto staged = state_.layers.stageWithoutImages();
        auto serial = serial_;
        for (const auto& [id, sequence] : data.layers) {
            Layer target;
            // Old descendants and newly implied ancestors share one spelling.
            // The path index accepts numeric aliases, but subtree edits and
            // per-layer activity also have to agree on the stored prefix.
            target.id = staged->resolvePath(state_.layers.current().resolvePath(id));
            if (target.id.size() > 512) return {};
            const auto dot = target.id.rfind('.');
            if (dot != id.npos) target.parent = target.id.substr(0, dot);
            target.z = 10000;
            if (buildImage(target, sequence.front()).status != Status::ok) return {};
            target.declarations = std::make_shared<ImageDeclarations>();
            for (const auto& block : sequence) {
                if (block.name == "lyprop") applyImageProperties(target, block);
                if (block.name == "lyedit") {
                    const auto filter = pixelEdit(block);
                    if (!filter || !target.image) return {};
                    auto edited = state_.images.editedCopy(*target.image, *filter);
                    if (!edited) return {};
                    target.adoptPixelEdit(std::move(edited));
                }
                recordImage(target, block, block.name);
            }
            if (target.declarations->bytes > slot::maxSection) return {};
            staged->restoreImage(std::move(target), serial);
        }
        // Include images absent from the slot. Snapshot the old page's names
        // now so publication can drop its frame views before the timelines.
        const auto restored = names.size();
        const auto& old = state_.layers.current();
        for (std::size_t i = 0; i < old.size(); ++i)
            if (old[i].declarations) names.insert(old[i].id);
        return slot::onPublish([this, staged = std::move(staged), serial, restored,
                                replaced = std::move(names)]() mutable {
            state_.layers.replaceWorking(std::move(staged));
            discardLayerActivity([&](const std::string& id) { return replaced.count(id) != 0; });
            serial_ = serial;
            trace("scene", "restore-images", {}, restored);
            return true;
        });
    }

    bool saveMessages(std::string& data) const override {
        return messages_.encode(data);
    }
    std::unique_ptr<slot::Publication> prepareMessages(std::string_view data) override {
        MessageState next;
        if (!next.decode(data)) return {};
        return slot::onPublish([this, next = std::move(next)]() mutable {
            publishMessages(std::move(next));
            return true;
        });
    }

private:
    void publishMessages(MessageState&& next) {
        const auto oldLayer = messages_.historyLayer;
        messages_ = std::move(next);
        setClickMarker(ClickMarker::hidden);
        if (const auto* old = findLayerConst(state_, oldLayer); old && (browsing_ || old->hideWhenDone)) {
            auto& previous = *findLayer(state_, oldLayer);
            previous.discardVoiceLinks();
            finishText(previous);
            previous.visible = false;
        }
        historyIndex_ = 0;
        view_ = {};
        browsing_ = false;
        trace("text", "restore-messages", messages_.historyLayer, messages_.history.size());
    }

public:
    std::vector<Event> pointerActions(const Event& input) override {
        sortLayers(state_);
        return routePointer(state_, input);
    }

    std::vector<Event> layerActions(const PointerFrame& pointer) override {
        state_.linkPointer = pointer;
        sortLayers(state_);
        return sampleLayers(state_, pointer);
    }

    std::optional<DragRequest> startLayerDrag(const std::string& id, float x, float y) override {
        auto* target = findLayer(state_, id);
        if (!target) return std::nullopt;
        DragRequest request;
        if (target->draggable) {
            request.started = true;
            startDrag(state_, *target, x, y, request.actions);
        }
        return request;
    }

    void finishDragStart(std::uint64_t ticket) override {
        // The callback may rename, move, disable or recreate its layer.
        // A script name or a pointer into the sorted vector cannot identify it.
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            const auto& drag = state_.layers[i].drag;
            if (!drag || drag->pending != ticket) continue;
            auto& layer = state_.layers.edit(i);
            layer.drag->originX = layer.x;
            layer.drag->originY = layer.y;
            layer.drag->pending = 0;
            return;
        }
    }

    Reply command(const Command& input) override {
        // Close the message's replay span, not the sound channel. Neither a
        // sound id nor a layer alias selects the owner of this marker.
        if (!input.name.empty() && input.name.front() == '/' && lowerAscii(input.name) == "/voice") {
            if (messages_.currentTarget != messages_.historyLayer)
                messages_.captures[messages_.currentTarget].page.endVoice();
            return Reply::ok();
        }
        const auto key = input.args.count("id") ? "id" : "layer";
        const auto requested = input.get(key);
        // The selected spelling is itself a script value, including on pop.
        // Resolve numeric aliases only when looking up the drawable layer.
        if (input.name == "chgmsg" || input.name == "/chgmsg") return dispatch(input, requested);
        const auto id = resolveLayerPath(state_, requested);
        // Hand the same spelling to all consumers, including widget, text
        // and event maps. Avoid copying command fields in the usual case.
        if (id == requested) return dispatch(input, id);
        if (id.size() > 512) return Reply::error("layer id too long");
        auto resolved = input;
        resolved.args[key] = id;
        return dispatch(resolved, id);
    }

    Reply dispatch(const Command& cmd, const std::string& id) {
        const auto op = lowerAscii(cmd.name);
        const auto& frame = state_.host->frame();
        state_.timeMs = frame.nowMs;
        if (!ensureInit(state_)) return Reply::error("WebGL renderer initialization failed");
        if (op == "slider" && (cmd.args.count("background_path") || cmd.args.count("controller_path")) &&
            cmd.flag("allow", true) && lowerAscii(cmd.get("mode")) != "delete")
            return imageSlider(id, cmd);
        if (auto reply = interaction_.command(state_, cmd); reply.status != Status::unhandled) return reply;
        if (op == "scene.inputblocked") return Reply::ok(inputBlocked(state_, cmd.number("x"), cmd.number("y")) ? "1" : "0");
        if (op == "restorefontcache") return restoreFontCache(state_, cmd.get("path"));
        if (op == "lyshader") return loadShader(state_, cmd);
        if (op == "lysave") return saveLayer(state_, cmd);
        if (op == "lyrename") {
            const auto to = cmd.get("newid", cmd.get("to", cmd.get("name")));
            return renameLayer(id, resolveLayerPath(state_, to));
        }
        if (op == "backlog" || op == "backloglayer" || op == "writebacklog") return backlog(cmd, op);
        if (op == "hide") {
            if (cmd.args.count("window")) {
                hiddenWindowLayers_.clear();
                std::istringstream names(cmd.get("window"));
                for (std::string name; std::getline(names, name, ',');)
                    if (!name.empty()) hiddenWindowLayers_.insert(name);
                return Reply::ok();
            }
            auto* message = findLayer(state_, cmd.get("id", messages_.currentTarget));
            if (!message) return Reply::ok("0");
            const bool shown = message->visible && !message->hideWhenDone;
            const bool hide = cmd.get("mode") == "toggle" ? shown : cmd.flag("mode", true);
            if (hide == shown) {
                auto result = text(cmd, hide ? "msgoff" : "msgon");
                if (result.status != Status::ok) return result;
                fadeConfiguredLayers(hiddenWindowLayers_, !hide);
                issueEvent(state_, hide ? "hidein" : "hideout", cmd.args);
            }
            return Reply::ok(hide ? "1" : "0");
        }
        if (op == "lyedit") return editLayer(id, cmd);
        if (op == "takess") return takeScreenshot(state_);
        if (op == "savess") return saveScreenshot(state_, cmd);
        if (op == "flip") {
            flushPrints();
            sortLayers(state_);
            if (state_.transition.active) {
                renderScene(state_);
                if (!state_.drawError.empty()) return Reply::error(state_.drawError);
            } else {
                state_.flipPage();
            }
            trace("renderer", "flip", {}, frame.number);
            return Reply::ok();
        }
        if (op == "tweenset") { sequences_.emplace_back(); return Reply::ok(); }
        if (op == "/tweenset") {
            if (sequences_.empty()) return Reply::error("unmatched /tweenset");
            sequences_.pop_back();
            return Reply::ok();
        }
        if (op == "scene.message") return messageValue(cmd.get("property"));
        if (op == "scene.get") {
            const auto* l = findLayerConst(state_, id.empty() ? messages_.currentTarget : id);
            if (!l) return Reply::error("no such layer: " + id);
            if (cmd.get("property") == "text") return Reply::ok(l->text);
            return Reply::ok(std::to_string(property(*l, cmd.get("property"))));
        }
        if (op == "scene.transition") {
            // Script dispatch precedes drawing. Resume at the tween endpoint
            // without retiring the rule image or committing the final frame here.
            const auto& t = state_.transition;
            const bool waiting = t.active && (!t.usesTweenClock() || t.tweenProgress(frame.monotonicMs) < 1.0);
            return Reply::ok(waiting ? "1" : "0");
        }
        if (op == "scene.finish-transition") {
            state_.transition.active = false;
            state_.transition.ruleImage.reset();
            state_.transition.movingSource.reset();
            trace("animation", "skip", state_.transition.kind);
            return Reply::ok();
        }
        if (op == "scene.text-busy" || op == "scene.finish-text") {
            flushPrints();
            bool busy = false;
            for (std::size_t i = 0; i < state_.layers.size(); ++i) {
                const auto& l = state_.layers[i];
                if (!l.textBusy() || (!id.empty() && !belongs(l.id, id))) continue;
                // Queries observe the last scene update. Only a skip can
                // complete a run before its final pose has been submitted.
                if (op == "scene.finish-text") finishText(state_.layers.edit(i));
                else busy = true;
            }
            return Reply::ok(busy ? "1" : "0");
        }
        if (op == "scene.busy") {
            bool busy = state_.transition.active || state_.shakeUntilMs > frame.nowMs;
            for (const auto& t : state_.tweens) if (t.loop >= 0 && (id.empty() || belongs(t.layer, id))) busy = true;
            for (const auto& a : state_.animations)
                if (id.empty() || a.layer == id) busy |= a.waiting();
            return Reply::ok(busy ? "1" : "0");
        }
        if (op == "isloadingsurface") {
            if (!cmd.args.count("file") && !cmd.args.count("0")) return Reply::ok(prefetch_.empty() ? "0" : "1");
            const auto path = normalizeResourcePath(cmd.get("file", cmd.get("0")));
            return Reply::ok(std::find(prefetch_.begin(), prefetch_.end(), path) != prefetch_.end() ? "1" : "0");
        }
        if (op == "clearsurfaceloadqueue") { prefetch_.clear(); return Reply::ok(); }
        if (op == "bindsurface" || op == "bindsurfacefile" || op == "bindsurfaceasync" || op == "unbindsurface") {
            auto path = normalizeResourcePath(cmd.get("file", cmd.get("0")));
            if (path.empty()) return Reply::error("missing surface path");
            if (op == "unbindsurface") {
                const bool invalidate = cmd.flag("invalidate");
                auto queued = std::find(prefetch_.begin(), prefetch_.end(), path);
                if (queued != prefetch_.end()) {
                    prefetch_.erase(queued);
                    if (!invalidate) return Reply::ok("1");
                }
                if (invalidate) invalidateImage(state_, path);
                else if (auto bound = state_.bindings.find(path); bound != state_.bindings.end())
                    state_.bindings.erase(bound); // one successful bind, not every owner
            } else if (op == "bindsurfaceasync") {
                if (std::find(prefetch_.begin(), prefetch_.end(), path) == prefetch_.end()) prefetch_.push_back(path);
            }
            else {
                std::string error;
                ImageLease ref;
                if (!loadImageTexture(state_, path, ref, error)) return Reply::error(error);
                state_.bindings.emplace(path, std::move(ref));
            }
            return Reply::ok("1");
        }
        if (op == "chgmsg" || op == "/chgmsg" || op == "font" || op == "/font" || op == "text" ||
            op == "ruby" || op == "/ruby" || op == "print" || op == "rt" || op == "rp" ||
            op == "fontinit" || op == "fontdefault" || op == "scetween" || op == "prohibit" || op == "glyph" ||
            op == "link" || op == "/link" || op == "linkenable" || op == "linkdisable" ||
            op == "linkreset" || op == "scein" || op == "sceout" ||
            op == "indent" || op == "indentmodify" || op == "wordparts" ||
            op == "msgon" || op == "msgoff" || op == "cleartext")
            return text(cmd, op);
        if (op == "trans" || op == "transition") {
            auto t = parseTransition(cmd.get("type", "crossfade"), frame.nowMs);
            t.file = cmd.get("rule");
            const auto type = cmd.get("type");
            const double duration = type == "0" ? 0 : cmd.number("time", 300);
            t.durationMs = std::max(0., duration);
            // A type 1 fade still starts a tween at time=0. Type 0 flips immediately.
            t.active = t.durationMs > 0 || (type == "1" && duration == 0 && t.file.empty());
            if (t.active && (type == "2" || type == "rule" || !t.file.empty())) {
                std::string error;
                if (!loadImageTexture(state_, t.file, t.ruleImage, error)) return Reply::error("transition: " + error);
                t.kind = "rule";
                t.ruleVague = static_cast<int>(std::clamp(cmd.number("vague", 15.), 0., 255.));
            } else if (type == "1") t.kind = "crossfade";
            if (t.active && t.usesTweenClock()) {
                t.startMs = frame.monotonicMs;
                t.pendingTweenClock = true;
            }
            if (t.kind == "color") {
                Layer tint;
                setColor(tint, cmd.get("color", type == "white" ? "ffffff" : "000000"));
                t.r = tint.colorR; t.g = tint.colorG; t.b = tint.colorB;
            }
            t.direction = std::clamp(cmd.number("direction"), 0., 3.);
            // Loading the rule can suspend script dispatch. Resolve the old
            // page only after that read, before installing the new overlay.
            if (t.active && state_.layers.hasUnpresentedFlip()) {
                auto source = RenderPurpose::transitionSource;
                if (!state_.transition.active) {
                    if (t.kind == "rule") source = RenderPurpose::ruleSource;
                    if (t.kind == "crossfade" && t.durationMs > 0) source = RenderPurpose::fadeSource;
                }
                renderScene(state_, source);
                if (!state_.drawError.empty()) return Reply::error(state_.drawError);
            }
            if (t.active && t.kind == "rule")
                t.movingSource = state_.layers.retainMovingSource(state_.tweens);
            // A replacement starts a new destination. Keep the previous one
            // until the rule load and any pending source render have succeeded.
            state_.incomingPage.reset();
            // Replace the compositor's rule only on a successful direct fit.
            // A fade or a scaled input does not install a new full-size image.
            if (t.ruleImage && t.ruleImage->width == frame.width && t.ruleImage->height == frame.height)
                state_.fullSizeRule = t.ruleImage;
            state_.transition = std::move(t);
            trace("animation", "transition", state_.transition.kind, state_.transition.durationMs);
            return state_.transition.active ? Reply{Status::wait, "scene.transition"} : Reply::ok();
        }
        if (op == "quake" || op == "shake") {
            state_.shakeAmp = cmd.number("power", cmd.number("amp", 4));
            state_.shakeUntilMs = frame.nowMs + cmd.number("time", 300);
            return Reply::ok();
        }
        if (op == "lyclear") { erase(id); return Reply::ok(); }
        if (id.size() > 512) return Reply::error("layer id too long");
        if (op == "lytweendel") {
            const auto key = cmd.get("param", cmd.get("property"));
            if (key.empty()) killTweens(state_, id, std::nullopt);
            else killTweens(state_, id, TweenBinding::resolve(key).track);
            return Reply::ok();
        }
        if (id.empty()) return {};
        if (op == "lydel") { erase(id); return Reply::ok(); }
        if (op == "lyc" || op == "lyc2" || op == "image") return image(id, cmd);
        if (op == "lyprop") {
            auto& target = layer(id);
            applyImageProperties(target, cmd);
            state_.layers.noteImageProperties(target);
            recordImage(target, cmd, op);
            return Reply::ok();
        }
        if (op == "lyevent" || op == "lyeventdel" || op == "scene.listener") {
            const auto type = lowerAscii(cmd.get("type", op == "lyeventdel" ? "" : "click"));
            const auto mode = lowerAscii(cmd.get("mode", "init"));
            const auto source = op == "scene.listener" ? "seton" + type : "lyevent";
            // seton* and lyevent write the same six pointer slots. Keep
            // keyboard and wheel listeners out of the pointer slot set.
            const auto matches = [&](const ClickHandler& h) {
                if (type.empty()) return h.source == source;
                return type == h.type;
            };
            const auto sameRegistration = [&](const ClickHandler& h) {
                // WASM 2837 compares the event type and full argument map before erasing.
                return matches(h) && h.args == cmd.args;
            };
            const bool clear = op == "lyeventdel" || mode == "delete" || mode == "reset";
            if (mode == "enable" || mode == "disable" || clear) {
                for (std::size_t i = 0; i < state_.layers.size(); ++i) {
                    const auto& name = state_.layers[i].id;
                    if (op == "lyeventdel" ? !belongs(name, id) : name != id) continue;
                    auto& target = state_.layers.edit(i);
                    auto& list = target.handlers;
                    if (clear)
                        list.erase(std::remove_if(list.begin(), list.end(), matches), list.end());
                    else for (auto& h : list) if (matches(h)) h.enabled = mode == "enable";
                    if (list.empty()) target.pointerInside = false;
                }
                return Reply::ok();
            }
            auto& l = layer(id);
            if (mode == "init")
                l.handlers.erase(std::remove_if(l.handlers.begin(), l.handlers.end(), sameRegistration), l.handlers.end());
            ClickHandler h;
            h.source = source;
            h.layer = id;
            h.function = cmd.get("function"); h.argument = cmd.get("argument");
            h.handler = cmd.get("handler", h.function.empty() ? "" : "calllua");
            h.type = type; h.once = cmd.flag("once"); h.args = cmd.args;
            l.handlers.push_back(std::move(h));
            return Reply::ok();
        }
        if (op == "animedel") { cancelAnimation(id); return Reply::ok(); }
        if (op == "anime" || op == "lyanime") {
            const auto mode = lowerAscii(cmd.get("mode"));
            if (!mode.empty() && mode != "init" && !findLayerConst(state_, id))
                return Reply::error("no such animation: " + id);
            return animation(layer(id), cmd);
        }
        if (op == "lytween") {
            Tween t(cmd.get("param", cmd.get("property", "alpha")));
            if (t.binding.track == TweenBinding::Track::invalid)
                return Reply::error("unknown tween property: " + t.property);
            auto& l = layer(id);
            t.id = cmd.get("name", id); t.layer = id;
            t.from = cmd.number("from", t.binding.read(l));
            t.to = cmd.number("to", t.from);
            t.startMs = frame.nowMs;
            t.scriptClock = Tween::ScriptClock{frame.number, std::nullopt, {}};
            t.durationMs = std::max(0., cmd.number("time"));
            t.delayMs = std::max(0., cmd.number("delay"));
            t.loop = std::clamp(cmd.number("loop"), -1., 100000.);
            t.yoyo = cmd.flag("yoyo"); t.ease = easing(cmd.get("ease"));
            t.callback = cmd.get("function"); t.eraseLayer = cmd.flag("delete");
            t.args = cmd.args;
            parseLytweenExtraFields(cmd.args, t);
            if (!sequences_.empty()) {
                auto& end = sequences_.back()[{id, t.binding.track}];
                t.sampleOnStart = end > frame.nowMs && !cmd.args.count("from");
                t.delayMs += std::max(0., end - frame.nowMs);
                end = frame.nowMs + t.delayMs + t.durationMs +
                      (t.durationMs + t.loopDelayMs) * std::max(0, t.loop);
            }
            if (!t.delayMs) {
                killTweens(state_, id, t.binding.track);
                t.binding.write(l, t.durationMs ? t.from : t.to);
                if (!t.durationMs) {
                    if (t.eraseLayer) erase(id);
                    if (!t.callback.empty()) issueEvent(state_, "calllua", t.args);
                    return Reply::ok();
                }
            }
            // Adjacent steps in a sequence share an id but start at different times.
            scheduleUniqueFloatTween(state_.tweens, std::move(t));
            return Reply::ok();
        }
        return {};
    }

    Reply drawMovie(const MovieFrame& movie) override {
        return renderMovie(state_, movie);
    }

    Reply update() override {
        const auto& f = state_.host->frame();
        state_.timeMs = f.nowMs;
        state_.frameNumber = static_cast<int>(f.number & 0x7fffffff);
        if (!ensureInit(state_)) return Reply::error("WebGL renderer initialization failed");
        if (!prefetch_.empty()) {
            auto path = std::move(prefetch_.front()); prefetch_.pop_front();
            ImageLease ref;
            std::string error;
            bool ok = loadImageTexture(state_, path, ref, error);
            if (ok) state_.bindings.emplace(path, std::move(ref));
            trace("scene", ok ? "prefetched" : "prefetch-error", path, prefetch_.size());
            state_.host->post({"surfacefinish", {{"file", path}, {"error", error}}});
        }
        const double textNow = state_.textTimeMs();
        for (std::size_t i = 0; i < state_.layers.size(); ++i) {
            const auto& current = state_.layers[i];
            if (!current.textBusy()) continue;
            if (current.pendingTextClock() || (current.departingPage && current.departingPage->pendingTextClock())) {
                auto& layer = state_.layers.edit(i);
                layer.startTextClocks(f.number, textNow);
                if (layer.departingPage) layer.departingPage->startTextClocks(f.number, textNow);
            }
            const auto& l = state_.layers[i];
            if (l.departingPage && !l.departingPage->textFinished(textNow)) continue;
            if (l.textFinished(textNow)) {
                trace("text", "complete", l.id, l.characterCount);
                finishText(state_.layers.edit(i));
            } else if (l.departingPage) {
                state_.layers.edit(i).departingPage.reset();
            }
        }
        if (auto reply = updateWidgets(f); reply.status == Status::error) return reply;
        flushPrints();
        std::vector<std::string> deletedLayers;
        applyTweens(state_, f, deletedLayers);
        for (const auto& id : deletedLayers) erase(id);
        if (auto reply = applyAnimations(state_, f.nowMs); reply.status == Status::error) return reply;
        positionMarker();
        sortLayers(state_);
        interaction_.update(state_);
        if (auto reply = dispatchTextLinks(state_, f); reply.status != Status::ok) return reply;
        dispatchInputEvents(state_, f);
        layoutHistory(f);
        renderScene(state_);
        if (!state_.drawError.empty()) return Reply::error(state_.drawError);
        state_.images.trim();
        trace("renderer", "layers", {}, state_.layers.size());
        return Reply::ok();
    }
};
} // namespace
} // namespace artemis::scene

namespace artemis {
std::unique_ptr<SceneComponent> makeScene(Host& host, std::uint64_t surfaceCacheBytes) {
    auto scene = std::make_unique<scene::Scene>(host, surfaceCacheBytes);
    if (!scene->prepare()) return nullptr;
    return scene;
}
} // namespace artemis
