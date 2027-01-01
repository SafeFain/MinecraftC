#pragma once

#include "world/ContentContext.h"
#include "world/NetherContent.h"
#include "world/RedstoneContent.h"
#include "world/RedstoneNativeState.h"

#include <cstdint>
#include <algorithm>
#include <string>
#include <array>
#include <filesystem>
#include <optional>
#include <vector>
#include <glm/glm.hpp>

// ── Block ID enum ─────────────────────────────────────────────────────

enum class BlockId : uint16_t {
    AIR          = 0,
    GRASS        = 1,
    DIRT         = 2,
    STONE        = 3,
    WOOD         = 4,
    LEAVES       = 5,
    SAND         = 6,
    BEDROCK      = 7,
    WATER        = 8,
    SNOW         = 9,
    PLANKS       = 10,
    DEEPSLATE    = 11,
    CACTUS_BLOCK = 12,
    COAL_ORE     = 13,
    IRON_ORE     = 14,
    GOLD_ORE     = 15,
    DIAMOND_ORE  = 16,
    LAVA         = 17,
    ICE          = 18,
    GRAVEL       = 19,
    CLAY         = 20,
    RED_SAND     = 21,
    TERRACOTTA   = 22,
    PODZOL       = 23,
    MOSS         = 24,
    TALL_GRASS   = 25,
    FLOWER       = 26,
    REEDS        = 27,
    BIRCH_WOOD   = 28,
    BIRCH_LEAVES = 29,
    SPRUCE_WOOD  = 30,
    SPRUCE_LEAVES= 31,
    JUNGLE_WOOD  = 32,
    JUNGLE_LEAVES= 33,
    ACACIA_WOOD  = 34,
    ACACIA_LEAVES= 35,
    COBBLESTONE  = 36,
    CRAFTING_TABLE = 37,
    FURNACE      = 38,
    CHEST        = 39,
    TORCH        = 40,
    WHITE_WOOL   = 41,
    WHITE_BED    = 42,
    FARMLAND     = 43,
    WHEAT_0      = 44,
    WHEAT_1      = 45,
    WHEAT_2      = 46,
    WHEAT_3      = 47,
    WHEAT_4      = 48,
    WHEAT_5      = 49,
    WHEAT_6      = 50,
    WHEAT_7      = 51,
    FARMLAND_1   = 52,
    FARMLAND_2   = 53,
    FARMLAND_3   = 54,
    FARMLAND_4   = 55,
    FARMLAND_5   = 56,
    FARMLAND_6   = 57,
    FARMLAND_7   = 58,
    OAK_SAPLING  = 59,
    BIRCH_SAPLING = 60,
    SPRUCE_SAPLING = 61,
    JUNGLE_SAPLING = 62,
    ACACIA_SAPLING = 63,
    SNOW_LAYER   = 64,
    FIRE         = 65,
    GLASS        = 66,
    TNT          = 67,
    OBSIDIAN     = 68,
    DANDELION    = 69,
    BLUE_ORCHID  = 70,
    ALLIUM       = 71,
    OXEYE_DAISY  = 72,
    SUNFLOWER_BOTTOM = 73,
    SUNFLOWER_TOP = 74,
    FLOWING_WATER_1 = 75,
    FLOWING_WATER_2 = 76,
    FLOWING_WATER_3 = 77,
    FLOWING_WATER_4 = 78,
    FLOWING_WATER_5 = 79,
    FLOWING_WATER_6 = 80,
    FLOWING_WATER_7 = 81,
    FLOWING_LAVA_1 = 82,
    FLOWING_LAVA_2 = 83,
    FLOWING_LAVA_3 = 84,
    FLOWING_LAVA_4 = 85,
    FLOWING_LAVA_5 = 86,
    FLOWING_LAVA_6 = 87,
    FLOWING_LAVA_7 = 88,
    LIMESTONE    = 89,
    BASALT       = 90,
    TUFF         = 91,
    COARSE_DIRT  = 92,
    MUD          = 93,
    PACKED_ICE   = 94,
    BLACK_SAND   = 95,
    GRANITE      = 96,
    WHITE_BED_FOOT_EAST  = 97,
    WHITE_BED_FOOT_SOUTH = 98,
    WHITE_BED_FOOT_WEST  = 99,
    WHITE_BED_HEAD_NORTH = 100,
    WHITE_BED_HEAD_EAST  = 101,
    WHITE_BED_HEAD_SOUTH = 102,
    WHITE_BED_HEAD_WEST  = 103,
    // Flowing fluids that are vertically falling have a distinct Java-style
    // state.  These are appended so every pre-existing serialized ID remains
    // stable; they are derived and never written to block overrides.
    FALLING_WATER = 104,
    FALLING_LAVA  = 105,
    // Heaven materials are appended so every pre-existing serialized ID
    // remains stable.  They are shared by generated terrain and the creative
    // inventory, while the dimension decides where they naturally appear.
    AETHER_GRASS  = 106,
    AETHER_SOIL   = 107,
    CLOUDSTONE    = 108,
    SUNSTONE      = 109,
    SKYROOT_WOOD  = 110,
    SKYROOT_LEAVES = 111,
    STAR_CRYSTAL  = 112,
    STARFLOWER    = 113,
    CLOUD_BLOOM   = 114,
    GLOWSHROOM    = 115,
    // Architectural states are appended in five contiguous ten-state
    // families: bottom/top slab, then bottom/top stairs in NESW order.
    PLANKS_SLAB_BOTTOM = 116, PLANKS_SLAB_TOP,
    PLANKS_STAIRS_BOTTOM_NORTH, PLANKS_STAIRS_BOTTOM_EAST,
    PLANKS_STAIRS_BOTTOM_SOUTH, PLANKS_STAIRS_BOTTOM_WEST,
    PLANKS_STAIRS_TOP_NORTH, PLANKS_STAIRS_TOP_EAST,
    PLANKS_STAIRS_TOP_SOUTH, PLANKS_STAIRS_TOP_WEST,
    COBBLESTONE_SLAB_BOTTOM, COBBLESTONE_SLAB_TOP,
    COBBLESTONE_STAIRS_BOTTOM_NORTH, COBBLESTONE_STAIRS_BOTTOM_EAST,
    COBBLESTONE_STAIRS_BOTTOM_SOUTH, COBBLESTONE_STAIRS_BOTTOM_WEST,
    COBBLESTONE_STAIRS_TOP_NORTH, COBBLESTONE_STAIRS_TOP_EAST,
    COBBLESTONE_STAIRS_TOP_SOUTH, COBBLESTONE_STAIRS_TOP_WEST,
    TERRACOTTA_SLAB_BOTTOM, TERRACOTTA_SLAB_TOP,
    TERRACOTTA_STAIRS_BOTTOM_NORTH, TERRACOTTA_STAIRS_BOTTOM_EAST,
    TERRACOTTA_STAIRS_BOTTOM_SOUTH, TERRACOTTA_STAIRS_BOTTOM_WEST,
    TERRACOTTA_STAIRS_TOP_NORTH, TERRACOTTA_STAIRS_TOP_EAST,
    TERRACOTTA_STAIRS_TOP_SOUTH, TERRACOTTA_STAIRS_TOP_WEST,
    SUNSTONE_SLAB_BOTTOM, SUNSTONE_SLAB_TOP,
    SUNSTONE_STAIRS_BOTTOM_NORTH, SUNSTONE_STAIRS_BOTTOM_EAST,
    SUNSTONE_STAIRS_BOTTOM_SOUTH, SUNSTONE_STAIRS_BOTTOM_WEST,
    SUNSTONE_STAIRS_TOP_NORTH, SUNSTONE_STAIRS_TOP_EAST,
    SUNSTONE_STAIRS_TOP_SOUTH, SUNSTONE_STAIRS_TOP_WEST,
    CLOUDSTONE_SLAB_BOTTOM, CLOUDSTONE_SLAB_TOP,
    CLOUDSTONE_STAIRS_BOTTOM_NORTH, CLOUDSTONE_STAIRS_BOTTOM_EAST,
    CLOUDSTONE_STAIRS_BOTTOM_SOUTH, CLOUDSTONE_STAIRS_BOTTOM_WEST,
    CLOUDSTONE_STAIRS_TOP_NORTH, CLOUDSTONE_STAIRS_TOP_EAST,
    CLOUDSTONE_STAIRS_TOP_SOUTH, CLOUDSTONE_STAIRS_TOP_WEST,
    // Villager economy blocks are appended to preserve every serialized ID.
    EMERALD_ORE = 166,
    DEEPSLATE_EMERALD_ORE,
    COMPOSTER,
    FLETCHING_TABLE,
    LOOM,
    CAULDRON,
    BLAST_FURNACE,
    SMITHING_TABLE,
    GRINDSTONE,
    // Cave-ecology blocks are appended for generation v14. Existing numeric
    // values remain stable for saves and chunk memory.
    DRIPSTONE_BLOCK = 175,
    POINTED_DRIPSTONE_UP,
    POINTED_DRIPSTONE_DOWN,
    CALCITE,
    HANGING_ROOTS,
    GLOW_FERN,
    RESONANT_CRYSTAL,
    SULFUR_CRUST,
    // Crafted building materials: append only to preserve serialized IDs.
    STONE_BRICKS = 183,
    MOSSY_STONE_BRICKS,
    CRACKED_STONE_BRICKS,
    CHISELED_STONE_BRICKS,
    BRICKS,
    POLISHED_GRANITE,
    POLISHED_BASALT,
    POLISHED_LIMESTONE,
    POLISHED_TUFF,
    DEEPSLATE_BRICKS,
    SANDSTONE,
    CUT_SANDSTONE,
    SMOOTH_SANDSTONE,
    RED_WOOL,
    YELLOW_WOOL,
    BLUE_WOOL,
    GREEN_WOOL,
    BLACK_WOOL,
    // Natural biome materials and plants (generation v15), append only.
    ROOTED_DIRT = 201,
    LEAF_LITTER_SOIL,
    PEAT,
    SILT,
    DRY_GRASS_BLOCK,
    PERMAFROST,
    BLUE_ICE,
    SHALE,
    RED_SANDSTONE,
    OCHRE_TERRACOTTA,
    WHITE_TERRACOTTA,
    VOLCANIC_ASH,
    CORAL_ROCK,
    FERN,
    DEAD_BUSH,
    DRY_GRASS,
    BROWN_MUSHROOM,
    RED_MUSHROOM,
    LAVENDER,
    BELLFLOWER,
    ALPINE_FLOWER,
    TROPICAL_FLOWER,
    CATTAIL,
    BEACH_GRASS,
    // Natural ecology (generation v16), append only.
    ANDESITE = 225,
    DIORITE,
    GNEISS,
    MARBLE,
    LATERITE,
    RED_CLAY,
    CRACKED_MUD,
    SALT_CRUST,
    CLOVER,
    HEATHER,
    WILD_MINT,
    NETTLE,
    DESERT_FLOWER,
    SMALL_CACTUS,
    REED_FLOWER,
    TUNDRA_MOSS,
    FALLEN_TWIGS,
    JUNGLE_FERN,
    CAVE_MOSS,
    WET_LIMESTONE,
    GYPSUM,
    AMETHYST_BLOCK,
    QUARTZ_BLOCK,
    IRON_STAINED_ROCK,
    SULFUR_ROCK,
    AMETHYST_CLUSTER,
    QUARTZ_CLUSTER,
    CAVE_GLOWSHROOM,
    // Heaven v9 content; preserve all previously serialized identifiers.
    MOONSTONE = 253,
    SKYSTONE,
    AETHER_MOSS,
    GLIMMER_SILT,
    STAR_CRYSTAL_ORE,
    SKYROOT_PLANKS,
    CLOUDSTONE_BRICKS,
    SUNSTONE_BRICKS,
    MOONSTONE_BRICKS,
    STAR_CRYSTAL_LAMP,
    SKY_FERN,
    DAWN_BELL,
    MOONFLOWER,
    GLIMMER_REED,
    CLOUDBERRY_BUSH,
    HANGING_CLOUD_VINE,
    BARREL, LECTERN, CARTOGRAPHY_TABLE, BREWING_STAND, SMOKER, STONECUTTER,
    BIRCH_PLANKS = 275, SPRUCE_PLANKS, JUNGLE_PLANKS, ACACIA_PLANKS,
    // 64 states per door: facing, hinge, open, powered, half.
    DOOR_FIRST = 279,
    BUTTON_FIRST = DOOR_FIRST + 7 * 64,
    BUTTON_END = BUTTON_FIRST + 7 * 24,
    NETHER_FIRST = BUTTON_END,
#define NETHER_BLOCK_ENUM(id,key,name,r,g,b,shape,light) id,
    NETHER_BLOCK_SENTINEL = NETHER_FIRST - 1,
    MC_NETHER_BLOCKS(NETHER_BLOCK_ENUM)
#undef NETHER_BLOCK_ENUM
    NETHER_DOOR_FIRST,
    NETHER_BUTTON_FIRST = NETHER_DOOR_FIRST + 2 * 64,
    NETHER_ARCH_FIRST = NETHER_BUTTON_FIRST + 2 * 24,
    RESPAWN_ANCHOR_CHARGED_1 = NETHER_ARCH_FIRST + 4 * 10,
    RESPAWN_ANCHOR_CHARGED_2, RESPAWN_ANCHOR_CHARGED_3, RESPAWN_ANCHOR_CHARGED_4,
    NETHER_WART_CROP_0, NETHER_WART_CROP_1, NETHER_WART_CROP_2,
    LAPIS_ORE, DEEPSLATE_LAPIS_ORE, BOOKSHELF, IRON_BLOCK, ENCHANTING_TABLE, ANVIL, CHIPPED_ANVIL, DAMAGED_ANVIL, FROSTED_ICE,
    ANVIL_EAST, CHIPPED_ANVIL_EAST, DAMAGED_ANVIL_EAST,
    GRINDSTONE_STATE_FIRST,
    GRINDSTONE_STATE_LAST = GRINDSTONE_STATE_FIRST + 10,
    REDSTONE_FIRST,
    REDSTONE_LAST = REDSTONE_FIRST + static_cast<uint16_t>(Redstone::NativeBlock::Count) - 1,
    WALL_TORCH_NORTH, WALL_TORCH_SOUTH, WALL_TORCH_EAST, WALL_TORCH_WEST,
    AMETHYST_CLUSTER_DOWN, AMETHYST_CLUSTER_NORTH, AMETHYST_CLUSTER_SOUTH,
    AMETHYST_CLUSTER_EAST, AMETHYST_CLUSTER_WEST,
    QUARTZ_CLUSTER_DOWN, QUARTZ_CLUSTER_NORTH, QUARTZ_CLUSTER_SOUTH,
    QUARTZ_CLUSTER_EAST, QUARTZ_CLUSTER_WEST,
    COUNT,
    POPPY        = FLOWER
};

// ── Face direction ────────────────────────────────────────────────────

enum class FaceDir : uint8_t {
    TOP    = 0,
    BOTTOM = 1,
    FRONT  = 2,
    BACK   = 3,
    RIGHT  = 4,
    LEFT   = 5
};

constexpr int FACE_COUNT = 6;

// ── Block properties ──────────────────────────────────────────────────

enum class RenderShape : uint8_t {
    Cube,
    Cross,
    SnowLayer,
    Fluid,
    Bed,
    Slab,
    Stair,
    Spike,
    CeilingCross,
    Door,
    Button,
    Boxes
};

enum class BedPart : uint8_t { Foot, Head };
enum class BedDirection : uint8_t { North, East, South, West };
enum class ArchitecturalMaterial : uint8_t {
    Planks, Cobblestone, Terracotta, Sunstone, Cloudstone, Crimson, Warped, NetherBricks, Blackstone, Count
};
enum class BlockHalf : uint8_t { Bottom, Top };

struct ArchitecturalBlockState {
    uint16_t family = 0;
    ArchitecturalMaterial material = ArchitecturalMaterial::Planks;
    RenderShape shape = RenderShape::Cube;
    BlockHalf half = BlockHalf::Bottom;
    BedDirection direction = BedDirection::North;
};

struct BlockCollisionBox {
    glm::vec3 min{0.0f};
    glm::vec3 max{1.0f};
};

struct BlockCollisionBoxes {
    std::array<BlockCollisionBox, 16> boxes{};
    uint8_t count = 0;
};

enum class RenderLayer : uint8_t {
    Opaque,
    Cutout,
    Translucent
};

struct BlockProperties {
    BlockId   id;
    std::string name;
    glm::vec3 color;       // base RGB (0..1)
    bool      solid;
    bool      transparent;
    RenderShape shape = RenderShape::Cube;
    RenderLayer layer = RenderLayer::Opaque;
    float alpha = 1.0f;
};

// Lighting is deliberately independent from render transparency.  For
// example, leaves and water transmit light but attenuate it.
uint8_t getLightEmission(BlockId id, const Plugins::ContentState& registry = Plugins::content());
uint8_t getLightDampening(BlockId id, const Plugins::ContentState& registry = Plugins::content());

// Material tiles in the dynamically sized shared block atlas.
enum class BlockTexture : uint16_t {
    Dirt, GrassTop, GrassSide, Stone, OakLog, LogTop, Leaves, Sand,
    Bedrock, Water, Snow, Planks, Deepslate, CactusSide, CactusTop,
    CoalOre, IronOre, GoldOre, DiamondOre, Lava, Ice, Gravel, Clay,
    RedSand, Terracotta, PodzolTop, Moss, TallGrass, Flower, Reeds,
    BirchLog, BirchLeaves, SpruceLog, SpruceLeaves, JungleLog,
    JungleLeaves, AcaciaLog, AcaciaLeaves,
    Cobblestone, CraftingTable, Furnace, Chest, Torch, WhiteWool,
    WhiteBed, Farmland, WetFarmland, WheatYoung, WheatMiddle, WheatMature,
    OakSapling, BirchSapling, SpruceSapling, JungleSapling, AcaciaSapling,
    SnowLayer, Fire, Glass, Tnt, Obsidian, Dandelion, BlueOrchid, Allium,
    OxeyeDaisy, SunflowerBottom, SunflowerTop, Cloud,
    Limestone, Basalt, Tuff, CoarseDirt, Mud, PackedIce, BlackSand, Granite,
    AetherGrassTop, AetherGrassSide, AetherSoil, Cloudstone, Sunstone,
    SkyrootLog, SkyrootLogTop, SkyrootLeaves, StarCrystal, Starflower,
    CloudBloom, Glowshroom,
    DripstoneBlock, PointedDripstone, Calcite, HangingRoots, GlowFern,
    ResonantCrystal, SulfurCrust,
    EmeraldOre, DeepslateEmeraldOre, Composter, FletchingTable, Loom,
    Cauldron, BlastFurnace, SmithingTable, Grindstone,
    BirchLogTop, SpruceLogTop, JungleLogTop, AcaciaLogTop, CraftingTableTop,
    CraftingTableSide, CraftingTableBottom, FurnaceTop, FurnaceSide, FurnaceBottom,
    ChestTop, ChestSide, ChestBottom, ComposterTop, ComposterSide, ComposterBottom,
    FletchingTableTop, FletchingTableSide, FletchingTableBottom, LoomTop, LoomSide,
    LoomBottom, CauldronTop, CauldronSide, CauldronBottom, BlastFurnaceTop,
    BlastFurnaceSide, BlastFurnaceBottom, SmithingTableTop, SmithingTableSide,
    SmithingTableBottom, GrindstoneTop, GrindstoneSide, GrindstoneBottom, WhiteBedTop,
    WhiteBedSide, WhiteBedBottom, TntTop, TntSide, TntBottom,
    StoneBricks,
    MossyStoneBricks,
    CrackedStoneBricks,
    ChiseledStoneBricks,
    Bricks,
    PolishedGranite,
    PolishedBasalt,
    PolishedLimestone,
    PolishedTuff,
    DeepslateBricks,
    Sandstone,
    CutSandstone,
    SmoothSandstone,
    RedWool,
    YellowWool,
    BlueWool,
    GreenWool,
    BlackWool,
    RootedDirt,
    LeafLitterSoil,
    Peat,
    Silt,
    DryGrassBlock,
    Permafrost,
    BlueIce,
    Shale,
    RedSandstone,
    OchreTerracotta,
    WhiteTerracotta,
    VolcanicAsh,
    CoralRock,
    Fern,
    DeadBush,
    DryGrass,
    BrownMushroom,
    RedMushroom,
    Lavender,
    Bellflower,
    AlpineFlower,
    TropicalFlower,
    Cattail,
    BeachGrass,
    DryGrassSide, LeafLitterSide,
    Andesite,
    Diorite,
    Gneiss,
    Marble,
    Laterite,
    RedClay,
    CrackedMud,
    SaltCrust,
    Clover,
    Heather,
    WildMint,
    Nettle,
    DesertFlower,
    SmallCactus,
    ReedFlower,
    TundraMoss,
    FallenTwigs,
    JungleFern,
    CaveMoss,
    WetLimestone,
    Gypsum,
    AmethystBlock,
    QuartzBlock,
    IronStainedRock,
    SulfurRock,
    AmethystCluster,
    QuartzCluster,
    CaveGlowshroom,
    Moonstone, Skystone, AetherMoss, GlimmerSilt, StarCrystalOre, SkyrootPlanks, CloudstoneBricks, SunstoneBricks, MoonstoneBricks, StarCrystalLamp, SkyFern, DawnBell, Moonflower, GlimmerReed, CloudberryBush, HangingCloudVine,
    Barrel, Lectern, CartographyTable, BrewingStand, Smoker, Stonecutter,
    BirchPlanks, SprucePlanks, JunglePlanks, AcaciaPlanks,
    OakDoorBottom, OakDoorTop, BirchDoorBottom, BirchDoorTop,
    SpruceDoorBottom, SpruceDoorTop, JungleDoorBottom, JungleDoorTop,
    AcaciaDoorBottom, AcaciaDoorTop, SkyrootDoorBottom, SkyrootDoorTop,
    IronDoorBottom, IronDoorTop,
#define NETHER_TEXTURE_ENUM(id,key,label,r,g,b,shape,light) id,
    MC_NETHER_BLOCKS(NETHER_TEXTURE_ENUM)
#undef NETHER_TEXTURE_ENUM
    CrimsonDoorBottom, CrimsonDoorTop, WarpedDoorBottom, WarpedDoorTop,
    LAPIS_ORE, DEEPSLATE_LAPIS_ORE, BOOKSHELF, IRON_BLOCK, ENCHANTING_TABLE, ANVIL, CHIPPED_ANVIL, DAMAGED_ANVIL, FROSTED_ICE,
#define REDSTONE_TEXTURE_ENUM(id,key) id,
    MC_REDSTONE_TEXTURES(REDSTONE_TEXTURE_ENUM)
#undef REDSTONE_TEXTURE_ENUM
    Count
};

// Global registry (defined in Block.cpp)
extern const std::array<BlockProperties, static_cast<size_t>(BlockId::COUNT)> BLOCK_TABLE;

// Quick lookup
const BlockProperties& getBlockProps(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool isValidBlockId(BlockId id, const Plugins::ContentState& registry = Plugins::content());

uint32_t blockSemanticTags(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool isLeafBlock(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool isSemanticPlant(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool hasNaturalRockTag(BlockId id, const Plugins::ContentState& registry = Plugins::content());
std::optional<bool> semanticPlantSupport(BlockId plant, BlockId soil, const Plugins::ContentState& registry = Plugins::content());

// Face data uses additive bands so shaders can retain leaf lighting while
// distinguishing foliage that must preserve its authored cutout silhouette.
inline float blockFaceRenderData(BlockId id, FaceDir face,
                                 const Plugins::ContentState& registry = Plugins::content()) {
    constexpr float LEAF_FACE_OFFSET = 16.0f;
    constexpr float ALWAYS_CUTOUT_LEAF_FACE_OFFSET = 32.0f;
    if (id == BlockId::JUNGLE_LEAVES)
        return static_cast<float>(face) + ALWAYS_CUTOUT_LEAF_FACE_OFFSET;
    return static_cast<float>(face) + (isLeafBlock(id, registry) ? LEAF_FACE_OFFSET : 0.0f);
}

inline bool isSolid(BlockId id, const Plugins::ContentState& registry = Plugins::content()) {
    return getBlockProps(id, registry).solid;
}

bool isBed(BlockId id);
inline BlockId pointedDripstoneForPlacementFace(int faceY) {
    return faceY < 0 ? BlockId::POINTED_DRIPSTONE_DOWN
         : faceY > 0 ? BlockId::POINTED_DRIPSTONE_UP : BlockId::AIR;
}
bool isVillagerWorkstation(BlockId id);
bool decodeBed(BlockId id, BedPart& part, BedDirection& direction);
BlockId bedBlock(BedPart part, BedDirection direction);
glm::ivec3 bedDirectionOffset(BedDirection direction);
BedDirection bedDirectionFromHorizontal(const glm::vec2& direction);
glm::ivec3 bedPartnerOffset(BlockId id);
bool decodeArchitecturalBlock(BlockId id, ArchitecturalBlockState& state, const Plugins::ContentState& registry = Plugins::content());
BlockId slabBlock(ArchitecturalMaterial material, BlockHalf half);
BlockId stairBlock(ArchitecturalMaterial material, BlockHalf half,
                   BedDirection direction);
BlockId architecturalBaseBlock(ArchitecturalMaterial material);
BlockCollisionBoxes blockCollisionBoxes(BlockId id, const Plugins::ContentState& registry = Plugins::content());
float blockCollisionHeight(BlockId id, const Plugins::ContentState& registry = Plugins::content());
inline bool isFullCollisionBlock(BlockId id, const Plugins::ContentState& registry = Plugins::content()) {
    const BlockCollisionBoxes boxes = blockCollisionBoxes(id, registry);
    if (boxes.count != 1) return false;
    const BlockCollisionBox& box = boxes.boxes[0];
    return box.min.x <= 0.0f && box.min.y <= 0.0f && box.min.z <= 0.0f &&
           box.max.x >= 1.0f && box.max.y >= 1.0f && box.max.z >= 1.0f;
}
bool pointInsideBlockCollision(BlockId id, float localY, const Plugins::ContentState& registry = Plugins::content());
bool pointInsideBlockCollision(BlockId id, const glm::vec3& localPosition, const Plugins::ContentState& registry = Plugins::content());

BlockTexture getFaceTexture(BlockId id, FaceDir face);
uint16_t getAtlasTextureIndex(BlockTexture texture);
const std::vector<uint8_t>& naturalSurfaceTypes();
uint16_t getFaceTextureIndex(BlockId id, FaceDir face,
                             const Plugins::ContentState& registry = Plugins::content());
const char* getBlockTextureAssetName(BlockTexture texture);
bool loadTextureAssetDefinitions(
    const std::filesystem::path& atlasMetadataPath,
    const std::filesystem::path& blockDefinitionsPath,
    const std::filesystem::path& itemDefinitionsPath);

bool isFarmland(BlockId id);
uint8_t farmlandMoisture(BlockId id);
BlockId farmlandForMoisture(uint8_t moisture);
bool isSapling(BlockId id);
bool isWater(BlockId id);
bool isLava(BlockId id);
inline bool isFluid(BlockId id) { return isWater(id) || isLava(id); }

// Java-style fluid state decoded from the compact BlockId representation.
// amount is 1..8 for a fluid; sources and falling states both carry amount 8.
struct FluidStateInfo {
    bool lava = false;
    uint8_t amount = 0;
    bool source = false;
    bool falling = false;
};

std::optional<FluidStateInfo> decodeFluidState(BlockId id);
bool isFallingFluid(BlockId id);
uint8_t fluidAmount(BlockId id);
uint8_t fluidLevel(BlockId id);
BlockId fluidBlockFromAmount(bool lava, uint8_t amount, bool falling = false);
BlockId fluidBlock(bool lava, uint8_t level);
float fluidSurfaceHeight(BlockId id);
bool isReplaceableByFluid(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool isFlower(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool isSunflower(BlockId id);
uint8_t fireEncouragement(BlockId id, const Plugins::ContentState& registry = Plugins::content());
uint8_t burnOdds(BlockId id, const Plugins::ContentState& registry = Plugins::content());
inline bool isFlammable(BlockId id, const Plugins::ContentState& registry = Plugins::content()) { return fireEncouragement(id, registry) > 0; }
bool shouldRenderCubeFace(BlockId current, BlockId neighbor,
                          const Plugins::ContentState& registry = Plugins::content());

// ── Face direction offset vectors ─────────────────────────────────────

extern const std::array<glm::ivec3, 6> FACE_OFFSETS;

// ── Unit cube geometry ────────────────────────────────────────────────
// 8 corners of a 1×1×1 cube at origin
extern const std::array<glm::vec3, 8> CUBE_CORNERS;

// 6 faces × 6 vertex indices (2 triangles per face, CCW winding from outside)
extern const std::array<std::array<int, 6>, 6> FACE_INDICES;

// Wireframe cube — 12 line segments = 24 vertices
extern const std::array<glm::vec3, 24> WIRE_CUBE_VERTICES;

// State IDs remain in chunk memory and saves, just like beds and stairs.
enum class DoorMaterial : uint8_t { Oak, Birch, Spruce, Jungle, Acacia, Skyroot, Iron, Crimson, Warped };
struct DoorState {
    uint16_t family = 0;
    DoorMaterial material = DoorMaterial::Oak;
    BedDirection direction = BedDirection::North;
    bool rightHinge = false, open = false, powered = false, upper = false;
};
struct ButtonState {
    uint16_t family = 0;
    DoorMaterial material = DoorMaterial::Oak; // Iron denotes stone buttons.
    FaceDir attachment = FaceDir::BACK; // face normal pointing away from support
    BedDirection direction = BedDirection::North;
    bool pressed = false;
};
bool decodeDoor(BlockId id, DoorState& state, const Plugins::ContentState& registry = Plugins::content());
BlockId doorBlock(const DoorState& state);
bool decodeButton(BlockId id, ButtonState& state, const Plugins::ContentState& registry = Plugins::content());
BlockId buttonBlock(const ButtonState& state);
glm::ivec3 faceOffset(FaceDir face);
// Facing always points out of the supporting block, into the occupied cell.
constexpr bool isTorch(BlockId id) {
    return id == BlockId::TORCH ||
        (id >= BlockId::WALL_TORCH_NORTH && id <= BlockId::WALL_TORCH_WEST);
}
constexpr BlockId decorationBase(BlockId id) {
    if (isTorch(id)) return BlockId::TORCH;
    if (id >= BlockId::AMETHYST_CLUSTER_DOWN && id <= BlockId::AMETHYST_CLUSTER_WEST)
        return BlockId::AMETHYST_CLUSTER;
    if (id >= BlockId::QUARTZ_CLUSTER_DOWN && id <= BlockId::QUARTZ_CLUSTER_WEST)
        return BlockId::QUARTZ_CLUSTER;
    return id;
}
BlockId orientedDecoration(BlockId base, FaceDir face);
std::optional<FaceDir> torchFace(BlockId id);
std::optional<FaceDir> attachmentFace(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool supportsAttachment(BlockId support, BlockId attached, FaceDir face, const Plugins::ContentState& registry = Plugins::content());
BlockCollisionBoxes blockSelectionBoxes(BlockId id, const Plugins::ContentState& registry = Plugins::content());
BlockId woodPlanks(DoorMaterial material);

BlockId architecturalStateBlock(const ArchitecturalBlockState& state);
BlockId architecturalFullBlock(const ArchitecturalBlockState& state, const Plugins::ContentState& registry = Plugins::content());
bool sameArchitecturalFamily(const ArchitecturalBlockState&, const ArchitecturalBlockState&);
bool sameDoorFamily(const DoorState&, const DoorState&);
bool doorManualOpen(const DoorState&, const Plugins::ContentState& registry = Plugins::content());
bool doorVillagerOpen(const DoorState&, const Plugins::ContentState& registry = Plugins::content());
bool buttonArrowTrigger(const ButtonState&, const Plugins::ContentState& registry = Plugins::content());
uint32_t buttonReleaseTicks(const ButtonState&, const Plugins::ContentState& registry = Plugins::content());
BlockCollisionBoxes blockModelBoxes(BlockId id, const Plugins::ContentState& registry = Plugins::content());

struct BlockModelFace {BlockCollisionBox box;FaceDir face;};
std::vector<BlockModelFace> blockModelFaces(BlockId id, const Plugins::ContentState& registry = Plugins::content());
bool blockSupportsFace(BlockId id, FaceDir face, const Plugins::ContentState& registry = Plugins::content());

inline bool isNetherWart(BlockId id) {
    return id==BlockId::NETHER_WART||(id>=BlockId::NETHER_WART_CROP_0&&id<=BlockId::NETHER_WART_CROP_2);
}
inline int respawnAnchorCharge(BlockId id) {
    if(id==BlockId::RESPAWN_ANCHOR)return 0;
    if(id>=BlockId::RESPAWN_ANCHOR_CHARGED_1&&id<=BlockId::RESPAWN_ANCHOR_CHARGED_4)
        return 1+static_cast<uint16_t>(id)-static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_1);
    return -1;
}
inline BlockId respawnAnchorBlock(int charge) {
    return charge<=0?BlockId::RESPAWN_ANCHOR:static_cast<BlockId>(static_cast<uint16_t>(BlockId::RESPAWN_ANCHOR_CHARGED_1)+std::min(charge,4)-1);
}

inline bool isAnvil(BlockId id) {
    return (id >= BlockId::ANVIL && id <= BlockId::DAMAGED_ANVIL) ||
           (id >= BlockId::ANVIL_EAST && id <= BlockId::DAMAGED_ANVIL_EAST);
}
inline bool isGravityBlock(BlockId id) {
    return isAnvil(id) || id==BlockId::SAND || id==BlockId::RED_SAND ||
        id==BlockId::BLACK_SAND || id==BlockId::GRAVEL;
}
inline unsigned anvilDamage(BlockId id) {
    return static_cast<uint16_t>(id) - static_cast<uint16_t>(id >= BlockId::ANVIL_EAST ? BlockId::ANVIL_EAST : BlockId::ANVIL);
}
inline bool isGrindstone(BlockId id) {
    return id == BlockId::GRINDSTONE || (id >= BlockId::GRINDSTONE_STATE_FIRST && id <= BlockId::GRINDSTONE_STATE_LAST);
}
inline unsigned grindstoneState(BlockId id) {
    return id == BlockId::GRINDSTONE ? 0 : static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::GRINDSTONE_STATE_FIRST) + 1;
}
inline BlockId grindstoneBlock(unsigned state) {
    return !state ? BlockId::GRINDSTONE : static_cast<BlockId>(static_cast<uint16_t>(BlockId::GRINDSTONE_STATE_FIRST) + state - 1);
}
