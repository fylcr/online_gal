#pragma once

#include "artemis/runtime.hpp"

namespace artemis::diagnostics {
#ifdef ARTEMIS_DIAGNOSTICS
inline constexpr bool enabled = true;
inline std::uint64_t frameNumber = 0, sequence = 0, current = 0, parent = 0;
inline void frame(std::uint64_t number) { frameNumber = number; }
inline void posted(Event& event) {
    // Identify the post itself, even if several identical events are emitted
    // by one request, or if a browser callback runs outside a span.
    event.cause = sequence + 1;
}
inline void delivered(const Event& event) {
    trace("events", "deliver", event.name, event.cause);
}

// A callback runs on the receiving frame; retain its scheduling frame as a
// separate edge instead of replacing the receiving request's parent.
struct EventScope {
    std::uint64_t saved = current, savedParent = parent;
    explicit EventScope(const Event& event) {
        parent = current;
        current = sequence + 1;
        trace("events", "handle", event.name, event.cause);
    }
    ~EventScope() { current = saved; parent = savedParent; }
};

class Span {
    const std::uint64_t previous = current, previousParent = parent;
    const std::string_view module;
    const std::string_view operation;
    Status status = Status::error;
public:
    // A delayed completion belongs to the request that scheduled it, not
    // to an unrelated frame or Asyncify suspension active on arrival.
    Span(std::string_view name, std::string_view op, std::uint64_t origin = current)
        : module(name), operation(op) {
        parent = origin;
        current = sequence + 1;
        trace(module, "enter", operation);
    }
    Span(const Span&) = delete;
    Span& operator=(const Span&) = delete;
    void finish(Status result) { status = result; }
    ~Span() {
        trace(module, "leave", operation, static_cast<int>(status));
        current = previous;
        parent = previousParent;
    }
};
#else
inline constexpr bool enabled = false;
inline void frame(std::uint64_t) {}
inline void posted(Event&) {}
inline void delivered(const Event&) {}
struct EventScope { explicit EventScope(const Event&) {} };
struct Span {
    Span(std::string_view, std::string_view) {}
    void finish(Status) {}
};
#endif
} // namespace artemis::diagnostics
