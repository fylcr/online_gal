#include "remote_catalog.hpp"
#include "resource_w2.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace artemis {
namespace {
// MEMFS duplicates the payload in the browser. Retain only a bounded set of
// small files here. Oversize entries still use the persistent IDB cache.
constexpr std::size_t MaxBytes = 16u << 20;
constexpr std::size_t MaxFiles = 128;
}

RemoteCatalog::~RemoteCatalog() {
    while (!files_.empty()) discard(files_.begin());
}

void RemoteCatalog::discard(std::list<CachedFile>::iterator entry) {
    if (std::remove(entry->path.c_str()) != 0)
        trace("network", "cache-unlink-error", entry->key);
    fileBytes_ -= entry->size;
    files_.erase(entry);
}

bool RemoteCatalog::readFile(Transfer& request) {
    const auto entry = std::find_if(files_.begin(), files_.end(),
        [&](const CachedFile& file) { return file.key == request.key; });
    if (entry == files_.end()) return false;

    if (auto* file = std::fopen(entry->path.c_str(), "rb")) {
        auto& bytes = request.bytes;
        bytes.resize(entry->size);
        const bool read = (bytes.empty() || std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size()) &&
                          std::fgetc(file) == EOF && !std::ferror(file);
        if (std::fclose(file) == 0 && read &&
            res::w2::verifySha1HexDigest(bytes.data(), bytes.size(), request.asset.digest)) {
            files_.splice(files_.begin(), files_, entry);
            trace("network", "file-hit", request.key, bytes.size());
            return true;
        }
        bytes.clear();
    }
    trace("network", "file-stale", request.key);
    discard(entry);
    return false;
}

void RemoteCatalog::publishFile(const Transfer& request) {
    const auto& bytes = request.bytes;
    if (bytes.size() > MaxBytes) return;
    // Never use a package name or a save path as a filesystem destination.
    // Exclusive creation also prevents replacing files left by another owner.
    static std::uint64_t serial = 0;
    const auto path = "/tmp/artemis-asset-" + std::to_string(++serial);
    auto* file = std::fopen(path.c_str(), "wbx");
    if (!file) {
        trace("network", "file-create-error", request.key);
        return;
    }
    const bool written = bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (std::fclose(file) != 0 || !written) {
        std::remove(path.c_str());
        trace("network", "file-write-error", request.key);
        return;
    }
    while (files_.size() >= MaxFiles || fileBytes_ > MaxBytes - bytes.size())
        discard(std::prev(files_.end()));
    files_.push_front({request.key, path, bytes.size()});
    fileBytes_ += bytes.size();
    trace("network", "file-ready", request.key, bytes.size());
}
} // namespace artemis
