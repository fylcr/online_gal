#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace artemis {
using Bytes = std::vector<std::uint8_t>;
using Fields = std::unordered_map<std::string, std::string>;

// Script integers consume a decimal prefix and wrap to a 32-bit word.
std::uint32_t decimalWord(const std::string& text);

// A missing argument and an explicit empty string have different script meanings.
struct Command {
    std::string name;
    Fields args;
    std::int32_t line = -1;
    std::string get(const std::string& key, std::string fallback = {}) const;
    double number(const std::string& key, double fallback = 0) const;
    bool flag(const std::string& key, bool fallback = false) const;
};

enum class Status { unhandled, ok, error, wait, exit };
struct Reply {
    Status status = Status::unhandled;
    std::string value;
    static Reply ok(std::string value = {}) { return {Status::ok, std::move(value)}; }
    static Reply error(std::string message) { return {Status::error, std::move(message)}; }
};

struct Event {
    std::string name;
    Fields args;
#ifdef ARTEMIS_DIAGNOSTICS
    std::uint64_t cause = 0;
#endif
    // Gestures use device pixels and the callback clock, not logical scene
    // coordinates. The wire list includes unchanged and released contacts.
    double touchMs = -1;
    int deviceX = 0, deviceY = 0;
    int touchCount = 1;
    bool touchChanged = true;
    // DOM callbacks can precede a resize on the same tick. Project these
    // coordinates after the drawing buffer has been sized for delivery.
    struct CanvasPoint { int x, y; double width, height; };
    std::optional<CanvasPoint> canvasPoint = {};
    // Nonzero only on the last listener of a drag-in dispatch. Not a Lua field.
    std::uint64_t dragStart = 0;
    // DOM mouse moves carry device pixels separately from the event's Lua
    // fields. Scripted mouse moves already supply logical coordinates.
    bool canvasMouse = false;
    // Contacts from one DOM notification are enqueued consecutively.
    bool touchContinuation = false;
};
// Sampled once after the script has had a chance to override key state.
// A held frame can move a slider even without a new browser event.
struct PointerFrame {
    float x, y;
    bool pressed, held, confirm, cancelled;
};
// The stage is centred in the drawing buffer. Negative origins are the
// cropped edges, not coordinates to clamp before hit testing.
struct StageProjection {
    float scale, left, top;
    float inputScale = 1;
};
struct Frame {
    std::uint64_t number = 0;
    double nowMs = 0;
    double deltaMs = 0;
    // Unrebased host timestamp from the same sample as nowMs and deltaMs.
    double monotonicMs = 0;
    // Scripts, layout and save thumbnails use the logical stage. The visible
    // drawing buffer can have a different size and aspect ratio.
    int width = 1280, height = 720;
    int outputWidth = 1280, outputHeight = 720;
    bool sideCut = false, fullWindow = false;
    std::vector<Event> events;

    StageProjection projection() const {
        const float sx = float(outputWidth) / width, sy = float(outputHeight) / height;
        // Divide the dimensions directly: the reciprocal of the rounded
        // render scale can be one float step away from the input scale.
        if (sx == sy) return {sx, 0, 0, float(width) / outputWidth};
        if ((sx > sy) == sideCut)
            return {sx, 0, (outputHeight - height * sx) * .5f, float(width) / outputWidth};
        return {sy, (outputWidth - width * sy) * .5f, 0, float(height) / outputHeight};
    }
};

// Borrowed by a decoder for a single call. A short read is terminal; the
// destination is usable only on success. A refill may suspend via Asyncify.
class ResourceStream {
public:
    virtual ~ResourceStream() = default;
    virtual std::uint64_t remaining() const = 0;
    virtual bool readBytes(std::uint8_t* dst, std::size_t count) = 0;
};

// Package locations are logical URLs; the web host resolves them on its own origin.
struct AssetSource {
    std::string root;
    std::string hashList;
};

// Return false on failure. A successful zero-byte read has an empty result.
class Resources {
public:
    virtual ~Resources() = default;
    // Only after the boot package has supplied its configuration.
    virtual bool openCatalog(const AssetSource& source, std::string& error) = 0;
    virtual bool mount(const std::string& path, std::string& error) = 0;
    // Optional miss result is for suffix searches. An invalid path, failed
    // transfer, save read or corrupt mounted entry is not a missing asset.
    virtual bool read(const std::string& path, Bytes& out, std::string& error,
                      bool* missing = nullptr) = 0;
    // Attachments can come only from a pack, never from a save, loose
    // mount, filesystem cache or network fallback. Limit before allocating.
    virtual bool readAttachment(const std::string& path, std::size_t limit, Bytes& out,
                                std::string& error) = 0;
    // Null with no error means the normal read path owns this resource.
    virtual std::unique_ptr<ResourceStream> openLooseStream(const std::string& path,
                                                            std::string& error) = 0;
    virtual bool exists(const std::string& path) = 0;
    // Startup waits for the storage backend, not for a particular save slot.
    virtual void beginSaveOpen() = 0;
    virtual bool saveOpenPending() const = 0;
    virtual bool saveExists(const std::string& slot) = 0;
    // Stat relative to the save root; never read the payload. Zero means
    // missing or unavailable, including old slots without a recorded time.
    virtual std::int64_t saveModificationTime(const std::string& slot) = 0;
    virtual bool save(const std::string& slot, const Bytes& data, std::string& error) = 0;
    virtual bool restore(const std::string& slot, Bytes& out, std::string& error) = 0;
    virtual bool removeSave(const std::string& slot, std::string& error) = 0;
};
std::unique_ptr<Resources> makeResources();

// Only game slots own the message history and formats. The serialized view
// is borrowed for the duration of restore; failure must leave the scene intact.
namespace slot { struct Publication; }
class MessageSlots {
public:
    enum class ClickMarker { hidden, advance, page };
    virtual ~MessageSlots() = default;
    virtual void setClickMarker(ClickMarker marker) = 0;
    virtual bool defineAutoIcon(const std::string& layer, bool enabled) = 0;
    virtual void showAutoIcon(bool active) = 0;
    virtual bool saveMessages(std::string& data) const = 0;
    virtual std::unique_ptr<slot::Publication> prepareMessages(std::string_view data) = 0;
    struct HistoryView {
        std::int32_t first = -1, last = -1;
        float scrollMax = 0;
    };
    virtual HistoryView historyView() const = 0;
    virtual std::optional<float> pageOffset(std::uint32_t index) const = 0;
    virtual std::size_t historySize() const = 0;
    virtual std::optional<std::string> pageAnnotation(std::uint32_t index) const = 0;
};

struct DragRequest {
    bool started = false;
    std::vector<Event> actions;
};

class LayerInput {
public:
    virtual ~LayerInput() = default;
    // Actions own their data; handlers may remove or replace the target.
    virtual std::vector<Event> pointerActions(const Event& input) = 0;
    virtual std::vector<Event> layerActions(const PointerFrame& pointer) = 0;
    virtual std::optional<DragRequest> startLayerDrag(const std::string& id, float x, float y) = 0;
    virtual void finishDragStart(std::uint64_t ticket) = 0;
};

namespace slot {
struct Presentation;
class Participant {
public:
    virtual ~Participant() = default;
    virtual void capture(Presentation& out) const = 0;
    virtual std::unique_ptr<Publication> prepare(const Presentation& data) = 0;
};
} // namespace slot

// A message target belongs to the scene, but its generated name and the
// current-layer variable belong to the active script. Neither call runs Lua.
class MessageLayerBinding {
public:
    virtual ~MessageLayerBinding() = default;
    virtual std::string makeMessageLayerId() = 0;
    virtual void publishMessageLayer(const std::string& id) = 0;
};

// The script publishes status variables, but those are not the control state.
enum class SkipMode { none, playback, debug };

class Host : public LayerInput, public slot::Participant {
public:
    virtual ~Host() = default;
    virtual Resources& files() = 0;
    virtual MessageSlots& messageSlots() = 0;
    virtual MessageLayerBinding* messageLayerBinding() = 0;
    // The script receives owned fields from a single scene revision.
    virtual std::optional<Fields> layerInfo(const std::string& id) const = 0;
    // No id requests the music channel and the ordered effect list.
    virtual Fields soundInfo(const std::optional<std::string>& id) const = 0;
    virtual const Frame& frame() const = 0;
    virtual SkipMode skipMode() const = 0;
    virtual std::optional<std::string> setting(const std::string& name) const = 0;
    virtual Reply dispatch(const Command& command) = 0;
    // A history click goes to media only, never back to the recorder.
    virtual Reply replayVoice(Fields args, std::int32_t line) = 0;
    // Delivery is deferred to the next event batch. Never re-enter a Lua handler.
    virtual void post(Event event) = 0;
};

class Script : public MessageLayerBinding {
public:
    virtual ~Script() = default;
    virtual SkipMode skipMode() const = 0;
    virtual std::optional<std::string> setting(const std::string& name) const = 0;
    virtual Reply start(const std::string& entry) = 0;
    virtual Reply update() = 0;
};
struct ScriptDebug {
    bool enabled = false;
    int level = 0;
    bool accepts(int priority) const { return enabled && priority <= level; }
};
enum class ScriptCharset { utf8, cp932 };
std::unique_ptr<Script> makeScript(Host& host, ScriptDebug debug = {},
                                   ScriptCharset charset = ScriptCharset::utf8);

class Component {
public:
    virtual ~Component() = default;
    // Return {} only for an unrecognized command. Errors belong to the handler.
    virtual Reply command(const Command& command) = 0;
    virtual Reply update() = 0;
};
// Borrowed for one draw. The decoder owns the texture through the final frame.
struct MovieFrame {
    unsigned texture;
    int width, height, alpha;
};
class SceneComponent : public Component, public MessageSlots, public LayerInput, public slot::Participant {
public:
    virtual Reply drawMovie(const MovieFrame& movie) = 0;
    virtual void recordVoice(const Command& command) = 0;
    virtual void flushPrints() = 0;
    virtual std::optional<Fields> layerInfo(const std::string& id) const = 0;
};
std::unique_ptr<SceneComponent> makeScene(Host& host, std::uint64_t surfaceCacheBytes);
class Media : public Component, public slot::Participant {
public:
    // Unhandled when the ordinary scene owns the window.
    virtual Reply presentFullscreen(SceneComponent& scene) = 0;
    virtual Fields soundInfo(const std::optional<std::string>& id) const = 0;
};
std::unique_ptr<Media> makeMedia(Host& host);

// Diagnostic calls take non-owning views. Release builds retain no trace buffer.
#ifdef ARTEMIS_DIAGNOSTICS
void trace(std::string_view module, std::string_view operation,
           std::string_view detail = {}, std::int64_t value = 0) noexcept;
#else
inline void trace(std::string_view, std::string_view, std::string_view = {},
                  std::int64_t = 0) noexcept {}
#endif
} // namespace artemis
