#include "world/World.h"
#include "world/EditScope.h"
#include "world/RedstoneBlocks.h"
#include "game/DimensionRules.h"

#include <utility>

using Redstone::Position;
using Redstone::Kind;
using Redstone::Face;

bool World::BlockEditBatch::commit() {
    if ((world.redstoneTickPending() && !world.m_runningInteractive) || world.m_replicaMode) return false;
    if(mode==BlockEditMode::Normal && edits.size()>1)return false;
    if(mode==BlockEditMode::Bulk && edits.size()>Config::BULK_EDIT_SLICE)return false;
    std::vector<Position> partners;
    for (const auto& [p,id]:edits) {
        if(!dimensionRules(world.dimension()).contains(p.y) ||
           (mode==BlockEditMode::Explosion && id!=BlockId::AIR))return false;
        const auto old=world.getLoadedBlock(p.x,p.y,p.z);
        if (!isValidBlockId(id, world.m_content.state()) || !old || world.pistonReserved(Redstone::vector(p))) return false;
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
        if (decodeDoor(*old,door)) {
            DoorState replacement;
            if (decodeDoor(id,replacement) && sameDoorFamily(door,replacement) &&
                door.upper==replacement.upper) continue;
            const Position other{p.x,p.y+(door.upper?-1:1),p.z};
            if (edits.contains(other)) continue;
            const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
            DoorState partner;
            if (cell && decodeDoor(*cell,partner) && sameDoorFamily(door,partner) &&
                door.upper!=partner.upper) {
                if (world.pistonReserved(Redstone::vector(other))) return false;
                partners.push_back(other);
            }
        }
    }
    for (auto partner:partners) edits.emplace(partner,BlockId::AIR);
    if (!edits.empty()) world.applyBlockTransaction(edits,mode);
    edits.clear();
    return true;
}

void World::applyBlockTransaction(const std::map<Position,BlockId>& edits,BlockEditMode mode) {
    if(mode==BlockEditMode::Normal && edits.size()==1) {
        const auto& [p,id]=*edits.begin();
        setBlock(p.x,p.y,p.z,id);
        return;
    }
    if(m_edit.writing)throw std::logic_error("Nested block transaction");
    for(const auto& edit:edits)if(!getLoadedBlock(edit.first.x,edit.first.y,edit.first.z))
        throw std::logic_error("Unavailable block transaction target");
    FlagScope commit(m_edit.committing);
    // A callback may open a second batch while a sliced circuit is still
    // publishing its effects. Keep the outer cursor and change list intact.
    auto outer=std::exchange(m_edit.changes,{});
    {
        FlagScope transaction(m_edit.writing),paired(m_edit.paired);
        for(const auto& edit:edits)setBlock(edit.first.x,edit.first.y,edit.first.z,edit.second);
    }
    // Raw writes precede all callbacks, support, fluid, light and signal work.
    // Worker mesh snapshots cannot be submitted until this main-thread call ends.
    auto pending=std::exchange(m_edit.changes,std::move(outer));
    m_naturalStats.batchWrites+=edits.size();
    m_naturalStats.batchChanges+=pending.size();
    if(pending.empty())return;
    if(!m_fluidBatchActive && !m_redstone.publishing) {
        std::vector<glm::ivec3> positions;
        positions.reserve(pending.size());
        for(const auto& change:pending)positions.push_back(change.position);
        m_lighting.updateLightingBatch(positions);
    }
    {
        FlagScope paired(m_edit.paired);
        for(const auto& change:pending)finishBlockChange(change.position,change.previous,change.current,change.record,change.revision);
    }
    // Keep the membership set alive across the entire batch. Observer
    // transitions have already been published by finishBlockChange.
    {
        FlagScope collecting(m_draining);
        for (const auto& change:pending) {
            // This queue only checks support. Ordinary stone and air cannot
            // lose support. Keep unknown boundaries for deferred validation.
            for (int side=-1;side<6;++side) {
                const auto target=side<0?change.position:change.position+faceOffset(static_cast<FaceDir>(side));
                const auto key=Redstone::position(target);
                const auto cell=edits.find(key);
                const auto block=cell==edits.end() ? getLoadedBlock(key.x,key.y,key.z)
                                                   : std::optional<BlockId>(cell->second);
                if (block==BlockId::STONE || block==BlockId::AIR) {
                    ++m_naturalStats.batchSkipped;
                    continue;
                }
                if (m_notified.insert(key).second)
                    m_neighbors.push_back({change.position,target,change.previous,change.current,side});
            }
        }
    }
    drainNeighbors();
    if (m_redstone.publishing) return;
    ChunkGroup chunks;
    for(const auto& edit:edits) {
        const int cx=worldToChunkX(edit.first.x),cz=worldToChunkZ(edit.first.z);
        if (m_transactionSink) chunks.emplace(cx,cz);
        const int x=edit.first.x-cx*16,z=edit.first.z-cz*16;
        if ((x == 0 || x == 15) && (z == 0 || z == 15)) {
            const int nx = cx + (x == 0 ? -1 : 1), nz = cz + (z == 0 ? -1 : 1);
            if (m_chunks.contains(nx, nz)) invalidateTogether(nx, nz);
        }
    }
    if (m_transactionSink) m_transactionSink(std::move(chunks));
}
