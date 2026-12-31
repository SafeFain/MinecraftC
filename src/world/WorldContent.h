#pragma once

#include "plugins/ContentTypes.h"

#include "world/ContentContext.h"

// Numeric IDs belong to a snapshot. Durable identity uses namespaced keys.
struct WorldContent {
    std::vector<std::pair<std::string, std::string>> requirements;
    std::map<uint16_t, Plugins::BlockContent> blocks;
    std::map<uint16_t, Plugins::ItemContent> items;
    std::map<uint16_t, Plugins::BlockBehaviorContent> blockBehaviors;
    std::map<uint16_t, Plugins::ItemBehaviorContent> itemBehaviors;
    std::map<uint16_t, Plugins::EntityContent> entities;
    std::map<std::string, Plugins::LootContent> loot;
    std::map<std::string, Plugins::StructureContent> structures;
    std::map<uint32_t, Plugins::DimensionContent> dimensions;
    std::map<std::string, Plugins::GeneratorContent> generators;
};

WorldContentSnapshot freezeWorldContent(WorldContent definitions);
