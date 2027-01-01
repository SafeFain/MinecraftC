#pragma once

#include "world/WorldViews.h"
#include "world/BlockSaveData.h"
#include <functional>
#include <set>

class WorldGenerator;

class ILandingView : public virtual IBlockView {
public:
    virtual bool isGeneratedAt(int,int) const = 0;
    virtual std::optional<glm::ivec3> validBedFoot(const glm::ivec3&) const = 0;
    virtual glm::dvec3 findSafeSpawn(int radius=512) const = 0;
    virtual int getSurfaceY(int,int) const = 0;
    virtual const WorldGenerator& generator() const = 0;
    virtual const Plugins::ContentState& registry() const = 0;
};

class IOverrideSource {
public:
    virtual ~IOverrideSource() = default;
    virtual std::optional<std::vector<BlockOverride>> copyKnownOverrides(int,int) const = 0;
};

class ITransactionSource {
public:
    virtual ~ITransactionSource() = default;
    virtual void setTransactionSink(std::function<void(std::set<std::pair<int,int>>)>) = 0;
    virtual void setBlockMutationCallback(std::function<void(int,int,uint64_t,uint32_t,BlockId,bool)>) = 0;
};
