#pragma once

#include <span>

#include "world/WorldViews.h"
#include "minecraftc/extensions.h"
#include "plugins/GenerationConfig.h"
#include "game/GameRules.h"
#include "world/ChunkCoordinates.h"
#include "world/ChunkLifecycle.h"
#include "world/NetherGenerator.h"
#include "world/CaveGenerator.h"
#include "game/GameRuleRegistry.h"
#include "game/Weather.h"

class IEnvironmentView : public virtual IBlockView {
public:
    virtual int getSurfaceY(int, int) const = 0;
    virtual bool hasSkyAccess(int, int, int) const = 0;
    virtual PrecipitationType precipitationAt(int, int, int) const = 0;
    virtual Biome biomeAt(int, int) const = 0;
    virtual CaveBiome caveBiomeAt(int, int, int) const = 0;
    virtual uint64_t terrainSeed() const = 0;
    virtual const Plugins::GenerationConfig& terrainConfig() const = 0;
    virtual std::vector<MC_GenerationLayer> terrainLayers(int, int) const = 0;
    virtual NetherBiome netherBiome(int, int) const = 0;
};

class IActorWorld : public virtual IBlockView {
public:
    struct RaycastHit {
        glm::ivec3 blockPos;
        glm::ivec3 faceNormal;
        glm::dvec3 hitPosition{0.0};
        double distance = 0.0;
    };
    virtual std::optional<RaycastHit> raycast(const glm::dvec3&, const glm::vec3&, float) const = 0;
    virtual DimensionId dimension() const = 0;
    virtual const GameRuleSet& gameRules() const = 0;
    virtual bool pistonReserved(const glm::ivec3&) const = 0;
    virtual bool redstoneTickPending() const = 0;
    virtual std::vector<BlockCollisionBox> collisionBoxesAt(const glm::ivec3&) const = 0;
    virtual std::optional<glm::ivec3> validBedFoot(const glm::ivec3&) const = 0;
    virtual const BlockEntity* getBlockEntity(const glm::ivec3&) const = 0;
    virtual void clearFurnaceExperience(const glm::ivec3&) = 0;
    virtual void setBlock(int, int, int, BlockId) = 0;
};

class IPlayerWorld : public virtual IActorWorld {
public:
    virtual bool placePlayerBlock(glm::ivec3, BlockId) = 0;
    virtual bool placeBed(const glm::ivec3&, BedDirection) = 0;
    virtual bool placeDoor(const glm::ivec3&, DoorState) = 0;
    virtual bool interactDoor(const glm::ivec3&) = 0;
    virtual bool placeButton(const glm::ivec3&, ButtonState) = 0;
    virtual bool activateButton(const glm::ivec3&) = 0;
    virtual bool placeRedstone(const glm::ivec3&, BlockId) = 0;
    virtual bool interactRedstone(const glm::ivec3&) = 0;
    virtual void touchRedstoneOre(const glm::ivec3&) = 0;
    virtual void scheduleResource(const glm::ivec3&, BlockId, uint32_t) = 0;
    virtual std::vector<ItemStack> takeBlockEntityContents(const glm::ivec3&) = 0;
    virtual bool ignitePortal(const glm::ivec3&) = 0;
};

class IEntityWorld : public virtual IActorWorld {
public:
    virtual bool setDoorOpen(const glm::ivec3&, bool, bool) = 0;
    virtual void activateButtonsAtArrow(const glm::dvec3&) = 0;
    virtual void recordWorkstationSound(glm::ivec3, uint8_t) = 0;
    virtual std::vector<glm::ivec3> takeFallingBlocks() = 0;
    virtual void setSpawnerDelay(const glm::ivec3&, uint32_t) = 0;
    virtual std::vector<glm::ivec3> loadedSpawners() const = 0;
    virtual uint8_t getBlockLight(int, int, int) const = 0;
    virtual uint64_t streamingRevision() const = 0;
    virtual std::span<const Chunk* const> getSimulationChunks() const = 0;
    virtual const Chunk* findResidentChunk(int, int) const = 0;
    virtual bool takePrefetchedChunkEntities(int, int, ChunkEntityLoadData&) { return false; }
    virtual std::vector<VillageSpawnRequest> villageSpawnsForChunk(int, int) const = 0;
    virtual const NetherGenerator& netherTerrain() const = 0;
    virtual uint64_t terrainSeed() const = 0;
    virtual bool hasSkyAccess(int, int, int) const = 0;
    virtual PrecipitationType precipitationAt(int, int, int) const = 0;
    virtual CaveBiome caveBiomeAt(int, int, int) const = 0;
    virtual bool applyExplosion(const std::vector<glm::ivec3>&) = 0;
};
