#include "world/BlockMutationService.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/WorldLighting.h"
#include "world/EditScope.h"
#include "world/RedstoneBlocks.h"
#include "game/DimensionRules.h"

#include <utility>

using Redstone::Position;
using Redstone::Kind;
using Redstone::Face;

using ChunkCoordinates::worldToChunkX;
using ChunkCoordinates::worldToChunkZ;

bool BlockMutationService::BlockEditBatch::commit() {
    auto& world = service.m_host;
    if (epoch != service.epoch || !world.acceptsEdit()) return false;
    if(mode==BlockEditMode::Normal && edits.size()>1)return false;
    if(mode==BlockEditMode::Bulk && edits.size()>Config::BULK_EDIT_SLICE)return false;
    std::vector<Position> partners;
    for (const auto& [p,id]:edits) {
        if(!dimensionRules(world.dimension()).contains(p.y) ||
           (mode==BlockEditMode::Explosion && id!=BlockId::AIR))return false;
        const auto old=world.getLoadedBlock(p.x,p.y,p.z);
        if (!isValidBlockId(id, world.registry()) || !old || world.pistonReserved(Redstone::vector(p))) return false;
        if (*old==id) continue;
        if(Redstone::native(*old)) {
            const auto base=Redstone::blockState(*old);
            const auto slot=Redstone::nativeSlot(*old);
            if(base && base->kind==Kind::Piston && base->power) {
                const auto head=p+Redstone::offset(base->facing);
                if(edits.contains(head))continue;
                const auto cell=world.getLoadedBlock(head.x,head.y,head.z);
                if(!cell || world.pistonReserved(Redstone::vector(head)))return false;
                if(Redstone::native(*cell) && Redstone::pistonHead(Redstone::nativeSlot(*cell)))
                    partners.push_back(head);
            } else if(Redstone::pistonHead(slot)) {
                const auto face=static_cast<Face>((unsigned(slot)-unsigned(Redstone::NativeBlock::PISTON_HEAD_FIRST))%6);
                const auto other=p+Redstone::offset(Redstone::opposite(face));
                if(edits.contains(other))continue;
                const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
                if(!cell || world.pistonReserved(Redstone::vector(other)))return false;
                const auto piston=Redstone::blockState(*cell);
                if(piston && piston->kind==Kind::Piston && piston->power && piston->facing==face)
                    partners.push_back(other);
            }
        }
        BedPart part;
        BedDirection direction;
        const bool bed=decodeBed(*old,part,direction);
        if (bed || *old==BlockId::SUNFLOWER_TOP || *old==BlockId::SUNFLOWER_BOTTOM) {
            const bool bottom=*old==BlockId::SUNFLOWER_BOTTOM;
            const auto offset=bed?bedPartnerOffset(*old):glm::ivec3(0,bottom?1:-1,0);
            const auto other=Redstone::position(Redstone::vector(p)+offset);
            if(edits.contains(other))continue;
            const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
            if(!cell)return false;
            const auto expected=bed?bedBlock(part==BedPart::Foot?BedPart::Head:BedPart::Foot,direction):
                (bottom?BlockId::SUNFLOWER_TOP:BlockId::SUNFLOWER_BOTTOM);
            if(*cell==expected) {
                if(world.pistonReserved(Redstone::vector(other)))return false;
                partners.push_back(other);
            }
            continue;
        }
        DoorState door;
        if (decodeDoor(*old,door, world.registry())) {
            DoorState replacement;
            if (decodeDoor(id,replacement, world.registry()) && sameDoorFamily(door,replacement) &&
                door.upper==replacement.upper) continue;
            const Position other{p.x,p.y+(door.upper?-1:1),p.z};
            if (edits.contains(other)) continue;
            const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
            DoorState partner;
            if (cell && decodeDoor(*cell,partner, world.registry()) && sameDoorFamily(door,partner) &&
                door.upper!=partner.upper) {
                if (world.pistonReserved(Redstone::vector(other))) return false;
                partners.push_back(other);
            }
        }
    }
    for (auto partner:partners) edits.emplace(partner,BlockId::AIR);
    if (!edits.empty()) service.apply(edits,mode);
    edits.clear();
    return true;
}

// Enqueue at the raw write, publish after the effects. A callback can commit
// another batch, but its revisions must follow all earlier writes in the FIFO.
void BlockMutationService::publishWrites() {
    if (notifying || notices.empty() || !changes.empty()) return;
    FlagScope guard(notifying);
    while (!notices.empty()) {
        const auto next = notices.front();
        notices.pop_front();
        observer(next.cx, next.cz, next.revision, next.index, next.block, next.record);
    }
}

bool BlockMutationService::effects(size_t& cursor, size_t& work) {
    FlagScope guard(pairing);
    while (cursor < changes.size() && work) {
        --work;
        const auto change = changes[cursor++];
        m_host.finishBlockChange(change.position,change.previous,change.current,change.record,change.revision);
    }
    if (cursor < changes.size()) return false;
    cursor = 0;
    changes.clear();
    publishWrites();
    return true;
}

void BlockMutationService::apply(const std::map<Position,BlockId>& edits,BlockEditMode mode) {
    if(mode==BlockEditMode::Normal && edits.size()==1) {
        const auto& [p,id]=*edits.begin();
        m_host.setBlock(p.x,p.y,p.z,id);
        return;
    }
    if(writing)throw std::logic_error("Nested block transaction");
    for(const auto& edit:edits)if(!m_host.getLoadedBlock(edit.first.x,edit.first.y,edit.first.z))
        throw std::logic_error("Unavailable block transaction target");
    FlagScope commit(inCommit);
    // A callback may open a second batch while a sliced circuit is still
    // publishing its effects. Keep the outer cursor and change list intact.
    auto outer=std::exchange(changes,{});
    {
        FlagScope transaction(writing),paired(pairing);
        for(const auto& edit:edits)m_host.setBlock(edit.first.x,edit.first.y,edit.first.z,edit.second);
    }
    // Raw writes precede all callbacks, support, fluid, light and signal work.
    // Worker mesh snapshots cannot be submitted until this main-thread call ends.
    auto pending=std::exchange(changes,std::move(outer));
    stats.batchWrites+=edits.size();
    stats.batchChanges+=pending.size();
    if(pending.empty())return;
    if(!m_host.fluidBatchActive() && !m_host.circuitPublishing()) {
        std::vector<glm::ivec3> positions;
        positions.reserve(pending.size());
        for(const auto& change:pending)positions.push_back(change.position);
        lighting.updateLightingBatch(positions);
    }
    {
        FlagScope paired(pairing);
        for(const auto& change:pending)m_host.finishBlockChange(change.position,change.previous,change.current,change.record,change.revision);
    }
    // Keep the membership set alive across the entire batch. Observer
    // transitions have already been published by finishBlockChange.
    {
        for (const auto& change:pending) {
            // This queue only checks support. Ordinary stone and air cannot
            // lose support. Keep unknown boundaries for deferred validation.
            for (int side=-1;side<6;++side) {
                const auto target=side<0?change.position:change.position+faceOffset(static_cast<FaceDir>(side));
                const auto key=Redstone::position(target);
                const auto cell=edits.find(key);
                const auto block=cell==edits.end() ? m_host.getLoadedBlock(key.x,key.y,key.z)
                                                   : std::optional<BlockId>(cell->second);
                if (block==BlockId::STONE || block==BlockId::AIR) {
                    ++stats.batchSkipped;
                    continue;
                }
                updates.notify({change.position,target,change.previous,change.current,side});
            }
        }
    }
    m_host.drainNeighbors();
    publishWrites();
    if (m_host.circuitPublishing()) return;
    ChunkGroup affected;
    for(const auto& edit:edits) {
        const int cx=worldToChunkX(edit.first.x),cz=worldToChunkZ(edit.first.z);
        if (m_sink) affected.emplace(cx,cz);
        const int x=edit.first.x-cx*16,z=edit.first.z-cz*16;
        if ((x == 0 || x == 15) && (z == 0 || z == 15)) {
            const int nx = cx + (x == 0 ? -1 : 1), nz = cz + (z == 0 ? -1 : 1);
            if (chunks.contains(nx, nz)) m_host.invalidateTogether(nx, nz);
        }
    }
    if (m_sink) m_sink(std::move(affected));
}

void BlockMutationService::publishRevision(Chunk& chunk, glm::ivec3 position, bool fluid,
                                           uint64_t tick, bool needsLighting) {
    const auto mark = [fluid, tick](Chunk& target) {
        if (fluid) target.markFluidMutation(tick);
        else target.markNonFluidMutation();
    };
    mark(chunk);
    // Atomic writes already relit the complete set. Fluids perform their own batch pass.
    if (needsLighting) lighting.updateLightingAt(position);
    const auto neighbor = [&](int x, int z) {
        auto* target = chunks.find(x, z);
        if (!target) return;
        target->markDirty();
        if (committing() && !m_host.circuitPublishing()) m_host.invalidateTogether(x, z);
        mark(*target);
    };
    const int cx = chunk.cx, cz = chunk.cz;
    const int lx = position.x - cx * Config::CHUNK_SIZE_X;
    const int lz = position.z - cz * Config::CHUNK_SIZE_Z;
    if (lx == 0) neighbor(cx - 1, cz);
    if (lx == Config::CHUNK_SIZE_X - 1) neighbor(cx + 1, cz);
    if (lz == 0) neighbor(cx, cz - 1);
    if (lz == Config::CHUNK_SIZE_Z - 1) neighbor(cx, cz + 1);
}
