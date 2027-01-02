// Scene interaction state machine (L6): slider, uidel, rclick, avoid.
// Owned by the Scene component; command() is called before the ordinary tag
// switch, update() may be called once per frame after input dispatch.
#pragma once

#include "scene_internal.hpp"

namespace artemis::scene {

class Interaction {
public:
    // Returns Status::unhandled when the command does not belong to this layer.
    Reply command(SceneState& state, const Command& cmd);

    void renameLayers(SceneState& state, const std::string& from, const std::string& to);

    // Optional per-frame hook: drops bindings whose layers were removed.
    void update(SceneState& state);
};

} // namespace artemis::scene
