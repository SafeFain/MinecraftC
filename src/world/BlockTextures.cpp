#include "plugins/AtlasQueries.h"
#include "plugins/ContentQueries.h"
#include "world/BiomeBlockLogic.h"
#include "world/Block.h"
#include "world/BlockTextureDefinitions.h"
#include "world/RedstoneBlocks.h"
#include "core/AssetStore.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <regex>
#include <sstream>
#include <unordered_map>

namespace {
constexpr size_t TEXTURE_COUNT = static_cast<size_t>(BlockTexture::Count);
BlockTextureDefinitions g_textureDefinitions = [] {
    BlockTextureDefinitions result;
    for (size_t i = 0; i < result.slots.size(); ++i) result.slots[i] = static_cast<uint16_t>(i);
    return result;
}();

constexpr std::array<const char*, TEXTURE_COUNT> TEXTURE_ASSET_NAMES = {{
    "dirt", "grass_top", "grass_side", "stone", "oak_log", "oak_log_top",
    "leaves", "sand", "bedrock", "water", "snow", "oak_planks",
    "deepslate", "cactus_side", "cactus_top", "coal_ore", "iron_ore",
    "gold_ore", "diamond_ore", "lava", "ice", "gravel", "clay",
    "red_sand", "terracotta", "podzol_top", "moss", "tall_grass",
    "flower", "reeds", "birch_log", "birch_leaves", "spruce_log",
    "spruce_leaves", "jungle_log", "jungle_leaves", "acacia_log",
    "acacia_leaves", "cobblestone", "crafting_table", "furnace", "chest",
    "torch", "white_wool", "white_bed", "farmland", "wet_farmland",
    "wheat_young", "wheat_middle", "wheat_mature", "oak_sapling",
    "birch_sapling", "spruce_sapling", "jungle_sapling", "acacia_sapling",
    "snow_layer", "fire", "glass", "tnt", "obsidian", "dandelion",
    "blue_orchid", "allium", "oxeye_daisy", "sunflower_bottom",
    "sunflower_top", "cloud", "limestone", "basalt", "tuff",
    "coarse_dirt", "mud", "packed_ice", "black_sand", "granite",
    "aether_grass_top", "aether_grass_side", "aether_soil", "cloudstone",
    "sunstone", "skyroot_log", "skyroot_log_top", "skyroot_leaves",
    "star_crystal", "starflower", "cloud_bloom", "glowshroom",
    "dripstone_block", "pointed_dripstone", "calcite", "hanging_roots",
    "glow_fern", "resonant_crystal", "sulfur_crust",
    "emerald_ore", "deepslate_emerald_ore", "composter",
    "fletching_table", "loom", "cauldron", "blast_furnace",
    "smithing_table", "grindstone",
    "birch_log_top", "spruce_log_top", "jungle_log_top", "acacia_log_top",
    "crafting_table_top", "crafting_table_side", "crafting_table_bottom", "furnace_top",
    "furnace_side", "furnace_bottom", "chest_top", "chest_side", "chest_bottom",
    "composter_top", "composter_side", "composter_bottom", "fletching_table_top",
    "fletching_table_side", "fletching_table_bottom", "loom_top", "loom_side",
    "loom_bottom", "cauldron_top", "cauldron_side", "cauldron_bottom",
    "blast_furnace_top", "blast_furnace_side", "blast_furnace_bottom",
    "smithing_table_top", "smithing_table_side", "smithing_table_bottom",
    "grindstone_top", "grindstone_side", "grindstone_bottom", "white_bed_top",
    "white_bed_side", "white_bed_bottom", "tnt_top", "tnt_side", "tnt_bottom",
    "stone_bricks", "mossy_stone_bricks", "cracked_stone_bricks", "chiseled_stone_bricks", "bricks", "polished_granite", "polished_basalt", "polished_limestone", "polished_tuff", "deepslate_bricks", "sandstone", "cut_sandstone", "smooth_sandstone", "red_wool", "yellow_wool", "blue_wool", "green_wool", "black_wool",
    "rooted_dirt", "leaf_litter_soil", "peat", "silt", "dry_grass_block", "permafrost", "blue_ice", "shale", "red_sandstone", "ochre_terracotta", "white_terracotta", "volcanic_ash", "coral_rock", "fern", "dead_bush", "dry_grass", "brown_mushroom", "red_mushroom", "lavender", "bellflower", "alpine_flower", "tropical_flower", "cattail", "beach_grass",
    "dry_grass_side", "leaf_litter_side",
    "andesite", "diorite", "gneiss", "marble", "laterite", "red_clay", "cracked_mud", "salt_crust", "clover", "heather", "wild_mint", "nettle", "desert_flower", "small_cactus", "reed_flower", "tundra_moss", "fallen_twigs", "jungle_fern", "cave_moss", "wet_limestone", "gypsum", "amethyst_block", "quartz_block", "iron_stained_rock", "sulfur_rock", "amethyst_cluster", "quartz_cluster", "cave_glowshroom",
    "moonstone", "skystone", "aether_moss", "glimmer_silt", "star_crystal_ore", "skyroot_planks", "cloudstone_bricks", "sunstone_bricks", "moonstone_bricks", "star_crystal_lamp", "sky_fern", "dawn_bell", "moonflower", "glimmer_reed", "cloudberry_bush", "hanging_cloud_vine",
    "barrel", "lectern", "cartography_table", "brewing_stand", "smoker", "stonecutter",
    "birch_planks", "spruce_planks", "jungle_planks", "acacia_planks",
    "oak_door_bottom", "oak_door_top", "birch_door_bottom", "birch_door_top",
    "spruce_door_bottom", "spruce_door_top", "jungle_door_bottom", "jungle_door_top",
    "acacia_door_bottom", "acacia_door_top", "skyroot_door_bottom", "skyroot_door_top",
    "iron_door_bottom", "iron_door_top",
#define NETHER_TEXTURE_NAME(id,key,name,r,g,b,shape,light) key,
    MC_NETHER_BLOCKS(NETHER_TEXTURE_NAME)
#undef NETHER_TEXTURE_NAME
    "crimson_door_bottom","crimson_door_top","warped_door_bottom","warped_door_top",
    "lapis_ore", "deepslate_lapis_ore", "bookshelf", "iron_block", "enchanting_table", "anvil", "chipped_anvil", "damaged_anvil", "frosted_ice",
#define REDSTONE_TEXTURE_NAME(id,key) key,
    MC_REDSTONE_TEXTURES(REDSTONE_TEXTURE_NAME)
#undef REDSTONE_TEXTURE_NAME
}};

const std::unordered_map<std::string, BlockTexture>& textureNames() {
    static const std::unordered_map<std::string, BlockTexture> names = [] {
        std::unordered_map<std::string, BlockTexture> result;
        for (size_t i = 0; i < TEXTURE_ASSET_NAMES.size(); ++i)
            result.emplace(TEXTURE_ASSET_NAMES[i], static_cast<BlockTexture>(i));
        return result;
    }();
    return names;
}

const std::unordered_map<std::string, BlockId>& blockNames() {
    static const std::unordered_map<std::string, BlockId> names = [] {
        std::unordered_map<std::string, BlockId> result;
        for (size_t i = 1; i < static_cast<size_t>(BlockId::COUNT); ++i) {
            std::string key;
            for (unsigned char character : BLOCK_TABLE[i].name) {
                if (std::isalnum(character))
                    key.push_back(static_cast<char>(std::tolower(character)));
                else if (!key.empty() && key.back() != '_') key.push_back('_');
            }
            result.emplace(key, static_cast<BlockId>(i));
        }
#define NETHER_BLOCK_NAME(id,key,label,r,g,b,shape,light) result[key]=BlockId::id;
        MC_NETHER_BLOCKS(NETHER_BLOCK_NAME)
#undef NETHER_BLOCK_NAME
        constexpr const char* names[]={"crimson","warped","nether_brick","blackstone"};
        for(int i=0;i<4;++i) {
            const auto material=static_cast<ArchitecturalMaterial>(5+i);
            result[std::string(names[i])+"_slab"]=slabBlock(material,BlockHalf::Bottom);
            result[std::string(names[i])+"_stairs"]=stairBlock(material,BlockHalf::Bottom,BedDirection::North);
        }
#define REDSTONE_BLOCK_NAME(id,key,label) if(const auto placed=Redstone::namedBlock(key))result[key]=Redstone::worldBlock(*placed);
        MC_REDSTONE_ITEMS(REDSTONE_BLOCK_NAME)
#undef REDSTONE_BLOCK_NAME
        Redstone::State dust;result["redstone_dust"]=Redstone::block(dust);
        result["wood"] = BlockId::WOOD;
        result["planks"] = BlockId::PLANKS;
        result["cactus_block"] = BlockId::CACTUS_BLOCK;
        result["podzol"] = BlockId::PODZOL;
        result["wet_farmland"] = BlockId::FARMLAND_7;
        result["wheat_young"] = BlockId::WHEAT_0;
        result["wheat_middle"] = BlockId::WHEAT_4;
        result["wheat_mature"] = BlockId::WHEAT_7;
        result["poppy"] = BlockId::FLOWER;
        for (uint8_t level = 1; level <= 7; ++level) {
            result["flowing_water_" + std::to_string(level)] = fluidBlock(false, level);
            result["flowing_lava_" + std::to_string(level)] = fluidBlock(true, level);
        }
        return result;
    }();
    return names;
}

std::string readTextFile(const std::filesystem::path& path) {
#ifdef MINECRAFTC_WORLD_ONLY
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
#else
    try{return AssetStore::readTextPath(path);}catch(const std::exception&){return {};}
#endif
}

bool quotedField(const std::string& object, const char* field, std::string& value) {
    const std::regex expression(std::string("\\\"") + field +
                                "\\\"\\s*:\\s*\\\"([^\\\"]+)\\\"");
    std::smatch match;
    if (!std::regex_search(object, match, expression)) return false;
    value = match[1].str();
    return true;
}
}

static BlockTexture resolveFace(BlockId id, FaceDir face, const BlockTextureDefinitions& definitions,
                                const Plugins::ContentState& registry) {
    id = decorationBase(id);
    if(const auto s=Redstone::blockState(id)) {
        const auto dir=static_cast<Redstone::Face>(face);
        switch(s->kind) {
            case Redstone::Kind::Dust:return !s->power?BlockTexture::RedstoneDust:s->power==15?BlockTexture::RedstoneDustOn:static_cast<BlockTexture>(unsigned(BlockTexture::RedstoneDust1)+s->power-1);
            case Redstone::Kind::Lever:return BlockTexture::Lever;
            case Redstone::Kind::Torch:return s->power?BlockTexture::RedstoneTorch:BlockTexture::RedstoneTorchOff;
            case Redstone::Kind::Repeater:return s->power?BlockTexture::RedstoneRepeaterOn:BlockTexture::RedstoneRepeater;
            case Redstone::Kind::Comparator:return s->power?BlockTexture::RedstoneComparatorOn:BlockTexture::RedstoneComparator;
            case Redstone::Kind::Observer:return dir==s->facing?(s->power?BlockTexture::ObserverBackOn:BlockTexture::ObserverBack):dir==Redstone::opposite(s->facing)?BlockTexture::ObserverFace:BlockTexture::Observer;
            case Redstone::Kind::Piston:return dir==s->facing?(s->alternate?BlockTexture::StickyPistonTop:BlockTexture::PistonTop):BlockTexture::PistonSide;
            case Redstone::Kind::Lamp:return s->power?BlockTexture::RedstoneLampOn:BlockTexture::RedstoneLamp;
            case Redstone::Kind::Block:return BlockTexture::RedstoneBlock;
        }
    }
    if(Redstone::native(id)) {
        const auto slot=Redstone::nativeSlot(id);
        if(Redstone::pistonHead(slot)) {
            const auto n=unsigned(slot)-unsigned(Redstone::NativeBlock::PISTON_HEAD_FIRST);
            if(static_cast<Redstone::Face>(face)==static_cast<Redstone::Face>(n%6))return n>=6?BlockTexture::StickyPistonTop:BlockTexture::PistonTop;
            return BlockTexture::PistonSide;
        }
        if(Redstone::ore(slot))return (unsigned(slot)-unsigned(Redstone::NativeBlock::REDSTONE_ORE))%2?BlockTexture::DeepslateRedstoneOre:BlockTexture::RedstoneOre;
    }
    if (id >= BlockId::ANVIL_EAST && id <= BlockId::DAMAGED_ANVIL_EAST) id = static_cast<BlockId>(static_cast<uint16_t>(BlockId::ANVIL) + anvilDamage(id));
    if (id >= BlockId::GRINDSTONE_STATE_FIRST && id <= BlockId::GRINDSTONE_STATE_LAST) id = BlockId::GRINDSTONE;
    if(respawnAnchorCharge(id)>0)return BlockTexture::RESPAWN_ANCHOR;
    if(isNetherWart(id))return BlockTexture::NETHER_WART;
    switch(id) {
#define NETHER_FACE(id,key,label,r,g,b,shape,light) case BlockId::id: return BlockTexture::id;
        MC_NETHER_BLOCKS(NETHER_FACE)
#undef NETHER_FACE
        default: break;
    }
    if (const auto* b=Plugins::pluginBlock(id)) {
        const auto found=textureNames().find(b->materials.at(static_cast<size_t>(face)));
        return found==textureNames().end()?BlockTexture::Stone:found->second;
    }
    if (definitions.facesReady) {
        const BlockTexture defined = definitions.faces[static_cast<size_t>(id)]
                                                       [static_cast<size_t>(face)];
        if (defined != BlockTexture::Count) return defined;
    }
    if (id == BlockId::BOOKSHELF && (face == FaceDir::TOP || face == FaceDir::BOTTOM)) return BlockTexture::Planks;
    if (id >= BlockId::LAPIS_ORE && id <= BlockId::FROSTED_ICE) return static_cast<BlockTexture>(static_cast<uint16_t>(BlockTexture::LAPIS_ORE) + static_cast<uint16_t>(id) - static_cast<uint16_t>(BlockId::LAPIS_ORE));
    DoorState door; ButtonState button;
    if (decodeDoor(id, door, registry)) return static_cast<BlockTexture>(
        (door.material>=DoorMaterial::Crimson?static_cast<uint16_t>(BlockTexture::CrimsonDoorBottom)-14:static_cast<uint16_t>(BlockTexture::OakDoorBottom)) +
        static_cast<uint8_t>(door.material) * 2 + (door.upper ? 1 : 0));
    if (decodeButton(id, button, registry)) return resolveFace(
        button.material == DoorMaterial::Iron ? BlockId::STONE : woodPlanks(button.material), face, definitions, registry);
    switch (id) {
        case BlockId::BIRCH_PLANKS: return BlockTexture::BirchPlanks;
        case BlockId::SPRUCE_PLANKS: return BlockTexture::SprucePlanks;
        case BlockId::JUNGLE_PLANKS: return BlockTexture::JunglePlanks;
        case BlockId::ACACIA_PLANKS: return BlockTexture::AcaciaPlanks;
        default: break;
    }
    ArchitecturalBlockState architectural;
    if (decodeArchitecturalBlock(id, architectural))
        return resolveFace(architecturalBaseBlock(architectural.material), face, definitions, registry);
    if (isBed(id)) return face == FaceDir::TOP ? BlockTexture::WhiteBedTop :
                          face == FaceDir::BOTTOM ? BlockTexture::WhiteBedBottom :
                          BlockTexture::WhiteBedSide;
    const bool top = face == FaceDir::TOP;
    const bool bottom = face == FaceDir::BOTTOM;
    switch (id) {

        case BlockId::GRASS:
            return top ? BlockTexture::GrassTop :
                   bottom ? BlockTexture::Dirt : BlockTexture::GrassSide;
        case BlockId::DIRT:          return BlockTexture::Dirt;
        case BlockId::STONE:         return BlockTexture::Stone;
        case BlockId::WOOD:          return top || bottom ? BlockTexture::LogTop : BlockTexture::OakLog;
        case BlockId::LEAVES:        return BlockTexture::Leaves;
        case BlockId::SAND:          return BlockTexture::Sand;
        case BlockId::BEDROCK:       return BlockTexture::Bedrock;
        case BlockId::WATER:         return BlockTexture::Water;
        case BlockId::SNOW:          return BlockTexture::Snow;
        case BlockId::PLANKS:        return BlockTexture::Planks;
        case BlockId::DEEPSLATE:     return BlockTexture::Deepslate;
        case BlockId::CACTUS_BLOCK:  return top || bottom ? BlockTexture::CactusTop : BlockTexture::CactusSide;
        case BlockId::COAL_ORE:      return BlockTexture::CoalOre;
        case BlockId::IRON_ORE:      return BlockTexture::IronOre;
        case BlockId::GOLD_ORE:      return BlockTexture::GoldOre;
        case BlockId::DIAMOND_ORE:   return BlockTexture::DiamondOre;
        case BlockId::EMERALD_ORE:   return BlockTexture::EmeraldOre;
        case BlockId::DEEPSLATE_EMERALD_ORE:
            return BlockTexture::DeepslateEmeraldOre;
        case BlockId::LAVA:          return BlockTexture::Lava;
        case BlockId::ICE:           return BlockTexture::Ice;
        case BlockId::GRAVEL:        return BlockTexture::Gravel;
        case BlockId::CLAY:          return BlockTexture::Clay;
        case BlockId::RED_SAND:      return BlockTexture::RedSand;
        case BlockId::TERRACOTTA:    return BlockTexture::Terracotta;
        case BlockId::PODZOL:        return top ? BlockTexture::PodzolTop : BlockTexture::Dirt;
        case BlockId::MOSS:          return BlockTexture::Moss;
        case BlockId::TALL_GRASS:    return BlockTexture::TallGrass;
        case BlockId::FLOWER:        return BlockTexture::Flower;
        case BlockId::REEDS:         return BlockTexture::Reeds;
        case BlockId::BIRCH_WOOD:    return top || bottom ? BlockTexture::BirchLogTop : BlockTexture::BirchLog;
        case BlockId::BIRCH_LEAVES:  return BlockTexture::BirchLeaves;
        case BlockId::SPRUCE_WOOD:   return top || bottom ? BlockTexture::SpruceLogTop : BlockTexture::SpruceLog;
        case BlockId::SPRUCE_LEAVES: return BlockTexture::SpruceLeaves;
        case BlockId::JUNGLE_WOOD:   return top || bottom ? BlockTexture::JungleLogTop : BlockTexture::JungleLog;
        case BlockId::JUNGLE_LEAVES: return BlockTexture::JungleLeaves;
        case BlockId::ACACIA_WOOD:   return top || bottom ? BlockTexture::AcaciaLogTop : BlockTexture::AcaciaLog;
        case BlockId::ACACIA_LEAVES: return BlockTexture::AcaciaLeaves;
        case BlockId::COBBLESTONE:   return BlockTexture::Cobblestone;
        case BlockId::CRAFTING_TABLE:return top ? BlockTexture::CraftingTableTop :
                   bottom ? BlockTexture::CraftingTableBottom :
                   face == FaceDir::FRONT ? BlockTexture::CraftingTable : BlockTexture::CraftingTableSide;
        case BlockId::FURNACE:       return top ? BlockTexture::FurnaceTop :
                   bottom ? BlockTexture::FurnaceBottom :
                   face == FaceDir::FRONT ? BlockTexture::Furnace : BlockTexture::FurnaceSide;
        case BlockId::CHEST:         return top ? BlockTexture::ChestTop :
                   bottom ? BlockTexture::ChestBottom :
                   face == FaceDir::FRONT ? BlockTexture::Chest : BlockTexture::ChestSide;
        case BlockId::TORCH:         return BlockTexture::Torch;
        case BlockId::WHITE_WOOL:    return BlockTexture::WhiteWool;
        case BlockId::ROOTED_DIRT: return BlockTexture::RootedDirt;
        case BlockId::LEAF_LITTER_SOIL: return face == FaceDir::TOP ? BlockTexture::LeafLitterSoil :
            face == FaceDir::BOTTOM ? BlockTexture::Dirt : BlockTexture::LeafLitterSide;
        case BlockId::PEAT: return BlockTexture::Peat;
        case BlockId::SILT: return BlockTexture::Silt;
        case BlockId::DRY_GRASS_BLOCK: return face == FaceDir::TOP ? BlockTexture::DryGrassBlock :
            face == FaceDir::BOTTOM ? BlockTexture::Dirt : BlockTexture::DryGrassSide;
        case BlockId::PERMAFROST: return BlockTexture::Permafrost;
        case BlockId::BLUE_ICE: return BlockTexture::BlueIce;
        case BlockId::SHALE: return BlockTexture::Shale;
        case BlockId::RED_SANDSTONE: return BlockTexture::RedSandstone;
        case BlockId::OCHRE_TERRACOTTA: return BlockTexture::OchreTerracotta;
        case BlockId::WHITE_TERRACOTTA: return BlockTexture::WhiteTerracotta;
        case BlockId::VOLCANIC_ASH: return BlockTexture::VolcanicAsh;
        case BlockId::CORAL_ROCK: return BlockTexture::CoralRock;
        case BlockId::FERN: return BlockTexture::Fern;
        case BlockId::DEAD_BUSH: return BlockTexture::DeadBush;
        case BlockId::DRY_GRASS: return BlockTexture::DryGrass;
        case BlockId::BROWN_MUSHROOM: return BlockTexture::BrownMushroom;
        case BlockId::RED_MUSHROOM: return BlockTexture::RedMushroom;
        case BlockId::LAVENDER: return BlockTexture::Lavender;
        case BlockId::BELLFLOWER: return BlockTexture::Bellflower;
        case BlockId::ALPINE_FLOWER: return BlockTexture::AlpineFlower;
        case BlockId::TROPICAL_FLOWER: return BlockTexture::TropicalFlower;
        case BlockId::CATTAIL: return BlockTexture::Cattail;
        case BlockId::BEACH_GRASS: return BlockTexture::BeachGrass;
        case BlockId::ANDESITE: return BlockTexture::Andesite;
        case BlockId::DIORITE: return BlockTexture::Diorite;
        case BlockId::GNEISS: return BlockTexture::Gneiss;
        case BlockId::MARBLE: return BlockTexture::Marble;
        case BlockId::LATERITE: return BlockTexture::Laterite;
        case BlockId::RED_CLAY: return BlockTexture::RedClay;
        case BlockId::CRACKED_MUD: return BlockTexture::CrackedMud;
        case BlockId::SALT_CRUST: return BlockTexture::SaltCrust;
        case BlockId::CLOVER: return BlockTexture::Clover;
        case BlockId::HEATHER: return BlockTexture::Heather;
        case BlockId::WILD_MINT: return BlockTexture::WildMint;
        case BlockId::NETTLE: return BlockTexture::Nettle;
        case BlockId::DESERT_FLOWER: return BlockTexture::DesertFlower;
        case BlockId::SMALL_CACTUS: return BlockTexture::SmallCactus;
        case BlockId::REED_FLOWER: return BlockTexture::ReedFlower;
        case BlockId::TUNDRA_MOSS: return BlockTexture::TundraMoss;
        case BlockId::FALLEN_TWIGS: return BlockTexture::FallenTwigs;
        case BlockId::JUNGLE_FERN: return BlockTexture::JungleFern;
        case BlockId::CAVE_MOSS: return BlockTexture::CaveMoss;
        case BlockId::WET_LIMESTONE: return BlockTexture::WetLimestone;
        case BlockId::GYPSUM: return BlockTexture::Gypsum;
        case BlockId::AMETHYST_BLOCK: return BlockTexture::AmethystBlock;
        case BlockId::QUARTZ_BLOCK: return BlockTexture::QuartzBlock;
        case BlockId::IRON_STAINED_ROCK: return BlockTexture::IronStainedRock;
        case BlockId::SULFUR_ROCK: return BlockTexture::SulfurRock;
        case BlockId::AMETHYST_CLUSTER: return BlockTexture::AmethystCluster;
        case BlockId::QUARTZ_CLUSTER: return BlockTexture::QuartzCluster;
        case BlockId::CAVE_GLOWSHROOM: return BlockTexture::CaveGlowshroom;

        case BlockId::STONE_BRICKS: return BlockTexture::StoneBricks;
        case BlockId::MOSSY_STONE_BRICKS: return BlockTexture::MossyStoneBricks;
        case BlockId::CRACKED_STONE_BRICKS: return BlockTexture::CrackedStoneBricks;
        case BlockId::CHISELED_STONE_BRICKS: return BlockTexture::ChiseledStoneBricks;
        case BlockId::BRICKS: return BlockTexture::Bricks;
        case BlockId::POLISHED_GRANITE: return BlockTexture::PolishedGranite;
        case BlockId::POLISHED_BASALT: return BlockTexture::PolishedBasalt;
        case BlockId::POLISHED_LIMESTONE: return BlockTexture::PolishedLimestone;
        case BlockId::POLISHED_TUFF: return BlockTexture::PolishedTuff;
        case BlockId::DEEPSLATE_BRICKS: return BlockTexture::DeepslateBricks;
        case BlockId::SANDSTONE: return BlockTexture::Sandstone;
        case BlockId::CUT_SANDSTONE: return BlockTexture::CutSandstone;
        case BlockId::SMOOTH_SANDSTONE: return BlockTexture::SmoothSandstone;
        case BlockId::RED_WOOL: return BlockTexture::RedWool;
        case BlockId::YELLOW_WOOL: return BlockTexture::YellowWool;
        case BlockId::BLUE_WOOL: return BlockTexture::BlueWool;
        case BlockId::GREEN_WOOL: return BlockTexture::GreenWool;
        case BlockId::BLACK_WOOL: return BlockTexture::BlackWool;

        case BlockId::WHITE_BED:     return BlockTexture::WhiteBed;
        case BlockId::FARMLAND:      return BlockTexture::Farmland;
        case BlockId::FARMLAND_1: case BlockId::FARMLAND_2:
        case BlockId::FARMLAND_3: case BlockId::FARMLAND_4:
        case BlockId::FARMLAND_5: case BlockId::FARMLAND_6:
        case BlockId::FARMLAND_7:    return BlockTexture::WetFarmland;
        case BlockId::WHEAT_0:
        case BlockId::WHEAT_1:
        case BlockId::WHEAT_2:       return BlockTexture::WheatYoung;
        case BlockId::WHEAT_3:
        case BlockId::WHEAT_4:
        case BlockId::WHEAT_5:       return BlockTexture::WheatMiddle;
        case BlockId::WHEAT_6:
        case BlockId::WHEAT_7:       return BlockTexture::WheatMature;
        case BlockId::OAK_SAPLING:   return BlockTexture::OakSapling;
        case BlockId::BIRCH_SAPLING: return BlockTexture::BirchSapling;
        case BlockId::SPRUCE_SAPLING:return BlockTexture::SpruceSapling;
        case BlockId::JUNGLE_SAPLING:return BlockTexture::JungleSapling;
        case BlockId::ACACIA_SAPLING:return BlockTexture::AcaciaSapling;
        case BlockId::SNOW_LAYER:    return BlockTexture::SnowLayer;
        case BlockId::FIRE:          return BlockTexture::Fire;
        case BlockId::GLASS:         return BlockTexture::Glass;
        case BlockId::TNT:           return top ? BlockTexture::TntTop :
                   bottom ? BlockTexture::TntBottom :
                   face == FaceDir::FRONT ? BlockTexture::Tnt : BlockTexture::TntSide;
        case BlockId::OBSIDIAN:      return BlockTexture::Obsidian;
        case BlockId::DANDELION:     return BlockTexture::Dandelion;
        case BlockId::BLUE_ORCHID:   return BlockTexture::BlueOrchid;
        case BlockId::ALLIUM:        return BlockTexture::Allium;
        case BlockId::OXEYE_DAISY:   return BlockTexture::OxeyeDaisy;
        case BlockId::SUNFLOWER_BOTTOM: return BlockTexture::SunflowerBottom;
        case BlockId::SUNFLOWER_TOP: return BlockTexture::SunflowerTop;
        case BlockId::COMPOSTER: return top ? BlockTexture::ComposterTop :
                   bottom ? BlockTexture::ComposterBottom :
                   face == FaceDir::FRONT ? BlockTexture::Composter : BlockTexture::ComposterSide;
        case BlockId::FLETCHING_TABLE: return top ? BlockTexture::FletchingTableTop :
                   bottom ? BlockTexture::FletchingTableBottom :
                   face == FaceDir::FRONT ? BlockTexture::FletchingTable : BlockTexture::FletchingTableSide;
        case BlockId::LOOM: return top ? BlockTexture::LoomTop :
                   bottom ? BlockTexture::LoomBottom :
                   face == FaceDir::FRONT ? BlockTexture::Loom : BlockTexture::LoomSide;
        case BlockId::CAULDRON: return top ? BlockTexture::CauldronTop :
                   bottom ? BlockTexture::CauldronBottom :
                   face == FaceDir::FRONT ? BlockTexture::Cauldron : BlockTexture::CauldronSide;
        case BlockId::BLAST_FURNACE: return top ? BlockTexture::BlastFurnaceTop :
                   bottom ? BlockTexture::BlastFurnaceBottom :
                   face == FaceDir::FRONT ? BlockTexture::BlastFurnace : BlockTexture::BlastFurnaceSide;
        case BlockId::SMITHING_TABLE: return top ? BlockTexture::SmithingTableTop :
                   bottom ? BlockTexture::SmithingTableBottom :
                   face == FaceDir::FRONT ? BlockTexture::SmithingTable : BlockTexture::SmithingTableSide;
        case BlockId::BARREL: return BlockTexture::Barrel;
        case BlockId::LECTERN: return BlockTexture::Lectern;
        case BlockId::CARTOGRAPHY_TABLE: return BlockTexture::CartographyTable;
        case BlockId::BREWING_STAND: return BlockTexture::BrewingStand;
        case BlockId::SMOKER: return BlockTexture::Smoker;
        case BlockId::STONECUTTER: return BlockTexture::Stonecutter;
        case BlockId::GRINDSTONE: return top ? BlockTexture::GrindstoneTop :
                   bottom ? BlockTexture::GrindstoneBottom :
                   face == FaceDir::FRONT ? BlockTexture::Grindstone : BlockTexture::GrindstoneSide;
        case BlockId::FLOWING_WATER_1: case BlockId::FLOWING_WATER_2:
        case BlockId::FLOWING_WATER_3: case BlockId::FLOWING_WATER_4:
        case BlockId::FLOWING_WATER_5: case BlockId::FLOWING_WATER_6:
        case BlockId::FLOWING_WATER_7: return BlockTexture::Water;
        case BlockId::FLOWING_LAVA_1: case BlockId::FLOWING_LAVA_2:
        case BlockId::FLOWING_LAVA_3: case BlockId::FLOWING_LAVA_4:
        case BlockId::FLOWING_LAVA_5: case BlockId::FLOWING_LAVA_6:
        case BlockId::FLOWING_LAVA_7: return BlockTexture::Lava;
        case BlockId::FALLING_WATER: return BlockTexture::Water;
        case BlockId::FALLING_LAVA:  return BlockTexture::Lava;
        case BlockId::LIMESTONE:      return BlockTexture::Limestone;
        case BlockId::BASALT:         return BlockTexture::Basalt;
        case BlockId::TUFF:           return BlockTexture::Tuff;
        case BlockId::COARSE_DIRT:     return BlockTexture::CoarseDirt;
        case BlockId::MUD:             return BlockTexture::Mud;
        case BlockId::PACKED_ICE:      return BlockTexture::PackedIce;
        case BlockId::BLACK_SAND:      return BlockTexture::BlackSand;
        case BlockId::GRANITE:         return BlockTexture::Granite;
        case BlockId::DRIPSTONE_BLOCK: return BlockTexture::DripstoneBlock;
        case BlockId::POINTED_DRIPSTONE_UP:
        case BlockId::POINTED_DRIPSTONE_DOWN: return BlockTexture::PointedDripstone;
        case BlockId::CALCITE: return BlockTexture::Calcite;
        case BlockId::HANGING_ROOTS: return BlockTexture::HangingRoots;
        case BlockId::GLOW_FERN: return BlockTexture::GlowFern;
        case BlockId::RESONANT_CRYSTAL: return BlockTexture::ResonantCrystal;
        case BlockId::SULFUR_CRUST: return BlockTexture::SulfurCrust;
        default:                     return BlockTexture::Dirt;
    }
}

BlockTexture getFaceTexture(BlockId id, FaceDir face, const BlockTextureDefinitions& definitions) {
    return resolveFace(id, face, definitions, Plugins::content());
}

BlockTexture getFaceTexture(BlockId id, FaceDir face) {
    return getFaceTexture(id, face, g_textureDefinitions);
}

uint16_t getAtlasTextureIndex(BlockTexture texture, const BlockTextureDefinitions& definitions) {
    const size_t index = static_cast<size_t>(texture);
    return index < definitions.slots.size() ? definitions.slots[index] : 0;
}

uint16_t getAtlasTextureIndex(BlockTexture texture) {
    return getAtlasTextureIndex(texture, g_textureDefinitions);
}

const char* getBlockTextureAssetName(BlockTexture texture) {
    const size_t index = static_cast<size_t>(texture);
    return index < TEXTURE_ASSET_NAMES.size() ? TEXTURE_ASSET_NAMES[index] : "dirt";
}

const std::vector<uint8_t>& naturalSurfaceTypes() {
    return g_textureDefinitions.naturalSurfaces;
}

uint16_t getFaceTextureIndex(BlockId id, FaceDir face, const Plugins::ContentState& registry) {
    if (const auto* custom = Plugins::pluginBlock(id, registry)) {
        // Atlas publication belongs to the client registry only. Other
        // snapshots resolve material names independently of its numeric IDs.
        if (&registry != &Plugins::content()) {
            const auto& material = custom->materials.at(static_cast<size_t>(face));
            const auto found = textureNames().find(material);
            return getAtlasTextureIndex(found == textureNames().end() ? BlockTexture::Stone : found->second);
        }
        const auto raw = static_cast<uint16_t>(id);
        if (const auto tile = Plugins::blockFaceTile(raw, static_cast<size_t>(face))) return *tile;
        if (raw >= Plugins::FIRST_CONTENT_ID) return 0;
    }
    if (static_cast<size_t>(id) >= static_cast<size_t>(BlockId::COUNT))
        return getAtlasTextureIndex(BlockTexture::Stone);
    return getAtlasTextureIndex(resolveFace(id, face, g_textureDefinitions, registry));
}

static bool readTextureAssetDefinitions(const std::filesystem::path& atlasMetadataPath,
                                        const std::filesystem::path& blockDefinitionsPath,
                                        const std::filesystem::path& itemDefinitionsPath,
                                        BlockTextureDefinitions& definitions) {
    const std::string atlas = readTextFile(atlasMetadataPath);
    const std::string blocks = readTextFile(blockDefinitionsPath);
    const std::string items = readTextFile(itemDefinitionsPath);
    if (atlas.empty() || blocks.empty() || items.empty()) return false;

    std::array<int, TEXTURE_COUNT> requested{};
    requested.fill(-1);
    const std::regex atlasEntry(
        "\\\"([^\\\"]+)\\\"\\s*:\\s*\\{[^{}]*\\\"index\\\"\\s*:\\s*([0-9]+)[^{}]*\\}");
    for (std::sregex_iterator it(atlas.begin(), atlas.end(), atlasEntry), end;
         it != end; ++it) {
        const auto texture = textureNames().find((*it)[1].str());
        if (texture == textureNames().end()) continue;
        const int index = std::stoi((*it)[2].str());
        // Atlas slots include generator-only materials (for example copper ore),
        // so their range is independent of the logical BlockTexture count.
        if (index >= 0 && index <= 65535)
            requested[static_cast<size_t>(texture->second)] = index;
    }
    std::array<bool, 65536> used{};
    for (size_t texture = 0; texture < TEXTURE_COUNT; ++texture) {
        if (requested[texture] >= 0 && !used[requested[texture]]) {
            definitions.slots[texture] = static_cast<uint16_t>(requested[texture]);
            used[requested[texture]] = true;
        }
    }
    size_t next = 0;
    for (size_t texture = 0; texture < TEXTURE_COUNT; ++texture) {
        if (requested[texture] >= 0) continue;
        while (next < used.size() && used[next]) ++next;
        if (next < used.size()) {
            definitions.slots[texture] = static_cast<uint16_t>(next);
            used[next] = true;
        }
    }

    for (auto& faces : definitions.faces) faces.fill(BlockTexture::Count);
    const std::regex blockEntry("\\\"([a-z0-9_]+)\\\"\\s*:\\s*\\{([^{}]*)\\}");
    for (std::sregex_iterator it(blocks.begin(), blocks.end(), blockEntry), end;
         it != end; ++it) {
        const auto block = blockNames().find((*it)[1].str());
        if (block == blockNames().end()) continue;
        auto& faces = definitions.faces[static_cast<size_t>(block->second)];
        const std::string object = (*it)[2].str();
        std::string value;
        if (quotedField(object, "all", value)) {
            const auto texture = textureNames().find(value);
            if (texture != textureNames().end()) faces.fill(texture->second);
        }
        auto apply = [&](const char* field, std::initializer_list<FaceDir> targets) {
            std::string name;
            if (!quotedField(object, field, name)) return;
            const auto texture = textureNames().find(name);
            if (texture == textureNames().end()) return;
            for (FaceDir face : targets) faces[static_cast<size_t>(face)] = texture->second;
        };
        apply("top", {FaceDir::TOP});
        apply("bottom", {FaceDir::BOTTOM});
        apply("side", {FaceDir::FRONT, FaceDir::BACK, FaceDir::RIGHT, FaceDir::LEFT});
        apply("front", {FaceDir::FRONT});
        apply("back", {FaceDir::BACK});
        apply("left", {FaceDir::LEFT});
        apply("right", {FaceDir::RIGHT});
    }
    definitions.facesReady = true;
    return true;
}

BlockTextureDefinitions readBlockTextureDefinitions(
    const std::filesystem::path& atlasMetadataPath, const std::filesystem::path& blockDefinitionsPath,
    const std::filesystem::path& itemDefinitionsPath) {
    auto definitions = g_textureDefinitions;
    readTextureAssetDefinitions(atlasMetadataPath, blockDefinitionsPath, itemDefinitionsPath, definitions);
    return definitions;
}

void publishBlockTextureDefinitions(const BlockTextureDefinitions& definitions) {
    g_textureDefinitions = definitions;
}

bool loadTextureAssetDefinitions(const std::filesystem::path& atlasMetadataPath,
                                 const std::filesystem::path& blockDefinitionsPath,
                                 const std::filesystem::path& itemDefinitionsPath) {
    auto definitions = g_textureDefinitions;
    if (!readTextureAssetDefinitions(atlasMetadataPath, blockDefinitionsPath, itemDefinitionsPath, definitions))
        return false;
    publishBlockTextureDefinitions(definitions);
    return true;
}
