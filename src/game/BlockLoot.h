#pragma once

#include "game/SurvivalRules.h"

// World-local IDs must be resolved against the same frozen content throughout a drop.
ItemId itemForBlock(BlockId id, const Plugins::ContentState& registry);
std::vector<ItemStack> getBlockDrops(BlockId block, const ItemStack& tool, uint32_t randomValue,
                                     const Plugins::ContentState& registry);
