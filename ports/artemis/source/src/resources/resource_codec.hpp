#pragma once

// Resource-layer decoding primitives shared by the independent C++17 engine.
// These helpers are additive and self-contained: bounds-checked big-endian
// cursors, buffered chunk streams, packed archive record helpers, and small
// format decoders that the PF8/loose-file loader can reuse.

#include "artemis/runtime.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <zlib.h>

namespace artemis {
namespace res {

using ByteVector = std::vector<std::uint8_t>;

inline std::uint16_t loadBE16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

inline std::uint32_t loadBE32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

inline std::uint16_t loadLE16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t loadLE32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void storeBE16(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v >> 8);
    p[1] = static_cast<std::uint8_t>(v);
}

inline void storeBE32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v >> 24);
    p[1] = static_cast<std::uint8_t>(v >> 16);
    p[2] = static_cast<std::uint8_t>(v >> 8);
    p[3] = static_cast<std::uint8_t>(v);
}

// Bounds-checked cursor over borrowed bytes. All failures sticky so callers
// can chain reads and test ok() once at the end.
class StreamReader final : public ResourceStream {
public:
    enum class SeekOrigin { begin, current, end };

    StreamReader() = default;
    StreamReader(const std::uint8_t* data, std::size_t size)
        : data_(data), size_(size) {}
    explicit StreamReader(const ByteVector& bytes)
        : data_(bytes.data()), size_(bytes.size()) {}

    bool ok() const { return ok_; }
    const char* error() const { return error_; }
    std::uint64_t tell() const { return pos_; }
    std::uint64_t size() const { return size_; }
    std::uint64_t remaining() const override { return pos_ <= size_ ? size_ - pos_ : 0; }
    bool atEnd() const { return pos_ >= size_; }

    bool seekAbsolute(std::uint64_t target) {
        if (target > size_) return fail("seek past end");
        pos_ = target;
        return true;
    }

    // Relative forward seek used by the chunked stream wrappers.
    bool seekForward(std::uint64_t delta) {
        if (delta > remaining()) return fail("forward seek past end");
        pos_ += delta;
        return true;
    }

    bool seekRelative(std::int64_t delta, SeekOrigin origin = SeekOrigin::current) {
        std::int64_t base = 0;
        switch (origin) {
            case SeekOrigin::begin: base = 0; break;
            case SeekOrigin::current: base = static_cast<std::int64_t>(pos_); break;
            case SeekOrigin::end: base = static_cast<std::int64_t>(size_); break;
        }
        if (delta < 0 && base < -delta) return fail("negative seek before start");
        const std::int64_t target = base + delta;
        if (target < 0 || static_cast<std::uint64_t>(target) > size_) {
            return fail("seek past end");
        }
        pos_ = static_cast<std::uint64_t>(target);
        return true;
    }

    bool readU8(std::uint8_t& out) {
        if (remaining() < 1) return fail("truncated u8");
        out = data_[pos_++];
        return true;
    }

    bool readBE16(std::uint16_t& out) {
        if (remaining() < 2) return fail("truncated u16be");
        out = loadBE16(data_ + pos_);
        pos_ += 2;
        return true;
    }

    bool readBE32(std::uint32_t& out) {
        if (remaining() < 4) return fail("truncated u32be");
        out = loadBE32(data_ + pos_);
        pos_ += 4;
        return true;
    }

    bool readLE16(std::uint16_t& out) {
        if (remaining() < 2) return fail("truncated u16le");
        out = loadLE16(data_ + pos_);
        pos_ += 2;
        return true;
    }

    bool readLE32(std::uint32_t& out) {
        if (remaining() < 4) return fail("truncated u32le");
        out = loadLE32(data_ + pos_);
        pos_ += 4;
        return true;
    }

    bool readBytes(std::uint8_t* dst, std::size_t n) override {
        if (!ok_ || n > remaining() || (n && (!data_ || !dst))) return fail("truncated bytes");
        if (n != 0) std::memcpy(dst, data_ + pos_, n);
        pos_ += n;
        return true;
    }

    bool readVector(std::size_t n, ByteVector& out) {
        if (n > remaining()) return fail("truncated vector");
        out.assign(data_ + pos_, data_ + pos_ + n);
        pos_ += n;
        return true;
    }

    bool skip(std::uint64_t n) { return seekForward(n); }

private:
    bool fail(const char* message) {
        if (ok_) {
            ok_ = false;
            error_ = message;
        }
        return false;
    }

    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::uint64_t pos_ = 0;
    bool ok_ = true;
    const char* error_ = "";
};

// Relative cursor inside a pack entry (CPackFile file position semantics).
struct PackCursor {
    std::uint64_t baseOffset = 0;
    std::uint64_t length = 0;
    std::uint64_t position = 0;

    std::uint64_t absolute() const { return baseOffset + position; }
    std::uint64_t tell() const { return position; }
    std::uint64_t remaining() const { return position <= length ? length - position : 0; }

    bool seekRelative(std::int64_t delta, StreamReader::SeekOrigin origin = StreamReader::SeekOrigin::current) {
        std::int64_t base = 0;
        switch (origin) {
            case StreamReader::SeekOrigin::begin: base = 0; break;
            case StreamReader::SeekOrigin::current: base = static_cast<std::int64_t>(position); break;
            case StreamReader::SeekOrigin::end: base = static_cast<std::int64_t>(length); break;
        }
        if (delta < 0 && base < -delta) return false;
        const std::int64_t target = base + delta;
        if (target < 0 || static_cast<std::uint64_t>(target) > length) return false;
        position = static_cast<std::uint64_t>(target);
        return true;
    }

    bool seekForward(std::uint64_t delta) {
        if (delta > remaining()) return false;
        position += delta;
        return true;
    }

    bool seekAbsolute(std::uint64_t target) {
        if (target > length) return false;
        position = target;
        return true;
    }
};

// Buffered chunk reader: pulls chunks from a callback and serves byte reads
// across chunk boundaries. Supports buffered tell/seek-forward and explicit
// pending bytes (for chunk readers that retain a prefix).
class BufferedChunkReader {
public:
    using Refill = std::function<bool(ByteVector& chunk)>;

    explicit BufferedChunkReader(Refill refill, std::size_t capacity = 64u * 1024u)
        : refill_(std::move(refill)), capacity_(capacity ? capacity : 1u) {}

    void setRefill(Refill refill) { refill_ = std::move(refill); }
    void setCapacity(std::size_t capacity) { capacity_ = capacity ? capacity : 1u; }

    std::size_t pending() const { return buffer_.size() - cursor_; }
    std::uint64_t tell() const { return position_; }
    bool exhausted() const { return eof_ && pending() == 0; }

    // Drop buffered bytes and reset the logical stream.
    void reset() {
        buffer_.clear();
        cursor_ = 0;
        position_ = 0;
        eof_ = false;
    }

    // Pull one chunk if nothing is pending. Returns pending count.
    std::size_t fill() {
        if (cursor_ < buffer_.size() || eof_) return pending();
        buffer_.clear();
        cursor_ = 0;
        if (!refill_) {
            eof_ = true;
            return 0;
        }
        ByteVector chunk;
        if (!refill_(chunk) || chunk.empty()) {
            eof_ = true;
            return 0;
        }
        if (chunk.size() > capacity_) chunk.resize(capacity_);
        buffer_ = std::move(chunk);
        return pending();
    }

    // Read up to n bytes, stopping at the current chunk boundary only when
    // the refill callback reports EOF.
    std::size_t read(std::uint8_t* dst, std::size_t n, std::size_t& got) {
        got = 0;
        while (got < n) {
            if (pending() == 0) {
                if (fill() == 0) break;
            }
            const std::size_t take = std::min<std::size_t>(n - got, pending());
            if (dst != nullptr && take != 0) {
                std::memcpy(dst + got, buffer_.data() + cursor_, take);
            }
            cursor_ += take;
            position_ += take;
            got += take;
        }
        return got == n;
    }

    bool readExact(std::uint8_t* dst, std::size_t n) {
        std::size_t got = 0;
        return read(dst, n, got) && got == n;
    }

    // Consume up to n bytes and discard them.
    bool skip(std::uint64_t n) {
        std::uint8_t scratch[256];
        std::uint64_t left = n;
        while (left != 0) {
            const std::size_t want = static_cast<std::size_t>(
                std::min<std::uint64_t>(left, sizeof(scratch)));
            std::size_t got = 0;
            if (!read(scratch, want, got) || got != want) return false;
            left -= got;
        }
        return true;
    }

    // Borrow the current pending window, refilling once when empty.
    const std::uint8_t* peek(std::size_t& available) {
        if (pending() == 0) fill();
        available = pending();
        return available != 0 ? buffer_.data() + cursor_ : nullptr;
    }

private:
    Refill refill_;
    std::size_t capacity_ = 64u * 1024u;
    ByteVector buffer_;
    std::size_t cursor_ = 0;
    std::uint64_t position_ = 0;
    bool eof_ = false;
};

// Variable-width length header: 7 payload bits per byte, little-endian groups,
// high bit continues. Bounded to 10 bytes and rejects 64-bit overflow.
inline bool parsePackedLengthHeader(const std::uint8_t* data, std::size_t len,
                                    std::uint64_t& value, std::size_t& consumed) {
    value = 0;
    consumed = 0;
    unsigned shift = 0;
    for (std::size_t i = 0; i < len && i < 10; ++i) {
        const std::uint8_t b = data[i];
        consumed = i + 1;
        if (shift >= 64) return false;
        value |= static_cast<std::uint64_t>(b & 0x7fu) << shift;
        if ((b & 0x80u) == 0) return true;
        shift += 7;
    }
    return false;
}

inline void appendPackedLengthHeader(ByteVector& out, std::uint64_t value) {
    do {
        std::uint8_t b = static_cast<std::uint8_t>(value & 0x7fu);
        value >>= 7;
        if (value != 0) b |= 0x80u;
        out.push_back(b);
    } while (value != 0);
}

// Decode a compressed delta-coded u16 sequence. Each element is a zigzag
// varint delta accumulated modulo 65536 into the previous value.
inline bool decodeCompressedU16Sequence(const std::uint8_t* data, std::size_t len,
                                        std::vector<std::uint16_t>& out,
                                        std::size_t maxElements = 1u << 20) {
    out.clear();
    std::size_t pos = 0;
    std::uint32_t prev = 0;
    while (pos < len) {
        std::uint64_t raw = 0;
        std::size_t used = 0;
        if (!parsePackedLengthHeader(data + pos, len - pos, raw, used)) return false;
        pos += used;
        const std::int64_t delta = static_cast<std::int64_t>((raw >> 1) ^ (~(raw & 1u) + 1u));
        const std::int64_t next = static_cast<std::int64_t>(prev) + delta;
        if (out.size() >= maxElements) return false;
        prev = static_cast<std::uint32_t>(next) & 0xffffu;
        out.push_back(static_cast<std::uint16_t>(prev));
    }
    return true;
}

// Stream table entry: 4-byte identifier followed by offset/size u32 BE.
struct StreamTableEntry {
    std::uint32_t id = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
};

// Reads a 12-byte table entry and verifies it against the expected identifier.
inline bool readStreamTableEntry(StreamReader& in, std::uint32_t expectedId,
                                 StreamTableEntry& entry) {
    StreamTableEntry tmp;
    if (!in.readBE32(tmp.id) || !in.readBE32(tmp.offset) || !in.readBE32(tmp.size)) {
        return false;
    }
    if (tmp.id != expectedId) return false;
    entry = tmp;
    return true;
}

// ---------------------------------------------------------------------------
// Bounded Boost-style archive helpers. The C++ engine keeps its own save
// format; these helpers decode the record shapes independently so callers can
// adopt them without linking Boost or changing existing behavior.

struct ArchiveLimits {
    std::uint64_t maxStringBytes = 16ull << 20;
    std::uint64_t maxElements = 1ull << 20;
    std::uint64_t maxBytes = 512ull << 20;
};

class ArchiveReader {
public:
    enum class ByteOrder { little, big };

    ArchiveReader(StreamReader& in, ArchiveLimits limits = {}, ByteOrder order = ByteOrder::little)
        : in_(in), limits_(limits), order_(order) {}

    bool ok() const { return ok_; }
    const char* error() const { return error_; }
    StreamReader& stream() { return in_; }

    bool readU8(std::uint8_t& out) {
        const bool good = in_.readU8(out);
        return track(good, "archive u8");
    }
    bool readU16(std::uint16_t& out) {
        const bool good = order_ == ByteOrder::little ? in_.readLE16(out) : in_.readBE16(out);
        return track(good, "archive u16");
    }
    bool readU32(std::uint32_t& out) {
        const bool good = order_ == ByteOrder::little ? in_.readLE32(out) : in_.readBE32(out);
        return track(good, "archive u32");
    }
    bool readI32(std::int32_t& out) {
        std::uint32_t raw = 0;
        if (!readU32(raw)) return false;
        out = static_cast<std::int32_t>(raw);
        return true;
    }
    bool readBytes(std::uint64_t n, ByteVector& out) {
        if (!ok_ || n > limits_.maxBytes || n > in_.remaining()) {
            return fail("archive bytes bounds");
        }
        return track(in_.readVector(static_cast<std::size_t>(n), out), "archive bytes");
    }
    bool readLengthPrefixedBytes(ByteVector& out) {
        std::uint32_t n = 0;
        if (!readU32(n)) return false;
        if (n > limits_.maxStringBytes) return fail("archive length limit");
        return readBytes(n, out);
    }
    bool readString(std::string& out) {
        std::uint32_t n = 0;
        if (!readU32(n)) return false;
        if (n > limits_.maxStringBytes || n > in_.remaining()) {
            return fail("archive string limit");
        }
        out.resize(n);
        if (n != 0 && !track(in_.readBytes(reinterpret_cast<std::uint8_t*>(&out[0]), n), "archive string")) {
            return false;
        }
        return true;
    }
    bool readCount(std::uint32_t& count, std::uint64_t minElementBytes = 0) {
        if (!readU32(count)) return false;
        if (count > limits_.maxElements || in_.remaining() < minElementBytes) {
            return fail("archive count limit");
        }
        return true;
    }
    bool readArchiveHeader(std::uint32_t expectedSignature, std::uint32_t expectedVersion) {
        std::uint32_t sig = 0;
        std::uint32_t ver = 0;
        if (!readU32(sig) || !readU32(ver)) return false;
        if (sig != expectedSignature || ver != expectedVersion) {
            return fail("archive header mismatch");
        }
        return true;
    }

    void setByteOrder(ByteOrder order) { order_ = order; }
    void setLimits(ArchiveLimits limits) { limits_ = limits; }

private:
    bool track(bool good, const char* message) {
        if (!good) return fail(message);
        return true;
    }
    bool fail(const char* message) {
        if (ok_) {
            ok_ = false;
            error_ = message;
        }
        return false;
    }

    StreamReader& in_;
    ArchiveLimits limits_{};
    ByteOrder order_ = ByteOrder::little;
    bool ok_ = true;
    const char* error_ = "";
};

// Archive writer helpers (length-prefixed records).
inline void appendU16LE(ByteVector& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
}
inline void appendU32LE(ByteVector& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v >> 16));
    out.push_back(static_cast<std::uint8_t>(v >> 24));
}
inline void appendU32BE(ByteVector& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 24));
    out.push_back(static_cast<std::uint8_t>(v >> 16));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v));
}
inline void appendStringLE(ByteVector& out, const std::string& s) {
    appendU32LE(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}
inline void appendBytesLE(ByteVector& out, const ByteVector& b) {
    appendU32LE(out, static_cast<std::uint32_t>(b.size()));
    out.insert(out.end(), b.begin(), b.end());
}

template <typename T>
bool readCountedSequence(ArchiveReader& ar, std::vector<T>& out,
                         const std::function<bool(ArchiveReader&, T&)>& readOne) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count)) return false;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        T item{};
        if (!readOne(ar, item)) return false;
        out.push_back(std::move(item));
    }
    return true;
}

inline bool readStringVector(ArchiveReader& ar, std::vector<std::string>& out) {
    return readCountedSequence<std::string>(ar, out, [](ArchiveReader& r, std::string& s) {
        return r.readString(s);
    });
}

inline bool readBytesVector(ArchiveReader& ar, std::vector<ByteVector>& out) {
    return readCountedSequence<ByteVector>(ar, out, [](ArchiveReader& r, ByteVector& b) {
        return r.readLengthPrefixedBytes(b);
    });
}

inline bool readMapStringVector(ArchiveReader& ar, std::map<std::string, ByteVector>& out) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count)) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string key;
        ByteVector value;
        if (!ar.readString(key) || !ar.readLengthPrefixedBytes(value)) return false;
        out[std::move(key)] = std::move(value);
    }
    return true;
}

inline bool readCountedDequeOfVectors(ArchiveReader& ar,
                                      std::deque<std::vector<ByteVector>>& out) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count)) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::vector<ByteVector> inner;
        if (!readBytesVector(ar, inner)) return false;
        out.push_back(std::move(inner));
    }
    return true;
}

inline bool readUnorderedMapEntries(ArchiveReader& ar,
                                    std::vector<std::pair<std::string, ByteVector>>& out) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count)) return false;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string key;
        ByteVector value;
        if (!ar.readString(key) || !ar.readLengthPrefixedBytes(value)) return false;
        out.emplace_back(std::move(key), std::move(value));
    }
    return true;
}

inline bool readBoostUnorderedMap(ArchiveReader& ar,
                                  std::unordered_map<std::string, ByteVector>& out) {
    out.clear();
    std::vector<std::pair<std::string, ByteVector>> entries;
    if (!readUnorderedMapEntries(ar, entries)) return false;
    out.reserve(entries.size());
    for (auto& entry : entries) out.emplace(std::move(entry.first), std::move(entry.second));
    return true;
}

inline bool readBoostUnorderedMapArray(ArchiveReader& ar,
                                       std::vector<std::unordered_map<std::string, ByteVector>>& out) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count)) return false;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::unordered_map<std::string, ByteVector> map;
        if (!readBoostUnorderedMap(ar, map)) return false;
        out.push_back(std::move(map));
    }
    return true;
}

// Count-prefixed fixed-size 36-byte records with a hard bounds check.
inline bool readCountPrefixed36ByteRecords(ArchiveReader& ar,
                                           std::vector<std::array<std::uint8_t, 36>>& out,
                                           std::uint64_t maxRecords = 1u << 20) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count, 36)) return false;
    if (count > maxRecords) return false;
    out.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!ar.stream().readBytes(out[i].data(), 36)) return false;
    }
    return true;
}

inline bool readCountedObjectArray(ArchiveReader& ar,
                                   std::vector<ByteVector>& out) {
    return readBytesVector(ar, out);
}

inline bool readStringAndTwoI32(ArchiveReader& ar, std::string& text,
                                std::int32_t& a, std::int32_t& b) {
    return ar.readString(text) && ar.readI32(a) && ar.readI32(b);
}

inline bool readConditionalStringAndTwoI32(ArchiveReader& ar, bool present,
                                           std::string& text, std::int32_t& a,
                                           std::int32_t& b) {
    text.clear();
    a = 0;
    b = 0;
    if (!present) return true;
    return readStringAndTwoI32(ar, text, a, b);
}

inline bool readTwoI32FromBuffer(const std::uint8_t* data, std::size_t len,
                                 std::int32_t& a, std::int32_t& b) {
    if (data == nullptr || len < 8) return false;
    a = static_cast<std::int32_t>(loadLE32(data));
    b = static_cast<std::int32_t>(loadLE32(data + 4));
    return true;
}

inline void writeStringAndTwoI32(ByteVector& out, const std::string& text,
                                 std::int32_t a, std::int32_t b) {
    appendStringLE(out, text);
    appendU32LE(out, static_cast<std::uint32_t>(a));
    appendU32LE(out, static_cast<std::uint32_t>(b));
}

inline bool readStringEntriesFromBuffer(const std::uint8_t* data, std::size_t len,
                                        std::vector<std::string>& out) {
    StreamReader in(data, len);
    ArchiveReader ar(in);
    return readStringVector(ar, out);
}

inline bool readUnorderedMapFromBuffer(const std::uint8_t* data, std::size_t len,
                                       std::unordered_map<std::string, ByteVector>& out) {
    StreamReader in(data, len);
    ArchiveReader ar(in);
    return readBoostUnorderedMap(ar, out);
}

inline bool readMapCollection(ArchiveReader& ar,
                              std::vector<std::map<std::string, ByteVector>>& out) {
    out.clear();
    std::uint32_t count = 0;
    if (!ar.readCount(count)) return false;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::map<std::string, ByteVector> map;
        if (!readMapStringVector(ar, map)) return false;
        out.push_back(std::move(map));
    }
    return true;
}

inline bool deserializeStringMapDispatch(bool unordered, const std::uint8_t* data,
                                         std::size_t len, std::map<std::string, ByteVector>& outMap,
                                         std::unordered_map<std::string, ByteVector>& outUnordered) {
    StreamReader in(data, len);
    ArchiveReader ar(in);
    if (unordered) return readBoostUnorderedMap(ar, outUnordered);
    return readMapStringVector(ar, outMap);
}

inline bool clearAndLoadUnorderedMap(ArchiveReader& ar,
                                     std::unordered_map<std::string, ByteVector>& out) {
    out.clear();
    return readBoostUnorderedMap(ar, out);
}

inline bool readObjectStateWithFlags(ArchiveReader& ar, std::uint32_t& flags,
                                     ByteVector& payload) {
    if (!ar.readU32(flags) || !ar.readLengthPrefixedBytes(payload)) return false;
    return true;
}

// Serialization helpers: chunked element buffers share one framing format.
template <typename Container, typename Encode>
void writeChunkedElements(ByteVector& out, const Container& items, Encode encode) {
    appendU32LE(out, static_cast<std::uint32_t>(items.size()));
    for (const auto& item : items) {
        ByteVector chunk;
        encode(item, chunk);
        appendBytesLE(out, chunk);
    }
}

inline void writeMapStringVectorToChunkBuffer(ByteVector& out,
                                              const std::map<std::string, ByteVector>& map) {
    appendU32LE(out, static_cast<std::uint32_t>(map.size()));
    for (const auto& entry : map) {
        appendStringLE(out, entry.first);
        appendBytesLE(out, entry.second);
    }
}

inline void writeChunkedSequence(ByteVector& out, const std::vector<ByteVector>& items) {
    writeChunkedElements(out, items, [](const ByteVector& item, ByteVector& chunk) {
        chunk = item;
    });
}

inline void writeChunkedEntries(ByteVector& out, const std::vector<std::string>& keys,
                                const std::vector<ByteVector>& values) {
    const std::size_t n = std::min(keys.size(), values.size());
    appendU32LE(out, static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        appendStringLE(out, keys[i]);
        appendBytesLE(out, values[i]);
    }
}

inline void serializeVectorElements(ByteVector& out, const std::vector<ByteVector>& items) {
    writeChunkedSequence(out, items);
}

inline void serializeDequeElements(ByteVector& out, const std::deque<ByteVector>& items) {
    writeChunkedElements(out, items, [](const ByteVector& item, ByteVector& chunk) {
        chunk = item;
    });
}

// ---------------------------------------------------------------------------
// LZW stream decoding (prefix/suffix table, variable code width, growing output).

struct LzwOptions {
    std::uint8_t minCodeBits = 9;
    std::uint8_t maxCodeBits = 12;
    std::uint16_t clearCode = 256;
    std::uint16_t endCode = 257;
    bool lsbFirst = true;
    std::size_t maxOutputBytes = 256ull << 20;
};

class BitReader {
public:
    BitReader(const std::uint8_t* data, std::size_t len, bool lsbFirst)
        : data_(data), len_(len), lsb_(lsbFirst) {}

    bool readBits(unsigned width, std::uint16_t& out) {
        if (width == 0 || width > 16) return false;
        std::uint32_t value = 0;
        for (unsigned i = 0; i < width; ++i) {
            if (bitPos_ >= totalBits()) return false;
            const std::size_t byteIndex = bitPos_ >> 3;
            const unsigned bitIndex = static_cast<unsigned>(bitPos_ & 7u);
            const unsigned shift = lsb_ ? bitIndex : (7u - bitIndex);
            value |= static_cast<std::uint32_t>((data_[byteIndex] >> shift) & 1u) << i;
            ++bitPos_;
        }
        out = static_cast<std::uint16_t>(value);
        return true;
    }

private:
    std::size_t totalBits() const { return len_ * 8u; }
    const std::uint8_t* data_;
    std::size_t len_;
    std::size_t bitPos_ = 0;
    bool lsb_ = true;
};

inline bool lzwStreamDecompress(const std::uint8_t* data, std::size_t len,
                                ByteVector& out, const LzwOptions& options = {}) {
    out.clear();
    if (data == nullptr && len != 0) return false;
    if (options.minCodeBits < 9 || options.maxCodeBits > 16 ||
        options.maxCodeBits < options.minCodeBits) {
        return false;
    }
    const std::uint16_t tableSize = static_cast<std::uint16_t>(1u << options.maxCodeBits);
    std::vector<std::uint16_t> prefix(tableSize, 0);
    std::vector<std::uint8_t> suffix(tableSize, 0);
    std::vector<std::uint8_t> stack;
    stack.reserve(tableSize);

    for (std::uint16_t i = 0; i < 256; ++i) {
        prefix[i] = 0xffffu;
        suffix[i] = static_cast<std::uint8_t>(i);
    }

    BitReader bits(data, len, options.lsbFirst);
    unsigned codeBits = options.minCodeBits;
    std::uint16_t nextCode = options.endCode + 1;
    std::uint16_t previous = 0;
    bool havePrevious = false;
    out.reserve(std::min<std::size_t>(len * 2u, options.maxOutputBytes));

    while (true) {
        std::uint16_t code = 0;
        if (!bits.readBits(codeBits, code)) break;
        if (code == options.clearCode) {
            codeBits = options.minCodeBits;
            nextCode = options.endCode + 1;
            havePrevious = false;
            continue;
        }
        if (code == options.endCode) break;
        if (code >= nextCode && !(code == nextCode && havePrevious)) {
            return false;
        }

        stack.clear();
        std::uint16_t emit = code;
        if (emit == nextCode) {
            stack.push_back(suffix[previous]);
            emit = previous;
        }
        while (emit >= 256) {
            if (emit >= tableSize) return false;
            stack.push_back(suffix[emit]);
            emit = prefix[emit];
            if (stack.size() > tableSize) return false;
        }
        stack.push_back(static_cast<std::uint8_t>(emit & 0xffu));
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            if (out.size() >= options.maxOutputBytes) return false;
            out.push_back(*it);
        }

        if (havePrevious && nextCode < tableSize) {
            prefix[nextCode] = previous;
            suffix[nextCode] = *stack.rbegin();
            ++nextCode;
            const unsigned limit = (1u << codeBits) - 1u;
            if (nextCode > limit && codeBits < options.maxCodeBits) {
                ++codeBits;
            }
        }
        previous = code;
        havePrevious = true;
    }
    return !out.empty() || len == 0;
}

// Decode an LZW stream and copy a byte range at an absolute offset using a
// 4 KiB staging buffer.
inline bool lzwStreamReadAt(const std::uint8_t* data, std::size_t len,
                            std::uint64_t offsetInDecoded, std::uint8_t* dst,
                            std::size_t count, std::size_t& got,
                            const LzwOptions& options = {}) {
    got = 0;
    ByteVector decoded;
    if (!lzwStreamDecompress(data, len, decoded, options)) return false;
    if (offsetInDecoded > decoded.size()) return false;
    std::size_t pos = static_cast<std::size_t>(offsetInDecoded);
    std::size_t left = count;
    std::array<std::uint8_t, 4096> stage{};
    while (left != 0 && pos < decoded.size()) {
        const std::size_t chunk = std::min<std::size_t>(left, stage.size());
        const std::size_t avail = std::min<std::size_t>(chunk, decoded.size() - pos);
        std::memcpy(stage.data(), decoded.data() + pos, avail);
        if (dst != nullptr && avail != 0) std::memcpy(dst + got, stage.data(), avail);
        pos += avail;
        got += avail;
        left -= avail;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Filesystem helpers (local host side).

inline bool readFileBytes(const std::filesystem::path& path, ByteVector& out,
                          std::string& error, std::uint64_t maxBytes = 512ull << 20) {
    out.clear();
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "cannot stat file: " + path.u8string();
        return false;
    }
    if (size > maxBytes) {
        error = "file too large: " + path.u8string();
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open file: " + path.u8string();
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    if (size != 0 && !in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size))) {
        out.clear();
        error = "short read: " + path.u8string();
        return false;
    }
    return true;
}

inline bool readFileRange(const std::filesystem::path& path, std::uint64_t offset,
                          std::uint64_t length, ByteVector& out, std::string& error) {
    out.clear();
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || offset > size || length > static_cast<std::uint64_t>(size) - offset) {
        error = "range out of bounds: " + path.u8string();
        return false;
    }
    if (length > std::numeric_limits<std::size_t>::max()) {
        error = "range too large: " + path.u8string();
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open file: " + path.u8string();
        return false;
    }
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    out.resize(static_cast<std::size_t>(length));
    if (length != 0 && !in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(length))) {
        out.clear();
        error = "short range read: " + path.u8string();
        return false;
    }
    return true;
}

inline bool walkDirectory(const std::filesystem::path& root, bool recursive,
                          const std::function<void(const std::filesystem::path&, bool)>& visit,
                          std::string& error) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        error = "not a directory: " + root.u8string();
        return false;
    }
    const auto options = recursive ? std::filesystem::directory_options::skip_permission_denied
                                   : std::filesystem::directory_options::none;
    if (recursive) {
        std::filesystem::recursive_directory_iterator it(root, options, ec);
        const std::filesystem::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            visit(it->path(), it->is_directory(ec));
            if (ec) break;
        }
    } else {
        std::filesystem::directory_iterator it(root, options, ec);
        const std::filesystem::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            visit(it->path(), it->is_directory(ec));
            if (ec) break;
        }
    }
    if (ec) {
        error = "directory walk failed: " + root.u8string();
        return false;
    }
    return true;
}

// macOS resource-fork suffix variant.
inline std::string appendNamedforkRsrcSuffix(const std::string& path) {
    static constexpr const char kSuffix[] = "/..namedfork/rsrc";
    if (path.size() >= sizeof(kSuffix) - 1 &&
        path.compare(path.size() - (sizeof(kSuffix) - 1), sizeof(kSuffix) - 1, kSuffix) == 0) {
        return path;
    }
    std::string out = path;
    while (!out.empty() && out.back() == '/') out.pop_back();
    out += kSuffix;
    return out;
}

// Small VFS/directory listing cache with explicit cleanup.
class FileListCache {
public:
    void remember(const std::string& key, std::vector<std::string> entries) {
        entries_[key] = std::move(entries);
    }
    const std::vector<std::string>* find(const std::string& key) const {
        const auto it = entries_.find(key);
        return it == entries_.end() ? nullptr : &it->second;
    }
    std::size_t clear() {
        const std::size_t removed = entries_.size();
        entries_.clear();
        return removed;
    }
    std::size_t size() const { return entries_.size(); }

private:
    std::unordered_map<std::string, std::vector<std::string>> entries_;
};

// INI key/value mapping helper (section-insensitive map of key -> value).
inline void parseIniEntries(const std::string& text,
                            std::unordered_map<std::string, std::string>& out) {
    std::string section;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t eol = text.find('\n', pos);
        const std::size_t end = eol == std::string::npos ? text.size() : eol;
        std::string line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t first = line.find_first_not_of(" \t");
        if (first != std::string::npos) {
            if (line[first] == '[') {
                const std::size_t close = line.find(']', first + 1);
                if (close != std::string::npos) section = line.substr(first + 1, close - first - 1);
            } else if (line[first] != ';' && line[first] != '#') {
                const std::size_t eq = line.find('=', first);
                if (eq != std::string::npos) {
                    std::string key = line.substr(first, eq - first);
                    std::string value = line.substr(eq + 1);
                    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
                    const std::size_t vf = value.find_first_not_of(" \t");
                    value = vf == std::string::npos ? std::string() : value.substr(vf);
                    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
                    if (!section.empty()) {
                        out[section + "." + key] = value;
                    } else {
                        out[key] = value;
                    }
                }
            }
        }
        if (eol == std::string::npos) break;
        pos = eol + 1;
    }
}

// SHA-1 verification helper (self-contained; hex digest comparison).
inline std::array<std::uint8_t, 20> sha1Digest(const std::uint8_t* data, std::size_t len) {
    auto rotl = [](std::uint32_t x, unsigned n) { return (x << n) | (x >> (32 - n)); };
    std::uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::vector<std::uint8_t> msg;
    if (len) msg.assign(data, data + len);
    const std::uint64_t bitLen = static_cast<std::uint64_t>(len) * 8u;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<std::uint8_t>(bitLen >> (i * 8)));
    std::array<std::uint32_t, 80> w{};
    for (std::size_t off = 0; off < msg.size(); off += 64u) {
        for (int i = 0; i < 16; ++i) w[static_cast<std::size_t>(i)] = loadBE32(msg.data() + off + static_cast<std::size_t>(i) * 4u);
        for (int i = 16; i < 80; ++i) {
            w[static_cast<std::size_t>(i)] = rotl(w[static_cast<std::size_t>(i - 3)] ^ w[static_cast<std::size_t>(i - 8)] ^
                w[static_cast<std::size_t>(i - 14)] ^ w[static_cast<std::size_t>(i - 16)], 1);
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            const std::uint32_t temp = rotl(a, 5) + f + e + k + w[static_cast<std::size_t>(i)];
            e = d; d = c; c = rotl(b, 30); b = a; a = temp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::array<std::uint8_t, 20> digest{};
    for (int i = 0; i < 5; ++i) storeBE32(digest.data() + static_cast<std::size_t>(i) * 4u, h[i]);
    return digest;
}

inline bool verifySha1Digest(const std::uint8_t* data, std::size_t len,
                             const std::array<std::uint8_t, 20>& expected) {
    return sha1Digest(data, len) == expected;
}

// Decompress a zlib/gzip stream into memory once, then copy a byte range at
// an absolute offset using a 4 KiB staging buffer.
inline bool zlibDecompressedReadAt(const std::uint8_t* data, std::size_t len,
                                   std::uint64_t offsetInDecoded, std::uint8_t* dst,
                                   std::size_t count, std::size_t& got,
                                   std::size_t maxDecodedBytes = 512ull << 20) {
    got = 0;
    if (data == nullptr && len != 0) return false;
    z_stream zs{};
    if (inflateInit2(&zs, 15 + 32) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    zs.avail_in = static_cast<uInt>(std::min<std::size_t>(len, std::numeric_limits<uInt>::max()));
    ByteVector decoded;
    std::array<std::uint8_t, 4096> stage{};
    int status = Z_OK;
    do {
        zs.next_out = stage.data();
        zs.avail_out = static_cast<uInt>(stage.size());
        status = inflate(&zs, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END && status != Z_BUF_ERROR) {
            inflateEnd(&zs);
            return false;
        }
        const std::size_t produced = stage.size() - zs.avail_out;
        if (produced > maxDecodedBytes || decoded.size() > maxDecodedBytes - produced) {
            inflateEnd(&zs);
            return false;
        }
        decoded.insert(decoded.end(), stage.data(), stage.data() + produced);
        if (status == Z_BUF_ERROR && produced == 0) break;
    } while (status != Z_STREAM_END && zs.avail_in != 0);
    inflateEnd(&zs);
    if (offsetInDecoded > decoded.size()) return false;
    std::size_t pos = static_cast<std::size_t>(offsetInDecoded);
    std::size_t left = count;
    while (left != 0 && pos < decoded.size()) {
        const std::size_t avail = std::min<std::size_t>(left, std::min<std::size_t>(stage.size(), decoded.size() - pos));
        std::memcpy(stage.data(), decoded.data() + pos, avail);
        if (dst != nullptr && avail != 0) std::memcpy(dst + got, stage.data(), avail);
        pos += avail;
        got += avail;
        left -= avail;
    }
    return true;
}

// Stream one zlib datastream across consecutive IDAT chunks. Avoid reserving
// both a full filtered copy and a compressBound-sized copy of the screenshot.
inline bool encodePngRgbaWithText(const std::uint8_t* rgba, std::uint32_t width,
                                  std::uint32_t height, ByteVector& out,
                                  const std::map<std::string, std::string>& textChunks = {}) {
    out.clear();
    if (rgba == nullptr || width == 0 || height == 0) return false;
    const std::uint64_t stride = 1 + std::uint64_t(width) * 4;
    if (stride > (512ull << 20) / height) return false;
    for (const auto& [key, value] : textChunks) {
        if (key.empty() || key.size() > 79 || key.find('\0') != std::string::npos ||
            value.size() > (4u << 20) || value.find('\0') != std::string::npos) return false;
    }

    static const std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    out.insert(out.end(), kSignature, kSignature + 8);
    auto appendChunk = [&out](const char type[4], const std::uint8_t* payload, std::size_t len) {
        appendU32BE(out, static_cast<std::uint32_t>(len));
        const std::size_t typeStart = out.size();
        out.insert(out.end(), type, type + 4);
        if (len != 0) out.insert(out.end(), payload, payload + len);
        const uLong crc = crc32(0L, out.data() + typeStart, static_cast<uInt>(4u + len));
        appendU32BE(out, static_cast<std::uint32_t>(crc));
    };
    std::uint8_t ihdr[13] = {};
    storeBE32(ihdr, width);
    storeBE32(ihdr + 4, height);
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // truecolor + alpha
    appendChunk("IHDR", ihdr, sizeof(ihdr));
    for (const auto& text : textChunks) {
        ByteVector payload(text.first.begin(), text.first.end());
        payload.push_back(0);
        payload.insert(payload.end(), text.second.begin(), text.second.end());
        appendChunk("tEXt", payload.data(), payload.size());
    }
    ByteVector row(static_cast<std::size_t>(stride)); // filter byte 0: None
    ByteVector block(32u << 10);
    z_stream stream{};
    if (deflateInit(&stream, Z_BEST_SPEED) != Z_OK) {
        out.clear();
        return false;
    }
    struct EndStream {
        z_stream& stream;
        ~EndStream() { deflateEnd(&stream); }
    } cleanup{stream};
    stream.next_out = block.data();
    stream.avail_out = static_cast<uInt>(block.size());
    for (std::uint32_t y = 0; y < height; ++y) {
        std::memcpy(row.data() + 1, rgba, row.size() - 1);
        rgba += row.size() - 1;
        stream.next_in = row.data();
        stream.avail_in = static_cast<uInt>(row.size());
        const bool last = y == height - 1;
        // Z_FINISH can consume all input before writing the trailer.
        for (;;) {
            const int status = deflate(&stream, last ? Z_FINISH : Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) {
                out.clear();
                return false;
            }
            if (!stream.avail_out || status == Z_STREAM_END) {
                const auto used = block.size() - stream.avail_out;
                if (used) appendChunk("IDAT", block.data(), used);
                stream.next_out = block.data();
                stream.avail_out = static_cast<uInt>(block.size());
            }
            if (status == Z_STREAM_END || (!last && !stream.avail_in)) break;
        }
    }
    appendChunk("IEND", nullptr, 0);
    return true;
}

} // namespace res
} // namespace artemis
