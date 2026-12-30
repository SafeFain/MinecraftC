#include "world/WorldSimulation.h"
#include "threading/ThreadPool.h"
#include "threading/ParallelRead.h"

#include "Config.h"
#include "game/SurvivalBlockLogic.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/WorldBlocks.h"
#include "world/RedstoneBlocks.h"
#include "world/WorldGenContext.h"
#include "world/WorldPersistence.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <tuple>

void WorldSimulation::tickSurvival(const glm::dvec3& playerPosition,
                                   uint64_t tick, bool raining) {
    tickSurvival(std::vector<glm::dvec3>{playerPosition}, tick, raining);
}

void WorldSimulation::tickSurvival(const std::vector<glm::dvec3>& playerPositions,
                                   uint64_t tick, bool raining) {
    while (!stepRandomTicks(playerPositions,tick,raining,Config::RANDOM_TICK_DRAWS_PER_TICK)) {}
}

bool WorldSimulation::stepRandomTicks(const std::vector<glm::dvec3>& players,
                                      uint64_t tick,bool raining,size_t budget) {
    if (m_sections.empty()) {
        m_playerPositions=players;
        m_speed=static_cast<uint32_t>(std::min<int64_t>(Config::RANDOM_TICK_SPEED_LIMIT,
            m_world.gameRules().integer(GameRuleId::RandomTickSpeed)));
        if (!m_speed || players.empty()) return true;
        std::vector<const Chunk*> eligible,missing;
        for (const auto* chunk:m_world.getSimulationChunks()) {
            if (!chunk->generated.load()) continue;
            if (std::none_of(players.begin(),players.end(),[&](const auto& p) {
                const double dx=chunk->worldX()+8.0-p.x,dz=chunk->worldZ()+8.0-p.z;
                return dx*dx+dz*dz<=Config::RANDOM_TICK_RADIUS*Config::RANDOM_TICK_RADIUS;
            })) continue;
            eligible.push_back(chunk);
            if(chunk->needsSectionCounts())missing.push_back(chunk);
        }
        // Chunk retirement and edit publication are main-thread operations.
        // The read lock pins a single revision during each count.
        std::vector<Chunk::CountResult> countsByChunk(missing.size());
        ParallelRead::run(m_threadPool,missing.size(),1,[&](size_t i) {
            countsByChunk[i]=missing[i]->readSectionCounts();
        });
        for(size_t i=0;i<missing.size();++i)missing[i]->publishSectionCounts(countsByChunk[i]);
        for(const auto* chunk:eligible) {
            const auto counts=chunk->randomTickCounts();
            for (size_t sy=0;sy<counts.size();++sy)
                if (counts[sy]) m_sections.emplace_back(chunk->cx,int(sy),chunk->cz);
        }
    }
    // A job owns only seed, section coordinates and draw ranges. No world
    // references cross threads. Keep at most one execution slice in flight.
    const auto seed=m_world.generator().getSeed() ^ 0x72616e646f6dULL ^ (uint64_t(m_world.dimension())<<48);
    const auto domainFor=[seed](glm::ivec3 section) {
        return WorldGenContext::hashPosition(seed,section.x,section.y,section.z);
    };
    const auto drawAt=[tick](uint64_t domain,uint32_t draw) {
        return WorldGenContext::hashPosition(domain,int(uint32_t(tick)),int(tick>>32),int(draw));
    };
    std::vector<std::future<std::vector<uint64_t>>> jobs;
    auto* pool=m_threadPool;
    if (pool && pool->threadCount()>1 && m_speed>=1024 && budget>=4096 && pool->idle()) {
        size_t left=std::min<size_t>(budget,Config::RANDOM_TICK_DRAWS_PER_TICK);
        for (size_t i=m_section;i<m_sections.size() && left && jobs.size()<pool->threadCount();++i) {
            const auto begin=i==m_section?m_draw:0;
            const auto count=std::min<size_t>(m_speed-begin,left);
            left-=count;
            const auto domain=domainFor(m_sections[i]);
            jobs.push_back(pool->enqueue([domain,drawAt,begin,count] {
                std::vector<uint64_t> values(count);
                for (uint32_t j=0;j<count;++j) values[j]=drawAt(domain,begin+j);
                return values;
            }));
        }
    }
    const auto firstSection=m_section;
    size_t leafBudget=budget;
    for (;m_section<m_sections.size();++m_section) {
        const auto section=m_sections[m_section];
        const auto domain=domainFor(section);
        const auto index=m_section-firstSection;
        const auto begin=m_draw;
        // A late worker owns only pure draws. Recompute on the main thread
        // instead of blocking the host behind unrelated streaming jobs.
        const bool available=index<jobs.size() &&
            jobs[index].wait_for(std::chrono::seconds::zero())==std::future_status::ready;
        const auto ready=available?jobs[index].get():std::vector<uint64_t>{};
        while (m_draw<m_speed) {
            if (!budget) return false;
            --budget;
            ++m_draws;
            const auto offset=m_draw-begin;
            const auto random=offset<ready.size()?ready[offset]:drawAt(domain,m_draw);
            ++m_draw;
            const glm::ivec3 p{section.x*16+int(random&15),
                Config::WORLD_MIN_Y+section.y*16+int((random>>8)&15),
                section.z*16+int((random>>4)&15)};
            const auto block=m_world.getBlock(p.x,p.y,p.z);
            BlockBehaviorRegistry::onRandomTick(m_world,p,block,random,leafBudget,raining);
        }
        m_draw=0;
    }
    m_sections.clear();
    m_section=0;
    return true;
}

void BlockBehaviorRegistry::onRandomTick(WorldBlocks& world,glm::ivec3 p,BlockId block,
                                           uint64_t random,size_t& leafBudget,bool raining) {
    const auto behavior=randomBehavior(block);
    if(behavior==Random::None || world.pistonReserved(p) ||
       world.getLoadedBlock(p.x,p.y,p.z)!=block)return;
    switch(behavior) {
    case Random::Leaf:
        if(world.m_persistence.persistentLeaf(p))return;
        // Recheck connectivity at execution so a restored trunk protects the leaf.
        world.scheduleOrdinary(p,Redstone::EventKind::Leaf,block,1);
        if(leafBudget)--leafBudget;
        return;
    case Random::Lava:
        world.randomTickLava(p,random);
        return;
    case Random::LitOre:
        world.setBlock(p.x,p.y,p.z,static_cast<BlockId>(unsigned(block)-2));
        return;
    case Random::Wart:
        if(world.getBlock(p.x,p.y-1,p.z)==BlockId::SOUL_SAND && (random>>12)%10==0)
            world.setBlock(p.x,p.y,p.z,block==BlockId::NETHER_WART_CROP_2?
                BlockId::NETHER_WART:static_cast<BlockId>(static_cast<uint16_t>(block)+1));
        return;
    case Random::Farmland: {
        const auto next=nextFarmlandState(block,world.getBlock(p.x,p.y+1,p.z),
            world.m_simulation.hasWaterForFarmland(p,raining),random-random%20);
        if(next!=block)world.setBlock(p.x,p.y,p.z,next);
        return;
    }
    case Random::Wheat: {
        if (std::max(world.getSkyLight(p.x,p.y+1,p.z), world.getBlockLight(p.x,p.y+1,p.z)) < 9) return;
        float growth = 1.0f;
        for (int dx=-1; dx<=1; ++dx) for (int dz=-1; dz<=1; ++dz) {
            const BlockId soil = world.getBlock(p.x+dx,p.y-1,p.z+dz);
            if (isFarmland(soil)) growth += (farmlandMoisture(soil) ? 3.0f : 1.0f) /
                (dx == 0 && dz == 0 ? 1.0f : 4.0f);
        }
        auto wheat = [&](int dx, int dz) {
            const BlockId adjacent = world.getBlock(p.x+dx,p.y,p.z+dz);
            return adjacent >= BlockId::WHEAT_0 && adjacent <= BlockId::WHEAT_7;
        };
        if (((wheat(-1,0) || wheat(1,0)) && (wheat(0,-1) || wheat(0,1))) ||
            wheat(-1,-1) || wheat(-1,1) || wheat(1,-1) || wheat(1,1)) growth /= 2;
        if (isFarmland(world.getBlock(p.x,p.y-1,p.z)) &&
            (random >> 12) % (static_cast<uint32_t>(25.0f / growth) + 1) == 0)
            world.setBlock(p.x,p.y,p.z,static_cast<BlockId>(static_cast<uint16_t>(block)+1));
        return;
    }
    case Random::Sapling:
        if((random>>12)%7==0 &&
           std::max(world.getSkyLight(p.x,p.y+1,p.z),world.getBlockLight(p.x,p.y+1,p.z))>=9)
            world.m_simulation.growSapling(p,block);
        return;
    case Random::None:
        return;
    }
}

void WorldSimulation::tickWeather(const WeatherSystem& weather, bool daytime,
                                  uint64_t tick) {
    auto hash = [](uint64_t value) {
        value ^= value >> 30;
        value *= 0xbf58476d1ce4e5b9ULL;
        value ^= value >> 27;
        value *= 0x94d049bb133111ebULL;
        return value ^ (value >> 31);
    };
    auto positionRandom = [&](const glm::ivec3& p, uint64_t salt) {
        uint64_t value = static_cast<uint32_t>(p.x);
        value ^= static_cast<uint64_t>(static_cast<uint32_t>(p.z)) << 32;
        value ^= static_cast<uint64_t>(static_cast<uint32_t>(p.y)) *
                 0x9e3779b97f4a7c15ULL;
        return hash(value ^ m_world.generator().getSeed() ^ tick * 37ULL ^ salt);
    };

    // One deterministic precipitation candidate per active chunk per second.
    // This keeps accumulation bounded independently of render distance.
    for (const Chunk* chunk : m_world.getSimulationChunks()) {
        if (!chunk->generated.load()) continue;
        const uint64_t random = hash(
            m_world.generator().getSeed() ^ tick * 131ULL ^
            static_cast<uint64_t>(static_cast<uint32_t>(chunk->cx)) ^
            (static_cast<uint64_t>(static_cast<uint32_t>(chunk->cz)) << 32));
        const int x = chunk->worldX() + static_cast<int>(random % 16);
        const int z = chunk->worldZ() + static_cast<int>((random >> 8) % 16);
        const int surface = m_world.getSurfaceY(x, z);
        if (!Config::isValidWorldY(surface)) continue;
        const BlockId top = m_world.getBlock(x, surface, z);
        if (weather.raining() && m_world.gameRules().integer(GameRuleId::MaxSnowAccumulationHeight) > 0 &&
            m_world.precipitationAt(x, surface + 1, z) == PrecipitationType::Snow) {
            const int layerY = surface + 1;
            if (Config::isValidWorldY(layerY) && isSolid(top) &&
                !isFarmland(top) && top != BlockId::ICE &&
                m_world.getBlock(x, layerY, z) == BlockId::AIR &&
                m_world.getBlockLight(x, layerY, z) <= 9) {
                m_world.setBlock(x, layerY, z, BlockId::SNOW_LAYER);
            }
        } else if (weather.type() == WeatherType::Clear && daytime &&
                   top == BlockId::SNOW_LAYER && random % 2 == 0) {
            m_world.setBlock(x, surface, z, BlockId::AIR);
        }
    }

    const int64_t fireRadius = m_world.gameRules().integer(GameRuleId::FireSpreadRadiusAroundPlayer);
    for (const auto p : m_persistence.activeFires(tick/20,Config::FIRE_CHECKS_PER_SECOND)) {
        if (fireRadius == 0 || (fireRadius > 0 && std::none_of(
                m_playerPositions.begin(), m_playerPositions.end(), [&](const glm::dvec3& position) {
                    return glm::distance(glm::dvec3(p), position) <= static_cast<double>(fireRadius);
                }))) continue;
        if (m_world.getBlock(p.x, p.y, p.z) != BlockId::FIRE) {
            m_fireAges.erase(p);
            continue;
        }
        uint8_t& age = m_fireAges[p];
        const uint64_t random = positionRandom(p, age);
        age = static_cast<uint8_t>(std::min<int>(15, age + random % 3));
        const bool exposedRain = weather.raining() &&
            m_world.precipitationAt(p.x, p.y, p.z) == PrecipitationType::Rain &&
            m_world.hasSkyAccess(p.x, p.y + 1, p.z);
        const auto substrate=m_world.getBlock(p.x,p.y-1,p.z);
        const bool eternal=substrate==BlockId::NETHERRACK||substrate==BlockId::MAGMA_BLOCK;
        if (!eternal && ((exposedRain && random % 100 <
                static_cast<uint64_t>(20 + age * 3)) ||
            (age == 15 && (random >> 9) % 4 == 0))) {
            m_world.setBlock(p.x, p.y, p.z, BlockId::AIR);
            m_fireAges.erase(p);
            continue;
        }

        bool hasFuel = false;
        for (size_t direction = 0; direction < FACE_OFFSETS.size(); ++direction) {
            const glm::ivec3 q = p + FACE_OFFSETS[direction];
            const BlockId block = m_world.getBlock(q.x, q.y, q.z);
            if (block == BlockId::TNT) {
                m_world.setBlock(q.x, q.y, q.z, BlockId::AIR);
                m_tntIgnitions.push_back(q);
                hasFuel = true;
                continue;
            }
            if (!isFlammable(block)) continue;
            hasFuel = true;
            const uint64_t roll = positionRandom(q, direction + age * 17ULL);
            if (roll % 300 < burnOdds(block)) {
                m_world.setBlock(q.x, q.y, q.z,
                                 (roll >> 10) % 2 == 0 ? BlockId::FIRE : BlockId::AIR);
            }
        }

        for (int attempt = 0; attempt < 8; ++attempt) {
            const uint64_t roll = hash(random + static_cast<uint64_t>(attempt) *
                                       0x9e3779b97f4a7c15ULL);
            glm::ivec3 q = p + glm::ivec3(
                static_cast<int>(roll % 3) - 1,
                static_cast<int>((roll >> 8) % 6) - 1,
                static_cast<int>((roll >> 16) % 3) - 1);
            if (!Config::isValidWorldY(q.y) ||
                m_world.getBlock(q.x, q.y, q.z) != BlockId::AIR) continue;
            uint8_t encouragement = 0;
            for (const glm::ivec3& offset : FACE_OFFSETS) {
                encouragement = std::max(
                    encouragement, fireEncouragement(m_world.getBlock(
                        q.x + offset.x, q.y + offset.y, q.z + offset.z)));
            }
            if (encouragement > 0 &&
                (roll >> 24) % (300 + 20 * age) < encouragement)
                m_world.setBlock(q.x, q.y, q.z, BlockId::FIRE);
        }

        const bool supported = isSolid(m_world.getBlock(p.x, p.y - 1, p.z));
        if (age > 3 && !supported && !hasFuel) {
            m_world.setBlock(p.x, p.y, p.z, BlockId::AIR);
            m_fireAges.erase(p);
        }
    }
}

std::vector<glm::ivec3> WorldSimulation::takeTntIgnitions() {
    std::vector<glm::ivec3> result;
    result.swap(m_tntIgnitions);
    return result;
}

bool WorldSimulation::hasWaterForFarmland(const glm::ivec3& position,
                                          bool raining) const {
    if (raining && m_world.precipitationAt(position.x, position.y + 1, position.z) ==
                       PrecipitationType::Rain &&
        m_world.hasSkyAccess(position.x, position.y + 1, position.z)) return true;
    for (int y = position.y; y <= position.y + 1; ++y)
        for (int x = position.x - 4; x <= position.x + 4; ++x)
            for (int z = position.z - 4; z <= position.z + 4; ++z)
                if (isWater(m_world.getBlock(x, y, z))) return true;
    return false;
}

bool WorldSimulation::growSapling(const glm::ivec3& p, BlockId sapling) {
    const int type = static_cast<int>(sapling) - static_cast<int>(BlockId::OAK_SAPLING);
    const BlockId woods[] = {BlockId::WOOD, BlockId::BIRCH_WOOD, BlockId::SPRUCE_WOOD,
                             BlockId::JUNGLE_WOOD, BlockId::ACACIA_WOOD};
    const BlockId leaves[] = {BlockId::LEAVES, BlockId::BIRCH_LEAVES, BlockId::SPRUCE_LEAVES,
                              BlockId::JUNGLE_LEAVES, BlockId::ACACIA_LEAVES};
    uint64_t h = WorldGenContext::hashPosition(m_world.generator().getSeed(), p.x, p.y, p.z);
    const int heights[] = {4 + static_cast<int>(h % 3), 5 + static_cast<int>(h % 3),
                           6 + static_cast<int>(h % 5), 8 + static_cast<int>(h % 5),
                           5 + static_cast<int>(h % 3)};
    const int height = heights[type];
    struct Placement { glm::ivec3 position; BlockId block; bool trunk; };
    std::vector<Placement> placements;
    for (int y = 0; y < height; ++y) placements.push_back({p + glm::ivec3(0,y,0), woods[type], true});
    auto leaf = [&](int dx, int y, int dz) {
        placements.push_back({p + glm::ivec3(dx,y,dz), leaves[type], false});
    };
    if (type == 0 || type == 1) {
        const int base = height - 2, layers = type == 0 ? 4 : 3;
        for (int y = 0; y < layers; ++y) {
            const int radius = type == 0 && y < 2 ? 2 : 1;
            for (int dx=-radius; dx<=radius; ++dx) for (int dz=-radius; dz<=radius; ++dz)
                if (!(type == 0 && std::abs(dx)==radius && std::abs(dz)==radius &&
                      (static_cast<int>(h) + dx*7 + dz*13)%3==0)) leaf(dx,base+y,dz);
        }
        if (type == 1) leaf(0, base + 3, 0);
    } else if (type == 2) {
        const int base = height - 4;
        for (int y=0;y<5;++y) { const int r=y<2?2:y<4?1:0;
            for(int dx=-r;dx<=r;++dx)for(int dz=-r;dz<=r;++dz)leaf(dx,base+y,dz); }
        leaf(0,base+5,0);
    } else if (type == 3) {
        const int base=height-3;
        for(int y=0;y<5;++y){const int r=y<2?3:2;
            for(int dx=-r;dx<=r;++dx)for(int dz=-r;dz<=r;++dz)
                if(dx*dx+dz*dz<=r*r)leaf(dx,base+y,dz);}
    } else {
        const int y=height-1;
        for(int dx=-2;dx<=2;++dx)for(int dz=-2;dz<=2;++dz)
            if(!(std::abs(dx)==2&&std::abs(dz)==2))leaf(dx,y,dz);
        leaf(0,y+1,0);
    }
    for (const auto& placement : placements) {
        const auto& q = placement.position;
        if (!Config::isValidWorldY(q.y)) return false;
        const int cx = WorldBlocks::worldToChunkX(q.x), cz = WorldBlocks::worldToChunkZ(q.z);
        if (!m_chunks.isGenerated(cx, cz)) return false;
        const BlockId current = m_world.getBlock(q.x,q.y,q.z);
        const bool replaceable = current == BlockId::AIR || isSapling(current) ||
            current == BlockId::LEAVES || current == BlockId::BIRCH_LEAVES ||
            current == BlockId::SPRUCE_LEAVES || current == BlockId::JUNGLE_LEAVES ||
            current == BlockId::ACACIA_LEAVES;
        if (!replaceable && !(q == p)) return false;
    }
    auto batch=m_world.beginBlockEditBatch();
    for (const auto& placement : placements) {
        const BlockId current = m_world.getBlock(placement.position.x, placement.position.y, placement.position.z);
        if (placement.trunk || current == BlockId::AIR || isSapling(current))
            batch.setBlock(placement.position,placement.block);
    }
    return batch.commit();
}
