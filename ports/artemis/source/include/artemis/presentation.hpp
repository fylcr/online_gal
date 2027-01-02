#pragma once

#include <artemis/runtime.hpp>
#include <map>

namespace artemis::slot {

// Only the component owning a table can interpret its declarations. These
// blocks must never be sent to the script runner or to the Lua tag filter.
struct Presentation {
    std::map<std::string, std::vector<Command>> layers;
    std::map<std::string, Command> effects;
    bool encode(std::string& bytes) const;
    bool decode(std::string_view bytes);
};

// Preparation may suspend for I/O. A discarded plan releases its staged
// resources. Publication may not suspend or invoke a user callback.
struct Publication {
    virtual ~Publication() = default;
    virtual bool publish() = 0;
};

template<class F>
std::unique_ptr<Publication> onPublish(F action) {
    struct Plan final : Publication {
        F commit;
        explicit Plan(F fn) : commit(std::move(fn)) {}
        bool publish() override { return commit(); }
    };
    return std::make_unique<Plan>(std::move(action));
}
} // namespace artemis::slot
