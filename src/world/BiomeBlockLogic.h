#pragma once

#include "world/Block.h"
#include "minecraftc/extensions.h"

inline bool isBiomePlant(BlockId block, const Plugins::ContentState& registry = Plugins::content()) {
    if(isSemanticPlant(block, registry))return true;
    return (block >= BlockId::FERN && block <= BlockId::BEACH_GRASS) ||
        (block >= BlockId::CLOVER && block <= BlockId::JUNGLE_FERN) ||
        block == BlockId::CAVE_GLOWSHROOM;
}

inline bool isNaturalRock(BlockId block, const Plugins::ContentState& registry = Plugins::content()) {
    return hasNaturalRockTag(block, registry);
}

inline bool isCrystalCluster(BlockId block) {
    block = decorationBase(block);
    return block == BlockId::AMETHYST_CLUSTER || block == BlockId::QUARTZ_CLUSTER;
}

inline bool isNaturalDecoration(BlockId block, const Plugins::ContentState& registry = Plugins::content()) {
    return isBiomePlant(block, registry) || isCrystalCluster(block);
}

// Generation and manual placement share substrate rules. These plants occupy
// air, never water; riverbank proximity is a generation constraint only.
inline bool supportsBiomePlant(BlockId plant, BlockId soil, const Plugins::ContentState& registry = Plugins::content()) {
    if(const auto support=semanticPlantSupport(plant,soil, registry))return *support;
    if (!isBiomePlant(plant, registry)) return false;
    const auto tags=blockSemanticTags(soil, registry);
    const bool fertile=(tags&MC_TAG_FERTILE)!=0;
    const bool sandy=(tags&MC_TAG_SAND)!=0;
    if (plant == BlockId::CAVE_GLOWSHROOM)
        return soil == BlockId::CAVE_MOSS || soil == BlockId::MOSS ||
            soil == BlockId::MUD || soil == BlockId::CLAY;
    if (plant == BlockId::DESERT_FLOWER || plant == BlockId::SMALL_CACTUS)
        return sandy || soil == BlockId::LATERITE || soil == BlockId::COARSE_DIRT;
    if (plant == BlockId::TUNDRA_MOSS || plant == BlockId::HEATHER)
        return fertile || soil == BlockId::PERMAFROST || soil == BlockId::DRY_GRASS_BLOCK;
    if (plant == BlockId::REED_FLOWER || plant == BlockId::WILD_MINT)
        return fertile || soil == BlockId::CLAY;
    if (plant == BlockId::FALLEN_TWIGS)
        return fertile || soil == BlockId::DRY_GRASS_BLOCK;
    if (plant == BlockId::DEAD_BUSH)
        return sandy || soil == BlockId::COARSE_DIRT ||
            soil == BlockId::DRY_GRASS_BLOCK || soil == BlockId::TERRACOTTA ||
            soil == BlockId::OCHRE_TERRACOTTA || soil == BlockId::WHITE_TERRACOTTA;
    if (plant == BlockId::DRY_GRASS)
        return fertile || soil == BlockId::DRY_GRASS_BLOCK;
    if (plant == BlockId::BEACH_GRASS) return sandy || soil == BlockId::GRAVEL;
    if (plant == BlockId::CATTAIL)
        return fertile || soil == BlockId::CLAY || soil == BlockId::SAND;
    if (plant == BlockId::ALPINE_FLOWER)
        return fertile || soil == BlockId::PERMAFROST || soil == BlockId::GRANITE;
    return fertile;
}

inline bool supportsNaturalDecoration(BlockId block, BlockId soil, const Plugins::ContentState& registry = Plugins::content()) {
    return isCrystalCluster(block) ? isNaturalRock(soil, registry) : supportsBiomePlant(block, soil, registry);
}

inline bool isBiomeSoil(BlockId block) {
    return (block >= BlockId::ROOTED_DIRT && block <= BlockId::PERMAFROST) ||
        block == BlockId::VOLCANIC_ASH ||
        (block >= BlockId::LATERITE && block <= BlockId::SALT_CRUST) ||
        block == BlockId::CAVE_MOSS;
}

inline bool isBiomeRock(BlockId block) {
    return (block >= BlockId::SHALE && block <= BlockId::WHITE_TERRACOTTA) ||
        block == BlockId::CORAL_ROCK ||
        (block >= BlockId::ANDESITE && block <= BlockId::MARBLE) ||
        (block >= BlockId::WET_LIMESTONE && block <= BlockId::SULFUR_ROCK);
}

namespace Redstone { struct Event; }
struct NeighborChange {
    glm::ivec3 source,target;
    BlockId previous,current;
    int direction; // -1 is the changed cell itself.
};
// Shared by placement and the authoritative update callbacks.
struct BlockBehaviorRegistry {
    enum class Random { None, Leaf, Lava, LitOre, Wart, Farmland, Wheat, Sapling };
    static Random randomBehavior(BlockId id, const Plugins::ContentState& registry = Plugins::content());
    static bool trunk(BlockId id) {
        return id==BlockId::WOOD || id==BlockId::BIRCH_WOOD || id==BlockId::JUNGLE_WOOD ||
               id==BlockId::ACACIA_WOOD || id==BlockId::SPRUCE_WOOD || id==BlockId::SKYROOT_WOOD;
    }
    static bool canSurvive(BlockId id,BlockId soil, const Plugins::ContentState& registry = Plugins::content()) {
        if(id>=BlockId::WHEAT_0 && id<=BlockId::WHEAT_7)return isFarmland(soil);
        if(id==BlockId::SUNFLOWER_TOP)return soil==BlockId::SUNFLOWER_BOTTOM;
        if(isSapling(id)||id==BlockId::SUNFLOWER_BOTTOM)
            return soil==BlockId::DIRT || soil==BlockId::PODZOL || soil==BlockId::GRASS;
        if(id==BlockId::REEDS)return soil==id || (blockSemanticTags(soil, registry)&(MC_TAG_FERTILE|MC_TAG_SAND)) || soil==BlockId::CLAY;
        if(id==BlockId::CACTUS_BLOCK)return soil==id || (blockSemanticTags(soil, registry)&MC_TAG_SAND);
        if(id==BlockId::FLOWER || id==BlockId::TALL_GRASS || (id>=BlockId::DANDELION && id<=BlockId::OXEYE_DAISY))
            return (blockSemanticTags(soil, registry)&MC_TAG_FERTILE)!=0;
        if(id==BlockId::WEEPING_VINES || id==BlockId::TWISTING_VINES)return true;
        if(isBiomePlant(id, registry))return supportsBiomePlant(id,soil, registry);
        return true;
    }
};
