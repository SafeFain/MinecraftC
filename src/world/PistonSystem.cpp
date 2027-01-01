#include "game/BlockLoot.h"
#include "world/EditScope.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/WorldPersistence.h"
#include "world/BlockMutationService.h"
#include "world/WorldSimulation.h"
#include "world/FluidScheduler.h"
#include "world/PistonSystem.h"
#include "game/DimensionRules.h"
#include "world/BlockStorage.h"
#include "world/RedstoneBlocks.h"
#include "world/RedstoneWiring.h"
#include "world/BlockEntityLogic.h"
#include "world/RedstonePersistence.h"
#include "world/NetherPortal.h"
#include <limits>
#include <climits>
#include <utility>

using Redstone::Position;
using Redstone::Face;
using Redstone::Kind;

using ChunkCoordinates::worldToChunkX;
using ChunkCoordinates::worldToChunkZ;

void PistonSystem::restore() {
    if (!m_saveStore) return;
    State restored;
    restored.motions = m_saveStore->loadPistonMotions();
    for (const auto& motion : restored.motions) {
        restored.nextMotion = std::max(restored.nextMotion, motion.id);
        for (const auto& edit : motion.edits())
            if (!restored.reservations.emplace(edit.first,motion.id).second)
                throw std::runtime_error("Overlapping piston journal entries");
    }
    data = std::move(restored);
}

bool PistonSystem::scan(size_t& work) {
    while (data.motionCursor < data.motions.size() && work) { --work; ++data.motionCursor; }
    if (data.motionCursor < data.motions.size()) return false;
    data.motionCursor = 0;
    return true;
}

bool PistonSystem::pistonReserved(const glm::ivec3& p) const {
    return data.reservations.count(Redstone::position(p))!=0;
}
bool PistonSystem::chunkPinned(int cx,int cz,bool replica) const {
    if(replica)for(const auto& motion:data.motions)for(const auto& edit:motion.edits())
        if(worldToChunkX(edit.first.x)==cx && worldToChunkZ(edit.first.z)==cz)return true;
    for(auto it=data.reservations.lower_bound({cx*16,Config::WORLD_MIN_Y,INT_MIN});it!=data.reservations.end() && it->first.x<(cx+1)*16;++it)
        if(worldToChunkZ(it->first.z)==cz)return true;
    return false;
}
namespace {
Redstone::PushReaction pistonReaction(BlockId id, const Plugins::ContentState& registry) {
    using Reaction=Redstone::PushReaction;
    if(isFluid(id) || id==BlockId::FIRE || id==BlockId::SNOW_LAYER)return Reaction::Destroy;
    if(id==BlockId::CRYING_OBSIDIAN || respawnAnchorCharge(id)>=0)return Reaction::Block;
    if(const auto state=Redstone::blockState(id);state && Redstone::thin(state->kind))return Reaction::Destroy;
    if(id==BlockId::BEDROCK || id==BlockId::OBSIDIAN || NetherPortal::isPortal(id) ||
       id==BlockId::CRAFTING_TABLE || workstationTypeForBlock(id) || blockEntityTypeForBlock(id)) {
        // Circuit blocks have timing state too; only an unextended piston and
        // redstone block may move. Thin attached circuits break at the endpoint.
        const auto state=Redstone::blockState(id);
        if(!state)return Reaction::Block;
        if(Redstone::thin(state->kind))return Reaction::Destroy;
        if(state->kind==Kind::Piston)return state->power?Reaction::Block:Reaction::Move;
        return state->kind==Kind::Block || state->kind==Kind::Lamp || state->kind==Kind::Observer?Reaction::Move:Reaction::Block;
    }
    if(Redstone::native(id) && Redstone::pistonHead(Redstone::nativeSlot(id)))return Reaction::Block;
    ButtonState button;DoorState door;
    if(isTorch(id)||decodeButton(id,button, registry)||decodeDoor(id,door, registry)||isBed(id)||(getBlockProps(id, registry).shape==RenderShape::Cross || getBlockProps(id, registry).shape==RenderShape::CeilingCross || getBlockProps(id, registry).shape==RenderShape::Spike))return Reaction::Destroy;
    return Reaction::Move;
}
}
bool PistonSystem::startPiston(Position p,bool extending) {
    if(pistonReserved(Redstone::vector(p)) || data.motions.size()>=4096)return false;
    const auto id=world.getLoadedBlock(p.x,p.y,p.z);const auto state=id?Redstone::blockState(*id):std::nullopt;
    if(!state || state->kind!=Kind::Piston)return false;
    if(data.nextMotion==std::numeric_limits<uint64_t>::max())throw std::overflow_error("Piston transaction identity exhausted");
    Redstone::PistonMotion motion;motion.id=++data.nextMotion;motion.base=p;motion.piston=*state;motion.extending=extending;
    const auto query=[&](Position q)->std::optional<Redstone::PushCell> {
        if(!dimensionRules(world.dimension()).contains(q.y)||pistonReserved(Redstone::vector(q)))return {};
        const auto block=world.getLoadedBlock(q.x,q.y,q.z);if(!block)return {};
        const auto* entity=std::as_const(m_persistence).getBlockEntity(Redstone::vector(q));
        const auto reaction=entity && entity->type!=BlockEntityType::Redstone?Redstone::PushReaction::Block:pistonReaction(*block, world.registry());
        return Redstone::PushCell{static_cast<uint16_t>(*block),reaction};
    };
    if(extending) {
        const auto plan=Redstone::planPush(motion.head(),state->facing,query);if(!plan)return false;
        motion.moves=plan->moves;motion.destroyed=plan->destroy;
    } else {
        if(world.getLoadedBlock(motion.head().x,motion.head().y,motion.head().z)!=motion.headBlock())return false;
        const auto target=motion.head()+Redstone::offset(state->facing);
        if(state->alternate && dimensionRules(world.dimension()).contains(target.y)) {
            const auto cell=query(target);
            if(!cell)return false;
            if(cell->block && cell->reaction==Redstone::PushReaction::Move)
                motion.moves.push_back({target,motion.head(),cell->block});
        }
    }
    if(!Redstone::validMotion(motion))return false;
    ItemStack destroyed;
    if(motion.destroyed) {
        const auto destroyedPosition=Redstone::vector(*motion.destroyed);const auto destroyedId=world.getBlock(destroyedPosition.x,destroyedPosition.y,destroyedPosition.z);
        if(!isFluid(destroyedId) && destroyedId!=BlockId::FIRE)destroyed={itemForBlock(destroyedId, world.registry()),1,0};
        DoorState door;std::optional<glm::ivec3> partner;
        if(decodeDoor(destroyedId,door, world.registry()))partner=destroyedPosition+glm::ivec3(0,door.upper?-1:1,0);
        else if(isBed(destroyedId))partner=destroyedPosition+bedPartnerOffset(destroyedId);
        else if(destroyedId==BlockId::SUNFLOWER_BOTTOM || destroyedId==BlockId::SUNFLOWER_TOP)partner=destroyedPosition+glm::ivec3(0,destroyedId==BlockId::SUNFLOWER_TOP?-1:1,0);
        if(partner) {
            const auto other=world.getLoadedBlock(partner->x,partner->y,partner->z);if(!other)return false;
            if(*other!=BlockId::AIR)motion.additionalDestroy.push_back(Redstone::position(*partner));
        }
    }
    if(!Redstone::validMotion(motion))return false;
    for(auto& move:motion.moves)move.persistentLeaf=m_persistence.persistentLeaf(Redstone::vector(move.from));
    data.motions.push_back(motion);
    for(const auto& edit:motion.edits())data.reservations.emplace(edit.first,motion.id);
    // Write ahead of the first voxel change. A partially flushed cross-chunk
    // save is repaired by the same journal overlay in every chunk load path.
    try {
        if (m_saveStore) m_saveStore->savePistonMotion(motion);
    } catch (...) {
        for (const auto& edit : motion.edits()) data.reservations.erase(edit.first);
        data.motions.pop_back();
        throw;
    }
    m_edit.apply(motion.edits(),BlockEditMode::Atomic);
    if(!destroyed.empty() && world.gameRules().boolean(GameRuleId::BlockDrops))drop(Redstone::vector(*motion.destroyed),destroyed);
    sound(Redstone::vector(p),extending);
    return true;
}
bool PistonSystem::advance(size_t& work, const std::function<void(Position)>& enqueue) {
    while(data.motionRemaining && work) {
        --work;--data.motionRemaining;
        auto& index=data.motionCursor;
        auto& motion=data.motions[index];bool loaded=true;
        for(const auto& edit:motion.edits())if(!world.getLoadedBlock(edit.first.x,edit.first.y,edit.first.z))loaded=false;
        if(!loaded){++index;continue;}
        if(motion.age<2) {
            const auto direction=glm::dvec3(Redstone::vector(Redstone::offset(motion.extending?motion.piston.facing:Redstone::opposite(motion.piston.facing))));
            const double progress=motion.age*.5;
            const auto sweep=[&](Position from,BlockId block) {
                const auto boxes=blockCollisionBoxes(block, world.registry());
                for(unsigned i=0;i<boxes.count;++i) {
                    const auto minimum=glm::dvec3(Redstone::vector(from))+direction*progress+glm::dvec3(boxes.boxes[i].min);
                    const auto maximum=glm::dvec3(Redstone::vector(from))+direction*progress+glm::dvec3(boxes.boxes[i].max);
                    data.sweeps.push_back({minimum,maximum,direction*.5});
                }
            };
            for(const auto& move:motion.moves)sweep(move.from,static_cast<BlockId>(move.block));
            sweep(motion.extending?motion.base:motion.head(),motion.headBlock());
            ++motion.age;
            if(m_saveStore)m_saveStore->savePistonMotion(motion);
        }
        if(motion.age==2) {
            const auto edits=motion.edits();m_edit.apply(edits,BlockEditMode::Atomic);
            for(const auto& move:motion.moves)
                if(move.persistentLeaf)m_persistence.protectLeaf(Redstone::vector(move.to));
            if(m_saveStore) {
                std::set<std::pair<int,int>> chunks;
                for(const auto& edit:edits)chunks.emplace(worldToChunkX(edit.first.x),worldToChunkZ(edit.first.z));
                m_chunks.withUnique([&](ChunkStore&){for(const auto& key:chunks){m_persistence.saveOverrides(key.first,key.second);m_persistence.saveBlockEntities(key.first,key.second);}});
            }
            const auto completedId=motion.id;
            for(const auto& edit:edits) {
                data.reservations.erase(edit.first);
                enqueue(edit.first);
                m_fluids.scheduleAround(Redstone::vector(edit.first));
            }
            data.motions.erase(data.motions.begin()+static_cast<std::ptrdiff_t>(index));
            if(m_saveStore)m_saveStore->erasePistonMotion(completedId);
        } else ++index;
    }
    if(data.motionRemaining)return false;
    data.motionCursor=0;
    while(data.requestCursor<data.pistonRequests.size() && work) {
        --work;
        const auto request=data.pistonRequests[data.requestCursor++];
        // A blocked push can depend on an obstruction twelve blocks away,
        // a reserved cell or a chunk outside the signal neighborhood.
        if(!startPiston(request.first,request.second))enqueue(request.first);
    }
    if(data.requestCursor<data.pistonRequests.size())return false;
    data.requestCursor=0;data.pistonRequests.clear();return true;
}

std::vector<BlockCollisionBox> PistonSystem::collisionBoxesAt(const glm::ivec3& p, bool pending) const {
    const auto fixed=blockCollisionBoxes(world.getBlock(p.x,p.y,p.z), world.registry());
    std::vector<BlockCollisionBox> result(fixed.boxes.begin(),fixed.boxes.begin()+fixed.count);
    for(const auto& motion:visible(pending)) {
        const auto direction=glm::dvec3(Redstone::vector(Redstone::offset(motion.extending?motion.piston.facing:Redstone::opposite(motion.piston.facing))));
        const auto add=[&](Position from,BlockId block) {
            const auto offset=glm::dvec3(Redstone::vector(from)-p)+direction*(motion.age*.5);
            const auto boxes=blockCollisionBoxes(block, world.registry());
            for(unsigned i=0;i<boxes.count;++i) {
                const auto minimum=offset+glm::dvec3(boxes.boxes[i].min),maximum=offset+glm::dvec3(boxes.boxes[i].max);
                if(glm::any(glm::lessThanEqual(maximum,glm::dvec3(0))) || glm::any(glm::greaterThanEqual(minimum,glm::dvec3(1))))continue;
                result.push_back({glm::vec3(glm::max(minimum,glm::dvec3(0))),glm::vec3(glm::min(maximum,glm::dvec3(1)))});
            }
        };
        for(const auto& move:motion.moves)add(move.from,static_cast<BlockId>(move.block));
        add(motion.extending?motion.base:motion.head(),motion.headBlock());
    }
    return result;
}
