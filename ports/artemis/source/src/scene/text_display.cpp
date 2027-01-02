#include "scene_internal.hpp"

namespace artemis::scene {

void TextPlacement::sample(const GlyphPose& next) {
    if (pose.x != next.x || pose.y != next.y) damage.mark(TextDamage::matrix);
    if (pose.alpha != next.alpha) damage.mark(TextDamage::opacity);
    if (pose.degrees != next.degrees || pose.sx != next.sx || pose.sy != next.sy)
        damage.mark(TextDamage::matrix | TextDamage::basis);
    pose = next;
}

void TextPlacement::compose(const LayerTransform& parent, float opacity, unsigned inherited) {
    const auto changed = damage.pending | inherited;
    if (changed & TextDamage::matrix) {
        world = parent;
        world.append(pose);
    }
    if (changed & TextDamage::opacity) alpha = opacity * pose.alpha;
    damage.use();
}

// A transparent link can have a changing secondary surface even if its
// primary glyph is unchanged. Do not short-circuit on the first dirty child.
unsigned TextCharacter::changes() const {
    return display.damage.pending | ink.pending | alternate.pending;
}

void TextCharacter::acknowledge() const {
    display.damage.acknowledge();
    ink.acknowledge();
    alternate.acknowledge();
}

unsigned TextBlock::changes() const {
    unsigned flags = display.damage.pending;
    for (const auto* row : {&body, &annotation})
        for (const auto& character : *row) flags |= character.changes();
    return flags;
}

void TextBlock::acknowledge() const {
    display.damage.acknowledge();
    for (const auto* row : {&body, &annotation})
        for (const auto& character : *row) character.acknowledge();
}

unsigned TextLayoutLine::changes() const {
    unsigned flags = damage.pending;
    for (const auto& block : entries) flags |= block.changes();
    return flags;
}

void TextLayoutLine::acknowledge() const {
    damage.acknowledge();
    for (const auto& block : entries) block.acknowledge();
}

unsigned TextPage::changes() const {
    unsigned flags = damage.pending;
    for (const auto& line : layout) flags |= line.changes();
    return flags;
}

void TextPage::acknowledge() const {
    damage.acknowledge();
    for (const auto& line : layout) line.acknowledge();
}

} // namespace artemis::scene
