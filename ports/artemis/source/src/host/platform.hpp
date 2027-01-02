#pragma once

#include "artemis/runtime.hpp"
#include <optional>

namespace artemis {
struct WindowSettings {
    int width = 1280, height = 720;
    std::string entry = "system/first.iet";
    AssetSource assets;
    std::uint64_t surfaceCacheBytes = 0;
    bool sideCut = false;
    ScriptDebug debug;
    ScriptCharset charset = ScriptCharset::utf8;
};

bool readSettings(Resources& files, WindowSettings& settings, std::string& error);
// Packed big-endian character code, not an offset into a continuous alphabet.
std::optional<std::uint16_t> shiftJisUnit(std::uint32_t cp);
// Current projection from device pixels to logical stage coordinates.
struct TouchProjection {
    float left, top, scaleX, scaleY;
};
TouchProjection touchProjection(const Frame& frame);
bool registerInput(Host& host);
void unregisterInput();
void collectWindowEvents(Host& host);
void projectPointerEvents(Frame& frame);
// One owner per player. Loader callbacks carry an opaque ticket, never a
// pointer to the runtime or to a request that can disappear during shutdown.
class HttpClient {
    struct Request {
        unsigned handle = 0;
        std::string key;
        Fields response;
#ifdef ARTEMIS_DIAGNOSTICS
        std::uint64_t source = 0;
#endif
    };
    Host& host_;
    std::unordered_map<std::uintptr_t, Request> pending_;
    bool closed_ = false;

    static HttpClient* current();
    static void complete(unsigned handle, void* ticket, int status, const char* data,
                         std::size_t size, bool ok);
public:
    explicit HttpClient(Host& host) : host_(host) {}
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;
    ~HttpClient() { close(); }
    Reply send(const Command& command);
    void close();
};
Reply platformCommand(Host& host, HttpClient& http, const Command& command, bool local);
// Synchronous modal result: '0' (cancel) or '1' followed by the input text.
Reply showDialog(const Command& command);
} // namespace artemis
