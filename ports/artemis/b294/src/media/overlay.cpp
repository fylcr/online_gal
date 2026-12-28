// Transparent overlay canvas for WASM browser video output. The overlay is a
// DOM <canvas> positioned over Module.canvas in logical frame coordinates.
#include "media_internal.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>

#include <cstdint>
#include <string>

namespace {
// Fixed scripts are evaluated by emscripten_run_script_string. Callers only
// append decimal numbers. HEAPU8 and Module are resolved in the module/loader
// closure rather than through Module.HEAPU8 (the original loader keeps HEAPU8
// in its own scope and exposes the canvas as Module.canvas).
constexpr char kCreateScript[] = R"JS((function(id,x,y,dw,dh,alpha,frameW,frameH,sideCut){
    if (typeof document === 'undefined' || !Module || !Module.canvas || !document.body) return '';
    if (!globalThis.__artemisMediaOverlays) globalThis.__artemisMediaOverlays = {};
    if (!globalThis.__artemisMediaLayout) {
        globalThis.__artemisMediaLayout = function(st) {
            const mc = (typeof Module !== 'undefined' && Module && Module.canvas) ? Module.canvas : null;
            if (!mc || !st || !st.canvas) return;
            const r = mc.getBoundingClientRect();
            const lw = st.frameW > 0 ? st.frameW : (mc.width || 1280);
            const lh = st.frameH > 0 ? st.frameH : (mc.height || 720);
            if (!mc.width || !mc.height) return;
            // Fit in drawing-buffer pixels first, then project to CSS pixels
            // just like the WebGL stage; movie controls use logical units.
            const f = Math.fround;
            const xFit = f(mc.width / lw), yFit = f(mc.height / lh);
            const fit = (st.sideCut ? Math.max : Math.min)(xFit, yFit);
            const sx = fit * r.width / mc.width;
            const sy = fit * r.height / mc.height;
            const dx = fit === xFit ? 0 : f(mc.width - f(lw * fit)) * .5;
            const dy = fit === yFit ? 0 : f(mc.height - f(lh * fit)) * .5;
            const x = dx * r.width / mc.width + st.x * sx;
            const y = dy * r.height / mc.height + st.y * sy;
            const c = st.canvas;
            // A fixed overlay outside the fullscreen element is hidden by
            // the browser's top layer. Reparent without losing its context.
            const stage = document.getElementById('stage');
            const owner = stage && document.fullscreenElement === stage ? stage : document.body;
            if (c.parentNode !== owner) owner.appendChild(c);
            c.style.left = (r.left + x) + 'px';
            c.style.top = (r.top + y) + 'px';
            // A fixed-position movie is outside the GL clipping rectangle.
            const cut = [-y, x + st.dw * sx - r.width, y + st.dh * sy - r.height, -x];
            c.style.clipPath = st.sideCut ? 'inset(' + cut.map(v => Math.max(0, v) + 'px').join(' ') + ')' : '';
            c.style.width = (st.dw * sx) + 'px';
            c.style.height = (st.dh * sy) + 'px';
            c.style.opacity = String(st.alpha);
            c.style.display = st.visible ? 'block' : 'none';
        };
    }
    let st = globalThis.__artemisMediaOverlays[id];
    if (!st) {
        const c = document.createElement('canvas');
        c.style.position = 'fixed';
        c.style.pointerEvents = 'none';
        c.style.zIndex = '2147483000';
        c.style.background = 'transparent';
        c.style.margin = '0';
        c.style.padding = '0';
        c.style.border = '0';
        st = {
            canvas: c,
            ctx: c.getContext('2d'),
            x: x, y: y, dw: dw, dh: dh,
            alpha: alpha / 255,
            frameW: frameW, frameH: frameH,
            visible: true
        };
        globalThis.__artemisMediaOverlays[id] = st;
    } else {
        st.x = x; st.y = y; st.dw = dw; st.dh = dh;
        st.alpha = alpha / 255;
        st.frameW = frameW; st.frameH = frameH;
        st.visible = true;
    }
    st.sideCut = sideCut;
    globalThis.__artemisMediaLayout(st);
    return '1';
}))JS";

constexpr char kSubmitScript[] = R"JS((function(id,rgba,w,h){
    const st = globalThis.__artemisMediaOverlays && globalThis.__artemisMediaOverlays[id];
    if (!st || !st.ctx || w <= 0 || h <= 0 || !(rgba >>> 0)) return '';
    const c = st.canvas;
    if (c.width !== w || c.height !== h) {
        c.width = w;
        c.height = h;
    }
    const bytes = w * h * 4;
    const copy = new Uint8ClampedArray(bytes);
    const address = rgba >>> 0;
    copy.set(HEAPU8.subarray(address, address + bytes));
    const img = new ImageData(copy, w, h);
    st.ctx.putImageData(img, 0, 0);
    if (globalThis.__artemisMediaLayout) globalThis.__artemisMediaLayout(st);
    return '1';
}))JS";

constexpr char kAlphaScript[] = R"JS((function(id,alpha){
    const st = globalThis.__artemisMediaOverlays && globalThis.__artemisMediaOverlays[id];
    if (!st) return '';
    st.alpha = alpha / 255;
    if (globalThis.__artemisMediaLayout) globalThis.__artemisMediaLayout(st);
    return '1';
}))JS";

constexpr char kReleaseScript[] = R"JS((function(id){
    const overlays = globalThis.__artemisMediaOverlays;
    const st = overlays && overlays[id];
    if (!st) return '';
    if (st.canvas && st.canvas.parentNode) st.canvas.parentNode.removeChild(st.canvas);
    delete overlays[id];
    return '1';
}))JS";

template <typename... Args>
void runFixedScript(const char* script, Args... args) {
    std::string code(script);
    code.push_back('(');
    bool first = true;
    auto add = [&](long long value) {
        if (!first) code.push_back(',');
        first = false;
        code += std::to_string(value);
    };
    (add(static_cast<long long>(args)), ...);
    code.push_back(')');
    const char* result = emscripten_run_script_string(code.c_str());
    (void)result;
}
} // namespace
#endif // __EMSCRIPTEN__

namespace artemis {
namespace media {
namespace overlay {

void create(int id, int x, int y, int dw, int dh, int alpha, int frameW, int frameH, bool sideCut) {
#ifdef __EMSCRIPTEN__
    runFixedScript(kCreateScript, id, x, y, dw, dh, alpha, frameW, frameH, sideCut);
#else
    (void)id; (void)x; (void)y; (void)dw; (void)dh; (void)alpha; (void)frameW; (void)frameH; (void)sideCut;
#endif
}

void submit(int id, const std::uint8_t* rgba, int width, int height) {
#ifdef __EMSCRIPTEN__
    const unsigned long address =
        static_cast<unsigned long>(static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(rgba)));
    runFixedScript(kSubmitScript, id, address, width, height);
#else
    (void)id; (void)rgba; (void)width; (void)height;
#endif
}

void setAlpha(int id, int alpha) {
#ifdef __EMSCRIPTEN__
    runFixedScript(kAlphaScript, id, alpha);
#else
    (void)id; (void)alpha;
#endif
}

void release(int id) {
#ifdef __EMSCRIPTEN__
    runFixedScript(kReleaseScript, id);
#else
    (void)id;
#endif
}

} // namespace overlay
} // namespace media
} // namespace artemis
