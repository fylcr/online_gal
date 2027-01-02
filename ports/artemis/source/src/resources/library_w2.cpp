#include "library_w2.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace artemis::library::parity::w2 {

void rgb565HistogramAccumulate(const Rgb565HistogramState& state,
                               std::uint8_t* const* rowPointers,
                               std::int32_t rowCount) {
    if (state.pixelsPerRow == 0 || !state.lutRows || !rowPointers || rowCount <= 0) return;
    for (std::int32_t row = 0; row < rowCount; ++row) {
        std::uint8_t* p = rowPointers[row];
        if (!p) continue;
        for (std::uint32_t col = 0; col < state.pixelsPerRow; ++col, p += 3) {
            const std::uint32_t tables = (static_cast<std::uint32_t>(p[0]) >> 1) & 0x7cu;
            const std::uint8_t* base = state.lutRows[tables / sizeof(void*)];
            if (!base) continue;
            const std::size_t off =
                (static_cast<std::size_t>((static_cast<std::uint32_t>(p[1]) << 4) & 0xfc0u)) +
                static_cast<std::size_t>((static_cast<std::uint32_t>(p[2]) >> 2) & 62u);
            std::uint16_t cell = 0;
            std::memcpy(&cell, base + off, sizeof(cell));
            if (cell != 0xffffu) cell = static_cast<std::uint16_t>(cell + 1u);
            std::memcpy(const_cast<std::uint8_t*>(base) + off, &cell, sizeof(cell));
        }
    }
}

void ChunkedObjectArray::clear() {
    blocks.clear();
    elementCount = 0;
}

std::size_t ChunkedObjectArray::blocksFor(std::size_t count) {
    if (count == 0) return 0;
    return (count + kElementsPerBlock - 1) / kElementsPerBlock;
}

bool ChunkedObjectArray::append(const Element& element) {
    const std::size_t blockIndex = elementCount / kElementsPerBlock;
    const std::size_t slot = elementCount % kElementsPerBlock;
    if (blockIndex >= blocks.size()) {
        const std::size_t needed = blockIndex + 1;
        const std::size_t oldCapacity =
            blocks.empty() ? 0 : blocks.capacity() * kElementsPerBlock;
        if (needed * kElementsPerBlock > oldCapacity) {
            blocks.reserve(needed);
        }
        blocks.resize(needed);
    }
    if (blocks[blockIndex].size() < kElementsPerBlock) {
        blocks[blockIndex].resize(kElementsPerBlock);
    }
    blocks[blockIndex][slot] = element;
    ++elementCount;
    return true;
}

bool deserializeChunkedObjectArray(
    ChunkedObjectArray& out,
    const std::function<bool(std::uint32_t&)>& readCount,
    const std::function<bool(ChunkedObjectArray::Element&)>& readElement) {
    std::uint32_t count = 0;
    if (!readCount || !readCount(count)) return false;
    out.clear();
    if (count == 0) return true;
    out.blocks.reserve(ChunkedObjectArray::blocksFor(count));
    for (std::uint32_t i = 0; i < count; ++i) {
        ChunkedObjectArray::Element element{};
        if (!readElement || !readElement(element)) return false;
        out.append(element);
    }
    return true;
}

namespace {
// Read and write from the same schema. A failed operation never publishes
// part of a record to the caller. The actual file/stream envelope is separate.
class Fields {
    const ArchiveFields* input_ = nullptr;
    std::size_t pos_ = 0;
public:
    ArchiveFields output;
    explicit Fields(const ArchiveFields* input = nullptr) : input_(input) {}
    bool reading() const { return input_ != nullptr; }
    std::size_t remaining() const { return input_ ? input_->size() - pos_ : 0; }
    bool number(unsigned tag, std::uint32_t& value, ArchiveKind kind = ArchiveKind::word) {
        if (input_) {
            if (!remaining()) return false;
            const auto& f = (*input_)[pos_++];
            if (f.kind != kind || f.tag != tag || !f.text.empty()) return false;
            value = f.value;
        } else output.push_back({kind, tag, value, {}});
        return kind != ArchiveKind::byte || value <= 255;
    }
    bool byte(unsigned tag, std::uint8_t& value) {
        std::uint32_t v = value;
        if (!number(tag, v, ArchiveKind::byte)) return false;
        value = static_cast<std::uint8_t>(v);
        return true;
    }
    bool marker(unsigned tag, std::uint32_t expected) {
        auto word = expected;
        return number(tag, word) && word == expected;
    }
    bool text(unsigned tag, std::string& value) {
        if (input_) {
            if (!remaining()) return false;
            const auto& f = (*input_)[pos_++];
            if (f.kind != ArchiveKind::text || f.tag != tag || f.value) return false;
            value = f.text;
        } else output.push_back({ArchiveKind::text, tag, 0, value});
        return true;
    }
};

bool transfer(Fields& f, BackLogPage& p) {
    return f.number(0, p.words[0], ArchiveKind::rawWord) && f.number(1, p.words[1]) &&
           f.number(2, p.words[2]) && f.number(3, p.words[3]) && f.text(4, p.text);
}
bool transfer(Fields& f, IconInfo& icon) {
    return f.byte(1, icon.flag) && f.text(2, icon.name);
}
bool transfer(Fields& f, GlyphInfo& g) {
    for (unsigned i = 0; i < g.flags.size(); ++i) if (!f.byte(1 + i, g.flags[i])) return false;
    if (!f.text(4, g.name) || !f.text(5, g.file)) return false;
    for (unsigned i = 0; i < g.metrics.size(); ++i) if (!f.number(6 + i, g.metrics[i])) return false;
    return true;
}
bool transfer(Fields& f, ScriptBlock& b) {
    if (!f.number(2, b.line) || !f.text(3, b.name) || b.attributes.size() > UINT32_MAX) return false;
    std::uint32_t count = static_cast<std::uint32_t>(b.attributes.size());
    if (!f.number(0, count, ArchiveKind::rawWord)) return false;
    if (f.reading()) {
        if (count > f.remaining() / 2) return false;
        for (; count; --count) {
            std::string key, value;
            if (!f.text(0, key) || !f.text(0, value) ||
                !b.attributes.emplace(std::move(key), std::move(value)).second) return false;
        }
    } else {
        for (auto& entry : b.attributes) {
            auto key = entry.first;
            if (!f.text(0, key) || !f.text(0, entry.second)) return false;
        }
    }
    return true;
}
bool transfer(Fields& f, FontProperty& p) {
    constexpr unsigned order[] = {3,4,5,6,10,7,8,9,11,12,13,14,15,16,17,18,19,1,2,
                                  20,37,38,21,39,40,22,23,24,33,34,25,26,27,28,29,30,31,36};
    if (!f.marker(35, 2)) return false;
    for (auto tag : order) {
        if (tag <= 2) {
            if (!f.text(tag, p.strings[tag - 1])) return false;
        } else {
            const bool flag = tag == 9 || tag == 15 || tag == 30 || tag == 31;
            if (!f.number(tag, p.numbers[tag], flag ? ArchiveKind::byte : ArchiveKind::word)) return false;
        }
    }
    return true;
}

template<class T> bool encode(ArchiveFields& out, T item) {
    Fields fields;
    if (!transfer(fields, item)) return false;
    out = std::move(fields.output);
    return true;
}
template<class T> bool decode(const ArchiveFields& input, T& out) {
    T item{};
    Fields fields(&input);
    if (!transfer(fields, item) || fields.remaining()) return false;
    out = std::move(item);
    return true;
}
} // namespace

bool encodeRecord(ArchiveFields& out, const BackLogPage& value) { return encode(out, value); }
bool decodeRecord(const ArchiveFields& in, BackLogPage& value) { return decode(in, value); }
bool encodeRecord(ArchiveFields& out, const IconInfo& value) { return encode(out, value); }
bool decodeRecord(const ArchiveFields& in, IconInfo& value) { return decode(in, value); }
bool encodeRecord(ArchiveFields& out, const GlyphInfo& value) { return encode(out, value); }
bool decodeRecord(const ArchiveFields& in, GlyphInfo& value) { return decode(in, value); }
bool encodeRecord(ArchiveFields& out, const ScriptBlock& value) { return encode(out, value); }
bool decodeRecord(const ArchiveFields& in, ScriptBlock& value) { return decode(in, value); }
bool encodeRecord(ArchiveFields& out, const FontProperty& value) { return encode(out, value); }
bool decodeRecord(const ArchiveFields& in, FontProperty& value) { return decode(in, value); }

ArchiveFields caretPrefix(const CaretSnapshot& state) {
    const bool pending = state.alternate || std::any_of(state.flags.begin(), state.flags.end(),
                                                       [](auto v) { return v != 0; });
    return {{ArchiveKind::word, 1, pending ? 0u : state.first < 5 ? state.first : state.second, {}},
            {ArchiveKind::word, 2, pending ? state.first : state.second, {}},
            {ArchiveKind::text, 3, 0, state.text}, {ArchiveKind::word, 4, state.position, {}}};
}

namespace {
bool traverseNode(const std::shared_ptr<DispatchNode>& node, std::int32_t a,
                  std::int32_t b, bool& assertion) {
    if (!node) return true;
    if (!traverseNode(node->left, a, b, assertion)) return false;
    if (!node->object) {
        assertion = true;
        return false;
    }
    node->object->invokeSlot114(a, b);
    return traverseNode(node->right, a, b, assertion);
}
}  // namespace

bool traverseSharedTree(const SharedTreeDispatch& state, std::int32_t a,
                        std::int32_t b, bool* assertionFailed) {
    bool assertion = false;
    if (assertionFailed) *assertionFailed = false;
    if (state.mode == 1) {
        for (const auto& entry : state.indexed) {
            if (!entry) {
                assertion = true;
                break;
            }
            if (!traverseNode(entry, a, b, assertion)) break;
        }
    } else if (state.mode == 0) {
        traverseNode(state.root, a, b, assertion);
    }
    if (assertionFailed) *assertionFailed = assertion;
    return !assertion;
}

std::int32_t waveCheckedWrite(WaveForwardStateV2& state, const std::uint8_t* data,
                              std::size_t length, std::vector<std::uint8_t>& scratch) {
    if (state.forwardMode) {
        if (!state.forward) return -1;
        return state.forward->writeBuffered(data, length);
    }
    if (!state.hasData) return 0;
    if (!state.primary) return -1;
    std::size_t remaining = length;
    if (state.consumed < state.limit) {
        remaining = std::min(remaining, state.limit - state.consumed);
    } else {
        remaining = 0;
    }
    std::int32_t first = state.primary->appendFromSource(data, remaining);
    if (first > 0) {
        const std::size_t added = static_cast<std::size_t>(first);
        state.consumed += added;
        if (added <= length) {
            scratch.assign(data + added, data + length);
        } else {
            scratch.assign(data, data + length);
        }
    } else {
        scratch.assign(data, data + length);
    }
    std::int32_t result = first;
    if (state.consumed >= state.limit && state.forward) {
        state.forwardMode = true;
        const std::int32_t second = state.forward->writeBuffered(
            scratch.data(), scratch.size());
        result += second;
    }
    return result;
}

bool waveCheckedSync(WaveForwardStateV2& state) {
    if (state.forwardMode) {
        if (!state.forward) return false;
        state.forward->syncDestination();
        return true;
    }
    if (!state.hasData) return true;
    if (!state.primary) return false;
    state.primary->flushPending(state.field7, 0);
    state.consumed = 0;
    return true;
}

bool luaSetPropertyGuarded(LuaPropertyRuntime& runtime, int objectIndex,
                           const std::string& propertyName) {
    int env = runtime.getFEnv(objectIndex);
    runtime.rawGet(env, propertyName);
    if (runtime.isNil(-1)) {
        runtime.getMetatableFromRegistry(env);
        runtime.rawGet(-1, propertyName);
        if (runtime.isNil(-1)) {
            runtime.setTop(-2);
            runtime.createTable();
            runtime.pushValue(env);
            runtime.rawSet(-3);
            return true;
        }
    }
    int closure = runtime.getClosureUpvalue(-1, 2);
    if (runtime.isNil(closure)) {
        runtime.error("property '" + propertyName + "' is read only");
        return false;
    }
    runtime.callClosure(2);
    return true;
}

bool luaUserdataRegistryUpdate(LuaUserdataRegistry& runtime,
                               std::uint8_t* userdata, std::uint32_t* outField40) {
    if (!userdata) return false;
    int ref20 = 0;
    int ref28 = 0;
    std::memcpy(&ref20, userdata + 0x20, sizeof(ref20));
    std::memcpy(&ref28, userdata + 0x28, sizeof(ref28));
    runtime.rawGetI(-10000, ref20);
    runtime.pushValue(-3);
    runtime.pushValue(-3);
    runtime.setTop(-2);
    runtime.rawGetI(-10000, ref28);
    runtime.replace(1);
    runtime.rawSet(-3);
    const std::uint32_t zero = 0;
    std::memcpy(userdata + 0x40, &zero, sizeof(zero));
    if (outField40) *outField40 = 0;
    return true;
}

int initializePostscriptCmaps(CmapsInitState& state, std::uint32_t param2,
                              std::uint32_t param3, std::uint32_t param4,
                              std::uint32_t param5, bool param6, std::uint32_t param7,
                              std::uint32_t param8, std::uint32_t param9,
                              const CmapsFixedData& fixed, const CmapsLookup& lookup,
                              const CmapsSetupFont& setupFont) {
    state = CmapsInitState{};
    const std::uint32_t handle = param2;  // caller maps param2+0x60 already
    std::uint32_t resource = 0;
    if (!lookup || !lookup(handle, "postscript-cmaps", resource) || resource == 0) {
        return 7;
    }
    state.initializedFlag68 = 1;
    state.field64 = 0;
    state.field1348 = resource;
    state.field8 = param3;
    state.field4 = param2;
    state.objectBase0 = resource;
    if (param4 != 0) {
        state.field12 = param4;
        state.field16 = param4 + 20;   // +0x14
        state.field20 = param4 + 56;   // +0x38
        if (setupFont) setupFont(param4);
        state.field72 = 0;
        state.field76 = param4;
        if (param6) state.field72 = param4 + 36;  // +0x24
    }
    state.initFields32_40 = {{0, 0, 0, 0}};
    state.initFields80_104 = {{
        fixed.table187356[0], fixed.table187356[1], fixed.table187356[2],
        fixed.table187356[3]}};
    state.field1352 = param2 + 16;
    state.field1468 = param7;
    state.field1356 = param4;
    state.field1472 = param8;
    state.field1464 = param5;
    state.field1476 = fixed.table187356[4];
    state.field1484 = fixed.table187356[5] ^ fixed.tail187396;
    return 0;
}

bool runBoostFunctionErrorPath(BoostFunctionState& state) {
    if (!state.gateF4) return true;
    if (state.field144 == 0 && state.field177 == 0) {
        if (state.dispatch) {
            state.dispatch->onEmptyFunctionError("call to empty boost::function");
        }
        state.field18c = 0;
        state.field190 = 0;
        return false;
    }
    if (!state.dispatch) {
        if (state.objectBase == 0) return false;
        return false;
    }
    const std::int32_t slot2c = state.dispatch->invokeSlot2c();
    state.field180 = static_cast<std::uint32_t>(slot2c);
    std::int32_t out18c = 0;
    std::int32_t out190 = 0;
    state.dispatch->invokeSlot14(out18c);
    state.dispatch->invokeSlot18(out190);
    state.field18c = out18c;
    state.field190 = out190;
    state.field7c = static_cast<std::uint32_t>(slot2c);
    return true;
}

}  // namespace artemis::library::parity::w2
