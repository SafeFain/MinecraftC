#include "plugins/ContentQueries.h"
#include "world/BiomeBlockLogic.h"
#include "world/Block.h"
#include "world/RedstoneBlocks.h"

#include <algorithm>
#include <cmath>

// ── Block properties table ────────────────────────────────────────────

const std::array<BlockProperties, static_cast<size_t>(BlockId::COUNT)> BLOCK_TABLE = [] {
    std::array<BlockProperties, static_cast<size_t>(BlockId::COUNT)> table = {{
    { BlockId::AIR,          "Air",          glm::vec3(0.0f, 0.0f, 0.0f), false, false },
    { BlockId::GRASS,        "Grass",        glm::vec3(0.34f, 0.68f, 0.24f), true, false },
    { BlockId::DIRT,         "Dirt",         glm::vec3(0.56f, 0.37f, 0.18f), true, false },
    { BlockId::STONE,        "Stone",        glm::vec3(0.50f, 0.50f, 0.50f), true, false },
    { BlockId::WOOD,         "Wood",         glm::vec3(0.55f, 0.40f, 0.20f), true, false },
    { BlockId::LEAVES,       "Leaves",       glm::vec3(0.15f, 0.55f, 0.15f), true, false,
      RenderShape::Cube, RenderLayer::Cutout, 1.0f },
    { BlockId::SAND,         "Sand",         glm::vec3(0.90f, 0.84f, 0.60f), true, false },
    { BlockId::BEDROCK,      "Bedrock",      glm::vec3(0.20f, 0.20f, 0.20f), true, false },
    { BlockId::WATER,        "Water",        glm::vec3(0.20f, 0.40f, 0.90f), false, true,
      RenderShape::Fluid, RenderLayer::Translucent, 0.62f },
    { BlockId::SNOW,         "Snow",         glm::vec3(0.95f, 0.95f, 0.95f), true, false },
    { BlockId::PLANKS,       "Planks",       glm::vec3(0.70f, 0.55f, 0.30f), true, false },
    { BlockId::DEEPSLATE,    "Deepslate",    glm::vec3(0.25f, 0.25f, 0.27f), true, false },
    { BlockId::CACTUS_BLOCK, "Cactus",       glm::vec3(0.33f, 0.55f, 0.27f), true, false },
    { BlockId::COAL_ORE,     "Coal Ore",     glm::vec3(0.15f, 0.15f, 0.15f), true, false },
    { BlockId::IRON_ORE,     "Iron Ore",     glm::vec3(0.65f, 0.55f, 0.45f), true, false },
    { BlockId::GOLD_ORE,     "Gold Ore",     glm::vec3(0.85f, 0.75f, 0.25f), true, false },
    { BlockId::DIAMOND_ORE,  "Diamond Ore",  glm::vec3(0.40f, 0.80f, 0.85f), true, false },
    { BlockId::LAVA,         "Lava",         glm::vec3(0.95f, 0.50f, 0.10f), false, true,
      RenderShape::Fluid, RenderLayer::Translucent, 0.86f },
    { BlockId::ICE,          "Ice",          glm::vec3(0.70f, 0.85f, 0.95f), true, false,
      RenderShape::Cube, RenderLayer::Translucent, 0.72f },
    { BlockId::GRAVEL,       "Gravel",        glm::vec3(0.43f, 0.42f, 0.40f), true, false },
    { BlockId::CLAY,         "Clay",          glm::vec3(0.55f, 0.60f, 0.63f), true, false },
    { BlockId::RED_SAND,     "Red Sand",      glm::vec3(0.73f, 0.33f, 0.13f), true, false },
    { BlockId::TERRACOTTA,   "Terracotta",    glm::vec3(0.60f, 0.30f, 0.20f), true, false },
    { BlockId::PODZOL,       "Podzol",        glm::vec3(0.35f, 0.22f, 0.10f), true, false },
    { BlockId::MOSS,         "Moss",          glm::vec3(0.25f, 0.50f, 0.16f), true, false },
    { BlockId::TALL_GRASS,   "Tall Grass",    glm::vec3(0.30f, 0.68f, 0.20f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::FLOWER,       "Flower",        glm::vec3(0.92f, 0.35f, 0.48f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::REEDS,        "Reeds",         glm::vec3(0.50f, 0.72f, 0.24f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::BIRCH_WOOD,   "Birch Wood",    glm::vec3(0.82f, 0.78f, 0.62f), true, false },
    { BlockId::BIRCH_LEAVES, "Birch Leaves",  glm::vec3(0.38f, 0.66f, 0.22f), true, false,
      RenderShape::Cube, RenderLayer::Cutout, 1.0f },
    { BlockId::SPRUCE_WOOD,  "Spruce Wood",   glm::vec3(0.32f, 0.22f, 0.12f), true, false },
    { BlockId::SPRUCE_LEAVES,"Spruce Leaves", glm::vec3(0.12f, 0.40f, 0.22f), true, false,
      RenderShape::Cube, RenderLayer::Cutout, 1.0f },
    { BlockId::JUNGLE_WOOD,  "Jungle Wood",   glm::vec3(0.46f, 0.30f, 0.14f), true, false },
    { BlockId::JUNGLE_LEAVES,"Jungle Leaves", glm::vec3(0.10f, 0.58f, 0.15f), true, false,
      RenderShape::Cube, RenderLayer::Cutout, 1.0f },
    { BlockId::ACACIA_WOOD,  "Acacia Wood",   glm::vec3(0.62f, 0.30f, 0.14f), true, false },
    { BlockId::ACACIA_LEAVES,"Acacia Leaves", glm::vec3(0.34f, 0.55f, 0.17f), true, false,
      RenderShape::Cube, RenderLayer::Cutout, 1.0f },
    { BlockId::COBBLESTONE,   "Cobblestone",   glm::vec3(0.43f), true, false },
    { BlockId::CRAFTING_TABLE,"Crafting Table",glm::vec3(0.55f, 0.36f, 0.18f), true, false },
    { BlockId::FURNACE,       "Furnace",       glm::vec3(0.38f), true, false },
    { BlockId::CHEST,         "Chest",         glm::vec3(0.58f, 0.36f, 0.12f), true, false },
    { BlockId::TORCH,         "Torch",         glm::vec3(0.95f, 0.72f, 0.25f), false, true,
      RenderShape::Boxes, RenderLayer::Cutout, 1.0f },
    { BlockId::WHITE_WOOL,    "White Wool",    glm::vec3(0.92f), true, false },
    { BlockId::WHITE_BED,     "White Bed", glm::vec3(0.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::FARMLAND,      "Farmland",      glm::vec3(0.35f, 0.20f, 0.08f), true, false },
    { BlockId::WHEAT_0,       "Wheat",         glm::vec3(0.38f, 0.52f, 0.14f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_1,       "Wheat",         glm::vec3(0.42f, 0.56f, 0.14f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_2,       "Wheat",         glm::vec3(0.48f, 0.60f, 0.14f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_3,       "Wheat",         glm::vec3(0.55f, 0.64f, 0.14f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_4,       "Wheat",         glm::vec3(0.62f, 0.67f, 0.16f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_5,       "Wheat",         glm::vec3(0.72f, 0.69f, 0.18f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_6,       "Wheat",         glm::vec3(0.80f, 0.70f, 0.20f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::WHEAT_7,       "Wheat",         glm::vec3(0.88f, 0.72f, 0.22f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::FARMLAND_1,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::FARMLAND_2,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::FARMLAND_3,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::FARMLAND_4,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::FARMLAND_5,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::FARMLAND_6,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::FARMLAND_7,    "Wet Farmland",  glm::vec3(0.27f, 0.13f, 0.05f), true, false },
    { BlockId::OAK_SAPLING,   "Oak Sapling",   glm::vec3(0.25f, 0.62f, 0.18f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::BIRCH_SAPLING, "Birch Sapling", glm::vec3(0.46f, 0.70f, 0.22f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::SPRUCE_SAPLING,"Spruce Sapling",glm::vec3(0.18f, 0.46f, 0.25f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::JUNGLE_SAPLING,"Jungle Sapling",glm::vec3(0.20f, 0.68f, 0.16f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::ACACIA_SAPLING,"Acacia Sapling",glm::vec3(0.42f, 0.60f, 0.16f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::SNOW_LAYER,     "Snow Layer",     glm::vec3(0.95f), false, true,
      RenderShape::SnowLayer, RenderLayer::Opaque, 1.0f },
    { BlockId::FIRE,           "Fire",           glm::vec3(1.0f, 0.38f, 0.06f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::GLASS,          "Glass",          glm::vec3(0.82f, 0.92f, 0.96f), true, true,
      RenderShape::Cube, RenderLayer::Translucent, 0.45f },
    { BlockId::TNT,            "TNT",            glm::vec3(0.78f, 0.18f, 0.12f), true, false },
    { BlockId::OBSIDIAN,       "Obsidian",       glm::vec3(0.12f, 0.08f, 0.18f), true, false },
    { BlockId::DANDELION,      "Dandelion",      glm::vec3(0.95f, 0.80f, 0.12f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::BLUE_ORCHID,    "Blue Orchid",    glm::vec3(0.25f, 0.65f, 0.88f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::ALLIUM,         "Allium",         glm::vec3(0.68f, 0.36f, 0.78f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::OXEYE_DAISY,    "Oxeye Daisy",    glm::vec3(0.92f, 0.92f, 0.82f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::SUNFLOWER_BOTTOM,"Sunflower",     glm::vec3(0.45f, 0.65f, 0.18f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
    { BlockId::SUNFLOWER_TOP,  "Sunflower Top",  glm::vec3(0.95f, 0.72f, 0.12f), false, true,
      RenderShape::Cross, RenderLayer::Cutout, 1.0f },
#define FLUID_ENTRY(id, label, r, g, b, a) \
    { id, label, glm::vec3(r, g, b), false, true, RenderShape::Fluid, \
      RenderLayer::Translucent, a }
    FLUID_ENTRY(BlockId::FLOWING_WATER_1, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_WATER_2, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_WATER_3, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_WATER_4, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_WATER_5, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_WATER_6, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_WATER_7, "Flowing Water", .20f, .40f, .90f, .62f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_1, "Flowing Lava", .95f, .50f, .10f, .86f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_2, "Flowing Lava", .95f, .50f, .10f, .86f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_3, "Flowing Lava", .95f, .50f, .10f, .86f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_4, "Flowing Lava", .95f, .50f, .10f, .86f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_5, "Flowing Lava", .95f, .50f, .10f, .86f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_6, "Flowing Lava", .95f, .50f, .10f, .86f),
    FLUID_ENTRY(BlockId::FLOWING_LAVA_7, "Flowing Lava", .95f, .50f, .10f, .86f),
#undef FLUID_ENTRY
    { BlockId::LIMESTONE,   "Limestone",   glm::vec3(.72f, .71f, .64f), true, false },
    { BlockId::BASALT,      "Basalt",      glm::vec3(.16f, .17f, .18f), true, false },
    { BlockId::TUFF,        "Tuff",        glm::vec3(.31f, .36f, .33f), true, false },
    { BlockId::COARSE_DIRT, "Coarse Dirt", glm::vec3(.43f, .30f, .17f), true, false },
    { BlockId::MUD,         "Mud",         glm::vec3(.24f, .22f, .20f), true, false },
    { BlockId::PACKED_ICE,  "Packed Ice",  glm::vec3(.42f, .67f, .84f), true, false },
    { BlockId::BLACK_SAND,  "Black Sand",  glm::vec3(.17f, .16f, .17f), true, false },
    { BlockId::GRANITE,     "Granite",     glm::vec3(.57f, .37f, .31f), true, false },
    { BlockId::WHITE_BED_FOOT_EAST,  "White Bed Foot East",  glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::WHITE_BED_FOOT_SOUTH, "White Bed Foot South", glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::WHITE_BED_FOOT_WEST,  "White Bed Foot West",  glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::WHITE_BED_HEAD_NORTH, "White Bed Head North", glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::WHITE_BED_HEAD_EAST,  "White Bed Head East",  glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::WHITE_BED_HEAD_SOUTH, "White Bed Head South", glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::WHITE_BED_HEAD_WEST,  "White Bed Head West",  glm::vec3(.88f), true, true,
      RenderShape::Bed, RenderLayer::Opaque, 1.0f },
    { BlockId::FALLING_WATER, "Falling Water", glm::vec3(.20f, .40f, .90f), false, true,
      RenderShape::Fluid, RenderLayer::Translucent, .62f },
    { BlockId::FALLING_LAVA, "Falling Lava", glm::vec3(.95f, .50f, .10f), false, true,
      RenderShape::Fluid, RenderLayer::Translucent, .86f },
    {BlockId::AETHER_GRASS, "", glm::vec3(0), false, false},
    {BlockId::AETHER_SOIL, "", glm::vec3(0), false, false},
    {BlockId::CLOUDSTONE, "", glm::vec3(0), false, false},
    {BlockId::SUNSTONE, "", glm::vec3(0), false, false},
    {BlockId::SKYROOT_WOOD, "", glm::vec3(0), false, false},
    {BlockId::SKYROOT_LEAVES, "", glm::vec3(0), false, false},
    {BlockId::STAR_CRYSTAL, "", glm::vec3(0), false, false},
    {BlockId::STARFLOWER, "", glm::vec3(0), false, false},
    {BlockId::CLOUD_BLOOM, "", glm::vec3(0), false, false},
    {BlockId::GLOWSHROOM, "", glm::vec3(0), false, false},
#define ARCH_FAMILY(prefix, label, color) \
    {BlockId::prefix##_SLAB_BOTTOM, label " Slab", color, true, true, RenderShape::Slab, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_SLAB_TOP, label " Slab", color, true, true, RenderShape::Slab, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_BOTTOM_NORTH, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_BOTTOM_EAST, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_BOTTOM_SOUTH, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_BOTTOM_WEST, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_TOP_NORTH, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_TOP_EAST, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_TOP_SOUTH, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}, \
    {BlockId::prefix##_STAIRS_TOP_WEST, label " Stairs", color, true, true, RenderShape::Stair, RenderLayer::Opaque, 1.0f}
    ARCH_FAMILY(PLANKS, "Planks", glm::vec3(.70f, .55f, .30f)),
    ARCH_FAMILY(COBBLESTONE, "Cobblestone", glm::vec3(.43f)),
    ARCH_FAMILY(TERRACOTTA, "Terracotta", glm::vec3(.60f, .30f, .20f)),
    {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
    {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
#undef ARCH_FAMILY
    {BlockId::EMERALD_ORE, "Emerald Ore", glm::vec3(.18f,.74f,.42f), true, false},
    {BlockId::DEEPSLATE_EMERALD_ORE, "Deepslate Emerald Ore", glm::vec3(.16f,.58f,.36f), true, false},
    {BlockId::COMPOSTER, "Composter", glm::vec3(.48f,.31f,.15f), true, false},
    {BlockId::FLETCHING_TABLE, "Fletching Table", glm::vec3(.66f,.55f,.35f), true, false},
    {BlockId::LOOM, "Loom", glm::vec3(.67f,.57f,.41f), true, false},
    {BlockId::CAULDRON, "Cauldron", glm::vec3(.26f,.27f,.28f), true, false},
    {BlockId::BLAST_FURNACE, "Blast Furnace", glm::vec3(.31f,.32f,.33f), true, false},
    {BlockId::SMITHING_TABLE, "Smithing Table", glm::vec3(.25f,.34f,.35f), true, false},
    {BlockId::GRINDSTONE, "Grindstone", glm::vec3(.49f,.48f,.44f), true, false},
    {BlockId::DRIPSTONE_BLOCK, "Dripstone Block", glm::vec3(.48f,.34f,.23f), true, false},
    {BlockId::POINTED_DRIPSTONE_UP, "Pointed Dripstone Up", glm::vec3(.52f,.37f,.25f), true, true,
     RenderShape::Spike, RenderLayer::Opaque, 1.0f},
    {BlockId::POINTED_DRIPSTONE_DOWN, "Pointed Dripstone Down", glm::vec3(.52f,.37f,.25f), true, true,
     RenderShape::Spike, RenderLayer::Opaque, 1.0f},
    {BlockId::CALCITE, "Calcite", glm::vec3(.82f,.82f,.76f), true, false},
    {BlockId::HANGING_ROOTS, "Hanging Roots", glm::vec3(.39f,.27f,.16f), false, true,
     RenderShape::CeilingCross, RenderLayer::Cutout, 1.0f},
    {BlockId::GLOW_FERN, "Glow Fern", glm::vec3(.30f,.76f,.52f), false, true,
     RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::RESONANT_CRYSTAL, "Resonant Crystal", glm::vec3(.35f,.72f,.92f), false, true,
     RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::SULFUR_CRUST, "Sulfur Crust", glm::vec3(.78f,.69f,.18f), true, false},
    {BlockId::STONE_BRICKS, "Stone Bricks", glm::vec3(0.502f,0.518f,0.518f), true, false},
    {BlockId::MOSSY_STONE_BRICKS, "Mossy Stone Bricks", glm::vec3(0.431f,0.514f,0.412f), true, false},
    {BlockId::CRACKED_STONE_BRICKS, "Cracked Stone Bricks", glm::vec3(0.471f,0.486f,0.486f), true, false},
    {BlockId::CHISELED_STONE_BRICKS, "Chiseled Stone Bricks", glm::vec3(0.502f,0.518f,0.518f), true, false},
    {BlockId::BRICKS, "Bricks", glm::vec3(0.682f,0.357f,0.263f), true, false},
    {BlockId::POLISHED_GRANITE, "Polished Granite", glm::vec3(0.557f,0.357f,0.302f), true, false},
    {BlockId::POLISHED_BASALT, "Polished Basalt", glm::vec3(0.224f,0.235f,0.251f), true, false},
    {BlockId::POLISHED_LIMESTONE, "Polished Limestone", glm::vec3(0.722f,0.710f,0.639f), true, false},
    {BlockId::POLISHED_TUFF, "Polished Tuff", glm::vec3(0.357f,0.408f,0.376f), true, false},
    {BlockId::DEEPSLATE_BRICKS, "Deepslate Bricks", glm::vec3(0.227f,0.251f,0.286f), true, false},
    {BlockId::SANDSTONE, "Sandstone", glm::vec3(0.827f,0.725f,0.510f), true, false},
    {BlockId::CUT_SANDSTONE, "Cut Sandstone", glm::vec3(0.827f,0.725f,0.510f), true, false},
    {BlockId::SMOOTH_SANDSTONE, "Smooth Sandstone", glm::vec3(0.859f,0.773f,0.584f), true, false},
    {BlockId::RED_WOOL, "Red Wool", glm::vec3(0.725f,0.208f,0.188f), true, false},
    {BlockId::YELLOW_WOOL, "Yellow Wool", glm::vec3(0.882f,0.722f,0.133f), true, false},
    {BlockId::BLUE_WOOL, "Blue Wool", glm::vec3(0.227f,0.443f,0.753f), true, false},
    {BlockId::GREEN_WOOL, "Green Wool", glm::vec3(0.298f,0.514f,0.216f), true, false},
    {BlockId::BLACK_WOOL, "Black Wool", glm::vec3(0.173f,0.176f,0.192f), true, false},

    {BlockId::ROOTED_DIRT, "Rooted Dirt", glm::vec3(0.510f,0.369f,0.255f), true, false},
    {BlockId::LEAF_LITTER_SOIL, "Leaf Litter Soil", glm::vec3(0.592f,0.408f,0.204f), true, false},
    {BlockId::PEAT, "Peat", glm::vec3(0.298f,0.259f,0.188f), true, false},
    {BlockId::SILT, "Silt", glm::vec3(0.569f,0.522f,0.376f), true, false},
    {BlockId::DRY_GRASS_BLOCK, "Dry Grass Block", glm::vec3(0.675f,0.620f,0.306f), true, false},
    {BlockId::PERMAFROST, "Permafrost", glm::vec3(0.525f,0.545f,0.565f), true, false},
    {BlockId::BLUE_ICE, "Blue Ice", glm::vec3(0.337f,0.604f,0.843f), true, false},
    {BlockId::SHALE, "Shale", glm::vec3(0.412f,0.439f,0.475f), true, false},
    {BlockId::RED_SANDSTONE, "Red Sandstone", glm::vec3(0.710f,0.416f,0.239f), true, false},
    {BlockId::OCHRE_TERRACOTTA, "Ochre Terracotta", glm::vec3(0.722f,0.533f,0.239f), true, false},
    {BlockId::WHITE_TERRACOTTA, "White Terracotta", glm::vec3(0.827f,0.741f,0.627f), true, false},
    {BlockId::VOLCANIC_ASH, "Volcanic Ash", glm::vec3(0.420f,0.420f,0.412f), true, false},
    {BlockId::CORAL_ROCK, "Coral Rock", glm::vec3(0.765f,0.561f,0.494f), true, false},
    {BlockId::FERN, "Fern", glm::vec3(0.314f,0.573f,0.271f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::DEAD_BUSH, "Dead Bush", glm::vec3(0.620f,0.439f,0.235f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::DRY_GRASS, "Dry Grass", glm::vec3(0.714f,0.663f,0.337f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::BROWN_MUSHROOM, "Brown Mushroom", glm::vec3(0.569f,0.408f,0.278f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::RED_MUSHROOM, "Red Mushroom", glm::vec3(0.796f,0.275f,0.212f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::LAVENDER, "Lavender", glm::vec3(0.655f,0.490f,0.788f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::BELLFLOWER, "Bellflower", glm::vec3(0.906f,0.910f,0.867f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::ALPINE_FLOWER, "Alpine Flower", glm::vec3(0.663f,0.773f,0.878f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::TROPICAL_FLOWER, "Tropical Flower", glm::vec3(0.906f,0.525f,0.302f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::CATTAIL, "Cattail", glm::vec3(0.529f,0.361f,0.188f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::BEACH_GRASS, "Beach Grass", glm::vec3(0.624f,0.686f,0.384f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::ANDESITE, "Andesite", glm::vec3(0.486f,0.502f,0.475f), true, false},
    {BlockId::DIORITE, "Diorite", glm::vec3(0.780f,0.776f,0.725f), true, false},
    {BlockId::GNEISS, "Gneiss", glm::vec3(0.486f,0.455f,0.502f), true, false},
    {BlockId::MARBLE, "Marble", glm::vec3(0.859f,0.847f,0.784f), true, false},
    {BlockId::LATERITE, "Laterite", glm::vec3(0.663f,0.333f,0.192f), true, false},
    {BlockId::RED_CLAY, "Red Clay", glm::vec3(0.698f,0.408f,0.306f), true, false},
    {BlockId::CRACKED_MUD, "Cracked Mud", glm::vec3(0.518f,0.463f,0.329f), true, false},
    {BlockId::SALT_CRUST, "Salt Crust", glm::vec3(0.882f,0.867f,0.792f), true, false},
    {BlockId::CLOVER, "Clover", glm::vec3(0.345f,0.604f,0.263f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::HEATHER, "Heather", glm::vec3(0.725f,0.482f,0.682f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::WILD_MINT, "Wild Mint", glm::vec3(0.314f,0.620f,0.514f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::NETTLE, "Nettle", glm::vec3(0.341f,0.494f,0.224f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::DESERT_FLOWER, "Desert Flower", glm::vec3(0.922f,0.635f,0.298f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::SMALL_CACTUS, "Small Cactus", glm::vec3(0.361f,0.573f,0.286f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::REED_FLOWER, "Reed Flower", glm::vec3(0.757f,0.690f,0.545f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::TUNDRA_MOSS, "Tundra Moss", glm::vec3(0.573f,0.627f,0.420f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::FALLEN_TWIGS, "Fallen Twigs", glm::vec3(0.541f,0.400f,0.271f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::JUNGLE_FERN, "Jungle Fern", glm::vec3(0.161f,0.541f,0.306f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::CAVE_MOSS, "Cave Moss", glm::vec3(0.263f,0.439f,0.282f), true, false},
    {BlockId::WET_LIMESTONE, "Wet Limestone", glm::vec3(0.537f,0.620f,0.592f), true, false},
    {BlockId::GYPSUM, "Gypsum", glm::vec3(0.859f,0.816f,0.706f), true, false},
    {BlockId::AMETHYST_BLOCK, "Amethyst Block", glm::vec3(0.580f,0.431f,0.714f), true, false},
    {BlockId::QUARTZ_BLOCK, "Quartz Block", glm::vec3(0.863f,0.820f,0.776f), true, false},
    {BlockId::IRON_STAINED_ROCK, "Iron Stained Rock", glm::vec3(0.588f,0.424f,0.302f), true, false},
    {BlockId::SULFUR_ROCK, "Sulfur Rock", glm::vec3(0.698f,0.616f,0.247f), true, false},
    {BlockId::AMETHYST_CLUSTER, "Amethyst Cluster", glm::vec3(0.678f,0.502f,0.831f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::QUARTZ_CLUSTER, "Quartz Cluster", glm::vec3(0.882f,0.827f,0.749f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::CAVE_GLOWSHROOM, "Cave Glowshroom", glm::vec3(0.451f,0.784f,0.643f), false, true, RenderShape::Cross, RenderLayer::Cutout, 1.0f},
    {BlockId::MOONSTONE, "", glm::vec3(0), false, false},
    {BlockId::SKYSTONE, "", glm::vec3(0), false, false},
    {BlockId::AETHER_MOSS, "", glm::vec3(0), false, false},
    {BlockId::GLIMMER_SILT, "", glm::vec3(0), false, false},
    {BlockId::STAR_CRYSTAL_ORE, "", glm::vec3(0), false, false},
    {BlockId::SKYROOT_PLANKS, "", glm::vec3(0), false, false},
    {BlockId::CLOUDSTONE_BRICKS, "", glm::vec3(0), false, false},
    {BlockId::SUNSTONE_BRICKS, "", glm::vec3(0), false, false},
    {BlockId::MOONSTONE_BRICKS, "", glm::vec3(0), false, false},
    {BlockId::STAR_CRYSTAL_LAMP, "", glm::vec3(0), false, false},
    {BlockId::SKY_FERN, "", glm::vec3(0), false, false},
    {BlockId::DAWN_BELL, "", glm::vec3(0), false, false},
    {BlockId::MOONFLOWER, "", glm::vec3(0), false, false},
    {BlockId::GLIMMER_REED, "", glm::vec3(0), false, false},
    {BlockId::CLOUDBERRY_BUSH, "", glm::vec3(0), false, false},
    {BlockId::HANGING_CLOUD_VINE, "", glm::vec3(0), false, false},
    {BlockId::BARREL, "Barrel", glm::vec3(.55f,.44f,.32f), true, false},
    {BlockId::LECTERN, "Lectern", glm::vec3(.55f,.44f,.32f), true, false},
    {BlockId::CARTOGRAPHY_TABLE, "Cartography Table", glm::vec3(.55f,.44f,.32f), true, false},
    {BlockId::BREWING_STAND, "Brewing Stand", glm::vec3(.55f,.44f,.32f), true, false},
    {BlockId::SMOKER, "Smoker", glm::vec3(.55f,.44f,.32f), true, false},
    {BlockId::STONECUTTER, "Stonecutter", glm::vec3(.55f,.44f,.32f), true, false},

    {BlockId::BIRCH_PLANKS, "Birch Planks", glm::vec3(.82f,.75f,.52f), true, false},
    {BlockId::SPRUCE_PLANKS, "Spruce Planks", glm::vec3(.42f,.29f,.17f), true, false},
    {BlockId::JUNGLE_PLANKS, "Jungle Planks", glm::vec3(.68f,.46f,.33f), true, false},
    {BlockId::ACACIA_PLANKS, "Acacia Planks", glm::vec3(.75f,.39f,.22f), true, false},
    }};
    constexpr const char* names[] = {"Oak", "Birch", "Spruce", "Jungle", "Acacia", "", "Iron", "Crimson", "Warped"};
    for (uint16_t raw = static_cast<uint16_t>(BlockId::DOOR_FIRST);
         raw < static_cast<uint16_t>(BlockId::COUNT); ++raw) {
        const BlockId id = static_cast<BlockId>(raw);
        if(Plugins::heavenBlockSlot(id))continue;
        DoorState door; ButtonState button;
        if (decodeDoor(id, door)) {
            table[raw] = {id, std::string(names[static_cast<uint8_t>(door.material)]) +
                " Door State " + std::to_string(raw), glm::vec3(.7f), true, true,
                RenderShape::Door, RenderLayer::Cutout};
        } else if (decodeButton(id, button)) {
            const std::string name = button.material == DoorMaterial::Iron ? "Stone" :
                names[static_cast<uint8_t>(button.material)];
            table[raw] = {id, name + " Button State " + std::to_string(raw),
                glm::vec3(.7f), false, true, RenderShape::Button};
        }
    }
#define NETHER_PROPERTIES(id,key,label,r,g,b,kind,light) \
    table[static_cast<size_t>(BlockId::id)] = {BlockId::id, label, glm::vec3(r,g,b), RenderShape::kind == RenderShape::Cube, RenderShape::kind != RenderShape::Cube, RenderShape::kind, RenderShape::kind == RenderShape::Cube ? RenderLayer::Opaque : RenderLayer::Cutout};
    MC_NETHER_BLOCKS(NETHER_PROPERTIES)
#undef NETHER_PROPERTIES
    for(uint16_t raw=static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST);raw<static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_1);++raw) {
        ArchitecturalBlockState state;decodeArchitecturalBlock(static_cast<BlockId>(raw),state);
        const auto& full=table[static_cast<size_t>(architecturalBaseBlock(state.material))];
        table[raw]={static_cast<BlockId>(raw),full.name+(state.shape==RenderShape::Slab?" Slab State ":" Stairs State ")+std::to_string(raw),full.color,true,true,state.shape,RenderLayer::Opaque};
    }
    for(uint16_t raw=static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_1);raw<=static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_4);++raw) {
        table[raw]=table[static_cast<size_t>(BlockId::RESPAWN_ANCHOR)];table[raw].id=static_cast<BlockId>(raw);table[raw].name+=" Charge "+std::to_string(raw-static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_1)+1);
    }
    for(uint16_t raw=static_cast<uint16_t>(BlockId::NETHER_WART_CROP_0);raw<=static_cast<uint16_t>(BlockId::NETHER_WART_CROP_2);++raw) {
        table[raw]=table[static_cast<size_t>(BlockId::NETHER_WART)];table[raw].id=static_cast<BlockId>(raw);table[raw].name+=" Stage "+std::to_string(raw-static_cast<uint16_t>(BlockId::NETHER_WART_CROP_0));
    }
    for (BlockId portal : {BlockId::NETHER_PORTAL_X, BlockId::NETHER_PORTAL_Z}) {
        auto& p = table[static_cast<size_t>(portal)];
        p.solid=false;p.transparent=true;p.layer=RenderLayer::Translucent;p.alpha=.65f;
    }
    table[static_cast<size_t>(BlockId::LAPIS_ORE)] = {BlockId::LAPIS_ORE, "Lapis Ore", glm::vec3(0.42f,0.46f,0.62f), true, false, RenderShape::Cube};
    table[static_cast<size_t>(BlockId::DEEPSLATE_LAPIS_ORE)] = {BlockId::DEEPSLATE_LAPIS_ORE, "Deepslate Lapis Ore", glm::vec3(0.23f,0.25f,0.38f), true, false, RenderShape::Cube};
    table[static_cast<size_t>(BlockId::BOOKSHELF)] = {BlockId::BOOKSHELF, "Bookshelf", glm::vec3(0.55f,0.4f,0.22f), true, false, RenderShape::Cube};
    table[static_cast<size_t>(BlockId::IRON_BLOCK)] = {BlockId::IRON_BLOCK, "Iron Block", glm::vec3(0.8f,0.82f,0.84f), true, false, RenderShape::Cube};
    table[static_cast<size_t>(BlockId::ENCHANTING_TABLE)] = {BlockId::ENCHANTING_TABLE, "Enchanting Table", glm::vec3(0.22f,0.12f,0.27f), true, false, RenderShape::Boxes};
    table[static_cast<size_t>(BlockId::ANVIL)] = {BlockId::ANVIL, "Anvil", glm::vec3(0.33f,0.34f,0.36f), true, false, RenderShape::Boxes};
    table[static_cast<size_t>(BlockId::CHIPPED_ANVIL)] = {BlockId::CHIPPED_ANVIL, "Chipped Anvil", glm::vec3(0.3f,0.31f,0.33f), true, false, RenderShape::Boxes};
    table[static_cast<size_t>(BlockId::DAMAGED_ANVIL)] = {BlockId::DAMAGED_ANVIL, "Damaged Anvil", glm::vec3(0.27f,0.28f,0.3f), true, false, RenderShape::Boxes};
    table[static_cast<size_t>(BlockId::FROSTED_ICE)] = {BlockId::FROSTED_ICE, "Frosted Ice", glm::vec3(0.5f,0.7f,0.9f), true, false, RenderShape::Cube};
    for (unsigned i = 0; i < 3; ++i) {
        const auto raw = static_cast<uint16_t>(BlockId::ANVIL_EAST) + i;
        table[raw] = table[static_cast<size_t>(BlockId::ANVIL) + i]; table[raw].id = static_cast<BlockId>(raw); table[raw].name += " East";
    }
    table[static_cast<size_t>(BlockId::FROSTED_ICE)] = table[static_cast<size_t>(BlockId::ICE)];
    table[static_cast<size_t>(BlockId::FROSTED_ICE)].id = BlockId::FROSTED_ICE;
    table[static_cast<size_t>(BlockId::FROSTED_ICE)].name = "Frosted Ice";
    table[static_cast<size_t>(BlockId::GRINDSTONE)].shape = RenderShape::Boxes;
    for (uint16_t raw = static_cast<uint16_t>(BlockId::GRINDSTONE_STATE_FIRST); raw <= static_cast<uint16_t>(BlockId::GRINDSTONE_STATE_LAST); ++raw) {
        table[raw] = table[static_cast<size_t>(BlockId::GRINDSTONE)]; table[raw].id = static_cast<BlockId>(raw);
        table[raw].name += " State " + std::to_string(raw);
    }
    for(unsigned raw=unsigned(BlockId::REDSTONE_FIRST);raw<=unsigned(BlockId::REDSTONE_LAST);++raw) {
        const auto id=static_cast<BlockId>(raw);const auto state=Redstone::blockState(id);
        const bool thin=state && Redstone::thin(state->kind);
        const bool boxes=thin || (state && state->kind==Redstone::Kind::Piston) || Redstone::pistonHead(Redstone::nativeSlot(id));
        std::string name;
        if(state) {
            constexpr const char* names[]={"Redstone Dust","Lever","Redstone Torch","Redstone Repeater","Redstone Comparator","Observer","Piston","Redstone Lamp","Redstone Block"};
            name=names[unsigned(state->kind)];
        } else name=Redstone::ore(Redstone::nativeSlot(id))?"Redstone Ore":"Piston Head";
        table[raw]={id,name+" State "+std::to_string(raw),glm::vec3(.6f,.18f,.12f),!thin || (state && (state->kind==Redstone::Kind::Repeater || state->kind==Redstone::Kind::Comparator)),thin,boxes?RenderShape::Boxes:RenderShape::Cube,thin?RenderLayer::Cutout:RenderLayer::Opaque};
    }
    for (unsigned raw = unsigned(BlockId::WALL_TORCH_NORTH); raw <= unsigned(BlockId::QUARTZ_CLUSTER_WEST); ++raw) {
        table[raw] = table[unsigned(decorationBase(BlockId(raw)))];
        table[raw].id = BlockId(raw);
        table[raw].name += " State " + std::to_string(raw);
    }
    return table;
}();

bool isFarmland(BlockId id) {
    return id == BlockId::FARMLAND ||
           (id >= BlockId::FARMLAND_1 && id <= BlockId::FARMLAND_7);
}

uint8_t farmlandMoisture(BlockId id) {
    if (id == BlockId::FARMLAND) return 0;
    if (id >= BlockId::FARMLAND_1 && id <= BlockId::FARMLAND_7)
        return static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::FARMLAND_1) + 1;
    return 0;
}

BlockId farmlandForMoisture(uint8_t moisture) {
    if (moisture == 0) return BlockId::FARMLAND;
    moisture = std::min<uint8_t>(moisture, 7);
    return static_cast<BlockId>(static_cast<uint16_t>(BlockId::FARMLAND_1) + moisture - 1);
}

bool isSapling(BlockId id) {
    return id >= BlockId::OAK_SAPLING && id <= BlockId::ACACIA_SAPLING;
}

bool isBed(BlockId id) {
    return id == BlockId::WHITE_BED ||
           (id >= BlockId::WHITE_BED_FOOT_EAST &&
            id <= BlockId::WHITE_BED_HEAD_WEST);
}

bool isVillagerWorkstation(BlockId id) {
    return (id >= BlockId::COMPOSTER && id <= BlockId::GRINDSTONE) ||
           (id >= BlockId::BARREL && id <= BlockId::STONECUTTER);
}

bool decodeBed(BlockId id, BedPart& part, BedDirection& direction) {
    switch (id) {
        case BlockId::WHITE_BED:
            part = BedPart::Foot; direction = BedDirection::North; return true;
        case BlockId::WHITE_BED_FOOT_EAST:
            part = BedPart::Foot; direction = BedDirection::East; return true;
        case BlockId::WHITE_BED_FOOT_SOUTH:
            part = BedPart::Foot; direction = BedDirection::South; return true;
        case BlockId::WHITE_BED_FOOT_WEST:
            part = BedPart::Foot; direction = BedDirection::West; return true;
        case BlockId::WHITE_BED_HEAD_NORTH:
            part = BedPart::Head; direction = BedDirection::North; return true;
        case BlockId::WHITE_BED_HEAD_EAST:
            part = BedPart::Head; direction = BedDirection::East; return true;
        case BlockId::WHITE_BED_HEAD_SOUTH:
            part = BedPart::Head; direction = BedDirection::South; return true;
        case BlockId::WHITE_BED_HEAD_WEST:
            part = BedPart::Head; direction = BedDirection::West; return true;
        default: return false;
    }
}

BlockId bedBlock(BedPart part, BedDirection direction) {
    if (part == BedPart::Foot) {
        switch (direction) {
            case BedDirection::North: return BlockId::WHITE_BED;
            case BedDirection::East: return BlockId::WHITE_BED_FOOT_EAST;
            case BedDirection::South: return BlockId::WHITE_BED_FOOT_SOUTH;
            case BedDirection::West: return BlockId::WHITE_BED_FOOT_WEST;
        }
    }
    switch (direction) {
        case BedDirection::North: return BlockId::WHITE_BED_HEAD_NORTH;
        case BedDirection::East: return BlockId::WHITE_BED_HEAD_EAST;
        case BedDirection::South: return BlockId::WHITE_BED_HEAD_SOUTH;
        case BedDirection::West: return BlockId::WHITE_BED_HEAD_WEST;
    }
    return BlockId::WHITE_BED_HEAD_NORTH;
}

glm::ivec3 bedDirectionOffset(BedDirection direction) {
    switch (direction) {
        case BedDirection::North: return {0, 0, -1};
        case BedDirection::East: return {1, 0, 0};
        case BedDirection::South: return {0, 0, 1};
        case BedDirection::West: return {-1, 0, 0};
    }
    return {0, 0, -1};
}

BedDirection bedDirectionFromHorizontal(const glm::vec2& direction) {
    if (std::abs(direction.x) > std::abs(direction.y))
        return direction.x >= 0.0f ? BedDirection::East : BedDirection::West;
    return direction.y >= 0.0f ? BedDirection::South : BedDirection::North;
}

glm::ivec3 bedPartnerOffset(BlockId id) {
    BedPart part = BedPart::Foot;
    BedDirection direction = BedDirection::North;
    if (!decodeBed(id, part, direction)) return {0, 0, 0};
    const glm::ivec3 towardHead = bedDirectionOffset(direction);
    return part == BedPart::Foot ? towardHead : -towardHead;
}

namespace {
constexpr uint8_t ARCHITECTURAL_FIRST =
    static_cast<uint16_t>(BlockId::PLANKS_SLAB_BOTTOM);
constexpr uint8_t ARCHITECTURAL_STRIDE = 10;
}

bool decodeArchitecturalBlock(BlockId id, ArchitecturalBlockState& state, const Plugins::ContentState& registry) {
    state.family=0;
    if(const auto* b=Plugins::pluginBlock(id, registry);b&&static_cast<uint16_t>(id)>=Plugins::FIRST_CONTENT_ID) {
        if(b->familyKind!=MC_SLAB_FAMILY&&b->familyKind!=MC_STAIR_FAMILY)return false;
        state.family=b->family;state.shape=b->familyKind==MC_SLAB_FAMILY?RenderShape::Slab:RenderShape::Stair;
        state.half=(b->familyKind==MC_SLAB_FAMILY?b->stateIndex:b->stateIndex/4)?BlockHalf::Top:BlockHalf::Bottom;
        state.direction=static_cast<BedDirection>(b->familyKind==MC_SLAB_FAMILY?0:b->stateIndex%4);return true;
    }
    const uint16_t raw = static_cast<uint16_t>(id);
    const bool native=raw>=static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST)&&raw<static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_1);
    if(!native&&(raw<ARCHITECTURAL_FIRST||raw>=ARCHITECTURAL_FIRST+ARCHITECTURAL_STRIDE*5))return false;
    const uint16_t offset=native?raw-static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST):raw-ARCHITECTURAL_FIRST;
    const uint8_t material=static_cast<uint8_t>(offset/ARCHITECTURAL_STRIDE+(native?5:0));
    const uint8_t local=static_cast<uint8_t>(offset%ARCHITECTURAL_STRIDE);
    state.material=static_cast<ArchitecturalMaterial>(material);
    if (local < 2) {
        state.shape = RenderShape::Slab;
        state.half = local == 0 ? BlockHalf::Bottom : BlockHalf::Top;
        state.direction = BedDirection::North;
    } else {
        state.shape = RenderShape::Stair;
        state.half = local < 6 ? BlockHalf::Bottom : BlockHalf::Top;
        state.direction = static_cast<BedDirection>((local - 2) % 4);
    }
    return true;
}

BlockId slabBlock(ArchitecturalMaterial material, BlockHalf half) {
    const uint16_t index=static_cast<uint8_t>(material);
    const uint16_t raw = (index>=5?static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST):ARCHITECTURAL_FIRST) +
        (index>=5?index-5:index) * ARCHITECTURAL_STRIDE +
        (half == BlockHalf::Top ? 1 : 0);
    return static_cast<BlockId>(raw);
}

BlockId stairBlock(ArchitecturalMaterial material, BlockHalf half,
                   BedDirection direction) {
    const uint16_t index=static_cast<uint8_t>(material);
    const uint16_t raw = (index>=5?static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST):ARCHITECTURAL_FIRST) +
        (index>=5?index-5:index) * ARCHITECTURAL_STRIDE + 2 +
        (half == BlockHalf::Top ? 4 : 0) + static_cast<uint8_t>(direction);
    return static_cast<BlockId>(raw);
}

BlockId architecturalBaseBlock(ArchitecturalMaterial material) {
    switch (material) {
        case ArchitecturalMaterial::Planks: return BlockId::PLANKS;
        case ArchitecturalMaterial::Cobblestone: return BlockId::COBBLESTONE;
        case ArchitecturalMaterial::Terracotta: return BlockId::TERRACOTTA;
        case ArchitecturalMaterial::Sunstone: return BlockId::SUNSTONE;
        case ArchitecturalMaterial::Cloudstone: return BlockId::CLOUDSTONE;
        case ArchitecturalMaterial::Crimson:return BlockId::CRIMSON_PLANKS;
        case ArchitecturalMaterial::Warped:return BlockId::WARPED_PLANKS;
        case ArchitecturalMaterial::NetherBricks:return BlockId::NETHER_BRICKS;
        case ArchitecturalMaterial::Blackstone:return BlockId::BLACKSTONE_BRICKS;
        default: return BlockId::PLANKS;
    }
}

BlockCollisionBoxes blockCollisionBoxes(BlockId id, const Plugins::ContentState& registry) {
    if(Redstone::native(id)) {
        if(const auto s=Redstone::blockState(id)) {
            if(s->kind==Redstone::Kind::Dust || s->kind==Redstone::Kind::Lever || s->kind==Redstone::Kind::Torch)return {};
            if(s->kind==Redstone::Kind::Repeater || s->kind==Redstone::Kind::Comparator) {BlockCollisionBoxes boxes;boxes.count=1;boxes.boxes[0]={{0,0,0},{1,.125f,1}};return boxes;}
        }
        return Redstone::geometry(id);
    }
    BlockCollisionBoxes result;
    if(const auto* b=Plugins::pluginBlock(id, registry))if(b->collision)return *b->collision;
    const BlockProperties& props = getBlockProps(id, registry);
    if (id == BlockId::ENCHANTING_TABLE) {
        result.count = 1; result.boxes[0] = {{0, 0, 0}, {1, .75f, 1}}; return result;
    }
    if (isAnvil(id)) {
        result.count = 3;
        result.boxes[0] = {{.125f, 0, .125f}, {.875f, .25f, .875f}};
        result.boxes[1] = {{.25f, .25f, .1875f}, {.75f, .625f, .8125f}};
        result.boxes[2] = {{0, .625f, .1875f}, {1, 1, .8125f}};
        if (id >= BlockId::ANVIL_EAST) for (unsigned i = 0; i < result.count; ++i) {
            std::swap(result.boxes[i].min.x, result.boxes[i].min.z);
            std::swap(result.boxes[i].max.x, result.boxes[i].max.z);
        }
        return result;
    }
    if (isGrindstone(id)) {
        const auto state = grindstoneState(id);
        result.count = 3;
        result.boxes[0] = {{.125f, .25f, .375f}, {.875f, 1, .625f}};
        result.boxes[1] = {{.125f, 0, .375f}, {.25f, .5f, .625f}};
        result.boxes[2] = {{.75f, 0, .375f}, {.875f, .5f, .625f}};
        for (unsigned i = 0; i < result.count; ++i) {
            auto& box = result.boxes[i];
            if (state / 4 == 2) { const float low = 1 - box.max.y; box.max.y = 1 - box.min.y; box.min.y = low; }
            if (state / 4 == 1) { std::swap(box.min.y, box.min.z); std::swap(box.max.y, box.max.z); }
            for (unsigned turn = 0; turn < state % 4; ++turn) {
                const float low = 1 - box.max.z, high = 1 - box.min.z;
                box.min.z = box.min.x; box.max.z = box.max.x; box.min.x = low; box.max.x = high;
            }
        }
        return result;
    }
    DoorState door;
    if (decodeDoor(id, door, registry)) {
        auto facing = static_cast<uint8_t>(door.direction);
        if (door.open) facing = (facing + (door.rightHinge ? 1 : 3)) % 4;
        constexpr float thickness = 3.0f / 16.0f;
        result.count = 1;
        auto& box = result.boxes[0];
        switch (static_cast<BedDirection>(facing)) {
            case BedDirection::North: box.max.z = thickness; break;
            case BedDirection::East: box.min.x = 1-thickness; break;
            case BedDirection::South: box.min.z = 1-thickness; break;
            case BedDirection::West: box.max.x = thickness; break;
        }
        return result;
    }
    if (!props.solid) return result;
    if (id == BlockId::POINTED_DRIPSTONE_UP ||
        id == BlockId::POINTED_DRIPSTONE_DOWN) {
        result.count = 1;
        result.boxes[0] = {{.25f, 0.0f, .25f}, {.75f, 1.0f, .75f}};
        return result;
    }
    ArchitecturalBlockState state;
    if (decodeArchitecturalBlock(id, state, registry)) {
        if (state.shape == RenderShape::Slab) {
            result.count = 1;
            result.boxes[0] = state.half == BlockHalf::Bottom
                ? BlockCollisionBox{{0, 0, 0}, {1, .5f, 1}}
                : BlockCollisionBox{{0, .5f, 0}, {1, 1, 1}};
            return result;
        }
        result.count = 2;
        result.boxes[0] = state.half == BlockHalf::Bottom
            ? BlockCollisionBox{{0, 0, 0}, {1, .5f, 1}}
            : BlockCollisionBox{{0, .5f, 0}, {1, 1, 1}};
        glm::vec3 min(0.0f), max(1.0f);
        if (state.half == BlockHalf::Bottom) min.y = .5f;
        else max.y = .5f;
        switch (state.direction) {
            case BedDirection::North: max.z = .5f; break;
            case BedDirection::East: min.x = .5f; break;
            case BedDirection::South: min.z = .5f; break;
            case BedDirection::West: max.x = .5f; break;
        }
        result.boxes[1] = {min, max};
        return result;
    }
    result.count = 1;
    const float height = isBed(id) ? 9.0f / 16.0f : 1.0f;
    result.boxes[0] = {{0, 0, 0}, {1, height, 1}};
    return result;
}

float blockCollisionHeight(BlockId id, const Plugins::ContentState& registry) {
    const BlockCollisionBoxes boxes = blockCollisionBoxes(id, registry);
    float height = 0.0f;
    for (uint8_t i = 0; i < boxes.count; ++i)
        height = std::max(height, boxes.boxes[i].max.y);
    return height;
}

bool pointInsideBlockCollision(BlockId id, float localY, const Plugins::ContentState& registry) {
    const BlockCollisionBoxes boxes = blockCollisionBoxes(id, registry);
    for (uint8_t i = 0; i < boxes.count; ++i)
        if (localY >= boxes.boxes[i].min.y &&
            localY <= boxes.boxes[i].max.y) return true;
    return false;
}

bool pointInsideBlockCollision(BlockId id, const glm::vec3& localPosition, const Plugins::ContentState& registry) {
    const BlockCollisionBoxes boxes = blockCollisionBoxes(id, registry);
    for (uint8_t i = 0; i < boxes.count; ++i) {
        const BlockCollisionBox& box = boxes.boxes[i];
        if (localPosition.x >= box.min.x && localPosition.x <= box.max.x &&
            localPosition.y >= box.min.y && localPosition.y <= box.max.y &&
            localPosition.z >= box.min.z && localPosition.z <= box.max.z)
            return true;
    }
    return false;
}

bool isWater(BlockId id) {
    return id == BlockId::WATER ||
           (id >= BlockId::FLOWING_WATER_1 && id <= BlockId::FLOWING_WATER_7) ||
           id == BlockId::FALLING_WATER;
}

bool isLava(BlockId id) {
    return id == BlockId::LAVA ||
           (id >= BlockId::FLOWING_LAVA_1 && id <= BlockId::FLOWING_LAVA_7) ||
           id == BlockId::FALLING_LAVA;
}

uint8_t getLightEmission(BlockId id, const Plugins::ContentState& registry) {
    if(const auto s=Redstone::blockState(id)) {
        if(s->kind==Redstone::Kind::Torch)return s->power?7:0;
        if(s->kind==Redstone::Kind::Lamp)return s->power?15:0;
    }
    if(Redstone::native(id)&&Redstone::ore(Redstone::nativeSlot(id))&&unsigned(Redstone::nativeSlot(id))>=unsigned(Redstone::NativeBlock::REDSTONE_ORE_LIT))return 9;
    if(respawnAnchorCharge(id)>0)return static_cast<uint8_t>(respawnAnchorCharge(id)*4-1);
    switch(id) {
#define NETHER_LIGHT(id,key,label,r,g,b,shape,light) case BlockId::id: return light;
        MC_NETHER_BLOCKS(NETHER_LIGHT)
#undef NETHER_LIGHT
        default: break;
    }
    if (const auto* block = Plugins::pluginBlock(id, registry)) return block->emission;
    if (isTorch(id)) return 14;
    if (id == BlockId::GLOW_FERN) return 4;
    if (id == BlockId::CAVE_GLOWSHROOM) return 5;
    if (id == BlockId::RESONANT_CRYSTAL) return 8;
    return id == BlockId::FIRE || isLava(id) ? 15 : 0;
}

uint32_t blockSemanticTags(BlockId id, const Plugins::ContentState& registry) {
    if(const auto* b=Plugins::blockBehavior(id, registry))if(b->fields&MC_BLOCK_TAGS)return b->tags;
    uint32_t tags=0;
    if(id==BlockId::LEAVES||id==BlockId::BIRCH_LEAVES||id==BlockId::SPRUCE_LEAVES||id==BlockId::JUNGLE_LEAVES||id==BlockId::ACACIA_LEAVES)tags|=MC_TAG_LEAVES;
    if(id==BlockId::GRASS||id==BlockId::DIRT||id==BlockId::PODZOL||id==BlockId::MOSS||id==BlockId::COARSE_DIRT||id==BlockId::ROOTED_DIRT||id==BlockId::LEAF_LITTER_SOIL||id==BlockId::PEAT||id==BlockId::MUD||id==BlockId::SILT||id==BlockId::LATERITE||id==BlockId::RED_CLAY||id==BlockId::CAVE_MOSS)tags|=MC_TAG_FERTILE;
    if(id==BlockId::SAND||id==BlockId::RED_SAND||id==BlockId::BLACK_SAND)tags|=MC_TAG_SAND;
    if(id==BlockId::PLANKS||(id>=BlockId::BIRCH_PLANKS&&id<=BlockId::ACACIA_PLANKS))tags|=MC_TAG_PLANKS;
    if(id==BlockId::STONE||id==BlockId::DEEPSLATE||id==BlockId::GRANITE||id==BlockId::LIMESTONE||id==BlockId::BASALT||id==BlockId::TUFF||id==BlockId::CALCITE||id==BlockId::DRIPSTONE_BLOCK||id==BlockId::SHALE||id==BlockId::CORAL_ROCK||(id>=BlockId::ANDESITE&&id<=BlockId::MARBLE)||(id>=BlockId::WET_LIMESTONE&&id<=BlockId::SULFUR_ROCK))tags|=MC_TAG_NATURAL_ROCK;
    return tags;
}
bool hasNaturalRockTag(BlockId id, const Plugins::ContentState& registry){return (blockSemanticTags(id, registry)&MC_TAG_NATURAL_ROCK)!=0;}
bool isSemanticPlant(BlockId id, const Plugins::ContentState& registry){if(isNetherWart(id)||(id>=BlockId::CRIMSON_FUNGUS&&id<=BlockId::NETHER_WART))return true;if(const auto* b=Plugins::blockBehavior(id, registry))return ((b->fields&MC_BLOCK_TAGS)&&(b->tags&MC_TAG_PLANT))||(b->fields&MC_BLOCK_SUBSTRATE)!=0;return false;}
bool isLeafBlock(BlockId id, const Plugins::ContentState& registry){return (blockSemanticTags(id, registry)&MC_TAG_LEAVES)!=0;}
std::optional<bool> semanticPlantSupport(BlockId plant,BlockId soil, const Plugins::ContentState& registry){
    if(isNetherWart(plant))return soil==BlockId::SOUL_SAND;
    if(plant>=BlockId::CRIMSON_FUNGUS&&plant<=BlockId::TWISTING_VINES)return soil==BlockId::CRIMSON_NYLIUM||soil==BlockId::WARPED_NYLIUM||soil==BlockId::NETHERRACK||soil==plant;
    if(const auto* b=Plugins::blockBehavior(plant, registry))if(b->fields&MC_BLOCK_SUBSTRATE)return (blockSemanticTags(soil, registry)&b->substrate)!=0;
    return {};
}

uint8_t getLightDampening(BlockId id, const Plugins::ContentState& registry) {
    if (id == BlockId::FROSTED_ICE) id = BlockId::ICE;
    if(const auto* b=Plugins::blockBehavior(id, registry))if(b->fields&MC_BLOCK_LIGHT)return static_cast<uint8_t>(b->light);
    if (id == BlockId::AIR || id == BlockId::GLASS || isBed(id) ||
        getBlockProps(id, registry).shape == RenderShape::Cross ||
        getBlockProps(id, registry).shape == RenderShape::Slab ||
        getBlockProps(id, registry).shape == RenderShape::Stair ||
        getBlockProps(id, registry).shape == RenderShape::Spike ||
        getBlockProps(id, registry).shape == RenderShape::Door ||
        getBlockProps(id, registry).shape == RenderShape::Button ||
        getBlockProps(id, registry).shape == RenderShape::CeilingCross ||
        (getBlockProps(id, registry).shape == RenderShape::Boxes&&!isFullCollisionBlock(id, registry))) return 0;
    if (id == BlockId::LEAVES || id == BlockId::BIRCH_LEAVES ||
        id == BlockId::SPRUCE_LEAVES || id == BlockId::JUNGLE_LEAVES ||
        id == BlockId::ACACIA_LEAVES || id == BlockId::SNOW_LAYER ||
        isLeafBlock(id, registry) || isLava(id)) return 1;
    if (isWater(id) || id == BlockId::ICE) return 2;
    return getBlockProps(id, registry).transparent ? 0 : 15;
}

std::optional<FluidStateInfo> decodeFluidState(BlockId id) {
    if (id == BlockId::WATER) return FluidStateInfo{false, 8, true, false};
    if (id == BlockId::LAVA) return FluidStateInfo{true, 8, true, false};
    if (id >= BlockId::FLOWING_WATER_1 && id <= BlockId::FLOWING_WATER_7)
        return FluidStateInfo{false, static_cast<uint8_t>(8 -
            (static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::FLOWING_WATER_1) + 1)),
            false, false};
    if (id >= BlockId::FLOWING_LAVA_1 && id <= BlockId::FLOWING_LAVA_7)
        return FluidStateInfo{true, static_cast<uint8_t>(8 -
            (static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::FLOWING_LAVA_1) + 1)),
            false, false};
    if (id == BlockId::FALLING_WATER)
        return FluidStateInfo{false, 8, false, true};
    if (id == BlockId::FALLING_LAVA)
        return FluidStateInfo{true, 8, false, true};
    return std::nullopt;
}

bool isFallingFluid(BlockId id) {
    return id == BlockId::FALLING_WATER || id == BlockId::FALLING_LAVA;
}

uint8_t fluidAmount(BlockId id) {
    const auto state = decodeFluidState(id);
    return state ? state->amount : 0;
}

uint8_t fluidLevel(BlockId id) {
    if (!isFluid(id)) return 0;
    if (id == BlockId::WATER || id == BlockId::LAVA) return 0;
    if (isFallingFluid(id)) return 8;
    if (id >= BlockId::FLOWING_WATER_1 && id <= BlockId::FLOWING_WATER_7)
        return static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::FLOWING_WATER_1) + 1;
    if (id >= BlockId::FLOWING_LAVA_1 && id <= BlockId::FLOWING_LAVA_7)
        return static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::FLOWING_LAVA_1) + 1;
    return 0;
}

BlockId fluidBlockFromAmount(bool lava, uint8_t amount, bool falling) {
    if (amount == 0) return BlockId::AIR;
    amount = std::min<uint8_t>(amount, 8);
    if (amount == 8) {
        if (falling) return lava ? BlockId::FALLING_LAVA : BlockId::FALLING_WATER;
        return lava ? BlockId::LAVA : BlockId::WATER;
    }
    const uint8_t first = static_cast<uint8_t>(
        lava ? BlockId::FLOWING_LAVA_1 : BlockId::FLOWING_WATER_1);
    const uint8_t level = static_cast<uint8_t>(8 - amount);
    return static_cast<BlockId>(first + level - 1);
}

BlockId fluidBlock(bool lava, uint8_t level) {
    if (level == 0) return lava ? BlockId::LAVA : BlockId::WATER;
    if (level >= 8) return lava ? BlockId::FALLING_LAVA : BlockId::FALLING_WATER;
    const uint8_t first = static_cast<uint8_t>(
        lava ? BlockId::FLOWING_LAVA_1 : BlockId::FLOWING_WATER_1);
    return static_cast<BlockId>(first + level - 1);
}

float fluidSurfaceHeight(BlockId id) {
    const uint8_t amount = fluidAmount(id);
    return amount == 0 ? 0.0f : static_cast<float>(amount) / 9.0f;
}

bool isSunflower(BlockId id) {
    return id == BlockId::SUNFLOWER_BOTTOM || id == BlockId::SUNFLOWER_TOP;
}

bool isFlower(BlockId id, const Plugins::ContentState& registry) {
    if(const auto* behavior=Plugins::blockBehavior(id, registry))if(behavior->fields&MC_BLOCK_TAGS)return (behavior->tags&MC_TAG_FLOWER)!=0;
    return id == BlockId::FLOWER || id == BlockId::DANDELION ||
           id == BlockId::BLUE_ORCHID || id == BlockId::ALLIUM ||
           id == BlockId::OXEYE_DAISY ||
           id == BlockId::GLOW_FERN || id == BlockId::RESONANT_CRYSTAL ||
           id == BlockId::HANGING_ROOTS ||
           isSunflower(id);
}

bool isReplaceableByFluid(BlockId id, const Plugins::ContentState& registry) {
    if(const auto state=Redstone::blockState(id))return Redstone::thin(state->kind);
    if(const auto* b=Plugins::blockBehavior(id, registry))return b->replaceable;
    // Java's flowing-fluid passability admits non-collision blocks, with
    // sugar cane (REEDS) as the notable plant exception.  Crops and torches
    // are destroyed by the incoming fluid; solid farmland and beds are not.
    if (isNaturalDecoration(id, registry)) return true;
    if (id == BlockId::REEDS) return false;
    if (id == BlockId::AIR || id == BlockId::FIRE || id == BlockId::SNOW_LAYER ||
        isTorch(id) || id == BlockId::TALL_GRASS || isFlower(id, registry) ||
        isSapling(id)) return true;
    return id >= BlockId::WHEAT_0 && id <= BlockId::WHEAT_7;
}

uint8_t fireEncouragement(BlockId id, const Plugins::ContentState& registry) {
    if(const auto* b=Plugins::blockBehavior(id, registry))return static_cast<uint8_t>(b->encouragement);
    DoorState door; ButtonState button;
    if((decodeDoor(id,door, registry)&&!door.family&&door.material>=DoorMaterial::Crimson)||
       (decodeButton(id,button, registry)&&!button.family&&button.material>=DoorMaterial::Crimson))return 0;
    if((decodeDoor(id,door, registry) && !door.family && door.material!=DoorMaterial::Iron) ||
       (decodeButton(id,button, registry) && !button.family && button.material!=DoorMaterial::Iron) ||
       (id>=BlockId::BIRCH_PLANKS && id<=BlockId::ACACIA_PLANKS))return 5;
    if (isBiomePlant(id, registry)) return 60;
    if (id == BlockId::LEAF_LITTER_SOIL) return 30;
    if (isBed(id)) return 30;
    ArchitecturalBlockState architectural;
    if (decodeArchitecturalBlock(id,architectural, registry) &&
        !architectural.family && architectural.material==ArchitecturalMaterial::Planks) return 5;
    switch (id) {
        case BlockId::WOOD: case BlockId::BIRCH_WOOD:
        case BlockId::SPRUCE_WOOD: case BlockId::JUNGLE_WOOD:
        case BlockId::ACACIA_WOOD: return 5;
        case BlockId::PLANKS: case BlockId::CRAFTING_TABLE:
        case BlockId::CHEST: case BlockId::COMPOSTER:
        case BlockId::FLETCHING_TABLE: case BlockId::LOOM: return 5;
        case BlockId::LEAVES: case BlockId::BIRCH_LEAVES:
        case BlockId::SPRUCE_LEAVES: case BlockId::JUNGLE_LEAVES:
        case BlockId::ACACIA_LEAVES:
        case BlockId::RED_WOOL:
        case BlockId::YELLOW_WOOL:
        case BlockId::BLUE_WOOL:
        case BlockId::GREEN_WOOL:
        case BlockId::BLACK_WOOL:
        case BlockId::WHITE_WOOL: return 30;
        case BlockId::OAK_SAPLING: case BlockId::BIRCH_SAPLING:
        case BlockId::SPRUCE_SAPLING: case BlockId::JUNGLE_SAPLING:
        case BlockId::ACACIA_SAPLING: case BlockId::TALL_GRASS:
        case BlockId::FLOWER: case BlockId::WHEAT_0:
        case BlockId::WHEAT_1: case BlockId::WHEAT_2:
        case BlockId::WHEAT_3: case BlockId::WHEAT_4:
        case BlockId::WHEAT_5: case BlockId::WHEAT_6:
        case BlockId::WHEAT_7: case BlockId::DANDELION:
        case BlockId::BLUE_ORCHID: case BlockId::ALLIUM:
        case BlockId::OXEYE_DAISY: case BlockId::SUNFLOWER_BOTTOM:
        case BlockId::SUNFLOWER_TOP:
        case BlockId::GLOW_FERN: case BlockId::HANGING_ROOTS: return 60;
        case BlockId::TNT: return 100;
        default: return 0;
    }
}

uint8_t burnOdds(BlockId id, const Plugins::ContentState& registry) {
    if(const auto* b=Plugins::blockBehavior(id, registry))return static_cast<uint8_t>(b->flammability);
    if (isBiomePlant(id, registry)) return 100;
    if (id == BlockId::LEAF_LITTER_SOIL) return 20;
    const uint8_t encouragement = fireEncouragement(id, registry);
    if (encouragement == 0) return 0;
    if (encouragement == 5) {
        switch (id) {
            case BlockId::WOOD: case BlockId::BIRCH_WOOD:
            case BlockId::SPRUCE_WOOD: case BlockId::JUNGLE_WOOD:
            case BlockId::ACACIA_WOOD: return 5;
            default: return 20;
        }
    }
    return encouragement == 30 ? 60 : 100;
}

bool shouldRenderCubeFace(BlockId current, BlockId neighbor, const Plugins::ContentState& registry) {
    if (current == BlockId::AIR) return false;
    const auto& currentProps = getBlockProps(current, registry);
    if (currentProps.shape != RenderShape::Cube) return false;
    if (neighbor == BlockId::AIR) return true;

    const auto& neighborProps = getBlockProps(neighbor, registry);
    if (neighborProps.shape != RenderShape::Cube) return true;
    if (!currentProps.solid)
        return !neighborProps.solid && neighbor != current;
    if (!neighborProps.solid) return true;

    // Preserve the opaque surface behind ice/leaves. Without this interface
    // face, gaps or alpha in the non-opaque material reveal missing terrain
    // geometry and look like an x-ray into caves below.
    return currentProps.layer == RenderLayer::Opaque &&
           neighborProps.layer != RenderLayer::Opaque;
}

// ── Face direction offsets ────────────────────────────────────────────

const std::array<glm::ivec3, 6> FACE_OFFSETS = {{
    { 0,  1,  0},   // TOP
    { 0, -1,  0},   // BOTTOM
    { 0,  0, -1},   // FRONT
    { 0,  0,  1},   // BACK
    { 1,  0,  0},   // RIGHT
    {-1,  0,  0},   // LEFT
}};

// ── Unit cube corners (8 vertices of 1×1×1 cube at origin) ────────────

const std::array<glm::vec3, 8> CUBE_CORNERS = {{
    {0, 0, 0},  // 0: left-bottom-front
    {1, 0, 0},  // 1: right-bottom-front
    {1, 0, 1},  // 2: right-bottom-back
    {0, 0, 1},  // 3: left-bottom-back
    {0, 1, 0},  // 4: left-top-front
    {1, 1, 0},  // 5: right-top-front
    {1, 1, 1},  // 6: right-top-back
    {0, 1, 1},  // 7: left-top-back
}};

// ── Face vertex indices (6 faces × 6 indices for 2 triangles) ─────────
// Winding: CCW from outside the cube (matches the renderer convention with
// standard lookAt view matrix which has det=-1, flipping to screen-CCW)

const std::array<std::array<int, 6>, 6> FACE_INDICES = {{
    {4, 6, 7, 4, 5, 6},   // TOP
    {0, 2, 1, 0, 3, 2},   // BOTTOM
    {0, 5, 4, 0, 1, 5},   // FRONT
    {3, 6, 2, 3, 7, 6},   // BACK
    {1, 6, 5, 1, 2, 6},   // RIGHT
    {0, 7, 3, 0, 4, 7},   // LEFT
}};

// ── Wireframe cube (12 line segments = 24 vertices) ───────────────────

const std::array<glm::vec3, 24> WIRE_CUBE_VERTICES = {{
    // Bottom face
    {0,0,0}, {1,0,0},   {1,0,0}, {1,0,1},
    {1,0,1}, {0,0,1},   {0,0,1}, {0,0,0},
    // Top face
    {0,1,0}, {1,1,0},   {1,1,0}, {1,1,1},
    {1,1,1}, {0,1,1},   {0,1,1}, {0,1,0},
    // Vertical edges
    {0,0,0}, {0,1,0},   {1,0,0}, {1,1,0},
    {1,0,1}, {1,1,1},   {0,0,1}, {0,1,1},
}};

const BlockProperties& getBlockProps(BlockId id, const Plugins::ContentState& registry) {
    if (const auto* block = Plugins::pluginBlock(id, registry)) return block->properties;
    if (static_cast<uint16_t>(id)>=static_cast<uint16_t>(BlockId::COUNT)) throw std::out_of_range("Invalid block ID");
    return BLOCK_TABLE[static_cast<uint16_t>(id)];
}
bool isValidBlockId(BlockId id, const Plugins::ContentState& registry) { return Plugins::validBlock(id, registry); }

bool decodeDoor(BlockId id, DoorState& state, const Plugins::ContentState& registry) {
    state.family=0;
    if(const auto* b=Plugins::pluginBlock(id, registry);b&&static_cast<uint16_t>(id)>=Plugins::FIRST_CONTENT_ID) {
        if(b->familyKind!=MC_DOOR_FAMILY)return false;
        state.family=b->family;const auto n=b->stateIndex;
        state.direction=static_cast<BedDirection>(n%4);state.rightHinge=n&4;state.open=n&8;state.powered=n&16;state.upper=n&32;
        state.material=DoorMaterial::Oak;return true;
    }
    const uint16_t raw = static_cast<uint16_t>(id);
    const bool native=raw>=static_cast<uint16_t>(BlockId::NETHER_DOOR_FIRST)&&raw<static_cast<uint16_t>(BlockId::NETHER_BUTTON_FIRST);
    const uint16_t first=native?static_cast<uint16_t>(BlockId::NETHER_DOOR_FIRST):static_cast<uint16_t>(BlockId::DOOR_FIRST);
    if(!native&&(raw<first||raw>=static_cast<uint16_t>(BlockId::BUTTON_FIRST)))return false;
    const uint16_t offset=raw-first;
    state.material=static_cast<DoorMaterial>(offset/64+(native?7:0));
    state.direction = static_cast<BedDirection>(offset%4);
    state.rightHinge = (offset & 4) != 0;
    state.open = (offset & 8) != 0;
    state.powered = (offset & 16) != 0;
    state.upper = (offset & 32) != 0;
    return true;
}
BlockId doorBlock(const DoorState& s) {
    if(s.family)return static_cast<BlockId>(s.family+static_cast<uint8_t>(s.direction)+(s.rightHinge?4:0)+(s.open?8:0)+(s.powered?16:0)+(s.upper?32:0));
    const auto material=static_cast<uint8_t>(s.material);
    return static_cast<BlockId>((material>=7?static_cast<uint16_t>(BlockId::NETHER_DOOR_FIRST):static_cast<uint16_t>(BlockId::DOOR_FIRST)) +
        (material>=7?material-7:material)*64 + static_cast<uint8_t>(s.direction) +
        (s.rightHinge?4:0) + (s.open?8:0) + (s.powered?16:0) + (s.upper?32:0));
}
bool decodeButton(BlockId id, ButtonState& state, const Plugins::ContentState& registry) {
    state.family=0;
    if(const auto* b=Plugins::pluginBlock(id, registry);b&&static_cast<uint16_t>(id)>=Plugins::FIRST_CONTENT_ID) {
        if(b->familyKind!=MC_BUTTON_FAMILY)return false;
        state.family=b->family;state.material=DoorMaterial::Oak;
        state.attachment=static_cast<FaceDir>((b->stateIndex%12)/2);state.pressed=b->stateIndex%2;
        state.direction=static_cast<BedDirection>(b->stateIndex/12);return true;
    }
    const uint16_t raw=static_cast<uint16_t>(id);
    const bool native=raw>=static_cast<uint16_t>(BlockId::NETHER_BUTTON_FIRST)&&raw<static_cast<uint16_t>(BlockId::NETHER_ARCH_FIRST);
    const uint16_t first=native?static_cast<uint16_t>(BlockId::NETHER_BUTTON_FIRST):static_cast<uint16_t>(BlockId::BUTTON_FIRST);
    if(!native&&(raw<first||raw>=static_cast<uint16_t>(BlockId::BUTTON_END)))return false;
    const uint16_t offset=raw-first;
    state.material=static_cast<DoorMaterial>(offset/24+(native?7:0));
    state.attachment = static_cast<FaceDir>((offset%12)/2);
    state.pressed = (offset%2)!=0;
    state.direction = static_cast<BedDirection>((offset%24)/12);
    return true;
}
BlockId buttonBlock(const ButtonState& s) {
    if(s.family)return static_cast<BlockId>(s.family+(static_cast<uint8_t>(s.direction)%2)*12+static_cast<uint8_t>(s.attachment)*2+(s.pressed?1:0));
    // Horizontal orientation matters only on floor/ceiling: north-south or east-west.
    const auto material=static_cast<uint8_t>(s.material);
    return static_cast<BlockId>((material>=7?static_cast<uint16_t>(BlockId::NETHER_BUTTON_FIRST):static_cast<uint16_t>(BlockId::BUTTON_FIRST)) +
        (material>=7?material-7:material)*24 + (static_cast<uint8_t>(s.direction)%2)*12 +
        static_cast<uint8_t>(s.attachment)*2 + (s.pressed?1:0));
}
glm::ivec3 faceOffset(FaceDir face) {
    switch(face) {
        case FaceDir::TOP: return {0,1,0}; case FaceDir::BOTTOM: return {0,-1,0};
        case FaceDir::FRONT: return {0,0,-1}; case FaceDir::BACK: return {0,0,1};
        case FaceDir::RIGHT: return {1,0,0}; case FaceDir::LEFT: return {-1,0,0};
    }
    return {0,0,0};
}
BlockId woodPlanks(DoorMaterial material) {
    constexpr BlockId woods[] = {BlockId::PLANKS, BlockId::BIRCH_PLANKS, BlockId::SPRUCE_PLANKS,
        BlockId::JUNGLE_PLANKS, BlockId::ACACIA_PLANKS, BlockId::SKYROOT_PLANKS, BlockId::STONE, BlockId::CRIMSON_PLANKS, BlockId::WARPED_PLANKS};
    return woods[static_cast<uint8_t>(material)];
}
BlockId orientedDecoration(BlockId base, FaceDir face) {
    if (face == FaceDir::TOP) return base;
    if (base == BlockId::TORCH) {
        if (face == FaceDir::BOTTOM) return BlockId::AIR;
        return BlockId(unsigned(BlockId::WALL_TORCH_NORTH) + unsigned(face) - unsigned(FaceDir::FRONT));
    }
    if (!isCrystalCluster(base)) return base;
    const auto first = base == BlockId::AMETHYST_CLUSTER ?
        BlockId::AMETHYST_CLUSTER_DOWN : BlockId::QUARTZ_CLUSTER_DOWN;
    return BlockId(unsigned(first) + unsigned(face) - 1);
}

std::optional<FaceDir> torchFace(BlockId id) {
    if (id == BlockId::TORCH) return FaceDir::TOP;
    if (isTorch(id)) return FaceDir(unsigned(id) - unsigned(BlockId::WALL_TORCH_NORTH) + 2);
    if (const auto s = Redstone::blockState(id); s && s->kind == Redstone::Kind::Torch)
        return FaceDir(s->facing);
    return {};
}

std::optional<FaceDir> attachmentFace(BlockId id, const Plugins::ContentState& registry) {
    if (isTorch(id)) return torchFace(id);
    if (isCrystalCluster(id)) {
        const auto base = decorationBase(id);
        if (base == id) return FaceDir::TOP;
        return FaceDir(unsigned(id) - unsigned(orientedDecoration(base, FaceDir::BOTTOM)) + 1);
    }
    if (const auto s = Redstone::blockState(id); s && Redstone::thin(s->kind))
        return s->kind == Redstone::Kind::Lever || s->kind == Redstone::Kind::Torch ?
            FaceDir(s->facing) : FaceDir::TOP;
    ButtonState button;
    if (decodeButton(id, button, registry)) return button.attachment;
    if (isGrindstone(id)) {
        const unsigned state = grindstoneState(id);
        constexpr FaceDir walls[]{FaceDir::FRONT, FaceDir::RIGHT, FaceDir::BACK, FaceDir::LEFT};
        return state < 4 ? FaceDir::TOP : state >= 8 ? FaceDir::BOTTOM : walls[state % 4];
    }
    switch (id) {
        case BlockId::POINTED_DRIPSTONE_DOWN: case BlockId::HANGING_ROOTS:
        case BlockId::WEEPING_VINES: case BlockId::HANGING_CLOUD_VINE:
            return FaceDir::BOTTOM;
        case BlockId::POINTED_DRIPSTONE_UP: case BlockId::GLOW_FERN:
        case BlockId::RESONANT_CRYSTAL: case BlockId::TWISTING_VINES:
        case BlockId::SNOW_LAYER: return FaceDir::TOP;
        default: break;
    }
    if (const auto* b = Plugins::blockBehavior(id, registry); b && b->support)
        return b->support == 2 ? FaceDir::BOTTOM : FaceDir::TOP;
    return {};
}

static bool coversSupportArea(BlockId id, FaceDir face, float inset, const Plugins::ContentState& registry);

bool supportsAttachment(BlockId support, BlockId attached, FaceDir face, const Plugins::ContentState& registry) {
    if (support == attached && (attached == BlockId::POINTED_DRIPSTONE_DOWN ||
        attached == BlockId::POINTED_DRIPSTONE_UP || attached == BlockId::WEEPING_VINES ||
        attached == BlockId::TWISTING_VINES || attached == BlockId::HANGING_CLOUD_VINE)) return true;
    if (torchFace(attached)) {
        if (face == FaceDir::BOTTOM) return false;
        // A standing torch needs the central 2x2 pixels; wall mounts need the whole face.
        if (face == FaceDir::TOP && getBlockProps(support, registry).shape != RenderShape::Spike)
            return coversSupportArea(support, face, 7.f/16.f, registry);
    }
    return blockSupportsFace(support, face, registry);
}

BlockCollisionBoxes blockSelectionBoxes(BlockId id, const Plugins::ContentState& registry) {
    if (const auto face = torchFace(id)) {
        BlockCollisionBoxes boxes;
        boxes.count = 1;
        auto& box = boxes.boxes[0];
        box = {{.375f, 0, .375f}, {.625f, .625f, .625f}};
        if (*face != FaceDir::TOP) {
            const auto n = faceOffset(*face);
            const int axis = n.x ? 0 : 2;
            box.min.y = .1875f;
            box.max.y = .8125f;
            box.min[axis] = n[axis] > 0 ? 0.f : .625f;
            box.max[axis] = box.min[axis] + .375f;
        }
        return boxes;
    }
    if (isCrystalCluster(id)) {
        BlockCollisionBoxes boxes;
        boxes.count = 1;
        boxes.boxes[0] = Redstone::orient({{.1875f,0,.1875f},{.8125f,.4375f,.8125f}},
                                         Redstone::Face(*attachmentFace(id, registry)));
        return boxes;
    }
    if(Redstone::native(id))return Redstone::geometry(id);
    if(const auto* b=Plugins::pluginBlock(id, registry))if(b->selection)return *b->selection;
    ButtonState button;
    if (!decodeButton(id, button, registry)) return blockCollisionBoxes(id, registry);
    BlockCollisionBoxes result;
    result.count = 1;
    auto& box = result.boxes[0];
    box.min = {.3125f,.375f,.3125f}; box.max = {.6875f,.625f,.6875f};
    const float depth = button.pressed ? .0625f : .125f;
    const auto normal = faceOffset(button.attachment);
    const int axis = normal.x ? 0 : normal.y ? 1 : 2;
    if (axis==1) {
        box.min.y=.3125f; box.max.y=.6875f;
        if (static_cast<uint8_t>(button.direction)%2) { box.min.x=.375f;box.max.x=.625f; }
        else {box.min.z=.375f;box.max.z=.625f;}
    }
    if (normal[axis]>0) {box.min[axis]=0;box.max[axis]=depth;}
    else {box.min[axis]=1-depth;box.max[axis]=1;}
    return result;
}

BlockId architecturalStateBlock(const ArchitecturalBlockState& s) {
    if(s.family)return static_cast<BlockId>(s.family+(s.shape==RenderShape::Slab?(s.half==BlockHalf::Top?1:0):(s.half==BlockHalf::Top?4:0)+static_cast<uint8_t>(s.direction)));
    return s.shape==RenderShape::Slab?slabBlock(s.material,s.half):stairBlock(s.material,s.half,s.direction);
}
BlockId architecturalFullBlock(const ArchitecturalBlockState& s, const Plugins::ContentState& registry) {
    if(s.family)return Plugins::resolveBlock(Plugins::pluginBlock(static_cast<BlockId>(s.family), registry)->fullBlock, registry);
    return architecturalBaseBlock(s.material);
}
bool sameArchitecturalFamily(const ArchitecturalBlockState& a,const ArchitecturalBlockState& b) {return a.family==b.family&&(a.family||a.material==b.material)&&a.shape==b.shape;}
bool sameDoorFamily(const DoorState& a,const DoorState& b) {return a.family==b.family&&(a.family||a.material==b.material);}
bool doorManualOpen(const DoorState& s, const Plugins::ContentState& registry) {return s.family?Plugins::pluginBlock(static_cast<BlockId>(s.family), registry)->manualOpen:s.material!=DoorMaterial::Iron;}
bool doorVillagerOpen(const DoorState& s, const Plugins::ContentState& registry) {return s.family?Plugins::pluginBlock(static_cast<BlockId>(s.family), registry)->villagerOpen:s.material!=DoorMaterial::Iron;}
bool buttonArrowTrigger(const ButtonState& s, const Plugins::ContentState& registry) {return s.family?Plugins::pluginBlock(static_cast<BlockId>(s.family), registry)->arrowTrigger:s.material!=DoorMaterial::Iron;}
uint32_t buttonReleaseTicks(const ButtonState& s, const Plugins::ContentState& registry) {return s.family?Plugins::pluginBlock(static_cast<BlockId>(s.family), registry)->releaseTicks:s.material==DoorMaterial::Iron?20:30;}
BlockCollisionBoxes blockModelBoxes(BlockId id, const Plugins::ContentState& registry) {
    if (torchFace(id)) {
        // Local upright shaft. The mesher rotates this around the foot.
        BlockCollisionBoxes boxes;
        boxes.count = 1;
        boxes.boxes[0] = {{.4375f,0,.4375f},{.5625f,.625f,.5625f}};
        if (Redstone::native(id)) {
            // Only the cap changes material when the circuit switches.
            boxes.count = 2;
            boxes.boxes[1] = boxes.boxes[0];
            boxes.boxes[0].max.y = boxes.boxes[1].min.y = .5f;
        }
        return boxes;
    }
    if(Redstone::native(id))return Redstone::geometry(id);
    if(const auto* b=Plugins::pluginBlock(id, registry))if(b->model)return *b->model;
    if(getBlockProps(id, registry).shape==RenderShape::Cube){BlockCollisionBoxes boxes;boxes.count=1;return boxes;}
    return blockSelectionBoxes(id, registry);
}

std::vector<BlockModelFace> blockModelFaces(BlockId id, const Plugins::ContentState& registry) {
    const auto geometry=blockModelBoxes(id, registry);std::vector<BlockModelFace> result;
    for(uint8_t index=0;index<geometry.count;++index)for(uint8_t f=0;f<6;++f) {
        const auto face=static_cast<FaceDir>(f);const auto normal=faceOffset(face);const auto& bounds=geometry.boxes[index];
        const int axis=normal.x?0:normal.y?1:2,u=axis==0?1:0,v=axis==2?1:2;
        std::vector<float> uc{bounds.min[u],bounds.max[u]},vc{bounds.min[v],bounds.max[v]};
        for(uint8_t other=0;other<geometry.count;++other) {
            const auto& b=geometry.boxes[other];
            for(float edge:{b.min[u],b.max[u]})if(edge>bounds.min[u]&&edge<bounds.max[u])uc.push_back(edge);
            for(float edge:{b.min[v],b.max[v]})if(edge>bounds.min[v]&&edge<bounds.max[v])vc.push_back(edge);
        }
        std::sort(uc.begin(),uc.end());uc.erase(std::unique(uc.begin(),uc.end()),uc.end());
        std::sort(vc.begin(),vc.end());vc.erase(std::unique(vc.begin(),vc.end()),vc.end());
        const float plane=normal[axis]>0?bounds.max[axis]:bounds.min[axis];
        for(size_t ui=0;ui+1<uc.size();++ui)for(size_t vi=0;vi+1<vc.size();++vi) {
            const float pu=(uc[ui]+uc[ui+1])*.5f,pv=(vc[vi]+vc[vi+1])*.5f;bool covered=false;
            for(uint8_t other=0;other<geometry.count;++other)if(other!=index) {
                const auto& b=geometry.boxes[other];
                if(pu<=b.min[u]||pu>=b.max[u]||pv<=b.min[v]||pv>=b.max[v])continue;
                const bool extends=normal[axis]>0?(b.min[axis]<=plane&&b.max[axis]>plane):(b.min[axis]<plane&&b.max[axis]>=plane);
                const bool duplicate=other<index&&(normal[axis]>0?b.max[axis]==plane:b.min[axis]==plane);
                covered=covered||extends||duplicate;
            }
            if(!covered){auto box=bounds;box.min[u]=uc[ui];box.max[u]=uc[ui+1];box.min[v]=vc[vi];box.max[v]=vc[vi+1];result.push_back({box,face});}
        }
    }
    return result;
}
bool blockSupportsFace(BlockId id,FaceDir face, const Plugins::ContentState& registry) {
    return coversSupportArea(id,face,0.f, registry);
}

static bool coversSupportArea(BlockId id, FaceDir face, float inset, const Plugins::ContentState& registry) {
    if (getBlockProps(id, registry).shape == RenderShape::Door || isLeafBlock(id, registry) ||
        id == BlockId::CHEST || id == BlockId::BREWING_STAND || id == BlockId::CACTUS_BLOCK ||
        id == BlockId::CAULDRON || id == BlockId::STONECUTTER || id == BlockId::LECTERN ||
        (isFarmland(id) && face != FaceDir::BOTTOM)) return false;
    const auto geometry=blockCollisionBoxes(id, registry);const auto normal=faceOffset(face);
    const int axis=normal.x?0:normal.y?1:2,u=(axis+1)%3,v=(axis+2)%3;
    std::vector<float> uc{inset,1-inset},vc{inset,1-inset};
    auto boundary=[&](const BlockCollisionBox& box){return normal[axis]>0?box.max[axis]==1:box.min[axis]==0;};
    for(uint8_t i=0;i<geometry.count;++i)if(boundary(geometry.boxes[i])) {
        const auto& b=geometry.boxes[i];
        for (float cut : {b.min[u], b.max[u]}) if (cut>inset && cut<1-inset) uc.push_back(cut);
        for (float cut : {b.min[v], b.max[v]}) if (cut>inset && cut<1-inset) vc.push_back(cut);
    }
    std::sort(uc.begin(),uc.end());uc.erase(std::unique(uc.begin(),uc.end()),uc.end());
    std::sort(vc.begin(),vc.end());vc.erase(std::unique(vc.begin(),vc.end()),vc.end());
    for(size_t ui=0;ui+1<uc.size();++ui)for(size_t vi=0;vi+1<vc.size();++vi) {
        const float pu=(uc[ui]+uc[ui+1])*.5f,pv=(vc[vi]+vc[vi+1])*.5f;bool covered=false;
        for(uint8_t i=0;i<geometry.count;++i){const auto& b=geometry.boxes[i];covered=covered||(boundary(b)&&pu>=b.min[u]&&pu<=b.max[u]&&pv>=b.min[v]&&pv<=b.max[v]);}
        if(!covered)return false;
    }
    return true;
}
