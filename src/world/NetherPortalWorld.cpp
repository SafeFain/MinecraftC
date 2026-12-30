#include "world/NetherPortal.h"
#include "world/WorldBlocks.h"
#include "world/WorldStorage.h"
#include <queue>
#include <set>
#include <tuple>

bool WorldBlocks::ignitePortal(const glm::ivec3& p) {
    return NetherPortal::ignite(*this, p);
}

bool NetherPortal::ignite(WorldBlocks& world,const glm::ivec3& p) {
    if(world.dimension()!=DimensionId::Overworld&&world.dimension()!=DimensionId::Nether)return false;
    bool missing=false;
    Read read=[&](glm::ivec3 q) {auto b=world.getLoadedBlock(q.x,q.y,q.z);if(!b)missing=true;return b.value_or(BlockId::AIR);};
    for(bool alongZ:{false,true}) {
        missing=false;
        const auto frame=find(read,p,alongZ);
        if(!frame||missing)continue;
        auto activation=world.beginBlockEditBatch();
        for(int y=0;y<frame->height;++y)for(int x=0;x<frame->width;++x) {
            activation.setBlock(frame->at(x,y),frame->block());
        }
        if(!activation.commit())return false;
        world.indexNetherPortal(frame->origin);
        return true;
    }
    return false;
}

void NetherPortal::invalidateAround(WorldBlocks& world,const glm::ivec3& p) {
    auto removal=world.beginBlockEditBatch();
    std::queue<glm::ivec3> queue;
    std::set<std::tuple<int,int,int>> visited;
    for(const auto& d:FACE_OFFSETS)queue.push(p+d);
    while(!queue.empty()&&visited.size()<4096) {
        const auto q=queue.front();queue.pop();
        if(!visited.emplace(q.x,q.y,q.z).second)continue;
        const auto block=world.getBlock(q.x,q.y,q.z);
        if(!isPortal(block))continue;
        bool missing=false;
        const auto frame=find([&](glm::ivec3 r){const auto b=world.getLoadedBlock(r.x,r.y,r.z);if(!b)missing=true;return b.value_or(BlockId::AIR);},q,block==BlockId::NETHER_PORTAL_Z,true);
        if(frame||missing)continue;
        removal.setBlock(q,BlockId::AIR);
        for(const auto& d:FACE_OFFSETS)queue.push(q+d);
    }
    removal.commit();
}


void WorldBlocks::indexNetherPortal(const glm::ivec3& p) {if(m_saveStore)m_saveStore->indexNetherPortal(p);}
std::vector<glm::ivec3> WorldBlocks::savedNetherPortalsNear(const glm::dvec3& p,int radius) const {
    return m_saveStore?m_saveStore->netherPortalsNear(p,radius):std::vector<glm::ivec3>{};
}
