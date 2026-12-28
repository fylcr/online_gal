// The sequence is insertion-only until reset. Balancing also bounds the
// recursion depth when a script provides thousands of increasing times.
#include "scene_internal.hpp"

#include <algorithm>

namespace artemis::scene {

FrameTimeline::Key::~Key() {
    // Release both subtrees before this frame, including across a null key.
    // Shared textures remain live until the final layer or binding lets go.
    child[0].reset();
    child[1].reset();
}

const FrameTimeline::Key* FrameTimeline::Key::next() const {
    if (auto* key = child[1].get()) {
        while (key->child[0]) key = key->child[0].get();
        return key;
    }
    auto* key = this;
    while (key->parent && key == key->parent->child[1].get()) key = key->parent;
    return key->parent;
}

const FrameTimeline::Key* FrameTimeline::find(std::uint32_t time) const {
    auto* key = root_.get();
    while (key && time != key->time) key = key->child[time > key->time].get();
    return key;
}

const FrameTimeline::Key* FrameTimeline::atOrBefore(std::uint32_t time) const {
    const Key* match = nullptr;
    for (auto* key = root_.get(); key; ) {
        if (key->time <= time) {
            match = key;
            key = key->child[1].get();
        } else key = key->child[0].get();
    }
    return match;
}

std::optional<std::uint32_t> FrameTimeline::endAfter(std::uint32_t time) const {
    const auto end = ends_.upper_bound(time);
    if (end == ends_.end()) return std::nullopt;
    return *end;
}

bool Animation::waiting() const {
    if (keys.empty()) return loop >= 0; // sheet or list, not a keyed sequence
    const auto* current = keys.find(displayedAt);
    const auto* next = current ? current->next() : nullptr;
    return next && next->frame;
}

const FrameTimeline::Key* Animation::advance(std::uint32_t now) {
    if (!epoch) epoch = now;
    auto elapsed = now - epoch;
    stoppedAt.reset();
    // Only a new pass can revisit keys inserted behind the cursor. The
    // first pass can therefore have a different duration from later ones.
    while (const auto end = keys.endAfter(displayedAt)) {
        if (elapsed < *end) break;
        if (!loop) {
            stoppedAt = end;
            elapsed = *end - 1;
            break;
        }
        auto passes = displayedAt ? 1u : elapsed / *end;
        if (loop > 0) {
            passes = std::min(passes, static_cast<std::uint32_t>(loop));
            loop -= static_cast<int>(passes);
        }
        epoch += passes * *end;
        elapsed -= passes * *end;
        displayedAt = 0;
    }
    const auto* key = keys.atOrBefore(std::max(displayedAt, elapsed));
    if (key) displayedAt = key->time;
    return key;
}

void FrameTimeline::assign(std::uint32_t time, Frame frame) {
    auto* link = &root_;
    Key* parent = nullptr;
    while (*link) {
        parent = link->get();
        if (time == parent->time) {
            if (!frame) ends_.insert(time);
            else if (!parent->frame) ends_.erase(time);
            parent->frame = std::move(frame);
            return;
        }
        link = &parent->child[time > parent->time];
    }
    auto node = std::make_unique<Key>(time, std::move(frame), parent);
    if (!node->frame) ends_.insert(time);
    *link = std::move(node);
    ++count_;
    rebalance(link->get());
}

void FrameTimeline::rotate(Key* pivot, bool promoteRight) {
    auto* parent = pivot->parent;
    auto& link = parent ? parent->child[parent->child[1].get() == pivot] : root_;
    auto top = std::move(pivot->child[promoteRight]);
    auto& middle = top->child[!promoteRight];
    if (middle) middle->parent = pivot;
    pivot->child[promoteRight] = std::move(middle);
    top->parent = parent;
    pivot->parent = top.get();
    middle = std::move(link);
    link = std::move(top);
}

void FrameTimeline::rebalance(Key* key) {
    while (key->parent && key->parent->red) {
        auto* parent = key->parent;
        auto* grand = parent->parent;
        const bool right = grand->child[1].get() == parent;
        auto* uncle = grand->child[!right].get();
        if (uncle && uncle->red) {
            parent->red = uncle->red = false;
            grand->red = true;
            key = grand;
            continue;
        }
        // Turn a zigzag into a straight pair before promoting the middle key.
        if (parent->child[!right].get() == key) {
            rotate(parent, !right);
            parent = key;
        }
        parent->red = false;
        grand->red = true;
        rotate(grand, right);
        break;
    }
    root_->red = false;
}

} // namespace artemis::scene
