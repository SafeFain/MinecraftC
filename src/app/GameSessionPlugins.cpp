#include "app/GameSession.h"

#include "Config.h"
#include "game/EntityTransferJournal.h"
#include "game/Item.h"
#include "game/SaveStore.h"
#include "player/PluginLanding.h"
#include "plugins/ContentQueries.h"
#include "plugins/Runtime.h"

#include <algorithm>
#include <cmath>
#include <utility>

bool GameSession::pluginUse(bool after) {
    if(saveStore && EntityTransferJournal::exists(saveStore->worldDirectory()))return false;
    if(lanJoining)return true;
    const Plugins::ActorScope actor(pluginContext());
    if(!terrainGenerated)return !Plugins::dispatcher();
    auto e=Plugins::event(after?MC_USE_POST:MC_USE_PRE);e.item=static_cast<uint16_t>(player.activeItem().id);
    const auto hit=world().raycast(player.getEyePosition(),player.getForward(),Config::REACH_DISTANCE);
    if(hit){e.x=hit->blockPos.x;e.y=hit->blockPos.y;e.z=hit->blockPos.z;e.block=static_cast<uint16_t>(world().getBlock(e.x,e.y,e.z));}
    return Plugins::dispatch(e);
}
Plugins::ActorContext GameSession::pluginContext() const {
    return {lanJoining?lanClient.peerId():0, static_cast<uint32_t>(dimension),
            static_cast<uint32_t>(lanJoining?MC_CLIENT:hostingLan()?MC_HOST:MC_LOCAL)};
}
std::vector<uint64_t> GameSession::pluginPlayers() const {
    if(!terrainGenerated&&!hostingLan())return {};
    std::vector<uint64_t> ids;
    if(lanJoining){for(const auto& member:replicaRoster)ids.push_back(member.id);}
    else {ids.push_back(0);for(const auto& entry:guests)ids.push_back(entry.first);}
    return ids;
}
bool GameSession::pluginPlayerById(uint64_t id,MC_PlayerSnapshot& out,uint32_t& dim) const {
    if(!terrainGenerated&&!hostingLan())return false;
    const Player* selected=nullptr;
    if((!lanJoining&&id==0)||(lanJoining&&id==lanClient.peerId())){selected=&player;dim=static_cast<uint32_t>(dimension);}
    else if(!lanJoining) {
        const auto found=guests.find(id);if(found==guests.end())return false;
        selected=&found->second->player;dim=static_cast<uint32_t>(found->second->profile.dimension);
    } else return false;
    const auto position=selected->getPosition();for(int i=0;i<3;++i)out.position[i]=position[i];
    out.health=selected->survivalStats().health();out.mode=static_cast<uint32_t>(selected->gameMode());return true;
}
bool GameSession::pluginPlayer(MC_PlayerSnapshot& out) const {
    uint32_t dim=0;const auto actor=Plugins::scopedContext()?Plugins::context():pluginContext();
    return pluginPlayerById(actor.player,out,dim);
}
bool GameSession::pluginGetBlock(int32_t x,int32_t y,int32_t z,uint16_t& id) {
    if((!terrainGenerated&&!hostingLan())||y<Config::WORLD_MIN_Y||y>=Config::WORLD_MAX_Y||std::abs(int64_t(x))>100000000||std::abs(int64_t(z))>100000000)return false;
    const auto actor=Plugins::scopedContext()?Plugins::context():pluginContext();
    if(actor.dimension>=simulations.size()||!simulations[actor.dimension])return false;
    if(!lanJoining&&actor.player&&!guests.count(actor.player))return false;
    const auto value=simulations[actor.dimension]->world.getLoadedBlock(x,y,z);if(!value)return false;
    id=static_cast<uint16_t>(*value);return true;
}
bool GameSession::pluginBlockInteraction(uint32_t dim,int32_t x,int32_t y,int32_t z,bool button,bool open) {
    if(lanJoining||dim>=simulations.size()||!simulations[dim]||!Config::isValidWorldY(y))return false;
    const auto actor=Plugins::scopedContext()?Plugins::context():pluginContext();
    if(actor.player&&(actor.dimension!=dim||!guests.count(actor.player)))return false;
    auto& terrain=simulations[dim]->world;if(!terrain.getLoadedBlock(x,y,z))return false;
    return button?terrain.activateButton({x,y,z}):terrain.setDoorOpen({x,y,z},open);
}
bool GameSession::pluginSetBlock(int32_t x,int32_t y,int32_t z,uint16_t id) {
    uint16_t old=0;if(lanJoining||!isValidBlockId(static_cast<BlockId>(id))||!pluginGetBlock(x,y,z,old))return false;
    const auto actor=Plugins::scopedContext()?Plugins::context():pluginContext();
    simulations[actor.dimension]->world.setBlock(x,y,z,static_cast<BlockId>(id));return true;
}
bool GameSession::pluginGiveItem(uint16_t raw,uint32_t count) {
    const auto id=static_cast<ItemId>(raw);if(lanJoining||(!terrainGenerated&&!hostingLan())||!isValidItemId(id)||!raw||!count||count>4096)return false;
    const auto actor=Plugins::scopedContext()?Plugins::context():pluginContext();
    Player* selected=&player;
    if(actor.player){auto found=guests.find(actor.player);if(found==guests.end())return false;selected=&found->second->player;}
    InventoryModel candidate=selected->inventory();const auto stackSize=getItemProps(id).maxStack;
    while(count){const auto amount=static_cast<uint8_t>(std::min(count,uint32_t(stackSize)));if(candidate.add({id,amount,0}))return false;count-=amount;}
    selected->inventory()=std::move(candidate);return true;
}
std::filesystem::path GameSession::pluginWorldDirectory() const {return saveStore?saveStore->worldDirectory():std::filesystem::path{};}

bool GameSession::pluginSpawnEntity(uint32_t dim,uint16_t type,const double* p) {
    if(lanJoining||!terrainGenerated||dim>=simulations.size()||!simulations[dim]||(Plugins::context().player&&!guests.count(Plugins::context().player)))return false;
    return simulations[dim]->entities.spawnMob(static_cast<EntityType>(type),{p[0],p[1],p[2]});
}
bool GameSession::pluginEntitySnapshot(uint32_t dim,uint64_t id,MC_EntitySnapshot& out,std::string& state) {
    if(!terrainGenerated||dim>=simulations.size()||!simulations[dim])return false;
    return simulations[dim]->entities.pluginSnapshot(id,out,state);
}
bool GameSession::pluginRemoveEntity(uint32_t dim,uint64_t id) {
    return !lanJoining&&terrainGenerated&&(!Plugins::context().player||guests.count(Plugins::context().player))&&dim<simulations.size()&&simulations[dim]&&simulations[dim]->entities.pluginRemove(id);
}
bool GameSession::pluginEntityIntent(uint32_t dim,uint64_t id,const MC_EntityIntent& intent) {
    return !lanJoining&&terrainGenerated&&(!Plugins::context().player||guests.count(Plugins::context().player))&&dim<simulations.size()&&simulations[dim]&&simulations[dim]->entities.pluginIntent(id,intent);
}

bool GameSession::pluginTravel(uint64_t id,uint32_t target) {
    if(lanJoining||!terrainGenerated||!Plugins::validDimension(target))return false;
    if(!id)return switchDimension(static_cast<DimensionId>(target),RuntimeClock{}.now());
    auto it=guests.find(id);if(it==guests.end())return false;
    return travelLanPlayer(*it->second,static_cast<DimensionId>(target));
}

Player* GameSession::pluginActor(uint64_t id,uint32_t& dim){
    if(!terrainGenerated&&!hostingLan()&&!(lanJoining&&lanWorldReady()))return nullptr;
    if((!lanJoining&&id==0)||(lanJoining&&id==lanClient.peerId())){dim=static_cast<uint32_t>(dimension);return &player;}
    if(lanJoining)return nullptr;
    const auto found=guests.find(id);if(found==guests.end())return nullptr;dim=static_cast<uint32_t>(found->second->profile.dimension);return &found->second->player;
}
uint64_t GameSession::pluginActionState(uint64_t id){uint32_t dim=0;const auto* p=pluginActor(id,dim);if(!p)return 0;const auto item=p->activeItem();return 1+(uint64_t(dim)<<32)+(uint64_t(p->selectedSlot())<<24)+(uint64_t(item.id)<<8)+(uint64_t(item.damage)<<48)+item.count+item.components.fingerprint();}
bool GameSession::pluginActionCooldown(uint64_t id,const std::string& key,float& out){uint32_t dim=0;auto* p=pluginActor(id,dim);if(!p||!Plugins::content().extensions.actions.count(key))return false;out=p->pluginCooldown(key);return true;}
bool GameSession::pluginActionTarget(uint64_t id,const std::string& key,bool preview,MC_ActionTarget& out,bool* handled){
    if(handled)*handled=false;
    uint32_t dim=0;auto* p=pluginActor(id,dim);const auto found=Plugins::content().extensions.actions.find(key);
    if(!p||found==Plugins::content().extensions.actions.end()||dim>=simulations.size()||!simulations[dim]||p->isSpectator()||(p->gameMode()==GameMode::Survival&&p->survivalStats().health()<=0)||(!preview&&lanJoining))return false;
    const auto& action=found->second;out={};out.size=sizeof(out);out.dimension=dim;
    const auto* item=Plugins::itemBehavior(p->activeItem().id);
    if(item&&!item->dimension.empty()&&Plugins::resolveDimension(item->dimension)!=dim)return true;
    const bool itemBound=item&&item->action==key;
    auto& terrain=simulations[dim]->world;
    const auto hit=terrain.raycast(p->getEyePosition(),p->getForward(),itemBound?action.range:Config::REACH_DISTANCE);
    if(!itemBound){if(!hit)return true;const auto* b=Plugins::blockBehavior(terrain.getBlock(hit->blockPos.x,hit->blockPos.y,hit->blockPos.z));if(!b||b->action!=key)return true;}
    if(p->gameMode()==GameMode::Survival&&action.durability&&!getItemProps(p->activeItem().id).maxDurability)return true;
    if(action.kind==MC_ACTION_TRAVEL){if(p->pluginCooldown(key)>0)return true;out.dimension=Plugins::resolveDimension(action.dimension);out.valid=out.dimension!=dim;return true;}
    if(action.target||action.contextual()){
        struct Reader{World* world;uint32_t samples=0;} reader{&terrain};
        MC_ActionViewV2 view{};view.size=sizeof(view);auto& base=view.base;base.size=sizeof(base);base.dimension=dim;base.player_id=id;base.item=static_cast<uint16_t>(p->activeItem().id);
        const auto eye=p->getEyePosition(),position=p->getPosition();const auto direction=p->getForward();
        for(int i=0;i<3;++i){base.position[i]=position[i];base.eye[i]=eye[i];base.forward[i]=direction[i];}
        base.reader=&reader;base.block=[](void* data,int32_t x,int32_t y,int32_t z,uint16_t* block)->int32_t{
            if(!block||!Config::isValidWorldY(y)||std::abs(int64_t(x))>30000000||std::abs(int64_t(z))>30000000)return -1;
            const auto value=static_cast<Reader*>(data)->world->getLoadedBlock(x,y,z);if(!value)return -1;*block=static_cast<uint16_t>(*value);return 0;};
        view.sneaking=p->sneakInput();view.source=itemBound?0:1;view.phase=preview?0:1;
        if(hit){view.hit_valid=1;for(int i=0;i<3;++i){view.hit[i]=hit->blockPos[i];view.face[i]=hit->faceNormal[i];}view.hit_block=static_cast<uint16_t>(terrain.getBlock(hit->blockPos.x,hit->blockPos.y,hit->blockPos.z));}
        const auto& generator=terrain.generator();view.generation={sizeof(MC_GenerationContext),dim,generator.getSeed(),generator.generationConfig().parameters.c_str()};view.builtin_generation=!generator.customGenerator();
        auto spawn=worldMetadata.worldSpawn;
        if(const auto sampled=generator.sampleDimensionSpawn())spawn=glm::ivec3(static_cast<int>(std::floor(sampled->x)),static_cast<int>(std::floor(sampled->y))-1,static_cast<int>(std::floor(sampled->z)));
        for(int i=0;i<3;++i)view.spawn[i]=spawn[i];
        view.layers=[](void* data,int32_t x,int32_t z,MC_ActionLayer* layers,uint32_t capacity,uint32_t* count)->int32_t{
            auto& r=*static_cast<Reader*>(data);try {if(!count||!layers||std::abs(int64_t(x))>30000000||std::abs(int64_t(z))>30000000||++r.samples>65536)return -1;
            const auto result=r.world->generator().sampleGenerationLayers(x,z);*count=static_cast<uint32_t>(result.size());
            if(capacity<result.size())return -1;
            for(size_t i=0;i<result.size();++i)layers[i]={result[i].bottom,result[i].top,result[i].present,result[i].biome};return 0;
            }catch(...){return -1;}
        };
        view.block_flags=[](void*,uint16_t raw,uint32_t* flags)->int32_t{const auto block=static_cast<BlockId>(raw);if(!flags||!isValidBlockId(block))return -1;*flags=(isFullCollisionBlock(block)?1u:0u)|(blockCollisionBoxes(block).count==0?2u:0u);return 0;};
        if(action.targetV3){
            MC_ActionViewV3 extended{};extended.size=sizeof(extended);extended.base=view;
            extended.dimension_key=Plugins::dimensionContent(dim).key.c_str();extended.generation_provider=generator.generationConfig().generator.c_str();
            MC_ActionTargetV2 target{};target.base=out;if(!action.targetV3(extended,target)||target.handled>1)return false;
            out=target.base;if(handled)*handled=target.handled!=0;
        }
        else if(action.targetV2){MC_ActionTargetV2 target{};target.base=out;if(!action.targetV2(view,target)||target.handled>1)return false;out=target.base;if(handled)*handled=target.handled!=0;}
        else if(!action.target(base,out))return false;
    }else if(hit&&hit->faceNormal.y>0){out.valid=1;out.position[0]=hit->blockPos.x+.5;out.position[1]=hit->blockPos.y+blockCollisionHeight(terrain.getBlock(hit->blockPos.x,hit->blockPos.y,hit->blockPos.z))+.001;out.position[2]=hit->blockPos.z+.5;}
    if(out.size<sizeof(out)||out.valid>1||out.dimension!=dim)return false;
    const glm::dvec3 target(out.position[0],out.position[1],out.position[2]);
    const auto origin=action.rangeFromEye?p->getEyePosition():p->getPosition();
    if(out.valid&&(!pluginSafeLanding(terrain,target)||glm::distance(origin,target)>action.range))out.valid=0;
    if(p->pluginCooldown(key)>0||(action.contextual()&&action.useCooldown>0&&p->actionUseCooldown()>0))out.valid=0;
    return true;
}
bool GameSession::pluginUseAction(uint64_t id,const std::string& key){
    MC_ActionTarget target{};bool handled=false;
    if(!pluginActionTarget(id,key,false,target,&handled))return false;
    if(target.valid)(void)pluginExecuteAction(id,key);
    return handled;
}
bool GameSession::pluginExecuteAction(uint64_t id,const std::string& key){
    if(lanJoining)return false;
    uint32_t dim=0;auto* p=pluginActor(id,dim);if(!p)return false;
    MC_ActionTarget target{};target.size=sizeof(target);if(!pluginActionTarget(id,key,false,target)||!target.valid)return false;
    const auto& action=Plugins::content().extensions.actions.at(key);
    const bool done=action.kind==MC_ACTION_TRAVEL?pluginTravel(id,target.dimension):pluginTeleport(id,target.dimension,target.position);
    if(done){p->completePluginAction(key,action.cooldown,action.durability);p->setActionUseCooldown(action.useCooldown);}
    return done;
}
bool GameSession::pluginTeleport(uint64_t id,uint32_t dim,const double* position){
    uint32_t current=0;auto* p=pluginActor(id,current);if(lanJoining||!p||current!=dim||!position||!pluginSafeLanding(simulations[dim]->world,{position[0],position[1],position[2]}))return false;p->teleport({position[0],position[1],position[2]});return true;
}
bool GameSession::pluginDimensionTime(uint32_t dim,MC_DimensionTime& out){
    if((!terrainGenerated&&!hostingLan()&&!(lanJoining&&lanWorldReady()))||dim>=simulations.size()||!simulations[dim])return false;
    out={sizeof(out),dim,0,0,simulations[dim]->daylight.phase()};const auto found=worldMetadata.timePolicies.find(dim);if(found!=worldMetadata.timePolicies.end()){out.cycle_seconds=found->second.first;out.advancing=found->second.second;}return true;
}
bool GameSession::pluginSetDimensionTime(const MC_DimensionTime& time){
    if(lanJoining||!terrainGenerated||time.dimension>=simulations.size()||!simulations[time.dimension])return false;
    worldMetadata.timePolicies[time.dimension]={time.cycle_seconds,time.advancing};simulations[time.dimension]->daylight.setPhase(time.phase);return true;
}
bool GameSession::pluginLocateStructure(uint32_t dim,const std::string& key,int32_t x,int32_t z,uint32_t range,MC_LocatedStructure& out){
    if((!terrainGenerated&&!hostingLan()&&!(lanJoining&&lanWorldReady()))||dim>=simulations.size()||!simulations[dim])return false;
    const auto found=simulations[dim]->world.generator().locatePluginStructure(key,x,z,range);if(!found)return false;out=*found;return true;
}

bool GameSession::pluginEmitParticle(const MC_ParticleEmission& e){
    if((!terrainGenerated&&!hostingLan())||!e.particle||!Plugins::content().extensions.particles.count(e.particle)||(!e.local_only&&lanJoining))return false;
    if(e.dimension==static_cast<uint32_t>(dimension)&&!particles.emitPlugin(e))return false;
    if(!e.local_only)for(const auto& entry:guests){const auto& guest=*entry.second;if(e.dimension!=static_cast<uint32_t>(guest.profile.dimension))continue;Lan::Writer writer;Lan::writeDimension(writer,guest.profile.dimension);writer.u64(guest.chunkEpoch);writer.text(e.particle);writer.u32(e.count);for(double v:e.position)writer.f64(v);lanHost.send(entry.first,{Lan::MessageType::PluginParticle,0,std::move(writer.bytes)});}
    return true;
}

bool GameSession::pluginEmitParticleV2(const MC_ParticleInstanceV2& e) {
    return e.dimension==static_cast<uint32_t>(dimension)&&particles.emitPluginV2(e);
}
