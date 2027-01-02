#include "scene_internal.hpp"

#include <GLES2/gl2.h>
#include <algorithm>

namespace artemis::scene {
namespace {
// The game supplies fragment shaders in the package. Keep the original GLSL
// body on the GPU; the wrapper just handles the layer tint, mask and opacity.
const char epilogue[] = R"glsl(
#undef main
varying highp vec4 v_color;
varying highp vec2 v_uv;
uniform highp float u_screen, u_screen_h, u_topDown;
uniform sampler2D u_mask;
uniform float u_maskMode, u_alpha, u_mode;
uniform highp float u_maskUScale;
uniform float u_negative, u_grayscale;
void main() {
    artemisEffect();
    if (u_negative > 0.5) gl_FragColor.rgb = 1.0 - gl_FragColor.rgb;
    if (u_grayscale > 0.5) gl_FragColor.rgb = vec3(dot(gl_FragColor.rgb, vec3(0.298912, 0.586611, 0.114478)));
    gl_FragColor *= v_color;
    gl_FragColor.a *= u_alpha;
    if (u_maskMode > 0.5) {
        vec2 coord = u_maskMode > 1.5 ? vec2(gl_FragCoord.x / u_screen,
            u_topDown > 0.5 ? gl_FragCoord.y / u_screen_h : 1.0 - gl_FragCoord.y / u_screen_h) : v_uv;
        coord.x *= u_maskUScale;
        vec4 maskValue = texture2D(u_mask, coord);
        gl_FragColor.a *= maskValue.r * maskValue.a;
    }
    if (u_mode > 4.5 && u_mode < 5.5) gl_FragColor.rgb *= gl_FragColor.a;
}
)glsl";

} // namespace

Reply loadShader(SceneState& state, const Command& cmd) {
    const auto id = cmd.get("id"), path = normalizeResourcePath(cmd.get("file"));
    if (id.empty() || id.size() > 512) return Reply::error("invalid shader id");
    auto previous = state.shaders.find(id);
    if (cmd.get("mode") == "delete") {
        if (previous != state.shaders.end()) {
            glDeleteProgram(previous->second.program);
            state.shaders.erase(previous);
        }
        for (std::size_t i = 0; i < state.layers.size(); ++i) {
            if (state.layers[i].shader != id) continue;
            auto& layer = state.layers.edit(i);
            layer.shader.clear();
            layer.shaderTexture.clear();
            layer.shaderSurfaces.clear();
            layer.shaderConstants.clear();
            layer.shaderImage.reset();
        }
        return Reply::ok();
    }
    if (path.empty() || (previous == state.shaders.end() && state.shaders.size() >= 256))
        return Reply::error("invalid shader registration: " + id);
    Bytes bytes;
    std::string error;
    if (!state.host->files().read(path, bytes, error)) return Reply::error(error);
    if (bytes.empty() || bytes.size() > 1024 * 1024 || std::find(bytes.begin(), bytes.end(), 0) != bytes.end())
        return Reply::error("invalid shader source: " + path);
    // Some shipped comments are encoded in CP932. GLSL ES 1.00 is ASCII.
    for (auto& ch : bytes) if (ch >= 128) ch = ' ';
    std::string fragment = "#define main artemisEffect\n";
    fragment.append(bytes.begin(), bytes.end());
    fragment += epilogue;
    DrawProgram program;
    if (!compileDrawProgram(program, fragment.c_str(), error))
        return Reply::error("shader " + path + ": " + error);
    program.uTex = glGetUniformLocation(program.program, "textureFore");
    for (const char* name : {"textureBack", "textureUser", "textureMask", "alpha", "colorMultiply",
             "maskTransitionStep", "maskTransitionVague"}) {
        const auto loc = glGetUniformLocation(program.program, name);
        if (loc >= 0) program.uniforms.emplace(name, loc);
    }
    if (previous != state.shaders.end()) glDeleteProgram(previous->second.program);
    state.shaders[id] = std::move(program);
    trace("renderer", "shader-registered", id, bytes.size());
    return Reply::ok();
}

bool bindEffect(SceneState& state, const Layer& layer, DrawProgram& shader) {
    // Reserve 0/1/2 for the back, foreground and mask, respectively.
    // A named textureUser is a live layer reference, not a filename.
    const bool namedUser = std::any_of(layer.shaderSurfaces.begin(), layer.shaderSurfaces.end(),
        [](const ShaderSurface& surface) { return surface.uniform == "textureUser"; });
    for (const auto& [name, loc] : shader.uniforms) {
        if (name == "textureMask") glUniform1i(loc, 2);
        else if (name == "textureBack") {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, state.historyTexture ? state.historyTexture : state.whiteTexture);
            glUniform1i(loc, 0);
        } else if (name == "textureUser") {
            if (namedUser) continue;
            if (layer.shaderTexture.empty()) {
                state.drawError = "missing textureUser: " + layer.shader;
                return false;
            }
            const int unit = 3 + static_cast<int>(layer.shaderSurfaces.size());
            glActiveTexture(GL_TEXTURE0 + unit);
            const bool loaded = layer.shaderImage ||
                loadImageTexture(state, layer.shaderTexture, layer.shaderImage, state.drawError);
            const auto texture = loaded ? layer.shaderImage->textureId(state.drawError) : 0;
            if (texture) glBindTexture(GL_TEXTURE_2D, texture);
            glActiveTexture(GL_TEXTURE0);
            if (!texture) return false;
            glUniform1i(loc, unit);
        } else if (name == "alpha") glUniform1f(loc, 1.f);
        else if (name == "colorMultiply") glUniform3f(loc, 1.f, 1.f, 1.f);
        else glUniform1f(loc, 0.f);
    }
    // An optimized-out uniform still occupies its declaration's texture unit.
    int unit = 3;
    for (const auto& surface : layer.shaderSurfaces) {
        const Layer* source = findLayerConst(state, surface.layer);
        const Layer* drawable = source && source->displayFrame ? source->displayFrame.get() : source;
        // A first sample also binds the upload. Select its unit before
        // resolving the texture so we cannot overwrite the previous sampler.
        glActiveTexture(GL_TEXTURE0 + unit);
        unsigned texture = state.whiteTexture;
        if (drawable && !drawable->surfaceId.empty()) {
            const auto target = state.surfaces.find(drawable->surfaceId);
            if (target != state.surfaces.end() && target->second.texture) texture = target->second.texture;
        } else if (drawable && drawable->image) {
            texture = drawable->image->textureId(state.drawError);
            if (!texture) {
                glActiveTexture(GL_TEXTURE0);
                return false;
            }
        }
        glBindTexture(GL_TEXTURE_2D, texture);
        const auto location = glGetUniformLocation(shader.program, surface.uniform.c_str());
        if (location >= 0) glUniform1i(location, unit);
        ++unit;
    }
    glActiveTexture(GL_TEXTURE0);
    // Each script record is a float array, including a one-element scalar.
    // Look up names on this program, not in a list of known game effects.
    for (const auto& constant : layer.shaderConstants) {
        const auto loc = glGetUniformLocation(shader.program, constant.name.c_str());
        if (loc >= 0) glUniform1fv(loc, static_cast<GLsizei>(constant.data.size()), constant.data.data());
    }
    trace("renderer", "shader", layer.shader, layer.shaderConstants.size());
    return true;
}
} // namespace artemis::scene
