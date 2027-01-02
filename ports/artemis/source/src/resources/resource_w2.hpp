#pragma once

// Wave-2 resource coverage helpers (independent C++17 models).
// Additive helpers derived from the original WASM control flow; they do not
// replace or wire the runtime resource loader and make no claim of runtime
// verification.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace artemis::res::w2 {

using ByteVector = std::vector<std::uint8_t>;

// --- id 646: packed stream length header -----------------------------------
struct PackedStreamLengthHeader {
    std::uint16_t fieldCount = 0;
    std::uint8_t width = 0;          // original accepts 1..4
    std::uint64_t payloadLength = 0; // stored value minus one (0 if stored 0)
    std::uint64_t headerBytes = 0;   // 3 + width * (fieldCount + 1)
};

// Parses one packed stream header from data[0..len). When payload is non-null
// (original param3 != 0) the payload bytes are copied; otherwise they are
// bounds-checked and skipped. The stream after this record advances by
// headerBytes + payloadLength bytes.
bool parsePackedStreamLengthHeader(const std::uint8_t* data, std::size_t len,
                                   ByteVector* payload,
                                   PackedStreamLengthHeader& out);

// --- id 1015: delta-coded u16 sequence -------------------------------------
// A leading control byte encodes the element count: zero means invalid,
// bit 7 set adds a second byte, otherwise the byte itself is the count.
// Records then store a first value and a small number of additive deltas.
bool decodeCompressedU16Sequence(const std::uint8_t* data, std::size_t len,
                                 std::vector<std::uint16_t>& out,
                                 std::size_t maxElements = 1u << 20);

// --- id 2721: known INI/config keys ----------------------------------------
using ConfigEntries = std::unordered_map<std::string, std::string>;
using ConfigValueGetter =
    std::function<std::optional<std::string>(const std::string& key)>;
// Queries the original key list in order and inserts non-empty values.
bool initConfigEntries(const ConfigValueGetter& getter, ConfigEntries& out);

// --- id 3641: SHA-1 hex digest ---------------------------------------------
std::string sha1HexDigest(const std::uint8_t* data, std::size_t len);
bool verifySha1HexDigest(const std::uint8_t* data, std::size_t len,
                         const std::string& expectedHexLower);

// --- id 3649: IDBFS sync status query --------------------------------------
// status 1 or 2 calls the host syncing query; when not syncing the state is
// cleared to zero, otherwise the original status is retained.
int queryIdbfsSyncStatus(int status,
                         const std::function<bool()>& isSyncing);

// --- id 3857: non-blocking fd flag -----------------------------------------
struct NonblockingFdState {
    std::int32_t fd = -1;       // +0x34
    std::int32_t flags = 0;     // +0x38
    std::int32_t forceFlag = 0; // +0x1c
    std::uint8_t nonblocking = 0; // +0x41
};
// Updates +0x41 and, when fd != -1, computes F_SETFL flags and invokes the
// supplied fcntl callback(fd, 4, flags). Returns the callback result or 0.
int updateNonblockingFlag(NonblockingFdState& state, bool enable,
                          const std::function<int(int, int, int)>& fcntlCall);

// --- ids 4092/4094/4097/4105/4106: surface-manager accessors --------------
template <typename T>
inline T* surfaceMemberPlus200(T* object) noexcept {
    return reinterpret_cast<T*>(reinterpret_cast<std::uint8_t*>(object) + 200);
}

template <typename T>
inline T* surfaceMemberPlus128(T* object) noexcept {
    return reinterpret_cast<T*>(reinterpret_cast<std::uint8_t*>(object) + 128);
}

template <typename T>
inline T* surfaceMemberPlus268(T* object) noexcept {
    return reinterpret_cast<T*>(reinterpret_cast<std::uint8_t*>(object) + 268);
}

template <typename T, typename Query>
inline bool queryChildAndReturnSavedNonZero(T* object, Query&& queryChild) {
    auto* bytes = reinterpret_cast<std::uint8_t*>(object);
    void* saved = *reinterpret_cast<void* const*>(bytes + 268);
    queryChild(bytes + 8);
    return saved != nullptr;
}

inline void setSurfaceSwitch58(void* object, bool enabled) noexcept {
    reinterpret_cast<std::uint8_t*>(object)[88] = enabled ? 1u : 0u;
}

// --- id 4132: shared control-block release ---------------------------------
struct SharedControlBlock {
    std::uint32_t strongCount = 1;
    std::uint32_t weakCount = 1;
    std::function<void()> destroyObject;
    std::function<void()> destroyControl;
};
// Decrements strong (+4) then weak (+8), invoking respective callbacks when
// each count reaches zero. Returns true if the weak count was expected alive.
bool releaseStrongReference(SharedControlBlock* block);
bool releaseWeakReference(SharedControlBlock* block);
// Models the original stream reset path: rejects when validFlag (+8) is zero,
// clears the 8-byte +0x2c slot before releasing, clears +0x34 and returns 0.
int resetStreamSharedState(bool validFlag, SharedControlBlock* block,
                           std::uint64_t& slot2c, std::uint64_t& slot34);

// --- id 4366: resource-fork path variant -----------------------------------
// Appends the "resource.frk/" suffix unless already present.
std::string appendResourceForkDirectorySuffix(const std::string& path);

// --- id 4343: soft threshold image pair ------------------------------------
// Maps one source byte: <= lower -> 255, >= upper -> 0, otherwise
// floor(scale * (upper - src)) with scale = 128 / radius.
std::uint8_t softThresholdByte(std::uint8_t source, int center, int radius);
// Applies the row mapping to width*height bytes. Returns false when arguments
// are inconsistent (null pointers, zero dimensions, invalid radius).
bool applySoftThresholdToImage(const std::uint8_t* src, std::size_t srcStride,
                               std::uint8_t* dst, std::size_t dstStride,
                               std::size_t width, std::size_t height,
                               int center, int radius);

// --- id 4401: shared payload with dimensions -------------------------------
struct SharedDimensionsState {
    SharedControlBlock* control = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t* globalPixelBytes = nullptr;
};
// Copies/retains a shared control reference, records dimensions and invokes
// the child callbacks in the original order. Returns false and releases the
// retained reference if no payload is supplied.
bool constructSharedDimensionsState(
    SharedDimensionsState& out, SharedControlBlock* control,
    std::uint32_t width, std::uint32_t height,
    const std::function<void()>& callSourceVirtual,
    const std::function<bool()>& childAvailable,
    const std::function<void(std::uint32_t, std::uint32_t)>& initChild,
    const std::function<void()>& finishChild);

// --- id 4916: classify selected rows by peak and mean ----------------------
struct RowClassifyConfig {
    std::int32_t rowBegin = 0;
    std::int32_t rowEnd = 0;
    std::int32_t stride = 0;
    std::int32_t bucketCount = 0;
    // Each entry corresponds to bucket k (all but last considered in order).
    std::vector<std::int32_t> maxAbsThresholds;
    // Negative disables the mean check for that bucket.
    std::vector<std::int32_t> scaledMeanThresholds;
};
// items holds selected data row pointers; mask counts items. result receives
// one bucket-index vector per retained item.
bool classifySelectedRowsByPeakAndMean(
    const RowClassifyConfig& config,
    const std::vector<const std::int32_t*>& items,
    const std::vector<std::int32_t>& mask,
    std::vector<std::vector<std::int32_t>>& result);

// --- id 4919: compact non-zero mask and invoke callback --------------------
// Compacts values[i] in place where mask[i] != 0, preserving order. Returns
// the retained count. The second helper mirrors the original call to 1848 with
// constant 0x2ee when the retained count is non-zero.
std::size_t compactNonZeroMask(std::int32_t* values,
                               const std::int32_t* mask,
                               std::size_t count);
int runCompactNonZeroMaskAndCall(
    std::int32_t* values, const std::int32_t* mask, std::size_t count,
    const std::function<void(std::int32_t*, std::size_t, std::int32_t)>& call1848);

} // namespace artemis::res::w2
