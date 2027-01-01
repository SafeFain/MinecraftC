#include "game/BlockLoot.h"
#include "plugins/ContentQueries.h"
#include "game/SurvivalRules.h"
#include "world/RedstoneBlocks.h"

#include <algorithm>
#include <array>
#include <set>
#include <span>

#include "game/InventoryModel.h"

namespace {

int tierLevel(ToolTier tier) {
    switch (tier) {
        case ToolTier::None: return 0;
        case ToolTier::Wood:
        case ToolTier::Gold: return 1;
        case ToolTier::Stone: return 2;
        case ToolTier::Iron: return 3;
        case ToolTier::Diamond: return 4;
        case ToolTier::Netherite: return 5;
    }
    return 0;
}

bool canHarvest(const BlockSurvivalProperties& block, const ItemProperties& tool) {
    if (block.minimumHarvestTier == ToolTier::None) return true;
    return tool.tool == block.preferredTool &&
           tierLevel(tool.tier) >= tierLevel(block.minimumHarvestTier);
}

std::array<BlockSurvivalProperties, static_cast<size_t>(BlockId::COUNT)> buildBlocks() {
    std::array<BlockSurvivalProperties, static_cast<size_t>(BlockId::COUNT)> values{};
    auto set = [&](BlockId id, float hardness, ToolKind tool = ToolKind::None,
                   ToolTier tier = ToolTier::None, bool unbreakable = false) {
        values[static_cast<size_t>(id)] = {hardness, tool, tier, unbreakable};
    };
    set(BlockId::AIR, 0.0f);
    set(BlockId::GRASS, 0.6f, ToolKind::Shovel);
    set(BlockId::DIRT, 0.5f, ToolKind::Shovel);
    set(BlockId::STONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::WOOD, 2.0f, ToolKind::Axe);
    set(BlockId::LEAVES, 0.2f);
    set(BlockId::SAND, 0.5f, ToolKind::Shovel);
    set(BlockId::BEDROCK, -1.0f, ToolKind::Pickaxe, ToolTier::Diamond, true);
    set(BlockId::WATER, -1.0f, ToolKind::None, ToolTier::None, true);
    set(BlockId::SNOW, 0.2f, ToolKind::Shovel);
    set(BlockId::PLANKS, 2.0f, ToolKind::Axe);
    set(BlockId::DEEPSLATE, 3.0f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::CACTUS_BLOCK, 0.4f);
    set(BlockId::COAL_ORE, 3.0f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::IRON_ORE, 3.0f, ToolKind::Pickaxe, ToolTier::Stone);
    set(BlockId::GOLD_ORE, 3.0f, ToolKind::Pickaxe, ToolTier::Iron);
    set(BlockId::DIAMOND_ORE, 3.0f, ToolKind::Pickaxe, ToolTier::Iron);
    set(BlockId::EMERALD_ORE, 3.0f, ToolKind::Pickaxe, ToolTier::Iron);
    set(BlockId::DEEPSLATE_EMERALD_ORE, 4.5f, ToolKind::Pickaxe,
        ToolTier::Iron);
    set(BlockId::LAVA, -1.0f, ToolKind::None, ToolTier::None, true);
    set(BlockId::ICE, 0.5f, ToolKind::Pickaxe);
    set(BlockId::GRAVEL, 0.6f, ToolKind::Shovel);
    for(BlockId id : {BlockId::CLAY, BlockId::RED_SAND, BlockId::FARMLAND, BlockId::FARMLAND_1, BlockId::FARMLAND_2, BlockId::FARMLAND_3, BlockId::FARMLAND_4, BlockId::FARMLAND_5, BlockId::FARMLAND_6, BlockId::FARMLAND_7})
        set(id, 0.6f, ToolKind::Shovel);
    for(BlockId id : {BlockId::TERRACOTTA, BlockId::COBBLESTONE, BlockId::FURNACE})
        set(id, 2.0f, ToolKind::Pickaxe, ToolTier::Wood);
    for(BlockId id : {BlockId::PODZOL, BlockId::MOSS})
        set(id, 0.6f, ToolKind::Shovel);
    for(BlockId id : {BlockId::TALL_GRASS, BlockId::FLOWER, BlockId::REEDS, BlockId::TORCH, BlockId::WHEAT_0, BlockId::WHEAT_1, BlockId::WHEAT_2, BlockId::WHEAT_3, BlockId::WHEAT_4, BlockId::WHEAT_5, BlockId::WHEAT_6, BlockId::WHEAT_7})
        set(id, 0.0f);
    for(BlockId id : {BlockId::OAK_SAPLING, BlockId::BIRCH_SAPLING, BlockId::SPRUCE_SAPLING, BlockId::JUNGLE_SAPLING, BlockId::ACACIA_SAPLING})
        set(id, 0.0f);
    for(BlockId id : {BlockId::BIRCH_WOOD, BlockId::SPRUCE_WOOD, BlockId::JUNGLE_WOOD, BlockId::ACACIA_WOOD, BlockId::CRAFTING_TABLE, BlockId::CHEST, BlockId::COMPOSTER, BlockId::FLETCHING_TABLE, BlockId::LOOM})
        set(id, 2.0f, ToolKind::Axe);
    for(BlockId id : {BlockId::CAULDRON, BlockId::BLAST_FURNACE, BlockId::SMITHING_TABLE, BlockId::GRINDSTONE, BlockId::BARREL, BlockId::LECTERN, BlockId::CARTOGRAPHY_TABLE, BlockId::BREWING_STAND, BlockId::SMOKER, BlockId::STONECUTTER})
        set(id, 3.5f, ToolKind::Pickaxe, ToolTier::Wood);
    for(BlockId id : {BlockId::BIRCH_LEAVES, BlockId::SPRUCE_LEAVES, BlockId::JUNGLE_LEAVES, BlockId::ACACIA_LEAVES})
        set(id, 0.2f);
    set(BlockId::WHITE_WOOL, 0.8f);
    set(BlockId::STONE_BRICKS, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::MOSSY_STONE_BRICKS, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::CRACKED_STONE_BRICKS, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::CHISELED_STONE_BRICKS, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::BRICKS, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::POLISHED_GRANITE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::POLISHED_BASALT, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::POLISHED_LIMESTONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::POLISHED_TUFF, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::DEEPSLATE_BRICKS, 3.0f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::SANDSTONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::CUT_SANDSTONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::SMOOTH_SANDSTONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::RED_WOOL, 0.8f);
    set(BlockId::YELLOW_WOOL, 0.8f);
    set(BlockId::BLUE_WOOL, 0.8f);
    set(BlockId::GREEN_WOOL, 0.8f);
    set(BlockId::BLACK_WOOL, 0.8f);
    set(BlockId::ROOTED_DIRT, 0.6f, ToolKind::Shovel);
    set(BlockId::LEAF_LITTER_SOIL, 0.6f, ToolKind::Shovel);
    set(BlockId::PEAT, 0.6f, ToolKind::Shovel);
    set(BlockId::SILT, 0.6f, ToolKind::Shovel);
    set(BlockId::DRY_GRASS_BLOCK, 0.6f, ToolKind::Shovel);
    set(BlockId::PERMAFROST, 0.6f, ToolKind::Shovel);
    set(BlockId::BLUE_ICE, 0.5f, ToolKind::Pickaxe);
    set(BlockId::SHALE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::RED_SANDSTONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::OCHRE_TERRACOTTA, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::WHITE_TERRACOTTA, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::VOLCANIC_ASH, 0.6f, ToolKind::Shovel);
    set(BlockId::CORAL_ROCK, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::FERN, 0.0f);
    set(BlockId::DEAD_BUSH, 0.0f);
    set(BlockId::DRY_GRASS, 0.0f);
    set(BlockId::BROWN_MUSHROOM, 0.0f);
    set(BlockId::RED_MUSHROOM, 0.0f);
    set(BlockId::LAVENDER, 0.0f);
    set(BlockId::BELLFLOWER, 0.0f);
    set(BlockId::ALPINE_FLOWER, 0.0f);
    set(BlockId::TROPICAL_FLOWER, 0.0f);
    set(BlockId::CATTAIL, 0.0f);
    set(BlockId::BEACH_GRASS, 0.0f);
    set(BlockId::ANDESITE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::DIORITE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::GNEISS, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::MARBLE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::LATERITE, 0.6f, ToolKind::Shovel);
    set(BlockId::RED_CLAY, 0.6f, ToolKind::Shovel);
    set(BlockId::CRACKED_MUD, 0.6f, ToolKind::Shovel);
    set(BlockId::SALT_CRUST, 0.6f, ToolKind::Shovel);
    set(BlockId::CLOVER, 0.0f);
    set(BlockId::HEATHER, 0.0f);
    set(BlockId::WILD_MINT, 0.0f);
    set(BlockId::NETTLE, 0.0f);
    set(BlockId::DESERT_FLOWER, 0.0f);
    set(BlockId::SMALL_CACTUS, 0.0f);
    set(BlockId::REED_FLOWER, 0.0f);
    set(BlockId::TUNDRA_MOSS, 0.0f);
    set(BlockId::FALLEN_TWIGS, 0.0f);
    set(BlockId::JUNGLE_FERN, 0.0f);
    set(BlockId::CAVE_MOSS, 0.6f, ToolKind::Shovel);
    set(BlockId::WET_LIMESTONE, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::GYPSUM, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::AMETHYST_BLOCK, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::QUARTZ_BLOCK, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::IRON_STAINED_ROCK, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::SULFUR_ROCK, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::AMETHYST_CLUSTER, 0.0f);
    set(BlockId::QUARTZ_CLUSTER, 0.0f);
    set(BlockId::CAVE_GLOWSHROOM, 0.0f);



    for (uint16_t raw = static_cast<uint16_t>(BlockId::WHITE_BED);
         raw <= static_cast<uint16_t>(BlockId::WHITE_BED_HEAD_WEST); ++raw) {
        const BlockId id = static_cast<BlockId>(raw);
        if (isBed(id)) set(id, 0.2f);
    }
    set(BlockId::GLASS, 0.3f);
    set(BlockId::TNT, 0.0f);
    set(BlockId::OBSIDIAN, 50.0f, ToolKind::Pickaxe, ToolTier::Diamond);
    for(BlockId id : {BlockId::DANDELION, BlockId::BLUE_ORCHID, BlockId::ALLIUM, BlockId::OXEYE_DAISY, BlockId::SUNFLOWER_BOTTOM, BlockId::SUNFLOWER_TOP})
        set(id, 0.0f);
    for (uint16_t raw = static_cast<uint16_t>(BlockId::FLOWING_WATER_1);
         raw <= static_cast<uint16_t>(BlockId::FLOWING_LAVA_7); ++raw)
        set(static_cast<BlockId>(raw), -1.0f, ToolKind::None, ToolTier::None, true);
    set(BlockId::FALLING_WATER, -1.0f, ToolKind::None, ToolTier::None, true);
    set(BlockId::FALLING_LAVA, -1.0f, ToolKind::None, ToolTier::None, true);
    for(BlockId id : {BlockId::LIMESTONE, BlockId::BASALT, BlockId::TUFF, BlockId::PACKED_ICE, BlockId::GRANITE})
        set(id, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    for(BlockId id : {BlockId::COARSE_DIRT, BlockId::MUD, BlockId::BLACK_SAND})
        set(id, 0.6f, ToolKind::Shovel);










    for(BlockId id : {BlockId::DRIPSTONE_BLOCK, BlockId::CALCITE, BlockId::SULFUR_CRUST})
        set(id, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    set(BlockId::POINTED_DRIPSTONE_UP, 0.8f, ToolKind::Pickaxe,
        ToolTier::Wood);
    set(BlockId::POINTED_DRIPSTONE_DOWN, 0.8f, ToolKind::Pickaxe,
        ToolTier::Wood);
    for(BlockId id : {BlockId::HANGING_ROOTS, BlockId::GLOW_FERN})
        set(id, 0.0f);
    set(BlockId::RESONANT_CRYSTAL, 1.5f, ToolKind::Pickaxe, ToolTier::Wood);
    for (uint16_t raw=static_cast<uint16_t>(BlockId::PLANKS_SLAB_BOTTOM);
         raw<static_cast<uint16_t>(BlockId::COUNT);++raw) {
        const BlockId id=static_cast<BlockId>(raw);
        ArchitecturalBlockState state;
        if(!decodeArchitecturalBlock(id,state)||Plugins::heavenBlockSlot(id))continue;
        if(state.material==ArchitecturalMaterial::Planks)
            set(id,2.0f,ToolKind::Axe);
        else
            set(id,1.5f,ToolKind::Pickaxe,ToolTier::Wood);
    }
















    for(uint16_t raw=static_cast<uint16_t>(BlockId::NETHER_FIRST);raw<static_cast<uint16_t>(BlockId::COUNT);++raw)
        set(static_cast<BlockId>(raw),.4f,ToolKind::Pickaxe,ToolTier::Wood);
#define NETHER_PLANT_RULE(id,key,label,r,g,b,shape,light) if constexpr(RenderShape::shape==RenderShape::Cross)set(BlockId::id,0.f);
    MC_NETHER_BLOCKS(NETHER_PLANT_RULE)
#undef NETHER_PLANT_RULE
    for(auto id:{BlockId::CRIMSON_STEM,BlockId::WARPED_STEM,BlockId::CRIMSON_PLANKS,BlockId::WARPED_PLANKS})set(id,2.f,ToolKind::Axe);
    for(auto id:{BlockId::NETHER_WART_BLOCK,BlockId::WARPED_WART_BLOCK})set(id,1.f,ToolKind::Hoe);
    set(BlockId::GLOWSTONE,.3f);
    for(uint16_t raw=static_cast<uint16_t>(BlockId::NETHER_WART_CROP_0);raw<=static_cast<uint16_t>(BlockId::NETHER_WART_CROP_2);++raw)set(static_cast<BlockId>(raw),0.f);
    for(uint16_t raw=static_cast<uint16_t>(BlockId::NETHER_DOOR_FIRST);raw<static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST);++raw)set(static_cast<BlockId>(raw),2.f,ToolKind::Axe);
    for(int charge=0;charge<=4;++charge)set(respawnAnchorBlock(charge),50.f,ToolKind::Pickaxe,ToolTier::Diamond);
    set(BlockId::SOUL_SAND,.5f,ToolKind::Shovel);
    set(BlockId::SOUL_SOIL,.5f,ToolKind::Shovel);
    set(BlockId::ANCIENT_DEBRIS,30.f,ToolKind::Pickaxe,ToolTier::Diamond);
    set(BlockId::CRYING_OBSIDIAN,50.f,ToolKind::Pickaxe,ToolTier::Diamond);
    set(BlockId::BLAZE_SPAWNER,5.f,ToolKind::Pickaxe,ToolTier::Wood);
    set(BlockId::MAGMA_SPAWNER,5.f,ToolKind::Pickaxe,ToolTier::Wood);
    for(auto id:{BlockId::NETHER_PORTAL_X,BlockId::NETHER_PORTAL_Z})
        set(id,-1.f,ToolKind::None,ToolTier::None,true);
    for(unsigned raw=unsigned(BlockId::REDSTONE_FIRST);raw<=unsigned(BlockId::REDSTONE_LAST);++raw) {
        const auto id=static_cast<BlockId>(raw);const auto state=Redstone::blockState(id);
        if(Redstone::ore(Redstone::nativeSlot(id)))set(id,3.f+((unsigned(Redstone::nativeSlot(id))-unsigned(Redstone::NativeBlock::REDSTONE_ORE))%2?1.5f:0.f),ToolKind::Pickaxe,ToolTier::Iron);
        else if(state && Redstone::thin(state->kind))set(id,state->kind==Redstone::Kind::Lever?.5f:0.f);
        else set(id,state && state->kind==Redstone::Kind::Piston?1.5f:.3f);
    }
    set(BlockId::LAPIS_ORE, 3, ToolKind::Pickaxe, ToolTier::Stone);
    set(BlockId::DEEPSLATE_LAPIS_ORE, 4.5f, ToolKind::Pickaxe, ToolTier::Stone);
    set(BlockId::BOOKSHELF, 1.5f, ToolKind::Axe);
    set(BlockId::IRON_BLOCK, 5, ToolKind::Pickaxe, ToolTier::Stone);
    set(BlockId::ENCHANTING_TABLE, 5, ToolKind::Pickaxe, ToolTier::Wood);
    for (uint16_t raw = static_cast<uint16_t>(BlockId::ANVIL); raw <= static_cast<uint16_t>(BlockId::DAMAGED_ANVIL_EAST); ++raw)
        if (raw != static_cast<uint16_t>(BlockId::FROSTED_ICE)) set(static_cast<BlockId>(raw), 5, ToolKind::Pickaxe, ToolTier::Wood);
    for (uint16_t raw = static_cast<uint16_t>(BlockId::GRINDSTONE_STATE_FIRST); raw <= static_cast<uint16_t>(BlockId::GRINDSTONE_STATE_LAST); ++raw) set(static_cast<BlockId>(raw),3.5f,ToolKind::Pickaxe,ToolTier::Wood);
    set(BlockId::FROSTED_ICE, .5f);
    for (unsigned raw = unsigned(BlockId::WALL_TORCH_NORTH); raw <= unsigned(BlockId::QUARTZ_CLUSTER_WEST); ++raw)
        values[raw] = values[unsigned(decorationBase(BlockId(raw)))];
    return values;
}

CraftingRecipe shaped(uint8_t width, uint8_t height,
                      std::initializer_list<ItemId> ingredients,
                      ItemStack output, bool mirror = true) {
    CraftingRecipe recipe;
    recipe.width = width;
    recipe.height = height;
    recipe.output = output;
    recipe.allowMirror = mirror;
    std::copy(ingredients.begin(), ingredients.end(), recipe.ingredients.begin());
    return recipe;
}

void addToolSet(std::vector<CraftingRecipe>& recipes, ItemId material,
                ItemId firstTool) {
    const uint16_t base = static_cast<uint16_t>(firstTool);
    const ItemId E = ItemId::EMPTY;
    const ItemId S = ItemId::STICK;
    recipes.push_back(shaped(3, 3, {material, material, material, E, S, E, E, S, E},
                             {static_cast<ItemId>(base), 1, 0}));
    recipes.push_back(shaped(2, 3, {material, material, material, S, E, S},
                             {static_cast<ItemId>(base + 1), 1, 0}));
    recipes.push_back(shaped(1, 3, {material, S, S},
                             {static_cast<ItemId>(base + 2), 1, 0}));
    recipes.push_back(shaped(2, 3, {material, material, E, S, E, S},
                             {static_cast<ItemId>(base + 3), 1, 0}));
    recipes.push_back(shaped(1, 3, {material, material, S},
                             {static_cast<ItemId>(base + 4), 1, 0}));
}

void addArmorSet(std::vector<CraftingRecipe>& recipes, ItemId material,
                 ItemId firstArmor) {
    const ItemId E = ItemId::EMPTY;
    const uint16_t base = static_cast<uint16_t>(firstArmor);
    recipes.push_back(shaped(3, 2, {material, material, material,
                                    material, E, material},
                             {static_cast<ItemId>(base), 1, 0}, false));
    recipes.push_back(shaped(3, 3, {material, E, material,
                                    material, material, material,
                                    material, material, material},
                             {static_cast<ItemId>(base + 1), 1, 0}, false));
    recipes.push_back(shaped(3, 3, {material, material, material,
                                    material, E, material,
                                    material, E, material},
                             {static_cast<ItemId>(base + 2), 1, 0}, false));
    recipes.push_back(shaped(3, 2, {material, E, material,
                                    material, E, material},
                             {static_cast<ItemId>(base + 3), 1, 0}, false));
}

std::vector<CraftingRecipe> buildRecipes() {
    const ItemId E = ItemId::EMPTY;
    std::vector<CraftingRecipe> recipes;
    for (ItemId log : {ItemId::OAK_LOG, ItemId::BIRCH_LOG, ItemId::SPRUCE_LOG,
                       ItemId::JUNGLE_LOG, ItemId::ACACIA_LOG})
        recipes.push_back(shaped(1, 1, {log},
            {plankItem(log==ItemId::OAK_LOG?DoorMaterial::Oak:
                       log==ItemId::BIRCH_LOG?DoorMaterial::Birch:
                       log==ItemId::SPRUCE_LOG?DoorMaterial::Spruce:
                       log==ItemId::JUNGLE_LOG?DoorMaterial::Jungle:DoorMaterial::Acacia),4,0},false));
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.push_back(shaped(1, 2, {ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
                             {ItemId::STICK, 4, 0}, false));
    recipes.push_back(shaped(2, 2, {ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
                             {ItemId::CRAFTING_TABLE, 1, 0}, false));
    recipes.push_back(shaped(3, 3, {ItemId::COBBLESTONE, ItemId::COBBLESTONE,
                                    ItemId::COBBLESTONE, ItemId::COBBLESTONE, E,
                                    ItemId::COBBLESTONE, ItemId::COBBLESTONE,
                                    ItemId::COBBLESTONE, ItemId::COBBLESTONE},
                             {ItemId::FURNACE, 1, 0}, false));
    recipes.push_back(shaped(3, 3, {ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS, E,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
                             {ItemId::CHEST, 1, 0}, false));
    recipes.push_back(shaped(1, 2, {ItemId::COAL, ItemId::STICK},
                             {ItemId::TORCH, 4, 0}, false));
    recipes.push_back(shaped(3, 2, {ItemId::WHITE_WOOL, ItemId::WHITE_WOOL,
                                    ItemId::WHITE_WOOL, ItemId::OAK_PLANKS,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
                             {ItemId::WHITE_BED, 1, 0}, false));
    recipes.push_back(shaped(3, 1, {ItemId::WHEAT, ItemId::WHEAT, ItemId::WHEAT},
                             {ItemId::BREAD, 1, 0}, false));
    recipes.push_back(shaped(3, 3, {E, E, ItemId::STICK,
                                    E, ItemId::STICK, ItemId::STRING,
                                    ItemId::STICK, E, ItemId::STRING},
                             {ItemId::FISHING_ROD, 1, 0}));
    recipes.push_back(shaped(3, 3, {ItemId::STRING, ItemId::STICK, E,
                                    ItemId::STRING, E, ItemId::STICK,
                                    ItemId::STRING, ItemId::STICK, E},
                             {ItemId::BOW, 1, 0}));
    recipes.push_back(shaped(3, 1, {ItemId::FLINT, ItemId::STICK, ItemId::FEATHER},
                             {ItemId::ARROW, 4, 0}, false));
    recipes.push_back(shaped(3, 3, {ItemId::OAK_PLANKS, ItemId::IRON_INGOT,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
                                    ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
                                    E, ItemId::OAK_PLANKS, E},
                             {ItemId::SHIELD, 1, 0}, false));
    recipes.push_back(shaped(2, 1, {ItemId::FLINT, ItemId::IRON_INGOT},
                             {ItemId::FLINT_AND_STEEL, 1, 0}));
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.push_back(shaped(2, 2, {
        ItemId::POINTED_DRIPSTONE, ItemId::POINTED_DRIPSTONE,
        ItemId::POINTED_DRIPSTONE, ItemId::POINTED_DRIPSTONE},
        {ItemId::DRIPSTONE_BLOCK, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::DRIPSTONE_BLOCK},
        {ItemId::POINTED_DRIPSTONE, 4, 0}, false));
    recipes.push_back(shaped(3, 3, {
        ItemId::GUNPOWDER, ItemId::SAND, ItemId::GUNPOWDER,
        ItemId::SAND, ItemId::GUNPOWDER, ItemId::SAND,
        ItemId::GUNPOWDER, ItemId::SAND, ItemId::GUNPOWDER},
        {ItemId::TNT, 1, 0}, false));
    recipes.push_back(shaped(3, 3, {
        ItemId::OAK_PLANKS, E, ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS, E, ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS, ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
        {ItemId::COMPOSTER, 1, 0}, false));
    recipes.push_back(shaped(2, 3, {
        ItemId::FLINT, ItemId::FLINT,
        ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
        {ItemId::FLETCHING_TABLE, 1, 0}, false));
    recipes.push_back(shaped(2, 2, {
        ItemId::STRING, ItemId::STRING,
        ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
        {ItemId::LOOM, 1, 0}, false));
    recipes.push_back(shaped(3, 3, {
        ItemId::IRON_INGOT, E, ItemId::IRON_INGOT,
        ItemId::IRON_INGOT, E, ItemId::IRON_INGOT,
        ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT},
        {ItemId::CAULDRON, 1, 0}, false));
    recipes.push_back(shaped(3, 3, {
        ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT,
        ItemId::IRON_INGOT, ItemId::FURNACE, ItemId::IRON_INGOT,
        ItemId::STONE, ItemId::STONE, ItemId::STONE},
        {ItemId::BLAST_FURNACE, 1, 0}, false));
    recipes.push_back(shaped(2, 3, {
        ItemId::IRON_INGOT, ItemId::IRON_INGOT,
        ItemId::OAK_PLANKS, ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS, ItemId::OAK_PLANKS},
        {ItemId::SMITHING_TABLE, 1, 0}, false));
    recipes.push_back(shaped(3, 2, {
        ItemId::STICK, ItemId::COBBLESTONE_SLAB, ItemId::STICK,
        ItemId::OAK_PLANKS, E, ItemId::OAK_PLANKS},
        {ItemId::GRINDSTONE, 1, 0}, false));
    recipes.push_back(shaped(3,3,{ItemId::OAK_PLANKS,ItemId::OAK_PLANKS_SLAB,ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS,E,ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS,ItemId::OAK_PLANKS_SLAB,ItemId::OAK_PLANKS},{ItemId::BARREL,1,0},false));
    recipes.push_back(shaped(3,3,{ItemId::OAK_PLANKS_SLAB,ItemId::OAK_PLANKS_SLAB,ItemId::OAK_PLANKS_SLAB,
        E,ItemId::GLASS,E,E,ItemId::OAK_PLANKS,E},{ItemId::LECTERN,1,0},false));
    recipes.push_back(shaped(2,3,{ItemId::GLASS,ItemId::GLASS,ItemId::OAK_PLANKS,
        ItemId::OAK_PLANKS,ItemId::OAK_PLANKS,ItemId::OAK_PLANKS},{ItemId::CARTOGRAPHY_TABLE,1,0},false));
    recipes.push_back(shaped(3,2,{E,ItemId::BLAZE_ROD,E,ItemId::COBBLESTONE,
        ItemId::COBBLESTONE,ItemId::COBBLESTONE},{ItemId::BREWING_STAND,1,0},false));
    recipes.push_back(shaped(3,3,{E,ItemId::OAK_LOG,E,ItemId::OAK_LOG,ItemId::FURNACE,
        ItemId::OAK_LOG,E,ItemId::OAK_LOG,E},{ItemId::SMOKER,1,0},false));
    recipes.push_back(shaped(3,2,{E,ItemId::IRON_INGOT,E,ItemId::STONE,
        ItemId::STONE,ItemId::STONE},{ItemId::STONECUTTER,1,0},false));

    const std::array<std::tuple<ItemId, ItemId, ItemId>, 3> architecture{{
        {ItemId::OAK_PLANKS, ItemId::OAK_PLANKS_SLAB,
         ItemId::OAK_PLANKS_STAIRS},
        {ItemId::COBBLESTONE, ItemId::COBBLESTONE_SLAB,
         ItemId::COBBLESTONE_STAIRS},
        {ItemId::TERRACOTTA, ItemId::TERRACOTTA_SLAB,
         ItemId::TERRACOTTA_STAIRS},
    }};
    for (const auto& [material, slab, stairs] : architecture) {
        recipes.push_back(shaped(3, 1, {material, material, material},
                                 {slab, 6, 0}, false));
        recipes.push_back(shaped(3, 3, {material, E, E,
                                        material, material, E,
                                        material, material, material},
                                 {stairs, 4, 0}, true));
    }
    recipes.resize(recipes.size()+4); // reserved legacy architecture recipe slots
    addToolSet(recipes, ItemId::OAK_PLANKS, ItemId::WOODEN_PICKAXE);
    addToolSet(recipes, ItemId::COBBLESTONE, ItemId::STONE_PICKAXE);
    addToolSet(recipes, ItemId::IRON_INGOT, ItemId::IRON_PICKAXE);
    addToolSet(recipes, ItemId::GOLD_INGOT, ItemId::GOLDEN_PICKAXE);
    addToolSet(recipes, ItemId::DIAMOND, ItemId::DIAMOND_PICKAXE);
    addArmorSet(recipes, ItemId::LEATHER, ItemId::LEATHER_HELMET);
    addArmorSet(recipes, ItemId::IRON_INGOT, ItemId::IRON_HELMET);
    addArmorSet(recipes, ItemId::GOLD_INGOT, ItemId::GOLDEN_HELMET);
    addArmorSet(recipes, ItemId::DIAMOND, ItemId::DIAMOND_HELMET);
    // Crafted decoration stays independent of seeded terrain generation.
    const std::array<std::pair<ItemId, ItemId>, 7> masonry{{
        {ItemId::STONE, ItemId::STONE_BRICKS},
        {ItemId::GRANITE, ItemId::POLISHED_GRANITE},
        {ItemId::BASALT, ItemId::POLISHED_BASALT},
        {ItemId::LIMESTONE, ItemId::POLISHED_LIMESTONE},
        {ItemId::TUFF, ItemId::POLISHED_TUFF},
        {ItemId::DEEPSLATE, ItemId::DEEPSLATE_BRICKS},
        {ItemId::SANDSTONE, ItemId::CUT_SANDSTONE}
    }};
    for (const auto& entry : masonry)
        recipes.push_back(shaped(2, 2, {entry.first, entry.first,
            entry.first, entry.first}, {entry.second, 4, 0}, false));
    recipes.push_back(shaped(2, 1, {ItemId::STONE_BRICKS, ItemId::MOSS},
        {ItemId::MOSSY_STONE_BRICKS, 1, 0}));
    recipes.push_back(shaped(1, 2, {ItemId::STONE_BRICKS, ItemId::STONE_BRICKS},
        {ItemId::CHISELED_STONE_BRICKS, 2, 0}, false));
    recipes.push_back(shaped(2, 2, {ItemId::SAND, ItemId::SAND,
        ItemId::SAND, ItemId::SAND}, {ItemId::SANDSTONE, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::CLAY}, {ItemId::CLAY_BALL, 4, 0}, false));
    recipes.push_back(shaped(2, 2, {ItemId::CLAY_BALL, ItemId::CLAY_BALL,
        ItemId::CLAY_BALL, ItemId::CLAY_BALL}, {ItemId::CLAY, 1, 0}, false));
    recipes.push_back(shaped(2, 2, {ItemId::BRICK, ItemId::BRICK,
        ItemId::BRICK, ItemId::BRICK}, {ItemId::BRICKS, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::POPPY}, {ItemId::RED_DYE, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::DANDELION}, {ItemId::YELLOW_DYE, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::BLUE_ORCHID}, {ItemId::BLUE_DYE, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::COAL}, {ItemId::BLACK_DYE, 1, 0}, false));
    recipes.push_back(shaped(1, 1, {ItemId::BONE}, {ItemId::BONE_MEAL, 3, 0}, false));
    const std::array<std::pair<ItemId, ItemId>, 5> woolColors{{
        {ItemId::RED_DYE, ItemId::RED_WOOL},
        {ItemId::YELLOW_DYE, ItemId::YELLOW_WOOL},
        {ItemId::BLUE_DYE, ItemId::BLUE_WOOL},
        {ItemId::GREEN_DYE, ItemId::GREEN_WOOL},
        {ItemId::BLACK_DYE, ItemId::BLACK_WOOL}
    }};
    for (const auto& color : woolColors) {
        recipes.push_back(shaped(2, 1, {ItemId::WHITE_WOOL, color.first},
            {color.second, 1, 0}));
        recipes.push_back(shaped(2, 1, {color.second, ItemId::BONE_MEAL},
            {ItemId::WHITE_WOOL, 1, 0}));
    }
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.emplace_back(); // reserved legacy recipe slot
    recipes.emplace_back(); // reserved legacy recipe slot
    for(uint8_t i=0;i<7;++i) {
        if(i==5){recipes.resize(recipes.size()+2);continue;}
        const ItemId ingredient=i==6?ItemId::IRON_INGOT:plankItem(static_cast<DoorMaterial>(i));
        auto door=shaped(2,3,{ingredient,ingredient,ingredient,ingredient,ingredient,ingredient},
            {static_cast<ItemId>(static_cast<uint16_t>(ItemId::OAK_DOOR)+i),3,0});
        door.allowPlankVariants=false; recipes.push_back(door);
        auto button=shaped(1,1,{i==6?ItemId::STONE:ingredient},
            {static_cast<ItemId>(static_cast<uint16_t>(ItemId::OAK_BUTTON)+i),1,0},false);
        button.allowPlankVariants=false; recipes.push_back(button);
    }
    recipes.push_back(shaped(1,1,{ItemId::CRIMSON_STEM},{ItemId::CRIMSON_PLANKS,4,0},false));
    recipes.push_back(shaped(1,1,{ItemId::WARPED_STEM},{ItemId::WARPED_PLANKS,4,0},false));
    recipes.push_back(shaped(1,1,{ItemId::BLAZE_ROD},{ItemId::BLAZE_POWDER,2,0},false));
    recipes.push_back(shaped(1,1,{ItemId::REEDS},{ItemId::SUGAR,1,0},false));
    recipes.push_back(shaped(1,1,{ItemId::GOLD_INGOT},{ItemId::GOLD_NUGGET,9,0},false));
    recipes.push_back(shaped(3,3,{ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET,ItemId::GOLD_NUGGET},{ItemId::GOLD_INGOT,1,0},false));
    for(const auto pair:std::array<std::pair<ItemId,ItemId>,4>{{{ItemId::GLOWSTONE_DUST,ItemId::GLOWSTONE},{ItemId::QUARTZ,ItemId::QUARTZ_BLOCK},{ItemId::NETHER_BRICK,ItemId::NETHER_BRICKS},{ItemId::BLACKSTONE,ItemId::POLISHED_BLACKSTONE}}})
        recipes.push_back(shaped(2,2,{pair.first,pair.first,pair.first,pair.first},{pair.second,1,0},false));
    recipes.push_back(shaped(3,3,{ItemId::NETHERITE_SCRAP,ItemId::NETHERITE_SCRAP,ItemId::NETHERITE_SCRAP,ItemId::NETHERITE_SCRAP,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,E},{ItemId::NETHERITE_INGOT,1,0},false));
    recipes.push_back(shaped(3,3,{ItemId::DIAMOND,ItemId::NETHERITE_UPGRADE_TEMPLATE,ItemId::DIAMOND,ItemId::DIAMOND,ItemId::NETHERRACK,ItemId::DIAMOND,ItemId::DIAMOND,ItemId::DIAMOND,ItemId::DIAMOND},{ItemId::NETHERITE_UPGRADE_TEMPLATE,2,0},false));
    recipes.push_back(shaped(3,3,{ItemId::CRYING_OBSIDIAN,ItemId::CRYING_OBSIDIAN,ItemId::CRYING_OBSIDIAN,ItemId::GLOWSTONE,ItemId::GLOWSTONE,ItemId::GLOWSTONE,ItemId::CRYING_OBSIDIAN,ItemId::CRYING_OBSIDIAN,ItemId::CRYING_OBSIDIAN},{ItemId::RESPAWN_ANCHOR,1,0},false));
    recipes.push_back(shaped(3,2,{ItemId::GLASS,E,ItemId::GLASS,E,ItemId::GLASS,E},{ItemId::GLASS_BOTTLE,3,0},false));
    recipes.push_back(shaped(3,1,{ItemId::SUGAR,ItemId::SPIDER_EYE,ItemId::BROWN_MUSHROOM},{ItemId::FERMENTED_SPIDER_EYE,1,0},false));
    recipes.push_back(shaped(3,3,{ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::APPLE,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT,ItemId::GOLD_INGOT},{ItemId::GOLDEN_APPLE,1,0},false));
    recipes.push_back(shaped(2,1,{ItemId::FISHING_ROD,ItemId::WARPED_FUNGUS},{ItemId::WARPED_FUNGUS_ON_A_STICK,1,0},false));
    for(int i=0;i<2;++i) {
        const auto ingredient=i?ItemId::WARPED_PLANKS:ItemId::CRIMSON_PLANKS;
        recipes.push_back(shaped(2,3,{ingredient,ingredient,ingredient,ingredient,ingredient,ingredient},{i?ItemId::WARPED_DOOR:ItemId::CRIMSON_DOOR,3,0},false));
        recipes.push_back(shaped(1,1,{ingredient},{i?ItemId::WARPED_BUTTON:ItemId::CRIMSON_BUTTON,1,0},false));
    }
    for(uint16_t i=0;i<4;++i) {
        const auto material=static_cast<ArchitecturalMaterial>(5+i);
        const auto ingredient=itemForBlock(architecturalBaseBlock(material));
        const auto slab=static_cast<ItemId>(static_cast<uint16_t>(ItemId::CRIMSON_SLAB)+i*2);
        recipes.push_back(shaped(3,1,{ingredient,ingredient,ingredient},{slab,6,0},false));
        recipes.push_back(shaped(3,3,{ingredient,E,E,ingredient,ingredient,E,ingredient,ingredient,ingredient},{static_cast<ItemId>(static_cast<uint16_t>(slab)+1),4,0}));
    }
    recipes.push_back(shaped(3, 1, {ItemId::REEDS, ItemId::REEDS, ItemId::REEDS}, {ItemId::PAPER, 3}, false));
    recipes.push_back(shaped(2, 2, {ItemId::PAPER, ItemId::PAPER, ItemId::PAPER, ItemId::LEATHER}, {ItemId::BOOK, 1}, false)); recipes.back().shapeless = true;
    recipes.push_back(shaped(3, 3, {ItemId::OAK_PLANKS, ItemId::OAK_PLANKS, ItemId::OAK_PLANKS, ItemId::BOOK, ItemId::BOOK, ItemId::BOOK, ItemId::OAK_PLANKS, ItemId::OAK_PLANKS, ItemId::OAK_PLANKS}, {ItemId::BOOKSHELF, 1}, false));
    recipes.push_back(shaped(3, 3, {ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT}, {ItemId::IRON_BLOCK, 1}, false));
    recipes.push_back(shaped(1, 1, {ItemId::IRON_BLOCK}, {ItemId::IRON_INGOT, 9}, false));
    recipes.push_back(shaped(3, 3, {E, ItemId::BOOK, E, ItemId::DIAMOND, ItemId::OBSIDIAN, ItemId::DIAMOND, ItemId::OBSIDIAN, ItemId::OBSIDIAN, ItemId::OBSIDIAN}, {ItemId::ENCHANTING_TABLE, 1}, false));
    recipes.push_back(shaped(3, 3, {ItemId::IRON_BLOCK, ItemId::IRON_BLOCK, ItemId::IRON_BLOCK, E, ItemId::IRON_INGOT, E, ItemId::IRON_INGOT, ItemId::IRON_INGOT, ItemId::IRON_INGOT}, {ItemId::ANVIL, 1}, false));
    const auto R=ItemId::REDSTONE_DUST,T=ItemId::REDSTONE_TORCH,C=ItemId::COBBLESTONE,S=ItemId::STONE;
    recipes.push_back(shaped(1,2,{ItemId::STICK,C},{ItemId::LEVER,1},false));
    recipes.push_back(shaped(1,2,{R,ItemId::STICK},{T,1},false));
    recipes.push_back(shaped(3,2,{T,R,T,S,S,S},{ItemId::REDSTONE_REPEATER,1},false));
    recipes.push_back(shaped(3,3,{E,T,E,T,ItemId::QUARTZ,T,S,S,S},{ItemId::REDSTONE_COMPARATOR,1},false));
    const auto P=ItemId::OAK_PLANKS;
    recipes.push_back(shaped(3,3,{P,P,P,C,ItemId::IRON_INGOT,C,C,R,C},{ItemId::PISTON,1},false));
    recipes.push_back(shaped(1,2,{ItemId::SLIME_BALL,ItemId::PISTON},{ItemId::STICKY_PISTON,1},false));
    recipes.push_back(shaped(2,1,{ItemId::SLIME_BALL,ItemId::BLAZE_POWDER},{ItemId::MAGMA_CREAM,1},false));recipes.back().shapeless=true;
    recipes.push_back(shaped(3,3,{C,C,C,R,R,ItemId::QUARTZ,C,C,C},{ItemId::OBSERVER,1},false));
    recipes.push_back(shaped(3,3,{E,R,E,R,ItemId::GLOWSTONE,R,E,R,E},{ItemId::REDSTONE_LAMP,1},false));
    recipes.push_back(shaped(3,3,{R,R,R,R,R,R,R,R,R},{ItemId::REDSTONE_BLOCK,1},false));
    recipes.push_back(shaped(1,1,{ItemId::REDSTONE_BLOCK},{R,9},false));
    return recipes;
}

bool recipeMatches(const CraftingRecipe& recipe, const std::array<ItemId, 9>& grid,
                   uint8_t gridWidth, uint8_t gridHeight, uint8_t offsetX,
                   uint8_t offsetY, bool mirrored) {
    for (uint8_t y = 0; y < gridHeight; ++y) {
        for (uint8_t x = 0; x < gridWidth; ++x) {
            ItemId expected = ItemId::EMPTY;
            const ItemId actual = grid[y * gridWidth + x];
            if (x >= offsetX && x < offsetX + recipe.width &&
                y >= offsetY && y < offsetY + recipe.height) {
                const uint8_t rx = mirrored
                    ? static_cast<uint8_t>(recipe.width - 1 - (x - offsetX))
                    : static_cast<uint8_t>(x - offsetX);
                const size_t index = (y - offsetY) * recipe.width + rx;
                if (recipe.ingredientChoices) {
                    const auto& choices = (*recipe.ingredientChoices)[index];
                    if (choices.empty() ? actual != ItemId::EMPTY :
                        !std::binary_search(choices.begin(), choices.end(), actual)) return false;
                    continue;
                }
                expected = recipe.ingredients[index];
            }
            if (actual != expected && !(expected == ItemId::OAK_PLANKS &&
                                        recipe.allowPlankVariants && isWoodPlankItem(actual))) return false;
        }
    }
    return true;
}

// Each candidate represents one unit. An augmenting path lets a more
// constrained ingredient use a unit that an earlier ingredient can replace.
std::optional<std::array<size_t, 9>> matchIngredients(const CraftingIngredients& ingredients,
                                                     std::span<const ItemId> candidates) {
    std::array<size_t, 9> selected{};
    std::vector<int> assigned(candidates.size(), -1);
    std::vector<bool> visited(candidates.size());
    const auto assign = [&](auto&& self, size_t ingredient) -> bool {
        const auto& choices = ingredients[ingredient];
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (visited[i] || !std::binary_search(choices.begin(), choices.end(), candidates[i])) continue;
            visited[i] = true;
            if (assigned[i] != -1 && !self(self, static_cast<size_t>(assigned[i]))) continue;
            assigned[i] = static_cast<int>(ingredient);
            selected[ingredient] = i;
            return true;
        }
        return false;
    };
    for (size_t i = 0; i < ingredients.size(); ++i) {
        if (ingredients[i].empty()) continue;
        std::fill(visited.begin(), visited.end(), false);
        if (!assign(assign, i)) return std::nullopt;
    }
    return selected;
}

bool tryFillPluginRecipe(const CraftingRecipe& recipe, InventoryModel& inventory,
                         std::array<ItemStack, 9>& grid, uint8_t gridWidth, uint8_t gridHeight) {
    const auto& ingredients = *recipe.ingredientChoices;
    const size_t needed = static_cast<size_t>(std::ranges::count_if(ingredients, [](const auto& group) {
        return !group.empty();
    }));
    if (needed > size_t(gridWidth) * gridHeight) return false;

    std::vector<ItemId> candidates;
    std::vector<ItemStack*> sources;
    const auto add = [&](ItemStack& stack) {
        if (stack.empty()) return;
        const auto count = std::min<size_t>(needed, stack.count);
        candidates.insert(candidates.end(), count, stack.id);
        sources.insert(sources.end(), count, &stack);
    };
    for (auto& stack : grid) add(stack);
    for (size_t i = 0; i < InventoryModel::STORAGE_SIZE; ++i) add(inventory.slot(i));
    const auto match = matchIngredients(ingredients, candidates);
    if (!match) return false;

    std::array<ItemStack, 9> filled{};
    size_t packed = 0;
    for (size_t i = 0; i < ingredients.size(); ++i) {
        if (ingredients[i].empty()) continue;
        auto& source = *sources[(*match)[i]];
        const size_t cell = recipe.shapeless ? packed++ : (i / recipe.width) * gridWidth + i % recipe.width;
        filled[cell] = source.withCount(1);
        if (--source.count == 0) source.clear();
    }
    for (const auto& stack : grid)
        if (!stack.empty() && inventory.add(stack) != 0) return false;

    std::array<ItemId, 9> itemGrid{};
    std::ranges::transform(filled, itemGrid.begin(), [](const auto& stack) { return stack.id; });
    const auto* first = findCraftingRecipe(itemGrid, gridWidth, gridHeight);
    if (!first || first->ingredientChoices != recipe.ingredientChoices) return false;
    grid = std::move(filled);
    return true;
}

ItemId takeIngredient(ItemId item, InventoryModel& inventory,
                      std::array<ItemStack, 9>& grid, bool plankVariants) {
    for (ItemStack& stack : grid) {
        if (stack.empty() || (stack.id != item &&
            !(plankVariants && item == ItemId::OAK_PLANKS && isWoodPlankItem(stack.id)))) continue;
        const ItemId consumed = stack.id;
        if (--stack.count == 0) stack.clear();
        return consumed;
    }
    if (inventory.remove(item, 1)) return item;
    if (plankVariants && item == ItemId::OAK_PLANKS)
        for(uint8_t i=1;i<9;++i) {
            if(i==6)continue;
            const ItemId candidate=plankItem(static_cast<DoorMaterial>(i));
            if(inventory.remove(candidate,1)) return candidate;
        }
    return ItemId::EMPTY;
}

bool tryFillCraftingRecipe(const CraftingRecipe& recipe,
                           InventoryModel& inventory,
                           std::array<ItemStack, 9>& grid,
                           uint8_t gridWidth, uint8_t gridHeight) {
    if (gridWidth == 0 || gridHeight == 0 || gridWidth > 3 || gridHeight > 3 ||
        recipe.width > gridWidth || recipe.height > gridHeight)
        return false;
    if (recipe.ingredientChoices) return tryFillPluginRecipe(recipe, inventory, grid, gridWidth, gridHeight);

    std::array<ItemId, 9> selected{};
    for (uint8_t y = 0; y < recipe.height; ++y)
        for (uint8_t x = 0; x < recipe.width; ++x) {
            const size_t index = y * recipe.width + x;
            const ItemId item = recipe.ingredients[index];
            if (item == ItemId::EMPTY) continue;
            selected[index] = takeIngredient(item, inventory, grid, recipe.allowPlankVariants);
            if (selected[index] == ItemId::EMPTY) return false;
        }

    // Return everything not consumed before replacing the grid. Callers run
    // this on copies, so a full inventory is a clean failure, never item loss.
    for (ItemStack& stack : grid) {
        if (stack.empty()) continue;
        if (inventory.add(stack) != 0) return false;
        stack.clear();
    }

    for (uint8_t y = 0; y < recipe.height; ++y)
        for (uint8_t x = 0; x < recipe.width; ++x) {
            const ItemId item = selected[y * recipe.width + x];
            if (item != ItemId::EMPTY)
                grid[y * gridWidth + x] = {item, 1, 0};
        }
    return true;
}

const auto BLOCKS = buildBlocks();
const auto RECIPES = buildRecipes();
const std::array<SmeltingRecipe, 23> SMELTING = {{
    {},
    {},
    {ItemId::COBBLESTONE, {ItemId::STONE, 1, 0}, 200, 100},
    {ItemId::STONE_BRICKS, {ItemId::CRACKED_STONE_BRICKS, 1, 0}, 200, 100},
    {ItemId::SANDSTONE, {ItemId::SMOOTH_SANDSTONE, 1, 0}, 200, 100},
    {ItemId::CLAY_BALL, {ItemId::BRICK, 1, 0}, 200, 300},
    {ItemId::CACTUS, {ItemId::GREEN_DYE, 1, 0}, 200, 1000},
    {ItemId::RAW_IRON, {ItemId::IRON_INGOT, 1, 0}, 200, 700},
    {ItemId::IRON_ORE, {ItemId::IRON_INGOT, 1, 0}, 200, 700},
    {ItemId::RAW_GOLD, {ItemId::GOLD_INGOT, 1, 0}, 200, 1000},
    {ItemId::GOLD_ORE, {ItemId::GOLD_INGOT, 1, 0}, 200, 1000},
    {ItemId::RAW_COD, {ItemId::COOKED_COD, 1, 0}, 200, 350},
    {ItemId::RAW_SALMON, {ItemId::COOKED_SALMON, 1, 0}, 200, 350},
    {ItemId::RAW_BEEF, {ItemId::STEAK, 1, 0}, 200, 350},
    {ItemId::RAW_CHICKEN, {ItemId::COOKED_CHICKEN, 1, 0}, 200, 350},
    {ItemId::RAW_PORKCHOP, {ItemId::COOKED_PORKCHOP, 1, 0}, 200, 350},
    {ItemId::MUTTON, {ItemId::COOKED_MUTTON, 1, 0}, 200, 350},
    {ItemId::SAND, {ItemId::GLASS, 1, 0}, 200, 100},
    {ItemId::RED_SAND, {ItemId::GLASS, 1, 0}, 200, 100},
    {ItemId::ANCIENT_DEBRIS,{ItemId::NETHERITE_SCRAP,1,0},200, 2000},
    {ItemId::NETHERRACK,{ItemId::NETHER_BRICK,1,0},200, 100},
    {ItemId::NETHER_QUARTZ_ORE,{ItemId::QUARTZ,1,0},200, 200},
    {ItemId::NETHER_GOLD_ORE,{ItemId::GOLD_INGOT,1,0},200, 1000}
}};

} // namespace

static const BlockSurvivalProperties& survivalFor(BlockId block, const Plugins::ContentState& registry) {
    if (const auto* value = Plugins::pluginBlock(block, registry)) return value->survival;
    if (!isValidBlockId(block, registry)) throw std::out_of_range("Invalid block ID");
    ArchitecturalBlockState architectural;
    if(decodeArchitecturalBlock(block,architectural,registry)&&!architectural.family&&architectural.material>=ArchitecturalMaterial::Crimson)
        return survivalFor(architecturalBaseBlock(architectural.material), registry);
    DoorState door; ButtonState button;
    static const BlockSurvivalProperties woodDoor{3.0f,ToolKind::Axe,ToolTier::None,false};
    static const BlockSurvivalProperties ironDoor{5.0f,ToolKind::Pickaxe,ToolTier::Wood,false};
    static const BlockSurvivalProperties woodButton{.5f,ToolKind::Axe,ToolTier::None,false};
    static const BlockSurvivalProperties stoneButton{.5f,ToolKind::Pickaxe,ToolTier::None,false};
    if(decodeDoor(block,door,registry)) return door.material==DoorMaterial::Iron?ironDoor:woodDoor;
    if(decodeButton(block,button,registry)) return button.material==DoorMaterial::Iron?stoneButton:woodButton;
    if(block>=BlockId::BIRCH_PLANKS && block<=BlockId::ACACIA_PLANKS)
        return BLOCKS[static_cast<size_t>(BlockId::PLANKS)];
    return BLOCKS[static_cast<size_t>(block)];
}

const BlockSurvivalProperties& getBlockSurvivalProps(BlockId block) {
    return survivalFor(block, Plugins::content());
}

std::vector<ItemStack> getBlockDrops(
    BlockId block, const ItemStack& toolStack, uint32_t randomValue) {
    return getBlockDrops(block, toolStack, randomValue, Plugins::content());
}

std::vector<ItemStack> getBlockDrops(
    BlockId block, const ItemStack& toolStack, uint32_t randomValue,
    const Plugins::ContentState& registry) {
    const auto& blockProps = survivalFor(block, registry);
    const auto& tool = toolStack.empty() ? getItemProps(ItemId::EMPTY, registry)
                                         : getItemProps(toolStack.id, registry);
    if (blockProps.unbreakable || !canHarvest(blockProps, tool)) return {};
    if(const auto* b=Plugins::blockBehavior(block, registry))if(b->fields&MC_BLOCK_DROPS){
        std::vector<ItemStack> drops;
        for(const auto& d:b->drops)if(randomValue%d.denominator<d.numerator){const auto count=d.minimum+randomValue%(d.maximum-d.minimum+1);if(count)drops.push_back({Plugins::resolveItem(d.item, registry),static_cast<uint8_t>(count),0});}
        return drops;
    }
    if(Redstone::native(block) && Redstone::ore(Redstone::nativeSlot(block))) {
        if(toolStack.enchantment(EnchantmentId::SilkTouch))return {{itemForBlock(block, registry),1}};
        const auto fortune=toolStack.enchantment(EnchantmentId::Fortune);
        return {{ItemId::REDSTONE_DUST,static_cast<uint8_t>(4+randomValue%2+(fortune?((randomValue>>8)%(fortune+1)):0))}};
    }
    const auto fortune = toolStack.enchantment(EnchantmentId::Fortune);
    const auto multiplier = fortune ? std::max(1u, randomValue % (fortune + 2)) : 1u;
    if (toolStack.enchantment(EnchantmentId::SilkTouch) &&
        (block == BlockId::STONE || block == BlockId::GRASS || block == BlockId::PODZOL || block == BlockId::CLAY || block == BlockId::GLASS || block == BlockId::ICE || block == BlockId::BOOKSHELF ||
         block == BlockId::COAL_ORE || block == BlockId::IRON_ORE || block == BlockId::GOLD_ORE || block == BlockId::DIAMOND_ORE || block == BlockId::EMERALD_ORE || block == BlockId::DEEPSLATE_EMERALD_ORE || block == BlockId::LAPIS_ORE || block == BlockId::DEEPSLATE_LAPIS_ORE || block == BlockId::NETHER_QUARTZ_ORE || block == BlockId::NETHER_GOLD_ORE || block == BlockId::GLOWSTONE || isLeafBlock(block, registry))) {
        const auto item = itemForBlock(block, registry); if (item != ItemId::EMPTY) return {{item, 1}};
    }
    if (block == BlockId::LAPIS_ORE || block == BlockId::DEEPSLATE_LAPIS_ORE) return {{ItemId::LAPIS_LAZULI, static_cast<uint8_t>(std::min(64u, (4 + randomValue % 6) * multiplier))}};
    if (block == BlockId::BOOKSHELF) return {{ItemId::BOOK, 3}};
    if (block == BlockId::FROSTED_ICE || block == BlockId::ICE) return {};
    if (block == BlockId::GRASS || block == BlockId::PODZOL) return {{ItemId::DIRT,1}};
    if (block == BlockId::CLAY) return {{ItemId::CLAY_BALL,4}};
    if (block == BlockId::DIAMOND_ORE || block == BlockId::EMERALD_ORE || block == BlockId::DEEPSLATE_EMERALD_ORE || block == BlockId::COAL_ORE || block == BlockId::IRON_ORE || block == BlockId::GOLD_ORE || block == BlockId::NETHER_QUARTZ_ORE) {
        const auto item = block == BlockId::DIAMOND_ORE ? ItemId::DIAMOND : block == BlockId::COAL_ORE ? ItemId::COAL : block == BlockId::IRON_ORE ? ItemId::RAW_IRON : block == BlockId::GOLD_ORE ? ItemId::RAW_GOLD : block == BlockId::NETHER_QUARTZ_ORE ? ItemId::QUARTZ : ItemId::EMERALD;
        return {{item, static_cast<uint8_t>(multiplier)}};
    }
    if(isNetherWart(block))return {{ItemId::NETHER_WART,static_cast<uint8_t>(block==BlockId::NETHER_WART?2+randomValue%(3+fortune):1),0}};
    if(block==BlockId::NETHER_QUARTZ_ORE)return {{ItemId::QUARTZ,1,0}};
    if(block==BlockId::NETHER_GOLD_ORE)return {{ItemId::GOLD_NUGGET,static_cast<uint8_t>(std::min(64u,(2+randomValue%5)*multiplier)),0}};
    if(block==BlockId::GLOWSTONE)return {{ItemId::GLOWSTONE_DUST,static_cast<uint8_t>(std::min(4u,2+randomValue%3+randomValue%(fortune+1))),0}};
    if(block==BlockId::BLAZE_SPAWNER||block==BlockId::MAGMA_SPAWNER||block==BlockId::SOUL_FIRE)return {};
    switch (block) {
        case BlockId::STONE: return {{ItemId::COBBLESTONE, 1, 0}};
        case BlockId::COAL_ORE: return {{ItemId::COAL, 1, 0}};
        case BlockId::IRON_ORE: return {{ItemId::RAW_IRON, 1, 0}};
        case BlockId::GOLD_ORE: return {{ItemId::RAW_GOLD, 1, 0}};
        case BlockId::DIAMOND_ORE: return {{ItemId::DIAMOND, 1, 0}};
        case BlockId::EMERALD_ORE:
        case BlockId::DEEPSLATE_EMERALD_ORE:
            return {{ItemId::EMERALD, 1, 0}};
        case BlockId::GLASS:
        case BlockId::SUNFLOWER_TOP: return {};
        case BlockId::TALL_GRASS:
            return randomValue % 8 == 0
                ? std::vector<ItemStack>{{ItemId::WHEAT_SEEDS, 1, 0}}
                : std::vector<ItemStack>{};
        case BlockId::LEAVES:
        case BlockId::BIRCH_LEAVES:
        case BlockId::SPRUCE_LEAVES:
        case BlockId::JUNGLE_LEAVES:
        case BlockId::ACACIA_LEAVES: {
            if(block==BlockId::LEAVES && randomValue%(fortune == 0 ? 200 : fortune == 1 ? 180 : fortune == 2 ? 160 : 120)==1)return {{ItemId::APPLE,1,0}};
            if (randomValue % (block == BlockId::JUNGLE_LEAVES ? (fortune == 0 ? 40 : fortune == 1 ? 36 : fortune == 2 ? 32 : 24) : (fortune == 0 ? 20 : fortune == 1 ? 16 : fortune == 2 ? 12 : 10)) != 0) return {};
            const uint16_t offset = block == BlockId::LEAVES ? 0 :
                block == BlockId::BIRCH_LEAVES ? 1 :
                block == BlockId::SPRUCE_LEAVES ? 2 :
                block == BlockId::JUNGLE_LEAVES ? 3 : 4;
            return {{static_cast<ItemId>(static_cast<uint16_t>(ItemId::OAK_SAPLING) + offset), 1, 0}};
        }
        case BlockId::GRAVEL:
            return randomValue % (fortune >= 3 ? 1 : fortune == 2 ? 4 : fortune == 1 ? 7 : 10) == 0
                ? std::vector<ItemStack>{{ItemId::FLINT, 1, 0}}
                : std::vector<ItemStack>{{ItemId::GRAVEL, 1, 0}};
        case BlockId::WHEAT_7:
            return {{ItemId::WHEAT, 1, 0},
                    {ItemId::WHEAT_SEEDS, static_cast<uint8_t>(std::min(64u,1 + randomValue % (4 + fortune))), 0}};
        case BlockId::WHEAT_0: case BlockId::WHEAT_1: case BlockId::WHEAT_2:
        case BlockId::WHEAT_3: case BlockId::WHEAT_4: case BlockId::WHEAT_5:
        case BlockId::WHEAT_6:
            return {{ItemId::WHEAT_SEEDS, 1, 0}};
        default: {
            const ItemId item = itemForBlock(block, registry);
            return item == ItemId::EMPTY ? std::vector<ItemStack>{}
                                         : std::vector<ItemStack>{{item, 1, 0}};
        }
    }
}

float miningSeconds(BlockId block, const ItemStack& toolStack,
                    bool underwater, bool airborne) {
    const auto& blockProps = getBlockSurvivalProps(block);
    if (blockProps.unbreakable) return -1.0f;
    const auto& tool = toolStack.empty() ? getItemProps(ItemId::EMPTY)
                                         : getItemProps(toolStack.id);
    float speed = 1.0f;
    if (tool.tool == blockProps.preferredTool && tool.tool != ToolKind::None) {
        switch (tool.tier) {
            case ToolTier::Wood: speed = 2.0f; break;
            case ToolTier::Stone: speed = 4.0f; break;
            case ToolTier::Iron: speed = 6.0f; break;
            case ToolTier::Gold: speed = 12.0f; break;
            case ToolTier::Diamond: speed = 8.0f; break;
            case ToolTier::Netherite: speed = 9.0f; break;
            case ToolTier::None: break;
        }
    }
    const auto efficiency = toolStack.enchantment(EnchantmentId::Efficiency);
    if (speed > 1 && efficiency) speed += efficiency * efficiency + 1;
    const bool harvest = canHarvest(blockProps, tool);
    float seconds = blockProps.hardness * (harvest ? 1.5f : 5.0f) / speed;
    if (underwater) seconds *= 5.0f;
    if (airborne) seconds *= 5.0f;
    return seconds;
}

bool isBuiltinRecipeKey(const std::string& key, bool smelting) {
    const std::string prefix = smelting ? "minecraftc:smelting_" : "minecraftc:crafting_";
    if (key.rfind(prefix, 0) != 0) return false;
    const size_t count = smelting ? SMELTING.size() : RECIPES.size();
    for (size_t i = 0; i < count; ++i)
        if (key == prefix + std::to_string(i)) return true;
    return false;
}

const std::vector<CraftingRecipe>& craftingRecipes() {
    static uint64_t revision = UINT64_MAX;
    static std::vector<CraftingRecipe> merged;
    if (revision != Plugins::content().revision) {
        merged.clear();
        for (size_t i=0; i<RECIPES.size(); ++i) {
            const auto key="minecraftc:crafting_"+std::to_string(i);
            const auto& removed=Plugins::content().removeCrafting;
            const auto& recipe=RECIPES[i];bool available=recipe.output.id!=ItemId::EMPTY&&Plugins::availableItem(recipe.output.id);
            for(const auto id:recipe.ingredients)available=available&&Plugins::availableItem(id);
            bool supplied=false;for(const auto& provider:Plugins::content().crafting)if(provider.second.sortOrder==i){supplied=true;break;}
            if (available&&!supplied&&std::find(removed.begin(),removed.end(),key)==removed.end()) {auto ordered=recipe;ordered.sortOrder=uint32_t(i);merged.push_back(ordered);}
        }
        for (const auto& entry:Plugins::content().crafting) merged.push_back(entry.second);
        std::stable_sort(merged.begin(),merged.end(),[](const auto& a,const auto& b){return a.sortOrder<b.sortOrder;});
        for (const auto& [key, recipe] : Plugins::content().craftingV1) merged.push_back(recipe);
        revision=Plugins::content().revision;
    }
    return merged;
}

const CraftingRecipe* findCraftingRecipe(
    const std::array<ItemId, 9>& grid, uint8_t gridWidth, uint8_t gridHeight) {
    if (gridWidth == 0 || gridWidth > 3 || gridHeight == 0 || gridHeight > 3)
        return nullptr;
    for (const auto& recipe : craftingRecipes()) {
        if (recipe.shapeless) {
            if (recipe.ingredientChoices) {
                std::array<ItemId, 9> actual{};
                size_t count = 0;
                for (size_t i = 0; i < size_t(gridWidth) * gridHeight; ++i)
                    if (grid[i] != ItemId::EMPTY) actual[count++] = grid[i];
                const auto& choices = *recipe.ingredientChoices;
                const auto expected = std::ranges::count_if(choices, [](const auto& items) { return !items.empty(); });
                if (count == static_cast<size_t>(expected) &&
                    matchIngredients(choices, std::span(actual).first(count))) return &recipe;
                continue;
            }
            std::multiset<ItemId> expected, actual;
            for (const auto item : recipe.ingredients) if (item != ItemId::EMPTY) expected.insert(item);
            for (size_t i = 0; i < size_t(gridWidth)*gridHeight; ++i) if (grid[i] != ItemId::EMPTY) actual.insert(grid[i]);
            if (actual == expected) return &recipe;
            continue;
        }
        if (recipe.width > gridWidth || recipe.height > gridHeight) continue;
        for (uint8_t oy = 0; oy <= gridHeight - recipe.height; ++oy) {
            for (uint8_t ox = 0; ox <= gridWidth - recipe.width; ++ox) {
                if (recipeMatches(recipe, grid, gridWidth, gridHeight, ox, oy, false))
                    return &recipe;
                if (recipe.allowMirror &&
                    recipeMatches(recipe, grid, gridWidth, gridHeight, ox, oy, true))
                    return &recipe;
            }
        }
    }
    return nullptr;
}

bool fillCraftingRecipe(const CraftingRecipe& recipe, InventoryModel& inventory,
                        std::array<ItemStack, 9>& grid, uint8_t gridWidth,
                        uint8_t gridHeight) {
    InventoryModel candidateInventory = inventory;
    std::array<ItemStack, 9> candidateGrid = grid;
    if (!tryFillCraftingRecipe(recipe, candidateInventory, candidateGrid,
                               gridWidth, gridHeight))
        return false;
    inventory = std::move(candidateInventory);
    grid = std::move(candidateGrid);
    return true;
}

std::vector<const CraftingRecipe*> availableCraftingRecipes(
    const InventoryModel& inventory, const std::array<ItemStack, 9>& grid,
    uint8_t gridWidth, uint8_t gridHeight) {
    std::vector<const CraftingRecipe*> result;
    for (const CraftingRecipe& recipe : craftingRecipes()) {
        InventoryModel candidateInventory = inventory;
        std::array<ItemStack, 9> candidateGrid = grid;
        if (tryFillCraftingRecipe(recipe, candidateInventory, candidateGrid,
                                  gridWidth, gridHeight))
            result.push_back(&recipe);
    }
    return result;
}

const SmeltingRecipe* findSmeltingRecipe(ItemId input, const Plugins::ContentState& registry) {
    for (const auto& entry : registry.smelting)
        if (entry.second.input == input) return &entry.second;
    for (size_t i=0;i<SMELTING.size();++i) {
        const auto key="minecraftc:smelting_"+std::to_string(i);
        const auto& removed=registry.removeSmelting;
        if (SMELTING[i].output.id!=ItemId::EMPTY&&Plugins::availableItem(input, registry)&&Plugins::availableItem(SMELTING[i].output.id, registry)&&SMELTING[i].input==input && std::find(removed.begin(),removed.end(),key)==removed.end()) return &SMELTING[i];
    }
    for (const auto& [key, recipe] : registry.smeltingV1)
        if (recipe.input == input) return &recipe;
    return nullptr;
}

uint16_t fuelTicks(ItemId fuel, const Plugins::ContentState& registry) {
    if(fuel==ItemId::CRIMSON_PLANKS||fuel==ItemId::WARPED_PLANKS||(fuel>=ItemId::CRIMSON_DOOR&&fuel<=ItemId::WARPED_STAIRS))return 0;
    if(const auto* b=Plugins::itemBehavior(fuel, registry))if(b->fields&MC_ITEM_FUEL)return static_cast<uint16_t>(b->fuel);
    if(isWoodPlankItem(fuel)) return 300;
    if(fuel>=ItemId::OAK_DOOR && fuel<=ItemId::ACACIA_DOOR)return 200;
    if(fuel>=ItemId::OAK_BUTTON && fuel<=ItemId::ACACIA_BUTTON)return 100;
    if (fuel == ItemId::COAL) return 1600;
    if (fuel == ItemId::STICK) return 100;
    if (fuel == ItemId::OAK_PLANKS) return 300;
    const auto& props = getItemProps(fuel, registry);
    if (props.tool != ToolKind::None && props.tier == ToolTier::Wood) return 200;
    return 0;
}

int armorPointsForItem(ItemId item) {
    if(item>=ItemId::NETHERITE_HELMET&&item<=ItemId::NETHERITE_BOOTS) {
        constexpr int points[]={3,8,6,3};return points[static_cast<uint16_t>(item)-static_cast<uint16_t>(ItemId::NETHERITE_HELMET)];
    }
    static constexpr int armorPoints[4][4] = {
        {1, 3, 2, 1}, {2, 6, 5, 2}, {2, 5, 3, 1}, {3, 8, 6, 3}
    };
    const uint16_t relative = static_cast<uint16_t>(item) -
                              static_cast<uint16_t>(ItemId::LEATHER_HELMET);
    if (relative >= 16) return 0;
    return armorPoints[relative / 4][relative % 4];
}

int totalArmorPoints(const InventoryModel& inventory) {
    int total = 0;
    for (const auto& stack : inventory.armor())
        if (!stack.empty()) total += armorPointsForItem(stack.id);
    return std::min(total, 20);
}

bool canTillBlock(ItemId tool,BlockId target,int faceNormalY){
    return getItemProps(tool).tool==ToolKind::Hoe&&faceNormalY>0&&
        (target==BlockId::DIRT||target==BlockId::GRASS);
}

float durabilityRemaining(const ItemStack& stack) {
    if (stack.empty()) return 0.0f;
    const uint16_t maximum = getItemProps(stack.id).maxDurability;
    if (maximum == 0) return 0.0f;
    return std::clamp(1.0f - static_cast<float>(stack.damage) / maximum, 0.0f, 1.0f);
}

std::string smeltingRecipeKey(const SmeltingRecipe& recipe, const Plugins::ContentState& registry) {
    for (const auto& entry : registry.smelting)
        if (&entry.second == &recipe) return entry.first;
    for (size_t i=0;i<SMELTING.size();++i)
        if (&SMELTING[i] == &recipe) return "minecraftc:smelting_"+std::to_string(i);
    for (const auto& [key, entry] : registry.smeltingV1)
        if (&entry == &recipe) return key;
    throw std::runtime_error("Unregistered smelting recipe");
}
