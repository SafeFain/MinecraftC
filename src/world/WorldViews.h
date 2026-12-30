#pragma once

#include "world/Block.h"
#include "world/BlockLightLogic.h"
#include <glm/glm.hpp>
#include <optional>

class ILightSampler {
public:
    virtual ~ILightSampler() = default;
    virtual SmoothLightSample sampleLight(const glm::dvec3&) const = 0;
};

class IBlockView {
public:
    virtual ~IBlockView() = default;
    virtual BlockId getBlock(int, int, int) const = 0;
    // Unknown or retired chunks are distinct from resident air.
    virtual std::optional<BlockId> getLoadedBlock(int, int, int) const = 0;
};
