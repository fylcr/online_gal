// Scene utilities, GLES2 resource setup, texture cache and event routing.
#include "scene_internal.hpp"

#include "../emote/emote.hpp"
#include "../host/png_metadata.hpp"
#include "../host/diagnostics.hpp"
#include "../host/jpeg.hpp"

#define GL_GLEXT_PROTOTYPES 1
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <emscripten/emscripten.h>
#include <stb_image.h>

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

namespace artemis::scene {

std::string lowerAscii(const std::string& value) {
    std::string out = value;
    for (char& c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
    }
    return out;
}

std::string trimAscii(const std::string& value) {
    std::size_t a = 0, b = value.size();
    while (a < b && (value[a] == ' ' || value[a] == '\t' || value[a] == '\r' || value[a] == '\n')) ++a;
    while (b > a && (value[b - 1] == ' ' || value[b - 1] == '\t' || value[b - 1] == '\r' || value[b - 1] == '\n')) --b;
    return value.substr(a, b - a);
}

bool parseDouble(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool parseFloat(const std::string& text, float& out) {
    double d = 0;
    if (!parseDouble(text, d)) return false;
    out = static_cast<float>(d);
    return true;
}

bool parseIntStrict(const std::string& text, int& out) {
    double d = 0;
    if (!parseDouble(text, d) || std::floor(d) != d || d < -2147483648.0 || d > 2147483647.0) return false;
    out = static_cast<int>(d);
    return true;
}

bool parseBool(const std::string& text, bool fallback) {
    if (text.empty()) return fallback;
    const std::string s = lowerAscii(trimAscii(text));
    if (s == "0" || s == "false" || s == "off" || s == "no" || s == "nil") return false;
    if (s == "1" || s == "true" || s == "on" || s == "yes") return true;
    int i = 0;
    if (parseIntStrict(s, i)) return i != 0;
    return fallback;
}

std::uint8_t parseAlphaByte(const std::string& text, std::uint8_t fallback) {
    if (text.empty()) return fallback;
    double d = 0;
    if (!parseDouble(text, d)) return fallback;
    if (d <= 1.0) d *= 255.0;
    if (d < 0) d = 0;
    if (d > 255) d = 255;
    return static_cast<std::uint8_t>(std::lround(d));
}

std::uint8_t parseColorComponent(const std::string& text, std::uint8_t fallback) {
    if (text.empty()) return fallback;
    double d = 0;
    if (!parseDouble(text, d)) return fallback;
    if (d < 0) d = 0;
    if (d > 255) d = 255;
    return static_cast<std::uint8_t>(std::lround(d));
}

std::string normalizeResourcePath(const std::string& path) {
    std::string p = path;
    for (char& c : p) if (c == '\\') c = '/';
    if (p.rfind("./", 0) == 0) p.erase(0, 2);
    return p;
}

std::string pathWithDirectory(const std::string& base, const std::string& leaf) {
    if (leaf.empty()) return base;
    if (leaf[0] == '/' || leaf.find(':') != std::string::npos) return leaf;
    std::string dir;
    const std::size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) dir = base.substr(0, slash + 1);
    return normalizeResourcePath(dir + leaf);
}

// A component is numeric only if nonempty, with ASCII digits after an
// optional minus. A lone minus reaches the decimal conversion as zero.
// Unsigned arithmetic reproduces i32 wrap, including the signed minimum.
static bool layerNumber(std::string_view part, std::uint32_t& rank) {
    if (part.empty()) return false;
    const bool negative = part.front() == '-';
    if (negative) part.remove_prefix(1);
    std::uint32_t value = 0;
    for (unsigned char c : part) {
        if (c < '0' || c > '9') return false;
        value = value * 10u + (c - '0');
    }
    rank = (negative ? 0u - value : value) ^ 0x80000000u;
    return true;
}

static int compareLayerPath(std::string_view a, std::string_view b) {
    for (;;) {
        const auto da = a.find('.'), db = b.find('.');
        const auto left = a.substr(0, da), right = b.substr(0, db);
        if (left != right) {
            std::uint32_t x, y;
            if (!layerNumber(left, x) || !layerNumber(right, y)) return left.compare(right);
            if (x != y) return x < y ? -1 : 1;
        }
        if (da == a.npos || db == b.npos) return int(da != a.npos) - int(db != b.npos);
        a.remove_prefix(da + 1);
        b.remove_prefix(db + 1);
    }
}

std::size_t LayerPathHash::operator()(std::string_view path) const noexcept {
    std::size_t hash = 0;
    for (;;) {
        const auto dot = path.find('.');
        const auto part = path.substr(0, dot);
        std::uint32_t rank;
        const auto value = layerNumber(part, rank) ? std::hash<std::uint32_t>{}(rank)
                                                  : std::hash<std::string_view>{}(part);
        hash ^= value + 0x9e3779b9u + (hash << 6) + (hash >> 2);
        if (dot == path.npos) return hash;
        path.remove_prefix(dot + 1);
    }
}

bool LayerPathEqual::operator()(std::string_view a, std::string_view b) const noexcept {
    return a == b || compareLayerPath(a, b) == 0;
}

const Layer* LayerPage::find(const std::string& id) const {
    const auto it = paths->find(id);
    return it == paths->end() ? nullptr : slots[it->second].get();
}

bool LayerSet::flip() {
    // Commit the page, not the window. Subsequent edits fork a working
    // page, leaving this one available to a transition in the same tick.
    flipped = true;
    if (!pending) return false;
    displayed = std::move(pending);
    ++revision;
    return true;
}

std::shared_ptr<LayerPage> LayerSet::retainMovingSource(std::vector<Tween>& tweens) const {
    std::shared_ptr<LayerPage> source;
    for (auto& tween : tweens) {
        auto& clock = tween.scriptClock;
        const auto track = tween.binding.track;
        if (!tween.active || !clock || !clock->firstUpdateMs ||
            (track != TweenBinding::Track::x && track != TweenBinding::Track::y)) continue;
        // A newly created layer with the same path is not a shared backdrop.
        const auto it = displayed->paths->find(tween.layer);
        if (it == displayed->paths->end()) continue;
        const auto index = it->second;
        const auto& layer = *displayed->slots[index];
        if (&layer != current().find(tween.layer) || layer.kind == LayerKind::text) continue;
        if (!source) source = std::make_shared<LayerPage>(*displayed);
        // Detach only the moving transform. Both axes write the same copy.
        source->edit(index);
        clock->departingTarget = source->slots[index];
    }
    return source;
}

LayerSet::Visit::Visit(LayerSet& layers, RenderPurpose purpose)
    : Visit(layers, layers.pending && (purpose == RenderPurpose::present || purpose == RenderPurpose::capture)
                        ? layers.pending : layers.displayed) {}

LayerSet::Visit::Visit(LayerSet& layers, std::shared_ptr<LayerPage> source)
    : owner(layers), previous(layers.selected), page(std::move(source)) {
    owner.selected = page.get();
}

LayerSet::Visit::~Visit() {
    owner.selected = previous;
}

void LayerSet::Visit::publish() {
    // The old page releases only the children that the new one did not
    // retain. Edits made during the visit belong to a later submission.
    owner.displayed = page;
    owner.flipped = false;
    if (owner.pending == page) {
        owner.pending.reset();
        ++owner.revision;
    }
}

LayerPage& LayerSet::writePage() {
    if (!pending || !pending.unique()) pending = std::make_shared<LayerPage>(current());
    return *pending;
}

Layer& LayerSet::edit(std::size_t i) {
    return writePage().edit(i);
}

Layer& LayerPage::edit(std::size_t i) {
    auto& slot = slots[i];
    // Unlike an initial layer, a working copy owns separate storage. Keep
    // it guarded until the new control block is ready to replace the slot.
    // Copy value state but retain the immutable frame, image and font leases.
    if (!slot.unique()) {
        std::shared_ptr<Layer> working = std::make_unique<Layer>(*slot);
        if (slot->kind == LayerKind::text) {
            // Both sets of lines cache per-frame poses and glyph damage.
            // Clone the outgoing lines too, before retiring either source.
            if (slot->departingPage)
                working->departingPage = std::make_shared<DepartingText>(*slot->departingPage);
            slot->releaseLinks();
            slot->openLink.clear();
            if (slot->departingPage) slot->departingPage->releaseLinks();
        }
        slot = std::move(working);
    }
    return *slot;
}

Layer* LayerSet::findForEdit(const std::string& id) {
    const auto& paths = *current().paths;
    const auto it = paths.find(id);
    return it == paths.end() ? nullptr : &edit(it->second);
}

Layer& LayerSet::replaceEditedSurface(const std::string& id, ImageLease next) {
    // The caller has resolved a file declaration on the current page.
    // Never change the page held by a running draw or capture.
    if (!pending && displayed.unique()) {
        auto& layer = displayed->edit(displayed->paths->at(id));
        layer.adoptPixelEdit(std::move(next));
        return layer;
    }
    auto& work = writePage();
    const auto index = work.paths->at(id);
    const auto& target = work.slots[index];
    // Names, order and even the cache entry can be shared by unrelated
    // creations. Match only the two views of this particular declaration.
    for (std::size_t i = 0; i < displayed->size(); ++i) {
        const auto& old = displayed->slots[i];
        if (!old->declarations || old->declarations->origin != target->declarations->origin) continue;
        const bool sameView = old == target;
        if (!displayed.unique()) displayed = std::make_shared<LayerPage>(*displayed);
        displayed->edit(i).adoptPixelEdit(next);
        if (sameView) {
            work.slots[index] = displayed->slots[i];
            return *work.slots[index];
        }
        break;
    }
    auto& layer = work.edit(index);
    layer.adoptPixelEdit(std::move(next));
    return layer;
}

std::size_t LayerPage::ensureIndex(const std::string& id, int& serial) {
    const auto it = paths->find(id);
    if (it != paths->end()) return it->second;
    const auto dot = id.rfind('.');
    auto parent = dot == std::string::npos ? std::string{} : id.substr(0, dot);
    // Looking up an existing group is not a write to its transform or text.
    if (!parent.empty() && id.size() <= 512) ensureIndex(parent, serial);
    auto slot = std::make_shared<Layer>();
    slot->id = id;
    slot->parent = std::move(parent);
    slot->insertOrder = ++serial;
    slot->z = 10000; // Numeric and named siblings use the same default priority.
    if (!paths.unique()) paths = std::make_shared<Index>(*paths);
    paths->emplace(id, size());
    slots.push_back(std::move(slot));
    return size() - 1;
}

void LayerPage::restoreImage(Layer&& image, int& serial) {
    auto& slot = slots[ensureIndex(image.id, serial)];
    // Full replacement needs only the old order. Do not copy a shared
    // text page, its handlers or its frame leases just to discard them.
    image.insertOrder = slot->insertOrder;
    if (slot.unique()) *slot = std::move(image);
    else slot = std::make_shared<Layer>(std::move(image));
}

void LayerSet::rebuildPaths() {
    auto& page = writePage();
    auto paths = std::make_shared<LayerPage::Index>();
    paths->reserve(page.size());
    for (std::size_t i = 0; i < page.size(); ++i) paths->emplace(page[i].id, i);
    page.paths = std::move(paths);
}

void LayerSet::removeTree(const std::string& id, ImageCache& images) {
    auto& slots = writePage().slots;
    const auto end = std::remove_if(slots.begin(), slots.end(), [&](const auto& slot) {
        const auto& name = slot->id;
        const bool removed = id.empty() || name == id || (name.size() > id.size() &&
            name[id.size()] == '.' && name.compare(0, id.size(), id) == 0);
        // The work attribute shares the front attribute's lease. Only its
        // name is released here; draws may still hold the front image.
        if (removed && slot->splitImageRevision == revision && slot->declarations)
            images.releaseAttribute(slot->file, slot->image);
        return removed;
    });
    if (end == slots.end()) return;
    slots.erase(end, slots.end());
    rebuildPaths();
}

std::shared_ptr<LayerPage> LayerSet::stageWithoutImages() const {
    // Image declarations do not own nested widgets or text. Share those
    // slots until edited, but never borrow the current page's path index.
    const auto& source = current();
    auto next = std::make_shared<LayerPage>();
    for (const auto& slot : source.slots) {
        if (slot->declarations) continue;
        next->paths->emplace(slot->id, next->size());
        next->slots.push_back(slot);
    }
    return next;
}

void LayerSet::releaseForShutdown() noexcept {
    pending.reset();
    displayed.reset();
}

Layer* findLayer(SceneState& state, const std::string& id) {
    return state.layers.findForEdit(id);
}

const Layer* findLayerConst(const SceneState& state, const std::string& id) {
    return state.layers.view().find(id);
}

// Keep the spelling stored in the layer tree for maps and callbacks that
// use plain strings. A new child can also be addressed via a parent's alias.
std::string LayerPage::resolvePath(std::string id) const {
    if (id.empty() || id.size() > 512 || id.find_first_of("-0123456789") == id.npos) return id;
    // Search from the full path up to the deepest existing ancestor. Do
    // not count bytes in the stored name: equivalent keys may differ in length.
    if (const auto* exact = find(id)) return exact->id;
    auto prefix = id;
    for (;;) {
        const auto end = prefix.rfind('.');
        if (end == 0 || end == prefix.npos) break;
        prefix.resize(end);
        if (const auto* ancestor = find(prefix)) {
            id.replace(0, end, ancestor->id);
            break;
        }
    }
    return id;
}

std::string resolveLayerPath(const SceneState& state, std::string id) {
    return state.layers.view().resolvePath(std::move(id));
}

void sortLayers(SceneState& state) {
    state.layers.sort();
}

std::size_t LayerPage::parentIndex(std::size_t i) const {
    const auto& id = slots[i]->parent;
    if (id.empty()) return size();
    const auto it = paths->find(id);
    return it == paths->end() ? size() : it->second;
}

std::vector<LayerPage::Entry> LayerPage::order(const Layer* root) const {
    // Only siblings compete for priority. A negative child order cannot
    // move its plane behind its own parent or into a different group.
    const auto behind = [&](std::size_t left, std::size_t right) {
        const auto& a = *slots[left];
        const auto& b = *slots[right];
        if (a.z != b.z) return a.z < b.z;
        return compareLayerPath(a.id, b.id) < 0;
    };
    // Numeric-or-byte comparison can cycle ("2", "10", "1a"). Insert
    // from the tail rather than handing it to a strict-order algorithm.
    const auto end = size();
    std::vector<std::size_t> last(end + 1, end), previous(end, end);
    for (std::size_t i = 0; i < end; ++i) {
        auto* link = &last[parentIndex(i)];
        while (*link != end && behind(i, *link)) link = &previous[*link];
        previous[i] = *link;
        *link = i;
    }

    // Explicit transform-parent chains can be much deeper than dotted
    // paths. Keep non-owning slot indices on a work stack.
    std::vector<Entry> stack, result;
    auto descend = [&](std::size_t owner, std::size_t depth) {
        for (auto child = last[owner]; child != end; child = previous[child])
            stack.push_back({child, depth});
    };
    if (root) {
        const auto it = paths->find(root->id);
        if (it == paths->end() || slots[it->second].get() != root) return {};
        // A cycle above the capture root also invalidates its world
        // matrix, even though that ancestor is not drawn in this walk.
        auto ancestor = it->second;
        for (std::size_t depth = 0; ancestor != end; ++depth) {
            if (depth == end) return {};
            ancestor = parentIndex(ancestor);
        }
        stack.push_back({it->second, 0});
    } else {
        result.reserve(end);
        descend(end, 0);
    }
    while (!stack.empty()) {
        const auto entry = stack.back();
        stack.pop_back();
        result.push_back(entry);
        descend(entry.slot, entry.depth + 1);
    }
    return result;
}

void LayerSet::sort() {
    if (!pending || size() < 2) return;
    const auto order = current().order();
    // Never replace a page by just the reachable subset. Rendering will
    // report a parent cycle before submitting any of its drawables.
    if (order.size() != size()) return;
    std::size_t first = 0;
    while (first < size() && order[first].slot == first) ++first;
    if (first == size()) return;
    auto& slots = writePage().slots;
    std::vector<std::shared_ptr<Layer>> sorted;
    sorted.reserve(slots.size());
    for (const auto& entry : order) sorted.push_back(std::move(slots[entry.slot]));
    slots.swap(sorted);
    rebuildPaths();
}

std::uint64_t ImageCache::imageBytes(const TextureRef& ref) {
    return std::uint64_t(ref.storageWidth()) * ref.height * (ref.monochrome ? 1u : 4u);
}

ImageCache::~ImageCache() {
    for (const auto& image : idle_)
        if (image.ref.id) glDeleteTextures(1, &image.ref.id);
}

ImageLease ImageCache::lease(Position entry) {
    // Distinct lookups count independently, but snapshots and rendering
    // copies of one lookup share its control block and its texture.
    ++entry->leases;
    if (!entry->invalidated) ++entry->nameRefs;
    return ImageLease(&entry->ref, [this, entry](const TextureRef*) { release(entry); });
}

ImageLease ImageCache::find(const std::string& key) {
    auto it = index_.find(key);
    if (it == index_.end()) return {};
    auto entry = it->second;
    if (!entry->nameRefs) {
        active_.splice(active_.end(), idle_, entry);
        trace("image", "reuse", key, used_);
    }
    return lease(entry);
}

ImageLease ImageCache::insert(const std::string& key, TextureRef ref) {
    active_.push_front({key, std::move(ref)});
    index_.emplace(key, active_.begin());
    used_ += imageBytes(active_.front().ref);
    return lease(active_.begin());
}

void ImageCache::destroy(Position entry) {
    used_ -= imageBytes(entry->ref);
    if (entry->ref.id) glDeleteTextures(1, &entry->ref.id);
    active_.erase(entry);
}

void ImageCache::retire(Position entry) {
    // Unlink only this generation. A detached draw still accounts for its
    // storage, and its eventual destruction must not touch a newer name.
    index_.erase(entry->key);
    entry->invalidated = true;
    if (!entry->leases) destroy(entry);
}

void ImageCache::releaseName(Position entry) {
    if (!entry->nameRefs || --entry->nameRefs) return;
    if (used_ > budget_) {
        trace("image", "release", entry->key, used_ - (entry->leases ? 0 : imageBytes(entry->ref)));
        retire(entry);
        return;
    }
    trace("image", "idle", entry->key, used_);
    idle_.splice(idle_.end(), active_, entry);
}

void ImageCache::release(Position entry) {
    --entry->leases;
    if (!entry->invalidated) releaseName(entry);
    else if (!entry->leases) {
        trace("image", "release", entry->key, used_ - imageBytes(entry->ref));
        destroy(entry);
    }
}

void ImageCache::releaseAttribute(const std::string& key, const ImageLease& image) {
    const auto it = index_.find(key);
    if (it != index_.end() && &it->second->ref == image.get()) releaseName(it->second);
}

void ImageCache::evictIdle(const std::string& key) {
    const auto it = index_.find(key);
    if (it == index_.end()) return;
    const auto entry = it->second;
    if (entry->nameRefs) return;
    trace("image", "evict", key, used_ - (entry->leases ? 0 : imageBytes(entry->ref)));
    active_.splice(active_.end(), idle_, entry);
    retire(entry);
}

void ImageCache::invalidate(const std::string& key) {
    const auto it = index_.find(key);
    if (it == index_.end()) return;
    auto entry = it->second;
    trace("image", "invalidate", key, used_);
    if (!entry->nameRefs) active_.splice(active_.end(), idle_, entry);
    retire(entry);
}

void ImageCache::trim() {
    while (used_ > budget_ && !idle_.empty()) {
        evictIdle(idle_.front().key);
    }
    trace("image", "cache-bytes", {}, used_);
}

void invalidateImage(SceneState& state, const std::string& key) {
    state.images.invalidate(key);
    state.bindings.erase(key);
}

static void retainHitAlpha(TextureRef& texture, const std::uint8_t* rgba) {
    const auto count = std::size_t(texture.width) * texture.height;
    std::size_t i = 0;
    while (i < count && rgba[4 * i + 3] == 255) ++i;
    if (i == count) return;
    auto mask = std::make_shared<Bytes>(count, 255);
    for (; i < count; ++i) (*mask)[i] = rgba[4 * i + 3];
    texture.hitAlpha = std::move(mask);
}

bool textureTransferSucceeded() {
#ifdef ARTEMIS_ORIGINAL_LOADER
    // The original loader has no glGetError import.
    const char* code = emscripten_run_script_string("String(GLctx.getError())");
    return code && std::string_view(code) == "0";
#else
    return glGetError() == GL_NO_ERROR;
#endif
}

static bool uploadPlane(const std::uint8_t* pixels, int width, int height, TextureRef& out, bool repeat, GLenum format) {
    if (!pixels || width <= 0 || height <= 0) return false;
    if (!out.id) glGenTextures(1, &out.id);
    if (!out.id) return false;
    glBindTexture(GL_TEXTURE_2D, out.id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, format, GL_UNSIGNED_BYTE, pixels);
    out.width = width;
    out.height = height;
    out.padding = 0;
    return true;
}

bool uploadTexture(const std::uint8_t* rgba, int width, int height, TextureRef& out, bool repeat) {
    return uploadPlane(rgba, width, height, out, repeat, GL_RGBA);
}

// Bounds, hit testing and UV generation can all precede the first draw.
// Use the same stored width for cache accounting and the eventual transfer.
static int imagePadding(int width) {
    constexpr int alignment = 4; // pixels, including for single-channel sources
    return (alignment - width % alignment) % alignment;
}

enum class ImageTransfer { rgba, grayToAlpha, grayToColor };

static bool uploadImagePlane(const std::uint8_t* source, int width, int height, TextureRef& out,
                             ImagePadding edge, ImageTransfer transfer) {
    if (!source || width <= 0 || height <= 0) return false;
    const bool expand = transfer == ImageTransfer::grayToColor;
    const GLenum format = transfer == ImageTransfer::grayToAlpha ? GL_ALPHA : GL_RGBA;
    const std::size_t channels = format == GL_ALPHA ? 1 : 4;
    const int padding = imagePadding(width);
    if (width > std::numeric_limits<int>::max() - padding) return false;
    if (!padding && !expand) return uploadPlane(source, width, height, out, false, format);

    // Decoded images extend one texel for linear filtering. A solid fill
    // writes only its logical rectangle, leaving all alignment columns clear.
    const int stored = width + padding;
    if (std::size_t(stored) > std::numeric_limits<std::size_t>::max() / channels / height) return false;
    const auto pitch = stored * channels;
    const auto row = width * channels;
    std::unique_ptr<std::uint8_t, decltype(&std::free)> pixels(
        static_cast<std::uint8_t*>(std::calloc(height, pitch)), &std::free);
    if (!pixels) return false;
    for (int y = 0; y < height; ++y) {
        auto* dst = pixels.get() + y * pitch;
        if (expand) {
            // Ordinary layers, custom shaders and layer masks still expect
            // (gray,gray,gray,1), not WebGL's (0,0,0,gray) ALPHA sample.
            const auto* gray = source + std::size_t(y) * width;
            for (int x = 0; x < width; ++x) {
                auto* pixel = dst + x * channels;
                pixel[0] = pixel[1] = pixel[2] = gray[x];
                pixel[3] = 255;
            }
        } else {
            std::memcpy(dst, source + y * row, row);
        }
        if (padding && edge == ImagePadding::extendEdge)
            std::memcpy(dst + row, dst + row - channels, channels);
    }
    if (!uploadPlane(pixels.get(), stored, height, out, false, format)) return false;
    out.width = width;
    out.padding = padding;
    return true;
}

bool uploadImageTexture(const std::uint8_t* rgba, int width, int height, TextureRef& out,
                        ImagePadding edge) {
    return uploadImagePlane(rgba, width, height, out, edge, ImageTransfer::rgba);
}

struct FileImage {
    FileImage(const std::string& key, image::Pixels pixels, bool gray)
        : key(key), pixels(std::move(pixels)), gray(gray) {}
    ~FileImage() {
        if (texture) glDeleteTextures(1, &texture);
        if (alpha) glDeleteTextures(1, &alpha);
    }

    unsigned resolve(int width, int height, ImageTransfer transfer, std::string& error) {
        auto& view = transfer == ImageTransfer::grayToAlpha ? alpha : texture;
        if (view) return view;
        // Publish only after transfer. A failed attempt must neither poison
        // all the other leases nor silently substitute the white texture.
        TextureRef uploaded;
        if (!uploadImagePlane(pixels.get(), width, height, uploaded, ImagePadding::extendEdge, transfer) ||
            !textureTransferSucceeded()) {
            if (uploaded.id) glDeleteTextures(1, &uploaded.id);
            error = "cannot upload image " + key;
            return 0;
        }
        view = uploaded.id;
        // A gray file may be sampled in either order without a second read.
        if (!gray || (texture && alpha)) pixels.reset();
        return view;
    }

    std::string key;
    image::Pixels pixels;
    bool gray;
    unsigned texture = 0, alpha = 0;
};

unsigned TextureRef::textureId(std::string& error) const {
    if (!fileImage) return id;
    return fileImage->resolve(width, height, fileImage->gray ? ImageTransfer::grayToColor : ImageTransfer::rgba, error);
}

unsigned TextureRef::ruleTextureId(std::string& error, bool& sampleAlpha) const {
    sampleAlpha = fileImage && fileImage->gray;
    return sampleAlpha ? fileImage->resolve(width, height, ImageTransfer::grayToAlpha, error) : textureId(error);
}

// Scripts may omit the image extension. Resolve only the read path so that
// bindSurface, rendering and unbindSurface still share the script's cache key.
static std::string imageReadPath(Resources& files, const std::string& key) {
    const auto leaf = key.find_last_of('/') + 1;
    if (key.rfind("save/", 0) == 0 || leaf == key.size() ||
        key.find('.', leaf) != std::string::npos || files.exists(key)) return key;

    // Probe the mounted namespace, never arbitrary URLs. A present but broken
    // image must surface its read/decode error instead of falling through.
    for (const char* suffix : {".png", ".PNG", ".jpg", ".jpeg", ".JPG", ".JPEG"}) {
        auto candidate = key + suffix;
        if (files.exists(candidate)) return candidate;
    }
    for (auto extension : emote::PsdDocument::extensions) {
        auto candidate = key + '.';
        candidate.append(extension);
        if (files.exists(candidate)) return candidate;
    }
    return key;
}

// The file-backed JPEG loader owns the storage across every suspended
// read. Keep the zero tail outside the declared input: it must not repair
// truncated JPEGs. Packs, saves and transformed files use normal VFS reads.
static bool readImageSource(Resources& files, const std::string& path, Bytes& data, std::string& error) {
    const auto dot = path.rfind('.');
    const auto extension = dot == std::string::npos ? std::string{} : lowerAscii(path.substr(dot));
    if (extension == ".jpg" || extension == ".jpeg") {
        if (auto stream = files.openLooseStream(path, error)) {
            const auto length = stream->remaining();
            constexpr std::size_t padding = 4096;
            if (length > 0x7fffffff || length + padding > data.max_size()) {
                error = "image too large";
                return false;
            }
            data.resize(static_cast<std::size_t>(length) + padding);
            if (!stream->readBytes(data.data(), length)) {
                data.clear();
                error = "short image read";
                return false;
            }
            data.resize(length);
            return true;
        }
        if (!error.empty()) return false;
    }
    return files.read(path, data, error);
}

bool loadImageTexture(SceneState& state, const std::string& file, ImageLease& out, std::string& error) {
    const std::string key = normalizeResourcePath(file);
    if (key.empty()) { error = "empty image path"; return false; }
    if (auto found = state.images.find(key)) {
        out = std::move(found);
        return true;
    }
    Bytes data;
    std::string readError;
    auto& files = state.host->files();
    const auto path = imageReadPath(files, key);
    if (path != key) trace("image", "resolve", path, 0);
    if (!readImageSource(files, path, data, readError) || data.empty()) {
        error = "cannot read image " + path + (readError.empty() ? "" : ": " + readError);
        trace("scene", "image_read_failed", path, static_cast<std::int64_t>(data.size()));
        return false;
    }
    if (data.size() > 0x7fffffff) { error = "image too large: " + key; return false; }
    if (data.size() >= 4 && std::memcmp(data.data(), "8BPS", 4) == 0) {
        emote::PsdDocument psd;
        std::string psdError;
        const auto status = emote::cpPsdLoaderLoad(data, psd, &psdError);
        if (status != 0) {
            error = "cannot decode PSD " + path + ": " + (psdError.empty() ? "unsupported or malformed PSD" : psdError);
            trace("scene", "image_decode_failed", path, static_cast<std::int64_t>(status));
            return false;
        }
        if (psd.width <= 0 || psd.height <= 0 ||
            psd.rgba.size() != static_cast<std::size_t>(psd.width) * static_cast<std::size_t>(psd.height) * 4u) {
            error = "cannot decode PSD " + path + ": invalid decoded image size";
            trace("scene", "image_decode_failed", path, 0);
            return false;
        }
        // The normal texture path uses only the composite. Inspection is
        // independent: a bad layer must not reject a valid flattened image.
        if constexpr (diagnostics::enabled) {
            emote::PsdDocument layered;
            if (emote::loadPsdLayers(data, layered, &psdError)) {
                trace("image", "psd-layer-error", path + ":" + psdError, 0);
            } else {
                for (const auto& layer : layered.layers) {
                    trace("image", "psd-layer", path + ":" + layer.name + ":" + layer.blendMode + ":" +
                          std::to_string(layer.opacity) + ":" + std::to_string(layer.visible), layer.id);
                    for (const auto& channel : layer.channels) {
                        const auto& bytes = channel.samples;
                        const auto label = path + ":" + std::to_string(channel.id) + ":" +
                            std::to_string(channel.x) + "," + std::to_string(channel.y) + ":" +
                            std::to_string(channel.width) + "x" + std::to_string(channel.height);
                        trace("image", "psd-channel", label, bytes.empty() ? -1 :
                              int(bytes.front()) * 256 + bytes.back());
                    }
                }
            }
        }
        TextureRef ref;
        const bool ok = uploadImageTexture(psd.rgba.data(), psd.width, psd.height, ref);
        if (!ok) { error = "cannot upload image " + key; return false; }
        retainHitAlpha(ref, psd.rgba.data());
        out = state.images.insert(key, ref);
        trace("image", "width", key, psd.width);
        trace("image", "height", key, psd.height);
        return true;
    }
    // stb decodes the pixels but does not check PNG CRCs. Use the same
    // container checks as the Lua comment reader before populating the cache.
    if (data.size() >= 4 && std::memcmp(data.data(), "\x89PNG", 4) == 0) {
        image::PngComments comments;
        std::string why;
        if (!image::readPngMetadata(data.data(), data.size(), comments, why)) {
            error = "cannot decode PNG " + path + ": " + why;
            trace("scene", "image_decode_failed", path, 0);
            return false;
        }
    }
    int w = 0, h = 0;
    const bool jpeg = data.size() >= 2 && data[0] == 0xff && data[1] == 0xd8;
    // The validated IHDR color type distinguishes gray from gray+alpha,
    // indexed color and RGB whose samples just happen to have equal values.
    TextureRef ref;
    if (!jpeg && data.size() >= 26 && std::memcmp(data.data(), "\x89PNG", 4) == 0)
        ref.monochrome = data[25] == 0;
    // A gray PNG with a tRNS key has two decoded components. Keep it on
    // the RGBA path so neither hit testing nor layer masks lose transparency.
    int components = 0;
    const bool gray = ref.monochrome && stbi_info_from_memory(data.data(), static_cast<int>(data.size()),
                                                              &w, &h, &components) && components == STBI_grey;
    image::JpegOptions options;
    options.monochrome = &ref.monochrome;
    auto pixels = jpeg ? image::decodeJpeg(data.data(), data.size(), w, h, nullptr, 0, options)
                       : image::Pixels(stbi_load_from_memory(data.data(), static_cast<int>(data.size()), &w, &h, nullptr,
                                                            gray ? STBI_grey : STBI_rgb_alpha));
    if (!pixels) {
        error = "cannot decode image " + path + ": " + (jpeg ? "invalid JPEG" : (stbi_failure_reason() ? stbi_failure_reason() : "unknown"));
        trace("scene", "image_decode_failed", path, 0);
        return false;
    }
    if (w <= 0 || h <= 0 || w > std::numeric_limits<int>::max() - imagePadding(w)) {
        error = "invalid image size: " + key;
        return false;
    }
    ref.width = w;
    ref.height = h;
    ref.padding = imagePadding(w);
    if (!jpeg && !gray) retainHitAlpha(ref, pixels.get());
    ref.fileImage = std::make_shared<FileImage>(key, std::move(pixels), gray);
    out = state.images.insert(key, ref);
    trace("image", "width", key, w);
    trace("image", "height", key, h);
    return true;
}

void drawBoundQuad() {
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_BYTE, nullptr);
}

enum class VertexSpace { stage, target };

static void projectQuad(const Vertex* quad, Vertex (&projected)[4], const Frame& frame,
                        bool window, VertexSpace space, float sw, float sh) {
    // Round each division before subtracting one. A GPU reciprocal
    // and fused multiply-add can land on the other side of a subpixel.
    const auto view = window && space == VertexSpace::stage ? frame.projection() : StageProjection{1, 0, 0};
    const float halfWidth = (window ? float(frame.outputWidth) : sw) * .5f;
    const float halfHeight = (window ? float(frame.outputHeight) : sh) * .5f;
    for (int i = 0; i < 4; ++i) {
        projected[i] = quad[i];
        const float x = view.left + quad[i].x * view.scale;
        const float y = view.top + quad[i].y * view.scale;
        projected[i].x = x / halfWidth - 1.f;
        projected[i].y = window ? 1.f - y / halfHeight : y / halfHeight - 1.f;
    }
}

// A plain textured quad has no color stream, mask or effect coordinates.
// Keep the default vertex array for the interleaved effect/transition path.
static void submitPlainQuad(SceneState& state, const Vertex* quad, unsigned texture, float alpha) {
    const auto& draw = state.plain;
    glUseProgram(draw.program);
    if (state.plainVao) glBindVertexArrayOES(state.plainVao);
    GLfloat position[8], uv[8];
    for (int i = 0; i < 4; ++i) {
        position[2*i] = quad[i].x;
        position[2*i+1] = quad[i].y;
        uv[2*i] = quad[i].u;
        uv[2*i+1] = quad[i].v;
    }
    const auto stream = [](GLuint buffer, GLint attribute, const GLfloat (&data)[8]) {
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(data), data);
        glEnableVertexAttribArray(attribute);
        glVertexAttribPointer(attribute, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    };
    stream(state.positionBuffer, draw.aPos, position);
    stream(state.uvBuffer, draw.aUv, uv);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, texture ? texture : state.whiteTexture);
    state.whiteMaskBound = false;
    glUniform1i(draw.uTex, 1);
    glUniform1f(draw.uAlpha, alpha);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA, GL_ONE);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, state.ibo);
    drawBoundQuad();
    if (state.plainVao) glBindVertexArrayOES(0);
}

static void submitTriangles(SceneState& state, const std::vector<Vertex>& verts, unsigned texture,
                            BlendMode blend, float alphaMul, VertexSpace space) {
    if (verts.empty() || !state.glReady) return;
    const Frame& frame = state.host->frame();
    const float sw = frame.width > 0 ? static_cast<float>(frame.width) : 1280.0f;
    const float sh = frame.height > 0 ? static_cast<float>(frame.height) : 720.0f;
    DrawProgram* selected = &state.standard;
    if (state.activeLayer && !state.activeLayer->shader.empty()) {
        const auto it = state.shaders.find(state.activeLayer->shader);
        if (it == state.shaders.end()) {
            // 3745 inserts an empty program node on a miss. The original
            // caller still passes program 0 to WebGL; preserve that boundary
            // instead of treating lookup failure as a script error.
            selected = &state.shaders.try_emplace(state.activeLayer->shader).first->second;
        } else {
            selected = &it->second;
        }
    }
    auto& draw = *selected;
    const bool effect = selected != &state.standard;
    if (!effect && blend == BlendMode::normal && !state.maskTexture &&
        (state.projectToWindow || state.topDownTarget) &&
        (!state.activeLayer || (!state.activeLayer->negative && !state.activeLayer->grayscale)) &&
        verts.size() == 4 && std::all_of(verts.begin(), verts.end(), [](const Vertex& v) {
            return v.r == 1.f && v.g == 1.f && v.b == 1.f && v.a == 1.f;
        })) {
        Vertex projected[4];
        projectQuad(verts.data(), projected, frame, state.projectToWindow, space, sw, sh);
        submitPlainQuad(state, projected, texture, alphaMul);
        return;
    }
    glUseProgram(draw.program);
    if (effect && !bindEffect(state, *state.activeLayer, draw)) return;
    const int foreground = effect ? 1 : 0;
    const int mask = effect ? 2 : 1;
    glBindBuffer(GL_ARRAY_BUFFER, state.vbo);
    const GLsizei stride = static_cast<GLsizei>(sizeof(Vertex));
    glUniform1f(draw.uScreen, state.projectToWindow ? float(frame.outputWidth) : sw);
    glUniform1f(draw.uScreenH, state.projectToWindow ? float(frame.outputHeight) : sh);
    if (draw.uTopDown >= 0) glUniform1f(draw.uTopDown, state.topDownTarget ? 1.f : 0.f);
    // Effects still need their logical resultCoord0 on intermediate surfaces.
    const bool clipSpace = state.projectToWindow || (state.topDownTarget && !effect);
    if (draw.uClipSpace >= 0) glUniform1i(draw.uClipSpace, clipSpace);
    if (draw.uAlpha >= 0) glUniform1f(draw.uAlpha, alphaMul);
    if (draw.uTex >= 0) glUniform1i(draw.uTex, foreground);
    if (draw.uMode >= 0) glUniform1f(draw.uMode, static_cast<float>(static_cast<int>(blend)));
    if (draw.uNegative >= 0) glUniform1f(draw.uNegative, state.activeLayer && state.activeLayer->negative ? 1.f : 0.f);
    if (draw.uGrayscale >= 0) glUniform1f(draw.uGrayscale, state.activeLayer && state.activeLayer->grayscale ? 1.f : 0.f);
    if (draw.uMask >= 0) glUniform1i(draw.uMask, mask);
    if (draw.uMaskMode >= 0) glUniform1f(draw.uMaskMode, state.maskTexture ? (state.screenMask ? 2.f : 1.f) : 0.f);
    if (state.maskTexture && draw.uMaskUScale >= 0) glUniform1f(draw.uMaskUScale, state.maskUScale);
    // Even a disabled sampler needs a complete texture, but it need not
    // be rebound for every glyph. Effects use unit 1 for their foreground.
    const bool whiteMask = !effect && !state.maskTexture;
    if (!whiteMask || !state.whiteMaskBound) {
        glActiveTexture(GL_TEXTURE0 + mask);
        glBindTexture(GL_TEXTURE_2D, state.maskTexture ? state.maskTexture : state.whiteTexture);
    }
    state.whiteMaskBound = whiteMask;
    glActiveTexture(GL_TEXTURE0 + foreground);
    glBindTexture(GL_TEXTURE_2D, texture ? texture : state.whiteTexture);
    if (effect) glActiveTexture(GL_TEXTURE0);
    switch (blend) {
        // Straight-alpha layers accumulate coverage as As * As + Ad.
        // Intermediate surfaces already contain premultiplied colour.
        case BlendMode::additive: glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_SRC_ALPHA, GL_ONE); break;
        case BlendMode::multiply: glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_SRC_ALPHA, GL_ONE); break;
        case BlendMode::screen: glBlendFuncSeparate(GL_ONE_MINUS_DST_COLOR, GL_ONE, GL_SRC_ALPHA, GL_ONE); break;
        case BlendMode::premultiplied:
        case BlendMode::alpha: glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
        case BlendMode::subtract: // The reserved mode shares the normal factors.
        case BlendMode::normal: glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA, GL_ONE); break;
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, state.ibo);
    const GLsizei quads = static_cast<GLsizei>(verts.size() / 4);
    for (GLsizei q = 0; q < quads; ++q) {
        const Vertex* quad = verts.data() + static_cast<std::size_t>(q) * 4;
        Vertex projected[4];
        if (clipSpace) {
            projectQuad(quad, projected, frame, state.projectToWindow, space, sw, sh);
            quad = projected;
        }
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(4 * sizeof(Vertex)), quad, GL_DYNAMIC_DRAW);
        const auto attribute = [](GLint index, GLint size, std::size_t offset) {
            if (index < 0) return; // A shader may not sample the foreground.
            glEnableVertexAttribArray(index);
            glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offset));
        };
        attribute(draw.aPos, 2, offsetof(Vertex, x));
        attribute(draw.aUv, 2, offsetof(Vertex, u));
        attribute(draw.aColor, 4, offsetof(Vertex, r));
        drawBoundQuad();
    }
}

void drawTriangles(SceneState& state, const std::vector<Vertex>& verts, unsigned texture, BlendMode blend, float alphaMul) {
    submitTriangles(state, verts, texture, blend, alphaMul, VertexSpace::stage);
}

void drawTargetTriangles(SceneState& state, const std::vector<Vertex>& verts, unsigned texture, BlendMode blend,
                         float alphaMul) {
    submitTriangles(state, verts, texture, blend, alphaMul, VertexSpace::target);
}

std::vector<Vertex> makeQuad(float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                             float r, float g, float b, float a, float rotation, float anchorX, float anchorY,
                             float scaleX, float scaleY, float flipX, float flipY) {
    const float ax = w * anchorX, ay = h * anchorY;
    const float c = std::cos(rotation), s = std::sin(rotation);
    auto point = [&](float lx, float ly) {
        float px = (lx - ax) * scaleX, py = (ly - ay) * scaleY;
        return Vertex{x + ax + px * c - py * s, y + ay + px * s + py * c, 0, 0, r, g, b, a};
    };
    Vertex p0 = point(0, 0), p1 = point(w, 0), p2 = point(w, h), p3 = point(0, h);
    const float fu0 = flipX ? u1 : u0, fu1 = flipX ? u0 : u1;
    const float fv0 = flipY ? v1 : v0, fv1 = flipY ? v0 : v1;
    p0.u = fu0; p0.v = fv0; p1.u = fu1; p1.v = fv0;
    p2.u = fu1; p2.v = fv1; p3.u = fu0; p3.v = fv1;
    return {p0, p1, p2, p3};
}

static bool linkProgram(DrawProgram& draw, const char* fragment, std::string& error, bool plain) {
    static const char* kPlainVS =
        "attribute vec2 a_pos; attribute vec2 a_uv; varying highp vec2 v_uv;"
        "void main(){ gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }";
    static const char* kVS =
        "attribute vec2 a_pos; attribute vec2 a_uv; attribute vec4 a_color;"
        "varying vec2 v_uv; varying vec4 v_color; uniform float u_screen; uniform float u_screen_h;"
        "varying highp vec2 resultCoord0, resultCoord1; uniform highp float u_topDown;"
        "uniform bool u_clipSpace;"
        "void main(){ if (u_clipSpace) {"
        "gl_Position = vec4(a_pos, 0.0, 1.0);"
        "resultCoord0 = vec2(1.0 + a_pos.x, 1.0 - a_pos.y) * 0.5;"
        "} else { vec2 p = vec2(a_pos.x / u_screen, a_pos.y / u_screen_h);"
        "float y = p.y * 2.0 - 1.0;"
        "gl_Position = vec4(p.x * 2.0 - 1.0, u_topDown > 0.5 ? y : -y, 0.0, 1.0);"
        "resultCoord0 = p; } resultCoord1 = a_uv; v_uv = a_uv; v_color = a_color; }";
    auto compile = [&error](GLenum type, const char* src) -> GLuint {
        const GLuint sh = glCreateShader(type);
        if (!sh) return 0;
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[256] = {};
            glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
            error = log;
            trace("scene", "shader_compile_failed", log, 0);
            glDeleteShader(sh);
            return 0;
        }
        return sh;
    };
    const GLuint vs = compile(GL_VERTEX_SHADER, plain ? kPlainVS : kVS);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, fragment);
    if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return false; }
    draw.program = glCreateProgram();
    glAttachShader(draw.program, vs);
    glAttachShader(draw.program, fs);
    glLinkProgram(draw.program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(draw.program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[256] = {};
        glGetProgramInfoLog(draw.program, sizeof(log), nullptr, log);
        error = log;
        trace("scene", "program_link_failed", log, 0);
        glDeleteProgram(draw.program);
        draw.program = 0;
        return false;
    }
    draw.aPos = glGetAttribLocation(draw.program, "a_pos");
    draw.aUv = glGetAttribLocation(draw.program, "a_uv");
    draw.uTex = glGetUniformLocation(draw.program, "u_tex");
    draw.uAlpha = glGetUniformLocation(draw.program, "u_alpha");
    if (plain) return draw.aPos >= 0 && draw.aUv >= 0 && draw.uTex >= 0 && draw.uAlpha >= 0;
    draw.aColor = glGetAttribLocation(draw.program, "a_color");
    draw.uScreen = glGetUniformLocation(draw.program, "u_screen");
    draw.uScreenH = glGetUniformLocation(draw.program, "u_screen_h");
    draw.uMode = glGetUniformLocation(draw.program, "u_mode");
    draw.uNegative = glGetUniformLocation(draw.program, "u_negative");
    draw.uGrayscale = glGetUniformLocation(draw.program, "u_grayscale");
    draw.uMask = glGetUniformLocation(draw.program, "u_mask");
    draw.uMaskMode = glGetUniformLocation(draw.program, "u_maskMode");
    draw.uMaskUScale = glGetUniformLocation(draw.program, "u_maskUScale");
    draw.uTopDown = glGetUniformLocation(draw.program, "u_topDown");
    draw.uClipSpace = glGetUniformLocation(draw.program, "u_clipSpace");
    return true;
}

bool compileDrawProgram(DrawProgram& draw, const char* fragment, std::string& error) {
    return linkProgram(draw, fragment, error, false);
}

bool ensureInit(SceneState& state) {
    if (state.glReady) return true;
    static const char* kPlainFS =
        "precision mediump float; varying highp vec2 v_uv;"
        "uniform sampler2D u_tex; uniform float u_alpha;"
        "void main(){ vec4 c = texture2D(u_tex, v_uv); c.a *= u_alpha; gl_FragColor = c; }";
    static const char* kFS =
        "precision mediump float; varying highp vec2 v_uv; varying highp vec4 v_color;"
        "uniform sampler2D u_tex; uniform float u_alpha; uniform float u_mode;"
        "uniform sampler2D u_mask; uniform float u_maskMode; uniform highp float u_maskUScale;"
        "uniform highp float u_screen, u_screen_h, u_topDown;"
        "uniform float u_negative; uniform float u_grayscale;"
        "void main(){ vec4 c = texture2D(u_tex, v_uv);"
        "if (u_negative > 0.5) c.rgb = u_mode > 5.5 ? c.a - c.rgb : 1.0 - c.rgb;"
        "if (u_grayscale > 0.5) c.rgb = vec3(dot(c.rgb, vec3(0.298912, 0.586611, 0.114478)));"
        "c *= v_color; c.a *= u_alpha;"
        "if (u_maskMode > 0.5) { vec2 uv = u_maskMode > 1.5 ? "
        "vec2(gl_FragCoord.x/u_screen, u_topDown > 0.5 ? gl_FragCoord.y/u_screen_h : 1.0-gl_FragCoord.y/u_screen_h) : v_uv;"
        "uv.x *= u_maskUScale; vec4 mask = texture2D(u_mask, uv); c.a *= mask.r * mask.a; }"
        "if (u_mode > 4.5 && u_mode < 5.5) c.rgb *= c.a;"
        "gl_FragColor = c; }";
    std::string error;
    if (!linkProgram(state.plain, kPlainFS, error, true) ||
        !compileDrawProgram(state.standard, kFS, error)) return false;
    // The original host provides the OES entry points. A standalone
    // WebGL 1 context may lack VAOs; the same two streams work without one.
#ifdef ARTEMIS_ORIGINAL_LOADER
    glGenVertexArraysOES(1, &state.plainVao);
#else
    const auto* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (extensions && std::strstr(extensions, "OES_vertex_array_object"))
        glGenVertexArraysOES(1, &state.plainVao);
#endif
    for (auto* buffer : {&state.positionBuffer, &state.uvBuffer}) {
        glGenBuffers(1, buffer);
        if (!*buffer) return false;
        glBindBuffer(GL_ARRAY_BUFFER, *buffer);
        glBufferData(GL_ARRAY_BUFFER, 8 * sizeof(GLfloat), nullptr, GL_DYNAMIC_DRAW);
    }
    glGenBuffers(1, &state.vbo);
    glGenBuffers(1, &state.ibo);
    // makeQuad walks the perimeter. Submit top left, top right, bottom
    // left, bottom right so interpolation splits on the other diagonal.
    const GLubyte indices[] = {0, 1, 3, 2};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, state.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
    const std::uint8_t white[4] = {255, 255, 255, 255};
    TextureRef tex;
    if (!uploadTexture(white, 1, 1, tex, false)) return false;
    state.whiteTexture = tex.id;
    state.whiteMaskBound = false;
    state.windowTargetSize.reset();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    state.glReady = true;
    trace("scene", "gl_ready", {}, 0);
    return true;
}

void Surface::releaseTarget() {
    if (fbo) glDeleteFramebuffers(1, &fbo);
    if (texture) glDeleteTextures(1, &texture);
    fbo = texture = 0;
    width = height = 0;
    sampled = {};
    dirty = true;
}

void shutdownGl(SceneState& state) {
    // Drop the faces and their page views while the GL context is current.
    state.transition.movingSource.reset();
    state.incomingPage.reset();
    state.presentedPage.reset();
    if (state.letterbox.id) glDeleteTextures(1, &state.letterbox.id);
    state.letterbox = {};
    state.layers.releaseForShutdown();
    state.fonts.clear();
    state.fontRenderer.reset();
    state.fontSurfaces.reset();
    for (auto& kv : state.surfaces) kv.second.releaseTarget();
    if (state.historyTexture) glDeleteTextures(1, &state.historyTexture);
    if (state.transitionProgram) glDeleteProgram(state.transitionProgram);
    if (state.whiteTexture) glDeleteTextures(1, &state.whiteTexture);
    if (state.plainVao) glDeleteVertexArraysOES(1, &state.plainVao);
    if (state.positionBuffer) glDeleteBuffers(1, &state.positionBuffer);
    if (state.uvBuffer) glDeleteBuffers(1, &state.uvBuffer);
    if (state.plain.program) glDeleteProgram(state.plain.program);
    if (state.vbo) glDeleteBuffers(1, &state.vbo);
    if (state.ibo) glDeleteBuffers(1, &state.ibo);
    if (state.standard.program) glDeleteProgram(state.standard.program);
    for (auto& [name, shader] : state.shaders) glDeleteProgram(shader.program);
    state.stage.releaseTarget();
    state.windowHistory.releaseTarget();
    for (auto& pass : state.passes) pass.releaseTarget();
    state.passes.clear();
    state.glReady = false;
}

void issueEvent(SceneState& state, const std::string& name, const Fields& args) {
    state.host->post(Event{name, args});
}

namespace {
float snap(float x) {
    return std::abs(x) < std::numeric_limits<float>::epsilon() ? 0.f : x;
}
} // namespace

float displayDegrees(float degrees) {
    // Strip complete signed turns after rounding to binary32, not radians.
    const int whole = std::fabs(degrees) < 0x1p31f ? static_cast<int>(degrees) : INT32_MIN;
    return degrees - static_cast<float>(whole - whole % 360);
}

void LayerTransform::append(const Layer& layer) {
    append({layer.x, layer.y, 1, layer.scaleX, layer.scaleY, layer.rotationDegrees},
           layer.anchorX, layer.anchorY, layer.flipH, layer.flipV);
}

void LayerTransform::append(const GlyphPose& pose, float ax, float ay, bool flipH, bool flipV) {
    // WASM 4491: the local offset is added with raw basis; the pivot
    // translation and rotation use the snapped basis components, then scale
    // and flips are applied and the pivot removed in the composed basis.
    const float rawXx = xx, rawXy = xy, rawYx = yx, rawYy = yy;
    const float txOffset = snap(tx + (rawXx * pose.x + rawXy * pose.y));
    const float tyOffset = snap(ty + (rawYx * pose.x + rawYy * pose.y));
    const float bXx = snap(rawXx), bXy = snap(rawXy);
    const float bYx = snap(rawYx), bYy = snap(rawYy);
    const float txPivot = txOffset + (bXx * ax + bXy * ay);
    const float tyPivot = tyOffset + (bYx * ax + bYy * ay);
    const float angle = (pose.degrees / 180.f) * 0x1.921fb6p+1f;
    const float s = std::sin(angle), c = std::cos(angle);
    const float rx = snap(bXx * c + bXy * s);
    const float ry = snap(bYx * c + bYy * s);
    float nxy = snap(pose.sy * snap(bXy * c - bXx * s));
    float nyy = snap(pose.sy * snap(bYy * c - bYx * s));
    float nxx = snap(pose.sx * rx);
    float nyx = snap(pose.sx * ry);
    if (flipH) { nxx = -nxx; nyx = -nyx; }
    if (flipV) { nxy = -nxy; nyy = -nyy; }
    xx = snap(nxx), xy = snap(nxy), yx = snap(nyx), yy = snap(nyy);
    tx = snap(snap(txPivot) + (xx * -ax - xy * ay));
    ty = snap(snap(tyPivot) + (yx * -ax - yy * ay));
}

void LayerTransform::project(float& x, float& y) const {
    const float u = x;
    x = xx * u + xy * y + tx;
    y = yx * u + yy * y + ty;
}

void LayerTransform::project(std::vector<Vertex>& verts) const {
    for (auto& v : verts) project(v.x, v.y);
}

bool LayerTransform::unproject(float& x, float& y) const {
    const float det = xx * yy - yx * xy;
    if (!det || !std::isfinite(det)) return false;
    const float inv = 1.f / det;
    const LayerTransform inverse{snap(yy * inv), snap(-xy * inv), snap((xy * ty - yy * tx) * inv),
                                 snap(-yx * inv), snap(xx * inv), snap((yx * tx - xx * ty) * inv)};
    inverse.project(x, y);
    return std::isfinite(x) && std::isfinite(y);
}

bool pointInLayer(const Layer& layer, LayerTransform parent, float px, float py) {
    if (!layer.displayable()) return false;
    if (layer.hasClip && (px < layer.clipX || py < layer.clipY ||
        px >= layer.clipX + layer.clipW || py >= layer.clipY + layer.clipH)) return false;
    parent.append(layer);
    if (layer.kind == LayerKind::sequence)
        return layer.displayFrame && pointInLayer(*layer.displayFrame, parent, px, py);
    if (layer.width() <= 0 || layer.height() <= 0) return false;
    const auto& image = layer.image;
    // A hit samples the pixel centre, not the upper left corner. The
    // source origin is added after inverting the parent and layer basis.
    if (image) { px += .5f; py += .5f; }
    if (!parent.unproject(px, py) || px < 0 || py < 0 || px >= layer.width() || py >= layer.height())
        return false;
    if (!image) return true;
    px = std::trunc(px + layer.uvX);
    py = std::trunc(py + layer.uvY);
    if (!(px >= 0 && py >= 0 && px < image->width && py < image->height)) return false;
    if (!layer.clickableThreshold) return true;
    const auto index = std::size_t(py) * image->width + std::size_t(px);
    const unsigned alpha = image->hitAlpha ? (*image->hitAlpha)[index] :
        image->monochrome ? 0u : 255u;
    return layer.clickableThreshold <= alpha;
}

} // namespace artemis::scene
