#pragma once

#include "artemis/runtime.hpp"

namespace artemis {
struct HttpRequest {
    std::string url;
    std::string headers;
    Bytes body;
    bool post = false;
};

// On success all data is owned until the host has copied it into the XHR.
Reply prepareHttpRequest(const Command& command, Resources& files, HttpRequest& request);
} // namespace artemis
