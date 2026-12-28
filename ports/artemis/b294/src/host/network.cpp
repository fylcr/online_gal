#include "../resources/remote_catalog.hpp"
#include "../resources/library_helpers.hpp"
#include "diagnostics.hpp"

#include "../resources/resource_w2.hpp"
#include <emscripten/emscripten.h>
#include <emscripten/wget.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <vector>

namespace artemis {
namespace {
std::string folded(std::string path) {
    for (auto& c : path) {
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return path;
}

bool validPath(const std::string& name) {
    if (name.empty() || name.front() == '/' || name.back() == '/' ||
        name.find_first_of("\\%?#:") != std::string::npos) return false;
    for (unsigned char c : name) if (c < 32 || c == 127) return false;
    const std::string path = '/' + name + '/';
    return path.find("//") == std::string::npos && path.find("/../") == std::string::npos &&
           path.find("/./") == std::string::npos;
}

// Both settings can name a logical HTTP(S) origin. Only an absolute path on
// the host's own origin may reach wget; the authority is diagnostic metadata.
struct MirrorLocation {
    std::string origin;
    std::string path;
};

bool mirrorLocation(const std::string& text, MirrorLocation& location, std::string& error) {
    auto uri = library::parity::parseUri(text);
    if (uri.hasAuthority || !uri.scheme.empty()) {
        const auto scheme = folded(uri.scheme);
        const auto authority = uri.authority();
        if (!uri.hasAuthority || (scheme != "http" && scheme != "https") || uri.host.empty() ||
            uri.port.find_first_not_of("0123456789") != std::string::npos ||
            text != uri.scheme + "://" + authority + uri.path) {
            error = "system.ini: invalid asset source";
            return false;
        }
        location.origin = scheme + "://" + authority;
        if (uri.path.empty()) uri.path = "/";
    }
    const auto& path = uri.path;
    if (path.empty() || path.front() != '/' || path.find("//") != std::string::npos ||
        path.find("..") != std::string::npos || path.find(':') != std::string::npos ||
        text.find_first_of("%?#\\") != std::string::npos ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; })) {
        error = "system.ini: invalid asset mirror path";
        return false;
    }
    location.path = std::move(uri.path);
    return true;
}

constexpr const char* CacheDatabase = "artemis-cpp-trial-v1_cache";

struct CacheKeys {
    std::string payload;
    std::string digest;

    explicit CacheKeys(const std::string& path) : payload(path) {
        // A manifest may also contain a literal file named e.g. image.sha1.
        // '?' cannot occur in a validated path. Never send this IDB key to wget.
        if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".sha1") == 0)
            payload += "?payload";
        digest = payload + ".sha1";
    }
};

void expireChangedAsset(const std::string& path, const std::string& expected) {
    const CacheKeys keys(path);
    void* bytes = nullptr;
    int size = 0, failed = 0;
    emscripten_idb_load(CacheDatabase, keys.digest.c_str(), &bytes, &size, &failed);
    std::unique_ptr<void, decltype(&std::free)> owned(bytes, std::free);
    // The load API conflates absent records and read errors. Neither proves a
    // version change. receive() still checks the actual payload on every hit.
    if (failed) {
        trace("network", "cache-digest-unavailable", path, failed);
        return;
    }
    if (bytes && size == static_cast<int>(expected.size()) &&
        std::memcmp(bytes, expected.data(), expected.size()) == 0) return;
    owned.reset();
    trace("network", "cache-digest-mismatch", path, size);
    for (const auto* key : {&keys.payload, &keys.digest}) {
        int error = 0;
        emscripten_idb_delete(CacheDatabase, key->c_str(), &error);
        if (error) trace("network", "cache-delete-error", *key, error);
    }
}

bool download(const std::string& url, Bytes& out, std::string& error) {
    diagnostics::Span span("network", "download");
    trace("network", "request", url);
    void* data = nullptr;
    int size = 0, failed = 0;
    emscripten_wget_data(url.c_str(), &data, &size, &failed);
    std::unique_ptr<void, decltype(&std::free)> buffer(data, std::free);
    if (failed || size < 0 || (size && !data)) {
        error = "failed to load: " + url;
        trace("network", "error", url, failed);
        return false;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    out.clear();
    if (size) out.assign(bytes, bytes + size);
    trace("network", "complete", url, size);
    span.finish(Status::ok);
    return true;
}
} // namespace

bool RemoteCatalog::open(const AssetSource& source, std::string& error) {
    error.clear();
    // Mark the operation before the first suspension. A second open must
    // neither reset a running enumeration nor redirect an active filesystem.
    if (state_ != State::empty) {
        error = "asset catalog already initialized or busy";
        return false;
    }
    state_ = State::opening;
    const bool ok = source.root.empty() || rebuild(source, error);
    state_ = ok ? State::ready : State::failed;
    if (!ok) trace("network", "catalog-error", error);
    return ok;
}

bool RemoteCatalog::rebuild(const AssetSource& source, std::string& error) {
    MirrorLocation root;
    if (!mirrorLocation(source.root, root, error)) return false;
    if (root.path.back() != '/') root.path += '/';
    MirrorLocation list;
    if (source.hashList.empty()) {
        list.path = root.path + "list.txt";
    } else {
        if (!mirrorLocation(source.hashList, list, error)) return false;
        if (!validPath(list.path.substr(1))) {
            error = "system.ini: invalid asset hash list path";
            return false;
        }
    }
    Bytes bytes;
    if (!download(list.path, bytes, error)) {
        error = "Download list failed: " + error;
        return false;
    }
    std::istringstream lines(std::string(bytes.begin(), bytes.end()));
    decltype(assets_) assets;
    // Only read pointers into the staged map; rehash preserves node addresses.
    std::vector<const Asset*> ordered;
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.compare(0, 3, "\xef\xbb\xbf") == 0) line.erase(0, 3);
        const auto comma = line.rfind(',');
        const auto name = line.substr(0, comma);
        const auto digest = comma == std::string::npos ? std::string() : folded(line.substr(comma + 1));
        const auto entry = assets.emplace(folded(name), Asset{name, digest});
        if (!entry.second || !validPath(name) || digest.size() != 40 ||
            digest.find_first_not_of("0123456789abcdef") != std::string::npos) {
            error = "invalid or ambiguous entry in asset list: " + name;
            return false;
        }
        ordered.push_back(&entry.first->second);
    }
    if (assets.empty()) {
        error = "empty asset list";
        return false;
    }
    // Validate the entire list before mutating IDB. Sweep in manifest order,
    // including files that this player may never request. Stay in State::opening.
    for (const auto* asset : ordered)
        expireChangedAsset(root.path + asset->name, asset->digest);
    source_ = root.origin + root.path;
    mirror_ = std::move(root.path);
    assets_.swap(assets);
    trace("network", "catalog", source_, assets_.size());
    return true;
}

bool RemoteCatalog::contains(const std::string& path) const {
    return state_ == State::ready && assets_.find(folded(path)) != assets_.end();
}

bool RemoteCatalog::fetch(const std::string& path, Bytes& out, std::string& error) {
    out.clear();
    error.clear();
    // Never interpret a script path as a URL or look for another runtime.
    if (state_ != State::ready || assets_.empty()) return false;
    const auto it = assets_.find(folded(path));
    if (it == assets_.end()) {
        error = "resource not in asset list: " + path;
        return false;
    }
    if (active_) {
        error = "asset transfer already in progress";
        return false;
    }
    active_.emplace(Transfer{it->second, mirror_ + it->second.name, {}});
    const bool ok = readFile(*active_) || receive(*active_, error);
    if (ok) out.swap(active_->bytes);
    active_.reset();
    return ok;
}

bool RemoteCatalog::receive(Transfer& request, std::string& error) {
    // Neither IDB nor these session files are trusted for a different entry.
    const auto& asset = request.asset;
    const auto& key = request.key;
    auto& out = request.bytes;
    const std::string url = key + '?' + asset.digest;
    const CacheKeys keys(key);
    int exists = 0;
    int failed = 0;
    emscripten_idb_exists(CacheDatabase, keys.payload.c_str(), &exists, &failed);
    if (failed) trace("network", "cache-probe-error", key, failed);
    if (!failed && exists) {
        void* bytes = nullptr;
        int size = 0;
        emscripten_idb_load(CacheDatabase, keys.payload.c_str(), &bytes, &size, &failed);
        std::unique_ptr<void, decltype(&std::free)> owned(bytes, &std::free);
        const auto* first = static_cast<const std::uint8_t*>(bytes);
        if (!failed && size >= 0 && (first || !size) &&
            res::w2::verifySha1HexDigest(first, size, asset.digest)) {
            if (size) out.assign(first, first + size);
            owned.reset();
            publishFile(request);
            trace("network", "cache-hit", key, size);
            return true;
        }
        trace("network", failed ? "cache-load-error" : "cache-stale", key, failed);
    }
    if (!download(url, out, error)) {
        error = "Download file " + asset.name + " failed: " + error;
        return false;
    }
    if (!res::w2::verifySha1HexDigest(out.data(), out.size(), asset.digest)) {
        trace("network", "digest-mismatch", key, out.size());
        out.clear();
        error = "asset digest mismatch: " + asset.name;
        return false;
    }
    publishFile(request);
    // wget_data returns an int length. Keep the owned bytes live until
    // Asyncify rewinds and reports the write result.
    std::uint8_t empty = 0;
    failed = 0;
    emscripten_idb_store(CacheDatabase, keys.payload.c_str(), out.empty() ? &empty : out.data(),
                         static_cast<int>(out.size()), &failed);
    if (failed) {
        trace("network", "cache-store-error", key, failed);
        return true; // verified session file remains usable; do not publish a new digest
    }
    emscripten_idb_store(CacheDatabase, keys.digest.c_str(), request.asset.digest.data(),
                         static_cast<int>(asset.digest.size()), &failed);
    trace("network", failed ? "cache-digest-store-error" : "cache-stored", key, failed);
    return true;
}
} // namespace artemis
