// Independent C++17 media component for the Artemis engine.
//
// makeMedia(Host&) owns:
//   * one unnumbered BGM channel (`splay` / `sxfade` / `sstop` / `sfade` /
//     `span`, plus legacy `bplay` / `vbplay` / `s2play` aliases)
//   * sound-effect channels keyed by script id (`seplay` / `sestop` /
//     `sefade` / `sepan`, global `sfade` / `allsoundstop`)
//   * one voice channel (`voice` / `voplay`)
//   * script finish registration (`setonsoundfinish` / `delonsoundfinish`)
//   * an Ogg Theora video layer (`video`, `setonvideofinish` /
//     `delonvideofinish`) presented through the transparent WASM overlay.
//
// Audio is decoded to signed 16-bit PCM (stb_vorbis / RIFF WAVE) and played
// through Emscripten OpenAL (-lopenal): one AL source per channel, gain through
// AL_GAIN, pan through AL_POSITION with distance attenuation disabled, loops
// through AL_LOOPING. Fades, pan ramps, pauses and finish detection run in
// update(), which the host calls before the scene update. A clock-driven
// software fallback keeps the same state machine on non-WASM builds.
//
// Unrecognized command names return an unhandled Reply{}.

#include "media_internal.hpp"
#include <artemis/presentation.hpp>
#include "media_pipeline.hpp"
#include "browser_video.hpp"
#include "mja.hpp"
#include "../host/diagnostics.hpp"
#include "../host/platform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <AL/al.h>
#include <AL/alc.h>
#endif

namespace artemis {
namespace {

constexpr int kGainUnity = 1000;
constexpr int kPanMin = -1000;
constexpr int kPanMax = 1000;

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
    }
    return s;
}

bool parseDouble(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(value)) return false;
    out = value;
    return true;
}

bool parseIntStrict(const std::string& text, int& out) {
    double d = 0;
    if (!parseDouble(text, d) || std::floor(d) != d) return false;
    if (d < -2147483648.0 || d > 2147483647.0) return false;
    out = static_cast<int>(d);
    return true;
}

double nowMs(Host& host) {
    return host.frame().nowMs;
}

// Detects an MP4 (ISO Base Media) source by container extension or magic
// bytes so the browser <video> path is selected instead of Ogg Theora.
bool looksLikeMp4(const Bytes& data, const std::string& path) {
    const std::string lower = lowerAscii(path);
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".mp4") == 0)
        return true;
    return data.size() >= 8 && data[4] == 'f' && data[5] == 't' &&
           data[6] == 'y' && data[7] == 'p';
}

std::string jsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (u < 0x20) { out.push_back(' '); }
        else out.push_back(c);
    }
    return out;
}

#if defined(__EMSCRIPTEN__) && defined(ARTEMIS_ORIGINAL_LOADER)
// The archived original loader imports alcOpenDevice/alcCreateContext/
// alcMakeContextCurrent but has no alcDestroyContext/alcCloseDevice entries.
// Release the actual AL objects in its JS scope through numeric-only eval
// scripts, mirroring AL.contexts / AL.deviceRefCounts / AL.freeIds.
constexpr char kReleaseAlContextScript[] = R"JS((function(ctxId){
    const c = AL.contexts[ctxId];
    if (!c) return '';
    if (AL.currentCtx === c) AL.currentCtx = null;
    if (c.interval) clearInterval(c.interval);
    if (c.gain && c.gain.disconnect) { try { c.gain.disconnect(); } catch (e) {} }
    if (c.audioCtx && c.audioCtx.close) {
        try { const p = c.audioCtx.close(); if (p && p.catch) p.catch(function() {}); } catch (e) {}
    }
    delete AL.contexts[ctxId];
    if (AL.freeIds && AL.freeIds.indexOf(ctxId) < 0) AL.freeIds.push(ctxId);
    return '1';
}))JS";

constexpr char kReleaseAlDeviceScript[] = R"JS((function(deviceId){
    if (!(deviceId in AL.deviceRefCounts)) return '';
    AL.deviceRefCounts[deviceId] -= 1;
    if (AL.deviceRefCounts[deviceId] <= 0) {
        delete AL.deviceRefCounts[deviceId];
        if (AL.freeIds && AL.freeIds.indexOf(deviceId) < 0) AL.freeIds.push(deviceId);
    }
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

void releaseAlContextObject(ALCcontext* context) {
    if (!context) return;
    const auto id = static_cast<std::uint32_t>(
        reinterpret_cast<std::uintptr_t>(context));
    runFixedScript(kReleaseAlContextScript, id);
}

void releaseAlDeviceObject(ALCdevice* device) {
    if (!device) return;
    const auto id = static_cast<std::uint32_t>(
        reinterpret_cast<std::uintptr_t>(device));
    runFixedScript(kReleaseAlDeviceScript, id);
}
#endif

// A ramp starts on its first mixer tick, not at tag dispatch. Replacing
// it uses the last integer sample delivered to the channel.
struct SoundRamp {
    int value;
    int from = 0, to = 0;
    std::uint32_t duration = 0;
    double epoch = -1;

    void set(int target, std::uint32_t ms = 0) {
        from = value;
        to = target;
        duration = ms;
        epoch = -1;
        if (!ms) value = target;
    }

    bool advance(double clock) {
        if (!duration) return false;
        if (epoch < 0) epoch = clock;
        const double elapsed = clock - epoch;
        if (elapsed >= duration) {
            value = to;
            duration = 0;
        } else {
            value = static_cast<int>((to - from) / double(duration) * elapsed + from);
        }
        return true;
    }
};

// Script names outlive playback: even immediately after a stop the name
// can still be enumerated. Keep clip ownership and playback mode together
// behind the numeric mixer handle, independent of names and OpenAL ids.
class SoundPlayers {
public:
    using Handle = std::uint32_t;
    struct Player {
        std::unique_ptr<media::DecodedClip> clip;
        bool loop;
        int playing() const { return loop ? 2 : 1; }
    };

    Handle add(std::unique_ptr<media::DecodedClip> clip, bool loop) {
        while (!next_ || players_.count(next_)) ++next_;
        const Handle handle = next_++;
        players_.emplace(handle, Player{std::move(clip), loop});
        return handle;
    }

    const Player* find(Handle handle) const {
        const auto it = players_.find(handle);
        return it == players_.end() ? nullptr : &it->second;
    }

    int playing(Handle handle) const {
        const auto* player = find(handle);
        return player ? player->playing() : 0;
    }

    void release(Handle& handle) {
        if (handle) players_.erase(std::exchange(handle, 0));
    }

private:
    Handle next_ = 1;
    std::unordered_map<Handle, Player> players_;
};

struct AudioChannel {
    AudioChannel() = default;
    AudioChannel(const AudioChannel&) = delete;
    AudioChannel& operator=(const AudioChannel&) = delete;
    AudioChannel(AudioChannel&&) = default;
    AudioChannel& operator=(AudioChannel&&) = default;

    enum class State { idle, playing, paused };
    State state = State::idle;
    SoundPlayers::Handle handle = 0;
    double durationMs = 0.0;
    double startedAtMs = 0.0;
    double pausedAtMs = 0.0;
    double pausedAccumMs = 0.0;

    SoundRamp envelope{kGainUnity};
    SoundRamp gain{kGainUnity};
    SoundRamp pan{0};
    bool stopping = false;

    std::string generation = "0";

    // The registration belongs to this playback, not the reusable script id.
    std::optional<Event> onFinish;
    std::optional<Command> declaration;
    uint64_t plays = 0;

#ifdef __EMSCRIPTEN__
    ALuint source = 0;
    ALuint buffer = 0;
    bool alCreated = false;
#endif

    void resetVoiceState(SoundPlayers& players) {
        state = State::idle;
        onFinish.reset();
        declaration.reset();
        players.release(handle);
        durationMs = 0.0;
        pausedAccumMs = 0.0;
        envelope.set(kGainUnity);
        gain.set(kGainUnity);
        // An override belongs to one playback, not to the reusable script ID.
        channelMilli = kGainUnity;
        pan.set(0);
        movieVolume = 1.;
        stopping = false;
#ifdef __EMSCRIPTEN__
        releaseAl();
#endif
    }

#ifdef __EMSCRIPTEN__
    void releaseAl() {
        if (source) {
            alSourceStop(source);
            ALint queued = 0;
            alGetSourcei(source, AL_BUFFER, &queued);
            alSourcei(source, AL_BUFFER, 0);
            alDeleteSources(1, &source);
            source = 0;
        }
        if (buffer) {
            alDeleteBuffers(1, &buffer);
            buffer = 0;
        }
        alCreated = false;
    }
#endif

    // Video volume is a normalized host value, not a script tween.
    double movieVolume = 1.;
    int busMilli = kGainUnity;
    std::string gainKey;
    int channelMilli = kGainUnity;
    double effectiveGain() const {
        // Start with the bus and apply factors in signed key order:
        // playback envelope (-1), command gain (0), channel override (1).
        float milli = static_cast<float>(busMilli);
        milli = milli * envelope.value / 1000.f;
        milli = milli * gain.value / 1000.f;
        if (!gainKey.empty()) milli = milli * channelMilli / 1000.f;
        return std::floor(milli + .5f) / 1000. * movieVolume;
    }
};

struct VideoState {
    bool active = false;
    int id = 0;
    std::unique_ptr<media::VideoPlayer> player;
    std::unique_ptr<media::MjaSequence> sequence;
    media::VideoPlayer::Frame current;
    // browser marks active playback. A completed fullscreen element can
    // outlive playback and be reused by the next MP4.
    bool browser = false;
    bool fullscreenMovie = false;
    std::unique_ptr<media::BrowserVideo> browserVideo;
    int browserW = 0;
    int browserH = 0;

    int x = 0, y = 0, dw = 0, dh = 0;
    int alpha = 255;
    bool loop = false;
    bool paused = false;
    bool audioStarted = false;
    std::string voiceGeneration;
    uint64_t voicePlays = 0;
    int frameIndex = 0;
    uint64_t plays = 0;
    std::string file;
    double startedAtMs = 0.0;
    double passStartMs = 0.0;
    double nextFrameDueMs = 0.0;
    double frameMs = 1000.0 / 30.0;
    std::string generation = "0";

    void release(Host& host) {
        if (!fullscreenMovie && (active || player || browserVideo)) {
            media::overlay::release(id);
        }
        if (player) {
            player->close();
            player.reset();
        }
        if (browserVideo) {
            browserVideo->close();
            browserVideo.reset();
        }
        sequence.reset();
        current = media::VideoPlayer::Frame{};
        active = false;
        browser = false;
        paused = false;
        (void)host;
    }
};

class MediaComponent final : public Media {
public:
    explicit MediaComponent(Host& host) : host_(host) {}

    ~MediaComponent() override {
        releaseAll();
    }

    Reply command(const Command& cmd) override {
        const std::string name = cmd.name;
        diagnostics::Span span("media", name);
        Reply reply = dispatch(name, cmd);
        trace("media", name, reply.status == Status::error ? std::string_view(reply.value)
                                                          : std::string_view{}, static_cast<int>(reply.status));
        span.finish(reply.status);
        return reply;
    }

    void capture(slot::Presentation& out) const override {
        for (const auto& [id, channel] : se_) {
            // A stopped/fading-out effect or a one-shot is not a persistent loop.
            if (players_.playing(channel.handle) != 2 || channel.stopping || !channel.declaration) continue;
            auto& block = out.effects[id] = *channel.declaration;
            block.args["gain"] = std::to_string(channel.gain.value);
            block.args["pan"] = std::to_string(channel.pan.value);
            block.args["time"] = "0";
        }
    }

    std::unique_ptr<slot::Publication> prepare(const slot::Presentation& data) override {
        struct Effects {
            SoundPlayers& players;
            std::map<std::string, AudioChannel> channels;
            explicit Effects(SoundPlayers& pool) : players(pool) {}
            ~Effects() {
                for (auto& entry : channels) entry.second.resetVoiceState(players);
            }
        };
        auto pending = std::make_unique<Effects>(players_);
        for (const auto& [id, block] : data.effects) {
            if (!soundLoops(block) || playEffect(block, pending->channels, true).status != Status::ok) return {};
        }
        return slot::onPublish([this, pending = std::move(pending)] {
            const auto now = nowMs(host_);
            for (auto& [id, ch] : pending->channels) {
#ifdef __EMSCRIPTEN__
                alSourcePlay(ch.source);
                if (alGetError() != AL_NO_ERROR) {
                    trace("media", "restore-play-failed", id);
                    return false;
                }
#endif
                ch.startedAtMs = now;
            }
            // A later source can still fail. Don't consume generation IDs
            // for channels that never become visible to the script.
            for (auto& entry : pending->channels)
                entry.second.generation = std::to_string(generationCounter_++);
            se_.swap(pending->channels);
            trace("media", "restore-effects", {}, se_.size());
            return true;
        });
    }

    Fields soundInfo(const std::optional<std::string>& id) const override {
        Fields fields;
        const auto describe = [&](const std::string& prefix, const AudioChannel& ch) {
            // The command gain (key 0) excludes the bus, envelope and per-id
            // volume. Missing mixer handles return -1 for gain and 0 for pan.
            const int playing = players_.playing(ch.handle);
            fields[prefix + "playing"] = std::to_string(playing);
            fields[prefix + "gain"] = playing ? std::to_string(ch.gain.value) : "-1";
            fields[prefix + "pan"] = playing ? std::to_string(ch.pan.value) : "0";
        };
        if (id) {
            const auto it = se_.find(*id);
            if (it == se_.end()) fields["playing"] = "0";
            else describe("", it->second);
        } else {
            describe("", bgm_);
            fields["size"] = std::to_string(se_.size());
            std::size_t index = 0;
            for (const auto& [key, ch] : se_) {
                const auto prefix = std::to_string(index++) + ".";
                fields[prefix + "id"] = key;
                describe(prefix, ch);
            }
        }
        return fields;
    }

    Reply update() override {
        const double now = nowMs(host_);
        diagnostics::Span span("media", "update");
        refreshVolumes();
        updateAudio(bgm_, now);
        updateAudio(bgmFade_, now);
        // Stopping releases a mixer handle immediately; the script id lives
        // until the frame sweep. Events own their key before the node is freed.
        for (auto it = se_.begin(); it != se_.end(); ) {
            updateAudio(it->second, now);
            if (!players_.playing(it->second.handle)) it = se_.erase(it);
            else ++it;
        }
        updateAudio(voice_, now);
        // Preserve the terminal image through one presentation. The script
        // can start a replacement from the completion event before this tick.
        if (terminalOverlay_) releaseTerminalOverlay();
        if (video_.active && !video_.fullscreenMovie) updateVideo(now);
        span.finish(Status::ok);
        return Reply::ok();
    }

    Reply presentFullscreen(SceneComponent& scene) override {
        if (!video_.active || !video_.fullscreenMovie) return {};
        auto& movie = *video_.browserVideo;
        using State = media::BrowserVideo::State;
        State state = State::playing;
        if (!video_.paused) {
            std::string error;
            state = movie.updateFullscreen(video_.browserW, video_.browserH, error);
            if (state == State::failed) {
                trace("media", "video-error", error);
                releaseVideo("error", true);
                return Reply::error(error);
            }
        }
        // While the element is loading, neither the scene nor a placeholder
        // owns a draw. The ended event still presents the last decoded frame.
        auto result = Reply::ok();
        if (movie.texture() && video_.browserW && video_.browserH) {
            result = scene.drawMovie({movie.texture(), video_.browserW, video_.browserH, video_.alpha});
            if (result.status == Status::error) {
                releaseVideo("error", true);
                return result;
            }
            if (!video_.paused) ++video_.frameIndex;
        }
        if (state == State::ended) releaseVideo("eof", true);
        return result;
    }

private:
    Host& host_;
    SoundPlayers players_;
    AudioChannel bgm_;
    AudioChannel bgmFade_;
    // The script iterates this table in byte order; "01" and "1" are distinct.
    std::map<std::string, AudioChannel> se_;
    AudioChannel voice_;
    VideoState video_;
    int terminalOverlay_ = 0;
    void releaseTerminalOverlay() {
        if (terminalOverlay_) media::overlay::release(terminalOverlay_);
        terminalOverlay_ = 0;
    }
    double movieGain_ = 1000.;

    // Video finish callback registration (`setonvideofinish`).
    bool videoFinishRegistered_ = false;
    std::string videoFinishCallback_;
    Fields videoFinishArgs_;

#ifdef __EMSCRIPTEN__
    ALCdevice* device_ = nullptr;
    ALCcontext* context_ = nullptr;
    ALuint silentBuffer_ = 0;
    ALuint silentSource_ = 0;
    bool alTried_ = false;
#endif
    uint64_t generationCounter_ = 1;

    // ---------- OpenAL plumbing ----------
#ifdef __EMSCRIPTEN__
    bool ensureAl() {
        if (context_) return true;
        if (alTried_) return false;
        alTried_ = true;
        device_ = alcOpenDevice(nullptr);
        if (!device_) {
            trace("media", "al-open-device-failed");
            return false;
        }
        context_ = alcCreateContext(device_, nullptr);
        if (!context_ || !alcMakeContextCurrent(context_)) {
            trace("media", "al-context-failed");
            if (context_) {
#ifdef ARTEMIS_ORIGINAL_LOADER
                releaseAlContextObject(context_);
#else
                alcDestroyContext(context_);
#endif
                context_ = nullptr;
            }
            if (device_) {
#ifdef ARTEMIS_ORIGINAL_LOADER
                releaseAlDeviceObject(device_);
#else
                alcCloseDevice(device_);
#endif
                device_ = nullptr;
            }
            return false;
        }
        // The original loader has no alListener* imports; the default listener
        // (position/orientation zeroed, identity orientation) is sufficient.
        // Original 1569: keep a one-second zeroed stereo looping source alive
        // so the audio context always has an active source.
        std::vector<std::int16_t> silence(48000 * 2, 0);
        alGenBuffers(1, &silentBuffer_);
        if (silentBuffer_) {
            alBufferData(silentBuffer_, AL_FORMAT_STEREO16, silence.data(),
                         static_cast<ALsizei>(silence.size() * sizeof(std::int16_t)),
                         48000);
        }
        alGenSources(1, &silentSource_);
        if (silentSource_ && silentBuffer_) {
            alSourcei(silentSource_, AL_BUFFER, static_cast<ALint>(silentBuffer_));
            alSourcei(silentSource_, AL_LOOPING, AL_TRUE);
            alSourcePlay(silentSource_);
        }
        return true;
    }
#endif

    media::parity::AudioSettingsState volumes_;

    void refreshVolumes() {
        const int previousSe = volumes_.seVolume;
        media::parity::updateAudioVolumes(volumes_,
            [this](const std::string& key) { return host_.setting(key); },
            [this](int bgm, int se) {
                const auto setBus = [](AudioChannel& ch, int milli) {
                    const int next = std::clamp(milli, 0, kGainUnity);
                    if (ch.busMilli == next) return;
                    ch.busMilli = next;
                    applyGain(ch);
                };
                setBus(bgm_, bgm);
                setBus(bgmFade_, bgm);
                for (auto& [id, ch] : se_)
                    ch.busMilli = std::clamp(se, 0, kGainUnity);
                trace("media", "bgm-volume", {}, bgm);
                trace("media", "se-volume", {}, se);
            });
        for (auto& [id, ch] : se_) {
            if (!players_.playing(ch.handle)) continue;
            const auto value = host_.setting(ch.gainKey);
            // A missing setting skips the channel write, but a changed bus
            // must still be applied using this playback's previous override.
            int milli = ch.channelMilli;
            if (value && !parseIntStrict(*value, milli)) milli = kGainUnity;
            milli = std::clamp(milli, 0, kGainUnity);
            if (ch.channelMilli == milli && previousSe == volumes_.seVolume) continue;
            ch.channelMilli = milli;
            applyGain(ch);
            trace("media", "se-channel-gain", ch.gainKey,
                  static_cast<int64_t>(std::round(ch.effectiveGain() * 1000.)));
        }
    }

    static void applyGain(AudioChannel& ch) {
#ifdef __EMSCRIPTEN__
        if (ch.alCreated && ch.source) {
            alSourcef(ch.source, AL_GAIN, static_cast<ALfloat>(std::max(0.0, ch.effectiveGain())));
        }
#else
        (void)ch;
#endif
    }

    static void applyPan(AudioChannel& ch) {
#ifdef __EMSCRIPTEN__
        if (ch.alCreated && ch.source) {
            const ALfloat x = static_cast<ALfloat>(ch.pan.value / 1000.f);
            alSource3f(ch.source, AL_POSITION, x, 0.0f, 0.0f);
        }
#else
        (void)ch;
#endif
    }

    bool startClip(AudioChannel& ch, std::unique_ptr<media::DecodedClip> clip,
                   bool loop, int gainMilli, std::uint32_t fadeMs, int panMilli,
                   double now, std::string& error, double movieVolume = 1., bool staged = false) {
        if (!clip || clip->samples.empty() || clip->channels < 1 || clip->channels > 2 ||
            clip->sampleRate == 0) {
            error = "media: invalid decoded clip";
            return false;
        }
        ch.resetVoiceState(players_);
        const auto& decoded = *clip;
        ch.handle = players_.add(std::move(clip), loop);
        ch.durationMs = static_cast<double>(decoded.frames()) * 1000.0 /
                        static_cast<double>(decoded.sampleRate);
        ch.movieVolume = movieVolume;
        ch.gain.set(gainMilli);
        ch.pan.set(panMilli);
        if (fadeMs) {
            ch.envelope.set(0);
            ch.envelope.set(kGainUnity, fadeMs);
        }
        ch.plays += 1;
        if (!staged) ch.generation = std::to_string(generationCounter_++);

#ifdef __EMSCRIPTEN__
        if (!ensureAl()) {
            error = "media: OpenAL context unavailable";
            ch.resetVoiceState(players_);
            return false;
        }
        ALuint source = 0, buffer = 0;
        alGenBuffers(1, &buffer);
        if (!buffer) {
            error = "media: alGenBuffers failed";
            ch.resetVoiceState(players_);
            return false;
        }
        const ALenum format = decoded.channels == 1 ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
        alBufferData(buffer, format, decoded.samples.data(),
                     static_cast<ALsizei>(decoded.samples.size() * sizeof(std::int16_t)),
                     static_cast<ALsizei>(decoded.sampleRate));
        if (alGetError() != AL_NO_ERROR) {
            alDeleteBuffers(1, &buffer);
            error = "media: alBufferData failed";
            ch.resetVoiceState(players_);
            return false;
        }
        alGenSources(1, &source);
        if (!source) {
            alDeleteBuffers(1, &buffer);
            error = "media: alGenSources failed";
            ch.resetVoiceState(players_);
            return false;
        }
        alSourcei(source, AL_BUFFER, static_cast<ALint>(buffer));
        alSourcei(source, AL_LOOPING, loop ? AL_TRUE : AL_FALSE);
        alSourcef(source, AL_ROLLOFF_FACTOR, 0.0f);
        alSourcef(source, AL_REFERENCE_DISTANCE, 1.0f);
        // A var tag and a play command can be issued in the same script frame.
        if (!staged) refreshVolumes();
        alSourcef(source, AL_GAIN, static_cast<ALfloat>(ch.effectiveGain()));
        alSource3f(source, AL_POSITION, static_cast<ALfloat>(ch.pan.value / 1000.f), 0.0f, 0.0f);
        if (!staged) alSourcePlay(source);
        if (alGetError() != AL_NO_ERROR) {
            alDeleteSources(1, &source);
            alDeleteBuffers(1, &buffer);
            error = "media: alSourcePlay failed";
            ch.resetVoiceState(players_);
            return false;
        }
        ch.source = source;
        ch.buffer = buffer;
        ch.alCreated = true;
#endif
        ch.state = AudioChannel::State::playing;
        ch.startedAtMs = now;
        ch.pausedAccumMs = 0.0;
        return true;
    }

    void stopChannel(AudioChannel& ch, std::uint32_t fadeMs = 0) {
        ch.onFinish.reset();
        if (ch.state == AudioChannel::State::idle) return;
        if (!fadeMs) {
            ch.resetVoiceState(players_);
            return;
        }
        ch.envelope.set(0, fadeMs);
        ch.stopping = true;
    }

    void fadeChannel(AudioChannel& ch, int gain, std::uint32_t ms) {
        if (ch.state == AudioChannel::State::idle) return;
        ch.gain.set(gain, ms);
        if (!ms) applyGain(ch);
    }

    void panChannel(AudioChannel& ch, int pan, std::uint32_t ms) {
        if (ch.state == AudioChannel::State::idle) return;
        ch.pan.set(pan, ms);
        if (!ms) applyPan(ch);
    }

    void updateAudio(AudioChannel& ch, double now) {
        if (ch.state != AudioChannel::State::playing) return;
        const double clock = std::floor(now - ch.pausedAccumMs);
        const bool envelopeChanged = ch.envelope.advance(clock);
        const bool gainChanged = ch.gain.advance(clock);
        if (envelopeChanged || gainChanged) applyGain(ch);
        if (ch.stopping && !ch.envelope.duration) {
            ch.resetVoiceState(players_);
            return;
        }
        if (ch.pan.advance(clock)) applyPan(ch);
        bool finished = false;
#ifdef __EMSCRIPTEN__
        if (ch.alCreated && ch.source) {
            ALint state = AL_STOPPED;
            alGetSourcei(ch.source, AL_SOURCE_STATE, &state);
            if (state == AL_STOPPED) finished = true;
        } else
#endif
        {
            const double elapsed = now - ch.startedAtMs - ch.pausedAccumMs;
            if (players_.playing(ch.handle) == 1 && elapsed >= ch.durationMs) finished = true;
        }
        if (finished) {
            // Detach the copied command before releasing the source. Do not
            // manufacture handler, channel or reason fields for the filter.
            auto action = std::move(ch.onFinish);
            ch.resetVoiceState(players_);
            if (action) host_.post(std::move(*action));
            if (&ch == &voice_) host_.post(Event{"voicefinish", {{"reason", "eof"}}});
        }
    }

    // ---------- Argument helpers ----------
    static bool argGainMilli(const Command& c, int& out) {
        const auto value = decimalWord(c.get("gain", "1000"));
        if (value > kGainUnity) return false;
        out = static_cast<int>(value);
        return true;
    }

    static bool argPanMilli(const Command& c, int& out) {
        const auto it = c.args.find("pan");
        if (it == c.args.end()) return false;
        out = static_cast<std::int32_t>(decimalWord(it->second));
        return out >= kPanMin && out <= kPanMax;
    }

    AudioChannel* effect(const std::string& id) {
        const auto it = se_.find(id);
        return it == se_.end() ? nullptr : &it->second;
    }

    // Effects and speech use the literal tag value, not a numeric or trimmed flag.
    static bool soundLoops(const Command& c) {
        const auto it = c.args.find("loop");
        return it != c.args.end() && it->second != "0";
    }

    static bool musicLoop(const Command& c, bool& out) {
        const auto it = c.args.find("loop");
        if (it == c.args.end()) { out = true; return true; }
        if (it->second == "0") { out = false; return true; }
        if (it->second == "1") { out = true; return true; }
        int n = 0;
        if (!parseIntStrict(it->second, n) || (n != 0 && n != 1)) return false;
        out = n != 0;
        return true;
    }

    bool checkBufferArg(const Command& c) const {
        const auto it = c.args.find("buffer");
        if (it == c.args.end()) return true;
        if (it->second == "-1") return true;
        double n = 0;
        return parseDouble(it->second, n) && n == -1.0;
    }

    bool loadClip(const std::string& file, std::unique_ptr<media::DecodedClip>& clip,
                  std::string& error) {
        if (file.empty()) {
            error = "media: file is required";
            return false;
        }
        auto decoded = std::make_unique<media::DecodedClip>();
        if (!media::loadAudio(host_.files(), file, *decoded, error)) {
            if (error.empty()) error = "media: decode failed";
            return false;
        }
        clip = std::move(decoded);
        return true;
    }

    Reply modalDialog(const Command& cmd) {
#ifdef __EMSCRIPTEN__
        // A modal browser call blocks the frame, not Web Audio. Pause only
        // live AL sources; do not change video state, fade clocks or ownership.
        struct PausedSources {
            std::vector<ALuint> ids;
            void pause(ALuint source) {
                if (!source) return;
                ALint state = 0;
                alGetSourcei(source, AL_SOURCE_STATE, &state);
                if (state != AL_PLAYING) return;
                ids.push_back(source);
                alSourcePause(source);
            }
            ~PausedSources() {
                for (const auto id : ids) alSourcePlay(id);
            }
        } paused;
        paused.pause(bgm_.source);
        paused.pause(bgmFade_.source);
        for (const auto& [id, ch] : se_) paused.pause(ch.source);
        paused.pause(voice_.source);
        paused.pause(silentSource_);
        trace("media", "dialog-pause", {}, paused.ids.size());
#endif
        return showDialog(cmd);
    }

    // ---------- Command dispatch ----------
    Reply dispatch(const std::string& key, const Command& c) {
        const std::string name = lowerAscii(key);

        if (name == "dialog") return modalDialog(c);

        // --- BGM ---
        if (name == "splay" || name == "sxfade" || name == "bplay" ||
            name == "vbplay" || name == "s2play" || name == "sfadein") {
            return cmdBgmPlay(c, name == "sxfade");
        }
        if (name == "sstop" || name == "sfadeout") return cmdBgmStop(c);
        if (name == "sfade") return cmdBgmFade(c);
        if (name == "span") return cmdBgmPan(c);

        // --- SE ---
        if (name == "seplay" || name == "sefadein") return cmdSePlay(c);
        if (name == "sestop" || name == "sefadeout") return cmdSeStop(c);
        if (name == "sefade") return cmdSeFade(c);
        if (name == "sepan") return cmdSePan(c);
        if (name == "allsoundstop") return cmdAllSoundStop();

        // --- Finish callbacks ---
        if (name == "setonsoundfinish" || name == "delonsoundfinish") return soundListener(c);
        if (name == "setonvideofinish") return cmdSetVideoFinish(c);
        if (name == "delonvideofinish") return cmdDelVideoFinish();

        // --- Voice ---
        if (name == "voice" || name == "voplay") return cmdVoicePlay(c);

        // --- Video ---
        if (name == "media.browser_volume" || name == "media.browser_stop") {
            // The script guards these assignments with a test for a live
            // HTML element. Other decoders and the next movie are not targets.
            if (!video_.browserVideo) return Reply::ok();
            if (name == "media.browser_stop") return cmdVideoStop(c, "stopped");
            const double volume = c.number("volume", -1);
            if (volume < 0 || volume > 1) return Reply::error("invalid video volume");
            return video_.browserVideo->unmuteAt(volume);
        }
        if (name == "media.video_volume") {
            const double volume = c.number("volume", -1);
            if (volume < 0 || volume > 1) return Reply::error("invalid video volume");
            movieGain_ = volume * 1000;
            if (video_.browser && video_.browserVideo)
                video_.browserVideo->setVolume(static_cast<int>(movieGain_));
            if (video_.active && video_.audioStarted && video_.voiceGeneration == voice_.generation &&
                video_.voicePlays == voice_.plays) {
                voice_.movieVolume = volume;
                applyGain(voice_);
            }
            return Reply::ok();
        }
        if (name == "video") return cmdVideoPlay(c);
        if (name == "media.video_stop" || name == "videostop" || name == "vstop")
            return cmdVideoStop(c, "stopped");
        if (name == "media.video_pause" || name == "videopause") return cmdVideoPause(true);
        if (name == "media.video_resume" || name == "videoresume") return cmdVideoPause(false);
        if (name == "media.video_skip" || name == "videoskip") return cmdVideoSkip();

        // --- General media controls ---
        if (name == "media.pause") return cmdPauseAll(true);
        if (name == "media.resume") return cmdPauseAll(false);
        if (name == "media.stop_all") return cmdStopAll();
        if (name == "media.release" || name == "media.reset") {
            releaseAll();
            return Reply::ok();
        }
        if (name == "media.fullscreen-busy")
            return Reply::ok(video_.active && video_.fullscreenMovie ? "1" : "0");
        if (name == "media.busy") {
            const auto selected = [&](const char* field) {
                return c.flag(field) || c.get("type") == field || c.get("reason") == field;
            };
            const auto active = [this](const AudioChannel& ch) { return players_.playing(ch.handle) != 0; };
            bool busy = video_.active;
            if (selected("voice")) busy = active(voice_);
            else if (selected("bgm")) busy = active(bgm_) || active(bgmFade_);
            else if (selected("sound") || selected("se") || c.args.count("se") || c.args.count("sound")) {
                const auto id = c.get("id", c.get("se", c.get("sound")));
                if (id.empty()) {
                    busy = std::any_of(se_.begin(), se_.end(), [&](const auto& item) {
                        return active(item.second);
                    });
                } else {
                    const auto* ch = effect(id);
                    busy = ch && active(*ch);
                }
            }
            return Reply::ok(busy ? "1" : "0");
        }
        if (name == "media.state") return cmdState();
        if (name == "media.playback_ms") return cmdPlaybackMs(c);

        return Reply{};
    }

    Reply cmdBgmPlay(const Command& c, bool crossfade) {
        const auto fileIt = c.args.find("file");
        if (fileIt == c.args.end() || fileIt->second.empty()) {
            return Reply::error("e:tag splay: file must be a package path string");
        }
        int gain = kGainUnity, pan = 0;
        const auto fade = decimalWord(c.get("time"));
        if (!argGainMilli(c, gain)) {
            return Reply::error("e:tag splay: gain is out of range");
        }
        if (c.args.count("pan") && !argPanMilli(c, pan))
            return Reply::error("e:tag splay: pan must be a number in -1000..=1000");
        bool loop = true;
        if (!musicLoop(c, loop)) {
            return Reply::error("e:tag splay: loop must be 0 or 1");
        }
        if (!checkBufferArg(c)) {
            return Reply::error("e:tag splay: buffer is unsupported; only -1 is available");
        }
        std::unique_ptr<media::DecodedClip> clip;
        std::string error;
        if (!loadClip(fileIt->second, clip, error)) {
            return Reply::error("e:tag splay: " + error);
        }
        const double now = nowMs(host_);
        // Both play paths retire any prior tail. Only a timed crossfade
        // keeps the current source and its independent gain/pan ramps.
        stopChannel(bgmFade_);
        if (crossfade && fade && bgm_.state == AudioChannel::State::playing) {
            std::swap(bgmFade_, bgm_);
            stopChannel(bgmFade_, fade);
        }
        std::string err;
        if (!startClip(bgm_, std::move(clip), loop, gain, fade, pan, now, err)) {
            return Reply::error("e:tag splay: " + err);
        }
        trace("media", "bgm-play", fileIt->second, static_cast<int64_t>(bgm_.durationMs));
        return Reply::ok();
    }

    Reply cmdBgmStop(const Command& c) {
        const auto fade = decimalWord(c.get("time"));
        stopChannel(bgm_, fade);
        trace("media", "bgm-stop", "", static_cast<int64_t>(fade));
        return Reply::ok();
    }

    Reply cmdBgmFade(const Command& c) {
        int gain = kGainUnity;
        if (!argGainMilli(c, gain)) {
            return Reply::error("e:tag sfade: gain is out of range");
        }
        fadeChannel(bgm_, gain, decimalWord(c.get("time")));
        return Reply::ok();
    }

    Reply cmdBgmPan(const Command& c) {
        int pan = 0;
        if (!argPanMilli(c, pan)) {
            return Reply::error("e:tag span: pan must be a number in -1000..=1000");
        }
        panChannel(bgm_, pan, decimalWord(c.get("time")));
        return Reply::ok();
    }

    // Debug seeking bypasses playback even for sounds without a skippable flag.
    bool skipSound(const Command& c, const std::string& channel, bool voice = false) const {
        const auto mode = host_.skipMode();
        if (mode == SkipMode::none) return false;
        if (mode == SkipMode::playback) {
            const auto it = c.args.find("skippable");
            if (it == c.args.end() || decimalWord(it->second) == 0) return false;
        }
        trace("media", voice ? "voice-skipped" : "se-skipped", channel, 1);
        return true;
    }

    Reply cmdSePlay(const Command& c) { return playEffect(c, se_, false); }

    Reply playEffect(const Command& c, std::map<std::string, AudioChannel>& channels, bool staged) {
        const auto id = c.get("id");
        if (id.empty()) return Reply::error("e:tag seplay: missing id");
        if (!staged && skipSound(c, id)) return Reply::ok();
        const auto fileIt = c.args.find("file");
        if (fileIt == c.args.end() || fileIt->second.empty()) {
            return Reply::error("e:tag seplay: file must be a package path string");
        }
        int gain = kGainUnity, pan = 0;
        const auto fade = decimalWord(c.get("time"));
        if (!argGainMilli(c, gain)) {
            return Reply::error("e:tag seplay: gain is out of range");
        }
        const bool loop = soundLoops(c);
        if (!checkBufferArg(c)) {
            return Reply::error("e:tag seplay: buffer is unsupported; only -1 is available");
        }
        if (c.args.count("pan") && !argPanMilli(c, pan))
            return Reply::error("e:tag seplay: pan must be a number in -1000..=1000");
        std::unique_ptr<media::DecodedClip> clip;
        std::string error;
        if (!loadClip(fileIt->second, clip, error)) {
            return Reply::error("e:tag seplay: " + error);
        }
        AudioChannel& ch = channels[id];
        ch.gainKey = "s.segain." + id;
        ch.busMilli = std::clamp(volumes_.seVolume, 0, kGainUnity);
        std::string err;
        if (!startClip(ch, std::move(clip), loop, gain, fade, pan, nowMs(host_), err, 1., staged)) {
            channels.erase(id);
            return Reply::error("e:tag seplay: " + err);
        }
        if (loop) ch.declaration = c;
        if (staged) return Reply::ok();
#ifdef ARTEMIS_DIAGNOSTICS
        if constexpr (diagnostics::enabled) trace("media", "se-play", id, static_cast<int64_t>(ch.durationMs));
#endif
        return Reply::ok();
    }

    Reply cmdSeStop(const Command& c) {
        const auto id = c.get("id");
        if (id.empty()) return Reply::error("e:tag sestop: missing id");
        const auto fade = decimalWord(c.get("time"));
        if (auto* ch = effect(id)) stopChannel(*ch, fade);
#ifdef ARTEMIS_DIAGNOSTICS
        if constexpr (diagnostics::enabled) trace("media", "se-stop", id, static_cast<int64_t>(fade));
#endif
        return Reply::ok();
    }

    Reply cmdSeFade(const Command& c) {
        const auto id = c.get("id");
        if (id.empty()) return Reply::error("e:tag sefade: missing id");
        int gain = kGainUnity;
        if (!argGainMilli(c, gain)) return Reply::error("e:tag sefade: gain is out of range");
        if (auto* ch = effect(id)) fadeChannel(*ch, gain, decimalWord(c.get("time")));
        return Reply::ok();
    }

    Reply cmdSePan(const Command& c) {
        const auto id = c.get("id");
        if (id.empty()) return Reply::error("e:tag sepan: missing id");
        int pan = 0;
        if (!argPanMilli(c, pan)) return Reply::error("e:tag sepan: pan must be a number in -1000..=1000");
        if (auto* ch = effect(id)) panChannel(*ch, pan, decimalWord(c.get("time")));
        return Reply::ok();
    }

    Reply cmdAllSoundStop() {
        for (auto& [id, ch] : se_) stopChannel(ch);
        trace("media", "all-sound-stop", "", se_.size());
        return Reply::ok();
    }

    Reply soundListener(const Command& c) {
        // Omission selects the current music player. An explicit id (even
        // empty) is a lookup only: never create a pending registration.
        auto* target = c.args.count("id") ? effect(c.get("id")) : &bgm_;
        if (!target || !players_.playing(target->handle)) return Reply::ok();
        if (c.name == "delonsoundfinish") target->onFinish.reset();
        else target->onFinish = Event{c.name, c.args};
        return Reply::ok();
    }

    Reply cmdSetVideoFinish(const Command& c) {
        std::string function = c.get("function");
        if (function.empty()) function = c.get("callback");
        if ((function.empty() && c.get("label").empty()) || function.size() > 128) {
            return Reply::error("e:tag setonvideofinish: requires a callback or label");
        }
        videoFinishRegistered_ = true;
        videoFinishCallback_ = function;
        videoFinishArgs_ = c.args;
        return Reply::ok();
    }

    Reply cmdDelVideoFinish() {
        videoFinishRegistered_ = false;
        videoFinishCallback_.clear();
        videoFinishArgs_.clear();
        return Reply::ok();
    }

    Reply cmdVoicePlay(const Command& c) {
        if (skipSound(c, "voice", true)) return Reply::ok();
        const auto fileIt = c.args.find("file");
        if (fileIt == c.args.end() || fileIt->second.empty()) {
            return Reply::error("e:tag voice: file must be a package path string");
        }
        int gain = kGainUnity, pan = 0;
        const auto fade = decimalWord(c.get("time"));
        if (!argGainMilli(c, gain)) return Reply::error("e:tag voice: gain is out of range");
        const bool loop = soundLoops(c);
        if (c.args.find("pan") != c.args.end() && !argPanMilli(c, pan)) {
            return Reply::error("e:tag voice: pan must be a number in -1000..=1000");
        }
        std::unique_ptr<media::DecodedClip> clip;
        std::string error;
        if (!loadClip(fileIt->second, clip, error)) {
            return Reply::error("e:tag voice: " + error);
        }
        std::string err;
        if (!startClip(voice_, std::move(clip), loop, gain, fade, pan, nowMs(host_), err)) {
            return Reply::error("e:tag voice: " + err);
        }
        trace("media", "voice-play", fileIt->second, static_cast<int64_t>(voice_.durationMs));
        return Reply::ok();
    }

    // ---------- Video ----------
    Reply cmdVideoPlay(const Command& c) {
        const auto fileIt = c.args.find("file");
        if (fileIt == c.args.end() || fileIt->second.empty()) {
            return Reply::error("e:tag video: file must be a package path string");
        }
        Bytes data;
        std::string readError;
        if (!host_.files().read(fileIt->second, data, readError)) {
            releaseVideo("replaced", false);
            return Reply::error("e:tag video: " + (readError.empty() ? "cannot read file" : readError));
        }
        // All three formats share geometry, overlay ownership and completion events.
        const bool indexed = data.size() >= 3 && data[0] == 'M' && data[1] == 'J' && data[2] == 'A';
        const bool browser = !indexed && looksLikeMp4(data, fileIt->second);
        // Keep the HTML element only for an in-place browser source change.
        // The old overlay, frame counters and any audio still belong to the
        // previous generation. Replacement is not a finish notification.
        // A retained element after EOF is not an active window replacement.
        const bool replacingFullscreen = video_.active && video_.fullscreenMovie;
        auto element = browser ? std::move(video_.browserVideo) : nullptr;
        releaseVideo("replaced", false);
        media::VideoPlayer::Frame first;
        std::unique_ptr<media::VideoPlayer> player;
        std::unique_ptr<media::MjaSequence> sequence;
        std::string decodeError;
        if (indexed) {
            sequence = std::make_unique<media::MjaSequence>();
            if (!sequence->open(std::move(data), first, decodeError))
                return Reply::error("e:tag video: " + decodeError);
        } else if (!browser) {
            player = std::make_unique<media::VideoPlayer>();
            if (!player->open(data, decodeError))
                return Reply::error("e:tag video: " + (decodeError.empty() ? "decode open failed" : decodeError));
        }
        const Frame& frame = host_.frame();
        const int width = browser ? frame.width : indexed ? first.width : player->width();
        const int height = browser ? frame.height : indexed ? first.height : player->height();
        int x = 0, y = 0, dw = width, dh = height;
        {
            int v = 0;
            if (c.args.find("x") != c.args.end()) {
                if (!parseIntStrict(c.get("x"), v)) return Reply::error("e:tag video: invalid x");
                x = v;
            }
            if (c.args.find("y") != c.args.end()) {
                if (!parseIntStrict(c.get("y"), v)) return Reply::error("e:tag video: invalid y");
                y = v;
            }
            if (c.args.find("w") != c.args.end()) {
                if (!parseIntStrict(c.get("w"), v) || v <= 0) return Reply::error("e:tag video: invalid w");
                dw = v;
            }
            if (c.args.find("h") != c.args.end()) {
                if (!parseIntStrict(c.get("h"), v) || v <= 0) return Reply::error("e:tag video: invalid h");
                dh = v;
            }
        }
        int alpha = 255;
        {
            const auto it = c.args.find("alpha");
            if (it != c.args.end()) {
                double a = 0;
                if (!parseDouble(it->second, a) || a < 0.0 || a > 255.0 || std::floor(a) != a) {
                    return Reply::error("e:tag video: alpha must be 0..255");
                }
                alpha = static_cast<int>(a);
            }
        }
        bool loop = false;
        {
            const auto it = c.args.find("loop");
            if (it != c.args.end()) {
                int n = 0;
                if (!parseIntStrict(it->second, n) || (n != 0 && n != 1)) {
                    return Reply::error("e:tag video: loop must be 0 or 1");
                }
                loop = n != 0;
            }
        }
        // Default position: centre in frame coordinates if no geometry was given.
        if (!browser && c.args.find("x") == c.args.end() && c.args.find("w") == c.args.end()) {
            dw = std::max(1, std::min(width, frame.width));
            dh = std::max(1, std::min(height, frame.height));
            x = (frame.width - dw) / 2;
            y = (frame.height - dh) / 2;
        }

        std::string frameError;
        const int id = static_cast<int>((generationCounter_ % 1000000000u) + 1);
        const bool fullscreen = !c.args.count("x") && !c.args.count("y") &&
                                !c.args.count("w") && !c.args.count("h");
        if (browser) {
            if (!element) element = std::make_unique<media::BrowserVideo>();
            if (!element->open(data, id, loop, static_cast<int>(movieGain_), fullscreen,
                               replacingFullscreen, frameError))
                return Reply::error("e:tag video: " + frameError);
        } else if (player && !player->nextFrame(first, frameError)) {
            return Reply::error("e:tag video: " + (frameError.empty() ? "no video frames" : frameError));
        }

        video_ = VideoState{};
        video_.active = true;
        video_.browser = browser;
        video_.browserVideo = std::move(element);
        video_.player = std::move(player);
        video_.sequence = std::move(sequence);
        video_.x = x; video_.y = y; video_.dw = dw; video_.dh = dh;
        video_.alpha = alpha;
        video_.loop = loop;
        video_.file = fileIt->second;
        if (video_.player) video_.frameMs = video_.player->frameDurationMs();
        video_.startedAtMs = nowMs(host_);
        video_.passStartMs = video_.startedAtMs;
        video_.nextFrameDueMs = video_.startedAtMs + video_.frameMs;
        video_.plays += 1;
        video_.generation = std::to_string(generationCounter_++);
        video_.id = id;
        // Named layers and positioned clips do not own the window or script clock.
        video_.fullscreenMovie = browser && fullscreen && !c.args.count("id");
        if (!video_.fullscreenMovie)
            media::overlay::create(video_.id, x, y, dw, dh, alpha, frame.width, frame.height, frame.sideCut);
        if (browser) {
            trace("media", "video-play", fileIt->second, dw);
            if (video_.fullscreenMovie) return {Status::wait, "media.fullscreen-busy"};
            return Reply::ok();
        }
        video_.current = std::move(first);
        submitCurrentVideo();
        video_.frameIndex = 0;
        if (video_.sequence) {
            trace("media", "video-play", fileIt->second, width);
            return Reply::ok();
        }

        // Start the optional in-container Vorbis audio at the same clock origin.
        media::DecodedClip clip;
        std::string audioErr;
        if (video_.player->hasAudio() && video_.player->takeAudio(clip, audioErr)) {
            auto decoded = std::make_unique<media::DecodedClip>(std::move(clip));
            std::string err;
            if (startClip(voice_, std::move(decoded), loop, kGainUnity, 0, 0,
                          video_.startedAtMs, err, movieGain_ / 1000.)) {
                video_.audioStarted = true;
                video_.voiceGeneration = voice_.generation;
                video_.voicePlays = voice_.plays;
            }
        }
        trace("media", "video-play", fileIt->second,
              static_cast<int64_t>(video_.player->width()));
        return Reply::ok();
    }

    void submitCurrentVideo() {
        if (!video_.active || video_.current.rgba.empty()) return;
        media::overlay::submit(video_.id, video_.current.rgba.data(),
                               video_.current.width, video_.current.height);
        media::overlay::setAlpha(video_.id, video_.alpha);
    }

    void updateBrowserVideo() {
        if (video_.paused || !video_.browserVideo) return;
        std::string error;
        const auto state = video_.browserVideo->update(video_.browserW, video_.browserH,
                                                       video_.frameIndex, error);
        if (state == media::BrowserVideo::State::failed) {
            trace("media", "video-error", error);
            releaseVideo("error", true);
        } else if (state == media::BrowserVideo::State::ended) {
            releaseVideo("eof", true);
        }
    }

    void updateVideo(double now) {
        if (!video_.active) return;
        if (video_.browser) {
            updateBrowserVideo();
            return;
        }
        if (video_.sequence) {
            using Result = media::MjaSequence::Result;
            std::string error;
            const auto result = video_.sequence->update(host_.frame().monotonicMs, video_.loop, video_.current, error);
            if (result == Result::error) {
                trace("media", "video-error", error);
                releaseVideo("error", true);
                return;
            }
            const int index = video_.sequence->index();
            if (video_.frameIndex != index) {
                video_.frameIndex = index;
                submitCurrentVideo();
            }
            if (result == Result::finished) releaseVideo("eof", true);
            return;
        }
        if (!video_.player || video_.paused) return;
        int guard = 0;
        while (video_.active && now >= video_.nextFrameDueMs && guard++ < 600) {
            media::VideoPlayer::Frame next;
            std::string err;
            if (!video_.player->nextFrame(next, err)) {
                if (!err.empty()) {
                    releaseVideo("error", true);
                    return;
                }
                if (video_.loop) {
                    video_.player->rewind();
                    media::VideoPlayer::Frame first;
                    std::string re;
                    if (!video_.player->nextFrame(first, re)) {
                        releaseVideo("error", true);
                        return;
                    }
                    video_.passStartMs = now;
                    video_.current = first;
                    video_.frameIndex += 1;
                    video_.nextFrameDueMs = video_.passStartMs + video_.frameMs;
                    submitCurrentVideo();
                    if (video_.audioStarted && video_.voiceGeneration == voice_.generation &&
                        video_.voicePlays == voice_.plays) {
                        media::DecodedClip clip;
                        std::string e;
                        if (video_.player->takeAudio(clip, e)) {
                            auto decoded = std::make_unique<media::DecodedClip>(std::move(clip));
                            if (startClip(voice_, std::move(decoded), true, kGainUnity, 0, 0,
                                          video_.passStartMs, e, movieGain_ / 1000.)) {
                                video_.voiceGeneration = voice_.generation;
                                video_.voicePlays = voice_.plays;
                            }
                        }
                    }
                    continue;
                }
                releaseVideo("eof", true);
                return;
            }
            video_.current = next;
            video_.frameIndex += 1;
            // A/V sync: the next frame is due at its presentation timestamp
            // on the current pass clock; fall back to constant frame spacing
            // if timestamps do not advance.
            const double due = video_.passStartMs + std::max(0.0, next.ptsMs);
            if (due > video_.nextFrameDueMs) {
                video_.nextFrameDueMs = due;
            } else {
                video_.nextFrameDueMs += video_.frameMs;
            }
            submitCurrentVideo();
        }
    }

    void releaseVideo(const std::string& reason, bool notify) {
        const bool wasActive = video_.active;
        const int id = video_.id;
        releaseTerminalOverlay();
        if (wasActive && video_.sequence && reason == "eof") {
            terminalOverlay_ = id;
        } else if (!video_.fullscreenMovie && (wasActive || video_.player)) {
            media::overlay::release(id);
        }
        if (video_.player) {
            video_.player->close();
            video_.player.reset();
        }
        video_.sequence.reset();
        // EOF relinquishes the window, not the element or its ended latch.
        // Replacement takes ownership before releaseVideo; stop and teardown
        // must also dispose of an element retained after playback.
        const bool fullscreenEof = wasActive && video_.fullscreenMovie && reason == "eof";
        if (!fullscreenEof) video_.browserVideo.reset();
        const bool hadAudio = video_.audioStarted;
        if (hadAudio && video_.voiceGeneration == voice_.generation &&
            video_.voicePlays == voice_.plays) {
            stopChannel(voice_);
        }
        video_.active = false;
        video_.browser = false;
        video_.audioStarted = false;
        video_.paused = false;
        video_.current = media::VideoPlayer::Frame{};
        video_.voiceGeneration.clear();
        video_.voicePlays = 0;
        if (!notify) return;
        if (!wasActive) return;
        // Natural completion of a window movie releases the script wait, not
        // a video layer. Keep the event for filters, but do not attach the
        // layer's action or consume its registration.
        const bool dispatchListener = videoFinishRegistered_ && !fullscreenEof;
        Fields args = dispatchListener ? videoFinishArgs_ : Fields{};
        args["reason"] = reason;
        if (dispatchListener && !videoFinishCallback_.empty()) {
            args["callback"] = videoFinishCallback_;
            args["function"] = videoFinishCallback_;
        }
        host_.post(Event{"videofinish", std::move(args)});
    }

    Reply cmdVideoStop(const Command& c, const std::string& reason) {
        (void)c;
        releaseVideo(reason, true);
        return Reply::ok();
    }

    Reply cmdVideoPause(bool pause) {
        if (!video_.active) return Reply::ok();
        video_.paused = pause;
        if (video_.sequence) video_.sequence->pause(host_.frame().monotonicMs, pause);
        if (video_.browser && video_.browserVideo) {
            if (pause) video_.browserVideo->pause();
            else video_.browserVideo->play();
        }
        if (video_.audioStarted && video_.voiceGeneration == voice_.generation &&
            video_.voicePlays == voice_.plays) {
            AudioChannel& ch = voice_;
            if (pause && ch.state == AudioChannel::State::playing) {
                ch.state = AudioChannel::State::paused;
                ch.pausedAtMs = nowMs(host_);
#ifdef __EMSCRIPTEN__
                if (ch.alCreated && ch.source) alSourcePause(ch.source);
#endif
            } else if (!pause && ch.state == AudioChannel::State::paused) {
                ch.state = AudioChannel::State::playing;
                ch.pausedAccumMs += nowMs(host_) - ch.pausedAtMs;
#ifdef __EMSCRIPTEN__
                if (ch.alCreated && ch.source) alSourcePlay(ch.source);
#endif
            }
        }
        return Reply::ok();
    }

    Reply cmdVideoSkip() {
        if (!video_.active) return Reply::ok();
        releaseVideo("skipped", true);
        return Reply::ok();
    }

    Reply cmdPauseAll(bool pause) {
        const double now = nowMs(host_);
        auto apply = [&](AudioChannel& ch) {
            if (pause && ch.state == AudioChannel::State::playing) {
                ch.state = AudioChannel::State::paused;
                ch.pausedAtMs = now;
#ifdef __EMSCRIPTEN__
                if (ch.alCreated && ch.source) alSourcePause(ch.source);
#endif
            } else if (!pause && ch.state == AudioChannel::State::paused) {
                ch.state = AudioChannel::State::playing;
                ch.pausedAccumMs += now - ch.pausedAtMs;
#ifdef __EMSCRIPTEN__
                if (ch.alCreated && ch.source) alSourcePlay(ch.source);
#endif
            }
        };
        apply(bgm_);
        apply(bgmFade_);
        for (auto& [id, ch] : se_) apply(ch);
        apply(voice_);
        return cmdVideoPause(pause);
    }

    Reply cmdStopAll() {
        stopChannel(bgm_);
        stopChannel(bgmFade_);
        for (auto& [id, ch] : se_) stopChannel(ch);
        stopChannel(voice_);
        releaseVideo("stopped", true);
        return Reply::ok();
    }

    Reply cmdPlaybackMs(const Command& c) {
        // Optional: target = bgm | voice | se and a script id.
        const std::string target = lowerAscii(c.get("target", "bgm"));
        if (target == "se") {
            const auto id = c.get("id");
            if (id.empty()) return Reply::error("media.playback_ms: missing se id");
            const auto* ch = effect(id);
            return Reply::ok(std::to_string(ch ? positionMs(*ch, nowMs(host_)) : 0.));
        }
        if (target == "voice") return Reply::ok(std::to_string(positionMs(voice_, nowMs(host_))));
        if (target == "bgm") return Reply::ok(std::to_string(positionMs(bgm_, nowMs(host_))));
        return Reply::error("media.playback_ms: unknown target");
    }

    double positionMs(const AudioChannel& ch, double now) const {
        const auto* player = players_.find(ch.handle);
        if (!player) return 0.0;
#ifdef __EMSCRIPTEN__
        if (ch.alCreated && ch.source && player->clip->sampleRate > 0) {
            // The original loader exports alGetSourcei only (no alGetSourcef);
            // AL_SAMPLE_OFFSET converts to seconds through the clip rate.
            ALint samples = 0;
            alGetSourcei(ch.source, AL_SAMPLE_OFFSET, &samples);
            if (samples >= 0) {
                return static_cast<double>(samples) * 1000.0 /
                       static_cast<double>(player->clip->sampleRate);
            }
        }
#endif
        double elapsed = now - ch.startedAtMs - ch.pausedAccumMs;
        if (ch.state == AudioChannel::State::paused) elapsed -= (now - ch.pausedAtMs);
        if (elapsed < 0.0) elapsed = 0.0;
        if (player->loop && ch.durationMs > 0.0) elapsed = std::fmod(elapsed, ch.durationMs);
        else if (ch.durationMs > 0.0) elapsed = std::min(elapsed, ch.durationMs);
        return elapsed;
    }

    Reply cmdState() {
        const double now = nowMs(host_);
        std::string s = "{\"bgm\":";
        s += channelState(bgm_, now);
        s += ",\"se\":[";
        // Preserve the original diagnostic array for clients using numeric
        // indices, and expose the complete live table separately.
        const AudioChannel idle;
        for (int i = 1; i <= 12; ++i) {
            if (i > 1) s += ",";
            const auto* ch = effect(std::to_string(i));
            s += channelState(ch ? *ch : idle, now);
        }
        s += "],\"effects\":{";
        for (const auto& [id, ch] : se_) {
            if (s.back() != '{') s += ",";
            s += "\"" + jsonEscape(id) + "\":" + channelState(ch, now);
        }
        s += "},\"voice\":";
        s += channelState(voice_, now);
        s += ",\"video\":{\"active\":";
        s += video_.active ? "true" : "false";
        s += ",\"frame\":";
        s += std::to_string(video_.active ? video_.frameIndex : 0);
        s += ",\"paused\":";
        s += video_.paused ? "true" : "false";
        s += ",\"file\":\"";
        s += jsonEscape(video_.file);
        s += ",\"width\":";
        if (video_.browser) {
            s += std::to_string(video_.browserW);
        } else {
            s += std::to_string(video_.active ? video_.current.width : 0);
        }
        s += ",\"height\":";
        if (video_.browser) {
            s += std::to_string(video_.browserH);
        } else {
            s += std::to_string(video_.active ? video_.current.height : 0);
        }
        s += "}}";
        return Reply::ok(std::move(s));
    }

    std::string channelState(const AudioChannel& ch, double now) const {
        std::string s = "{\"state\":\"";
        s += ch.state == AudioChannel::State::playing ? "playing" :
             ch.state == AudioChannel::State::paused ? "paused" : "idle";
        s += "\",\"gain\":";
        s += std::to_string(std::llround(ch.gain.value * ch.movieVolume));
        s += ",\"pan\":";
        s += std::to_string(ch.pan.value);
        s += ",\"positionMs\":";
        s += std::to_string(static_cast<int>(std::llround(positionMs(ch, now))));
        s += ",\"durationMs\":";
        s += std::to_string(static_cast<int>(std::llround(ch.durationMs)));
        s += ",\"plays\":";
        s += std::to_string(ch.plays);
        s += ",\"loop\":";
        s += players_.playing(ch.handle) == 2 ? "true" : "false";
        s += ",\"finish\":\"";
        if (ch.onFinish) {
            const auto& fields = ch.onFinish->args;
            auto fn = fields.find("function");
            if (fn == fields.end()) fn = fields.find("callback");
            if (fn != fields.end()) s += jsonEscape(fn->second);
        }
        s += "\"}";
        return s;
    }

    void releaseAll() {
        bgm_.resetVoiceState(players_);
        bgmFade_.resetVoiceState(players_);
        for (auto& [id, ch] : se_) ch.resetVoiceState(players_);
        se_.clear();
        voice_.resetVoiceState(players_);
        releaseVideo("released", false);
        videoFinishRegistered_ = false;
        videoFinishCallback_.clear();
        videoFinishArgs_.clear();
#ifdef __EMSCRIPTEN__
        if (silentSource_) {
            alSourceStop(silentSource_);
            alDeleteSources(1, &silentSource_);
            silentSource_ = 0;
        }
        if (silentBuffer_) {
            alDeleteBuffers(1, &silentBuffer_);
            silentBuffer_ = 0;
        }
        if (context_) {
            alcMakeContextCurrent(nullptr);
#ifdef ARTEMIS_ORIGINAL_LOADER
            releaseAlContextObject(context_);
#else
            alcDestroyContext(context_);
#endif
            context_ = nullptr;
        }
        if (device_) {
#ifdef ARTEMIS_ORIGINAL_LOADER
            releaseAlDeviceObject(device_);
#else
            alcCloseDevice(device_);
#endif
            device_ = nullptr;
        }
#endif
    }
};

} // namespace

std::unique_ptr<Media> makeMedia(Host& host) {
    return std::make_unique<MediaComponent>(host);
}

} // namespace artemis
