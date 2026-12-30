#ifdef MINECRAFTC_WORLD_ONLY
#include "world/WorldContent.h"
#include "plugins/ContentQueries.h"

#include <atomic>
#include <set>

namespace {
// Built-in property tables query content during static initialization.
// They must not consume the caller's one startup publication.
constinit std::atomic<const Plugins::ContentState*> published{nullptr};

template<class Map>
void validateKeys(const Map& entries) {
    std::set<std::string> keys;
    for (const auto& [id, entry] : entries) {
        if (!Plugins::validKey(entry.key) || !keys.insert(entry.key).second)
            throw std::invalid_argument("Invalid or duplicate world content key");
    }
}

void validateId(uint16_t id, bool reserved) {
    if ((id < Plugins::FIRST_CONTENT_ID && !reserved) || id == Plugins::INVALID_CONTENT_ID)
        throw std::invalid_argument("Invalid world content ID");
}
}

void installWorldContent(WorldContent data) {
    auto state = std::make_unique<Plugins::ContentState>();
    std::set<std::string> plugins;
    for (const auto& [key, fingerprint] : data.requirements) {
        if (!Plugins::validKey(key + ":test") || !plugins.insert(key).second || fingerprint.empty())
            throw std::invalid_argument("Invalid plugin requirement");
    }
    state->requirements = std::move(data.requirements);
    validateKeys(data.blocks);
    validateKeys(data.items);
    state->blocks = std::move(data.blocks);
    state->items = std::move(data.items);
    for (auto& [id, entry] : state->blocks) {
        validateId(id, Plugins::heavenBlockSlot(static_cast<BlockId>(id)));
        state->validBlocks[id] = 1;
        entry.properties.id = static_cast<BlockId>(id);
        entry.properties.name = entry.name.c_str();
    }
    for (auto& [id, entry] : state->items) {
        validateId(id, Plugins::heavenItemSlot(static_cast<ItemId>(id)));
        if (!entry.properties.maxStack || entry.properties.maxStack > 64)
            throw std::invalid_argument("Invalid item stack size");
        state->validItems[id] = 1;
        state->categories.at(static_cast<size_t>(entry.category)).push_back(static_cast<ItemId>(id));
    }
    auto& ext = state->extensions;
    ext.blockBehaviors = std::move(data.blockBehaviors);
    ext.itemBehaviors = std::move(data.itemBehaviors);
    ext.loot = std::move(data.loot);
    validateKeys(data.entities);
    for (auto& [id, entity] : data.entities) {
        if (entity.callback) throw std::invalid_argument("Native entity callback");
        entity.id = id;
    }
    ext.entities = std::move(data.entities);
    for (auto& [key, structure] : data.structures) {
        if (structure.build || structure.buildV2 || structure.placements ||
            !Plugins::validKey(key) || key != structure.key || !structure.cell)
            throw std::invalid_argument("Invalid data structure");
        ext.structures.insert_or_assign(key, std::move(structure));
    }
    for (auto& [id, dimension] : data.dimensions) {
        if (dimension.sampleSpawn) throw std::invalid_argument("Native dimension callback");
        ext.dimensions.insert_or_assign(id, std::move(dimension));
    }
    validateKeys(ext.dimensions);
    for (auto& [key, g] : data.generators) {
        if (!Plugins::validKey(key) || key != g.key || g.column || g.voxel || g.batch ||
            g.layers || g.terrainLod || g.decorationLod)
            throw std::invalid_argument("Invalid data generator");
    }
    ext.generators = std::move(data.generators);
    state->frozen = true;
    state->revision = 1;
    static const std::unique_ptr<const Plugins::ContentState> snapshot = std::move(state);
    if (state) throw std::logic_error("World content is already installed");
    published.store(snapshot.get(), std::memory_order_release);
}

const Plugins::ContentState& Plugins::content() {
    if (const auto* state = published.load(std::memory_order_acquire)) return *state;
    static const ContentState defaults = [] {
        ContentState state;
        state.frozen = true;
        return state;
    }();
    return defaults;
}
#else
#include "plugins/ContentMutation.h"
#include "plugins/ContentQueries.h"

namespace Plugins {
namespace {
ContentState& registry() {
    static ContentState state;
    return state;
}
}

const ContentState& content() { return registry(); }
ContentState& mutableContentState() { return registry(); }
}
#endif
