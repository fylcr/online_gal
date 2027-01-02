#pragma once

#include "artemis/runtime.hpp"
#include <list>

namespace artemis {
// Owned by one resource filesystem. No manifest is visible while its
// download is suspended, or to a later player reading its own system.ini.
class RemoteCatalog {
    struct Asset {
        std::string name;
        std::string digest;
    };
    enum class State { empty, opening, ready, failed };
    State state_ = State::empty;
    std::string source_;  // Logical URL, never handed to the network.
    std::string mirror_;  // Validated absolute path on this origin.
    std::unordered_map<std::string, Asset> assets_;

    // The owner keeps the transfer alive across payload and digest operations.
    // On both completion and error it retires before the next probe.
    struct Transfer {
        Asset asset;
        std::string key;
        Bytes bytes;
    };
    std::optional<Transfer> active_;

    // Files in the private session cache hold raw bytes, before decompression.
    struct CachedFile {
        std::string key;
        std::string path;
        std::size_t size;
    };
    std::list<CachedFile> files_;
    std::size_t fileBytes_ = 0;
    void discard(std::list<CachedFile>::iterator entry);
    bool readFile(Transfer& request);
    void publishFile(const Transfer& request);
    bool receive(Transfer& request, std::string& error);
    bool rebuild(const AssetSource& source, std::string& error);
public:
    RemoteCatalog() = default;
    RemoteCatalog(const RemoteCatalog&) = delete;
    RemoteCatalog& operator=(const RemoteCatalog&) = delete;
    ~RemoteCatalog();
    bool open(const AssetSource& source, std::string& error);
    bool contains(const std::string& path) const;
    bool fetch(const std::string& path, Bytes& out, std::string& error);
};
} // namespace artemis
