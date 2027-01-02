#include "http_request.hpp"
#include "wall_clock.hpp"
#include "../resources/library_helpers.hpp"

#include <emscripten/emscripten.h>

#include <algorithm>
#include <charconv>
#include <map>

namespace artemis {
namespace {
constexpr std::size_t maxBody = 16 * 1024 * 1024;
constexpr std::size_t maxHeaders = 64 * 1024;
constexpr std::string_view disposition = "Content-Disposition: form-data; name=\"";
constexpr std::string_view filename = "\"; filename=\"";

bool invalidLine(std::string_view value) {
    return std::any_of(value.begin(), value.end(),
                       [](unsigned char c) { return c < 32 || c == 127; });
}

// Keep path-only commands on their existing route. For an explicit endpoint,
// compare the effective port before accepting any script-supplied authority.
std::string requestTarget(std::string url) {
    if (url.empty() || invalidLine(url) || url.find("\\") != std::string::npos) return {};
    if (url.front() == '/') {
        if (url.compare(0, 2, "//") == 0) return {};
        return url;
    }

    auto uri = library::parity::parseUri(url);
    if (!uri.hasAuthority || uri.host.empty()) return {};
    // parseUri strips user info and an empty port. Reject either spelling.
    const auto end = url.find_first_of("/?#", uri.scheme.size() + 3);
    if (url.substr(0, end) != uri.scheme + "://" + uri.authority()) return {};
    for (auto* field : {&uri.scheme, &uri.host}) {
        for (auto& c : *field) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    if (uri.scheme != "http" && uri.scheme != "https") return {};
    const std::uint16_t standard = uri.scheme == "https" ? 443 : 80;
    std::uint16_t port = standard;
    if (!uri.port.empty()) {
        const auto* last = uri.port.data() + uri.port.size();
        const auto parsed = std::from_chars(uri.port.data(), last, port);
        if (parsed.ec != std::errc{} || parsed.ptr != last) return {};
        if (port == 0) port = 80;
    }
    const char* page = emscripten_run_script_string("typeof location === \"object\" ? location.origin : \"\"");
    if (!page || !*page) return {};
    const auto origin = library::parity::parseUri(page);
    const auto portText = std::to_string(port);
    if (uri.scheme != origin.scheme || uri.host != origin.host ||
        (origin.port.empty() ? port != standard : portText != origin.port)) return {};

    // Keep the validated authority on the wire, including the socket port.
    // A path beginning with two slashes must never become a new authority.
    auto target = uri.scheme + "://" + uri.host + ":" + portText;
    if (end == std::string::npos || url[end] != '/') target += '/';
    if (end != std::string::npos) target.append(url, end);
    return target;
}

bool validHeader(const std::string& key, const std::string& value) {
    // The legacy host splits each line at every colon and uses only the
    // first two pieces. Reject values the two hosts cannot send identically.
    if (key.empty() || key.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!#$%&'*+-.^_`|~") != std::string::npos ||
        value.find(':') != std::string::npos || invalidLine(value)) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c < 127; });
}

using Headers = std::map<std::string, std::string>;
Reply readHeaders(const Fields& args, Headers& headers) {
    std::size_t budget = maxHeaders;
    for (std::size_t i = 0; ; ++i) {
        const auto suffix = std::to_string(i);
        const auto key = args.find("header_key" + suffix);
        if (key == args.end()) break;
        const auto value = args.find("header_value" + suffix);
        if (value == args.end() || !validHeader(key->second, value->second))
            return Reply::error("invalid HTTP header pair " + suffix);
        if (budget < 3 || key->second.size() > budget - 3 ||
            value->second.size() > budget - 3 - key->second.size())
            return Reply::error("HTTP headers too large");
        budget -= 3 + key->second.size() + value->second.size();
        headers[key->second] = value->second;
    }
    return Reply::ok();
}

// Keep views into the command and the stable per-part storage. Do not
// repeatedly reallocate or recopy the prefix when a later part is binary.
class Body {
    std::vector<std::string_view> chunks_;
    std::size_t size_ = 0;
public:
    bool add(std::string_view chunk) {
        if (chunk.size() > maxBody - size_) return false;
        if (!chunk.empty()) chunks_.push_back(chunk);
        size_ += chunk.size();
        return true;
    }
    void flatten(Bytes& out) const {
        out.clear();
        out.reserve(size_);
        for (const auto chunk : chunks_) out.insert(out.end(), chunk.begin(), chunk.end());
    }
};

struct Part {
    std::string_view name;
    std::string_view value;
    bool attachment;
    Bytes bytes;
};

bool quotedField(std::string_view name) {
    return name.find_first_of("\"\\") == std::string_view::npos && !invalidLine(name);
}

Reply makeBody(const Command& cmd, Resources& files, Headers& headers, Bytes& out) {
    std::vector<Part> parts;
    bool multipart = false;
    for (std::size_t i = 0; ; ++i) {
        const auto suffix = std::to_string(i);
        const auto key = cmd.args.find("key" + suffix);
        if (key == cmd.args.end()) break;
        const auto value = cmd.args.find("value" + suffix);
        const auto file = cmd.args.find("file" + suffix);
        if (value != cmd.args.end()) {
            parts.push_back({key->second, value->second, false, {}});
        } else if (file != cmd.args.end()) {
            parts.push_back({key->second, file->second, true, {}});
            multipart = true;
        } else {
            return Reply::error("key" + suffix + " requires value" + suffix + " or file" + suffix);
        }
    }

    Body body;
    const auto overflow = Reply::error("HTTP request too large");
    std::string boundary;
    if (!multipart) {
        headers["Content-Type"] = "application/x-www-form-urlencoded";
        if (parts.empty()) {
            auto raw = cmd.args.find("param");
            if (raw == cmd.args.end()) raw = cmd.args.find("data");
            if (raw != cmd.args.end() && !body.add(raw->second)) return overflow;
        }
        // The script supplies the encoded bytes. Preserve order, duplicate
        // keys, embedded NULs and empty values; do not percent-encode again.
        bool first = true;
        for (const auto& part : parts) {
            if ((!first && !body.add("&")) ||
                !body.add(part.name) || !body.add("=") || !body.add(part.value))
                return overflow;
            first = false;
        }
    } else {
        // A pack read may suspend. Take the timestamp after all files are
        // available, and only then borrow views into the completed buffers.
        std::size_t available = maxBody;
        for (auto& part : parts) {
            if (!quotedField(part.name)) return Reply::error("invalid HTTP field name");
            if (!part.attachment) continue;
            const auto leaf = part.value.substr(part.value.rfind('/') + 1);
            if (leaf.empty() || !quotedField(leaf)) return Reply::error("invalid HTTP filename");
            std::string error;
            if (!files.readAttachment(std::string(part.value), available, part.bytes, error))
                return Reply::error(std::move(error));
            available -= part.bytes.size();
            part.value = leaf;
        }
        boundary = "--" + std::to_string(static_cast<std::int32_t>(wallClockSecondsWord()));
        headers["Content-Type"] = "multipart/form-data; boundary=" + boundary.substr(2);
        for (const auto& part : parts) {
            if (!body.add(boundary) || !body.add("\r\n") || !body.add(disposition) ||
                !body.add(part.name)) return overflow;
            if (part.attachment) {
                // Unlike a text part, the legacy file disposition ends at
                // the basename, immediately followed by the empty line.
                if (!body.add(filename) || !body.add(part.value) || !body.add("\r\n\r\n"))
                    return overflow;
                if (!part.bytes.empty() &&
                    !body.add({reinterpret_cast<const char*>(part.bytes.data()), part.bytes.size()}))
                    return overflow;
            } else if (!body.add("\"\r\n\r\n") || !body.add(part.value)) return overflow;
            if (!body.add("\r\n")) return overflow;
        }
        if (!body.add(boundary) || !body.add("--\r\n")) return overflow;
    }
    body.flatten(out);
    return Reply::ok();
}
} // namespace

Reply prepareHttpRequest(const Command& cmd, Resources& files, HttpRequest& request) {
    HttpRequest next;
    next.url = requestTarget(cmd.get("url"));
    if (next.url.empty()) return Reply::error("expected a same-origin HTTP path");
    next.post = cmd.name == "httppost";
    Headers headers;
    auto result = readHeaders(cmd.args, headers);
    if (result.status != Status::ok) return result;
    if (next.post) {
        result = makeBody(cmd, files, headers, next.body);
        if (result.status != Status::ok) return result;
    }
    for (const auto& [key, value] : headers)
        next.headers += key + ": " + value + "\n";
    if (next.headers.size() > maxHeaders) return Reply::error("HTTP headers too large");
    request = std::move(next);
    return Reply::ok();
}
} // namespace artemis
