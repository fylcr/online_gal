#include "scene_internal.hpp"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace artemis::scene {
namespace {

// Script scalar fields are signed integers; vectors retain float precision.
std::string integer(float value) {
    return std::to_string(std::fabs(value) < 0x1p31f ? static_cast<int>(value) : INT32_MIN);
}

std::string scalar(float value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.9g", static_cast<double>(value));
    return text;
}

std::string tuple(float a, float b, float c, float d) {
    return scalar(a) + "," + scalar(b) + "," + scalar(c) + "," + scalar(d);
}

void describeConstants(const Layer& layer, Fields& out) {
    out["shaderconstant.size"] = std::to_string(layer.shaderConstants.size());
    for (std::size_t i = 0; i < layer.shaderConstants.size(); ++i) {
        const auto& entry = layer.shaderConstants[i];
        const auto prefix = "shaderconstant." + std::to_string(i) + ".";
        out[prefix + "name"] = entry.name;
        out[prefix + "data.size"] = std::to_string(entry.data.size());
        for (std::size_t j = 0; j < entry.data.size(); ++j)
            out[prefix + "data." + std::to_string(j)] = scalar(entry.data[j]);
    }
}

// Rectangle assignments are atomic. An incomplete update must not erase
// a previous crop or replace only the leading coordinates.
bool rectangle(const std::string& text, std::array<float, 4>& values) {
    std::istringstream input(text);
    for (auto& value : values) {
        std::string part;
        if (!std::getline(input, part, ',') || !parseFloat(trimAscii(part), value) || !std::isfinite(value))
            return false;
    }
    return input.eof();
}

} // namespace

void applyDragArea(Layer& layer, const Command& cmd) {
    const auto it = cmd.args.find("dragarea");
    std::array<float, 4> v;
    if (it != cmd.args.end() && rectangle(it->second, v)) layer.dragArea = {v[0], v[1], v[2], v[3]};
}

void applyLayerCrop(Layer& layer, const Command& cmd) {
    const auto it = cmd.args.find("clip");
    std::array<float, 4> v;
    if (it == cmd.args.end() || !rectangle(it->second, v)) return;
    layer.setCrop(v[0], v[1], v[2], v[3]);
}

Fields describeLayer(const Layer& l) {
    const auto& area = l.dragArea;
    const auto tint = (std::uint32_t(l.tintHigh) << 24) | (l.colorR << 16) | (l.colorG << 8) | l.colorB;
    Fields out{
        {"left", integer(l.x)}, {"top", integer(l.y)},
        {"width", integer(l.width())}, {"height", integer(l.height())},
        {"alpha", integer((l.alpha / 255.f) * 255.f)},
        {"anchorx", integer(l.anchorX)}, {"anchory", integer(l.anchorY)},
        {"xscale", integer(l.scaleX * 100.f)}, {"yscale", integer(l.scaleY * 100.f)},
        {"rotate", integer(l.rotationDegrees)}, {"reversex", std::to_string(l.flipH)},
        {"reversey", std::to_string(l.flipV)}, {"visible", std::to_string(l.visible)},
        {"clip", tuple(l.uvX, l.uvY, l.uvW, l.uvH)},
        {"layermode", std::to_string(static_cast<int>(l.blend))},
        {"negative", std::to_string(l.negative)}, {"grayscale", std::to_string(l.grayscale)},
        {"colormultiply", std::to_string(static_cast<std::int32_t>(tint))}, {"shader", l.shader},
        {"clickablethreshold", std::to_string(static_cast<std::int32_t>(l.clickableThreshold))},
        {"draggable", std::to_string(l.draggable)},
        {"dragarea", tuple(area.left, area.top, area.right, area.bottom)}
    };
    if (l.image) {
        out["surfacewidth"] = std::to_string(l.image->width);
        out["surfaceheight"] = std::to_string(l.image->height);
    }
    describeConstants(l, out);
    return out;
}

} // namespace artemis::scene
