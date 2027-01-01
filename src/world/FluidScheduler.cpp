#include "world/FluidScheduler.h"

#include "Config.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/FluidLogic.h"
#include "world/RedstoneBlocks.h"

#include <algorithm>
#include <array>
#include <chrono>

namespace {
constexpr glm::ivec3 DOWN{0, -1, 0};

bool isSame(BlockId block, bool lava) {
    return lava ? isLava(block) : isWater(block);
}

bool isOpposite(BlockId block, bool lava) {
    return lava ? isWater(block) : isLava(block);
}

bool isSource(BlockId block) {
    const auto state = decodeFluidState(block);
    return state.has_value() && state->source;
}

// Slope routing revisits the same few cells while exploring four directions.
// Keep a small per-cell cache around the origin so each coordinate crosses the
// World/Chunk locking boundary at most once during one update.
class FluidNeighborhoodCache {
public:
    FluidNeighborhoodCache(IFluidWorld& world, const glm::ivec3& origin)
        : m_world(world), m_origin(origin) {}

    BlockId block(const glm::ivec3& position) {
        const int index = indexFor(position);
        if (index < 0) return m_world.getBlock(
            position.x, position.y, position.z);
        if (m_cached[static_cast<size_t>(index)] == 0) {
            m_blocks[static_cast<size_t>(index)] = m_world.getBlock(
                position.x, position.y, position.z);
            m_cached[static_cast<size_t>(index)] = 1;
        }
        return m_blocks[static_cast<size_t>(index)];
    }

    bool available(const glm::ivec3& position) {
        if (!Config::isValidWorldY(position.y)) return false;
        const int index = indexFor(position);
        if (index < 0) return m_world.generatedAt(position.x, position.z);
        if (m_availableCached[static_cast<size_t>(index)] == 0) {
            m_available[static_cast<size_t>(index)] =
                m_world.generatedAt(position.x, position.z) ? 1 : 2;
            m_availableCached[static_cast<size_t>(index)] = 1;
        }
        return m_available[static_cast<size_t>(index)] == 1;
    }

private:
    static constexpr int RADIUS = 5;
    static constexpr int WIDTH = RADIUS * 2 + 1;
    static constexpr int HEIGHT = 3;

    int indexFor(const glm::ivec3& position) const {
        const int x = position.x - m_origin.x + RADIUS;
        const int y = position.y - m_origin.y + 1;
        const int z = position.z - m_origin.z + RADIUS;
        if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT ||
            z < 0 || z >= WIDTH) return -1;
        return x + z * WIDTH + y * WIDTH * WIDTH;
    }

    IFluidWorld& m_world;
    glm::ivec3 m_origin;
    std::array<BlockId, WIDTH * WIDTH * HEIGHT> m_blocks{};
    std::array<uint8_t, WIDTH * WIDTH * HEIGHT> m_cached{};
    std::array<uint8_t, WIDTH * WIDTH * HEIGHT> m_available{};
    std::array<uint8_t, WIDTH * WIDTH * HEIGHT> m_availableCached{};
};

}

uint64_t FluidScheduler::hash(uint64_t value) {
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

void FluidScheduler::cancelAt(const glm::ivec3& position,bool lava) {
    const auto p=Redstone::position(position);
    if (m_world.fluidTimers().cancel({p,0,lava?Redstone::EventKind::Lava:Redstone::EventKind::Water})) {
        const auto key=BlockUpdateScheduler::chunk(p);
        m_world.markFluidTimers(key.first,key.second);
    }
}

void FluidScheduler::scheduleAt(const glm::ivec3& position,
                                 uint64_t minimumDelay,
                                 bool forceReschedule) {
    if (!Config::isValidWorldY(position.y) ||
        !m_world.generatedAt(position.x, position.z)) {
        cancelAt(position, false);
        cancelAt(position, true);
        return;
    }
    const BlockId block = m_world.getBlock(position.x, position.y, position.z);
    const auto state = decodeFluidState(block);
    if (!state.has_value()) {
        cancelAt(position, false);
        cancelAt(position, true);
        return;
    }

    // A block can switch fluid type before its old tick reaches the root.
    // Remove that opposite-type key now instead of leaving a stale heap node.
    m_world.touchTimerChunk(BlockUpdateScheduler::chunk(Redstone::position(position)));
    cancelAt(position, !state->lava);
    const uint64_t delay = std::max<uint64_t>(
        minimumDelay, fluidTickDelay(state->lava,m_world.dimension()==DimensionId::Nether));
    const uint64_t due = m_currentWorldTick + delay;
    m_world.fluidTimers().scheduleAt(Redstone::position(position),
        state->lava?Redstone::EventKind::Lava:Redstone::EventKind::Water,due,0,forceReschedule);
}

void FluidScheduler::rescheduleAt(const glm::ivec3& position, uint64_t delay) {
    scheduleAt(position, delay, true);
}

void FluidScheduler::scheduleAround(const glm::ivec3& position,
                                     uint64_t minimumDelay) {
    scheduleAt(position, minimumDelay);
    for (const glm::ivec3& offset : FACE_OFFSETS)
        scheduleAt(position + offset, minimumDelay);
}

void FluidScheduler::clear() {
    m_currentWorldTick = 0;

}

void FluidScheduler::tryMixingAt(const glm::ivec3& lavaPosition) {
    if (!Config::isValidWorldY(lavaPosition.y) ||
        !m_world.generatedAt(lavaPosition.x, lavaPosition.z)) return;
    const BlockId lavaBlock = m_world.getBlock(
        lavaPosition.x, lavaPosition.y, lavaPosition.z);
    const auto lavaState = decodeFluidState(lavaBlock);
    if (!lavaState.has_value() || !lavaState->lava) return;

    // Java checks the block above and the four horizontal faces. Water below
    // a lava cell does not immediately harden it.
    const std::array<glm::ivec3, 5> contactOffsets{{
        {0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}
    }};
    for (const glm::ivec3& offset : contactOffsets) {
        const glm::ivec3 water = lavaPosition + offset;
        if (!Config::isValidWorldY(water.y) ||
            !m_world.generatedAt(water.x, water.z) ||
            !isWater(m_world.getBlock(water.x, water.y, water.z))) continue;
        m_world.setBlock(lavaPosition.x, lavaPosition.y, lavaPosition.z,
                         lavaState->source ? BlockId::OBSIDIAN
                                            : BlockId::COBBLESTONE);
        return;
    }
}

void FluidScheduler::onBlockChanged(const glm::ivec3& position,
                                    BlockId previous, BlockId current) {
    if (!isFluid(previous) && !isFluid(current)) return;
    // The changed block can itself be lava, or can be water above/alongside
    // one of these four candidate lava locations.
    tryMixingAt(position);
    tryMixingAt(position + glm::ivec3(0, -1, 0));
    for (const glm::ivec3& offset : FLUID_HORIZONTAL_OFFSETS)
        tryMixingAt(position + offset);
}

void FluidScheduler::spreadTo(const glm::ivec3& from, const glm::ivec3& to,
                              bool lava, uint8_t amount, bool falling,
                              uint64_t tick) {
    if (!Config::isValidWorldY(to.y) || !m_world.generatedAt(to.x, to.z)) return;
    const BlockId target = m_world.getBlock(to.x, to.y, to.z);
    const auto targetState = decodeFluidState(target);
    const bool downward = to == from + DOWN;

    if (isOpposite(target, lava)) {
        if (lava && downward) {
            // Lava flowing down into water creates stone. The water cell is
            // consumed, while water below lava remains untouched.
            m_world.setBlock(to.x, to.y, to.z, BlockId::STONE);
            return;
        }
        if (!lava && !downward && targetState.has_value() &&
            targetState->amount >= 4) {
            // Water can replace a sufficiently deep horizontal lava flow;
            // the contact update below chooses obsidian/cobblestone.
            m_world.setBlock(to.x, to.y, to.z,
                             targetState->source ? BlockId::OBSIDIAN
                                                 : BlockId::COBBLESTONE);
        }
        return;
    }
    if (!fluidCanReceiveAmount(target, lava, amount, falling, m_world.registry())) return;

    const BlockId replacement = fluidBlockFromAmount(lava, amount,
                                                       downward && falling);
    const auto oldState = decodeFluidState(target);
    if (replacement == target) return;
    if (decodeFluidState(replacement)->source)
        m_world.setBlock(to.x, to.y, to.z, replacement);
    else
        m_world.setDerivedBlock(to, replacement);

    const uint64_t random = hash(m_world.terrainSeed() ^ tick * 0x9e3779b97f4a7c15ULL ^
        static_cast<uint64_t>(static_cast<uint32_t>(to.x)) ^
        (static_cast<uint64_t>(static_cast<uint32_t>(to.z)) << 32) ^
        static_cast<uint64_t>(static_cast<uint32_t>(to.y)));
    rescheduleAt(to, m_world.dimension()==DimensionId::Nether&&lava?10u:fluidSpreadDelay(lava,
                                      oldState.has_value() ? target : replacement,
                                      replacement, random));
}

void FluidScheduler::updateCell(const glm::ivec3& position, uint64_t tick) {
    BlockId current = m_world.getBlock(position.x, position.y, position.z);
    auto state = decodeFluidState(current);
    if (!state.has_value()) return;
    const bool lava = state->lava;

    if (lava) {
        tryMixingAt(position);
        current = m_world.getBlock(position.x, position.y, position.z);
        state = decodeFluidState(current);
        if (!state.has_value()) return;
    }

    int sourceNeighbors = 0;
    if (!state->source) {
        uint8_t desiredAmount = 0;
        bool desiredFalling = false;
        uint8_t maximum = 0;
        for (const glm::ivec3& offset : FLUID_HORIZONTAL_OFFSETS) {
            const glm::ivec3 neighbor = position + offset;
            if (!m_world.generatedAt(neighbor.x, neighbor.z)) continue;
            const auto neighborState = decodeFluidState(
                m_world.getBlock(neighbor.x, neighbor.y, neighbor.z));
            if (!neighborState.has_value() || neighborState->lava != lava) continue;
            maximum = std::max(maximum, neighborState->amount);
            if (neighborState->source) ++sourceNeighbors;
        }
        const glm::ivec3 below = position + DOWN;
        const BlockId belowBlock = m_world.getBlock(below.x, below.y, below.z);
        const bool supported = isSolid(belowBlock, m_world.registry()) ||
            (isSame(belowBlock, lava) && isSource(belowBlock));
        const bool conversion = m_world.gameRules().boolean(lava
            ? GameRuleId::LavaSourceConversion : GameRuleId::WaterSourceConversion);
        if (conversion && sourceNeighbors >= 2 && supported) {
            desiredAmount = 8;
            desiredFalling = false;
        }
        const glm::ivec3 above = position + glm::ivec3(0, 1, 0);
        if (desiredAmount == 0 && Config::isValidWorldY(above.y) &&
            m_world.generatedAt(above.x, above.z) &&
            isSame(m_world.getBlock(above.x, above.y, above.z), lava)) {
            desiredAmount = 8;
            desiredFalling = true;
        } else if (desiredAmount == 0 && maximum > fluidHorizontalDecay(lava,m_world.dimension()==DimensionId::Nether)) {
            desiredAmount = static_cast<uint8_t>(
                maximum - fluidHorizontalDecay(lava,m_world.dimension()==DimensionId::Nether));
        }

        if (desiredAmount == 0) {
            m_world.setDerivedBlock(position, BlockId::AIR);
            return;
        }
        const BlockId replacement = fluidBlockFromAmount(
            lava, desiredAmount, desiredFalling);
        if (replacement != current) {
            const BlockId oldCurrent = current;
            if (decodeFluidState(replacement)->source)
                m_world.setBlock(position.x, position.y, position.z, replacement);
            else
                m_world.setDerivedBlock(position, replacement);
            const uint64_t random = hash(
                m_world.terrainSeed() ^ tick * 0x9e3779b97f4a7c15ULL ^
                static_cast<uint64_t>(static_cast<uint32_t>(position.x)) ^
                (static_cast<uint64_t>(static_cast<uint32_t>(position.z)) << 32) ^
                static_cast<uint64_t>(static_cast<uint32_t>(position.y)));
            rescheduleAt(position, m_world.dimension()==DimensionId::Nether&&lava?10u:fluidSpreadDelay(
                lava, oldCurrent, replacement, random));
            current = replacement;
            state = decodeFluidState(current);
            if (!state.has_value()) return;
        }
    } else {
        for (const glm::ivec3& offset : FLUID_HORIZONTAL_OFFSETS) {
            const glm::ivec3 neighbor = position + offset;
            if (!m_world.generatedAt(neighbor.x, neighbor.z)) continue;
            const auto neighborState = decodeFluidState(
                m_world.getBlock(neighbor.x, neighbor.y, neighbor.z));
            if (neighborState.has_value() && neighborState->lava == lava &&
                neighborState->source) ++sourceNeighbors;
        }
    }

    const glm::ivec3 below = position + DOWN;
    bool fell = false;
    bool waterHoleBelow = false;
    if (Config::isValidWorldY(below.y) && m_world.generatedAt(below.x, below.z)) {
        const BlockId target = m_world.getBlock(below.x, below.y, below.z);
        const auto targetState = decodeFluidState(target);
        waterHoleBelow = isFluidWaterHole(target, lava, m_world.registry());
        const bool canDown = !isOpposite(target, lava) &&
            fluidCanReceiveAmount(target, lava, 8, true, m_world.registry());
        if (canDown) {
            spreadTo(position, below, lava, 8, true, tick);
            fell = true;
        } else if (isOpposite(target, lava) && lava) {
            spreadTo(position, below, lava, 8, true, tick);
            fell = true;
        } else if (targetState.has_value() && targetState->lava == lava &&
                   !targetState->source && targetState->amount < 8) {
            spreadTo(position, below, lava, 8, true, tick);
            fell = true;
        }
    }

    // Java only adds horizontal spread after a successful drop when three or
    // more horizontal source neighbors exist. Otherwise the drop takes the
    // whole update. If no drop was possible, all nearest slope directions are
    // considered below.
    if (!fell && !state->source && waterHoleBelow) return;
    if (fell && sourceNeighbors < 3) return;
    if (fell && sourceNeighbors >= 3) {
        FluidNeighborhoodCache neighborhood(m_world, position);
        for (const glm::ivec3& offset : preferredFluidDirectionsByAmount(
                 position, lava, state->amount, state->falling,
                 [&neighborhood](const glm::ivec3& p) {
                     return neighborhood.block(p);
                 },
                 [&neighborhood](const glm::ivec3& p) {
                     return neighborhood.available(p);
                 },m_world.dimension()==DimensionId::Nether, m_world.registry())) {
            spreadTo(position, position + offset, lava,
                     state->falling ? 7 :
                         (state->amount > fluidHorizontalDecay(lava,m_world.dimension()==DimensionId::Nether)
                              ? static_cast<uint8_t>(state->amount -
                                  fluidHorizontalDecay(lava,m_world.dimension()==DimensionId::Nether)) : 0),
                     false, tick);
        }
        return;
    }

    FluidNeighborhoodCache neighborhood(m_world, position);
    const auto sample = [&neighborhood](const glm::ivec3& p) {
        return neighborhood.block(p);
    };
    const auto available = [&neighborhood](const glm::ivec3& p) {
        return neighborhood.available(p);
    };
    for (const glm::ivec3& offset : preferredFluidDirectionsByAmount(
             position, lava, state->amount, state->falling, sample, available,m_world.dimension()==DimensionId::Nether, m_world.registry())) {
        const uint8_t amount = state->falling
            ? static_cast<uint8_t>(7)
            : (state->amount > fluidHorizontalDecay(lava,m_world.dimension()==DimensionId::Nether)
                ? static_cast<uint8_t>(state->amount - fluidHorizontalDecay(lava,m_world.dimension()==DimensionId::Nether)) : 0);
        if (amount == 0) continue;
        spreadTo(position, position + offset, lava, amount, false, tick);
    }
}

void FluidScheduler::randomTickLava(glm::ivec3 lavaPosition,uint64_t random) {
    const int branch = static_cast<int>(random % 3);
    if (branch > 0) {
        glm::ivec3 candidate = lavaPosition;
        for (int step = 0; step < branch; ++step) {
            random = hash(random + static_cast<uint64_t>(step));
            candidate.x += static_cast<int>(random % 3) - 1;
            candidate.z += static_cast<int>((random >> 8) % 3) - 1;
            if (!Config::isValidWorldY(candidate.y) ||
                !m_world.generatedAt(candidate.x, candidate.z)) break;
            const BlockId block = m_world.getBlock(
                candidate.x, candidate.y, candidate.z);
            if (block == BlockId::AIR) {
                bool fuel = false;
                for (const glm::ivec3& offset : FACE_OFFSETS)
                    fuel = fuel || isFlammable(m_world.getBlock(
                        candidate.x + offset.x, candidate.y + offset.y,
                        candidate.z + offset.z), m_world.registry());
                if (fuel) {
                    m_world.setBlock(candidate.x, candidate.y,
                                     candidate.z, BlockId::FIRE);
                }
                break;
            }
            if (isSolid(block, m_world.registry())) break;
        }
    } else {
        for (int attempt = 0; attempt < 3; ++attempt) {
            random = hash(random + static_cast<uint64_t>(attempt + 1));
            const glm::ivec3 base = lavaPosition + glm::ivec3(
                static_cast<int>(random % 3) - 1, 0,
                static_cast<int>((random >> 8) % 3) - 1);
            const glm::ivec3 above = base + glm::ivec3(0, 1, 0);
            if (!Config::isValidWorldY(above.y) ||
                !m_world.generatedAt(above.x, above.z) ||
                m_world.getBlock(above.x, above.y, above.z) != BlockId::AIR)
                continue;
            if (isFlammable(m_world.getBlock(base.x, base.y, base.z), m_world.registry())) {
                m_world.setBlock(above.x, above.y, above.z, BlockId::FIRE);
                break;
            }
        }
    }
}

FluidTickStats FluidScheduler::tick(uint64_t tick,
                                    const FluidTickBudget& budget) {
    if (m_world.fluidBatchActive() && tick!=m_currentWorldTick)
        throw std::logic_error("Cannot advance an unfinished fluid tick");
    m_currentWorldTick = tick;
    FluidTickStats stats;
    auto& queue=m_world.fluidTimers();
    while (queue.due(Redstone::EventKind::Water,tick) &&
           stats.examined < budget.maximumUpdates) {
        if ((stats.examined || !budget.guaranteeProgress) && budget.deadline != std::chrono::steady_clock::time_point::max() &&
            std::chrono::steady_clock::now() >= budget.deadline) {
            // Keep mutations and their original registration order until the
            // logical batch ends. Only the host's execution slice has ended.
            stats.deadlineReached = true;
            stats.queueSize=queue.fluids;
            stats.deferred=1;
            return stats;
        }
        if (!m_world.fluidBatchActive()) m_world.beginFluidBatch(tick);
        const auto event=queue.pop(Redstone::EventKind::Water);
        const auto cell=Redstone::vector(event.position);
        const auto key=BlockUpdateScheduler::chunk(event.position);
        m_world.markFluidTimers(key.first,key.second);
        ++stats.examined;
        if (!m_world.generatedAt(cell.x, cell.z)) continue;
        const auto state = decodeFluidState(m_world.getBlock(
            cell.x, cell.y, cell.z));
        if (!state.has_value() || state->lava != (event.kind==Redstone::EventKind::Lava)) continue;
        // A missing upstream neighbor cannot be treated as a dry cell.
        // Recheck the flow when its dependency joins the simulation disk.
        if(m_world.limitedSimulation() && !state->source) {
            bool blocked=false;
            for(const auto& offset:FLUID_HORIZONTAL_OFFSETS) {
                const auto neighbor=cell+offset;
                if(m_world.generatedAt(neighbor.x,neighbor.z))continue;
                m_world.waitForBoundary(cell,event.kind,m_world.getBlock(cell.x,cell.y,cell.z),
                    BlockUpdateScheduler::chunk(Redstone::position(neighbor)),&event);
                blocked=true;
                break;
            }
            if(blocked)continue;
        }
        updateCell(cell, tick);
        ++stats.updated;
    }
    if (!m_world.fluidBatchActive()) {
        stats.queueSize=queue.fluids;
        stats.deferred=queue.due(Redstone::EventKind::Water,tick);
        return stats;
    }
    const auto& mutations = m_world.endFluidBatch();
    stats.changed = 0;
    m_affectedSet.clear();
    m_affectedPositions.clear();
    m_affectedSet.reserve(mutations.size() * 7);
    m_affectedPositions.reserve(mutations.size() * 7);
    for (const auto& mutation : mutations) {
        if (mutation.previous==mutation.current) continue;
        ++stats.changed;
        const std::array<glm::ivec3, 7> neighborhood{{
            mutation.position, mutation.position + FACE_OFFSETS[0],
            mutation.position + FACE_OFFSETS[1], mutation.position + FACE_OFFSETS[2],
            mutation.position + FACE_OFFSETS[3], mutation.position + FACE_OFFSETS[4],
            mutation.position + FACE_OFFSETS[5]}};
        for (const glm::ivec3& position : neighborhood)
            if (m_affectedSet.insert(position).second)
                m_affectedPositions.push_back(position);
    }
    for (const glm::ivec3& position : m_affectedPositions)
        scheduleAt(position, 1);
    stats.deferred=queue.due(Redstone::EventKind::Water,tick);
    stats.queueSize=queue.fluids;
    queue.stats.deferred+=stats.deferred;
    return stats;
}
