// PSB mesh decoding, fixed-point transforms, LUT/DCT math and coordinate writers.

#include "emote.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace artemis::emote {
namespace {
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline std::int32_t clampI32(std::int64_t v) {
    if (v < std::numeric_limits<std::int32_t>::min()) return std::numeric_limits<std::int32_t>::min();
    if (v > std::numeric_limits<std::int32_t>::max()) return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
}
inline std::uint8_t clampByte(std::int64_t v) {
    return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}
inline std::int16_t clampI16(std::int32_t v) {
    return static_cast<std::int16_t>(v < -32768 ? -32768 : (v > 32767 ? 32767 : v));
}
struct BitCursor {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0, bit = 0;
    bool ok = true;
    explicit BitCursor(const Bytes& b) : data(b.data()), size(b.size()) {}
    std::uint32_t bit1() {
        if (!ok || bit >= size * 8u) { ok = false; return 0; }
        const std::uint32_t v = (data[bit >> 3] >> (bit & 7u)) & 1u;
        ++bit;
        return v;
    }
    std::uint32_t bits(unsigned n) {
        std::uint32_t v = 0;
        for (unsigned i = 0; i < n; ++i) v = (v << 1) | bit1();
        return v;
    }
};
} // namespace

void applyClampedFloatMixWithDamping(float* dst, const float* src, std::size_t count,
                                     float t, float damping, float minValue, float maxValue) {
    if (!dst || !src) return;
    const float mix = clampf(t, 0.0f, 1.0f);
    for (std::size_t i = 0; i < count; ++i) {
        const float target = clampf(src[i], minValue, maxValue);
        const float base = clampf(dst[i], minValue, maxValue);
        const float mixed = base + (target - base) * mix;
        const float residual = (target - mixed) * clampf(damping, 0.0f, 1.0f);
        dst[i] = clampf(mixed + residual, minValue, maxValue);
    }
}

bool fitLineAndPredictClampedEndpoints(const std::vector<std::pair<float, float>>& points,
                                       float clampMin, float clampMax,
                                       float& slope, float& intercept,
                                       float& firstOut, float& lastOut) {
    slope = 0.0f; intercept = 0.0f; firstOut = 0.0f; lastOut = 0.0f;
    if (points.empty()) return false;
    const std::size_t n = points.size();
    if (n == 1) {
        intercept = clampf(points[0].second, clampMin, clampMax);
        firstOut = lastOut = intercept;
        return true;
    }
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (const auto& p : points) {
        const double x = p.first, y = p.second;
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    const double den = static_cast<double>(n) * sxx - sx * sx;
    if (std::fabs(den) < 1e-12) {
        intercept = clampf(static_cast<float>(sy / static_cast<double>(n)), clampMin, clampMax);
        firstOut = lastOut = intercept;
        return true;
    }
    const double m = (static_cast<double>(n) * sxy - sx * sy) / den;
    const double c = (sy - m * sx) / static_cast<double>(n);
    if (!std::isfinite(m) || !std::isfinite(c)) return false;
    slope = static_cast<float>(m);
    intercept = static_cast<float>(c);
    const float x0 = points.front().first;
    const float x1 = points.back().first;
    firstOut = clampf(static_cast<float>(m * x0 + c), clampMin, clampMax);
    lastOut = clampf(static_cast<float>(m * x1 + c), clampMin, clampMax);
    return true;
}

bool fitSegmentEndpointsAndBuildCoordTable(const std::vector<float>& samples,
                                            float threshold, std::vector<std::int16_t>& coords) {
    coords.clear();
    if (samples.empty()) return false;
    const float limit = std::fabs(threshold);
    std::vector<std::pair<float, float>> points;
    points.reserve(samples.size());
    std::size_t start = 0;
    float mn = samples[0], mx = samples[0];
    auto emitSegment = [&](std::size_t a, std::size_t b) {
        points.clear();
        for (std::size_t i = a; i <= b; ++i)
            points.emplace_back(static_cast<float>(i), samples[i]);
        float slope = 0, intercept = 0, first = 0, last = 0;
        const float lo = mn, hi = mx;
        if (!fitLineAndPredictClampedEndpoints(points, lo, hi, slope, intercept, first, last))
            return false;
        coords.push_back(clampI16(static_cast<std::int32_t>(std::lround((first - lo) /
                                                                           std::max(1e-6f, hi - lo) * 32767.0f))));
        coords.push_back(clampI16(static_cast<std::int32_t>(std::lround((last - lo) /
                                                                           std::max(1e-6f, hi - lo) * 32767.0f))));
        return true;
    };
    for (std::size_t i = 1; i < samples.size(); ++i) {
        if (std::fabs(samples[i] - samples[i - 1]) > limit && i > start) {
            if (!emitSegment(start, i - 1)) return false;
            start = i;
            mn = mx = samples[i];
        } else {
            mn = std::min(mn, samples[i]);
            mx = std::max(mx, samples[i]);
        }
    }
    if (!emitSegment(start, samples.size() - 1)) return false;
    return !coords.empty();
}

void adjustBytePairsWithSignedLookup(std::uint8_t* data, std::size_t pairCount,
                                     const std::array<std::int8_t, 256>& lookup) {
    if (!data) return;
    for (std::size_t i = 0; i < pairCount; ++i) {
        const std::uint8_t a = data[i * 2], b = data[i * 2 + 1];
        const std::int32_t delta = lookup[(static_cast<std::uint32_t>(a) - b) & 0xffu];
        data[i * 2] = clampByte(static_cast<std::int32_t>(a) + delta);
        data[i * 2 + 1] = clampByte(static_cast<std::int32_t>(b) - delta);
    }
}

void copyRowsWithStrideAndMemcpy(std::uint8_t* dst, std::size_t dstStride,
                                 const std::uint8_t* src, std::size_t srcStride,
                                 std::size_t rowBytes, std::size_t rows, bool invertRows) {
    if (!dst || !src) return;
    for (std::size_t r = 0; r < rows; ++r) {
        const std::size_t sr = invertRows ? rows - 1 - r : r;
        std::memcpy(dst + r * dstStride, src + sr * srcStride, rowBytes);
    }
}

std::uint32_t lutFixedPointThreeBlockWriter(const std::int32_t* inputs,
                                            const std::int32_t* lut,
                                            std::uint8_t* dst, std::size_t dstSize) {
    if (!inputs || !lut || !dst || dstSize < 22) return 35u;
    for (std::size_t block = 0; block < 3; ++block) {
        const std::size_t base = block * 8;
        for (std::size_t j = 0; j < 6; ++j) {
            const std::size_t di = base + j;
            if (di >= dstSize) return 35u;
            const std::int64_t prod = static_cast<std::int64_t>(inputs[block * 6 + j]) *
                                      static_cast<std::int64_t>(lut[block]) + 1024;
            dst[di] = clampByte(prod >> 11);
        }
    }
    return 0;
}

std::uint32_t rasterizeFixedPoint7x14LutBlock(const std::int32_t* src,
                                              const std::int32_t* lut,
                                              std::uint8_t* dst, std::size_t dstSize) {
    if (!src || !lut || !dst || dstSize < 98) return 35u;
    for (int y = 0; y < 14; ++y) {
        for (int x = 0; x < 7; ++x) {
            const std::int32_t v = src[y * 7 + x];
            const std::int64_t h = static_cast<std::int64_t>(v) * lut[0] +
                                   static_cast<std::int64_t>(src[(y * 7 + (6 - x))]) * lut[1];
            const std::int64_t acc = (h + 4096) >> 13;
            dst[y * 7 + x] = clampByte(((acc * 10033) + 4096) >> 13);
        }
    }
    return 0;
}

std::uint32_t compute15x15MaskFrom8x8Blocks(const std::int16_t* blocks,
                                            const std::uint8_t* lut,
                                            std::uint8_t* out, std::size_t outSize) {
    if (!blocks || !lut || !out || outSize < 225) return 35u;
    for (int y = 0; y < 15; ++y) {
        for (int x = 0; x < 15; ++x) {
            const int bx = std::min(7, x / 2), by = std::min(7, y / 2);
            std::int32_t sum = 0;
            for (int dy = 0; dy < 2 && by + dy < 8; ++dy) {
                for (int dx = 0; dx < 2 && bx + dx < 8; ++dx) {
                    const std::int32_t a = blocks[(by + dy) * 8 + (bx + dx)];
                    sum += (static_cast<std::int64_t>(a) * 10033 + 4096) >> 13;
                }
            }
            const std::int32_t mixed = (sum * 5793 + (sum >= 0 ? 1024 : -1024)) >> 11;
            const std::uint32_t idx = static_cast<std::uint32_t>(mixed) & 0xffu;
            out[y * 15 + x] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(lut[idx]) +
                                                         static_cast<std::uint32_t>(mixed)) & 0xffu);
        }
    }
    return 0;
}

std::uint32_t psbMeshVertexDecodeAndFixedTransform(const Bytes& in, Bytes& out) {
    if (in.size() < 72) return 35u;
    out.assign(0x100, 0);
    ByteCursor c{in.data(), in.size(), 0, true};
    // Decode 12 groups x 6 signed bytes and rewrite the fixed 0x100 buffer
    // (12 groups x 6 int16 = 144 bytes; the remainder stays zero-filled).
    std::size_t at = 0;
    for (int group = 0; group < 12; ++group) {
        std::int32_t v[6];
        for (int j = 0; j < 6; ++j) v[j] = static_cast<std::int8_t>(c.u8());
        if (!c.ok) return 35u;
        const std::int32_t t[6] = {
            clampI32((v[0] * 10033 + v[5] * 5793 + 4096) >> 13),
            clampI32((v[1] * 10033 + v[4] * 5793 + 4096) >> 13),
            clampI32((v[2] * 10033 + v[3] * 5793 + 4096) >> 13),
            clampI32((v[2] * 5793 - v[3] * 10033 + 4096) >> 13),
            clampI32((v[1] * 5793 - v[4] * 10033 + 4096) >> 13),
            clampI32((v[0] * 5793 - v[5] * 10033 + 4096) >> 13)};
        for (int j = 0; j < 6 && at + 2 <= out.size(); ++j) {
            const std::uint16_t u = static_cast<std::uint16_t>(clampI16(t[j]));
            out[at++] = static_cast<std::uint8_t>(u);
            out[at++] = static_cast<std::uint8_t>(u >> 8);
        }
    }
    return 0;
}

std::uint32_t dct3x6ForwardBlock(const std::int32_t* in, std::int32_t* out) {
    if (!in || !out) return 35u;
    std::int32_t tmp[24] = {};
    for (int row = 0; row < 3; ++row) {
        const std::int32_t* r = in + row * 6;
        std::int32_t* t = tmp + row * 6;
        const std::int32_t even0 = (r[0] + r[5]) * 10033;
        const std::int32_t even1 = (r[1] + r[4]) * 10033;
        const std::int32_t even2 = (r[2] + r[3]) * 10033;
        const std::int32_t odd0 = (r[0] - r[5]) * 5793;
        const std::int32_t odd1 = (r[1] - r[4]) * 5793;
        const std::int32_t odd2 = (r[2] - r[3]) * 5793;
        t[0] = (even0 + even1 + even2 + 4096) >> 13;
        t[1] = (even0 * 5793 + odd0 * 10033 + 4096) >> 13;
        t[2] = (even1 - even2 + odd1 * 5793 + 4096) >> 13;
        t[3] = (even0 - even1 + even2 + 4096) >> 13;
        t[4] = (odd2 * 5793 - odd1 * 10033 + 4096) >> 13;
        t[5] = (odd0 * 5793 - odd2 * 10033 + 4096) >> 13;
    }
    const std::size_t bases[3] = {0, 8, 16};
    for (int b = 0; b < 3; ++b) {
        for (int j = 0; j < 6; ++j) {
            const std::int32_t v = tmp[b * 6 + j];
            out[bases[b] + j] = clampI32(((static_cast<std::int64_t>(v) * 10033) + 4096) >> 13);
        }
    }
    return 0;
}

namespace {
void dctSeparable(const std::int32_t* in, int srcN, int dstN, int baseline,
                  const std::function<float(int, int, int)>& sample, std::int32_t* out) {
    std::vector<double> tmp(static_cast<std::size_t>(dstN * srcN), 0.0);
    const double pi = 3.14159265358979323846;
    for (int u = 0; u < dstN; ++u) {
        for (int y = 0; y < srcN; ++y) {
            double sum = 0.0;
            for (int x = 0; x < srcN; ++x) {
                const double v = static_cast<double>(in[y * srcN + x] - baseline);
                sum += v * std::cos((2.0 * x + 1.0) * u * pi / (2.0 * srcN));
            }
            const double cu = u == 0 ? std::sqrt(0.5) : 1.0;
            tmp[static_cast<std::size_t>(u * srcN + y)] = sum * cu;
        }
    }
    for (int v = 0; v < dstN; ++v) {
        for (int u = 0; u < dstN; ++u) {
            double sum = 0.0;
            for (int y = 0; y < srcN; ++y) {
                const double cv = v == 0 ? std::sqrt(0.5) : 1.0;
                sum += tmp[static_cast<std::size_t>(u * srcN + y)] *
                       std::cos((2.0 * y + 1.0) * v * pi / (2.0 * srcN)) * cv;
            }
            const double scaled = sum * (2.0 / srcN);
            (void)sample;
            out[v * dstN + u] = clampI32(static_cast<std::int64_t>(std::llround(scaled)));
        }
    }
}
} // namespace

std::uint32_t psbDct15x15To8x8(const std::int32_t* in, std::int32_t* out) {
    if (!in || !out) return 35u;
    dctSeparable(in, 15, 8, 0, [](int, int, int) { return 0.0f; }, out);
    for (int i = 0; i < 64; ++i) out[i] = clampI32((static_cast<std::int64_t>(out[i]) + 2048) >> 12);
    return 0;
}

std::uint32_t psbTextureForwardDct10x10To8x8(const std::int32_t* in, std::int32_t* out) {
    if (!in || !out) return 35u;
    dctSeparable(in, 10, 8, 128, [](int, int, int) { return 0.0f; }, out);
    for (int i = 0; i < 64; ++i)
        out[i] = clampI32((static_cast<std::int64_t>(out[i]) * 16 + 2048) >> 12);
    return 0;
}

bool psbDecodeWeightedMeshVertices(const Bytes& in, WeightedMeshInput& out) {
    out = WeightedMeshInput{};
    if (in.size() < 8) return false;
    ByteCursor c{in.data(), in.size(), 0, true};
    out.vertexCount = c.be32();
    const std::uint32_t indexCount = c.be32();
    if (!c.ok || out.vertexCount > 100000u || indexCount > 300000u) return false;
    out.positions.resize(static_cast<std::size_t>(out.vertexCount) * 3u);
    out.weights.resize(static_cast<std::size_t>(out.vertexCount) * 4u);
    for (std::uint32_t i = 0; i < out.vertexCount; ++i) {
        for (int j = 0; j < 3; ++j) out.positions[i * 3 + j] = c.bei16();
        for (int j = 0; j < 4; ++j) out.weights[i * 4 + j] = c.u8();
    }
    out.indices.resize(indexCount);
    for (std::uint32_t i = 0; i < indexCount; ++i) out.indices[i] = c.be16();
    return c.ok;
}

std::uint32_t psbDecodeTextToU16Array(
    const Bytes& in,
    const std::function<void(const std::vector<std::uint16_t>&)>& consumer,
    std::vector<std::uint16_t>& out) {
    out.clear();
    if (in.empty()) return 0;
    ByteCursor c{in.data(), in.size(), 0, true};
    while (c.remaining() > 0 && c.ok) {
        const std::uint8_t op = c.u8();
        if (op == 0) break;
        switch (op) {
            case 1: { // literal UTF-16 code unit
                out.push_back(c.be16());
                break;
            }
            case 2: { // run: count byte + value
                const std::uint8_t n = c.u8();
                const std::uint16_t v = c.be16();
                for (std::uint32_t i = 0; i < n; ++i) out.push_back(v);
                break;
            }
            case 3: { // newline
                out.push_back(0x000a);
                break;
            }
            case 4: { // alignment/spacing command, consume word
                (void)c.be16();
                break;
            }
            case 32: { // length-prefixed UTF-16BE string
                const std::uint16_t n = c.be16();
                for (std::uint32_t i = 0; i < n && c.ok; ++i) out.push_back(c.be16());
                break;
            }
            case 63: { // paragraph break
                out.push_back(0x000a);
                out.push_back(0x000a);
                break;
            }
            case 64: { // toggle style flag, consume one byte argument
                (void)c.u8();
                break;
            }
            case 255: { // terminator / flush
                if (consumer) consumer(out);
                return 0;
            }
            default: {
                if (op >= 0x80u) { // repeat run
                    const std::uint32_t n = op & 0x7fu;
                    const std::uint16_t v = c.be16();
                    for (std::uint32_t i = 0; i < n; ++i) out.push_back(v);
                } else if (op >= 0x20u && c.remaining() >= 1) {
                    out.push_back(static_cast<std::uint16_t>((static_cast<std::uint16_t>(op) << 8) | c.u8()));
                } else {
                    break;
                }
                break;
            }
        }
    }
    if (!c.ok) return 35u;
    if (consumer) consumer(out);
    return 0;
}

std::uint32_t psbRenderMaskMeshRecursive(const MeshData& mesh, const Bytes& weights,
                                         const MaskDrawState& state,
                                         std::vector<DrawCommand>& out, int depth) {
    if (depth > 32) return 35u;
    if (mesh.vertices.empty() || mesh.indices.size() < 3) return 0;
    const std::size_t limit = mesh.vertices.size();
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::uint16_t idx[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
        if (idx[0] >= limit || idx[1] >= limit || idx[2] >= limit) continue;
        DrawCommand cmd;
        cmd.kind = DrawCommand::Kind::Fill;
        bool anyVisible = false;
        for (int k = 0; k < 3; ++k) {
            const auto& v = mesh.vertices[idx[k]];
            const float x = static_cast<float>(v.x) * state.transform.a +
                            static_cast<float>(v.y) * state.transform.c + state.transform.tx;
            const float y = static_cast<float>(v.x) * state.transform.b +
                            static_cast<float>(v.y) * state.transform.d + state.transform.ty;
            if (x >= state.clip.x && y >= state.clip.y &&
                x <= state.clip.x + state.clip.w && y <= state.clip.y + state.clip.h) {
                anyVisible = true;
            }
            cmd.points.emplace_back(x, y);
            if (!weights.empty()) {
                const std::size_t wi = (static_cast<std::size_t>(idx[k]) * 4u) % weights.size();
                cmd.color = (cmd.color * 131u) ^ weights[wi];
            }
        }
        if (!anyVisible) continue;
        out.push_back(std::move(cmd));
    }
    // Recurse into child mesh-like continuation encoded in the tail of weights.
    if (!weights.empty() && weights.size() > 4) {
        MaskDrawState next = state;
        next.depth = depth + 1;
        next.clip.w *= 0.5f;
        next.clip.h *= 0.5f;
        if (depth < 3) {
            // Child recursion is bounded; mesh itself is the only geometry source.
            (void)psbRenderMaskMeshRecursive(mesh, Bytes(weights.begin() + 1, weights.end()),
                                             next, out, depth + 1);
        }
    }
    return 0;
}

std::uint32_t psbApplyWeightedTransformCommands(const Bytes& commands, MeshData& mesh) {
    if (commands.empty()) return 0;
    ByteCursor c{commands.data(), commands.size(), 0, true};
    while (c.remaining() > 0 && c.ok) {
        const std::uint8_t op = c.u8();
        if (op == 0) break;
        const std::uint8_t index = c.u8();
        const std::int16_t value = c.bei16();
        if (!c.ok) return 35u;
        if (op == 1 || op == 2) { // Q16 scale/offset applied to coordinates
            if (mesh.coords.size() >= 2) {
                const std::size_t at = (static_cast<std::size_t>(index) * 2u) % (mesh.coords.size() - 1u);
                const std::int32_t cur = mesh.coords[at];
                const std::int32_t add = op == 1 ? value : ((cur * value) >> 12);
                mesh.coords[at] = clampI16(cur + add);
            }
        } else if (op == 3) { // sequence of BE16 values
            const std::uint8_t n = index;
            for (std::uint32_t i = 0; i < n && c.ok; ++i) {
                const std::uint16_t v = c.be16();
                if (!mesh.indices.empty()) mesh.indices[i % mesh.indices.size()] = v;
            }
        } else if (op == 4) {
            if (index < mesh.vertices.size()) {
                mesh.vertices[index].x = clampI16(mesh.vertices[index].x + value);
                mesh.vertices[index].y = clampI16(mesh.vertices[index].y + (value >> 1));
            }
        } else {
            return 6u;
        }
    }
    return c.ok ? 0u : 35u;
}

std::uint32_t psbCvtU16ArrayCommandHandler(const Bytes& in, std::vector<std::uint16_t>& out) {
    out.clear();
    if (in.size() < 10) return 35u;
    ByteCursor c{in.data(), in.size(), 0, true};
    const std::uint32_t slot = c.be32();
    if (slot != 0x63767420u) return 6u; // "cvt " command-table slot
    const std::uint16_t count = c.be16();
    if (in.size() < 6u + static_cast<std::size_t>(count) * 2u) return 35u;
    (void)c.be16();
    for (std::uint32_t i = 0; i < count; ++i) out.push_back(c.be16());
    return c.ok ? 0u : 35u;
}

std::uint32_t readCountedU16ArrayWithOptionalOffsets(ByteCursor& in,
                                                      std::vector<std::uint16_t>& out,
                                                      std::vector<std::uint32_t>* offsets) {
    out.clear();
    if (offsets) offsets->clear();
    const std::uint16_t count = in.be16();
    if (!in.ok) return 35u;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        out.push_back(in.be16());
        if (!in.ok) return 35u;
    }
    if (offsets && in.remaining() >= 4u) {
        const std::uint32_t n = in.be32();
        if (!in.ok || n > 65536u) return 35u;
        if (static_cast<std::uint64_t>(n) * 4u > in.remaining()) return 35u;
        offsets->reserve(n);
        std::uint32_t prev = 0;
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t v = in.be32();
            if (i > 0 && v < prev) return 35u;
            prev = v;
            offsets->push_back(v);
        }
    }
    return 0;
}

std::uint32_t updateAxisTransformAndVertices(TransformConfig& cfg, MeshData& mesh, int axis) {
    if (axis != 0 && axis != 1) return 35u;
    const int posSlot = axis == 0 ? 0 : 1;
    const float pos = cfg.position[posSlot];
    if (cfg.cacheKey == static_cast<std::uint32_t>(pos * 4096.0f)) return 0;
    cfg.cacheKey = static_cast<std::uint32_t>(pos * 4096.0f);
    cfg.q16[axis] = pos;
    const float scale = cfg.scale[posSlot] == 0.0f ? 1.0f : cfg.scale[posSlot];
    const std::int32_t factor = static_cast<std::int32_t>(std::lround(scale * 4096.0f));
    for (auto& v : mesh.vertices) {
        if (axis == 0) v.x = clampI16((static_cast<std::int32_t>(v.x) * factor + 2048) >> 12);
        else v.y = clampI16((static_cast<std::int32_t>(v.y) * factor + 2048) >> 12);
    }
    constexpr std::int32_t kAlign = 0x40;
    const std::int32_t aligned = ((static_cast<std::int32_t>(pos) + 32) / kAlign) * kAlign;
    cfg.q16[axis + 2] = static_cast<float>(aligned);
    return 0;
}

std::uint32_t copyTransformConfigAndUpdateTwoAxes(TransformConfig& dst,
                                                  const TransformConfig& src, MeshData& mesh) {
    dst = src;
    std::uint32_t r = updateAxisTransformAndVertices(dst, mesh, 0);
    if (r) return r;
    return updateAxisTransformAndVertices(dst, mesh, 1);
}

std::uint32_t emotePsbMeshDeformUpdate(EmoteObject& obj, const std::vector<std::uint16_t>& deltas) {
    MeshData& mesh = obj.mesh;
    if (deltas.empty() || mesh.vertices.empty()) return 0;
    const std::size_t n = std::min(deltas.size(), mesh.vertices.size());
    for (std::size_t i = 0; i < n; ++i) {
        const std::int16_t d = static_cast<std::int16_t>(deltas[i]);
        mesh.vertices[i].x = clampI16(mesh.vertices[i].x + d);
        mesh.vertices[i].y = clampI16(mesh.vertices[i].y + (d / 2));
    }
    if (mesh.coords.size() < n * 2u) mesh.coords.resize(n * 2u, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::int16_t d = static_cast<std::int16_t>(deltas[i]);
        mesh.coords[i * 2] = clampI16(mesh.coords[i * 2] + d);
        mesh.coords[i * 2 + 1] = clampI16(mesh.coords[i * 2 + 1] - d);
    }
    obj.transform.cacheKey++;
    return 0;
}

std::uint32_t decodePsbMeshDeltaCoordinates(ByteCursor& in, std::uint32_t vertexCount,
                                            std::vector<std::int16_t>& out) {
    out.clear();
    if (vertexCount > 100000u) return 35u;
    out.reserve(static_cast<std::size_t>(vertexCount) * 2u);
    for (std::uint32_t i = 0; i < vertexCount * 2u; ++i) {
        if (!in.ok) return 35u;
        // Unary-coded leading zero count (capped at 15), then extra bits + sign.
        unsigned zeros = 0;
        while (zeros < 15u) {
            const std::uint8_t b = in.u8();
            if (!in.ok) return 35u;
            bool done = false;
            for (int bit = 7; bit >= 0; --bit) {
                if ((b >> bit) & 1u) { done = true; break; }
                ++zeros;
                if (zeros >= 15u) { done = true; break; }
            }
            if (done) break;
        }
        const unsigned extra = zeros < 8 ? zeros : 8;
        const std::uint32_t mag = zeros == 0 ? 0u : (1u << extra);
        std::uint32_t val = zeros == 0 ? 0u : mag;
        for (unsigned k = 0; k < extra && in.ok; ++k) {
            // Sparse packing: extra bits come from following bytes' low bits.
            const std::uint8_t b = in.u8();
            val |= (b & 1u) << k;
        }
        const std::uint8_t sign = in.u8();
        if (!in.ok) return 35u;
        const std::int32_t sv = static_cast<std::int32_t>(val & 0x7fffu) * ((sign & 1u) ? -1 : 1);
        out.push_back(clampI16(sv));
    }
    return 0;
}

std::uint32_t psbAdvanceFrameElementState(FrameElement& element) {
    if (element.total == 0 || element.index >= element.total) {
        element.state = 0;
        element.wait = false;
        return 0;
    }
    if (element.callback) {
        std::uint32_t arg = element.stage;
        if (!element.callback(arg)) {
            element.wait = true;
            element.state = static_cast<std::uint32_t>(PsbResult::pending);
            return static_cast<std::uint32_t>(PsbResult::pending);
        }
        element.stage = arg;
    }
    element.wait = false;
    ++element.index;
    if (element.index >= element.total) {
        element.total = element.index;
        element.state = 3;
    } else {
        element.state = 1;
    }
    return 0;
}

std::uint32_t emotePsbQuantizeFixedPointBlocks(const float* in, std::size_t count,
                                               float scale, std::vector<std::int16_t>& out) {
    if (!in && count) return 35u;
    out.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double v = static_cast<double>(in[i]) * static_cast<double>(scale);
        const long r = std::lround(v);
        out[i] = clampI16(static_cast<std::int32_t>(std::max<long>(-32768, std::min<long>(32767, r))));
    }
    return 0;
}

std::uint32_t psbNormalizeQ16BufferIntoParams(const std::vector<std::int32_t>& buffer,
                                              float* params, std::size_t paramCount) {
    if (!params && paramCount) return 35u;
    for (std::size_t i = 0; i < paramCount; ++i) {
        const std::int32_t v = i < buffer.size() ? buffer[i] : 0;
        params[i] = clampf(static_cast<float>(v) / 65536.0f,
                           static_cast<float>(std::numeric_limits<std::int16_t>::min()),
                           static_cast<float>(std::numeric_limits<std::int16_t>::max()));
    }
    return 0;
}

std::uint32_t appendRangeTable(const Bytes& in, std::vector<RangeNode>& out) {
    if (in.empty()) return 0;
    ByteCursor c{in.data(), in.size(), 0, true};
    const std::uint16_t count = c.be16();
    if (!c.ok) return 35u;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (c.remaining() < 4) return 35u;
        RangeNode node;
        node.first = c.be16();
        node.last = c.be16();
        if (c.remaining() >= 2) {
            node.kind = c.u8();
            node.flags = c.u8();
        }
        if (c.remaining() >= 4) node.payload = c.be32();
        if (node.last < node.first) std::swap(node.first, node.last);
        // Each logical record is padded to the 24-byte node footprint in the
        // source stream; consume any remaining bytes up to that boundary.
        const std::size_t consumed = static_cast<std::size_t>(c.pos % 24u);
        if (consumed != 0 && c.remaining() >= 24u - consumed) c.skip(24u - consumed);
        out.push_back(node);
    }
    return 0;
}

std::uint32_t decodeBitsBitmapEntry(ByteCursor& in, std::uint32_t width, std::uint32_t height,
                                    std::vector<std::uint8_t>& out) {
    out.clear();
    if (width > 65535u || height > 65535u) return 35u;
    const std::size_t rowBytes = (static_cast<std::size_t>(width) + 7u) / 8u;
    if (static_cast<std::uint64_t>(rowBytes) * height > in.remaining()) return 35u;
    out.assign(rowBytes * height, 0);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t* row = in.data + in.pos;
        in.pos += rowBytes;
        // Bit-reverse every byte, then handle 2/4-byte reorder groups.
        std::uint8_t* dst = out.data() + static_cast<std::size_t>(y) * rowBytes;
        for (std::size_t x = 0; x < rowBytes; ++x) {
            const std::uint8_t b = row[rowBytes - 1 - x];
            std::uint8_t r = 0;
            for (int bit = 0; bit < 8; ++bit)
                r = static_cast<std::uint8_t>((r << 1) | ((b >> bit) & 1u));
            dst[x] = r;
        }
        if (rowBytes >= 4 && (rowBytes % 4u) == 0) {
            for (std::size_t x = 0; x + 3 < rowBytes; x += 4) {
                std::swap(dst[x], dst[x + 3]);
                std::swap(dst[x + 1], dst[x + 2]);
            }
        } else if (rowBytes >= 2 && (rowBytes % 2u) == 0) {
            for (std::size_t x = 0; x + 1 < rowBytes; x += 2) std::swap(dst[x], dst[x + 1]);
        }
    }
    return 0;
}

} // namespace artemis::emote
