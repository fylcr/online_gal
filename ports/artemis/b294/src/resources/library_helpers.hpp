// Independent C++17 helpers covering original library-module gaps.
//
// The remote catalog uses the URI helpers. Other entries are reference
// models unless called by a production path.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace artemis::library::parity {

// --- id 1117: URI parsing (scheme/host/port/path/query/fragment) ----------
struct UriParts {
    std::string scheme;
    std::string host;
    std::string port;
    std::string path;
    std::string query;
    std::string fragment;
    bool hasAuthority = false;
    std::string authority() const;
};
UriParts parseUri(const std::string& text);

// --- id 3345 / 3351: variable-map pruning with g./s. prefix retention -----
// id 3345: erase temporary nodes, keeping nodes whose key starts with "g." or "s.".
std::size_t eraseNonPrefixedVariables(std::map<std::string, std::string>& vars);
// id 3351: erase one key unless it carries a retained g./s. prefix; otherwise
// scan remaining bucket-like entries for a match.
bool eraseVariableUnlessPrefixed(std::map<std::string, std::string>& vars,
                                 const std::string& key);

// --- id 3398: multipart/form-data field assembly ---------------------------
struct MultipartField {
    std::string name;
    std::string value;
    std::string filename;  // non-empty -> file part
    std::string contentType;
};
std::string buildMultipartFormData(const std::string& boundary,
                                   const std::vector<MultipartField>& fields);

// --- id 3508: one-shot flip tag cleanup gated by +0x33a0 flag --------------
struct FlipTagState {
    bool gateFlag = false;      // +0x33a0
    std::vector<std::string> tags;
};
// Returns true when the tag was removed (gate set and "flip" present).
bool clearFlipTagOnce(FlipTagState& state);

// --- id 1486: chunked object-array archive read (CBackLog) -----------------
// Reads a count-prefixed sequence of serialized chunks from a byte stream.
struct ArchiveReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    bool readU32(std::uint32_t& out);
    bool readBytes(std::uint8_t* dst, std::size_t n);
    bool skip(std::size_t n);
};
bool readChunkedObjectArray(ArchiveReader& reader, std::size_t chunkBytes,
                            std::vector<std::vector<std::uint8_t>>& chunks);

// Boost.Serialization-style archive writer over a simple byte sink.
struct ArchiveWriter {
    std::vector<std::uint8_t> bytes;
    void writeU32(std::uint32_t v);
    void writeU16(std::uint16_t v);
    void writeBytes(const void* src, std::size_t n);
    void writeString(const std::string& s);  // u32 length + bytes
};
struct TrackedString {
    std::string value;
};
// id 3032: CBackLog::CPage fields plus tracked string.
void saveBackLogPage(ArchiveWriter& out, std::uint32_t pageId,
                     const std::string& text, const TrackedString& tracked);
// id 3297: CIconInfo object fields plus trailing string.
struct IconInfo {
    std::uint32_t id = 0;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string name;
};
void saveIconInfo(ArchiveWriter& out, const IconInfo& info);
// id 3302: CGlyphInfo archive field sequence.
struct GlyphInfo {
    std::uint32_t glyph = 0;
    std::uint32_t texture = 0;
    std::int32_t advance = 0;
    std::uint32_t flags = 0;
};
void saveGlyphInfo(ArchiveWriter& out, const GlyphInfo& info);
// id 3362: CScriptBlock strings and string-map save.
void saveScriptBlock(ArchiveWriter& out, const std::string& source,
                     const std::map<std::string, std::string>& labels);
// id 3365: CFontProperty field-offset sequence.
struct FontProperty {
    std::string family;
    std::uint32_t size = 0;
    std::uint32_t style = 0;
    std::uint32_t color = 0;
};
void saveFontProperty(ArchiveWriter& out, const FontProperty& prop);
// id 3369: CCaret shared members plus deque of offsets.
struct CaretInfo {
    std::shared_ptr<std::string> text;
    std::vector<std::uint32_t> dequeOffsets;
};
void saveCaret(ArchiveWriter& out, const CaretInfo& info);

// --- id 3125: shared-pointer tree traversal with virtual dispatch ----------
struct LayerNode {
    std::shared_ptr<LayerNode> left;
    std::shared_ptr<LayerNode> right;
    int key = 0;
    virtual ~LayerNode() = default;
    virtual void visitViaSlot114() {}
};
void traverseSharedNodeTree(LayerNode* node,
                            const std::function<void(LayerNode&)>& visitor);

// --- id 3795 / 3796: CWave dual-sink buffered write / sync-reset -----------
struct WaveSink {
    std::vector<std::uint8_t> buffer;
    std::size_t capacity = 0;
    std::size_t writePos = 0;
    bool valid() const { return writePos <= buffer.size(); }
};
struct WaveState {
    WaveSink primary;    // first destination
    WaveSink secondary;  // forwarded destination
    std::uint32_t pending = 0;
    std::uint32_t offset = 0;
};
// id 3795: checked buffered write to both sinks, forwarding capacity limits.
bool waveBufferedWrite(WaveState& state, const std::uint8_t* data,
                       std::size_t length);
// id 3796: sync/reset both sinks and clear pending/offset fields.
void waveBufferedSync(WaveState& state);

// --- id 4612: Lua property setter readonly guard ---------------------------
struct LuaPropertySlot {
    bool readonly = false;
    bool hasMetatableGuard = false;
    std::string metatableName;
};
// Returns false when the property is guarded readonly; otherwise marks the
// environment metatable guard and returns true.
bool setLuaPropertyGuarded(LuaPropertySlot& slot, const std::string& envMetatable);

// --- id 4628: userdata dual-registry rawget/rawset refs --------------------
struct UserdataRef {
    int registryRef = 0;
    int envRef = 0;
};
struct UserdataRegistry {
    std::map<std::string, UserdataRef> entries;
    int rawGet(const std::string& key, UserdataRef& out) const;
    int rawSet(const std::string& key, const UserdataRef& value);
};
// Invokes rawget then rawset callback when the registry entry is free/updated.
bool userdataRegistryRefUpdate(UserdataRegistry& registry, const std::string& key,
                               const UserdataRef& value,
                               const std::function<void(const UserdataRef&)>& releaseOld);

}  // namespace artemis::library::parity
