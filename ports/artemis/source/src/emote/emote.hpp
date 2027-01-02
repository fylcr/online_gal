#pragma once

// Independent C++17 helpers for the E-mote / PSB subsystem.  The module is
// self-contained: it models the byte formats, PSB containers, mesh/DCT math,
// timeline updates and tag handlers without depending on the legacy runtime.
// Names live in artemis::emote so they cannot collide with other modules.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace artemis::emote {

using Bytes = std::vector<std::uint8_t>;
using FieldMap = std::map<std::string, std::string>;

inline std::uint16_t readBE16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((std::uint16_t(p[0]) << 8) | p[1]);
}
inline std::uint32_t readBE32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | p[3];
}
inline std::uint16_t readLE16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (std::uint16_t(p[1]) << 8));
}
inline std::uint32_t readLE32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
inline std::int16_t readBEI16(const std::uint8_t* p) {
    return static_cast<std::int16_t>(readBE16(p));
}
inline std::int16_t readLEI16(const std::uint8_t* p) {
    return static_cast<std::int16_t>(readLE16(p));
}
inline void appendBE16(Bytes& b, std::uint32_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v));
}
inline void appendBE32(Bytes& b, std::uint32_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 24));
    b.push_back(static_cast<std::uint8_t>(v >> 16));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v));
}
inline void appendLE16(Bytes& b, std::uint32_t v) {
    b.push_back(static_cast<std::uint8_t>(v));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
inline void appendLE32(Bytes& b, std::uint32_t v) {
    b.push_back(static_cast<std::uint8_t>(v));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v >> 16));
    b.push_back(static_cast<std::uint8_t>(v >> 24));
}

struct ByteCursor {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    bool ok = true;
    std::size_t remaining() const { return pos <= size ? size - pos : 0; }
    bool need(std::size_t n) {
        if (!ok || pos > size || n > size - pos) { ok = false; return false; }
        return true;
    }
    std::uint8_t u8() { if (!need(1)) return 0; return data[pos++]; }
    std::uint16_t be16() { if (!need(2)) return 0; auto v = readBE16(data + pos); pos += 2; return v; }
    std::uint32_t be32() { if (!need(4)) return 0; auto v = readBE32(data + pos); pos += 4; return v; }
    std::uint16_t le16() { if (!need(2)) return 0; auto v = readLE16(data + pos); pos += 2; return v; }
    std::uint32_t le32() { if (!need(4)) return 0; auto v = readLE32(data + pos); pos += 4; return v; }
    std::int16_t bei16() { return static_cast<std::int16_t>(be16()); }
    bool skip(std::size_t n) { if (!need(n)) return false; pos += n; return true; }
};

struct ByteWriter {
    Bytes out;
    void u8(std::uint8_t v) { out.push_back(v); }
    void be16(std::uint16_t v) { appendBE16(out, v); }
    void be32(std::uint32_t v) { appendBE32(out, v); }
    void le16(std::uint16_t v) { appendLE16(out, v); }
    void le32(std::uint32_t v) { appendLE32(out, v); }
    void bytes(const std::uint8_t* p, std::size_t n) { out.insert(out.end(), p, p + n); }
    void bytes(const Bytes& b) { out.insert(out.end(), b.begin(), b.end()); }
};

struct PsbHeader {
    std::uint16_t version = 0;
    std::uint32_t headerSize = 0;
    std::uint32_t tableOffset = 0;
    std::uint32_t recordCount = 0;
    std::uint32_t flags = 0;
};

enum class PsbResult : std::uint32_t {
    ok = 0,
    notFound = 6,
    badHeader = 35,
    badVersion = 38,
    invalidArg = 0x1b,
    error = 0x53,
    pending = 0x55,
};

struct PsbBlock {
    std::uint32_t id = 0;
    std::uint32_t magic = 0;
    std::uint16_t type = 0;
    std::uint16_t flags = 0;
    std::uint16_t subtype = 0;
    std::uint16_t reserved = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    Bytes data;
    bool loaded = false;
};

// 0x75736e63 ("unic" in little-endian storage) is the block magic checked by
// the cache lookup path.
constexpr std::uint32_t kUnicMagic = 1970170211u;

struct PsbObjectHeader {
    std::uint32_t id = 0;
    std::uint16_t type = 0;
    std::uint16_t flags = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
};

struct TextureSlot {
    std::uint32_t id = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint8_t format = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    Bytes pixels;
};

using ResourceLoader = std::function<bool(std::uint32_t, Bytes&)>;
using PendingCallback = std::function<bool(std::shared_ptr<struct EmoteObject>&)>;
using AsyncDone = std::function<void(std::uint32_t)>;
using ReadWriteCallback = std::function<bool(std::uint32_t, std::uint8_t*, std::size_t)>;

struct PsbContext {
    std::uint32_t status = 0;
    std::uint32_t error = 0;
    std::uint16_t version = 0;
    std::uint32_t field84 = 0;
    std::uint32_t field88 = 0;
    std::uint32_t frame = 0;
    std::vector<std::shared_ptr<PsbBlock>> blocks;
    std::unordered_map<std::uint32_t, std::shared_ptr<PsbBlock>> blockCache;
    std::vector<PsbObjectHeader> objectTable;
    std::vector<TextureSlot> textures;
    std::vector<std::unique_ptr<struct EmoteObject>> ownedObjects;
    std::vector<std::shared_ptr<struct EmoteObject>> pending;
    ResourceLoader resourceLoader;
    PendingCallback pendingCallback;
    AsyncDone done;
    bool destroying = false;
    std::uint32_t asyncState = 0;
};

struct Vertex8 {
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t z = 0;
    std::int16_t w = 0;
};
static_assert(sizeof(Vertex8) == 8, "vertex layout");

struct WeightedMeshInput {
    std::vector<std::int16_t> positions; // 3 int16 per vertex
    std::vector<std::uint8_t> weights;   // 4 bytes per vertex
    std::vector<std::uint16_t> indices;
    std::uint32_t vertexCount = 0;
};

struct MeshData {
    std::vector<Vertex8> vertices;
    std::vector<std::int16_t> coords; // 2 int16 per vertex
    std::vector<std::uint16_t> indices;
    std::vector<std::uint16_t> edges;
    std::vector<std::uint32_t> intervals;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct Matrix2D {
    float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, tx = 0.0f, ty = 0.0f;
};

struct RectF {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

struct TransformConfig {
    float position[2] = {0.0f, 0.0f};
    float scale[2] = {1.0f, 1.0f};
    float rotation = 0.0f;
    float anchor[2] = {0.0f, 0.0f};
    float bounds[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float q16[8] = {};
    std::uint8_t axisFlags = 0;
    std::uint32_t cacheKey = 0;
};

struct FrameRecord {
    std::uint32_t id = 0;
    std::uint32_t partStart = 0;
    std::uint32_t partCount = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
};

struct PartRecord {
    std::uint32_t id = 0;
    std::uint32_t meshId = 0;
    std::uint32_t textureId = 0;
    std::uint32_t frame = 0;
    std::uint16_t tileX = 0;
    std::uint16_t tileY = 0;
    std::uint16_t tilesU = 0;
    std::uint16_t tilesV = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    float transform[6] = {1, 0, 0, 0, 1, 0};
    float tint[4] = {1, 1, 1, 1};
    std::uint32_t flags = 0;
    std::vector<std::uint16_t> drawTiles;
};

struct FrameElement {
    std::uint32_t stage = 0;
    std::uint32_t index = 0;
    std::uint32_t total = 0;
    std::uint32_t state = 0;
    bool wait = false;
    std::function<bool(std::uint32_t&)> callback;
};

struct EmoteLayer {
    std::uint32_t id = 0;
    std::uint32_t fileId = 0;
    std::uint32_t mask = 0;
    std::uint32_t color = 0xffffffffu;
    int width = 0, height = 0;
    float left = 0.0f, alpha = 1.0f;
    float scale = 1.0f, rotate = 0.0f;
    int mode = 0;
    std::uint32_t filterMode = 0;
    std::uint32_t outline = 0;
    bool visible = true;
};

struct RenderObject {
    std::uint32_t id = 0;
    std::uint32_t textureId = 0;
    std::uint32_t meshId = 0;
    Matrix2D matrix;
    TransformConfig transform;
    RectF bounds;
    float width = 0.0f, height = 0.0f;
    float centerX = 0.0f, centerY = 0.0f;
    int frame = 0;
    bool visible = true;
    bool flipX = false;
    bool flipY = false;
    std::vector<PartRecord> preparedParts;
};

struct EmoteObject {
    std::uint32_t id = 0;
    std::uint32_t parentId = 0;
    std::uint32_t state = 0x12;
    std::uint32_t refCount = 1;
    std::uint32_t flags = 0;
    std::uint32_t owner = 0;
    std::uint32_t frameIndex = 0;
    float width = 0.0f, height = 0.0f;
    float x = 0.0f, y = 0.0f;
    float scaleX = 1.0f, scaleY = 1.0f;
    float rotation = 0.0f;
    float alpha = 1.0f;
    float centerX = 0.0f, centerY = 0.0f;
    float field70 = 0.0f;
    float bounds[4] = {0, 0, 0, 0};
    float q16[8] = {};
    bool visible = true;
    bool pending = false;
    bool hasUnic = false;
    std::string name;
    FieldMap properties;
    std::vector<PartRecord> parts;
    std::vector<FrameRecord> frames;
    std::vector<std::shared_ptr<EmoteObject>> children;
    std::vector<std::shared_ptr<EmoteObject>> linked;
    std::vector<std::uint32_t> pendingValues;
    std::vector<std::uint32_t> dynamicValues;
    std::vector<std::unique_ptr<EmoteLayer>> layers;
    MeshData mesh;
    TransformConfig transform;
    RenderObject render;
};

struct TextStyle {
    std::string fontFace;
    int fontSize = 24;
    int align = 0;
    int valign = 0;
    int weight = 0;
    int style = 0;
    int spacing = 0;
    int lineSpacing = 0;
    int indent = 0;
    int outlineSize = 0;
    std::uint32_t color = 0xffffffffu;
    std::uint32_t outlineColor = 0xff000000u;
    std::uint32_t shadowColor = 0;
    float scaleX = 1.0f, scaleY = 1.0f;
    std::uint32_t flags = 0;
    std::uint32_t parsedMask = 0;
};

struct TextLayer {
    TextStyle style;
    std::vector<std::string> lines;
    std::size_t elementIndex = 0;
    std::size_t elementCount = 0;
    double time = 0.0;
    bool active = true;
    std::vector<std::uint32_t> pending;
    std::function<bool(std::size_t)> updateCallback;
};

struct MotionProperties {
    std::uint32_t id = 0;
    float x = 0.0f, y = 0.0f;
    float alpha = 1.0f, scale = 1.0f, rotation = 0.0f;
    int mode = 0;
    FieldMap values;
};

struct RangeNode {
    std::uint16_t first = 0;
    std::uint16_t last = 0;
    std::uint8_t kind = 0;
    std::uint8_t flags = 0;
    std::uint32_t payload = 0;
    std::uint32_t extra = 0;
};

struct Pfr0Vertex {
    std::int16_t x = 0, y = 0, z = 0, w = 0;
    std::uint16_t u = 0, v = 0;
};

struct Pfr0Model {
    std::uint32_t magic = 0;
    std::vector<Pfr0Vertex> vertices;
    std::vector<std::uint16_t> indices;
    Bytes renderData;
};

struct CoBlockObject {
    std::uint32_t id = 0;
    float field70 = 0.0f;
    std::uint32_t flags = 0;
    std::shared_ptr<CoBlockObject> linked;
    std::string text;
};

struct COneBlock {
    std::vector<std::shared_ptr<CoBlockObject>> blocks;
    std::vector<std::shared_ptr<CoBlockObject>> extra; // +0x90 preferred container
    std::vector<std::shared_ptr<CoBlockObject>> linked;
    std::uint32_t state = 0;
    float field70 = 0.0f;
    std::uint32_t flags = 0;
};

struct PsdChannel {
    std::int16_t id = 0;
    int x = 0, y = 0, width = 0, height = 0;
    Bytes samples;
};

struct PsdLayerChunk {
    std::uint32_t id = 0;
    std::string name;
    int width = 0, height = 0, x = 0, y = 0;
    std::vector<PsdChannel> channels;
    std::string blendMode = "norm";
    std::uint8_t opacity = 255, clipping = 0, flags = 0;
    std::uint8_t maskDefaultColor = 255, maskFlags = 0;
    bool visible = true;
    Bytes maskData, blendingRanges;
};

struct PsdDocument {
    // Advertise a fresh, ordered list, independent of any previous decoder.
    static constexpr std::array<std::string_view, 2> extensions{"psd", "PSD"};
    std::string signature;
    std::uint16_t version = 0;
    int width = 0, height = 0;
    int channels = 0;
    int depth = 0;
    int colorMode = 0;
    std::vector<PsdLayerChunk> layers;
    Bytes flattened;
    // Decoded 8-bit RGB/RGBA composite image, row-interleaved RGBA8.
    Bytes rgba;
    std::uint32_t sourceCompression = 0; // 0 raw, 1 PackBits RLE
    std::string error;
};

struct DrawCommand {
    enum class Kind { Move, Line, Curve, Close, Fill, Stroke, Texture, Transform, Clip, Error };
    Kind kind = Kind::Error;
    std::vector<std::pair<float, float>> points;
    std::uint32_t color = 0;
    std::uint32_t textureId = 0;
    std::uint32_t errorCode = 0;
};

struct ScriptBlock {
    std::map<std::string, std::string> keys;
    std::vector<std::pair<std::string, std::string>> entries;
    std::size_t cursor = 0;
    bool done = false;
};

// --- container / lookup / lifecycle -------------------------------------
PsbBlock* lookupPsbBlock(PsbContext& ctx, std::uint32_t id, ResourceLoader onMissing = {});
std::uint32_t emotePsbDestroyContextAsync(PsbContext& ctx, AsyncDone done = {});
void psbPreparePartDrawTiles(PartRecord& part);
std::uint32_t psbBuildFramePartList(PsbContext& ctx, const FrameRecord& frame,
                                    const std::vector<PartRecord>& pool,
                                    std::vector<PartRecord*>& out);
std::uint32_t psbHeaderLoadAndValidate(const std::uint8_t* data, std::size_t len,
                                       PsbHeader& out);
bool psbDecodeWeightedMeshVertices(const Bytes& in, WeightedMeshInput& out);
std::uint32_t psbDecodeTextToU16Array(const Bytes& in,
                                      const std::function<void(const std::vector<std::uint16_t>&)>& consumer,
                                      std::vector<std::uint16_t>& out);
struct MaskDrawState { Matrix2D transform; RectF clip; int depth = 0; };
std::uint32_t psbRenderMaskMeshRecursive(const MeshData& mesh, const Bytes& weights,
                                         const MaskDrawState& state,
                                         std::vector<DrawCommand>& out, int depth = 0);
std::uint32_t emotePsbResourceBlockLoader(PsbContext& ctx, std::uint32_t id);
std::uint32_t psbApplyWeightedTransformCommands(const Bytes& commands, MeshData& mesh);
std::uint32_t psbCvtU16ArrayCommandHandler(const Bytes& in, std::vector<std::uint16_t>& out);
std::uint32_t readCountedU16ArrayWithOptionalOffsets(ByteCursor& in,
                                                      std::vector<std::uint16_t>& out,
                                                      std::vector<std::uint32_t>* offsets = nullptr);
bool psbSerializeModelSettings(const std::vector<std::deque<Bytes>>& settings,
                               const std::vector<std::string>& shaders, Bytes& out);
std::uint32_t psbInitMaskedItemsWithOverlap(std::vector<std::array<std::uint8_t, 16>>& items,
                                            std::vector<std::uint8_t>& groupBits,
                                            std::vector<std::pair<std::uint32_t, std::uint32_t>>& overlaps);
std::uint32_t applyTextStylePropertyMap(const FieldMap& map, TextStyle& style);
std::uint32_t psbLookupEntryByKeyAndDecodeStreamRecord(const Bytes& table, const std::string& key,
                                                       Bytes& record, std::uint32_t& state);
std::uint32_t emotePsbTimelineUpdate(TextLayer& layer, double deltaMs);
std::uint32_t emoteCameraFollowUpdate(Matrix2D& camera, RectF& clip,
                                      const std::function<void(Matrix2D&)>& follow, float dt);
std::uint32_t updateAxisTransformAndVertices(TransformConfig& cfg, MeshData& mesh, int axis);
std::uint32_t copyTransformConfigAndUpdateTwoAxes(TransformConfig& dst,
                                                  const TransformConfig& src, MeshData& mesh);
std::uint32_t emotePsbObjectInit(EmoteObject& obj, std::uint32_t id);
std::uint32_t readCachedNumericEntryArray(const Bytes& cache, std::uint32_t fieldOffset,
                                         std::vector<double>& out);
std::uint32_t readAndCopyCachedStringEntries(const Bytes& cache, std::string& out);
std::uint32_t arrayAddScaledShortPairWithFlags(EmoteObject& obj, int offset, int sx, int sy);
std::uint32_t emotePsbFlushPendingWithCallback(PsbContext& ctx);
std::uint32_t psbSerializeObject(const EmoteObject& obj, Bytes& out, int depth = 0);
std::uint32_t fixedQ6MulObjectFieldIntoSingleValue(EmoteObject& obj, int selector);
std::uint32_t emotePsbObjectParseHeader(const Bytes& data, PsbObjectHeader& out);
std::uint32_t psbLoadObjectTable(PsbContext& ctx, const Bytes& data);
std::uint32_t applyFrameDataAndRelayout(EmoteObject& obj, std::uint32_t frameIndex,
                                        const FrameRecord& frame);
std::uint32_t decodeTypedValueWithCompression(ByteCursor& in, std::uint32_t type,
                                              std::uint32_t& value, Bytes* param3 = nullptr);
std::uint32_t emotePsbUpdateAndAppendPendingValues(TextLayer& layer, double deltaMs,
                                                   std::uint32_t a, std::uint32_t b);
std::uint32_t emotePsbDeserializeToObject(const Bytes& data, EmoteObject& obj);
std::uint32_t emotePsbMotionPropertiesUpdateAndDispatch(EmoteObject& obj,
                                                        const MotionProperties& props,
                                                        std::function<void(std::uint32_t)> cb = {});
std::uint32_t emoteSurfaceBufferPushOrRotate(std::vector<std::array<std::uint8_t*, 4>>& buffers,
                                             const std::array<std::uint8_t*, 4>& item,
                                             std::size_t capacity);
std::uint32_t emoteScriptBlockAsyncUpdate(ScriptBlock& block,
                                          const std::function<void(const std::string&, const std::string&)>& onEntry);
std::uint32_t psbGetProperty(const EmoteObject& obj, std::uint32_t fieldId,
                             std::uint32_t index, double& scalar, std::string& text);
std::uint32_t scaleAndAddShortPair(EmoteObject& obj, int offset, int sx, int sy,
                                   bool updateFlags);
std::uint32_t scaledArrayValueGetQ16(const EmoteObject& obj, int offset, int index, float& out);
std::uint32_t scaledArrayValueSetQ16(EmoteObject& obj, int offset, int index, float value);
std::uint32_t scaledArrayValueAddQ16(EmoteObject& obj, int offset, int index, float value);
std::uint32_t hashLookupNameWithType(const std::vector<FieldMap>& table, const std::string& name,
                                     std::string& typeOut, std::string& valueOut);
std::uint32_t getContextFields0x84_0x88(const PsbContext& ctx, std::uint32_t& f84, std::uint32_t& f88);
std::uint32_t fillSpanRunsToImageBuffer(const std::vector<std::array<std::int16_t, 3>>& runs,
                                        std::uint8_t* dst, std::size_t dstSize,
                                        std::size_t stride, std::size_t base, std::size_t height);
std::uint32_t emoteRenderObjectConstructor(RenderObject& obj, std::uint32_t id,
                                           float width, float height);

// --- math / mesh / DCT / LUT --------------------------------------------
void applyClampedFloatMixWithDamping(float* dst, const float* src, std::size_t count,
                                     float t, float damping, float minValue, float maxValue);
bool fitLineAndPredictClampedEndpoints(const std::vector<std::pair<float, float>>& points,
                                       float clampMin, float clampMax,
                                       float& slope, float& intercept,
                                       float& firstOut, float& lastOut);
bool fitSegmentEndpointsAndBuildCoordTable(const std::vector<float>& samples,
                                            float threshold, std::vector<std::int16_t>& coords);
void adjustBytePairsWithSignedLookup(std::uint8_t* data, std::size_t pairCount,
                                     const std::array<std::int8_t, 256>& lookup);
void copyRowsWithStrideAndMemcpy(std::uint8_t* dst, std::size_t dstStride,
                                 const std::uint8_t* src, std::size_t srcStride,
                                 std::size_t rowBytes, std::size_t rows, bool invertRows);
std::uint32_t lutFixedPointThreeBlockWriter(const std::int32_t* inputs,
                                            const std::int32_t* lut,
                                            std::uint8_t* dst, std::size_t dstSize);
std::uint32_t rasterizeFixedPoint7x14LutBlock(const std::int32_t* src,
                                              const std::int32_t* lut,
                                              std::uint8_t* dst, std::size_t dstSize);
std::uint32_t compute15x15MaskFrom8x8Blocks(const std::int16_t* blocks,
                                            const std::uint8_t* lut,
                                            std::uint8_t* out, std::size_t outSize);
std::uint32_t psbMeshVertexDecodeAndFixedTransform(const Bytes& in, Bytes& out);
std::uint32_t dct3x6ForwardBlock(const std::int32_t* in, std::int32_t* out);
std::uint32_t psbDct15x15To8x8(const std::int32_t* in, std::int32_t* out);
std::uint32_t psbTextureForwardDct10x10To8x8(const std::int32_t* in, std::int32_t* out);
std::uint32_t resizeMeshDeformMeshDeltaCoords(MeshData& mesh);
std::uint32_t emotePsbMeshDeformUpdate(EmoteObject& obj, const std::vector<std::uint16_t>& deltas);
std::uint32_t emotePsbQuantizeFixedPointBlocks(const float* in, std::size_t count,
                                               float scale, std::vector<std::int16_t>& out);
std::uint32_t psbAdvanceFrameElementState(FrameElement& element);
std::uint32_t decodeFourVarintFieldsToQ16(ByteCursor& in, float out[4]);
std::uint32_t decodeBitsBitmapEntry(ByteCursor& in, std::uint32_t width, std::uint32_t height,
                                    std::vector<std::uint8_t>& out);
std::uint32_t decodePsbMeshDeltaCoordinates(ByteCursor& in, std::uint32_t vertexCount,
                                            std::vector<std::int16_t>& out);
std::uint32_t normalizeQ16BufferIntoParams(const std::vector<std::int32_t>& buffer,
                                           float* params, std::size_t paramCount);
std::uint32_t appendRangeTable(const Bytes& in, std::vector<RangeNode>& out);

// --- image/page async and bitmap ----------------------------------------
std::uint32_t decodePagedBlockImageAsync(std::uint32_t pageCount,
                                         const ReadWriteCallback& readPage,
                                         const ReadWriteCallback& writePage,
                                         std::uint32_t& pageCursor);
std::uint32_t decodeTileLayersAsync(const std::vector<Bytes>& layers,
                                    std::uint32_t width, std::uint32_t height,
                                    std::vector<Bytes>& out,
                                    const std::function<void(std::uint32_t)>& onRow = {});
std::uint32_t processPaddedPagedImageBlocksAsync(const Bytes& source,
                                                 std::uint32_t width, std::uint32_t height,
                                                 std::uint32_t blockW, std::uint32_t blockH,
                                                 std::vector<Bytes>& out,
                                                 std::uint32_t* pageCursor = nullptr);
std::uint32_t bitmapSetBitRange(std::vector<std::uint8_t>& bits,
                                std::uint32_t first, std::uint32_t last,
                                std::uint32_t& minIndex, std::uint32_t& maxIndex);
std::uint32_t bitmapSetBitConditional(std::vector<std::uint8_t>& bits,
                                      std::uint32_t first, std::uint32_t last,
                                      const std::vector<std::uint8_t>* other,
                                      std::uint8_t flag);
std::uint32_t applyPsbLayerFilterMode(EmoteLayer& layer, std::uint32_t mode,
                                      std::uint32_t outline, std::uint32_t color);

// --- rendering / tags / text --------------------------------------------
std::uint32_t applyAspectFitTransform(RenderObject& obj, float areaW, float areaH,
                                      float srcW, float srcH);
std::uint32_t emotePsbRenderPartSetup(RenderObject& obj, EmoteObject& source,
                                      const PartRecord& part, PsbContext& ctx);
std::uint32_t psbDrawCommandStreamExecutor(const Bytes& commands,
                                           std::vector<DrawCommand>& out);
std::uint32_t pfr0PsbObjectParseAndBuildRenderData(const Bytes& data, Pfr0Model& model);
std::uint32_t psbBuildMeshEdgesAndAssignIntervals(MeshData& mesh);
std::uint32_t psbSerializeLayerProperties(const EmoteLayer& layer, Bytes& out);
std::uint32_t psbLayerSerializeProperties(const EmoteLayer& layer, const FieldMap& props, Bytes& out);
std::uint32_t applyEmoteLayerProperties(EmoteLayer& layer, const FieldMap& props);
std::uint32_t applyEmoteLabelProperties(EmoteObject& obj, const FieldMap& props);
std::uint32_t textLayerGetFirstObjectField70(const COneBlock& block, float& out);
std::uint32_t textLayerGetLastObjectField70(const COneBlock& block, float& out);
std::uint32_t textLayerCopyStateAndUpdateContainers(COneBlock& dst, const COneBlock& src,
                                                     const std::function<void(CoBlockObject&)>& update);
std::uint32_t textLayerDispatchToContainersAndLinkedObj(COneBlock& block,
                                                         const std::function<void(CoBlockObject&)>& dispatch);

// --- tags and object loaders --------------------------------------------
std::uint32_t emoteTagSePlaySeFadeIn(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagVoice(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagSetOnEvent(EmoteObject& obj, const FieldMap& attrs,
                                 const std::function<void(const std::string&, const std::string&)>& dispatch = {});
std::uint32_t emoteTagAnime(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagLyEdit(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagLyRename(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagLyC(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagGlyph(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagWordParts(EmoteObject& obj, const std::string& text,
                                const std::function<void(char32_t, std::size_t)>& perChar,
                                std::vector<char32_t>& out);
std::uint32_t emoteTagIndent(EmoteObject& obj, const std::string& text,
                             const std::function<std::size_t(std::size_t)>& lookup);
std::uint32_t emoteTagFontDefault(EmoteObject& obj, const FieldMap& attrs);
std::uint32_t emoteTagPrint(EmoteObject& obj, const FieldMap& attrs);
// A layer request does not read the flattened image and vice versa.
std::uint32_t cpPsdLoaderLoad(const Bytes& psd, PsdDocument& out, std::string* error = nullptr);
std::uint32_t loadPsdLayers(const Bytes& psd, PsdDocument& out, std::string* error = nullptr);
std::uint32_t decodeFourVarintFields(ByteCursor& in, std::uint32_t out[4]);
std::uint32_t encodeFourVarintFields(const std::uint32_t in[4], Bytes& out);

// Additional focused entry points kept together for the remaining ledger rows.
std::uint32_t emotePsbDecodePartTiles(std::uint32_t width, std::uint32_t height,
                                      std::vector<std::uint16_t>& tiles);
std::uint32_t psbDecodePagedBlockImageAsync(std::uint32_t pages,
                                            const ReadWriteCallback& readPage,
                                            const ReadWriteCallback& writePage,
                                            std::uint32_t& cursor);

} // namespace artemis::emote
