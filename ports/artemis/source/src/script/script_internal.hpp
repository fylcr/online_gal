#pragma once

#include "diagnostics.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <array>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace artemis {
namespace script_detail {

struct AsbTag {
    std::string name;
    Fields args;
    int line = -1;
};

// Each binding owns the tag (including the original attributes and line).
// The same physical key may have both a press and a repeating handler.
struct ScriptListeners {
    using Indexed = std::map<std::int32_t, AsbTag>;
    Indexed presses, repeats, buttons;
    std::map<std::string, AsbTag> named;

    static bool pointer(std::string_view type);
    static bool supported(std::string_view type);
    static bool repeating(const Fields& args);
    bool change(const std::string& type, const Fields& args, int line, bool add);
    bool save(std::string& out) const;
    bool restore(std::string_view data);
};

struct AsbFile {
    std::vector<AsbTag> tags;
    std::unordered_map<std::string, std::size_t> labels;
};

struct IetInstr {
    enum class Op { Lua, Tag, JumpIfFalse, Jump };
    Op op = Op::Tag;
    std::string name;
    Fields args;
    std::string luaSource;
    std::size_t target = 0;
    int line = -1;
};

struct IetFile {
    std::vector<IetInstr> code;
    std::unordered_map<std::string, std::size_t> labels;
};

struct WaitState {
    bool active = false;
    std::string kind, reason;
    int frames = 0;
    double untilMs = 0.0, startedMs = 0.0;
    Command condition;
    bool input = false;
    bool click = false;
    MessageSlots::ClickMarker marker = MessageSlots::ClickMarker::hidden;
    bool notifyClick = false;
    bool timed = false;
    enum class Text { none, show, clear } text = Text::none;
    std::string sound, video;
    bool showingText() const { return active && text == Text::show && !timed; }
};

struct Runner {
    enum class Kind { Iet, Asb, Commands } kind = Kind::Iet;
    std::string path;
    std::string label;
    std::shared_ptr<IetFile> iet;
    std::shared_ptr<AsbFile> asb;
    std::size_t pos = 0;
    std::size_t size() const {
        if (asb) return asb->tags.size();
        return iet ? iet->code.size() : 0;
    }
    bool restoreStop = false;
    std::optional<WaitState> suspendedClick;
    std::deque<AsbTag> reserved;
    // A jump replaces the code, not the variable scope. A nested call gets
    // a new scope even when it enters the same file and label.
    std::shared_ptr<Fields> locals = std::make_shared<Fields>();
    std::uint64_t programRevision = 0;
};

class ScriptImpl;
struct LuaCtx {
    ScriptImpl* impl = nullptr;
};

class ScriptImpl {
public:
    explicit ScriptImpl(Host& host);
    ~ScriptImpl();

    Reply start(const std::string& entry);
    Reply update();

    Host& host_;
    lua_State* L_ = nullptr;
    std::string entry_;
    bool started_ = false;
    bool runnerStopped_ = false;
    bool luaReady_ = false;
    std::string lastError_;

    std::uint16_t nextScriptRandom();
    std::mt19937 rng_;
    std::uint64_t frameNo_ = 0;
    std::uint64_t localFrame_ = 0;
    double clockMs_ = 0.0;

    std::vector<Runner> stack_;
    std::unordered_map<std::string, std::shared_ptr<IetFile>> ietCache_;
    std::unordered_map<std::string, std::shared_ptr<AsbFile>> asbCache_;
    std::unordered_map<std::string, std::string> magicPaths_;

    Fields vars_;
    // A host callback may enqueue a command with no script running.
    std::deque<AsbTag> idleCommands_;
    std::deque<AsbTag>& pendingCommands() {
        return stack_.empty() ? idleCommands_ : stack_.back().reserved;
    }

    int tagFilterRef_ = LUA_NOREF;
    int eventFilterRef_ = LUA_NOREF;
    int eventHandlerRef_ = LUA_NOREF;
    std::string namedInputHandler_;
    std::string httpCallback_;
    int logFilterRef_ = LUA_NOREF;
    ScriptListeners listeners_;
    std::map<std::string, Command> macros_;
    std::vector<std::string> macroFiles_;
    bool invokeFileMacro(const std::string& name, const Fields& parameters);
    bool dispatchListener(Command action);
    std::shared_ptr<Fields> activeLocals() const {
        return stack_.empty() ? nullptr : stack_.back().locals;
    }
    // A jump retains locals, even for a jump to another label in the
    // same file. Keep a separate identity for pending instruction offsets.
    auto activeProgram() const {
        return std::make_pair(activeLocals(), stack_.empty() ? 0 : stack_.back().programRevision);
    }
    void fire(const std::string& type, const Fields& args);
    // Wheel pulses have separate membership bits. Query both before testing
    // ordinary keys: a successful wheel query consumes its pulse for the frame.
    struct KeyBinding {
        bool wheelUp = false, wheelDown = false;
        std::set<std::uint32_t> keys;
        void add(std::uint32_t key);
        KeyBinding() = default;
        KeyBinding(std::initializer_list<std::uint32_t> codes) {
            for (auto code : codes) add(code);
        }
    };
    // A role can belong to either wheel direction independently of its
    // ordinary keys.
    struct KeyConfig {
        std::map<std::uint32_t, std::set<std::uint32_t>> ordinary;
        std::set<std::uint32_t> upRoles, downRoles;
        void replace(std::uint32_t role, KeyBinding binding);
    } keyConfig_;
    bool exiting_ = false;
    std::string fatal_;
    void deliver(const std::string& source, Fields args);

    int scriptStatus_ = 0;
    // The Lua-visible movie status suspends, rather than replaces, an
    // existing click/text wait. Its skip mode is independent of wait.input.
    struct MovieWait {
        static constexpr int status = 7;
        Command condition;
        int previousStatus = 0;
        std::uint32_t skip = 0;
        bool active(int current) const { return current == status && !condition.name.empty(); }
    } movieWait_;
    ScriptDebug debug_;
    ScriptCharset charset_ = ScriptCharset::utf8;
    enum class TextTarget { host, script };
    bool convertText(std::string& value, TextTarget target);
    bool prepareDisplayText(Command& cmd);
    void writeDebug(const char* channel, std::string message);
    void debugPrint(int level, int line, const std::string& data, const std::string& path);
    void luaDebug(lua_State* L, int level, const std::string& data, bool raw = false);
    bool debugSkip_ = false;
    std::optional<int> debugSkipIndex_;
    void setDebugSkip(bool enabled);
    bool debugSkipReached() const;
    struct PlaybackMode {
        bool allowed = false, active = false, stopOnClick = true, stopOnStop = true;
    } autoMode_, skipMode_;
    bool playbackSkipping() const {
        return skipMode_.allowed && (skipMode_.active || statusControlSkip_);
    }
    std::vector<std::string> syncChannels_;
    enum class PlaybackSource { input, command };
    void setPlayback(PlaybackMode& mode, bool active, PlaybackSource source = PlaybackSource::input);
    void setControlSkip(bool active);
    void notifyPlayback(const char* name, bool active);
    Reply autoAdvance();
    int flickThreshold_ = 40;
    int touchLimit_ = -1;
    bool touchHold_ = false;
    static constexpr const char* systemSlot = "system-vars";
    bool autosave_ = false, globalsDirty_ = false;
    bool trackRead_ = false;
    bool branch(const std::string& name, const Fields& args);
    bool reloadScript(const Fields& args);
    double nextSaveMs_ = 0;
    struct KeyEdges {
        std::array<bool, 256> pressed{}, repeated{};
    };
    KeyEdges advanceKeys();
    void dispatchPushes(const KeyEdges& edges);
    // The override is a frame-local view. Bit 0 distinguishes a forced
    // all-false result from an unmodified hardware key.
    enum KeyFlag : std::uint8_t {
        overridden = 1, pushed = 2, held = 4, downEdge = 8, upEdge = 16, decide = 32
    };
    std::array<std::uint8_t, 320> keyOverrides_{};
    enum class KeyPhase : std::uint8_t { idle, press, hold, repeat, release };
    struct KeySample {
        KeyPhase phase = KeyPhase::idle;
        std::deque<KeyPhase> pending;
        bool repeatRequested = false;
        void change(bool down);
        void pulse();
        void cancel();
        bool advance();
    };
    std::array<KeySample, 256> keySamples_{};
    bool keyActive(unsigned key, KeyFlag flag);
    bool roleActive(std::uint32_t role, KeyFlag flag);
    bool consumePlaybackInput();
    Reply finishFrame();

    // Input state derived from Frame::events.
    double mouseX_ = 0.0;
    double mouseY_ = 0.0;
    bool mouseDown_ = false;
    bool pointerKnown_ = false, touchCancelled_ = false;
    bool anyInput_ = false;
    bool visible_ = true;
    struct TouchSample {
        int x = 0, y = 0;
        std::uint32_t time = 0;
        bool logical = false;
    };
    struct Touch {
        TouchSample origin, current;
        std::deque<TouchSample> history;
        void move(TouchSample next);
        int flickKey(std::uint32_t now, int threshold) const;
    };
    // Wire references include contacts rejected by the gesture limit.
    std::map<int, unsigned> contactRefs_;
    std::map<int, Touch> touches_;
    std::uint32_t lastTouchStart_ = 0;
    unsigned touchChord_ = 0;
    bool touchProcessed_ = false;
    struct TouchPoint { int id, x, y; };
    std::vector<TouchPoint> touchPoints() const;
    bool updateTouch(const Event& event);
    void releaseTouch(int id, std::uint32_t now);
    void pollTouchHold();
    void selectTouchChord(unsigned count);

    WaitState wait_;
    // A Lua exit callback may query the old reason and install a new wait.
    const WaitState* endingWait_ = nullptr;
    bool clickWait_ = false;
    bool dispatchingScript_ = false;
    bool yieldRunner_ = false;
    int luaDepth_ = 0;
    int tagDepth_ = 0;
    bool startHandled_ = false;

    static void trace(std::string_view op, std::string_view detail = {}, std::int64_t value = 0) noexcept {
        artemis::trace("script", op, detail, value);
    }
    void fail(const std::string& msg);

    std::string resolvePath(const std::string& path) const;
    bool readResource(const std::string& path, Bytes& out, bool log = true);
    bool existsResource(const std::string& path);
    bool loadIetFile(const std::string& path, const Bytes& bytes, std::shared_ptr<IetFile>& out);
    bool loadAsbFile(const std::string& path, const Bytes& bytes, std::shared_ptr<AsbFile>& out);
    bool loadRunner(const std::string& file, Runner& runner);
    bool prepareRunner(Runner& runner, const std::string& file, const std::string& label,
                       bool requireLabel = false);
    enum class Transfer { start, call, jump, reset, macro, listener };
    bool enterScript(const std::string& file, const std::string& label, Transfer mode,
                     const Fields& parameters = {}, AsbTag handler = {});
    bool leaveScript();
    void discardFrames();
    void replaceFrames(std::vector<Runner> frames);
    bool encodeFrames(std::string& bytes, bool withClicks) const;
    bool decodeFrames(std::string_view bytes, std::vector<Runner>& frames, bool withClicks) const;
    void stopRunner();
    void clearWait(bool keepStatus = false);
    void setFrameWait(int frames, const std::string& reason);
    void setTimeWait(double ms, const std::string& reason);
    void setInputWait(bool click, const std::string& reason);

    bool processTag(const std::string& name, const Fields& args, bool fromIet = false,
                    bool bypassFilter = false, int line = -1);
    void cacheScript(const std::string& key, const Runner& runner);
    bool runTag(const std::string& name, const Fields& args, bool fromIet, int line);
    bool execRunnerStep();
    bool execIetInstr(const IetInstr& in);
    bool execLuaChunk(const std::string& src, const std::string& chunkName);
    bool callLuaGlobal(const std::string& fn, const Fields* extra, std::string* callbackError = nullptr);
    bool interceptInput(const Event& event);
    bool callHandler(const std::string& key, const Event* ev);
    bool callTagFilter(const std::string& name, const Fields& args, bool& handled);
    int callEventFilter(const std::string& name, const Fields& args);
    void drainPending();
    std::vector<Event> handleEvents();
    void dispatchPointerActions(std::vector<Event> actions);
    void updateInputStates(const Event& ev);
    bool saveVars(const std::string& slot, std::string* err = nullptr, bool withMessages = false);
    bool loadVars(const std::string& slot, std::string* err = nullptr, bool withMessages = false);
    enum class Snapshot { globals, variables, game, memory };
    bool encodeSnapshot(Snapshot kind, std::string& out, std::string* err);
    bool restoreSnapshot(Snapshot kind, const std::string& bytes, std::string* err);

    // Lua bridge.
    void openLua();
    void closeLua();
    void registerLua();
    int luaGenericCommand(lua_State* L, const std::string& name);
    void luaPushFields(lua_State* L, const Fields& f);
    void luaPushVar(lua_State* L, const std::string& value);
    Fields luaTableToFields(lua_State* L, int idx);
    bool luaReadTag(lua_State* L, int idx, AsbTag& tag);
    Fields luaArgsToFields(lua_State* L, int first);
    std::string luaValueToString(lua_State* L, int idx);
    std::string evalLuaExpression(const std::string& expr, bool* ok = nullptr);
    bool evalCondition(const std::string& expr);
    std::string getVar(const std::string& name, bool* found = nullptr) const;
    void setVar(const std::string& name, const std::string& value);
    std::string expandDollar(const std::string& s, bool forCondition);
    bool includeFile(const std::string& path);
    bool dispatchGeneric(const std::string& name, const Fields& args, std::string& out, bool& ok);

    // Coverage remediation: script registries, tag attributes, halt extension,
    // pending event/callback queues and source-aware error formatting.
    struct HaltSite {
        std::string chunk;
        int line = 0;
        std::string op;
    };
    std::vector<HaltSite> haltSites_;
    std::vector<std::string> chunkNames_;
    std::vector<Event> pendingEvents_;
    // Dispatch nested notifications once the outer Lua call has returned.
    bool drainingEvents_ = false;
    void queueEvent(Event event);
    bool invokeHalt();
    bool statusControlSkip_ = false;

    void registerDebugExtension(lua_State* L);
    void recordChunkName(const std::string& chunk);
    void processPendingEvents();
    std::string buildScriptErrorMessage(const std::string& chunk, int line, const std::string& msg);
    bool registryGetIntegerChecked(lua_State* L, int key, lua_Number& out);
    bool registryGetStringChecked(lua_State* L, int key, std::string& out);
    int assignBooleanRef(lua_State* L, int& ref, bool value);
};


} // namespace script_detail
} // namespace artemis
