#pragma once

// Wave-2 library coverage helpers (independent C++17 models).
// These helpers are additive, not wired into the runtime, and not runtime
// verified.  They mirror the observable state machines described by the
// original functions without depending on the original engine.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace artemis::library::parity::w2 {

// --- id 1896: saturating RGB565 histogram accumulation ---------------------
struct Rgb565HistogramState {
    // Converts param0+0x70 / param0+0x484/+0x18 into plain fields.
    std::uint32_t pixelsPerRow = 0;
    const std::uint8_t* const* lutRows = nullptr;  // 32 pointer slots
};
void rgb565HistogramAccumulate(const Rgb565HistogramState& state,
                               std::uint8_t* const* rowPointers,
                               std::int32_t rowCount);

// --- id 1486: chunked object-array deserialization -------------------------
struct ChunkedObjectArray {
    static constexpr std::size_t kElementsPerBlock = 0x44;
    static constexpr std::size_t kElementSize = 0x3c;
    using Element = std::array<std::uint8_t, kElementSize>;
    std::vector<std::vector<Element>> blocks;
    std::uint32_t elementCount = 0;

    void clear();
    bool append(const Element& element);  // capacity growth + count increment
    static std::size_t blocksFor(std::size_t count);
};
// Reads u32 count, clears the array, then reads count elements into the
// 0x44-element blocks using the original capacity expression.
bool deserializeChunkedObjectArray(
    ChunkedObjectArray& out,
    const std::function<bool(std::uint32_t&)>& readCount,
    const std::function<bool(ChunkedObjectArray::Element&)>& readElement);

// Ordered logical archive fields. These are NOT a Boost file header, a
// tracking table, or the isolated player's ACS1 save format. Keep raw words
// (including the float bit patterns in a page) separate from tagged words.
enum class ArchiveKind { word, byte, text, rawWord };
struct ArchiveField {
    ArchiveKind kind;
    std::uint32_t tag;
    std::uint32_t value = 0;
    std::string text;
};
using ArchiveFields = std::vector<ArchiveField>;
struct BackLogPage {
    std::array<std::uint32_t, 4> words{};
    std::string text;
};
struct IconInfo { std::uint8_t flag = 0; std::string name; };
struct GlyphInfo {
    std::array<std::uint8_t, 3> flags{};
    std::string name, file;
    std::array<std::uint32_t, 4> metrics{};
};
struct ScriptBlock {
    std::uint32_t line = 0;
    std::string name;
    std::map<std::string, std::string> attributes;
};
struct FontProperty {
    // Index by archive field tag, not by byte offset; two byte flags are adjacent.
    std::array<std::uint32_t, 41> numbers{};
    std::array<std::string, 2> strings{};
};
// Decode one complete record atomically. Reject mismatched field kinds,
// truncated maps, unsupported layouts and trailing fields.
bool encodeRecord(ArchiveFields&, const BackLogPage&);
bool decodeRecord(const ArchiveFields&, BackLogPage&);
bool encodeRecord(ArchiveFields&, const IconInfo&);
bool decodeRecord(const ArchiveFields&, IconInfo&);
bool encodeRecord(ArchiveFields&, const GlyphInfo&);
bool decodeRecord(const ArchiveFields&, GlyphInfo&);
bool encodeRecord(ArchiveFields&, const ScriptBlock&);
bool decodeRecord(const ArchiveFields&, ScriptBlock&);
bool encodeRecord(ArchiveFields&, const FontProperty&);
bool decodeRecord(const ArchiveFields&, FontProperty&);
struct CaretSnapshot {
    std::array<std::uint8_t, 4> flags{};
    bool alternate = false;
    std::uint32_t first = 0, second = 0, position = 0;
    std::string text;
};
// The tracked deque follows this prefix and is not represented here.
ArchiveFields caretPrefix(const CaretSnapshot&);

// --- id 3125: shared-pointer tree virtual dispatch -------------------------
struct TreeDispatchObject {
    virtual ~TreeDispatchObject() = default;
    virtual void invokeSlot114(std::int32_t a, std::int32_t b) = 0;
};
struct DispatchNode {
    std::shared_ptr<DispatchNode> left;
    std::shared_ptr<DispatchNode> right;
    std::shared_ptr<TreeDispatchObject> object;
};
struct SharedTreeDispatch {
    std::int32_t mode = 0;
    std::shared_ptr<DispatchNode> indexed[2];  // slots 0xe / 0xf
    std::shared_ptr<DispatchNode> root;        // slots 0x10 / 0x11
};
bool traverseSharedTree(const SharedTreeDispatch& state, std::int32_t a,
                        std::int32_t b, bool* assertionFailed = nullptr);

// --- ids 3795 / 3796: checked buffered writer / sync ------------------------
class WaveDestination {
public:
    virtual ~WaveDestination() = default;
    virtual std::int32_t writeBuffered(const std::uint8_t* data,
                                       std::size_t length) = 0;  // vtable+0x10
    virtual std::size_t bufferedCapacity() const = 0;            // +0x18
    virtual std::size_t writtenCount() const = 0;                // +0x20
    virtual std::int32_t appendFromSource(const std::uint8_t* data,
                                          std::size_t length) = 0;  // +0x18? primary
    virtual void flushPending(std::size_t field7, std::uint32_t arg) = 0;  // vtable+0x1c
    virtual void syncDestination() = 0;  // vtable+0x14
};
struct WaveForwardStateV2 {
    WaveDestination* primary = nullptr;   // +0x4
    WaveDestination* forward = nullptr;   // +0x24
    bool hasData = false;                 // +0xc
    bool forwardMode = false;             // +0x2c
    std::size_t limit = 0;                // +0x18
    std::size_t consumed = 0;             // +0x20
    std::size_t field7 = 0;               // +0x1c
    std::vector<std::uint8_t> pending;
};
// Returns -1 when the original would hit its shared_ptr operator-> assertion.
std::int32_t waveCheckedWrite(WaveForwardStateV2& state, const std::uint8_t* data,
                              std::size_t length, std::vector<std::uint8_t>& scratch);
// Returns false when the original would hit its shared_ptr assertion.
bool waveCheckedSync(WaveForwardStateV2& state);

// --- id 4612: Lua property setter with readonly guard ----------------------
class LuaPropertyRuntime {
public:
    virtual ~LuaPropertyRuntime() = default;
    virtual int getFEnv(int index) = 0;
    virtual int rawGet(int tableIndex, const std::string& key) = 0;
    virtual bool isNil(int index) = 0;
    virtual int getMetatableFromRegistry(int index) = 0;
    virtual void setTop(int index) = 0;
    virtual int getClosureUpvalue(int index, int n) = 0;
    virtual bool callClosure(int nargs) = 0;
    virtual void pushValue(int index) = 0;
    virtual void rawSet(int tableIndex) = 0;
    virtual void error(const std::string& message) = 0;
    virtual int createTable() = 0;
    virtual void setFEnv(int objectIndex, int tableIndex) = 0;
    virtual void setMetatable(int tableIndex, int metatableIndex) = 0;
};
// Returns true when setter ran, false when property was read-only (and calls
// runtime.error with the original message format).
bool luaSetPropertyGuarded(LuaPropertyRuntime& runtime, int objectIndex,
                           const std::string& propertyName);

// --- id 4628: userdata dual-registry rawset --------------------------------
class LuaUserdataRegistry {
public:
    virtual ~LuaUserdataRegistry() = default;
    virtual int getUserdataPointer(int index) = 0;
    virtual int registryRefAt(int objectIndex, std::size_t offset) = 0;
    virtual void rawGetI(int registryIndex, int ref) = 0;
    virtual void pushValue(int stackIndex) = 0;
    virtual void setTop(int index) = 0;
    virtual void replace(int index) = 0;
    virtual void rawSet(int index) = 0;
};
// Mirrors id 4628: reads ptr+0x20 and ptr+0x28 registry refs, updates via rawset,
// clears ptr+0x40.  Returns false if userdata pointer is null.
bool luaUserdataRegistryUpdate(LuaUserdataRegistry& runtime,
                               std::uint8_t* userdata, std::uint32_t* outField40 = nullptr);

// --- id 3624: postscript-cmaps object initialization -----------------------
struct CmapsFixedData {
    std::array<std::uint32_t, 6> table187356{};  // 3x i64 pairs loaded from constants
    std::uint32_t tail187396 = 0;
};
struct CmapsInitState {
    std::uint8_t initializedFlag68 = 0;
    std::uint32_t field64 = 0;
    std::uint32_t objectBase0 = 0;
    std::uint32_t field4 = 0;
    std::uint32_t field8 = 0;
    std::uint32_t field12 = 0;
    std::uint32_t field16 = 0;
    std::uint32_t field20 = 0;
    std::uint32_t field72 = 0;
    std::uint32_t field76 = 0;
    std::uint32_t field1348 = 0;
    std::uint32_t field1352 = 0;
    std::uint32_t field1356 = 0;
    std::uint32_t field1464 = 0;
    std::uint32_t field1468 = 0;
    std::uint32_t field1472 = 0;
    std::uint32_t field1476 = 0;
    std::uint32_t field1484 = 0;
    std::array<std::uint32_t, 4> initFields80_104{};
    std::array<std::uint32_t, 4> initFields32_40{};
};
using CmapsLookup = std::function<bool(std::uint32_t handle, const std::string& name,
                                       std::uint32_t& out)>;
using CmapsSetupFont = std::function<void(std::uint32_t font)>;
// Returns 0 on success, 7 when "postscript-cmaps" lookup fails.
int initializePostscriptCmaps(CmapsInitState& state, std::uint32_t param2,
                              std::uint32_t param3, std::uint32_t param4,
                              std::uint32_t param5, bool param6, std::uint32_t param7,
                              std::uint32_t param8, std::uint32_t param9,
                              const CmapsFixedData& fixed, const CmapsLookup& lookup,
                              const CmapsSetupFont& setupFont);

// --- id 4350: boost::function error path and virtual dispatch --------------
class BoostFunctionDispatch {
public:
    virtual ~BoostFunctionDispatch() = default;
    virtual std::int32_t invokeSlot2c() = 0;             // object + vtable/+0x2c
    virtual std::int32_t invokeSlot14(std::int32_t& out18c) = 0;
    virtual std::int32_t invokeSlot18(std::int32_t& out190) = 0;
    virtual void onEmptyFunctionError(const char* message) = 0;
};
struct BoostFunctionState {
    std::uint8_t gateF4 = 0;
    std::uint32_t field144 = 0;
    std::uint8_t field177 = 0;
    std::uint32_t field180 = 0;
    std::int32_t field18c = 0;
    std::int32_t field190 = 0;
    std::uint32_t field7c = 0;
    std::shared_ptr<BoostFunctionDispatch> dispatch;
    std::uint32_t objectBase = 0;
};
bool runBoostFunctionErrorPath(BoostFunctionState& state);

}  // namespace artemis::library::parity::w2
