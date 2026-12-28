#include "library_helpers.hpp"

#include <cstring>

namespace artemis::library::parity {

namespace {
bool startsWith(const std::string& s, const char* p) {
    const std::size_t n = std::strlen(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}
}  // namespace

UriParts parseUri(const std::string& text) {
    UriParts out;
    const std::size_t hash = text.find('#');
    std::string body = hash == std::string::npos ? text : text.substr(0, hash);
    if (hash != std::string::npos) out.fragment = text.substr(hash + 1);
    const std::size_t q = body.find('?');
    if (q != std::string::npos) {
        out.query = body.substr(q + 1);
        body = body.substr(0, q);
    }
    const std::size_t colon = body.find(':');
    if (colon != std::string::npos) {
        bool schemeOk = colon > 0;
        for (std::size_t k = 0; k < colon && schemeOk; ++k) {
            const unsigned char c = static_cast<unsigned char>(body[k]);
            const bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            const bool digit = c >= '0' && c <= '9';
            schemeOk = k == 0 ? alpha : (alpha || digit || c == '+' || c == '-' || c == '.');
        }
        if (schemeOk) {
            out.scheme = body.substr(0, colon);
            body = body.substr(colon + 1);
        }
    }
    if (startsWith(body, "//")) {
        out.hasAuthority = true;
        body = body.substr(2);
        const std::size_t slash = body.find('/');
        std::string authority = slash == std::string::npos ? body : body.substr(0, slash);
        body = slash == std::string::npos ? std::string() : body.substr(slash);
        const std::size_t at = authority.rfind('@');
        if (at != std::string::npos) authority = authority.substr(at + 1);
        // Only a colon outside a bracketed IPv6 literal introduces a port.
        const auto c = authority.rfind(':');
        const auto end = authority.rfind(']');
        if (c != std::string::npos && (end == std::string::npos || c > end)) {
            out.host = authority.substr(0, c);
            out.port = authority.substr(c + 1);
        } else {
            out.host = authority;
        }
    }
    out.path = body;
    return out;
}

std::string UriParts::authority() const {
    return port.empty() ? host : host + ":" + port;
}

std::size_t eraseNonPrefixedVariables(std::map<std::string, std::string>& vars) {
    std::size_t removed = 0;
    for (auto it = vars.begin(); it != vars.end();) {
        if (startsWith(it->first, "g.") || startsWith(it->first, "s.")) {
            ++it;
        } else {
            it = vars.erase(it);
            ++removed;
        }
    }
    return removed;
}

bool eraseVariableUnlessPrefixed(std::map<std::string, std::string>& vars,
                                 const std::string& key) {
    if (startsWith(key, "g.") || startsWith(key, "s.")) return false;
    auto it = vars.find(key);
    if (it == vars.end()) return false;
    vars.erase(it);
    return true;
}

std::string buildMultipartFormData(const std::string& boundary,
                                   const std::vector<MultipartField>& fields) {
    std::string out;
    for (const auto& f : fields) {
        out += "--" + boundary + "\r\n";
        out += "Content-Disposition: form-data; name=\"" + f.name + "\"";
        if (!f.filename.empty()) out += "; filename=\"" + f.filename + "\"";
        out += "\r\n";
        if (!f.filename.empty()) {
            out += "Content-Type: " + (f.contentType.empty()
                                           ? std::string("application/octet-stream")
                                           : f.contentType) +
                   "\r\n";
        }
        out += "\r\n" + f.value + "\r\n";
    }
    out += "--" + boundary + "--\r\n";
    return out;
}

bool clearFlipTagOnce(FlipTagState& state) {
    if (!state.gateFlag) return false;
    for (auto it = state.tags.begin(); it != state.tags.end(); ++it) {
        if (*it == "flip") {
            state.tags.erase(it);
            return true;
        }
    }
    return false;
}

bool ArchiveReader::readU32(std::uint32_t& out) {
    if (pos + 4 > size) return false;
    out = static_cast<std::uint32_t>(data[pos]) |
          (static_cast<std::uint32_t>(data[pos + 1]) << 8) |
          (static_cast<std::uint32_t>(data[pos + 2]) << 16) |
          (static_cast<std::uint32_t>(data[pos + 3]) << 24);
    pos += 4;
    return true;
}

bool ArchiveReader::readBytes(std::uint8_t* dst, std::size_t n) {
    if (pos + n > size) return false;
    if (n != 0) std::memcpy(dst, data + pos, n);
    pos += n;
    return true;
}

bool ArchiveReader::skip(std::size_t n) {
    if (pos + n > size) return false;
    pos += n;
    return true;
}

bool readChunkedObjectArray(ArchiveReader& reader, std::size_t chunkBytes,
                            std::vector<std::vector<std::uint8_t>>& chunks) {
    std::uint32_t count = 0;
    if (!reader.readU32(count)) return false;
    chunks.clear();
    chunks.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t len = 0;
        if (!reader.readU32(len)) return false;
        const std::size_t cap = chunkBytes == 0 ? len : chunkBytes;
        if (len > cap) return false;
        std::vector<std::uint8_t> chunk(len);
        if (!reader.readBytes(chunk.data(), len)) return false;
        chunks.push_back(std::move(chunk));
    }
    return true;
}

void ArchiveWriter::writeU32(std::uint32_t v) {
    bytes.push_back(static_cast<std::uint8_t>(v & 0xff));
    bytes.push_back(static_cast<std::uint8_t>((v >> 8) & 0xff));
    bytes.push_back(static_cast<std::uint8_t>((v >> 16) & 0xff));
    bytes.push_back(static_cast<std::uint8_t>((v >> 24) & 0xff));
}

void ArchiveWriter::writeU16(std::uint16_t v) {
    bytes.push_back(static_cast<std::uint8_t>(v & 0xff));
    bytes.push_back(static_cast<std::uint8_t>((v >> 8) & 0xff));
}

void ArchiveWriter::writeBytes(const void* src, std::size_t n) {
    const std::uint8_t* p = static_cast<const std::uint8_t*>(src);
    bytes.insert(bytes.end(), p, p + n);
}

void ArchiveWriter::writeString(const std::string& s) {
    writeU32(static_cast<std::uint32_t>(s.size()));
    writeBytes(s.data(), s.size());
}

void saveBackLogPage(ArchiveWriter& out, std::uint32_t pageId,
                     const std::string& text, const TrackedString& tracked) {
    out.writeU32(pageId);
    out.writeString(text);
    out.writeString(tracked.value);
}

void saveIconInfo(ArchiveWriter& out, const IconInfo& info) {
    out.writeU32(info.id);
    out.writeU32(info.x);
    out.writeU32(info.y);
    out.writeU32(info.width);
    out.writeU32(info.height);
    out.writeString(info.name);
}

void saveGlyphInfo(ArchiveWriter& out, const GlyphInfo& info) {
    out.writeU32(info.glyph);
    out.writeU32(info.texture);
    out.writeU32(static_cast<std::uint32_t>(info.advance));
    out.writeU32(info.flags);
}

void saveScriptBlock(ArchiveWriter& out, const std::string& source,
                     const std::map<std::string, std::string>& labels) {
    out.writeString(source);
    out.writeU32(static_cast<std::uint32_t>(labels.size()));
    for (const auto& kv : labels) {
        out.writeString(kv.first);
        out.writeString(kv.second);
    }
}

void saveFontProperty(ArchiveWriter& out, const FontProperty& prop) {
    out.writeString(prop.family);
    out.writeU32(prop.size);
    out.writeU32(prop.style);
    out.writeU32(prop.color);
}

void saveCaret(ArchiveWriter& out, const CaretInfo& info) {
    out.writeString(info.text ? *info.text : std::string());
    out.writeU32(static_cast<std::uint32_t>(info.dequeOffsets.size()));
    for (std::uint32_t off : info.dequeOffsets) out.writeU32(off);
}

void traverseSharedNodeTree(LayerNode* node,
                            const std::function<void(LayerNode&)>& visitor) {
    if (!node) return;
    traverseSharedNodeTree(node->left.get(), visitor);
    visitor(*node);
    node->visitViaSlot114();
    traverseSharedNodeTree(node->right.get(), visitor);
}

bool waveBufferedWrite(WaveState& state, const std::uint8_t* data,
                       std::size_t length) {
    if (!data && length != 0) return false;
    if (state.primary.buffer.size() + length > state.primary.capacity) return false;
    if (state.secondary.buffer.size() + length > state.secondary.capacity) return false;
    state.primary.buffer.insert(state.primary.buffer.end(), data, data + length);
    state.secondary.buffer.insert(state.secondary.buffer.end(), data, data + length);
    state.primary.writePos = state.primary.buffer.size();
    state.secondary.writePos = state.secondary.buffer.size();
    state.pending += static_cast<std::uint32_t>(length);
    return true;
}

void waveBufferedSync(WaveState& state) {
    state.primary.buffer.clear();
    state.secondary.buffer.clear();
    state.primary.writePos = 0;
    state.secondary.writePos = 0;
    state.pending = 0;
    state.offset = 0;
}

bool setLuaPropertyGuarded(LuaPropertySlot& slot, const std::string& envMetatable) {
    if (slot.readonly) return false;
    slot.hasMetatableGuard = true;
    slot.metatableName = envMetatable;
    return true;
}

int UserdataRegistry::rawGet(const std::string& key, UserdataRef& out) const {
    auto it = entries.find(key);
    if (it == entries.end()) return 0;
    out = it->second;
    return 1;
}

int UserdataRegistry::rawSet(const std::string& key, const UserdataRef& value) {
    entries[key] = value;
    return 1;
}

bool userdataRegistryRefUpdate(UserdataRegistry& registry, const std::string& key,
                               const UserdataRef& value,
                               const std::function<void(const UserdataRef&)>& releaseOld) {
    UserdataRef old;
    if (registry.rawGet(key, old) != 0 && releaseOld) releaseOld(old);
    return registry.rawSet(key, value) != 0;
}

}  // namespace artemis::library::parity
