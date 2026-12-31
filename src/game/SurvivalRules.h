#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "game/Item.h"

class InventoryModel;

using CraftingIngredients = std::array<std::vector<ItemId>, 9>;

struct BlockSurvivalProperties {
    float hardness = 1.0f;
    ToolKind preferredTool = ToolKind::None;
    ToolTier minimumHarvestTier = ToolTier::None;
    bool unbreakable = false;
};

struct CraftingRecipe {
    uint8_t width = 0;
    uint8_t height = 0;
    std::array<ItemId, 9> ingredients{};
    ItemStack output;
    bool allowMirror = true;
    bool allowPlankVariants = true;
    uint32_t sortOrder=UINT32_MAX;
    bool shapeless = false;
    std::shared_ptr<const CraftingIngredients> ingredientChoices{};
};

struct SmeltingRecipe {
    ItemId input = ItemId::EMPTY;
    ItemStack output;
    uint16_t cookTicks = 200;
    uint16_t experienceMilli = 0;
};

const BlockSurvivalProperties& getBlockSurvivalProps(BlockId block);
std::vector<ItemStack> getBlockDrops(BlockId block, const ItemStack& tool,
                                     uint32_t randomValue = 0);
float miningSeconds(BlockId block, const ItemStack& tool, bool underwater = false,
                    bool airborne = false);

const std::vector<CraftingRecipe>& craftingRecipes();
bool isBuiltinRecipeKey(const std::string& key, bool smelting);
const CraftingRecipe* findCraftingRecipe(const std::array<ItemId, 9>& grid,
                                         uint8_t gridWidth, uint8_t gridHeight);
bool fillCraftingRecipe(const CraftingRecipe& recipe, InventoryModel& inventory,
                        std::array<ItemStack, 9>& grid, uint8_t gridWidth,
                        uint8_t gridHeight);
std::vector<const CraftingRecipe*> availableCraftingRecipes(
    const InventoryModel& inventory, const std::array<ItemStack, 9>& grid,
    uint8_t gridWidth, uint8_t gridHeight);
const SmeltingRecipe* findSmeltingRecipe(ItemId input, const Plugins::ContentState& registry = Plugins::content());
std::string smeltingRecipeKey(const SmeltingRecipe& recipe, const Plugins::ContentState& registry = Plugins::content());
uint16_t fuelTicks(ItemId fuel, const Plugins::ContentState& registry = Plugins::content());

int armorPointsForItem(ItemId item);
int totalArmorPoints(const InventoryModel& inventory);
bool canTillBlock(ItemId tool, BlockId target, int faceNormalY);
float durabilityRemaining(const ItemStack& stack);
