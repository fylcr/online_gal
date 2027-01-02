#include "browser_video.hpp"

#include <GLES2/gl2.h>
#include <emscripten/emscripten.h>
#include <cstdio>

namespace artemis::media {
namespace {
// Both loaders expose run_script_string. Only numeric arguments cross this
// boundary, never a resource name or code supplied by the game.
template<class... Args>
std::string call(const char* function, Args... args) {
    std::string code(function);
    code += '(';
    ((code += std::to_string(args), code += ','), ...);
    code.back() = ')';
    const char* result = emscripten_run_script_string(code.c_str());
    return result ? result : "";
}

constexpr char create[] = R"JS(((id,addr,len,loop,volume,fullscreen,previousId,replacingFullscreen) => {
    const g = globalThis;
    const previous = g.__artemisBrowserVideo;
    if (previous && previous.id !== previousId) return 'another movie is active';
    const v = previous ? previous.video : document.createElement('video');
    if (previous) previous.release(true);
    const movie = {id, video:v, url:null, error:'', playRequest:0, frames:0, lastTime:-1,
        fullscreen, replacingFullscreen: !!previous && !!replacingFullscreen};
    const current = () => g.__artemisBrowserVideo === movie;
    const listeners = [];
    const listen = (name, handler) => {
        const fn = () => { if (current()) handler(); };
        v.addEventListener(name, fn);
        listeners.push([name, fn]);
    };
    const ready = () => {
        g.artemis_fullscreen_video_copy_video = g.artemis_fullscreen_video_playing &&
            g.artemis_fullscreen_video_timeupdate;
    };
    listen('playing', () => { g.artemis_fullscreen_video_playing = true; ready(); });
    listen('timeupdate', () => { g.artemis_fullscreen_video_timeupdate = true; ready(); });
    listen('ended', () => { g.artemis_fullscreen_video_ended = true; });
    listen('error', () => { movie.error = 'media error ' + (v.error?.code || 0); });
    // Replacing src also queues abort for the old load on this same element.
    listen('abort', () => {
        if (v.networkState === v.NETWORK_EMPTY) movie.error = 'movie load aborted';
    });
    movie.pause = () => { ++movie.playRequest; v.pause(); };
    movie.play = () => {
        const request = ++movie.playRequest;
        const reject = e => {
            if (current() && request === movie.playRequest) movie.error = 'play: ' + e.name;
        };
        try { v.play()?.catch(reject); } catch (e) { reject(e); }
    };
    movie.setVolume = value => { v.volume = Math.min(1, Math.max(0, value / 1000)); };
    movie.release = (restart = false) => {
        if (!current()) return;
        g.__artemisBrowserVideo = null;
        for (const [name, fn] of listeners) v.removeEventListener(name, fn);
        movie.pause();
        if (movie.url) URL.revokeObjectURL(movie.url);
        if (!restart) {
            g.artemis_fullscreen_video = null;
            v.removeAttribute('src');
            v.load();
        }
    };
    g.__artemisBrowserVideo = movie;
    g.artemis_fullscreen_video = v;
    g.artemis_fullscreen_video_playing = g.artemis_fullscreen_video_timeupdate = false;
    g.artemis_fullscreen_video_copy_video = g.artemis_fullscreen_video_ended = false;
    try {
        v.autoplay = true;
        v.playsInline = true;
        v.loop = !!loop;
        movie.setVolume(volume);
        // Blob copies synchronously. Do not retain a view into growable memory.
        const bytes = HEAPU8.subarray(addr, addr + len);
        if (bytes.length !== len) throw new RangeError('movie extent');
        movie.url = URL.createObjectURL(new Blob([bytes], {type:'video/mp4'}));
        v.src = movie.url;
        movie.play();
        return 'ok';
    } catch (e) { movie.release(); return 'video source: ' + e.name; }
}))JS";

constexpr char present[] = R"JS(((id, windowTarget) => {
    const m = globalThis.__artemisBrowserVideo;
    if (!m || m.id !== id) return 'movie no longer active';
    const v = m.video;
    const ready = globalThis.artemis_fullscreen_video_copy_video === true;
    // An active fullscreen source switch keeps ownership while its new
    // element data is unavailable. A failed load or emptied source does
    // not finish the movie. Keep the error latched; unrelated play failures
    // (e.g. autoplay policy) and errors after readiness still propagate.
    if (m.error && windowTarget && m.replacingFullscreen && !ready &&
        (v.error || (!v.src && v.networkState === v.NETWORK_EMPTY))) return '0,0,0';
    if (m.error) return m.error;
    // HTMLMediaElement.ended can become true before the queued ended event.
    // Match the loader's event latch (811315). Releasing the source earlier
    // can cancel delivery of the final timeupdate and ended events.
    if (!ready) return '0,0,0';
    if (windowTarget) {
        const ended = globalThis.artemis_fullscreen_video_ended === true;
        if (v.readyState < 2 || !v.videoWidth || !v.videoHeight) return ended ? 'ended' : '0,0,0';
        return [v.videoWidth,v.videoHeight,Number(ended)].join(',');
    }
    if (globalThis.artemis_fullscreen_video_ended === true) return 'ended';
    const st = globalThis.__artemisMediaOverlays?.[id];
    if (!st?.ctx) return 'missing movie overlay';
    if (v.readyState >= 2 && v.videoWidth && v.videoHeight &&
        (v.currentTime !== m.lastTime || st.canvas.width !== v.videoWidth || st.canvas.height !== v.videoHeight)) {
        try {
            const c = st.canvas;
            if (c.width !== v.videoWidth) c.width = v.videoWidth;
            if (c.height !== v.videoHeight) c.height = v.videoHeight;
            if (m.fullscreen) {
                // Fit in logical frame units before the overlay projects into CSS.
                const f = Math.fround;
                const wide = f(c.width / c.height) >= f(st.frameW / st.frameH);
                const scale = wide ? f(st.frameW / c.width) : f(st.frameH / c.height);
                st.dw = f(c.width * scale);
                st.dh = f(c.height * scale);
                st.x = wide ? 0 : f(st.frameW - st.dw) * 0.5;
                st.y = wide ? f(st.frameH - st.dh) * 0.5 : 0;
            }
            st.ctx.drawImage(v, 0, 0, c.width, c.height);
            m.lastTime = v.currentTime;
            ++m.frames;
        } catch (e) { return 'video composite: ' + e.name; }
    }
    globalThis.__artemisMediaLayout(st);
    return [v.videoWidth,v.videoHeight,m.frames].join(',');
}))JS";

constexpr char uploadFrame[] = R"JS((id => {
    const m = globalThis.__artemisBrowserVideo;
    if (!m || m.id !== id) return 'movie no longer active';
    try {
        const gl = GLctx;
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, m.video);
        const error = gl.getError();
        if (error !== gl.NO_ERROR) return 'video texture error ' + error;
        ++m.frames;
        return 'ok';
    } catch (e) { return 'video texture: ' + e.name; }
}))JS";
} // namespace

bool BrowserVideo::open(const Bytes& data, int overlayId, bool loop, int volume,
                        bool fullscreen, bool replacingFullscreen, std::string& error) {
    if (data.empty()) { error = "empty movie"; return false; }
    const auto result = call(create, overlayId, reinterpret_cast<std::uintptr_t>(data.data()),
                             data.size(), loop, volume, fullscreen, id_, replacingFullscreen);
    if (result != "ok") {
        error = result.empty() ? "cannot create video element" : result;
        return false;
    }
    id_ = overlayId;
    return true;
}

void BrowserVideo::close() {
    if (texture_) glDeleteTextures(1, &texture_);
    texture_ = 0;
    if (id_) call("(id=>{const m=globalThis.__artemisBrowserVideo;if(m?.id===id)m.release()})", id_);
    id_ = 0;
}
void BrowserVideo::pause() {
    if (id_) call("(id=>{const m=globalThis.__artemisBrowserVideo;if(m?.id===id)m.pause()})", id_);
}
void BrowserVideo::play() {
    if (id_) call("(id=>{const m=globalThis.__artemisBrowserVideo;if(m?.id===id)m.play()})", id_);
}
void BrowserVideo::setVolume(int volume) {
    if (id_) call("((id,n)=>{const m=globalThis.__artemisBrowserVideo;if(m?.id===id)m.setVolume(n)})", id_, volume);
}
Reply BrowserVideo::unmuteAt(double volume) {
    // Pass a number without rounding it to the mixer scale or to_string's
    // six decimals. The synchronous import copies the completion string.
    const auto result = call(R"JS(((id,ptr) => {
        const g = globalThis;
        const m = g.__artemisBrowserVideo;
        if (!m || m.id !== id || m.video !== g.artemis_fullscreen_video) return 'detached';
        m.video.volume = new DataView(HEAPU8.buffer).getFloat64(ptr, true);
        return (m.video.muted = false);
    }))JS", id_, reinterpret_cast<std::uintptr_t>(&volume));
    if (result != "false") return Reply::error("missing browser video");
    return Reply::ok(result);
}
BrowserVideo::State BrowserVideo::update(int& width, int& height, int& presented, std::string& error) {
    const auto result = call(present, id_, false);
    if (result == "ended") return State::ended;
    if (std::sscanf(result.c_str(), "%d,%d,%d", &width, &height, &presented) == 3) return State::playing;
    error = result.empty() ? "missing movie status" : result;
    return State::failed;
}

BrowserVideo::State BrowserVideo::updateFullscreen(int& width, int& height, std::string& error) {
    const auto result = call(present, id_, true);
    if (result == "ended") return State::ended;
    int ended = 0;
    if (std::sscanf(result.c_str(), "%d,%d,%d", &width, &height, &ended) != 3) {
        error = result.empty() ? "missing movie status" : result;
        return State::failed;
    }
    if (!width || !height) return State::playing;
    const bool create = !texture_;
    if (create) glGenTextures(1, &texture_);
    if (!texture_) {
        error = "cannot allocate video texture";
        return State::failed;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    if (create) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    const auto upload = call(uploadFrame, id_);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (upload != "ok") {
        error = upload.empty() ? "missing video texture result" : upload;
        return State::failed;
    }
    return ended ? State::ended : State::playing;
}
} // namespace artemis::media
