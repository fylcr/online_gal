// PSB container, object lifecycle, lookup, serialization and mutation helpers.

#include "emote.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>

namespace artemis::emote {

namespace {
float clampFloat(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
std::uint32_t roundToU32(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 4294967295.0f) return 0xffffffffu;
    return static_cast<std::uint32_t>(v + 0.5f);
}
std::string readLengthString(ByteCursor& in) {
    std::uint32_t n = in.be32();
    if (!in.ok || n > in.remaining() || n > (1u << 20)) { in.ok = false; return {}; }
    std::string s(reinterpret_cast<const char*>(in.data + in.pos), n);
    in.pos += n;
    return s;
}
void writeLengthString(ByteWriter& w, const std::string& s) {
    w.be32(static_cast<std::uint32_t>(s.size()));
    w.bytes(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}
} // namespace

PsbBlock* lookupPsbBlock(PsbContext& ctx, std::uint32_t id, ResourceLoader onMissing) {
    if (id == 0) { ctx.error = static_cast<std::uint32_t>(PsbResult::badHeader); return nullptr; }
    auto found = ctx.blockCache.find(id);
    if (found != ctx.blockCache.end()) {
        auto& b = *found->second;
        if (b.magic == kUnicMagic && b.type != 4u && b.type != 10u) {
            ctx.error = 38u;
            return nullptr;
        }
        return found->second.get();
    }
    auto block = std::make_shared<PsbBlock>();
    block->id = id;
    if (ctx.resourceLoader) {
        Bytes bytes;
        if (ctx.resourceLoader(id, bytes)) {
            block->data = std::move(bytes);
            block->loaded = true;
            if (block->data.size() >= 12) {
                const std::uint8_t* p = block->data.data();
                if (block->data.size() >= 24) {
                    block->id = readLE32(p);
                    block->magic = readLE32(p + 4);
                    block->type = readLE16(p + 8);
                    block->subtype = readLE16(p + 10);
                    block->offset = readLE32(p + 12);
                    block->size = readLE32(p + 16);
                } else {
                    block->magic = readLE32(p + 4);
                    block->type = readLE16(p + 8);
                    block->subtype = readLE16(p + 10);
                }
                if (block->magic == kUnicMagic && block->type != 4u && block->type != 10u) {
                    ctx.error = 38u;
                    return nullptr;
                }
            }
        }
    }
    if (!block->loaded && onMissing) {
        Bytes bytes;
        if (onMissing(id, bytes)) {
            block->data = std::move(bytes);
            block->loaded = true;
            if (block->data.size() >= 12) {
                const std::uint8_t* p = block->data.data();
                if (block->data.size() >= 24) {
                    block->magic = readLE32(p + 4);
                    block->type = readLE16(p + 8);
                    block->subtype = readLE16(p + 10);
                }
            }
        }
    }
    if (!block->loaded) {
        ctx.error = static_cast<std::uint32_t>(PsbResult::notFound);
        return nullptr;
    }
    ctx.blocks.push_back(block);
    ctx.blockCache[id] = block;
    return block.get();
}

std::uint32_t emotePsbDestroyContextAsync(PsbContext& ctx, AsyncDone done) {
    ctx.destroying = true;
    ctx.status = 0;
    ctx.asyncState = 1;
    ctx.pending.clear();
    ctx.pendingCallback = {};
    ctx.resourceLoader = {};
    ctx.ownedObjects.clear();
    ctx.objectTable.clear();
    ctx.textures.clear();
    ctx.blockCache.clear();
    ctx.blocks.clear();
    ctx.version = 0;
    ctx.error = 0;
    ctx.frame = 0;
    ctx.field84 = 0;
    ctx.field88 = 0;
    ctx.destroying = false;
    ctx.asyncState = 0;
    ctx.done = {};
    if (done) done(ctx.status);
    return ctx.status;
}

void psbPreparePartDrawTiles(PartRecord& part) {
    part.drawTiles.clear();
    const std::uint32_t maxIndex = 0xffffu;
    if (part.tilesU == 0 && part.width != 0) {
        part.tilesU = static_cast<std::uint16_t>(std::min<std::uint32_t>(
            (static_cast<std::uint32_t>(part.width) + 31u) / 32u, 0xffffu));
    }
    if (part.tilesV == 0 && part.height != 0) {
        part.tilesV = static_cast<std::uint16_t>(std::min<std::uint32_t>(
            (static_cast<std::uint32_t>(part.height) + 31u) / 32u, 0xffffu));
    }
    if (part.tilesU == 0) part.tilesU = 1;
    if (part.tilesV == 0) part.tilesV = 1;
    std::uint32_t total = static_cast<std::uint32_t>(part.tilesU) * part.tilesV;
    if (total > maxIndex + 1u) total = maxIndex + 1u;
    part.drawTiles.reserve(total);
    for (std::uint32_t y = 0; y < part.tilesV; ++y) {
        for (std::uint32_t x = 0; x < part.tilesU; ++x) {
            if (part.drawTiles.size() >= maxIndex + 1u) break;
            std::uint32_t idx = (y + part.tileY) * part.tilesU + (x + part.tileX);
            if (idx > maxIndex) idx = maxIndex;
            part.drawTiles.push_back(static_cast<std::uint16_t>(idx));
        }
    }
}

std::uint32_t psbBuildFramePartList(PsbContext& ctx, const FrameRecord& frame,
                                    const std::vector<PartRecord>& pool,
                                    std::vector<PartRecord*>& out) {
    out.clear();
    const std::uint64_t end = static_cast<std::uint64_t>(frame.partStart) + frame.partCount;
    if (end > pool.size() || frame.partCount > 0x10000u) {
        ctx.error = 0x1bu;
        return 0x1bu;
    }
    out.reserve(frame.partCount);
    for (std::uint32_t i = 0; i < frame.partCount; ++i) {
        PartRecord& part = const_cast<PartRecord&>(pool[frame.partStart + i]);
        if (part.width == 0 && frame.right > frame.left)
            part.width = static_cast<std::uint16_t>(std::min(65535.0f, frame.right - frame.left));
        if (part.height == 0 && frame.bottom > frame.top)
            part.height = static_cast<std::uint16_t>(std::min(65535.0f, frame.bottom - frame.top));
        psbPreparePartDrawTiles(part);
        out.push_back(&part);
    }
    ctx.error = 0;
    return 0;
}

std::uint32_t psbHeaderLoadAndValidate(const std::uint8_t* data, std::size_t len,
                                       PsbHeader& out) {
    out = {};
    if (!data || len < 12) return 2;
    const std::uint16_t version = readLE16(data + 4);
    if ((static_cast<std::uint16_t>(version | 256u)) != 768u) return 2;
    const std::size_t minLen = version == 768u ? 148u : 118u;
    if (len < minLen) return 2;
    if (len > 72 && (data[72] & 1u) != 0) return 2;
    out.version = version;
    out.headerSize = readLE32(data + 8);
    out.tableOffset = readLE32(data + 12);
    out.recordCount = readLE32(data + 16);
    out.flags = len >= 20 ? readLE32(data + 16) : 0;
    if (version == 512u) {
        // 0x200 headers initialise the extension area to zero.
        out.flags = 0;
    }
    return 0;
}

std::uint32_t emotePsbResourceBlockLoader(PsbContext& ctx, std::uint32_t id) {
    PsbBlock* block = lookupPsbBlock(ctx, id);
    if (!block) return ctx.error ? ctx.error : 6u;
    if (block->data.size() < 16) return 35u;
    ByteCursor in{block->data.data(), block->data.size(), 16, true};
    TextureSlot slot;
    slot.id = id;
    std::uint32_t proto = in.le32();
    if (!in.ok) return 35u;
    slot.width = static_cast<std::uint16_t>(in.le16());
    slot.height = static_cast<std::uint16_t>(in.le16());
    slot.format = in.u8();
    in.u8();
    in.u8();
    slot.size = in.le32();
    slot.offset = static_cast<std::uint32_t>(in.pos);
    if (slot.size && slot.size <= in.remaining()) {
        slot.pixels.assign(in.data + in.pos, in.data + in.pos + slot.size);
    } else if (in.remaining()) {
        slot.pixels.assign(in.data + in.pos, in.data + block->data.size());
    }
    (void)proto;
    ctx.textures.erase(std::remove_if(ctx.textures.begin(), ctx.textures.end(),
                                      [id](const TextureSlot& t) { return t.id == id; }),
                       ctx.textures.end());
    ctx.textures.push_back(std::move(slot));
    ctx.status = 0;
    return 0;
}

bool psbSerializeModelSettings(const std::vector<std::deque<Bytes>>& settings,
                               const std::vector<std::string>& shaders, Bytes& out) {
    ByteWriter w;
    w.be32(0x4d444c53u); // "MDLS"
    w.be32(static_cast<std::uint32_t>(settings.size()));
    for (const auto& group : settings) {
        w.be32(static_cast<std::uint32_t>(group.size()));
        for (const auto& item : group) {
            w.be32(static_cast<std::uint32_t>(item.size()));
            w.bytes(item);
        }
    }
    w.be32(static_cast<std::uint32_t>(shaders.size()));
    for (const auto& s : shaders) writeLengthString(w, s);
    out = std::move(w.out);
    return !out.empty();
}

std::uint32_t psbInitMaskedItemsWithOverlap(std::vector<std::array<std::uint8_t, 16>>& items,
                                            std::vector<std::uint8_t>& groupBits,
                                            std::vector<std::pair<std::uint32_t, std::uint32_t>>& overlaps) {
    overlaps.clear();
    const std::size_t n = items.size();
    if (groupBits.size() < (n + 7u) / 8u) groupBits.resize((n + 7u) / 8u, 0);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    ranges.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        auto& item = items[i];
        // Each 16-byte item starts with a presence byte followed by a u16
        // range (big endian); an all-zero item is an inactive mask.
        const bool active = item[0] != 0;
        if (active) groupBits[i >> 3] |= static_cast<std::uint8_t>(1u << (i & 7u));
        const std::uint32_t lo = readBE16(item.data() + 1);
        const std::uint32_t hi = readBE16(item.data() + 3);
        ranges.emplace_back(std::min(lo, hi), std::max(lo, hi));
        item[5] = active ? 1 : 0;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!(groupBits[i >> 3] & (1u << (i & 7u)))) continue;
        for (std::size_t j = i + 1; j < n; ++j) {
            if (!(groupBits[j >> 3] & (1u << (j & 7u)))) continue;
            if (ranges[i].first <= ranges[j].second && ranges[j].first <= ranges[i].second) {
                overlaps.emplace_back(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j));
            }
        }
    }
    return 0;
}

std::uint32_t psbLookupEntryByKeyAndDecodeStreamRecord(const Bytes& table, const std::string& key,
                                                       Bytes& record, std::uint32_t& state) {
    record.clear();
    state = 3;
    if (table.size() < 4) return 35u;
    const std::uint32_t count = readLE32(table.data());
    std::size_t pos = 4;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (pos + 16 > table.size()) return 35u;
        const std::uint32_t keyLen = readLE32(table.data() + pos);
        const std::uint32_t off = readLE32(table.data() + pos + 4);
        const std::uint32_t len = readLE32(table.data() + pos + 8);
        const std::uint32_t st = readLE32(table.data() + pos + 12);
        pos += 16;
        if (keyLen <= table.size() - pos) {
            std::string k(reinterpret_cast<const char*>(table.data() + pos), keyLen);
            if (k == key) {
                if (static_cast<std::uint64_t>(off) + len > table.size() || len > (1u << 20))
                    return 35u;
                record.assign(table.begin() + static_cast<std::ptrdiff_t>(off),
                              table.begin() + static_cast<std::ptrdiff_t>(off + len));
                state = st;
                if (st == 0x53u && record.size() >= 2) {
                    const std::uint16_t n = readBE16(record.data());
                    if (static_cast<std::size_t>(n) * 2u + 2u <= record.size())
                        record.resize(static_cast<std::size_t>(n) * 2u + 2u);
                } else if (st == 0x55u) {
                    return 0x55u;
                }
                return st == 3u || st == 0x53u || st == 0x55u ? 0u : state;
            }
        }
        // Skip inline key storage after the fixed 16-byte entry.
        if (keyLen > 0 && keyLen <= table.size() - pos) pos += keyLen;
    }
    return 6u;
}

std::uint32_t emotePsbObjectInit(EmoteObject& obj, std::uint32_t id) {
    obj = EmoteObject{};
    obj.id = id;
    obj.state = 0x12u;
    obj.refCount = 1;
    obj.flags = 0;
    obj.width = 0.0f;
    obj.height = 0.0f;
    obj.x = 0.0f;
    obj.y = 0.0f;
    obj.scaleX = 1.0f;
    obj.scaleY = 1.0f;
    obj.rotation = 0.0f;
    obj.alpha = 1.0f;
    obj.visible = true;
    obj.pending = false;
    obj.transform = TransformConfig{};
    obj.render = RenderObject{};
    obj.render.id = id;
    obj.render.visible = true;
    return 0;
}

std::uint32_t emotePsbFlushPendingWithCallback(PsbContext& ctx) {
    if (ctx.pending.empty()) return 0;
    if (ctx.pendingCallback) {
        std::vector<std::shared_ptr<EmoteObject>> queue;
        queue.swap(ctx.pending);
        for (std::size_t i = 0; i < queue.size(); ++i) {
            auto obj = queue[i];
            if (!ctx.pendingCallback(obj)) {
                // Asyncify suspension: preserve the unprocessed tail.
                ctx.pending.push_back(obj);
                for (std::size_t j = i + 1; j < queue.size(); ++j)
                    ctx.pending.push_back(queue[j]);
                return static_cast<std::uint32_t>(PsbResult::pending);
            }
            if (obj) obj->pending = false;
        }
    } else {
        for (auto& obj : ctx.pending) {
            if (obj) obj->pending = false;
        }
    }
    ctx.pending.clear();
    return 0;
}

namespace {
std::uint32_t serializeObjectRec(const EmoteObject& obj, ByteWriter& w, int depth) {
    if (depth > 32) {
        w.be32(0xffffffffu);
        w.be32(0x1bu);
        return 0x1bu;
    }
    w.be32(obj.id);
    w.be32(obj.state);
    w.be32(obj.flags);
    w.be32(static_cast<std::uint32_t>(obj.width * 16.0f));
    w.be32(static_cast<std::uint32_t>(obj.height * 16.0f));
    writeLengthString(w, obj.name);
    w.be32(static_cast<std::uint32_t>(obj.properties.size()));
    for (const auto& kv : obj.properties) {
        writeLengthString(w, kv.first);
        writeLengthString(w, kv.second);
    }
    w.be32(static_cast<std::uint32_t>(obj.children.size()));
    for (const auto& child : obj.children) {
        if (!child) { w.be32(0); continue; }
        std::uint32_t r = serializeObjectRec(*child, w, depth + 1);
        if (r) return r;
    }
    w.be32(static_cast<std::uint32_t>(obj.linked.size()));
    for (const auto& link : obj.linked) {
        if (!link) { w.be32(0); continue; }
        std::uint32_t r = serializeObjectRec(*link, w, depth + 1);
        if (r) return r;
    }
    return 0;
}
} // namespace

std::uint32_t psbSerializeObject(const EmoteObject& obj, Bytes& out, int depth) {
    ByteWriter w;
    std::uint32_t r = serializeObjectRec(obj, w, depth);
    out = std::move(w.out);
    return r;
}

std::uint32_t fixedQ6MulObjectFieldIntoSingleValue(EmoteObject& obj, int selector) {
    const int slot = selector & 7;
    float factor = obj.transform.q16[slot];
    if (!(factor != 0.0f)) factor = obj.scaleX != 0.0f ? obj.scaleX : 1.0f;
    const float source = obj.field70 != 0.0f ? obj.field70 :
                         (obj.q16[slot] != 0.0f ? obj.q16[slot] : obj.x);
    obj.q16[slot] = static_cast<float>(std::llround(static_cast<double>(source) * factor / 64.0));
    obj.field70 = static_cast<float>(static_cast<std::int32_t>(obj.q16[slot])) / 64.0f;
    obj.transform.q16[slot] = obj.q16[slot];
    return 0;
}

std::uint32_t readCachedNumericEntryArray(const Bytes& cache, std::uint32_t fieldOffset,
                                          std::vector<double>& out) {
    out.clear();
    if (fieldOffset >= cache.size()) return 35u;
    ByteCursor in{cache.data() + fieldOffset, cache.size() - fieldOffset, 0, true};
    std::uint32_t count = in.le32();
    if (!in.ok || count > 65536u) return 35u;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        out.push_back(static_cast<double>(static_cast<std::int32_t>(in.le32())) / 65536.0);
        if (!in.ok) return 35u;
    }
    return 0;
}

std::uint32_t readAndCopyCachedStringEntries(const Bytes& cache, std::string& out) {
    out.clear();
    if (cache.empty()) return 0;
    ByteCursor in{cache.data(), cache.size(), 0, true};
    std::uint32_t count = in.le32();
    if (!in.ok || count > 4096u) return 35u;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t n = in.le32();
        if (!in.ok || n > in.remaining() || n > (1u << 20)) return 35u;
        std::string s(reinterpret_cast<const char*>(in.data + in.pos), n);
        in.pos += n;
        if (!s.empty() && s[0] == '/') s.erase(0, 1);
        if (!out.empty()) out.push_back('\n');
        out += s;
    }
    out.push_back('\0');
    return 0;
}

std::uint32_t psbGetProperty(const EmoteObject& obj, std::uint32_t fieldId,
                             std::uint32_t index, double& scalar, std::string& text) {
    scalar = 0.0;
    text.clear();
    if (fieldId == 0) {
        const std::uint32_t idx = index;
        if (idx == 0) scalar = obj.x;
        else if (idx == 1) scalar = obj.y;
        else if (idx == 2) scalar = obj.width;
        else if (idx == 3) scalar = obj.height;
        else if (idx == 4) scalar = obj.alpha;
        else if (idx == 5) scalar = obj.rotation;
        else if (idx == 6) scalar = obj.scaleX;
        else if (idx == 7) scalar = obj.scaleY;
        else if (idx >= 8 && idx < 16) scalar = obj.q16[idx - 8];
        else return 6u;
        return 0;
    }
    if (fieldId == 1) {
        if (index >= obj.pendingValues.size() && index >= obj.dynamicValues.size()) return 6u;
        scalar = static_cast<double>(index < obj.dynamicValues.size()
                                         ? obj.dynamicValues[index]
                                         : obj.pendingValues[index]);
        return 0;
    }
    if (fieldId == 2) {
        if (index >= obj.parts.size()) return 6u;
        const auto& p = obj.parts[index];
        scalar = p.transform[0] + p.transform[1] + p.transform[2];
        return 0;
    }
    if (fieldId == 3) {
        auto it = obj.properties.find(std::to_string(index));
        if (it == obj.properties.end()) return 6u;
        text = it->second;
        return 0;
    }
    if (fieldId == 4) {
        auto it = obj.properties.find("text");
        if (it == obj.properties.end()) return 6u;
        text = it->second;
        return 0;
    }
    return 6u;
}

std::uint32_t scaleAndAddShortPair(EmoteObject& obj, int offset, int sx, int sy,
                                   bool updateFlags) {
    const std::size_t base = static_cast<std::size_t>(offset < 0 ? 0 : offset);
    if (base + 1 >= obj.dynamicValues.size()) obj.dynamicValues.resize(base + 2, 0);
    const std::int32_t ax = static_cast<std::int32_t>(obj.dynamicValues[base] & 0xffffu) * sx;
    const std::int32_t ay = static_cast<std::int32_t>(obj.dynamicValues[base + 1] & 0xffffu) * sy;
    const std::int16_t rx = static_cast<std::int16_t>(std::max<std::int32_t>(-32768, std::min<std::int32_t>(32767, ax >> 8)));
    const std::int16_t ry = static_cast<std::int16_t>(std::max<std::int32_t>(-32768, std::min<std::int32_t>(32767, ay >> 8)));
    obj.dynamicValues[base] = static_cast<std::uint16_t>(rx);
    obj.dynamicValues[base + 1] = static_cast<std::uint16_t>(ry);
    if (updateFlags) {
        if (rx != 0) obj.flags |= 0x8u;
        if (ry != 0) obj.flags |= 0x10u;
    }
    return 0;
}

std::uint32_t arrayAddScaledShortPairWithFlags(EmoteObject& obj, int offset, int sx, int sy) {
    return scaleAndAddShortPair(obj, offset, sx, sy, true);
}

std::uint32_t scaledArrayValueGetQ16(const EmoteObject& obj, int offset, int index, float& out) {
    const std::size_t base = static_cast<std::size_t>(offset < 0 ? 0 : offset);
    const std::size_t at = base + static_cast<std::size_t>(index < 0 ? 0 : index);
    if (at >= obj.dynamicValues.size()) { out = 0.0f; return 6u; }
    const std::int16_t v = static_cast<std::int16_t>(obj.dynamicValues[at] & 0xffffu);
    out = static_cast<float>(v) * static_cast<float>(obj.scaleX != 0.0f ? obj.scaleX : 1.0f) / 65536.0f;
    return 0;
}

std::uint32_t scaledArrayValueSetQ16(EmoteObject& obj, int offset, int index, float value) {
    const std::size_t base = static_cast<std::size_t>(offset < 0 ? 0 : offset);
    const std::size_t at = base + static_cast<std::size_t>(index < 0 ? 0 : index);
    if (at >= obj.dynamicValues.size()) obj.dynamicValues.resize(at + 1, 0);
    const float factor = obj.scaleX != 0.0f ? obj.scaleX : 1.0f;
    const long v = std::lround(static_cast<double>(value) * 65536.0 / static_cast<double>(factor));
    const std::int16_t s = static_cast<std::int16_t>(std::max<long>(-32768, std::min<long>(32767, v)));
    obj.dynamicValues[at] = static_cast<std::uint16_t>(s);
    return 0;
}

std::uint32_t scaledArrayValueAddQ16(EmoteObject& obj, int offset, int index, float value) {
    float current = 0.0f;
    scaledArrayValueGetQ16(obj, offset, index, current);
    return scaledArrayValueSetQ16(obj, offset, index, current + value);
}

std::uint32_t hashLookupNameWithType(const std::vector<FieldMap>& table, const std::string& name,
                                     std::string& typeOut, std::string& valueOut) {
    typeOut.clear();
    valueOut.clear();
    const std::uint32_t hash = [&]() {
        std::uint32_t h = 0;
        for (unsigned char c : name) h = h * 31u + c;
        return h;
    }();
    if (table.empty()) return 6u;
    std::size_t bucket = hash % table.size();
    for (std::size_t probe = 0; probe < table.size(); ++probe) {
        const FieldMap& entry = table[(bucket + probe) % table.size()];
        auto it = entry.find("name");
        if (it == entry.end()) continue;
        if (it->second == name) {
            auto t = entry.find("type");
            auto v = entry.find("value");
            typeOut = t != entry.end() ? t->second : "unknown";
            valueOut = v != entry.end() ? v->second : "";
            return 0;
        }
    }
    return 6u;
}

std::uint32_t getContextFields0x84_0x88(const PsbContext& ctx,
                                        std::uint32_t& f84, std::uint32_t& f88) {
    f84 = ctx.field84;
    f88 = ctx.field88;
    return 0;
}

std::uint32_t fillSpanRunsToImageBuffer(const std::vector<std::array<std::int16_t, 3>>& runs,
                                        std::uint8_t* dst, std::size_t dstSize,
                                        std::size_t stride, std::size_t base,
                                        std::size_t height) {
    if (!dst && dstSize) return 35u;
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const auto& r = runs[i];
        const int y = r[0];
        if (y < 0 || static_cast<std::size_t>(y) >= height) continue;
        const int x0 = r[1];
        const int len = r[2];
        if (x0 < 0 || len <= 0 || static_cast<std::size_t>(x0) > stride) continue;
        const std::size_t n = std::min<std::size_t>(static_cast<std::size_t>(len), stride - static_cast<std::size_t>(x0));
        const std::uint64_t off = static_cast<std::uint64_t>(base) +
                                  static_cast<std::uint64_t>(y) * stride +
                                  static_cast<std::uint64_t>(x0);
        if (off + n > dstSize) continue;
        std::memset(dst + off, static_cast<std::uint8_t>(i & 0xffu), n);
    }
    return 0;
}

std::uint32_t psbLoadObjectTable(PsbContext& ctx, const Bytes& data) {
    ctx.objectTable.clear();
    if (data.size() < 12) return 35u;
    PsbHeader header;
    if (psbHeaderLoadAndValidate(data.data(), data.size(), header) != 0) return 35u;
    ctx.version = header.version;
    const std::uint32_t count = header.recordCount;
    if (count > 1000000u) return 35u;
    std::size_t pos = std::min<std::size_t>(header.tableOffset, data.size());
    const std::size_t recordSize = header.version == 768u ? 16u : 12u;
    ctx.objectTable.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        if (pos + recordSize > data.size()) return 35u;
        PsbObjectHeader rec;
        rec.id = readLE32(data.data() + pos);
        rec.type = readLE16(data.data() + pos + 4);
        rec.flags = readLE16(data.data() + pos + 6);
        rec.offset = readLE32(data.data() + pos + 8);
        if (recordSize == 16u) {
            rec.size = readLE32(data.data() + pos + 12);
        } else if (rec.offset < data.size()) {
            rec.size = static_cast<std::uint32_t>(data.size() - rec.offset);
        }
        pos += recordSize;
        if (rec.type != 0 && rec.type != 1 && rec.type != 2 && rec.type != 3) {
            ctx.error = 38u;
            return 38u;
        }
        ctx.objectTable.push_back(rec);
    }
    return 0;
}

std::uint32_t applyFrameDataAndRelayout(EmoteObject& obj, std::uint32_t frameIndex,
                                        const FrameRecord& frame) {
    if (frameIndex >= obj.frames.size() && !obj.frames.empty()) {
        obj.frames.resize(frameIndex + 1);
    }
    obj.frameIndex = frameIndex;
    obj.x = frame.left;
    obj.y = frame.top;
    if (frame.right > frame.left) obj.width = frame.right - frame.left;
    if (frame.bottom > frame.top) obj.height = frame.bottom - frame.top;
    const float cx = (frame.left + frame.right) * 0.5f;
    const float cy = (frame.top + frame.bottom) * 0.5f;
    obj.centerX = cx;
    obj.centerY = cy;
    obj.bounds[0] = frame.left;
    obj.bounds[1] = frame.top;
    obj.bounds[2] = frame.right;
    obj.bounds[3] = frame.bottom;
    obj.transform.position[0] = frame.left;
    obj.transform.position[1] = frame.top;
    obj.transform.bounds[0] = frame.left;
    obj.transform.bounds[1] = frame.top;
    obj.transform.bounds[2] = frame.right;
    obj.transform.bounds[3] = frame.bottom;
    obj.transform.cacheKey++;
    obj.render.bounds = {frame.left, frame.top, obj.width, obj.height};
    obj.render.centerX = cx;
    obj.render.centerY = cy;
    return 0;
}

std::uint32_t decodeTypedValueWithCompression(ByteCursor& in, std::uint32_t type,
                                              std::uint32_t& value, Bytes* param3) {
    value = 0;
    if (param3) param3->clear();
    const std::uint32_t state = type & 0xffu;
    if (state == 0) {
        value = in.be32();
        if (!in.ok) return 35u;
        if (param3) appendBE32(*param3, value);
        return 0;
    }
    if (state == 3) {
        std::uint8_t tag = in.u8();
        if (!in.ok) return 35u;
        if ((tag & 0x80u) == 0) {
            value = tag;
        } else if ((tag & 0xc0u) == 0x80u) {
            value = ((tag & 0x3fu) << 8) | in.u8();
        } else {
            const std::uint32_t hi = (tag & 0x7fu);
            value = (hi << 16) | in.be16();
        }
        if (param3) appendLE32(*param3, value);
        return 0;
    }
    if (type == 0x7fu || type == 0x7fu) {
        value = static_cast<std::uint32_t>(in.be16());
        if (!in.ok) return 35u;
        return 0;
    }
    value = in.be16();
    return in.ok ? 0u : 35u;
}

std::uint32_t emotePsbUpdateAndAppendPendingValues(TextLayer& layer, double deltaMs,
                                                   std::uint32_t a, std::uint32_t b) {
    std::uint32_t r = emotePsbTimelineUpdate(layer, deltaMs);
    layer.pending.push_back(a);
    layer.pending.push_back(b);
    // Keep the pending queue bounded; older values are folded into state.
    constexpr std::size_t kMaxPending = 1024;
    if (layer.pending.size() > kMaxPending) {
        layer.pending.erase(layer.pending.begin(),
                            layer.pending.begin() + static_cast<std::ptrdiff_t>(layer.pending.size() - kMaxPending));
    }
    return r;
}

std::uint32_t emotePsbDeserializeToObject(const Bytes& data, EmoteObject& obj) {
    if (data.size() < 16) return 35u;
    ByteCursor in{data.data(), data.size(), 0, true};
    const std::uint32_t magic = in.be32();
    (void)magic;
    EmoteObject tmp;
    emotePsbObjectInit(tmp, in.be32());
    tmp.state = in.be32();
    tmp.flags = in.be32();
    tmp.width = static_cast<float>(in.be32()) / 16.0f;
    tmp.height = static_cast<float>(in.be32()) / 16.0f;
    std::uint32_t n = in.be32();
    if (!in.ok || n > 1024u) return 35u;
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint32_t kl = in.be32();
        if (!in.ok || kl > in.remaining() || kl > 4096u) return 35u;
        std::string k(reinterpret_cast<const char*>(in.data + in.pos), kl);
        in.pos += kl;
        std::uint32_t vl = in.be32();
        if (!in.ok || vl > in.remaining() || vl > 4096u) return 35u;
        tmp.properties[k].assign(reinterpret_cast<const char*>(in.data + in.pos), vl);
        in.pos += vl;
    }
    const std::uint32_t childCount = in.be32();
    if (!in.ok || childCount > 1024u) return 35u;
    for (std::uint32_t i = 0; i < childCount; ++i) {
        const std::uint32_t childId = in.be32();
        if (!in.ok) return 35u;
        auto child = std::make_shared<EmoteObject>();
        emotePsbObjectInit(*child, childId);
        tmp.children.push_back(child);
    }
    const std::uint32_t linkCount = in.be32();
    if (!in.ok || linkCount > 1024u) return 35u;
    for (std::uint32_t i = 0; i < linkCount; ++i) {
        const std::uint32_t linkId = in.be32();
        if (!in.ok) return 35u;
        auto link = std::make_shared<EmoteObject>();
        emotePsbObjectInit(*link, linkId);
        tmp.linked.push_back(link);
    }
    obj = std::move(tmp);
    return 0;
}

std::uint32_t emotePsbMotionPropertiesUpdateAndDispatch(
    EmoteObject& obj, const MotionProperties& props,
    std::function<void(std::uint32_t)> cb) {
    obj.x += props.x;
    obj.y += props.y;
    if (props.alpha >= 0.0f) obj.alpha = clampFloat(props.alpha, 0.0f, 1.0f);
    if (props.scale > 0.0f) { obj.scaleX = props.scale; obj.scaleY = props.scale; }
    obj.rotation += props.rotation;
    obj.flags ^= props.id;
    for (const auto& kv : props.values) obj.properties[kv.first] = kv.second;
    if (cb) cb(props.id);
    return 0;
}

std::uint32_t emoteSurfaceBufferPushOrRotate(std::vector<std::array<std::uint8_t*, 4>>& buffers,
                                             const std::array<std::uint8_t*, 4>& item,
                                             std::size_t capacity) {
    if (capacity == 0) return 35u;
    buffers.push_back(item);
    while (buffers.size() > capacity) {
        auto old = buffers.front();
        buffers.erase(buffers.begin());
        for (std::uint8_t* p : old) {
            // Ownership is documented as caller-owned; the wrapper only drops
            // the pointer after the rotation and never frees shared buffers.
            p = nullptr;
        }
    }
    for (auto& slot : buffers.back()) {
        if (!slot) return 35u;
    }
    return 0;
}

std::uint32_t emoteScriptBlockAsyncUpdate(
    ScriptBlock& block,
    const std::function<void(const std::string&, const std::string&)>& onEntry) {
    if (block.done) return 0;
    constexpr std::size_t kBudget = 64;
    std::size_t processed = 0;
    while (block.cursor < block.entries.size() && processed < kBudget) {
        auto& kv = block.entries[block.cursor++];
        block.keys[kv.first] = kv.second;
        if (onEntry) onEntry(kv.first, kv.second);
        ++processed;
    }
    if (block.cursor >= block.entries.size()) block.done = true;
    return block.done ? 0u : static_cast<std::uint32_t>(PsbResult::pending);
}

std::uint32_t psbLayerSerializeProperties(const EmoteLayer& layer, const FieldMap& props,
                                          Bytes& out) {
    ByteWriter w;
    w.be32(layer.id);
    w.be32(static_cast<std::uint32_t>(props.size()));
    for (const auto& kv : props) {
        writeLengthString(w, kv.first + "_");
        writeLengthString(w, kv.second);
    }
    out = std::move(w.out);
    return 0;
}

std::uint32_t psbSerializeLayerProperties(const EmoteLayer& layer, Bytes& out) {
    FieldMap props;
    props["id"] = std::to_string(layer.id);
    props["file"] = std::to_string(layer.fileId);
    props["left"] = std::to_string(layer.left);
    props["alpha"] = std::to_string(layer.alpha);
    props["scale"] = std::to_string(layer.scale);
    props["rotate"] = std::to_string(layer.rotate);
    props["mode"] = std::to_string(layer.mode);
    props["width"] = std::to_string(layer.width);
    props["height"] = std::to_string(layer.height);
    props["mask"] = std::to_string(layer.mask);
    return psbLayerSerializeProperties(layer, props, out);
}

std::uint32_t applyPsbLayerFilterMode(EmoteLayer& layer, std::uint32_t mode,
                                      std::uint32_t outline, std::uint32_t color) {
    layer.filterMode = mode;
    layer.outline = outline;
    if (color != 0) layer.color = color;
    if (mode > 7u) return 0x1bu;
    layer.mode = static_cast<int>(mode);
    return 0;
}

std::uint32_t applyEmoteLayerProperties(EmoteLayer& layer, const FieldMap& props) {
    auto get = [&](const char* key, float& dst) {
        auto it = props.find(key);
        if (it == props.end() || it->second.empty()) return false;
        char* end = nullptr;
        const float v = std::strtof(it->second.c_str(), &end);
        if (!end || end == it->second.c_str()) return false;
        dst = v;
        return true;
    };
    auto getInt = [&](const char* key, std::uint32_t& dst) {
        float v = 0.0f;
        if (!get(key, v)) return false;
        dst = static_cast<std::uint32_t>(v < 0.0f ? 0.0f : v);
        return true;
    };
    auto getMode = [&](const char* key, int& dst) {
        float v = 0.0f;
        if (!get(key, v)) return false;
        dst = static_cast<int>(v);
        return true;
    };
    get("left", layer.left);
    get("alpha", layer.alpha);
    get("scale", layer.scale);
    get("rotate", layer.rotate);
    getMode("width", layer.width);
    getMode("height", layer.height);
    getInt("id", layer.id);
    getInt("file", layer.fileId);
    getMode("mode", layer.mode);
    if (auto it = props.find("mask"); it != props.end())
        layer.mask = static_cast<std::uint32_t>(std::strtoul(it->second.c_str(), nullptr, 0));
    if (auto it = props.find("color"); it != props.end())
        layer.color = static_cast<std::uint32_t>(std::strtoul(it->second.c_str(), nullptr, 0));
    if (auto it = props.find("visible"); it != props.end())
        layer.visible = !(it->second == "0" || it->second == "false");
    return 0;
}

std::uint32_t applyEmoteLabelProperties(EmoteObject& obj, const FieldMap& props) {
    for (const auto& kv : props) {
        if (kv.first == "x") obj.x = std::strtof(kv.second.c_str(), nullptr);
        else if (kv.first == "y") obj.y = std::strtof(kv.second.c_str(), nullptr);
        else if (kv.first == "alpha") obj.alpha = clampFloat(std::strtof(kv.second.c_str(), nullptr), 0.0f, 1.0f);
        else if (kv.first == "scale") {
            obj.scaleX = std::strtof(kv.second.c_str(), nullptr);
            obj.scaleY = obj.scaleX;
        } else if (kv.first == "rotate") obj.rotation = std::strtof(kv.second.c_str(), nullptr);
        else if (kv.first == "text") obj.properties["text"] = kv.second;
        else obj.properties[kv.first] = kv.second;
    }
    return 0;
}

std::uint32_t psbBuildMeshEdgesAndAssignIntervals(MeshData& mesh) {
    mesh.edges.clear();
    mesh.intervals.clear();
    const std::size_t n = mesh.vertices.size();
    if (n == 0 || mesh.indices.size() < 3) return 0;
    struct Edge {
        std::uint32_t a, b;
        std::uint32_t triangle;
    };
    std::vector<Edge> edges;
    edges.reserve(mesh.indices.size());
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::uint32_t tri[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
        for (int e = 0; e < 3; ++e) {
            std::uint32_t a = tri[e];
            std::uint32_t b = tri[(e + 1) % 3];
            if (a >= n || b >= n || a == b) continue;
            if (a > b) std::swap(a, b);
            edges.push_back({a, b, static_cast<std::uint32_t>(i / 3)});
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& x, const Edge& y) {
        return x.a != y.a ? x.a < y.a : x.b < y.b;
    });
    std::vector<std::uint32_t> adjacency(n * n > (1u << 20) ? 0 : 0);
    (void)adjacency;
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t j = i + 1;
        while (j < edges.size() && edges[j].a == edges[i].a && edges[j].b == edges[i].b) ++j;
        const bool shared = (j - i) > 1;
        mesh.edges.push_back(static_cast<std::uint16_t>(edges[i].a));
        mesh.edges.push_back(static_cast<std::uint16_t>(edges[i].b));
        mesh.edges.push_back(static_cast<std::uint16_t>(shared ? 1 : 0));
        const std::uint32_t collinear = (mesh.edges.size() % 2u);
        mesh.intervals.push_back(edges[i].a);
        mesh.intervals.push_back(edges[i].b);
        mesh.intervals.push_back(collinear);
        i = j;
    }
    return 0;
}

std::uint32_t pfr0PsbObjectParseAndBuildRenderData(const Bytes& data, Pfr0Model& model) {
    model = Pfr0Model{};
    if (data.size() < 16) return 35u;
    model.magic = readBE32(data.data());
    if (model.magic != 0x50465230u) return 0x1bu;
    ByteCursor in{data.data(), data.size(), 4, true};
    const std::uint32_t vertexCount = in.be32();
    const std::uint32_t indexCount = in.be32();
    if (!in.ok || vertexCount > 100000u || indexCount > 300000u) return 35u;
    model.vertices.reserve(vertexCount);
    for (std::uint32_t i = 0; i < vertexCount; ++i) {
        Pfr0Vertex v;
        v.x = in.bei16();
        v.y = in.bei16();
        v.z = in.bei16();
        v.w = in.bei16();
        v.u = in.be16();
        v.v = in.be16();
        if (!in.ok) return 35u;
        model.vertices.push_back(v);
    }
    model.indices.reserve(indexCount);
    for (std::uint32_t i = 0; i < indexCount; ++i) {
        model.indices.push_back(in.be16());
        if (!in.ok) return 35u;
    }
    model.renderData.assign(data.begin(), data.end());
    return 0;
}

std::uint32_t emoteRenderObjectConstructor(RenderObject& obj, std::uint32_t id,
                                           float width, float height) {
    obj = RenderObject{};
    obj.id = id;
    obj.width = width;
    obj.height = height;
    obj.centerX = width * 0.5f;
    obj.centerY = height * 0.5f;
    obj.bounds = {0.0f, 0.0f, width, height};
    obj.transform = TransformConfig{};
    obj.transform.bounds[2] = width;
    obj.transform.bounds[3] = height;
    obj.matrix = Matrix2D{};
    obj.visible = true;
    return 0;
}

std::uint32_t decodeFourVarintFields(ByteCursor& in, std::uint32_t out[4]) {
    if (!in.ok) return 35u;
    std::uint32_t values[4] = {0, 0, 0, 0};
    for (int field = 0; field < 4; ++field) {
        std::uint32_t v = 0;
        unsigned shift = 0;
        for (int n = 0; n < 5; ++n) {
            const std::uint8_t b = in.u8();
            if (!in.ok) return 35u;
            v |= static_cast<std::uint32_t>(b & 0x7fu) << shift;
            if ((b & 0x80u) == 0) break;
            shift += 7;
        }
        values[field] = v;
    }
    for (int i = 0; i < 4; ++i) out[i] = values[i];
    return 0;
}

std::uint32_t encodeFourVarintFields(const std::uint32_t in[4], Bytes& out) {
    ByteWriter w;
    for (int field = 0; field < 4; ++field) {
        std::uint32_t v = in[field];
        do {
            std::uint8_t b = static_cast<std::uint8_t>(v & 0x7fu);
            v >>= 7;
            if (v) b |= 0x80u;
            w.u8(b);
        } while (v);
    }
    out = std::move(w.out);
    return 0;
}

std::uint32_t decodeFourVarintFieldsToQ16(ByteCursor& in, float out[4]) {
    std::uint32_t raw[4] = {0, 0, 0, 0};
    const std::uint32_t r = decodeFourVarintFields(in, raw);
    if (r) return r;
    for (int i = 0; i < 4; ++i) {
        const std::int32_t signedValue = static_cast<std::int32_t>(raw[i] >> 1) ^
                                        -static_cast<std::int32_t>(raw[i] & 1u);
        out[i] = static_cast<float>(signedValue) / 65536.0f;
    }
    return 0;
}

std::uint32_t emotePsbTimelineUpdate(TextLayer& layer, double deltaMs) {
    if (!layer.active) return 0;
    const double dt = deltaMs < 0.0 ? 0.0 : deltaMs;
    layer.time += dt;
    if (layer.lines.empty()) {
        layer.elementIndex = 0;
        layer.elementCount = 0;
        return 0;
    }
    if (layer.elementCount == 0) layer.elementCount = layer.lines.size();
    const double step = 1.0;
    const double advance = dt / (1000.0 * step);
    const double next = std::floor(layer.time);
    (void)advance;
    while (layer.elementIndex < layer.elementCount && layer.time >= next) {
        if (layer.updateCallback && !layer.updateCallback(layer.elementIndex)) {
            return static_cast<std::uint32_t>(PsbResult::pending);
        }
        ++layer.elementIndex;
        break;
    }
    if (layer.elementIndex >= layer.elementCount) {
        layer.active = false;
        layer.elementIndex = layer.elementCount;
    }
    return 0;
}

} // namespace artemis::emote
