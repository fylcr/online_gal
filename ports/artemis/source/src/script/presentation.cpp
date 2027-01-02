#include <artemis/presentation.hpp>
#include <artemis/slot_io.hpp>

namespace artemis::slot {
namespace {
constexpr unsigned maxNames = 4096, maxCommands = 1024;
constexpr unsigned layerSequences = 26, effectPlays = 53;

bool validKey(const std::string& key) {
    return !key.empty() && key.size() <= 512 && key.find('\0') == key.npos;
}

bool accepts(const std::string& key, const Command& block, unsigned table, unsigned index) {
    const auto id = block.args.find("id");
    if (id == block.args.end() || id->second != key) return false;
    if (table == effectPlays) return block.name == "seplay" || block.name == "sefadein";
    if (index != 0) return block.name == "lyprop" || block.name == "lyedit";
    return block.name == "lyc" || block.name == "lyc2" || block.name == "image";
}

bool writeBlock(Writer& w, const Command& block) {
    return w.word(block.line) && w.string(block.name, 16) && w.fields(block.args);
}

bool readBlock(Reader& r, Command& block) {
    return r.signedWord(block.line) && r.string(block.name, 16) && r.fields(block.args);
}
} // namespace

bool Presentation::encode(std::string& bytes) const {
    Writer w;
    if (!w.word(layerSequences) || !w.count(layers.size(), maxNames)) return false;
    for (const auto& [key, sequence] : layers) {
        if (!validKey(key) || !w.string(key) || sequence.empty() || !w.count(sequence.size(), maxCommands)) return false;
        for (unsigned n = 0; n < sequence.size(); ++n)
            if (!accepts(key, sequence[n], layerSequences, n) || !writeBlock(w, sequence[n])) return false;
    }
    if (!w.word(effectPlays) || !w.count(effects.size(), maxNames)) return false;
    for (const auto& [key, block] : effects)
        if (!validKey(key) || !w.string(key) || !accepts(key, block, effectPlays, 0) || !writeBlock(w, block)) return false;
    bytes.swap(w.bytes);
    return true;
}

bool Presentation::decode(std::string_view bytes) {
    if (bytes.size() > maxSection) return false;
    Reader r(bytes);
    Presentation next;
    std::uint32_t tag, count;
    if (!r.word(tag) || tag != layerSequences || !r.count(count, maxNames)) return false;
    for (unsigned i = 0; i < count; ++i) {
        std::string key;
        std::uint32_t length;
        if (!r.string(key, 512) || !validKey(key) || !r.count(length, maxCommands) || !length) return false;
        auto [it, inserted] = next.layers.try_emplace(std::move(key));
        if (!inserted) return false;
        auto& sequence = it->second;
        for (unsigned n = 0; n < length; ++n) {
            auto& block = sequence.emplace_back();
            if (!readBlock(r, block) || !accepts(it->first, block, tag, n)) return false;
        }
    }
    if (!r.word(tag) || tag != effectPlays || !r.count(count, maxNames)) return false;
    for (unsigned i = 0; i < count; ++i) {
        std::string key;
        Command block;
        if (!r.string(key, 512) || !validKey(key) || !readBlock(r, block) || !accepts(key, block, tag, 0) ||
            !next.effects.emplace(std::move(key), std::move(block)).second) return false;
    }
    if (!r.rest.empty()) return false;
    *this = std::move(next);
    return true;
}
} // namespace artemis::slot
