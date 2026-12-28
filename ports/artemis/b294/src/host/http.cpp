#include "diagnostics.hpp"
#include "platform.hpp"
#include "http_request.hpp"

#include <emscripten/wget.h>

// The legacy loader already provides this length-aware import. The standalone
// player supplies its own implementation via the Emscripten JS library.
extern "C" int artemis_emscripten_async_wget2_data(
    const char* url, const char* method, const char* headers, const void* bytes, unsigned length,
    void* userdata, int release, em_async_wget2_data_onload_func success,
    em_async_wget2_data_onerror_func failure, em_async_wget2_data_onprogress_func progress);

namespace artemis {
void HttpClient::complete(unsigned handle, void* ticket, int status, const char* content,
                          std::size_t size, bool ok) {
    auto* client = current();
    if (!client || client->closed_) return;
    auto& pending = client->pending_;
    const auto it = pending.find(reinterpret_cast<std::uintptr_t>(ticket));
    if (it == pending.end() || it->second.handle != handle) return;
    // Unlink before posting. A duplicate or late callback must not deliver an
    // event to a new player, even if the browser has reused the handle.
    auto node = pending.extract(it);
    auto& req = node.mapped();
#ifdef ARTEMIS_DIAGNOSTICS
    diagnostics::Span span("network", "response", req.source);
    trace("network", "origin", req.key, req.source);
#else
    diagnostics::Span span("network", "response");
#endif
    trace("network", ok ? "received" : "failed", req.key, ok ? std::int64_t(size) : status);
    auto& fields = req.response;
    fields["id"] = std::move(req.key);
    fields["handle"] = std::to_string(handle);
    fields["ok"] = ok ? "1" : "0";
    fields["status"] = std::to_string(status);
    fields["code"] = ok ? "0" : "-2";
    // Both hosts reclaim the response buffer when this callback returns.
    fields[ok ? "data" : "error"] = content ? std::string(content, size) : "";
    client->host_.post({"httpresponse", std::move(fields)});
    span.finish(ok ? Status::ok : Status::error);
}

Reply HttpClient::send(const Command& cmd) {
    if (closed_) return Reply::error("HTTP client closed");
    if (pending_.size() >= 64) return Reply::error("too many outstanding requests");
    HttpRequest wire;
    auto ready = prepareHttpRequest(cmd, host_.files(), wire);
    if (ready.status != Status::ok) return ready;
    // A range read can suspend. Do not register a request after shutdown.
    if (closed_) return Reply::error("HTTP client closed");
    if (pending_.size() >= 64) return Reply::error("too many outstanding requests");
    Request request;
    // Retain only script destinations, not the request URL or payload.
    for (const auto* key : {"varname_code", "varname_data", "function", "label", "file", "handler"}) {
        auto it = cmd.args.find(key);
        if (it != cmd.args.end()) request.response.emplace(*it);
    }
    // Tickets outlive individual players. Do not wrap into a retired ticket.
    static std::uintptr_t next = 1;
    if (!next) return Reply::error("HTTP ticket space exhausted");
    const auto ticket = next++;
    auto success = [](unsigned handle, void* arg, void* data, unsigned size) {
        // wget2_data does not pass the actual HTTP status on success.
        complete(handle, arg, 0, static_cast<const char*>(data), size, true);
    };
    auto failure = [](unsigned handle, void* arg, int status, const char* reason) {
        complete(handle, arg, status, reason, reason ? std::char_traits<char>::length(reason) : 0, false);
    };
    void* const userdata = reinterpret_cast<void*>(ticket);
    const int id = wire.headers.empty()
        ? emscripten_async_wget2_data(wire.url.c_str(), "GET", "", userdata, 1, success, failure, nullptr)
        : artemis_emscripten_async_wget2_data(
              wire.url.c_str(), wire.post ? "POST" : "GET", wire.headers.c_str(),
              wire.body.data(), static_cast<unsigned>(wire.body.size()), userdata, 1,
              success, failure, nullptr);
    if (id < 0) return Reply::error("HTTP request could not start");
    request.handle = static_cast<unsigned>(id);
    request.key = cmd.get("id", std::to_string(id));
#ifdef ARTEMIS_DIAGNOSTICS
    request.source = diagnostics::sequence + 1;
#endif
    trace("network", "send", request.key, id);
    pending_.emplace(ticket, std::move(request));
    return Reply::ok(std::to_string(id));
}

void HttpClient::close() {
    if (closed_) return;
    closed_ = true;
    while (!pending_.empty()) {
        auto node = pending_.extract(pending_.begin());
        const auto& req = node.mapped();
        trace("network", "cancel-delivery", req.key, req.handle);
#ifndef ARTEMIS_ORIGINAL_LOADER
        // The original wire ABI has no abort import. Its XHR may finish but
        // its ticket is retired and is never a pointer into freed storage.
        emscripten_async_wget2_abort(static_cast<int>(req.handle));
#endif
    }
}
} // namespace artemis
