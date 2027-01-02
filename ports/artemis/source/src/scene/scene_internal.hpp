// Internal contract for the C++ scene component.
// Only implementation files in this directory may consume these declarations.
#pragma once

#include "artemis/runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace artemis::scene {

enum class LayerKind { image, color, text, surface, shape, sequence };
// The script exposes these numbers through get_layer_info. Screen is 4,
// not the third non-default mode in declaration order.
enum class BlendMode { normal = 0, additive = 1, multiply = 2, subtract = 3, screen = 4, alpha = 5, premultiplied = 6 };
enum class Ease { linear, inQuad, outQuad, inOutQuad, inCubic, outCubic, inOutCubic,
                  inQuart, outQuart, inOutQuart, inQuint, outQuint, inOutQuint,
                  inExpo, outExpo, inOutExpo, inCirc, outCirc, inOutCirc, inSine, outSine, inOutSine,
                  inBack, outBack, inOutBack, inElastic, outElastic, inOutElastic,
                  inBounce, bounce, inOutBounce };

struct Vertex {
    float x, y, u, v, r, g, b, a;
};

struct FileImage;

struct TextureRef {
    // A file's leases share decoded data and each requested sampler view.
    unsigned id = 0;
    std::shared_ptr<FileImage> fileImage;
    unsigned textureId(std::string& error) const;
    unsigned ruleTextureId(std::string& error, bool& sampleAlpha) const;
    int width = 0, height = 0;
    // Decoded surfaces round the row width up to four texels. Bounds,
    // image edits and hit testing always use the logical dimensions.
    int padding = 0;
    int storageWidth() const { return width + padding; }
    float uExtent() const { return padding ? float(width) / storageWidth() : 1.f; }
    // Opaque images need no CPU copy. Non-opaque images share the hit
    // mask with the texture lease, including across cache invalidations.
    std::shared_ptr<const Bytes> hitAlpha;
    // File surface format, independent of the selected GL sampler view.
    bool monochrome = false;
    // A lyedit result is owned by its layer, never by the file index.
    bool privatePixels = false;

    bool valid() const { return (id != 0 || fileImage) && width > 0 && height > 0; }
    explicit operator bool() const { return valid(); }
};

enum class PixelEdit { negative, gray, sepia };
std::optional<PixelEdit> pixelEdit(const Command& cmd);

// Decoded files and private edits participate. FBOs, fonts and GL scratch
// textures have their own lifetimes. A lease can never outlive the scene.
using ImageLease = std::shared_ptr<const TextureRef>;

class ImageCache {
    struct Entry {
        std::string key;
        TextureRef ref;
        // Each lookup owns one lease. A split pair of layer attributes
        // can relinquish the name twice without dropping two leases.
        std::size_t leases = 0, nameRefs = 0;
        bool invalidated = false;
    };
    using Images = std::list<Entry>;
    using Position = Images::iterator;
    Images active_, idle_;
    std::unordered_map<std::string, Position> index_;
    std::uint64_t used_ = 0;
    const std::uint64_t budget_;

    static std::uint64_t imageBytes(const TextureRef& ref);
    ImageLease lease(Position entry);
    void release(Position entry);
    void releaseName(Position entry);
    void retire(Position entry);
    void destroy(Position entry);

public:
    explicit ImageCache(std::uint64_t budget) : budget_(budget) {}
    ImageCache(const ImageCache&) = delete;
    ImageCache& operator=(const ImageCache&) = delete;
    ~ImageCache();
    ImageLease find(const std::string& key);
    ImageLease insert(const std::string& key, TextureRef ref);
    ImageLease editedCopy(const TextureRef& source, PixelEdit edit);
    void releaseAttribute(const std::string& key, const ImageLease& image);
    void evictIdle(const std::string& key);
    void invalidate(const std::string& key);
    void trim();
};

struct Glyph {
    int x = 0, y = 0, w = 0, h = 0;
    int xOff = 0, yOff = 0, advance = 0;
    bool valid = false, composed = false;
};

struct CachedGlyph {
    std::shared_ptr<const TextureRef> page;
    int x, y, w, h;
    float xOff, yOff, advance;
};
using GlyphPageIndex = std::unordered_map<std::uint32_t, CachedGlyph>;

// Immutable per-font data shared by every pixel size of the same file.
struct FontRaster;
struct RenderedFont;
struct FontFile {
    std::string path;
    std::vector<std::uint8_t> bytes;
    bool appleDouble = false;
    FontFile() = default;
    FontFile(const FontFile&) = delete;
    FontFile& operator=(const FontFile&) = delete;
    FontFile(FontFile&&) = delete;
    FontFile& operator=(FontFile&&) = delete;
};

struct GlyphAtlas;
struct FontFace {
    std::string family;
    std::shared_ptr<FontFile> file;
    std::unique_ptr<FontRaster> raster;
    std::unique_ptr<RenderedFont> rendered;
    std::unordered_map<std::uint32_t, float> advances;
    std::shared_ptr<const GlyphPageIndex> restored;
    float pixelHeight = 16.0f;
    bool bold = false;
    float baseline = 0, lineHeight = 0;
    std::unique_ptr<GlyphAtlas> atlas;
    bool warnedGlyphTooLarge = false;

    ~FontFace();
    FontFace();
    FontFace(const FontFace&) = delete;
    FontFace& operator=(const FontFace&) = delete;
    FontFace(FontFace&& other) noexcept;
    FontFace& operator=(FontFace&&) = delete;
};

// Shared by the cache importer and the renderer. A cache generation can
// change while raster faces and their private atlases remain live.
struct FontSurfaces {
    std::unordered_map<std::string, std::shared_ptr<GlyphPageIndex>> index;
    std::unordered_map<std::uint32_t, std::shared_ptr<const TextureRef>> pages;
    FontSurfaces() = default;
    FontSurfaces(const FontSurfaces&) = delete;
    FontSurfaces& operator=(const FontSurfaces&) = delete;
    void bindPages(FontFace& face) const;
    std::uint64_t atlasBytes = 0; // Live writable GPU pages only.
};
bool uploadFontTexture(const std::uint8_t* rgba, int w, int h, TextureRef& out);
struct FontRenderer;

float displayDegrees(float degrees);

struct GlyphPose {
    float x = 0, y = 0, alpha = 1, sx = 1, sy = 1, degrees = 0;
};

class GlyphEffect {
    using Setter = std::function<void(GlyphPose&, double)>;
    Setter setter_;
    std::string property_;
public:
    bool bind(std::string key);
    const std::string& property() const { return property_; }
    void apply(GlyphPose& pose, double delta) const { setter_(pose, delta); }
    double durationMs = 0, intervalMs = 0, difference = 0;
    Ease easing = Ease::linear;
    double randomDelayMs = 0; // legacy slot field; a nonzero value selects shuffled ordinals
    bool entire = false; // one clock per word, character block or annotated span
};

// Independent streams: a ruby character is not another step in the body.
struct TextOrder {
    // Grow in blocks; a long dispatch must not relocate earlier ordinals.
    std::deque<std::uint32_t> body, blocks;
    std::deque<float> ruby;
};

struct TextLayoutLine;
struct TextPosition {
    std::size_t glyph = 0, ruby = 0;
};

// A dispatch freezes character ordinals (base then ruby for each block).
// Neither the animation's body queue nor hard breaks consume ruby steps.
struct TextRun {
    std::size_t first = 0, end = 0;
    std::uint64_t queuedFrame = 0;
    std::optional<double> startMs;
    double durationMs = 0;
    bool leaving = false;
    std::vector<GlyphEffect> effects;
    TextOrder ordered, shuffled;
    // Frozen block starts, so a subsequent reflow cannot renumber a live run.
    std::vector<TextPosition> starts;
    double delay(const GlyphEffect&, std::size_t glyph, std::size_t rubyIndex = 0, bool ruby = false) const;
    void prepare(const std::vector<TextLayoutLine>& lines, std::mt19937& random);
};

struct IndentRules {
    // Keep the closing token's exact UTF-8 bytes for matching during reflow.
    std::unordered_map<std::uint32_t, std::string> pairs;
    std::int32_t range = 0; // zero means unlimited; otherwise one-based, including the opener
    bool logicalRange = false, nest = false;
};

// A conditional break inspects the history layer, which may omit live text.
enum class HistoryBreak { none, always, ifOccupied };
struct HistoryRun {
    std::string text, ruby;
    Fields font;
    HistoryBreak lineBreak = HistoryBreak::none;
};
// Only a voice request can become a playback link. History never holds
// a callable or an arbitrary script operation.
struct VoiceCue {
    Fields args;
    std::int32_t line;
};
struct EndVoice {};
using HistoryItem = std::variant<HistoryRun, VoiceCue, EndVoice>;
// Local inclusive endpoints, translated to the page origin at capture.
struct PageBounds {
    float right = 0, bottom = 0;
};
struct HistoryPage {
    static constexpr std::size_t limit = 1024 * 1024;
    std::vector<HistoryItem> runs;
    PageBounds bounds;
    float offset = 0; // assigned by the backlog layout, not saved
    std::string annotation;
    std::size_t bytes = 0;
    bool setAnnotation(std::string value);
    bool append(const std::string& text, const std::string& ruby, const Fields& font,
                bool continueRuby = false, HistoryBreak lineBreak = HistoryBreak::none);
    bool appendVoice(VoiceCue cue);
    bool endVoice();
private:
    bool charge(std::size_t amount);
    bool chargeRecord(const Fields& fields);
    void invalidate();
};

struct PunctuationRules {
    std::unordered_set<std::uint32_t> head, foot;
    PunctuationRules(std::string_view head, std::string_view foot);
};

// Script spacing is measured in layer pixels, not in font or atlas units.
struct TextSpacing {
    float body = 0, ruby = 0;
    float top = 0, middle = 0, bottom = 0;
    int rubySize = 8, rubyShadow = 0, rubyOutline = 0;
    bool operator==(const TextSpacing& other) const {
        return body == other.body && ruby == other.ruby && top == other.top &&
               middle == other.middle && bottom == other.bottom && rubySize == other.rubySize &&
               rubyShadow == other.rubyShadow && rubyOutline == other.rubyOutline;
    }
    int rubyPadding() const { return rubyShadow + 2 * rubyOutline; }
    // Even a plain run reserves its font's reading row. Negative spacing
    // reduces the reservation; it is not a deduction from bare glyph ink.
    float bodyTop() const { return middle + (top + rubySize + rubyPadding()); }
};

struct TextEntry {
    // Keep commands at the print boundary: a later layout pass replays them
    // without changing the pairs or offsets of previously printed text.
    std::shared_ptr<const IndentRules> indentRules;
    std::int32_t unindent = 0;
    std::shared_ptr<const PunctuationRules> punctuation;
    bool hanging = true;
    std::string text;
    std::string ruby;          // \u e.g. "base\u04+ruby\u05"
    std::string link;
    // Freeze the raster and decoration when a print is appended. A layer
    // may outlive the font stack, and reflow may split this entry.
    std::string faceKey;
    TextSpacing spacing;
    int shadow = 0, outline = 0;
    int bodyPadding() const { return std::abs(shadow) + 2 * outline; }
    float height(float size) const { return spacing.bottom + (spacing.bodyTop() + size + bodyPadding()); }
    std::uint32_t shadowColor = 0, outlineColor = 0;
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
};

struct Layer;
// Canvas from local space, including the entire ancestor chain. Keep the
// two columns independent: a rotated child of a stretched layer can shear.
struct LayerTransform {
    float xx = 1, xy = 0, tx = 0;
    float yx = 0, yy = 1, ty = 0;
    void append(const Layer& layer);
    void append(const GlyphPose& pose, float ax = 0, float ay = 0, bool flipH = false, bool flipV = false);
    void project(float& x, float& y) const;
    bool unproject(float& x, float& y) const;
    void project(std::vector<Vertex>& verts) const;
};

// Half-open edges in stage pixels. Unlike history contours these must
// contain the actual painted quads, including bearings and decoration.
struct PassBounds {
    float left = 0, top = 0, right = 0, bottom = 0;
    bool empty = true, full = false;
    void include(float x, float y);
    void include(const LayerTransform& matrix, float x, float y, float w, float h);
    void merge(const PassBounds& child);
};

// Renderer-only state, copied by value along with the shaped text. A
// capture can prepare a pose, but only a successful presentation retires
// its changes. Never cache a live glyph's atlas coordinates here.
struct TextDamage {
    enum : unsigned { matrix = 1, opacity = 2, basis = 4, surface = 8 };
    unsigned pending = 0, consumed = 0;
    void mark(unsigned bits) { pending |= bits; consumed &= ~bits; }
    void use() { consumed = pending; }
    void acknowledge() { pending &= ~consumed; consumed = 0; }
};

struct TextPlacement {
    GlyphPose pose;
    LayerTransform world;
    float alpha = 1;
    TextDamage damage{TextDamage::matrix | TextDamage::opacity};
    void sample(const GlyphPose& next);
    void compose(const LayerTransform& parent, float opacity, unsigned inherited);
};

// A layer snapshot owns its lines, blocks and both rows of cells by value.
// Share only immutable restored glyphs. A live raster atlas can roll over
// between draws, so its rectangles must never be retained here.
struct TextCharacter {
    TextCharacter(std::uint32_t cp, float offset, float advance)
        : codepoint(cp), x(offset), width(advance) {}
    std::uint32_t codepoint;
    float x, width;
    std::shared_ptr<const CachedGlyph> cached;
    mutable TextPlacement display;
    mutable TextDamage ink{TextDamage::surface}, alternate;
    // Local raster bearings and extent survive eviction, unlike atlas UVs.
    struct InkBox { float x, y, width, height; bool composed = false; };
    mutable InkBox inkBox{};
    mutable float linkStrength = 0, displayedStrength = 0;

    unsigned changes() const;
    void acknowledge() const;
};

struct TextBlock : TextEntry {
    explicit TextBlock(const TextEntry& source) : TextEntry(source) {}
    bool keepWithNext = false;
    float advance = 0, rowHeight = 0, blockHeight = 0, baseline = 0;
    float bodyGap = 0, rubyGap = 0;
    float rubyScale() const { return rowHeight > 0 ? spacing.rubySize / rowHeight : 0.f; }
    std::size_t firstCharacter = 0;
    std::vector<TextCharacter> body, annotation;
    mutable TextPlacement display;
    mutable float pivotX = 0, pivotY = 0;
    void includeLogicalBounds(PassBounds& bounds) const;
    unsigned changes() const;
    void acknowledge() const;
};

struct TextBlockPosition {
    float left, top;
};

struct TextCursor {
    float x, gap, bottom;
    // Keep the addition order used by the layout pass, including negative gaps.
    void advance(float width) { x += gap + width; }
    TextBlockPosition place(const TextBlock& block) {
        const TextBlockPosition result{x, bottom - block.blockHeight};
        advance(block.advance);
        return result;
    }
};

struct TextLayoutLine {
    std::vector<TextBlock> entries;
    float width = 0.0f, indent = 0.0f;
    float top = 0, height = 0;
    bool hasIndent = false;
    mutable TextDamage damage{TextDamage::matrix};
    mutable float start = 0, gap = 0;
    unsigned changes() const;
    void acknowledge() const;

    TextCursor cursor(const std::string& alignment, float available) const {
        const float room = available - width;
        const auto blocks = entries.size() + std::size_t(hasIndent);
        TextCursor pen{0, 0, top + height};
        if (alignment == "center") pen.x = room * .5f;
        else if (alignment == "right") pen.x = room;
        else if (alignment == "equalize" && blocks > 1) pen.gap = room / float(blocks - 1);
        // Continuation lines have an empty first block of the indent width.
        if (hasIndent) pen.advance(indent);
        return pen;
    }
};

// The script spelling is retained for events. Aliases address the same
// track, but percentage and factor inputs use different units on that track.
struct TweenBinding {
    enum class Track { invalid, x, y, width, height, alpha, rotation, scaleX, scaleY,
                       scale, anchorX, anchorY, order, visible };
    Track track = Track::invalid;
    bool percent = false;
    static TweenBinding resolve(const std::string& name);
    double read(const Layer& layer) const;
    void write(Layer& layer, double value) const;
};

struct Tween {
    explicit Tween(std::string name) : property(std::move(name)), binding(TweenBinding::resolve(property)) {}
    std::string id;
    std::string layer;
    std::string property;
    TweenBinding binding;
    bool sampleOnStart = false;
    double from = 0.0, to = 0.0;
    // Keep the dispatch time for track replacement and sequence scheduling.
    double startMs = 0.0, durationMs = 0.0, delayMs = 0.0;
    struct ScriptClock {
        std::uint64_t queuedFrame;
        std::optional<double> firstUpdateMs;
        std::weak_ptr<Layer> departingTarget;
    };
    std::optional<ScriptClock> scriptClock;
    Ease ease = Ease::outQuad;
    int loop = 0;               // 0 once, -1 forever, n finite repeats
    bool yoyo = false;
    bool active = true;
    bool removeOnFinish = true;
    bool notifyOnFinish = true;
    std::string callback;
    Fields args;                // original lytween arguments for completion event
    bool eraseLayer = false;
    // Appended wave-1 coverage fields (defaults keep existing behaviour).
    double randomDelayMs = 0.0; // lytween randomdelay (0x3516)
    double loopDelayMs = 0.0;   // lytween loopdelay (0x3516)
    double gray = 0.0;          // lytween gray write (0x3516)
    bool hasGray = false;
};

// Key ownership is observable: the last image lease enters the idle FIFO.
// A general ordered container does not guarantee the required teardown order.
class FrameTimeline {
public:
    using Frame = std::shared_ptr<const Layer>;
    struct Key {
        std::uint32_t time;
        Frame frame; // null is a loop/end boundary, never a drawable
        Key* parent;
        std::unique_ptr<Key> child[2];
        bool red = true;
        Key(std::uint32_t at, Frame value, Key* up)
            : time(at), frame(std::move(value)), parent(up) {}
        ~Key();
        const Key* next() const;
    };

    bool empty() const { return !root_; }
    std::size_t size() const { return count_; }
    const Key* find(std::uint32_t time) const;
    const Key* atOrBefore(std::uint32_t time) const;
    std::optional<std::uint32_t> endAfter(std::uint32_t time) const;
    void assign(std::uint32_t time, Frame frame);

private:
    void rotate(Key* pivot, bool promoteRight);
    void rebalance(Key* key);
    std::unique_ptr<Key> root_;
    // Only times, not leases. Seeking over a long pause must still stop
    // at the first null entry, even if the script edited earlier keys.
    std::set<std::uint32_t> ends_;
    std::size_t count_ = 0;
};

struct Animation {
    FrameTimeline keys;
    std::uint32_t epoch = 0, displayedAt = 0;
    std::optional<std::uint32_t> stoppedAt;
    bool waiting() const;
    const FrameTimeline::Key* advance(std::uint32_t now);
    std::string layer;
    std::vector<std::string> frames;   // resource paths; empty => flipbook sheet
    std::string sheet;                  // image path used when frames empty
    ImageLease sheetImage;
    int frameW = 0, frameH = 0, frameCount = 0;
    double frameMs = 100.0;
    double startMs = 0.0;
    int loop = -1;
    int current = 0;
    double lastAdvanceMs = 0.0;
    bool active = true;
    bool pingPong = false;
    bool reversed = false;
};

struct ClickHandler {
    std::string layer;
    std::string source = "lyevent";
    std::string handler;         // calllua/command/event/system
    std::string function;        // Lua function name for calllua
    std::string argument;        // raw argument string passed to handler
    std::string type = "click"; // click, rollover, rollout, dragin, drag, dragout, wheel, key
    bool onEnter = false;        // false=click, true=hover/mouseover (legacy)
    bool once = false;
    bool enabled = true;
    Fields args;                 // complete original lyevent command arguments
};

struct DragOrigin {
    float startX, startY, originX, originY;
    std::uint64_t pending = 0;
};

struct DragArea {
    float left = 0, top = 0, right = 0, bottom = 0;
    bool bounded() const { return left || top || right || bottom; }
};

struct ShaderConstant {
    std::string name;
    std::vector<float> data;
};

struct ShaderSurface {
    std::string uniform;
    std::string layer;
};

struct TextLink {
    struct Ink { std::uint32_t body, shadow, outline; };
    std::variant<Fields, VoiceCue> action;
    std::optional<Ink> hoverInk;
    // All characters of one action receive the same enter/leave edges.
    // A colour replacement has no clock; a white surface can outlive hover.
    struct Pulse {
        double startMs;
        bool returning = false, stopping = false;
        std::optional<float> sample(double nowMs);
    };
    std::optional<Pulse> pulse;
    float highlight = 0;
    bool enabled = true;
    void setEnabled(bool value);
    void updateHover(bool wasInside, bool inside, double nowMs);
};

// Page clones share an immutable command history until a property changes.
struct ImageDeclarations {
    // Copies share the creation identity, even after a rename or a property
    // change. Recreating the same path from the same cached file does not.
    struct Origin {};
    std::shared_ptr<const Origin> origin = std::make_shared<Origin>();
    std::vector<Command> commands;
    std::size_t bytes = 0;
};

// Only the shaped lines and their paint state survive a page change.
// In particular a retiring page owns no layer, input queue or predecessor.
struct SceneState;
struct TextPage {
    std::vector<TextLayoutLine> layout;
    std::vector<TextRun> textRuns;
    double textFinishMs = 0;
    bool pendingTextClock() const { return !textRuns.empty() && !textRuns.back().startMs; }
    bool textFinished(double now) const { return !pendingTextClock() && now >= textFinishMs; }
    void startTextClocks(std::uint64_t frame, double now);
    std::string hoveredLink;
    std::unordered_map<std::string, TextLink> links;
    mutable LayerTransform parentTransform;
    mutable float parentAlpha = 1;
    mutable TextDamage damage{TextDamage::matrix | TextDamage::opacity};
    unsigned changes() const;
    void acknowledge() const;
    void releaseLinks() noexcept;
    bool hasDrawableCells() const;
    void paint(SceneState& state, BlendMode blend) const;
};

struct DepartingText : TextPage {
    DepartingText(TextPage&& page, const std::string& align, float width)
        : TextPage(std::move(page)), alignment(align), blockWidth(width) {}
    std::string alignment;
    float blockWidth;
};

struct Layer : TextPage {
    std::shared_ptr<ImageDeclarations> declarations;
    std::string id;
    LayerKind kind = LayerKind::image;
    std::string file;
    ImageLease image, maskImage;
    std::uint64_t splitImageRevision = 0;
    mutable ImageLease shaderImage;
    void setImage(ImageLease next) {
        splitImageRevision = 0;
        image = std::move(next);
        maskImage.reset();
    }
    void adoptPixelEdit(ImageLease next) {
        // Detaching a file surface replaces its binding. Further edits to
        // that private surface keep any mask attached since the first edit.
        if (image && image->privatePixels) image = std::move(next);
        else setImage(std::move(next));
    }
    // A rejected replacement does not detach the last accepted mask.
    bool setMask(ImageLease next) {
        if (next) {
            if (!next->monochrome) return false;
            if (image) {
                if (image->monochrome || image->width != next->width || image->height != next->height)
                    return false;
            } else if (kind != LayerKind::color || originW != next->width || originH != next->height) {
                return false;
            }
        }
        maskImage = std::move(next);
        return true;
    }
    std::string text;
    std::string ruby;
    std::string fontFamily;
    std::string alignment;
    int shadow = 0, outline = 0;
    std::uint32_t shadowColor = 0, outlineColor = 0;
    float fontSize = 24.0f;
    TextSpacing spacing;
    bool fontBold = false;
    std::uint8_t colorR = 255, colorG = 255, colorB = 255, colorA = 255;
    // colormultiply is a full script integer, independent of vertex opacity.
    std::uint8_t tintHigh = 0;
    float x = 0, y = 0, w = 0, h = 0;
    float originW = 0, originH = 0;
    // Zero asks for the current drawable extent. A pixel crop is a drawable
    // in its own right, not the full source sheet or a normalized UV region.
    // A one-pixel cell is not the normalized [0,1] texture rectangle.
    bool pixelCrop() const { return uvW > 0 && uvH > 0; }
    void setCrop(float left, float top, float width, float height) {
        uvX = left; uvY = top; uvW = width; uvH = height;
    }
    void clearCrop() { setCrop(0, 0, 0, 0); }
    // Only animation containers own frames; the frames are ordinary image
    // layers. Their transforms and textures are independent of the parent.
    std::shared_ptr<const Layer> firstFrame, displayFrame;
    // Reference geometry samples the crop (per axis) or texture, even when
    // the drawn quad is resized. Sequences measure key zero, not the cursor.
    float sourceWidth() const {
        if (kind == LayerKind::sequence) return firstFrame ? firstFrame->sourceWidth() : 0.f;
        return uvW != 0 ? uvW : image ? float(image->width) : originW;
    }
    float sourceHeight() const {
        if (kind == LayerKind::sequence) return firstFrame ? firstFrame->sourceHeight() : 0.f;
        return uvH != 0 ? uvH : image ? float(image->height) : originH;
    }
    float width() const { return kind != LayerKind::sequence && w != 0 ? w : sourceWidth(); }
    float height() const { return kind != LayerKind::sequence && h != 0 ? h : sourceHeight(); }
    // Inclusive edges delegate in frame-local coordinates, not scene space.
    float right() const {
        if (kind == LayerKind::sequence) return firstFrame ? firstFrame->right() : x;
        if (kind == LayerKind::image) return image ? x + sourceWidth() - 1.f : 0.f;
        return x + width() - 1.f;
    }
    float bottom() const {
        if (kind == LayerKind::sequence) return firstFrame ? firstFrame->bottom() : y;
        if (kind == LayerKind::image) return image ? y + sourceHeight() - 1.f : 0.f;
        return y + height() - 1.f;
    }
    float alpha = 255.0f;       // 0..255
    float configuredAlpha = 255.0f; // restore target; implicit fades only change live alpha
    float rotationDegrees = 0.0f;  // signed remainder after removing whole turns
    float scaleX = 1.0f, scaleY = 1.0f;
    float anchorX = 0.0f, anchorY = 0.0f;   // local pixels, independent of frame size
    float uvX = 0.0f, uvY = 0.0f, uvW = 0.0f, uvH = 0.0f;
    float clipX = 0.0f, clipY = 0.0f, clipW = 0.0f, clipH = 0.0f;
    bool hasClip = false;
    bool flipH = false, flipV = false;
    bool negative = false, grayscale = false, draggable = false;
    DragArea dragArea;
    std::uint32_t clickableThreshold = 0;
    bool visible = true;
    // Reversal is independent of scale. Nonpositive scale suppresses the
    // entire display branch, including its own plane and hit surface.
    bool displayable() const { return visible && alpha > 0 && scaleX > 0 && scaleY > 0; }
    // Capture belongs to the object, not its reusable script name.
    bool pointerInside = false;
    std::optional<DragOrigin> drag;
    int z = 0;
    int insertOrder = 0;
    BlendMode blend = BlendMode::normal;
    std::string shader;
    std::string shaderTexture;
    std::vector<ShaderSurface> shaderSurfaces;
    std::vector<ShaderConstant> shaderConstants;
    bool intermediate = false;
    int intermediateMode = 2;
    std::shared_ptr<const PunctuationRules> punctuation;
    bool hanging = true;
    std::string wordParts;
    std::shared_ptr<const IndentRules> indentRules;
    std::int32_t pendingUnindent = 0;
    std::size_t indentDepth = 0;
    float lineWidth = 0;
    float wrapWidth = 0;
    bool fitTextWidth = true, fitTextHeight = true;
    std::pair<float, float> markerAnchor(float markerWidth) const;
    std::size_t characterCount = 0;
    bool continueRuby = false;
    std::shared_ptr<DepartingText> departingPage;
    float textWidth() const { return w > 0 ? w : originW; }
    bool textBusy() const { return !textRuns.empty() || departingPage != nullptr; }
    std::optional<std::size_t> pendingPrint;
    bool hideWhenDone = false;
    std::string openLink;
    Fields editAction;
    void beginLink(std::string key, const Command& command);
    bool beginVoiceLink(std::string key, VoiceCue cue);
    void discardVoiceLinks();
    void enableLinks(bool enabled);
    std::vector<TextEntry> richText;
    std::vector<ClickHandler> handlers;
    std::string group;
    std::string parent;
    float localX = 0.0f, localY = 0.0f;
    int repeatMode = 0;          // 0 once, 1 repeat, 2 pingpong (flipbook)
    std::string surfaceId;
    std::string transition;
};

struct DrawProgram {
    unsigned program = 0;
    int aPos = -1, aUv = -1, aColor = -1;
    int uScreen = -1, uScreenH = -1, uTex = -1, uAlpha = -1, uMode = -1;
    int uNegative = -1, uGrayscale = -1;
    int uMask = -1, uMaskMode = -1, uMaskUScale = -1, uTopDown = -1;
    int uClipSpace = -1;
    std::unordered_map<std::string, int> uniforms;
};

struct Surface {
    std::string id;
    int width = 0, height = 0;
    unsigned fbo = 0, texture = 0;
    bool dirty = true;
    TextureRef sampled;
    void releaseTarget();
};

class LayerPage;
struct Transition {
    std::shared_ptr<LayerPage> movingSource;
    std::string kind = "fade";   // fade, crossfade, wipe, color, slide, curtain, blinds
    std::string file;            // optional rule/mask image
    ImageLease ruleImage;
    double startMs = 0.0, durationMs = 300.0;
    double sampledProgress = 0.0; // Keep full precision until rule levels are quantized.
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    int direction = 0;           // 0 left->right, 1 top->bottom, 2 reverse
    bool active = false;
    int ruleVague = 0;
    bool pendingTweenClock = false;
    bool fromTransparent = true;

    bool usesTweenClock() const { return kind == "rule" || kind == "crossfade"; }
    double tweenProgress(double monotonicMs) const noexcept;
};

// Path identity is independent of display priority and transform parents.
// Dotted numeric components compare modulo 2^32, not by spelling.
struct LayerPathHash {
    std::size_t operator()(std::string_view path) const noexcept;
};
struct LayerPathEqual {
    bool operator()(std::string_view a, std::string_view b) const noexcept;
};

// A page owns an ordered list of drawables. The path index changes only
// when names or order change; editing a property need not rebuild it.
class LayerPage {
    friend class LayerSet;
    using Index = std::unordered_map<std::string, std::size_t, LayerPathHash, LayerPathEqual>;
    std::shared_ptr<Index> paths = std::make_shared<Index>();
    std::vector<std::shared_ptr<Layer>> slots;
    Layer& edit(std::size_t i);
    std::size_t ensureIndex(const std::string& id, int& serial);
public:
    // Only a private working page (including a staged restore) is writable.
    Layer& ensure(const std::string& id, int& serial) { return edit(ensureIndex(id, serial)); }
    void restoreImage(Layer&& image, int& serial);
    std::string resolvePath(std::string id) const;
    std::size_t size() const { return slots.size(); }
    const Layer& operator[](std::size_t i) const { return *slots[i]; }
    const Layer* find(const std::string& id) const;
    // A root or a missing parent has index size(). A local walk does
    // not rearrange the page or change the selection of an outer visit.
    std::size_t parentIndex(std::size_t i) const;
    struct Entry { std::size_t slot, depth; };
    std::vector<Entry> order(const Layer* root = nullptr) const;
};

enum class RenderPurpose { present, capture, transitionSource, ruleSource, fadeSource };

class LayerSet {
    std::shared_ptr<LayerPage> displayed = std::make_shared<LayerPage>();
    std::shared_ptr<LayerPage> pending;
    bool flipped = false;
    // A property setter splits attributes once per working page, even
    // for a newly declared layer that has not appeared on screen yet.
    std::uint64_t revision = 1;
    const LayerPage* selected = nullptr;
    LayerPage& writePage();
public:
    const LayerPage& current() const { return *(pending ? pending : displayed); }
    const LayerPage& view() const { return selected ? *selected : current(); }
    const Layer& operator[](std::size_t i) const { return current()[i]; }
    std::size_t size() const { return current().size(); }
    Layer& edit(std::size_t i);
    Layer* findForEdit(const std::string& id);
    Layer& replaceEditedSurface(const std::string& id, ImageLease next);
    Layer& ensure(const std::string& id, int& serial) { return writePage().ensure(id, serial); }
    void rebuildPaths();
    void noteImageProperties(Layer& layer) {
        if (layer.declarations && layer.image && !layer.image->privatePixels)
            layer.splitImageRevision = revision;
    }
    void removeTree(const std::string& id, ImageCache& images);
    std::shared_ptr<LayerPage> stageWithoutImages() const;
    void replaceWorking(std::shared_ptr<LayerPage> page) { pending = std::move(page); }
    bool flip();
    bool hasUnpresentedFlip() const { return flipped; }
    std::shared_ptr<LayerPage> retainMovingSource(std::vector<Tween>& tweens) const;
    void sort();
    // Terminal operation: all visits have ended and no further page reads are valid.
    void releaseForShutdown() noexcept;

    // Pin the selected page across nested effects and resource reads.
    // Temporary visits (including captures) never publish a frame.
    class Visit {
        LayerSet& owner;
        const LayerPage* previous;
        std::shared_ptr<LayerPage> page;
    public:
        explicit Visit(LayerSet& layers, RenderPurpose purpose = RenderPurpose::present);
        Visit(LayerSet& layers, std::shared_ptr<LayerPage> source);
        Visit(const Visit&) = delete;
        Visit& operator=(const Visit&) = delete;
        ~Visit();
        void publish();
    };
};

struct InteractionState;
struct PresentedPage;
struct SceneState {
    explicit SceneState(std::uint64_t budget) : images(budget) {}
    void flipPage();
    // Destroy the cache after all owners (including explicit bindings).
    ImageCache images;
    std::unordered_multimap<std::string, ImageLease> bindings;
    std::shared_ptr<InteractionState> interaction;
    std::optional<PointerFrame> linkPointer;
    std::uint64_t dragSerial = 0;
    Host* host = nullptr;
    // Layer views of the first and displayed keys must die before the trees.
    std::vector<Animation> animations;
    LayerSet layers;
    std::vector<Tween> tweens;
    std::shared_ptr<FontSurfaces> fontSurfaces = std::make_shared<FontSurfaces>();
    std::shared_ptr<FontRenderer> fontRenderer;
    std::unordered_map<std::string, FontFace> fonts;
    std::unordered_map<std::string, Surface> surfaces;
    std::unordered_map<std::string, DrawProgram> shaders;
    // A logical-size root separate from the pool of nested effects. Retain
    // it after presenting so screenshot commands can read logical pixels.
    Surface stage;
    // Ordinary pages keep their ordered draws and resolved groups. Build a
    // logical history texture only if a consumer actually samples one.
    std::shared_ptr<PresentedPage> presentedPage;
    // During a reveal the stage belongs to the incoming layers. Its passes
    // must not replace the outgoing page before the reveal is complete.
    std::shared_ptr<PresentedPage> incomingPage;
    TextureRef letterbox;
    // A rule can expose the previous frame's direct window draws. The
    // logical history remains separate for layer shaders and captures.
    Surface windowHistory;
    // Sampled targets store logical row zero at v=0. The window and
    // glReadPixels capture keep GL's lower-left origin.
    bool topDownTarget = false;
    // Direct front layers use physical window coordinates. Page resolves,
    // history and screenshots continue to submit logical coordinates.
    bool projectToWindow = false;
    std::vector<Surface> passes;
    std::string drawError;
    const Layer* activeLayer = nullptr;
    std::vector<std::string> fontStack;
    // The compositor owns one native-size rule across tweens. Its active
    // transition shares the same lease; no second cache lookup or bind.
    ImageLease fullSizeRule;
    Transition transition;
    std::unordered_map<std::string, std::string> layerDefaults;
    double timeMs = 0.0;
    double textTimeMs() const;
    int frameNumber = 0;
    float shakeX = 0.0f, shakeY = 0.0f;
    double shakeUntilMs = 0.0, shakeAmp = 0.0;
    std::string defaultFont;
    std::string messageFont;
    std::string systemFont;
    std::string captureGroup;
    Bytes screenshot;
    int screenshotWidth = 0, screenshotHeight = 0;
    unsigned historyTexture = 0, transitionProgram = 0;
    int historyW = 0, historyH = 0;
    bool historyTopDown = false;
    unsigned whiteTexture = 0;
    DrawProgram standard, plain;
    unsigned plainVao = 0, positionBuffer = 0, uvBuffer = 0;
    unsigned vbo = 0, ibo = 0;
    unsigned maskTexture = 0;
    float maskUScale = 1.f;
    bool screenMask = false;
    // Only the permanent white fallback on texture unit 1 can be reused.
    bool whiteMaskBound = false;
    // Present only while framebuffer zero has the full physical viewport.
    std::optional<std::pair<int, int>> windowTargetSize;
    bool glReady = false;
    bool warnedFramebuffer = false;
};

// Shared helpers implemented in scene_impl.cpp and consumed by the rest.
std::string lowerAscii(const std::string& value);
std::string trimAscii(const std::string& value);
bool parseFloat(const std::string& text, float& out);
bool parseDouble(const std::string& text, double& out);
bool parseIntStrict(const std::string& text, int& out);
Fields describeLayer(const Layer& layer);
void applyDragArea(Layer& layer, const Command& cmd);
void applyLayerCrop(Layer& layer, const Command& cmd);
bool parseBool(const std::string& text, bool fallback = false);
std::uint8_t parseAlphaByte(const std::string& text, std::uint8_t fallback);
std::uint8_t parseColorComponent(const std::string& text, std::uint8_t fallback);
std::string pathWithDirectory(const std::string& base, const std::string& leaf);
std::string normalizeResourcePath(const std::string& path);

std::vector<std::string> splitUtf8(const std::string& text);
std::uint32_t decodeUtf8(const char*& p, const char* end);
Reply loadShader(SceneState&, const Command&);
bool compileDrawProgram(DrawProgram&, const char* fragment, std::string& error);
bool bindEffect(SceneState&, const Layer&, DrawProgram&);
Reply takeScreenshot(SceneState& state);
Reply saveScreenshot(SceneState& state, const Command& command);
Reply saveLayer(SceneState& state, const Command& command);
Reply dispatchTextLinks(SceneState& state, const Frame& frame);
bool hitLinkBlock(const Layer& layer, const TextBlock& part, TextBlockPosition block,
                  double nowMs, float x, float y);
bool inputBlocked(const SceneState&, float x, float y);
std::string stripMarkup(const std::string& text);

Transition parseTransition(const std::string& kind, double nowMs);
void parseLytweenExtraFields(const Fields& args, Tween& tween);
double parseScetweenRandomDelay(const Fields& args);
bool scheduleUniqueFloatTween(std::vector<Tween>& tweens, Tween tween);
Layer* findLayer(SceneState& state, const std::string& id);
const Layer* findLayerConst(const SceneState& state, const std::string& id);
std::string resolveLayerPath(const SceneState& state, std::string id);
void sortLayers(SceneState& state);
void invalidateImage(SceneState& state, const std::string& key);
bool loadImageTexture(SceneState& state, const std::string& file, ImageLease& out, std::string& error);
bool prepareStage(SceneState& state);
bool ensureInit(SceneState& state);
void shutdownGl(SceneState& state);
void drawBoundQuad();
void drawTriangles(SceneState& state, const std::vector<Vertex>& verts, unsigned texture, BlendMode blend, float alphaMul);
// Vertices already include the viewport transform of the active render target.
void drawTargetTriangles(SceneState& state, const std::vector<Vertex>& verts, unsigned texture, BlendMode blend,
                         float alphaMul);
std::vector<Vertex> makeQuad(float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                             float r, float g, float b, float a, float rotation, float anchorX, float anchorY,
                             float scaleX, float scaleY, float flipX, float flipY);
void startDrag(SceneState& state, Layer& layer, float x, float y, std::vector<Event>& actions);
std::vector<Event> routePointer(SceneState& state, const Event& input);
std::vector<Event> sampleLayers(SceneState& state, const PointerFrame& pointer);
void dispatchInputEvents(SceneState& state, const Frame& frame);
void issueEvent(SceneState& state, const std::string& name, const Fields& args);
struct InheritedLayer {
    LayerTransform transform;
    float alpha = 1.0f;
    bool visible = true;
    const Layer* maskOwner = nullptr;
};
InheritedLayer resolveInheritedLayer(const SceneState& state, const Layer& layer);
bool pointInLayer(const Layer& layer, LayerTransform parent, float x, float y);
float easeValue(Ease ease, double t);
void applyTweens(SceneState& state, const Frame& frame, std::vector<std::string>& deletedLayers);
Reply applyAnimations(SceneState& state, double nowMs);
void killTweens(SceneState& state, const std::string& layer, std::optional<TweenBinding::Track> track);
std::string transitionName(const std::string& kind);
std::string rasterKey(const std::string& family, float pixelHeight, bool bold);
Reply layoutText(SceneState& state, Layer& layer, float maxWidth);
Reply reflowTextLayers(SceneState& state);
std::optional<PageBounds> measurePage(SceneState& state, const std::string& id);
bool textureTransferSucceeded();
bool uploadTexture(const std::uint8_t* rgba, int width, int height, TextureRef& out, bool repeat);
enum class ImagePadding { extendEdge, transparent };
bool uploadImageTexture(const std::uint8_t* rgba, int width, int height, TextureRef& out,
                        ImagePadding edge = ImagePadding::extendEdge);
std::string cacheFontKey(const std::string& family, int size);
Reply restoreFontCache(SceneState& state, std::string path);
bool ensureFont(SceneState& state, const std::string& name, float pixelHeight, bool bold, std::string& error);
// Borrow the page pinned by the scene visit. Late layout has no persistent
// owner; keep that copy alive until the last paint of this submission.
struct TextSubmission {
    const TextPage* departing = nullptr;
    const Layer* current = nullptr;
    std::unique_ptr<Layer> reflow;
    void prepare(SceneState& state, const Layer& layer, float alpha, LayerTransform parent);
    void collect(PassBounds& bounds) const;
    void paint(SceneState& state, BlendMode blend) const;
};
void parseTextMarkup(Layer& layer);
Reply renderMovie(SceneState& state, const MovieFrame& movie);
void renderScene(SceneState& state, RenderPurpose purpose = RenderPurpose::present);

} // namespace artemis::scene
