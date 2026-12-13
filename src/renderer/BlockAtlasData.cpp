#include "world/BlockTextureDefinitions.h"
#include "plugins/AtlasPublication.h"
#include "plugins/ContentQueries.h"

#if defined(MINECRAFTC_USE_NAMED_MODULES)
// Import before <fstream> to avoid GCC 14's LTO crash.
import minecraftc.core.asset_store;
#endif

#include <fstream>
#include "renderer/BlockAtlasData.h"

#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/AssetStore.h"
#endif
#include "world/Block.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <stb_image.h>

namespace {
constexpr uint32_t TILE_SIZE = 16;

uint8_t encodeSrgb(float value) {
    const float encoded = value <= 0.0031308f ? value * 12.92f :
        1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
    return static_cast<uint8_t>(std::lround(std::clamp(encoded, 0.0f, 1.0f) * 255.0f));
}

std::vector<uint8_t> downsampleTiles(const std::vector<uint8_t>& source,
                                     uint32_t tiles, uint32_t tileSize) {
    const uint32_t nextTile = tileSize / 2;
    const uint32_t sourceWidth = tiles * tileSize;
    const uint32_t targetWidth = tiles * nextTile;
    std::vector<uint8_t> target(static_cast<size_t>(targetWidth) * targetWidth * 4u);
    for (uint32_t tileY = 0; tileY < tiles; ++tileY) {
        for (uint32_t tileX = 0; tileX < tiles; ++tileX) {
            for (uint32_t y = 0; y < nextTile; ++y) {
                for (uint32_t x = 0; x < nextTile; ++x) {
                    int alphaSum = 0;
                    float rgbSum[3]{};
                    for (uint32_t oy = 0; oy < 2; ++oy) {
                        for (uint32_t ox = 0; ox < 2; ++ox) {
                            const uint32_t sx = tileX * tileSize + x * 2 + ox;
                            const uint32_t sy = tileY * tileSize + y * 2 + oy;
                            const size_t src = (static_cast<size_t>(sy) * sourceWidth + sx) * 4u;
                            const int alpha = source[src + 3];
                            alphaSum += alpha;
                            for (int channel = 0; channel < 3; ++channel)
                                rgbSum[channel] += voxelGiSrgbToLinear(
                                    source[src + channel] / 255.0f) * alpha;
                        }
                    }
                    const uint32_t dx = tileX * nextTile + x;
                    const uint32_t dy = tileY * nextTile + y;
                    const size_t dst = (static_cast<size_t>(dy) * targetWidth + dx) * 4u;
                    target[dst + 3] = static_cast<uint8_t>(alphaSum / 4);
                    if (alphaSum > 0) for (int channel = 0; channel < 3; ++channel)
                        target[dst + channel] = encodeSrgb(rgbSum[channel] / alphaSum);
                }
            }
        }
    }
    return target;
}

uint16_t atlasFaceTile(const BlockAtlasData& atlas, uint16_t block, int face) {
    const auto id = static_cast<BlockId>(block);
    if (Plugins::pluginBlock(id)) {
        if (atlas.pluginBindings) {
            const auto it = atlas.pluginBindings->blocks.find(block);
            if (it != atlas.pluginBindings->blocks.end()) return it->second.at(face);
        }
        if (block >= Plugins::FIRST_CONTENT_ID) return 0;
    }
    const auto direction = static_cast<FaceDir>(face);
    return getAtlasTextureIndex(getFaceTexture(id, direction, *atlas.baseDefinitions),
                                *atlas.baseDefinitions);
}

void preserveLeafCutoutCoverage(std::vector<uint8_t>& mip,
                               const std::vector<uint8_t>& base,
                               uint32_t tiles, uint32_t size,
                               const BlockAtlasData& atlas) {
    // One texel cannot represent both foliage and air. Keep the averaged
    // terminal mip for distant canopies and the opaque-leaf fallback shader.
    if (size == 1) return;
    std::vector<uint32_t> leaves;
    for (auto texture : {BlockTexture::Leaves, BlockTexture::BirchLeaves,
            BlockTexture::SpruceLeaves, BlockTexture::JungleLeaves, BlockTexture::AcaciaLeaves})
        leaves.push_back(getAtlasTextureIndex(texture, *atlas.baseDefinitions));
    for (const auto& entry : Plugins::content().extensions.blockBehaviors)
        if (entry.second.tags & MC_TAG_LEAVES)
            for (int face = 0; face < 6; ++face)
                leaves.push_back(atlasFaceTile(atlas, entry.first, face));
    std::sort(leaves.begin(), leaves.end());
    leaves.erase(std::unique(leaves.begin(), leaves.end()), leaves.end());
    for (uint32_t slotIndex : leaves) {
        const auto& sequence = atlas.sequences.at(slotIndex);
        for (uint32_t sample = 0; sample < sequence.variants * sequence.frames; ++sample) {
        const uint32_t slot = sequence.slots[sample];
        const uint32_t tx = slot % tiles, ty = slot / tiles;
        uint32_t holes = 0;
        for (uint32_t y = 0; y < TILE_SIZE; ++y)
            for (uint32_t x = 0; x < TILE_SIZE; ++x) {
                const size_t offset = ((ty * TILE_SIZE + y) * tiles * TILE_SIZE +
                                       tx * TILE_SIZE + x) * 4u;
                if (base[offset + 3] == 0) ++holes;
            }
        if (!holes) continue;
        std::vector<size_t> offsets;
        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x)
                offsets.push_back(((ty * size + y) * tiles * size +
                                    tx * size + x) * 4u + 3u);
        // The lowest-alpha texels are the actual leaf gaps. Resolve ties by
        // stable position; never resample adjacent atlas materials.
        std::stable_sort(offsets.begin(), offsets.end(), [&](size_t a, size_t b) {
            return mip[a] < mip[b];
        });
        const size_t count = std::min(offsets.size() - 1,
            std::max<size_t>(1, (holes * size * size + 128u) / 256u));
        for (size_t i = 0; i < offsets.size(); ++i)
            mip[offsets[i]] = i < count ? 0 : 255;
        }
    }
}

std::vector<uint8_t> downsampleLinearTiles(const std::vector<uint8_t>& source,
                                           uint32_t tiles, uint32_t tileSize,
                                           bool normalizeNormals) {
    const uint32_t nextTile = tileSize / 2;
    const uint32_t sourceWidth = tiles * tileSize;
    const uint32_t targetWidth = tiles * nextTile;
    std::vector<uint8_t> target(static_cast<size_t>(targetWidth) * targetWidth * 4u);
    for (uint32_t tileY = 0; tileY < tiles; ++tileY) {
        for (uint32_t tileX = 0; tileX < tiles; ++tileX) {
            for (uint32_t y = 0; y < nextTile; ++y) {
                for (uint32_t x = 0; x < nextTile; ++x) {
                    int sum[4]{};
                    for (uint32_t oy = 0; oy < 2; ++oy) {
                        for (uint32_t ox = 0; ox < 2; ++ox) {
                            const uint32_t sx = tileX * tileSize + x * 2 + ox;
                            const uint32_t sy = tileY * tileSize + y * 2 + oy;
                            const size_t src =
                                (static_cast<size_t>(sy) * sourceWidth + sx) * 4u;
                            for (int channel = 0; channel < 4; ++channel)
                                sum[channel] += source[src + channel];
                        }
                    }
                    const uint32_t dx = tileX * nextTile + x;
                    const uint32_t dy = tileY * nextTile + y;
                    const size_t dst =
                        (static_cast<size_t>(dy) * targetWidth + dx) * 4u;
                    for (int channel = 0; channel < 4; ++channel)
                        target[dst + channel] = static_cast<uint8_t>(sum[channel] / 4);
                    if (normalizeNormals) {
                        float nx = target[dst] / 127.5f - 1.0f;
                        float ny = target[dst + 1] / 127.5f - 1.0f;
                        float nz = target[dst + 2] / 127.5f - 1.0f;
                        const float inverseLength = 1.0f /
                            std::max(0.0001f, std::sqrt(nx * nx + ny * ny + nz * nz));
                        nx *= inverseLength; ny *= inverseLength; nz *= inverseLength;
                        target[dst] = static_cast<uint8_t>(
                            std::clamp(nx * 127.5f + 127.5f, 0.0f, 255.0f));
                        target[dst + 1] = static_cast<uint8_t>(
                            std::clamp(ny * 127.5f + 127.5f, 0.0f, 255.0f));
                        target[dst + 2] = static_cast<uint8_t>(
                            std::clamp(nz * 127.5f + 127.5f, 0.0f, 255.0f));
                    }
                }
            }
        }
    }
    return target;
}

uint8_t roughnessForTexture(BlockTexture texture) {
    switch (texture) {
        case BlockTexture::Water: return 24;
        case BlockTexture::Glass: return 48;
        case BlockTexture::Ice: return 42;
        case BlockTexture::PackedIce:
        case BlockTexture::BlueIce: return 42;
        case BlockTexture::Lava: return 138;
        case BlockTexture::IronOre:
        case BlockTexture::GoldOre:
        case BlockTexture::DiamondOre:
        case BlockTexture::CoalOre: return 142;
        case BlockTexture::EmeraldOre:
        case BlockTexture::DeepslateEmeraldOre: return 142;
        case BlockTexture::Leaves:
        case BlockTexture::BirchLeaves:
        case BlockTexture::SpruceLeaves:
        case BlockTexture::JungleLeaves:
        case BlockTexture::AcaciaLeaves: return 232;
        default: return 202;
    }
}

uint8_t materialRoughness(const BlockAtlasData& atlas, size_t slot) {
    for (const auto& entry : Plugins::content().extensions.blockBehaviors)
        if (entry.second.tags & MC_TAG_LEAVES)
            for (int face = 0; face < 6; ++face)
                if (atlasFaceTile(atlas, entry.first, face) == slot)
                    return 232;
    for (size_t index = 0; index < static_cast<size_t>(BlockTexture::Count);
         ++index) {
        const auto texture = static_cast<BlockTexture>(index);
        if (getAtlasTextureIndex(texture, *atlas.baseDefinitions) == slot)
            return roughnessForTexture(texture);
    }
    return 205;
}

void flipTileRows(std::vector<uint8_t>& pixels, uint32_t width, uint32_t tiles) {
    std::array<uint8_t, TILE_SIZE * 4> row{};
    for (uint32_t ty = 0; ty < tiles; ++ty) for (uint32_t tx = 0; tx < tiles; ++tx) {
        for (uint32_t y = 0; y < TILE_SIZE / 2; ++y) {
            uint8_t* top = pixels.data() +
                (size_t(ty * TILE_SIZE + y) * width + tx * TILE_SIZE) * 4u;
            uint8_t* bottom = pixels.data() +
                (size_t(ty * TILE_SIZE + TILE_SIZE - 1 - y) * width + tx * TILE_SIZE) * 4u;
            std::copy_n(top, row.size(), row.data());
            std::copy_n(bottom, row.size(), top);
            std::copy_n(row.data(), row.size(), bottom);
        }
    }
}

TextureData loadLinearAtlas(const std::filesystem::path& path, uint32_t width) {
    const auto bytes = AssetStore::readPath(path);
    if (bytes.size() > size_t(std::numeric_limits<int>::max()))
        throw std::runtime_error("Material atlas too large: " + path.string());
    int w = 0, h = 0, channels = 0;
    stbi_set_flip_vertically_on_load(0);
    stbi_uc* decoded = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                             &w, &h, &channels, STBI_rgb_alpha);
    if (!decoded || w != static_cast<int>(width) || h != w) {
        stbi_image_free(decoded);
        throw std::runtime_error("Material atlas must match albedo dimensions: " + path.string());
    }
    TextureData texture;
    texture.width = width;
    texture.height = width;
    texture.format = TextureFormat::Rgba8Unorm;
    texture.pixels.assign(decoded, decoded + size_t(width) * width * 4u);
    stbi_image_free(decoded);
    flipTileRows(texture.pixels, width, width / TILE_SIZE);
    return texture;
}

void buildMaterialTextures(BlockAtlasData& result, const std::filesystem::path& generatedRoot,
                           bool generatedMaps) {
    const uint32_t width = result.texture.width;
    if (generatedMaps) {
        // V4 map declarations are a strict asset contract. Missing/corrupt maps
        // must fail rather than silently replacing semantic geometry with RGB.
        result.normalTexture = loadLinearAtlas(generatedRoot / "atlas_normal.png", width);
        result.propertyTexture = loadLinearAtlas(generatedRoot / "atlas_property.png", width);
    } else {
        result.normalTexture.width = width;
        result.normalTexture.height = width;
        result.normalTexture.format = TextureFormat::Rgba8Unorm;
        result.normalTexture.pixels.resize(result.texture.pixels.size());
        result.propertyTexture.width = width;
        result.propertyTexture.height = width;
        result.propertyTexture.format = TextureFormat::Rgba8Unorm;
        result.propertyTexture.pixels.resize(result.texture.pixels.size());
        const auto luminanceAt = [&](uint32_t tileX, uint32_t tileY, int x, int y) {
            x = std::clamp(x, 0, static_cast<int>(TILE_SIZE) - 1);
            y = std::clamp(y, 0, static_cast<int>(TILE_SIZE) - 1);
            const uint32_t px = tileX * TILE_SIZE + static_cast<uint32_t>(x);
            const uint32_t py = tileY * TILE_SIZE + static_cast<uint32_t>(y);
            const size_t offset = (static_cast<size_t>(py) * width + px) * 4u;
            return (result.texture.pixels[offset] * 54 +
                    result.texture.pixels[offset + 1] * 183 +
                    result.texture.pixels[offset + 2] * 19) / 256.0f;
        };
        for (uint32_t tileY = 0; tileY < result.tilesPerSide; ++tileY) {
            for (uint32_t tileX = 0; tileX < result.tilesPerSide; ++tileX) {
                const size_t slot = tileY * result.tilesPerSide + tileX;
                const uint8_t roughness = materialRoughness(result, slot);
                const bool emissive =
                    slot == getAtlasTextureIndex(BlockTexture::Lava, *result.baseDefinitions) ||
                    slot == getAtlasTextureIndex(BlockTexture::Fire, *result.baseDefinitions);
                for (int y = 0; y < static_cast<int>(TILE_SIZE); ++y) {
                    for (int x = 0; x < static_cast<int>(TILE_SIZE); ++x) {
                        const uint32_t px = tileX * TILE_SIZE + static_cast<uint32_t>(x);
                        const uint32_t py = tileY * TILE_SIZE + static_cast<uint32_t>(y);
                        const size_t offset = (static_cast<size_t>(py) * width + px) * 4u;
                        const bool visible = result.texture.pixels[offset + 3] >= 8;
                        const float dx = visible
                            ? (luminanceAt(tileX, tileY, x - 1, y) -
                               luminanceAt(tileX, tileY, x + 1, y)) / 255.0f : 0.0f;
                        const float dy = visible
                            ? (luminanceAt(tileX, tileY, x, y - 1) -
                               luminanceAt(tileX, tileY, x, y + 1)) / 255.0f : 0.0f;
                        const float inverseLength = 1.0f /
                            std::sqrt(dx * dx * 1.8f + dy * dy * 1.8f + 1.0f);
                        result.normalTexture.pixels[offset] = static_cast<uint8_t>(
                            std::clamp(dx * 1.34164f * inverseLength * 127.5f + 127.5f,
                                       0.0f, 255.0f));
                        result.normalTexture.pixels[offset + 1] = static_cast<uint8_t>(
                            std::clamp(dy * 1.34164f * inverseLength * 127.5f + 127.5f,
                                       0.0f, 255.0f));
                        result.normalTexture.pixels[offset + 2] = static_cast<uint8_t>(
                            std::clamp(inverseLength * 127.5f + 127.5f, 0.0f, 255.0f));
                        result.normalTexture.pixels[offset + 3] = 255;
                        result.propertyTexture.pixels[offset] = roughness;
                        result.propertyTexture.pixels[offset + 1] = 0;
                        result.propertyTexture.pixels[offset + 2] = emissive ? 255 : 0;
                        result.propertyTexture.pixels[offset + 3] = static_cast<uint8_t>(
                            std::clamp(luminanceAt(tileX, tileY, x, y), 0.0f, 255.0f));
                    }
                }
            }
        }
    }
    uint32_t tileSize = TILE_SIZE;
    std::vector<uint8_t> normals = result.normalTexture.pixels;
    std::vector<uint8_t> properties = result.propertyTexture.pixels;
    while (tileSize > 1) {
        normals = downsampleLinearTiles(normals, result.tilesPerSide, tileSize, true);
        properties = downsampleLinearTiles(
            properties, result.tilesPerSide, tileSize, false);
        tileSize /= 2;
        const uint32_t mipWidth = result.tilesPerSide * tileSize;
        result.normalTexture.mipLevels.push_back({mipWidth, mipWidth, normals});
        result.propertyTexture.mipLevels.push_back({mipWidth, mipWidth, properties});
    }
    validateTextureData(result.normalTexture);
    validateTextureData(result.propertyTexture);
}
}

namespace { void appendPluginMaterials(BlockAtlasData&); }

BlockAtlasData buildBlockAtlasData(const std::filesystem::path& assetRoot) {
    const auto generatedRoot = assetRoot / "textures" / "generated";
    auto definitions = readBlockTextureDefinitions(
        generatedRoot / "atlas.json",
        assetRoot / "textures" / "definitions" / "blocks.json",
        assetRoot / "textures" / "definitions" / "items.json");
    const auto path = assetRoot / "textures" / "generated" / "atlas.png";
    const std::vector<uint8_t> encoded = AssetStore::readPath(path);
    if (encoded.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        throw std::runtime_error("Block atlas is too large: " + path.string());
    int width = 0, height = 0, channels = 0;
    // The atlas is flipped per-tile below, so it must always be decoded with
    // the global stbi flip flag cleared. Callers elsewhere set the flag to 1
    // for textures that need top-left->bottom-left conversion, and this shared
    // builder can be re-invoked (graphics reset / backend switch) after that.
    stbi_set_flip_vertically_on_load(0);
    stbi_uc* decoded = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()),
                                             &width, &height, &channels, STBI_rgb_alpha);
    if (!decoded || width <= 0 || width != height || width % TILE_SIZE != 0) {
        stbi_image_free(decoded);
        throw std::runtime_error("Generated block atlas must be a square 16px grid");
    }
    BlockAtlasData result;
    // Resolve the winning provider before publishing this immutable atlas.
    // Keys, not PNG paths or physical slots, determine eligible surfaces.
    // Definition fallback can carry a previous atlas. Provider ownership
    // belongs exclusively to this registry, even when it is empty.
    definitions.naturalSurfaces.clear();
    const auto& materials = Plugins::content().materials;
    for (size_t i = 0; i < definitions.slots.size(); ++i) {
        const std::string key = getBlockTextureAssetName(static_cast<BlockTexture>(i));
        const auto it = materials.find(key);
        if (it == materials.end() || it->second.provider != "official_natural_textures") continue;
        const auto among = [&](std::initializer_list<const char*> keys) {
            return std::find(keys.begin(), keys.end(), key) != keys.end();
        };
        uint8_t kind = 0;
        if (among({"grass_top","moss","dry_grass_block","cave_moss"})) kind = 1;
        else if (among({"dirt","coarse_dirt","rooted_dirt","podzol_top","mud","cracked_mud",
                        "leaf_litter_soil","leaf_litter_side","clay","peat","silt","laterite","red_clay"})) kind = 2;
        else if (among({"stone","granite","limestone","wet_limestone","tuff","calcite",
                        "dripstone_block","andesite","diorite","gneiss","marble"})) kind = 3;
        else if (among({"sand","gravel","red_sand","black_sand"})) kind = 4;
        else if (key.ends_with("_log") || key.ends_with("_log_top")) kind = 5;
        else if (among({"grass_side","dry_grass_side"})) kind = 6;
        else if (among({"deepslate","basalt","shale"})) kind = 7;
        if (!kind) continue;
        const auto tile = definitions.slots[i];
        if (definitions.naturalSurfaces.size() <= tile)
            definitions.naturalSurfaces.resize(size_t(tile) + 1);
        definitions.naturalSurfaces[tile] = kind;
    }
    result.baseDefinitions = std::make_shared<BlockTextureDefinitions>(std::move(definitions));
    result.tilesPerSide = static_cast<uint32_t>(width) / TILE_SIZE;
    uint32_t requiredSide = 1;
    while (requiredSide * requiredSide < static_cast<uint32_t>(BlockTexture::Count))
        ++requiredSide;
    if (result.tilesPerSide < requiredSide) {
        stbi_image_free(decoded);
        throw std::runtime_error("Generated block atlas has too few logical slots");
    }
    result.texture.width = static_cast<uint32_t>(width);
    result.texture.height = static_cast<uint32_t>(height);
    result.texture.pixels.assign(decoded, decoded + static_cast<size_t>(width) * height * 4u);
    stbi_image_free(decoded);

    std::string metadata;
    try { metadata = AssetStore::readTextPath(generatedRoot / "atlas.json"); }
    catch (const std::runtime_error&) { /* Legacy logical-material fallback. */ }
    const uint32_t capacity = result.tilesPerSide * result.tilesPerSide;
    result.sequences.resize(capacity);
    for (uint32_t slot = 0; slot < capacity; ++slot)
        result.sequences[slot].slots.fill(slot);
    if (metadata.find("\"sequence_blob\"") != std::string::npos) {
        if (result.texture.width > 1024) throw std::runtime_error("Material atlas exceeds 1024px budget");
        const auto bytes = AssetStore::readPath(generatedRoot / "atlas_sequences.bin");
        const auto read = [&](size_t offset) {
            if (offset + 4 > bytes.size()) throw std::runtime_error("Truncated material sequence table");
            return uint32_t(bytes[offset]) | uint32_t(bytes[offset+1]) << 8 |
                uint32_t(bytes[offset+2]) << 16 | uint32_t(bytes[offset+3]) << 24;
        };
        if (bytes.size() < 12 || std::memcmp(bytes.data(), "MCTSEQ5\0", 8) != 0)
            throw std::runtime_error("Invalid material sequence table header");
        const uint32_t count = read(8);
        if (!count || count > capacity || bytes.size() != 12 + size_t(count) * 272)
            throw std::runtime_error("Invalid material sequence table size");
        for (uint32_t i = 0; i < count; ++i) {
            auto& sequence = result.sequences[i]; const size_t offset = 12 + size_t(i) * 272;
            sequence.variants = read(offset); sequence.frames = read(offset+4);
            sequence.fpsMilli = read(offset+8); sequence.seed = read(offset+12);
            if (!sequence.variants || sequence.variants > 4 || !sequence.frames || sequence.frames > 16 ||
                sequence.variants * sequence.frames > 64 || sequence.fpsMilli > 60000 ||
                (sequence.frames > 1 && !sequence.fpsMilli))
                throw std::runtime_error("Material sequence exceeds budget");
            for (uint32_t j = 0; j < 64; ++j) {
                sequence.slots[j] = read(offset+16+j*4);
                if (sequence.slots[j] >= capacity)
                    throw std::runtime_error("Material sequence slot outside atlas");
            }
            if (sequence.slots[0] != i)
                throw std::runtime_error("Material sequence changed a foundation slot");
        }
    }
    // Keep logical slot rows in their generated row-major positions (slot zero
    // is sampled from the texture's bottom row), but flip pixels inside every
    // tile for the bottom-left texture-coordinate convention.
    flipTileRows(result.texture.pixels, result.texture.width, result.tilesPerSide);
    uint32_t tileSize = TILE_SIZE;
    std::vector<uint8_t> level = result.texture.pixels;
    while (tileSize > 1) {
        level = downsampleTiles(level, result.tilesPerSide, tileSize);
        tileSize /= 2;
        // Keep the unmodified averages as the source of the next mip so
        // coverage correction never feeds back into color or opacity.
        auto cutoutLevel = level;
        preserveLeafCutoutCoverage(cutoutLevel, result.texture.pixels,
                                   result.tilesPerSide, tileSize, result);
        result.texture.mipLevels.push_back({result.tilesPerSide * tileSize,
                                            result.tilesPerSide * tileSize,
                                            std::move(cutoutLevel)});
    }
    buildMaterialTextures(result, generatedRoot, metadata.find("\"material_maps\"") != std::string::npos);
    validateTextureData(result.texture);
    appendPluginMaterials(result);
    return result;
}

namespace {
void appendPluginMaterials(BlockAtlasData& atlas) {
    const auto& registry=Plugins::content();
    if(registry.materials.empty()&&registry.blocks.empty()&&registry.items.empty())return;
    auto bindings = std::make_shared<Plugins::AtlasBindings>();
    const uint32_t oldSide=atlas.tilesPerSide,oldCapacity=oldSide*oldSide;
    std::map<std::string,uint16_t> indices;
    for(uint16_t i=0;i<static_cast<uint16_t>(BlockTexture::Count);++i)
        indices[getBlockTextureAssetName(static_cast<BlockTexture>(i))]=getAtlasTextureIndex(static_cast<BlockTexture>(i), *atlas.baseDefinitions);
    uint32_t next=oldCapacity;
    std::map<std::string,uint32_t> replacementTail;
    for(const auto& entry:registry.materials) {
        auto found=indices.find(entry.first);
        if(found!=indices.end()) {
            if(!entry.second.replace)throw std::runtime_error("Material requires explicit replacement");
            bindings->materials.emplace(entry.first, found->second);
            const auto& sequence=atlas.sequences.at(found->second);
            const auto& material=entry.second;
            if(!material.images.empty()&&(sequence.variants!=material.variants||sequence.frames!=material.frames)) {
                // A legacy/derived host cache does not define a provider's layout.
                // Preserve the logical foundation slot and append its extra frames.
                replacementTail.emplace(entry.first,next);
                next+=material.variants*material.frames-1;
                if(next>=65535)throw std::runtime_error("Plugin sequence capacity exceeded");
            }
        } else {
            if(entry.second.replace)throw std::runtime_error("Unknown replacement material: "+entry.first);
            if(next>=65535)throw std::runtime_error("Plugin atlas capacity exceeded");
            const auto tile=static_cast<uint16_t>(next);next+=entry.second.images.empty()?1:entry.second.variants*entry.second.frames;
            if(next>=65535)throw std::runtime_error("Plugin sequence capacity exceeded");
            indices.emplace(entry.first, tile);
            bindings->materials.emplace(entry.first, tile);
        }
    }
    uint32_t side=oldSide;while(side*side<next)++side;
    if(side*TILE_SIZE>4096)throw std::runtime_error("Plugin atlas exceeds portable texture size");
    auto repack=[&](TextureData& texture,std::array<uint8_t,4> fill) {
        std::vector<uint8_t> pixels(size_t(side*TILE_SIZE)*side*TILE_SIZE*4);
        for(size_t p=0;p<pixels.size();p+=4)std::copy(fill.begin(),fill.end(),pixels.begin()+static_cast<std::ptrdiff_t>(p));
        for(uint32_t tile=0;tile<oldCapacity;++tile)for(uint32_t y=0;y<TILE_SIZE;++y) {
            size_t source=(size_t(tile/oldSide*TILE_SIZE+y)*oldSide*TILE_SIZE+tile%oldSide*TILE_SIZE)*4;
            size_t target=(size_t(tile/side*TILE_SIZE+y)*side*TILE_SIZE+tile%side*TILE_SIZE)*4;
            std::copy_n(texture.pixels.begin()+static_cast<std::ptrdiff_t>(source),TILE_SIZE*4,pixels.begin()+static_cast<std::ptrdiff_t>(target));
        }
        texture.width=texture.height=side*TILE_SIZE;texture.pixels=std::move(pixels);texture.mipLevels.clear();
    };
    repack(atlas.texture,{255,255,255,0});repack(atlas.normalTexture,{128,128,255,255});repack(atlas.propertyTexture,{255,0,0,255});
    atlas.tilesPerSide=side;atlas.sequences.resize(size_t(side)*side);
    for(uint32_t i=oldCapacity;i<side*side;++i)atlas.sequences[i].slots.fill(i);
    for(const auto& entry:registry.materials)if(!entry.second.images.empty()) {
        const auto& m=entry.second;const auto tile=bindings->materials.at(entry.first);
        auto& sequence=atlas.sequences.at(tile);
        if(m.replace) {
            if(const auto tail=replacementTail.find(entry.first);tail!=replacementTail.end()) {
                sequence.slots.fill(tile);
                for(uint32_t i=1;i<m.variants*m.frames;++i)sequence.slots[i]=tail->second+i-1;
            }
        } else for(uint32_t i=0;i<m.variants*m.frames;++i)sequence.slots[i]=tile+i;
        sequence.variants=m.variants;sequence.frames=m.frames;sequence.fpsMilli=m.fpsMilli;sequence.seed=m.seed;
    }
    auto tileImage=[](const std::filesystem::path& path,std::array<uint8_t,4> color) {
        std::vector<uint8_t> result(TILE_SIZE*TILE_SIZE*4);
        if(path.empty()) {for(size_t p=0;p<result.size();p+=4)std::copy(color.begin(),color.end(),result.begin()+static_cast<std::ptrdiff_t>(p));return result;}
        // Plugin files live outside title storage and have already passed containment checks.
        std::ifstream file(path,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
        stbi_set_flip_vertically_on_load(0);
        int w=0,h=0,c=0;stbi_uc* decoded=stbi_load_from_memory(bytes.data(),static_cast<int>(bytes.size()),&w,&h,&c,4);
        if(!decoded||w!=16||h!=16){stbi_image_free(decoded);throw std::runtime_error("Plugin material must be a 16x16 PNG: "+path.string());}
        result.assign(decoded,decoded+TILE_SIZE*TILE_SIZE*4);stbi_image_free(decoded);return result;
    };
    auto insert=[&](TextureData& texture,uint32_t slot,const std::vector<uint8_t>& pixels) {
        for(uint32_t y=0;y<TILE_SIZE;++y) {
            const size_t target=(size_t(slot/side*TILE_SIZE+y)*side*TILE_SIZE+slot%side*TILE_SIZE)*4;
            std::copy_n(pixels.begin()+static_cast<std::ptrdiff_t>((TILE_SIZE-1-y)*TILE_SIZE*4),TILE_SIZE*4,texture.pixels.begin()+static_cast<std::ptrdiff_t>(target));
        }
    };
    for(const auto& entry:registry.materials) {
        const auto& m=entry.second;std::array<uint8_t,4> color{};for(size_t i=0;i<4;++i)color[i]=static_cast<uint8_t>(std::lround(m.color[i]*255));
        auto rgb=tileImage(m.image,color),normal=tileImage(m.normal,{128,128,255,255});
        bool emissive=false;for(const auto& block:registry.blocks)for(const auto& material:block.second.materials)if(material==m.key&&block.second.emission)emissive=true;
        auto properties=tileImage(m.properties,{255,0,static_cast<uint8_t>(emissive?255:0),255});
        const auto& sequence=atlas.sequences.at(bindings->materials.at(entry.first));
        for(uint32_t i=0;i<sequence.variants*sequence.frames;++i) {
            const auto image=m.images.empty()?rgb:tileImage(m.images.at(i),color);
            const auto n=m.normals.empty()?normal:tileImage(m.normals.at(i),{128,128,255,255});
            const auto p=m.propertyFrames.empty()?properties:tileImage(m.propertyFrames.at(i),{255,0,static_cast<uint8_t>(emissive?255:0),255});
            insert(atlas.texture,sequence.slots[i],image);insert(atlas.normalTexture,sequence.slots[i],n);insert(atlas.propertyTexture,sequence.slots[i],p);
        }
    }
    for (const auto& [id, block] : registry.blocks) {
        auto& tiles = bindings->blocks[id];
        for (size_t i = 0; i < tiles.size(); ++i) tiles[i] = indices.at(block.materials[i]);
    }
    for (const auto& [id, item] : registry.items)
        bindings->items.emplace(id, indices.at(item.material));
    atlas.pluginBindings = std::move(bindings);
    auto mips=[&](TextureData& texture,bool linear) {
        uint32_t tileSize=TILE_SIZE;auto level=texture.pixels;
        while(tileSize>1) {
            level=linear?downsampleLinearTiles(level,side,tileSize,&texture==&atlas.normalTexture):downsampleTiles(level,side,tileSize);
            tileSize/=2;auto filtered=level;
            if(!linear)preserveLeafCutoutCoverage(filtered,texture.pixels,side,tileSize,atlas);
            texture.mipLevels.push_back({side*tileSize,side*tileSize,std::move(filtered)});
        }
        validateTextureData(texture);
    };
    mips(atlas.texture,false);mips(atlas.normalTexture,true);mips(atlas.propertyTexture,true);
}
}

void publishBlockAtlas(const BlockAtlasData& atlas) {
    publishBlockTextureDefinitions(*atlas.baseDefinitions);
    Plugins::publishAtlasBindings(atlas.pluginBindings);
}

VoxelGiMaterialTable buildVoxelGiMaterials(const BlockAtlasData& atlas) {
    std::vector<glm::vec3> colors(atlas.sequences.size());
    for (size_t t = 0; t < colors.size(); ++t) {
        const uint32_t logical = static_cast<uint32_t>(t);
        const auto& sequence = atlas.sequences.at(logical);
        glm::vec3 sum(0.0f);
        float weight = 0.0f;
        for (uint32_t sample = 0; sample < sequence.variants * sequence.frames; ++sample) {
          const uint32_t slot = sequence.slots[sample];
          for (uint32_t y = 0; y < atlas.tileSize; ++y)
            for (uint32_t x = 0; x < atlas.tileSize; ++x) {
                const size_t pixel = (size_t(slot / atlas.tilesPerSide * atlas.tileSize + y) *
                    atlas.texture.width + slot % atlas.tilesPerSide * atlas.tileSize + x) * 4;
                const float alpha = atlas.texture.pixels[pixel + 3] / 255.0f;
                for (int c = 0; c < 3; ++c)
                    sum[c] += voxelGiSrgbToLinear(atlas.texture.pixels[pixel + c] / 255.0f) * alpha;
                weight += alpha;
            }
        }
        colors[t] = weight > 0.0f ? sum / weight : glm::vec3(0.0f);
    }
    VoxelGiMaterialTable result{};
    if(!Plugins::content().blocks.empty()) result.resize(Plugins::content().blocks.rbegin()->first+1u);
    for (size_t b = 1; b < result.size(); ++b) {
        const auto id = static_cast<BlockId>(b);
        if(!isValidBlockId(id)) continue;
        glm::vec3 emissionColor(0.0f);
        for (int f = 0; f < 6; ++f) {
            const auto tile = atlasFaceTile(atlas, static_cast<uint16_t>(id), f);
            const auto color = colors.at(tile);
            result[b].reflectance[f] = glm::min(color, glm::vec3(0.9f));
            emissionColor += color / 6.0f;
        }
        // Chromaticity is independent of reflectance; strength remains the world rule.
        const float peak = std::max({emissionColor.r, emissionColor.g, emissionColor.b});
        if (peak > 0.0f)
            result[b].emission = emissionColor / peak * (getLightEmission(id) / 15.0f);
    }
    return result;
}

void appendPluginItemIcons(TextureData& atlas,std::unordered_map<std::string,int>& indices,int columns,int& rows) {
    if(columns<=0||rows<=0||atlas.width!=uint32_t(columns*16)||atlas.height!=uint32_t(rows*16))throw std::runtime_error("Invalid item atlas dimensions");
    int next=columns*rows;
    auto insert=[&](ItemId id,const std::filesystem::path& image) {
        const auto key=Plugins::itemKey(id);const auto& command=itemCommandName(id);
        auto found=indices.find(key);if(found==indices.end())found=indices.find(command);
        const int slot=found==indices.end()?next++:found->second;
        if(slot<0||slot>=256*256||columns>256||slot/columns>=256)throw std::runtime_error("Item icon atlas capacity exceeded");
        const int requiredRows=slot/columns+1;
        if(requiredRows>rows){rows=requiredRows;atlas.height=uint32_t(rows*16);atlas.pixels.resize(size_t(atlas.width)*atlas.height*4);}
        indices[key]=slot;if(!command.empty())indices[command]=slot;
        std::ifstream file(image,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
        stbi_set_flip_vertically_on_load(0);int w=0,h=0,channels=0;
        stbi_uc* pixels=stbi_load_from_memory(bytes.data(),int(bytes.size()),&w,&h,&channels,4);
        if(!pixels||w!=16||h!=16){stbi_image_free(pixels);throw std::runtime_error("Invalid registered item icon");}
        for(int y=0;y<16;++y) {
            const size_t offset=(size_t(slot/columns*16+y)*atlas.width+slot%columns*16)*4;
            std::copy_n(pixels+y*16*4,16*4,atlas.pixels.begin()+std::ptrdiff_t(offset));
        }
        stbi_image_free(pixels);
    };
    for(const auto& entry:Plugins::content().items)if(!entry.second.icon.empty())insert(static_cast<ItemId>(entry.first),entry.second.icon);
    // Apply the final visual overlay after every gameplay provider, irrespective
    // of where its icon was initially placed in the atlas.
    for(const auto& entry:Plugins::content().itemIconOverrides)insert(static_cast<ItemId>(entry.first),entry.second);
}
