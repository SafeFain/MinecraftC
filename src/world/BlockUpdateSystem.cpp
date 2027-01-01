#include "game/BlockLoot.h"
#include "world/BlockUpdateSystem.h"
#include "world/WorldSimulation.h"
#include "world/WorldPersistence.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/WorldGenContext.h"
#include "game/DimensionRules.h"
#include "game/SurvivalBlockLogic.h"
#include "game/SurvivalRules.h"
#include <chrono>
#include <climits>

using ChunkCoordinates::worldToChunkX;
using ChunkCoordinates::worldToChunkZ;

namespace {
// Share expanded canopy nodes within an ordinary phase. The cache is
// discarded between phases and invalidated by any non-decay mutation.
struct LeafDistanceSystem {
    // An in-section path is sufficient evidence of support. Absence is
    // inconclusive, as a shorter path may cross a section or chunk boundary.
    struct Region {
        Chunk::SectionBlocks blocks;
        std::array<uint8_t,4096> distance{};
        uint64_t revision=0;
        size_t expanded=0;
        void solve(size_t limit, const Plugins::ContentState& registry) {
            std::vector<int> frontier;
            for(int i=0;i<4096;++i) {
                if(BlockBehaviorRegistry::trunk(static_cast<BlockId>(blocks[i])))frontier.push_back(i);
            }
            for(size_t head=0;head<frontier.size() && expanded<limit;++head) {
                const int at=frontier[head];
                if(distance[at]>=6)break;
                ++expanded;
                const auto visit=[&](int next) {
                    if(!distance[next] && isLeafBlock(static_cast<BlockId>(blocks[next]), registry)) {
                        distance[next]=uint8_t(distance[at]+1);
                        frontier.push_back(next);
                    }
                };
                if(at%16>0)visit(at-1);
                if(at%16<15)visit(at+1);
                if(at/16%16>0)visit(at-16);
                if(at/16%16<15)visit(at+16);
                if(at>=256)visit(at-256);
                if(at<3840)visit(at+256);
            }
        }
    };

    struct Node {
        std::vector<Redstone::Position> leaves;
        std::optional<std::pair<int,int>> missing;
        int distance=7;
    };
    std::map<Redstone::Position,Node> nodes;

    // Distances are witnessed paths. Relax the expanded graph when a trunk
    // or a shorter route is discovered. Unexpanded cells remain unknown.
    void propagate(Redstone::Position root) {
        auto& start=nodes.at(root);
        for (auto neighbor:start.leaves) {
            const auto found=nodes.find(neighbor);
            if (found!=nodes.end()) start.distance=std::min(start.distance,found->second.distance+1);
        }
        if (start.distance>=6) return;
        std::vector<Redstone::Position> work{root};
        for (size_t cursor=0;cursor<work.size();++cursor) {
            const auto& node=nodes.at(work[cursor]);
            for (auto neighbor:node.leaves) {
                const auto found=nodes.find(neighbor);
                if (found==nodes.end() || found->second.distance<=node.distance+1) continue;
                found->second.distance=node.distance+1;
                if (found->second.distance<6) work.push_back(neighbor);
            }
        }
    }

    std::optional<std::pair<int,int>> dependency;
    std::optional<int> distance(ISimulationWorld& world,glm::ivec3 p,size_t& budget) {
        dependency.reset();
        const auto start=Redstone::position(p);
        const auto cached=nodes.find(start);
        if (cached!=nodes.end() && cached->second.distance<=6) return cached->second.distance;
        std::map<Redstone::Position,int> reached{{start,0}};
        std::vector<Redstone::Position> frontier{start};
        for(size_t i=0;i<frontier.size();++i) {
            const auto q=frontier[i];
            const auto depth=reached.at(q);
            auto it=nodes.find(q);
            if(it==nodes.end()) {
                if(!budget)return std::nullopt;
                --budget;
                Node node;
                for(int side=0;side<6;++side) {
                    const auto n=Redstone::vector(q)+faceOffset(static_cast<FaceDir>(side));
                    if (!dimensionRules(world.dimension()).contains(n.y))continue;
                    const auto b=world.getLoadedBlock(n.x,n.y,n.z);
                    if(!b)node.missing=std::pair{ChunkCoordinates::worldToChunkX(n.x),ChunkCoordinates::worldToChunkZ(n.z)};
                    else if(BlockBehaviorRegistry::trunk(*b))node.distance=1;
                    else if(isLeafBlock(*b, world.registry()))node.leaves.push_back(Redstone::position(n));
                }
                it=nodes.emplace(q,std::move(node)).first;
                propagate(q);
            }
            const auto& node=it->second;
            if(node.missing)dependency=node.missing;
            if(depth+node.distance<=6)return depth+node.distance;
            if(depth==5)continue;
            for(auto n:node.leaves)
                if(reached.emplace(n,depth+1).second)frontier.push_back(n);
        }
        if(dependency)return std::nullopt;
        return 7;
    }
};
} // namespace

void BlockUpdateSystem::invalidateLeafColumn(int cx,int cz) {
    // A witnessed path may cross this chunk even if its leaf is next door.
    for(int sx=cx-1;sx<=cx+1;++sx)for(int sz=cz-1;sz<=cz+1;++sz) {
        auto first=m_leafPaths.lower_bound({sx,sz,INT_MIN});
        auto last=m_leafPaths.upper_bound({sx,sz,INT_MAX});
        m_leafPaths.erase(first,last);
    }
}

BlockUpdateSystem::LeafSection BlockUpdateSystem::leafSection(Redstone::Position p) {
    return {worldToChunkX(p.x),worldToChunkZ(p.z),(p.y-Config::WORLD_MIN_Y)/16};
}

void BlockUpdateSystem::invalidateCanopy(glm::ivec3 p) {
    // Invalidate whole intersecting sections. Once erased, overlapping
    // edits have no additional nodes to touch.
    if(m_leafPaths.empty())return;
    for(int x=worldToChunkX(p.x-6);x<=worldToChunkX(p.x+6);++x)
        for(int z=worldToChunkZ(p.z-6);z<=worldToChunkZ(p.z+6);++z)
            for(int y=(p.y-6-Config::WORLD_MIN_Y)/16;y<=(p.y+6-Config::WORLD_MIN_Y)/16;++y)
                m_leafPaths.erase({x,z,y});
}

bool BlockUpdateSystem::advance(ISimulationWorld& world, BlockTimeline& timeline,
        WorldPersistence& persistence, ChunkStore& chunks, SimulationExecutor& executor,
        IWorldDiagnostics::NaturalStats& stats, const Actions& actions) {
    using K=Redstone::EventKind;
    auto& queue=timeline.events();
    const auto start=std::chrono::steady_clock::now();

    if(!ordinary.pending) {
        ordinary.remaining=Config::BLOCK_TICK_BUDGET;
        ordinary.gravity=Config::GRAVITY_BUDGET;
    }
    size_t& work=ordinary.remaining;
    size_t& gravity=ordinary.gravity;
    size_t leaves=Config::LEAF_BUDGET;
    const auto now=queue.tick()+1;
    LeafDistanceSystem canopy;
    if(!ordinary.pending && executor.parallel &&
       queue.due(K::Gravity,now) && world.gameRules().integer(GameRuleId::RandomTickSpeed)) {
        std::map<LeafSection,std::vector<Redstone::Position>> targets;
        queue.visitOrdinary(now,work,[&](const auto& event) {
            if(event.kind!=K::Leaf)return;
            const auto key=leafSection(event.position);
            const auto cached=m_leafPaths.find(key);
            if(cached==m_leafPaths.end() || !cached->second.contains(event.position))
                targets[key].push_back(event.position);
        });
        std::vector<LeafSection> keys;
        for(const auto& [key,cells]:targets) {
            const auto [cx,cz,sy]=key;
            if(cells.size()>=16 && timeline.window().contains({cx,cz}))keys.push_back(key);
            if(keys.size()>=8)break;
        }
        if(keys.size()>=2) {
            std::vector<LeafDistanceSystem::Region> regions(keys.size());
            for(size_t i=0;i<keys.size();++i) {
                const auto [cx,cz,sy]=keys[i];
                const auto* chunk=chunks.find(cx,cz);
                if(chunk)regions[i].revision=chunk->copySection(sy,regions[i].blocks);
            }
            const auto allowance=leaves/(2*keys.size());
            executor.run(keys.size(),1,[&](size_t i) {
                if(regions[i].revision)regions[i].solve(allowance, world.registry());
            });
            for(size_t i=0;i<keys.size();++i) {
                const auto& result=regions[i];
                leaves-=result.expanded;
                stats.leafNodes+=result.expanded;
                const auto [cx,cz,sy]=keys[i];
                const auto* chunk=chunks.find(cx,cz);
                if(!chunk || chunk->blockRevision()!=result.revision)continue;
                for(auto p:targets.at(keys[i])) {
                    const int local=p.x-cx*16+(p.z-cz*16)*16+(p.y-Config::WORLD_MIN_Y-sy*16)*256;
                    if(const auto distance=result.distance[local])m_leafPaths[keys[i]][p]=distance;
                }
            }
        }
    }
    // Keep delayed work indexed while the rest of the phase runs. Replacing
    // the cell later in this tick must still cancel its delayed checks.
    const auto defer=[&](const Redstone::Event& e) {
        queue.scheduleAt(e.position,e.kind,now+1,e.payload,false,e.sequence,e.identity);
        ++queue.stats.deferred;
    };
    while(ordinary.current || (work && queue.due(K::Gravity,now))) {
        if(!ordinary.current) {
            --work;
            ordinary.current=queue.pop(K::Gravity);
        }
        const auto e=*ordinary.current;
        ordinary.current.reset();
        persistence.markTimers(worldToChunkX(e.position.x),worldToChunkZ(e.position.z));
        const auto p=Redstone::vector(e.position);
        const auto cell=world.getLoadedBlock(p.x,p.y,p.z);
        if(!cell || world.pistonReserved(p) || (e.kind==K::Gravity && !gravity)){defer(e);continue;}
        const auto id=static_cast<BlockId>(e.payload);
        if(e.kind==K::Leaf) {
            if(*cell!=id || persistence.persistentLeaf(p) || !world.gameRules().integer(GameRuleId::RandomTickSpeed))continue;
            const auto section=leafSection(e.position);
            const auto paths=m_leafPaths.find(section);
            if(paths!=m_leafPaths.end() && paths->second.contains(e.position)) {
                ++stats.leafHits;
                continue;
            }
            const auto before=leaves;
            const auto distance=canopy.distance(world,p,leaves);
            stats.leafNodes+=before-leaves;
            if(!distance) {
                if(!leaves) {
                    // Retry only this bounded six-step search in a fresh slice.
                    // Never charge another ordinary event or advance logical time.
                    ordinary.current=e;
                    ordinary.pending=true;
                    queue.stats.elapsedNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now()-start).count();
                    return false;
                }
                if(canopy.dependency)timeline.wait(e.position,K::Leaf,uint16_t(id),*canopy.dependency,&e);
            } else if(*distance<=6) {
                // Only retain a witnessed connection. Absence or an unloaded
                // border is never reused as evidence for decay.
                m_leafPaths[section][e.position]=static_cast<uint8_t>(*distance);
            } else {
                world.setBlock(p.x,p.y,p.z,BlockId::AIR);
                const auto random=WorldGenContext::hashPosition(world.terrainSeed()^now,p.x,p.y,p.z);
                if(world.gameRules().boolean(GameRuleId::BlockDrops))
                    for(auto drop:getBlockDrops(id,{},uint32_t(random), world.registry()))actions.drop(p,drop);
            }
        } else if(e.kind==K::Support) {
            canopy.nodes.clear();
            if(*cell==id)actions.check(p);
        } else if(e.kind==K::Gravity || e.kind==K::Restore) {
            if(e.kind==K::Restore)canopy.nodes.clear();
            if(e.kind==K::Gravity)--gravity;
            if (e.kind == K::Gravity) {
                const auto below = world.getLoadedBlock(p.x, p.y - 1, p.z);
                auto& falling = actions.falling;
                if (*cell == id && below && !blockCollisionBoxes(*below, world.registry()).count &&
                    std::find(falling.begin(), falling.end(), p) == falling.end())
                    falling.push_back(p);
            } else {
                const auto* resource = std::as_const(persistence).getBlockEntity(p);
                if (resource && resource->type == BlockEntityType::Resource &&
                    resource->resourceBlock == e.payload)
                    world.setBlock(p.x, p.y, p.z, id);
            }
        } else if(e.kind==K::Button) {
            ButtonState button;
            if(*cell!=id || !decodeButton(id,button, world.registry()) || !button.pressed)continue;
            if(buttonArrowTrigger(button, world.registry()) && actions.arrowPresent(p)) {
                actions.retry(p,id,buttonReleaseTicks(button, world.registry())+1);
                continue;
            }
            button.pressed=false;world.setBlock(p.x,p.y,p.z,buttonBlock(button));
            actions.release(p,button);
        }
    }
    if(queue.due(K::Gravity,now))++queue.stats.deferred;
    queue.stats.elapsedNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
    ordinary.pending=false;
    return true;
}

BlockUpdateSystem::SupportResult BlockUpdateSystem::checkSupport(
    ISimulationWorld& world, glm::ivec3 position, bool resolveLegacyTorch,
    std::vector<std::pair<glm::ivec3, ItemStack>>& drops) {
    using Action = SupportResult::Action;
    const auto at = [&](glm::ivec3 p) { return world.getLoadedBlock(p.x, p.y, p.z); };
    const auto cell = at(position);
    if (!cell || *cell == BlockId::AIR || isFluid(*cell)) return {};
    const BlockId id = *cell;
    if (world.pistonReserved(position)) return {Action::Retry, id};

    const auto& registry = world.registry();
    const auto wait = [id](glm::ivec3 p) {
        return SupportResult{Action::Wait, id, {worldToChunkX(p.x), worldToChunkZ(p.z)}};
    };
    const auto below = position - glm::ivec3(0, 1, 0);
    SupportResult result;
    DoorState door;
    const bool isDoor = decodeDoor(id, door, registry);
    bool invalid = false;
    if (const auto face = attachmentFace(id, registry)) {
        const auto support = position - faceOffset(*face);
        const auto block = at(support);
        if (!block && dimensionRules(world.dimension()).contains(support.y)) return wait(support);
        invalid = !block || !supportsAttachment(*block, id, *face, registry);
        // Loaded legacy torches may lack an orientation. Live edits must never reattach them.
        if (invalid && resolveLegacyTorch && id == BlockId::TORCH) {
            for (auto side : {FaceDir::FRONT, FaceDir::BACK, FaceDir::RIGHT, FaceDir::LEFT}) {
                const auto wall = position - faceOffset(side);
                const auto candidate = at(wall);
                if (!candidate) return wait(wall);
                if (supportsAttachment(*candidate, id, side, registry)) {
                    world.setBlock(position.x, position.y, position.z, orientedDecoration(id, side));
                    return {};
                }
            }
        }
    } else if (isDoor) {
        const auto base = below - glm::ivec3(0, door.upper ? 1 : 0, 0);
        const auto block = at(base);
        invalid = !block || !blockSupportsFace(*block, FaceDir::TOP, registry);
    } else if (isGravityBlock(id)) {
        const auto block = at(below);
        if (block && !blockCollisionBoxes(*block, registry).count) result = {Action::Fall, id};
    }

    const bool needsSoil = !BlockBehaviorRegistry::canSurvive(id, BlockId::AIR, registry);
    const auto soil = needsSoil ? at(below) : std::nullopt;
    const bool uprooted = soil && !BlockBehaviorRegistry::canSurvive(id, *soil, registry);
    if (invalid || uprooted) {
        if (world.gameRules().boolean(GameRuleId::BlockDrops)) {
            if (uprooted) {
                const auto random = WorldGenContext::hashPosition(
                    world.terrainSeed(), position.x, position.y, position.z);
                for (auto drop : getBlockDrops(id, {}, uint32_t(random), registry))
                    drops.emplace_back(position, drop);
            } else if (const auto item = itemForBlock(id, registry); item != ItemId::EMPTY) {
                drops.push_back({position, {item, 1, 0}});
            }
        }
        world.setBlock(position.x, position.y, position.z, BlockId::AIR);
    }
    if (isDoor) return {Action::RefreshDoor, id};
    return result;
}
