// Independent C++17 helpers covering original media pipeline gaps.
//
// Each helper mirrors the observable field/loop semantics of the original
// WASM functions identified in the coverage backlog (ids in comments).  The
// public media component interfaces are unchanged; these are internal
// building blocks used by the media module.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace artemis::media::parity {

// --- id 427: 256-byte stream buffer structure ------------------------------
struct Buffer256 {
    std::uint64_t zero = 0;
    std::uint8_t* begin = nullptr;
    std::uint8_t* write = nullptr;
    std::uint32_t capacity = 0;
    std::unique_ptr<std::uint8_t[]> storage;
};
void initBuffer256(Buffer256& out);

// Bus settings only. The frame sweep retires effects by playback state.
struct AudioSettingsState {
    int bgmVolume = 1000;
    int seVolume = 1000;
    int appliedBgm = 1000;
    int appliedSe = 1000;
};
using SettingLookup = std::function<std::optional<std::string>(const std::string&)>;
void updateAudioVolumes(AudioSettingsState& state, const SettingLookup& lookup,
                        const std::function<void(int, int)>& onChanged);

// --- id 1700: rectangular RGBA source-over blend --------------------------
struct RgbaSurface {
    std::uint8_t* data = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;
};
struct RgbaBlendRect {
    int srcX = 0;
    int srcY = 0;
    int dstX = 0;
    int dstY = 0;
    int width = 0;
    int height = 0;
};
void blendRectSourceOver(RgbaSurface dst, const RgbaSurface& src,
                         const RgbaBlendRect& rect);

// --- id 2007: stream state initialization from context --------------------
struct StreamState {
    std::int32_t position = 0;  // +0x5c
    std::int32_t remaining = 0; // +0x60
};
struct StreamContextFields {
    std::int32_t streamEnd = 0;     // +0x140
    std::int32_t absoluteLimit = 0; // +0x74
    std::int32_t channelCount = 0;  // +0x24
    StreamState* state = nullptr;   // +0x1dc
};
void initStreamStateFromContext(StreamContextFields& ctx);

// --- id 2008: planar stream mix and copy into output block ----------------
struct StreamMixIo {
    std::function<void(int channel)> fillChannel;
    std::function<void(std::uint32_t outputOffset, std::uint32_t count)> copyToOutput;
    std::function<void()> advanceBlock;
};
void mixPlanarStreamAndCopy(StreamContextFields& ctx, StreamMixIo& io,
                            std::uint32_t* blockIndex, std::uint32_t* written,
                            std::uint32_t limit);

// --- id 2009/2010: stream block cursor read/consume -----------------------
struct StreamBlockCursor {
    const std::uint32_t* base = nullptr;       // +8
    const std::uint32_t* data = nullptr;       // +12
    std::uint32_t length = 0;                  // +16
    std::uint32_t absolutePosition = 0;        // +20
    std::uint32_t offset = 0;                  // +24
};
using FetchBlock = std::function<const std::uint32_t*(const StreamBlockCursor&)>;
using CopyWords = std::function<void(const std::uint32_t* src, std::uint32_t* dst,
                                     std::uint32_t count)>;
void readStreamChunk(StreamBlockCursor& cursor, const FetchBlock& fetch,
                     const CopyWords& copy, std::uint32_t* destination,
                     std::uint32_t* written, std::uint32_t limit,
                     std::uint32_t absoluteLimit);

struct StreamConsumeHooks {
    std::function<void(StreamBlockCursor&, std::uint32_t* offset,
                       std::uint32_t length)> hook;
    std::function<void(const std::uint32_t* data, std::uint32_t start,
                       std::uint32_t count)> processRange;
};
void consumeStreamChunkWithHook(StreamBlockCursor& cursor, const FetchBlock& fetch,
                                StreamConsumeHooks& hooks, std::uint32_t* written);

// --- id 2028: async buffer step -------------------------------------------
struct AsyncBufferStepState {
    void* buffer = nullptr;         // +8
    bool prepared = false;          // +0x30
    std::uint32_t requested = 0;    // +0x34
};
struct AsyncBufferStepHooks {
    std::function<bool(void* buffer)> prepare;
    std::function<void(void* buffer, std::uint32_t requested,
                       std::uint32_t step, std::uint32_t a, std::uint32_t b,
                       std::uint32_t c)> process;
};
void asyncBufferStep(AsyncBufferStepState& state, AsyncBufferStepHooks& hooks,
                     std::uint32_t step, std::uint32_t a, std::uint32_t b,
                     std::uint32_t c, std::uint32_t completed);

// --- id 2029: multi-channel double-buffer process -------------------------
struct AsyncChannelRecord {
    const std::uint32_t* source = nullptr;
    std::uint32_t* buffers[2] = {nullptr, nullptr};
    std::uint32_t elements = 0; // +12
    std::uint32_t factor = 0;   // +40 (multiplier)
    std::uint32_t divisor = 0;  // +48 (modulus)
    bool active = false;
};
struct AsyncBufferProcessState {
    bool started = false;
    std::uint32_t stage = 0;          // +0x44
    std::uint32_t requested = 0;      // +0x34
    std::uint32_t completed = 0;      // +0x48
    std::uint32_t bufferIndex = 0;    // +0x40
    std::uint32_t channelCount = 0;   // +0x24
    std::vector<AsyncChannelRecord> channels;
};
struct AsyncBufferProcessHooks {
    std::function<bool()> begin;
    std::function<void(AsyncChannelRecord&, std::uint32_t bufferIndex)> processChannel;
    std::function<void()> finish;
};
void asyncBufferProcess(AsyncBufferProcessState& state,
                        AsyncBufferProcessHooks& hooks);

// --- id 2056: media layer block scheduler ---------------------------------
struct MediaLayerBlock {
    std::uint32_t stride = 0x58;
    std::uint32_t blockOffset = 0;
    bool active = false;
};
struct MediaLayerContext {
    std::uint32_t channelCount = 0;     // +0x24
    std::uint32_t totalBlocks = 0;      // +0x14c
    std::uint32_t currentBlock = 0;     // +0x9c
    std::uint32_t stepCounter = 0;      // +0x14c? kept separate below
    std::uint32_t limit = 0;            // +0x14c
    std::uint32_t iteration = 0;        // +0x9c
    std::uint32_t blockSpan = 0;        // state +0xc
    std::uint32_t wrapCount = 0;        // state +0x20
    std::vector<MediaLayerBlock> channels;
};
// Processes active channel blocks for one scheduling round. Returns 4 when
// the current index reaches the total, 3 when more rounds remain, 0 when
// a callback requests suspension.
int processMediaLayerBlocks(MediaLayerContext& ctx,
                            const std::function<bool(std::uint32_t)>& processBlock);

// --- id 2058/2059: playback loop reset and layer preparation --------------
struct LoopSource {
    std::uint32_t value12 = 0; // +0xc
    std::uint32_t value76 = 0; // +0x4c
};
struct PlaybackLoopState {
    std::uint32_t stateField148 = 0; // +0x94
    std::uint32_t mode332 = 0;       // +0x14c
    std::uint32_t repeatCount340 = 0; // +0x154
    const LoopSource* source344 = nullptr; // +0x158
    struct State {
        std::uint32_t limit28 = 0; // +0x1c
        std::uint64_t zero20 = 0;  // +0x14
    }* state452 = nullptr; // +0x1c4
};
void resetPlaybackLoopState(PlaybackLoopState& ctx);

struct MediaLayerPreparationRecord {
    std::int16_t fields[5] = {0, 0, 0, 0, 0}; // +0..+0x10
    const std::int16_t* validation = nullptr;  // record +0x50 pointer
    const std::int8_t* signByte = nullptr;     // param0+0xa0+i*0x100
};
struct MediaLayerPreparationContext {
    std::uint32_t channelCount = 0;     // +0x24
    std::uint32_t currentBlock = 0;     // +0x9c
    const void* layerReady = nullptr;   // +0x50
    const void* signReady = nullptr;    // +0xe0
    const void* signBase = nullptr;     // +0xa0
    std::uint32_t* buffer = nullptr;    // state[4] +0x70
    bool* successFlag = nullptr;        // state[4] byte +3
    bool allocateBuffer = false;        // +4 vtable allocator used when true
    std::vector<MediaLayerPreparationRecord> records;
    std::function<std::uint32_t*(std::size_t)> allocate;
};
// Validates layer state and copies the first five int fields of each valid
// record into the allocated 4-byte-granular buffer. Returns true on success
// (or when there is no buffer state to prepare).
bool prepareMediaLayerState(MediaLayerPreparationContext& ctx);

// --- id 2082: copy fixed blocks and pad with last byte --------------------
void copyBlocksAndPadWithLastByte(std::uint32_t blockCount,
                                  std::uint32_t copyBytes,
                                  std::uint32_t targetBlockBytes,
                                  const std::uint8_t* const* sourceBlocks,
                                  std::uint8_t* const* destinationBlocks);

// --- id 2085: input to output block transfer with callbacks ---------------
struct InputOutputBlockState {
    std::uint32_t* accumulator = nullptr; // +400
    std::uint32_t accumulatorCapacity = 0; // +276
    std::uint32_t accumulatorUsed = 0;     // +52
    std::uint32_t lastBlockSize = 0;       // +48
    std::uint32_t bufferIndex = 0;
    std::uint32_t channelCount = 0;
    std::vector<std::uint32_t*> channelTargets;
    std::vector<std::uint32_t> channelStride;
    std::function<void(const std::uint32_t*, std::uint32_t)> writeInput;   // +0x19c
    std::function<bool(const std::uint32_t*, std::uint32_t)> emitOutput;   // +0x1a0
};
void processInputToOutputBlocks(InputOutputBlockState& state,
                                const std::uint32_t* input,
                                std::uint32_t inputCount,
                                std::uint32_t* inputPos,
                                std::uint32_t* outputPos,
                                std::uint32_t outputLimit,
                                const std::uint32_t* const* repeatSources,
                                std::uint32_t copyLimit);

// --- id 2121/2122/2123/2124: pixel format conversions ---------------------
void deinterleaveRgbaToPlanarRgbRows(const std::uint8_t* const* srcRows,
                                     std::uint8_t* const* planeRowsR,
                                     std::uint8_t* const* planeRowsG,
                                     std::uint8_t* const* planeRowsB,
                                     int startRow, int rowCount, int width);

struct RgbToYuvTables {
    static constexpr int kEntries = 256;
    std::array<std::array<std::int32_t, kEntries>, 8> entries{};
};
void initRgbToYuvCoefficientTable(RgbToYuvTables& table);

void packedRgbaToLumaYPlane(const RgbToYuvTables& table,
                            const std::uint8_t* const* srcRows,
                            std::uint8_t* const* dstRows,
                            int startRow, int rowCount, int width);

void interleavePlanarComponentsToPackedRgbaRows(
    const std::uint8_t* const* srcRows,
    std::uint8_t* const* dstRows,
    int startRow, int rowCount, int width, int componentStride);

// --- id 3618/3620: PCM double-buffer priming and streaming refill ---------
struct PcmStreamer {
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    std::vector<std::int16_t> pcm;
    std::array<std::uint32_t, 2> bufferIds{0, 0};
    std::size_t cursorFrames = 0;
    std::uint32_t chunkFrames = 4096;
    bool loop = true;
    bool queued[2] = {false, false};
};
using PcmUpload = std::function<bool(std::uint32_t bufferId,
                                     const std::int16_t* samples,
                                     std::size_t sampleCount,
                                     std::uint32_t sampleRate,
                                     std::uint32_t channels)>;
using PcmQueue = std::function<bool(std::uint32_t bufferId)>;
std::size_t pcmStreamFrames(const PcmStreamer& streamer);
// id 3618: fills the double-buffer slots and queues them on the source.
bool primePcmBuffers(PcmStreamer& streamer, const PcmUpload& upload,
                     const PcmQueue& queue);
// id 3620: unqueues processed buffers, refills and requeues them.
int updateAndRefillPcmStream(PcmStreamer& streamer,
                             const std::function<int()>& unqueueProcessed,
                             bool sourcePlaying, const PcmUpload& upload,
                             const PcmQueue& queue);

// --- id 3977: Theora flag byte at +0x1cc ----------------------------------
struct TheoraFlagState {
    std::int8_t byte1cc = 0;
};
bool checkByteAt1ccIsZero(const TheoraFlagState& state);

// --- id 4118/4119: 8bpp/32bpp surface total bytes and row pitch -----------
struct SurfaceLayout {
    int width = 0;       // +8
    int height = 0;      // +12
    int flag16 = 0;      // +16 (0 = 8bpp, nonzero = 32bpp)
    int bytesPerPixel() const { return flag16 == 0 ? 1 : 4; }
};
int surfaceTotalBytes(const SurfaceLayout& surface);
int surfaceRowPitch(const SurfaceLayout& surface);

} // namespace artemis::media::parity
