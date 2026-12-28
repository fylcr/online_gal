// Independent C++17 implementations of original media helper semantics.
#include "media_pipeline.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace artemis::media::parity {
namespace {

bool parseIntText(const std::string& text, int& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    if (value < std::numeric_limits<int>::min() ||
        value > std::numeric_limits<int>::max()) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

std::uint8_t truncByte(float value) {
    if (!(value >= 0.0f) || value >= 4294967296.0f) return 0;
    return static_cast<std::uint8_t>(static_cast<std::uint32_t>(value));
}

// Writes one destination pixel using the original float source-over formula.
void blendPixelSourceOver(std::uint8_t* dst, const std::uint8_t* src) {
    const float da = static_cast<float>(dst[3]);
    const float sa = static_cast<float>(src[3]);
    const float invSa = (255.0f - sa) / 255.0f;
    const float outAlpha = da * invSa + sa;
    if (outAlpha < 0.5f) return;
    const float daNorm = da / 255.0f;
    const float saNorm = sa / 255.0f;
    const float outNorm = outAlpha / 255.0f;
    const float dstWeight = invSa * daNorm;
    for (int c = 0; c < 3; ++c) {
        const float value = (static_cast<float>(dst[c]) * dstWeight +
                             saNorm * static_cast<float>(src[c])) /
                            outNorm;
        dst[c] = truncByte(value);
    }
    dst[3] = truncByte(outAlpha);
}

} // namespace

void initBuffer256(Buffer256& out) {
    out = Buffer256{};
    out.storage = std::make_unique<std::uint8_t[]>(256);
    out.begin = out.storage.get();
    out.write = out.begin;
    out.capacity = 256;
    out.storage[0] = 0;
}

void updateAudioVolumes(AudioSettingsState& state, const SettingLookup& lookup,
                        const std::function<void(int, int)>& onChanged) {
    if (lookup) {
        int parsed = 0;
        const auto bgm = lookup("s.bgmvol");
        if (bgm && parseIntText(*bgm, parsed)) state.bgmVolume = parsed;
        const auto se = lookup("s.sevol");
        if (se && parseIntText(*se, parsed)) state.seVolume = parsed;
    }
    if (state.bgmVolume != state.appliedBgm || state.seVolume != state.appliedSe) {
        state.appliedBgm = state.bgmVolume;
        state.appliedSe = state.seVolume;
        if (onChanged) onChanged(state.bgmVolume, state.seVolume);
    }
}

void blendRectSourceOver(RgbaSurface dst, const RgbaSurface& src,
                         const RgbaBlendRect& rect) {
    if (rect.height < 1 || rect.width < 1 || !dst.data || !src.data) return;
    if (dst.stride <= 0 || src.stride <= 0) return;
    if (rect.srcX < 0 || rect.srcY < 0 || rect.dstX < 0 || rect.dstY < 0) return;
    if (rect.srcX + rect.width > src.width || rect.srcY + rect.height > src.height) return;
    if (rect.dstX + rect.width > dst.width || rect.dstY + rect.height > dst.height) return;
    for (int row = 0; row < rect.height; ++row) {
        std::uint8_t* dstRow = dst.data +
            static_cast<std::size_t>(rect.dstY + row) * dst.stride +
            static_cast<std::size_t>(rect.dstX) * 4;
        const std::uint8_t* srcRow = src.data +
            static_cast<std::size_t>(rect.srcY + row) * src.stride +
            static_cast<std::size_t>(rect.srcX) * 4;
        for (int col = 0; col < rect.width; ++col) {
            blendPixelSourceOver(dstRow + static_cast<std::size_t>(col) * 4,
                                 srcRow + static_cast<std::size_t>(col) * 4);
        }
    }
}

void initStreamStateFromContext(StreamContextFields& ctx) {
    if (!ctx.state) return;
    ctx.state->position = ctx.streamEnd;
    ctx.state->remaining = ctx.absoluteLimit;
}

void mixPlanarStreamAndCopy(StreamContextFields& ctx, StreamMixIo& io,
                            std::uint32_t* blockIndex, std::uint32_t* written,
                            std::uint32_t limit) {
    if (!ctx.state || !written) return;
    StreamState& state = *ctx.state;
    if (state.position >= ctx.streamEnd) {
        if (io.fillChannel) {
            for (std::int32_t i = 0; i < ctx.channelCount; ++i) {
                io.fillChannel(i);
            }
        }
        state.position = 0;
    }
    if (*written >= limit) return;
    const std::int32_t streamRemaining =
        std::max<std::int32_t>(0, ctx.streamEnd - state.position);
    const std::int32_t stateRemaining = std::max<std::int32_t>(0, state.remaining);
    const std::uint32_t outputRemaining = limit - *written;
    std::uint32_t chunk = std::min<std::uint32_t>(
        outputRemaining,
        static_cast<std::uint32_t>(std::min(streamRemaining, stateRemaining)));
    if (chunk == 0) return;
    if (io.copyToOutput) io.copyToOutput(*written, chunk);
    *written += chunk;
    state.remaining -= static_cast<std::int32_t>(chunk);
    state.position += static_cast<std::int32_t>(chunk);
    if (state.position >= ctx.streamEnd) {
        if (blockIndex) ++(*blockIndex);
        if (io.advanceBlock) io.advanceBlock();
    }
}

void readStreamChunk(StreamBlockCursor& cursor, const FetchBlock& fetch,
                     const CopyWords& copy, std::uint32_t* destination,
                     std::uint32_t* written, std::uint32_t limit,
                     std::uint32_t absoluteLimit) {
    if (!written || !destination) return;
    if (cursor.offset == 0) {
        if (!fetch) return;
        cursor.data = fetch(cursor);
        if (!cursor.data) return;
    }
    if (!cursor.data || cursor.length == 0) return;
    if (cursor.offset >= cursor.length) cursor.offset = 0;
    const std::uint32_t blockRemaining = cursor.length - cursor.offset;
    const std::uint32_t outputRemaining = *written < limit ? limit - *written : 0;
    const std::uint32_t absoluteRemaining =
        cursor.absolutePosition < absoluteLimit
            ? absoluteLimit - cursor.absolutePosition
            : 0;
    const std::uint32_t chunk =
        std::min(blockRemaining, std::min(outputRemaining, absoluteRemaining));
    if (chunk == 0) return;
    if (copy) {
        copy(cursor.data + cursor.offset, destination + *written, chunk);
    } else {
        std::memcpy(destination + *written, cursor.data + cursor.offset,
                    static_cast<std::size_t>(chunk) * sizeof(std::uint32_t));
    }
    *written += chunk;
    cursor.offset += chunk;
    if (cursor.offset >= cursor.length) {
        cursor.offset = 0;
        cursor.absolutePosition += cursor.length;
    }
}

void consumeStreamChunkWithHook(StreamBlockCursor& cursor, const FetchBlock& fetch,
                                StreamConsumeHooks& hooks, std::uint32_t* written) {
    if (!written) return;
    if (cursor.offset == 0) {
        if (!fetch) return;
        cursor.data = fetch(cursor);
    }
    if (!cursor.data) return;
    const std::uint32_t before = cursor.offset;
    if (hooks.hook) hooks.hook(cursor, &cursor.offset, cursor.length);
    if (cursor.offset > before) {
        const std::uint32_t count = cursor.offset - before;
        if (hooks.processRange) {
            hooks.processRange(cursor.data, before, count);
        }
        *written += count;
    }
    if (cursor.offset >= cursor.length) {
        cursor.offset = 0;
        cursor.absolutePosition += cursor.length;
    }
}

void asyncBufferStep(AsyncBufferStepState& state, AsyncBufferStepHooks& hooks,
                     std::uint32_t step, std::uint32_t a, std::uint32_t b,
                     std::uint32_t c, std::uint32_t completed) {
    if (!state.prepared) {
        if (!hooks.prepare || !hooks.prepare(state.buffer)) return;
        state.prepared = true;
    }
    if (hooks.process) {
        hooks.process(state.buffer, state.requested, step, a, b, c);
    }
    if (completed <= state.requested) {
        state.prepared = false;
        state.requested = 0;
    }
}

void asyncBufferProcess(AsyncBufferProcessState& state,
                        AsyncBufferProcessHooks& hooks) {
    if (!state.started) {
        if (hooks.begin && !hooks.begin()) return;
        state.started = true;
        state.completed = 0;
    }
    if (state.stage != 0) {
        if (hooks.finish) hooks.finish();
        state.stage = 0;
    }
    const std::uint32_t count = std::min<std::uint32_t>(
        state.channelCount, static_cast<std::uint32_t>(state.channels.size()));
    for (std::uint32_t i = 0; i < count; ++i) {
        AsyncChannelRecord& rec = state.channels[i];
        if (!rec.active || !rec.source || rec.elements == 0) continue;
        const std::uint32_t targetIndex = state.bufferIndex & 1u;
        std::uint32_t* dst = rec.buffers[targetIndex];
        if (!dst) continue;
        const std::uint32_t divisor = rec.divisor ? rec.divisor : rec.elements;
        const std::uint32_t product = rec.factor * rec.elements;
        const std::uint32_t start = divisor ? product % divisor : 0;
        for (std::uint32_t j = 0; j < rec.elements; ++j) {
            dst[j] = rec.source[(start + j) % std::max<std::uint32_t>(1, rec.elements)];
        }
        if (hooks.processChannel) hooks.processChannel(rec, targetIndex);
    }
    state.completed = state.requested;
    if (state.completed >= state.requested) {
        state.bufferIndex ^= 1u;
    }
    if (hooks.finish) hooks.finish();
}

int processMediaLayerBlocks(MediaLayerContext& ctx,
                            const std::function<bool(std::uint32_t)>& processBlock) {
    for (std::uint32_t i = 0; i < ctx.channelCount; ++i) {
        if (i >= ctx.channels.size()) break;
        MediaLayerBlock& block = ctx.channels[i];
        if (!block.active) continue;
        if (processBlock && !processBlock(i)) return 0;
        if (ctx.blockSpan > 0) {
            const std::uint32_t length =
                (ctx.iteration == 0) ? ctx.blockSpan
                                     : (ctx.wrapCount % ctx.blockSpan);
            block.blockOffset += length;
        }
    }
    const std::uint32_t next = ctx.iteration + 1;
    ctx.iteration = next;
    ctx.currentBlock = next;
    return next < ctx.limit ? 3 : 4;
}

void resetPlaybackLoopState(PlaybackLoopState& ctx) {
    ctx.stateField148 = 0;
    if (!ctx.state452) return;
    if (ctx.repeatCount340 >= 2) {
        ctx.state452->limit28 = 1;
    } else if (!ctx.source344) {
        ctx.state452->limit28 = 0;
    } else if (ctx.mode332 != 1) {
        ctx.state452->limit28 = ctx.source344->value12;
    } else {
        ctx.state452->limit28 = ctx.source344->value76;
    }
    ctx.state452->zero20 = 0;
}

bool prepareMediaLayerState(MediaLayerPreparationContext& ctx) {
    ctx.currentBlock = 0;
    if (!ctx.successFlag) return true;
    if (!ctx.layerReady || !ctx.signReady || !ctx.signBase) {
        *ctx.successFlag = false;
        return false;
    }
    if (!ctx.buffer) {
        if (!ctx.allocate && !ctx.allocateBuffer) {
            *ctx.successFlag = false;
            return false;
        }
        if (ctx.allocate) {
            ctx.buffer = ctx.allocate(static_cast<std::size_t>(ctx.channelCount) * 0x18);
        }
        if (!ctx.buffer) {
            *ctx.successFlag = false;
            return false;
        }
    }
    for (std::uint32_t i = 0; i < ctx.channelCount; ++i) {
        if (i >= ctx.records.size()) {
            *ctx.successFlag = false;
            return false;
        }
        MediaLayerPreparationRecord& rec = ctx.records[i];
        const std::int16_t* v = rec.validation;
        const std::int8_t* sign = rec.signByte;
        if (!sign) {
            sign = reinterpret_cast<const std::int8_t*>(ctx.signBase) + i * 0x100;
        }
        if (!v || v[0] == 0 || v[1] == 0 || v[16] == 0 || v[8] == 0 ||
            v[9] == 0 || v[2] == 0 || (sign && *sign < 0)) {
            *ctx.successFlag = false;
            return false;
        }
        // New buffer layout: header word at +0, then 5 ints per record at +4.
        const std::size_t baseWord = 1 + static_cast<std::size_t>(i) * 6;
        for (int j = 0; j < 5; ++j) {
            ctx.buffer[baseWord + j] =
                static_cast<std::uint32_t>(static_cast<std::int32_t>(rec.fields[j]));
        }
    }
    *ctx.successFlag = true;
    ctx.currentBlock = 0;
    return true;
}

void copyBlocksAndPadWithLastByte(std::uint32_t blockCount,
                                  std::uint32_t copyBytes,
                                  std::uint32_t targetBlockBytes,
                                  const std::uint8_t* const* sourceBlocks,
                                  std::uint8_t* const* destinationBlocks) {
    if (!sourceBlocks || !destinationBlocks) return;
    const std::uint32_t padBytes =
        targetBlockBytes > copyBytes ? targetBlockBytes - copyBytes : 0;
    for (std::uint32_t i = 0; i < blockCount; ++i) {
        const std::uint8_t* src = sourceBlocks[i];
        std::uint8_t* dst = destinationBlocks[i];
        if (!src || !dst) continue;
        if (copyBytes > 0) std::memcpy(dst, src, copyBytes);
        if (padBytes > 0 && copyBytes > 0) {
            std::memset(dst + copyBytes, dst[copyBytes - 1], padBytes);
        }
    }
}

void processInputToOutputBlocks(InputOutputBlockState& state,
                                const std::uint32_t* input,
                                std::uint32_t inputCount,
                                std::uint32_t* inputPos,
                                std::uint32_t* outputPos,
                                std::uint32_t outputLimit,
                                const std::uint32_t* const* repeatSources,
                                std::uint32_t copyLimit) {
    if (!inputPos || !outputPos) return;
    std::uint32_t in = *inputPos;
    std::uint32_t out = *outputPos;
    while (in < inputCount && out < outputLimit && input) {
        if (!state.accumulator || state.accumulatorCapacity == 0) break;
        const std::uint32_t space = state.accumulatorCapacity - state.accumulatorUsed;
        if (space == 0) {
            const std::uint32_t pad = state.accumulatorCapacity - state.accumulatorUsed;
            if (pad > 0 && state.lastBlockSize > 0) {
                for (std::uint32_t j = 0; j < pad; ++j) {
                    state.accumulator[state.accumulatorUsed + j] =
                        state.accumulator[j % state.lastBlockSize];
                }
                state.accumulatorUsed = state.accumulatorCapacity;
            }
            bool emitted = true;
            if (state.emitOutput) {
                emitted = state.emitOutput(state.accumulator, state.accumulatorCapacity);
            }
            if (!emitted) break;
            state.lastBlockSize = state.accumulatorCapacity;
            state.accumulatorUsed = 0;
            ++out;
            continue;
        }
        const std::uint32_t take = std::min(space, inputCount - in);
        if (state.writeInput) {
            state.writeInput(input + in, take);
        } else {
            std::memcpy(state.accumulator + state.accumulatorUsed, input + in,
                        static_cast<std::size_t>(take) * sizeof(std::uint32_t));
        }
        state.accumulatorUsed += take;
        in += take;
    }
    if (in >= inputCount && state.accumulatorUsed == 0) {
        const std::uint32_t count = std::min<std::uint32_t>(
            state.channelCount,
            std::min(static_cast<std::uint32_t>(state.channelTargets.size()),
                     repeatSources ? static_cast<std::uint32_t>(state.channelCount) : 0));
        for (std::uint32_t i = 0; i < count && repeatSources; ++i) {
            if (!state.channelTargets[i] || !repeatSources[i]) continue;
            std::uint32_t words = copyLimit;
            if (i < state.channelStride.size() && state.channelStride[i] > 0) {
                words = std::min(words, state.channelStride[i]);
            }
            if (words > 0) {
                std::memcpy(state.channelTargets[i], repeatSources[i],
                            static_cast<std::size_t>(words) * sizeof(std::uint32_t));
            }
        }
    }
    *inputPos = in;
    *outputPos = out;
}

void deinterleaveRgbaToPlanarRgbRows(const std::uint8_t* const* srcRows,
                                     std::uint8_t* const* planeRowsR,
                                     std::uint8_t* const* planeRowsG,
                                     std::uint8_t* const* planeRowsB,
                                     int startRow, int rowCount, int width) {
    if (!srcRows || rowCount <= 0 || width <= 0) return;
    for (int y = 0; y < rowCount; ++y) {
        const std::uint8_t* src = srcRows[y];
        if (!src) continue;
        const int row = startRow + y;
        std::uint8_t* r = planeRowsR ? planeRowsR[row] : nullptr;
        std::uint8_t* g = planeRowsG ? planeRowsG[row] : nullptr;
        std::uint8_t* b = planeRowsB ? planeRowsB[row] : nullptr;
        for (int x = 0; x < width; ++x) {
            const std::uint8_t* p = src + static_cast<std::size_t>(x) * 4;
            if (r) r[x] = p[0];
            if (g) g[x] = p[1];
            if (b) b[x] = p[2];
        }
    }
}

void initRgbToYuvCoefficientTable(RgbToYuvTables& table) {
    for (int i = 0; i < RgbToYuvTables::kEntries; ++i) {
        const std::int32_t v = static_cast<std::int32_t>(i);
        table.entries[0][i] = v * 19595;
        table.entries[1][i] = v * 38470;
        table.entries[2][i] = v * 7471 + 32768;
        table.entries[3][i] = v * -11058;
        table.entries[4][i] = v * -21710;
        table.entries[5][i] = (v << 15) + 8421375;
        table.entries[6][i] = v * -27439;
        table.entries[7][i] = v * -5329;
    }
}

void packedRgbaToLumaYPlane(const RgbToYuvTables& table,
                            const std::uint8_t* const* srcRows,
                            std::uint8_t* const* dstRows,
                            int startRow, int rowCount, int width) {
    if (!srcRows || !dstRows || rowCount <= 0 || width <= 0) return;
    for (int y = 0; y < rowCount; ++y) {
        const std::uint8_t* src = srcRows[y];
        std::uint8_t* dst = dstRows[startRow + y];
        if (!src || !dst) continue;
        for (int x = 0; x < width; ++x) {
            const std::uint8_t* p = src + static_cast<std::size_t>(x) * 4;
            const std::int32_t sum = table.entries[0][p[0]] +
                                     table.entries[1][p[1]] +
                                     table.entries[2][p[2]];
            dst[x] = static_cast<std::uint8_t>(
                static_cast<std::uint32_t>(sum) >> 16);
        }
    }
}

void interleavePlanarComponentsToPackedRgbaRows(
    const std::uint8_t* const* srcRows,
    std::uint8_t* const* dstRows,
    int startRow, int rowCount, int width, int componentStride) {
    if (!srcRows || !dstRows || rowCount <= 0 || width <= 0) return;
    for (int y = 0; y < rowCount; ++y) {
        const std::uint8_t* src = srcRows[y];
        std::uint8_t* dst = dstRows[startRow + y];
        if (!src || !dst) continue;
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < 4; ++c) {
                dst[static_cast<std::size_t>(x) * 4 + c] = *src;
                src += componentStride;
            }
        }
    }
}

std::size_t pcmStreamFrames(const PcmStreamer& streamer) {
    if (streamer.channels == 0) return 0;
    return streamer.pcm.size() / streamer.channels;
}

namespace {

bool uploadNextPcmChunk(PcmStreamer& streamer, std::uint32_t bufferId,
                        const PcmUpload& upload) {
    const std::size_t totalFrames = pcmStreamFrames(streamer);
    if (totalFrames == 0) return false;
    if (streamer.cursorFrames >= totalFrames) {
        if (!streamer.loop) return false;
        streamer.cursorFrames = 0;
    }
    const std::size_t remaining = totalFrames - streamer.cursorFrames;
    const std::size_t take = std::min<std::size_t>(streamer.chunkFrames, remaining);
    if (take == 0) return false;
    const std::size_t sampleOffset = streamer.cursorFrames * streamer.channels;
    const std::size_t sampleCount = take * streamer.channels;
    if (sampleOffset + sampleCount > streamer.pcm.size()) return false;
    if (!upload || !upload(bufferId, streamer.pcm.data() + sampleOffset, sampleCount,
                           streamer.sampleRate, streamer.channels)) {
        return false;
    }
    streamer.cursorFrames += take;
    if (streamer.cursorFrames >= totalFrames) {
        streamer.cursorFrames = streamer.loop ? 0 : totalFrames;
    }
    return true;
}

} // namespace

bool primePcmBuffers(PcmStreamer& streamer, const PcmUpload& upload,
                     const PcmQueue& queue) {
    bool anyQueued = false;
    for (std::size_t i = 0; i < streamer.bufferIds.size(); ++i) {
        if (streamer.queued[i]) {
            anyQueued = true;
            continue;
        }
        if (streamer.bufferIds[i] == 0) streamer.bufferIds[i] = static_cast<std::uint32_t>(i + 1);
        if (!uploadNextPcmChunk(streamer, streamer.bufferIds[i], upload)) continue;
        if (!queue || !queue(streamer.bufferIds[i])) continue;
        streamer.queued[i] = true;
        anyQueued = true;
    }
    return anyQueued;
}

int updateAndRefillPcmStream(PcmStreamer& streamer,
                             const std::function<int()>& unqueueProcessed,
                             bool sourcePlaying, const PcmUpload& upload,
                             const PcmQueue& queue) {
    if (!sourcePlaying) return 0;
    int processed = unqueueProcessed ? unqueueProcessed() : 0;
    if (processed <= 0) return 0;
    int refilled = 0;
    for (std::size_t i = 0; i < streamer.bufferIds.size() && processed > 0; ++i) {
        if (!streamer.queued[i]) continue;
        streamer.queued[i] = false;
        --processed;
        if (uploadNextPcmChunk(streamer, streamer.bufferIds[i], upload) &&
            queue && queue(streamer.bufferIds[i])) {
            streamer.queued[i] = true;
            ++refilled;
        }
    }
    return refilled;
}

bool checkByteAt1ccIsZero(const TheoraFlagState& state) {
    return state.byte1cc == 0;
}

int surfaceTotalBytes(const SurfaceLayout& surface) {
    return surface.width * surface.height * surface.bytesPerPixel();
}

int surfaceRowPitch(const SurfaceLayout& surface) {
    return surface.width * surface.bytesPerPixel();
}

} // namespace artemis::media::parity
