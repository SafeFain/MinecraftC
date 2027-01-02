#include "world/WorldLighting.h"

#include "Config.h"
#include "world/Block.h"
#include "world/BlockLightLogic.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/ChunkCoordinates.h"

#include <algorithm>
#include <array>
#include <queue>
#include <utility>
#include <unordered_set>
#include <vector>

void WorldLighting::rebuild() {
    std::queue<BlockLightNode> blockQueue;
    std::queue<BlockLightNode> skyQueue;
    m_chunks.withUnique([&](ChunkStore& store) {
        if (!m_lightDirty) return;
        auto findCell=[&](int wx,int y,int wz) -> std::pair<Chunk*,glm::ivec3> {
            if(!Config::isValidWorldY(y)) return {nullptr,glm::ivec3(0)};
            const int cx=ChunkCoordinates::worldToChunkX(wx),cz=ChunkCoordinates::worldToChunkZ(wz);
            Chunk* chunk=store.findUnlocked(cx,cz);
            if(chunk==nullptr||!chunk->generated.load()) return {nullptr,glm::ivec3(0)};
            return {chunk,{wx-cx*Config::CHUNK_SIZE_X,y,wz-cz*Config::CHUNK_SIZE_Z}};
        };

        struct InitializedChunk {
            Chunk* chunk = nullptr;
            std::vector<uint8_t> directLight;
        };
        const auto localIndex = [](int x, int y, int z) {
            return static_cast<size_t>(x + z * Config::CHUNK_SIZE_X +
                Config::worldYToStorageY(y) * Config::CHUNK_SIZE_X *
                    Config::CHUNK_SIZE_Z);
        };
        // Block properties are constant during this rebuild. Do not retain
        // them across plugin registry changes or assume all IDs are built in.
        struct LightProps { uint8_t damping = 0, emission = 0; bool ready = false; };
        std::array<LightProps, static_cast<size_t>(BlockId::COUNT)> properties{};
        const auto lookup = [&](BlockId id) {
            const auto index = static_cast<size_t>(id);
            if (index < properties.size() && properties[index].ready) return properties[index];
            const LightProps props{getLightDampening(id, m_chunks.content()), getLightEmission(id, m_chunks.content()), true};
            if (index < properties.size()) properties[index] = props;
            return props;
        };
        bool hasSources = false;
        std::vector<InitializedChunk> initialized;
        std::unordered_set<Chunk*> lightChanged;
        constexpr int sx = Config::CHUNK_SIZE_X, sz = Config::CHUNK_SIZE_Z;
        const auto air = lookup(BlockId::AIR);
        std::vector<uint16_t> blocks;
        store.forEachUniqueUnlocked([&](Chunk* chunk) {
            if (!chunk->generated.load() || chunk->lightingInitialized.load()) return;
            chunk->copyRawBlocks(blocks);
            lightChanged.insert(chunk);

            // Above the last occupied layer every column has the same light.
            // Check the frozen blocks and the world's air properties, including
            // worlds without skylight, before skipping any of the volume.
            int top = Config::WORLD_MAX_Y - 1;
            if (!air.damping && !air.emission) {
                const auto last = std::find_if(blocks.rbegin(), blocks.rend(), [](uint16_t id) {
                    return id != static_cast<uint16_t>(BlockId::AIR);
                });
                top -= static_cast<int>(last - blocks.rbegin()) / (sx * sz);
            }
            const uint8_t sunlight = m_skyLight ? 15 : 0;
            std::vector<uint8_t> directLight(Config::CHUNK_VOLUME, static_cast<uint8_t>(sunlight << 4));
            std::array<uint8_t, sx * sz> vertical;
            vertical.fill(sunlight);
            // Walk contiguous layers, retaining the incoming light per column.
            for (int y = top; y >= Config::WORLD_MIN_Y; --y) {
                const size_t base = localIndex(0, y, 0);
                for (int column = 0; column < sx * sz; ++column) {
                    const auto i = base + column;
                    const auto props = lookup(static_cast<BlockId>(blocks[i]));
                    auto& sky = vertical[column];
                    sky = sky > props.damping ? static_cast<uint8_t>(sky - props.damping) : 0;
                    directLight[i] = packLight({sky, props.emission});
                    if (props.emission) {
                        blockQueue.push({chunk->worldX() + column % sx, y,
                                         chunk->worldZ() + column / sx, props.emission});
                        hasSources = true;
                    }
                }
            }

            // Vertical propagation is already complete. Opaque cells cannot
            // receive lateral light even when their column is darker.
            for (int y = Config::WORLD_MIN_Y; y <= top; ++y) {
                for (int z = 0; z < sz; ++z) for (int x = 0; x < sx; ++x) {
                    const auto i = localIndex(x, y, z);
                    const uint8_t sky = directLight[i] >> 4;
                    if (sky <= 1) continue;
                    const auto darker = [&](size_t j) {
                        return (directLight[j] >> 4) + 1 < sky &&
                               lookup(static_cast<BlockId>(blocks[j])).damping < 15;
                    };
                    if ((x && darker(i - 1)) || (x + 1 < sx && darker(i + 1)) ||
                        (z && darker(i - sx)) || (z + 1 < sz && darker(i + sx)))
                        skyQueue.push({chunk->worldX() + x, y, chunk->worldZ() + z, sky});
                }
            }
            chunk->replaceRawLight(directLight);
            chunk->lightingInitialized = true;
            initialized.push_back({chunk, std::move(directLight)});
        });

    std::vector<uint8_t> neighborLight;
    for (const auto& entry : initialized) {
        Chunk* chunk = entry.chunk;
        // Resolve each adjacent chunk once under the store lock. Both old
        // and new chunks can supply light across this seam.
        constexpr int offsets[][2] = {{-1,0},{1,0},{0,-1},{0,1}};
        for (const auto& offset : offsets) {
            const int dx = offset[0], dz = offset[1];
            Chunk* neighbor = store.findUnlocked(chunk->cx + dx, chunk->cz + dz);
            if (!neighbor || !neighbor->generated.load()) continue;
            // Both directions are seeded here. Visit a new/new seam once.
            if ((dx < 0 || dz < 0) && lightChanged.contains(neighbor)) continue;
            neighbor->copyRawState(blocks, neighborLight);
            for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y; ++y) {
                for (int i = 0; i < (dx ? sz : sx); ++i) {
                    const int x = dx ? (dx < 0 ? 0 : sx - 1) : i;
                    const int z = dz ? (dz < 0 ? 0 : sz - 1) : i;
                    const int nx = x - dx * (sx - 1), nz = z - dz * (sz - 1);
                    const auto local = unpackLight(entry.directLight[localIndex(x, y, z)]);
                    const auto j = localIndex(nx, y, nz);
                    const auto other = unpackLight(neighborLight[j]);
                    if (local.sky == other.sky && local.block == other.block) continue;
                    const int wx = chunk->worldX() + x, wz = chunk->worldZ() + z;
                    const auto seed = [&](auto& queue, uint8_t a, uint8_t b) {
                        if (a > b + 1 && lookup(static_cast<BlockId>(blocks[j])).damping < 15)
                            queue.push({wx, y, wz, a});
                        if (b > a + 1) queue.push({wx + dx, y, wz + dz, b});
                    };
                    seed(skyQueue, local.sky, other.sky);
                    seed(blockQueue, local.block, other.block);
                }
            }
        }
    }

    constexpr int directions[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    auto spread=[&](std::queue<BlockLightNode>& queue,bool sky) {
        while(!queue.empty()) {
            const auto node=queue.front();queue.pop();
            auto [origin,op]=findCell(node.x,node.y,node.z);
            if(!origin)continue;
            const uint8_t current=sky?origin->getSkyLight(op.x,op.y,op.z):
                                      origin->getBlockLight(op.x,op.y,op.z);
            if(current!=node.light||current<=1)continue;
            for(const auto& d:directions) {
                const int nx=node.x+d[0],ny=node.y+d[1],nz=node.z+d[2];
                if (!Config::isValidWorldY(ny)) continue;
                Chunk* target = origin;
                glm::ivec3 p{op.x + d[0], ny, op.z + d[2]};
                if (p.x < 0 || p.x >= sx || p.z < 0 || p.z >= sz) {
                    const auto adjacent = findCell(nx, ny, nz);
                    target = adjacent.first;
                    if (!target) continue;
                    p = adjacent.second;
                }
                const uint8_t damping = lookup(target->getBlock(p.x,p.y,p.z)).damping;
                if(damping>=15)continue;
                uint8_t loss=static_cast<uint8_t>(std::max<int>(1,damping));
                if(sky&&d[1]==-1&&current==15&&damping==0)loss=0;
                const uint8_t next=current>loss?static_cast<uint8_t>(current-loss):0;
                uint8_t old=sky?target->getSkyLight(p.x,p.y,p.z):target->getBlockLight(p.x,p.y,p.z);
                if(next<=old)continue;
                if(sky)target->setSkyLight(p.x,p.y,p.z,next);
                else target->setBlockLight(p.x,p.y,p.z,next);
                lightChanged.insert(target);
                queue.push({nx,ny,nz,next});
            }
        }
    };
    spread(skyQueue,true);
    spread(blockQueue,false);
    for(Chunk* chunk:lightChanged)chunk->markDirty();
    m_lightHasSources = hasSources;
    m_lightDirty=false;
    });
}

void WorldLighting::updateLightingAt(const glm::ivec3& position) {
    updateLightingBatch(std::vector<glm::ivec3>{position});
}

void WorldLighting::updateLightingBatch(
    const std::vector<glm::ivec3>& positions) {
    struct RemovalNode { int x=0,y=0,z=0;uint8_t light=0; };
    m_chunks.withUnique([&](ChunkStore& store) {
        if(m_lightDirty)return;
        if (positions.empty()) return;
        auto findCell=[&](int wx,int y,int wz)->std::pair<Chunk*,glm::ivec3>{
            if(!Config::isValidWorldY(y))return {nullptr,glm::ivec3(0)};
            const int cx=ChunkCoordinates::worldToChunkX(wx),cz=ChunkCoordinates::worldToChunkZ(wz);
            Chunk* chunk=store.findUnlocked(cx,cz);
            if(chunk==nullptr||!chunk->generated.load())
                return {nullptr,glm::ivec3(0)};
            return {chunk,{wx-cx*Config::CHUNK_SIZE_X,y,
                                      wz-cz*Config::CHUNK_SIZE_Z}};
        };
    std::unordered_set<Chunk*> changed;
    auto get=[&](int x,int y,int z,bool sky){auto [c,p]=findCell(x,y,z);
        return c?(sky?c->getSkyLight(p.x,p.y,p.z):c->getBlockLight(p.x,p.y,p.z)):uint8_t{0};};
    auto set=[&](int x,int y,int z,bool sky,uint8_t value){auto [c,p]=findCell(x,y,z);
        if(!c)return;
        const uint8_t old=sky?c->getSkyLight(p.x,p.y,p.z):c->getBlockLight(p.x,p.y,p.z);
        if(old==value)return;
        if(sky)c->setSkyLight(p.x,p.y,p.z,value);else c->setBlockLight(p.x,p.y,p.z,value);
        changed.insert(c);};
    constexpr int dirs[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    auto updateChannel=[&](bool sky,std::queue<RemovalNode>& removal,
                           std::queue<BlockLightNode>& addition){
        while(!removal.empty()){
            const auto node=removal.front();removal.pop();
            for(const auto& d:dirs){const int x=node.x+d[0],y=node.y+d[1],z=node.z+d[2];
                const uint8_t neighbor=get(x,y,z,sky);if(neighbor==0)continue;
                const bool descendingFullSky=sky&&d[1]==-1&&node.light==15&&neighbor==15;
                if(neighbor<node.light||descendingFullSky){set(x,y,z,sky,0);removal.push({x,y,z,neighbor});}
                else addition.push({x,y,z,neighbor});
            }
        }
        while(!addition.empty()){
            const auto node=addition.front();addition.pop();
            const uint8_t current=get(node.x,node.y,node.z,sky);
            if(current!=node.light||current==0)continue;
            for(const auto& d:dirs){const int x=node.x+d[0],y=node.y+d[1],z=node.z+d[2];
                auto [target,p]=findCell(x,y,z);if(!target)continue;
                const uint8_t damping=getLightDampening(target->getBlock(p.x,p.y,p.z), m_chunks.content());
                if(damping>=15)continue;
                uint8_t loss=static_cast<uint8_t>(std::max<int>(1,damping));
                if(sky&&d[1]==-1&&current==15&&damping==0)loss=0;
                const uint8_t next=current>loss?static_cast<uint8_t>(current-loss):0;
                if(next<=get(x,y,z,sky))continue;
                set(x,y,z,sky,next);addition.push({x,y,z,next});
            }
        }
    };

    std::queue<RemovalNode> blockRemoval,skyRemoval;
    std::queue<BlockLightNode> blockAddition,skyAddition;
    std::unordered_set<uint64_t> columns;
    columns.reserve(positions.size());
    for(const glm::ivec3& position : positions) {
        const auto [cell,local]=findCell(position.x,position.y,position.z);
        if(!cell)continue;
        const uint8_t oldLight=get(position.x,position.y,position.z,false);
        const uint8_t emission=getLightEmission(
            cell->getBlock(local.x,local.y,local.z), m_chunks.content());
        if(oldLight>emission){set(position.x,position.y,position.z,false,emission);
            blockRemoval.push({position.x,position.y,position.z,oldLight});}
        else if(emission>oldLight)set(position.x,position.y,position.z,false,emission);
        if(emission>0)blockAddition.push({position.x,position.y,position.z,emission});
        for(const auto& d:dirs){const int x=position.x+d[0],y=position.y+d[1],z=position.z+d[2];
            const uint8_t value=get(x,y,z,false);if(value)blockAddition.push({x,y,z,value});}
        const uint64_t key=(static_cast<uint64_t>(static_cast<uint32_t>(
            position.x))<<32)|static_cast<uint32_t>(position.z);
        columns.insert(key);
    }
    ++m_statistics.batches;
    m_statistics.columnScans += columns.size();
    updateChannel(false,blockRemoval,blockAddition);

    for(const uint64_t key : columns) {
        const int columnX=static_cast<int>(static_cast<uint32_t>(key>>32));
        const int columnZ=static_cast<int>(static_cast<uint32_t>(key));
        uint8_t vertical=m_skyLight?15:0;
        for(int y=Config::WORLD_MAX_Y-1;y>=Config::WORLD_MIN_Y;--y){
            auto [column,p]=findCell(columnX,y,columnZ);if(!column)continue;
            const uint8_t damping=getLightDampening(column->getBlock(p.x,p.y,p.z), m_chunks.content());
            if(damping>=15)vertical=0;else if(vertical>0&&damping>0)
                vertical=static_cast<uint8_t>(vertical>damping?vertical-damping:0);
            const uint8_t old=get(columnX,y,columnZ,true);
            if(old>vertical)skyRemoval.push({columnX,y,columnZ,old});
            if(old!=vertical){
                set(columnX,y,columnZ,true,vertical);
                if(vertical>0)skyAddition.push({columnX,y,columnZ,vertical});
            }
        }
    }
    for(const glm::ivec3& position : positions)
        for(const auto& d:dirs){const int x=position.x+d[0],y=position.y+d[1],z=position.z+d[2];
            const uint8_t value=get(x,y,z,true);if(value)skyAddition.push({x,y,z,value});}
    updateChannel(true,skyRemoval,skyAddition);
    for(Chunk* chunk:changed)chunk->markDirty();
    for(const glm::ivec3& position : positions){
        const int cx=ChunkCoordinates::worldToChunkX(position.x),cz=ChunkCoordinates::worldToChunkZ(position.z);
        const int lx=position.x-cx*Config::CHUNK_SIZE_X;
        const int lz=position.z-cz*Config::CHUNK_SIZE_Z;
        if(lx==0){Chunk* n=store.findUnlocked(cx-1,cz);if(n)n->markDirty();}
        if(lx==Config::CHUNK_SIZE_X-1){Chunk* n=store.findUnlocked(cx+1,cz);if(n)n->markDirty();}
        if(lz==0){Chunk* n=store.findUnlocked(cx,cz-1);if(n)n->markDirty();}
        if(lz==Config::CHUNK_SIZE_Z-1){Chunk* n=store.findUnlocked(cx,cz+1);if(n)n->markDirty();}
    }
    });
}
