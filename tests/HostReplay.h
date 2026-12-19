#pragma once

#include <bit>
#include <fstream>
#include <type_traits>

namespace HostReplay {
struct Digest {
    uint64_t hash=14695981039346656037ULL;
    void add(uint64_t value) {
        for (int i=0;i<8;++i) {
            hash=(hash^(value&255))*1099511628211ULL;
            value>>=8;
        }
    }
    template<class T> void field(const T& value) {
        if constexpr(std::is_same_v<T,float>) add(std::bit_cast<uint32_t>(value));
        else if constexpr(std::is_same_v<T,double>) add(std::bit_cast<uint64_t>(value));
        else if constexpr(std::is_integral_v<T> || std::is_enum_v<T>) add(uint64_t(value));
        else {field(value.x);field(value.y);field(value.z);}
    }
    template<class... Fields> void fields(const Fields&... values) { (field(values),...); }
    void effects(const StatusEffects& state) {
        add(state.active().size());
        for(const auto& e:state.active())fields(e.type,e.amplifier,e.remaining);
    }
    void item(const ItemStack& item) {fields(item.id,item.count,item.damage,item.components.fingerprint());}
};

constexpr std::array names{"player","entities","blocks","events","environment"};
using Frame=std::array<uint64_t,names.size()>;

inline Frame capture(const GameSession& host,const DimensionSimulation& dimension) {
    Digest player,entities,blocks,events,environment;
    const auto& actor=host.playerState();
    HostSimulationState state;
    actor.captureSimulation(state);
    HostSimulationState::fields(state,[&](const auto& value){player.field(value);});
    const auto& stats=actor.survivalStats();
    const auto& fishing=host.fishingState();
    player.fields(actor.gameMode(),actor.getPosition(),stats.health(),stats.hunger(),stats.saturation(),
                  stats.exhaustion(),stats.foodTickTimer(),actor.experience().level(),
                  actor.experience().progress(),fishing.phase,fishing.position,fishing.biteSeconds);
    for(size_t i=0;i<InventoryModel::STORAGE_SIZE;++i)player.item(actor.inventory().slot(i));
    for(const auto& item:actor.inventory().armor())player.item(item);

    player.fields(actor.selectedSlot(),actor.getYaw(),actor.getPitch());
    player.item(actor.inventory().offhand());
    player.effects(actor.statusEffects());
    player.add(actor.pluginCooldowns().size());
    for(const auto& [key,remaining]:actor.pluginCooldowns()) {
        player.add(key.size());
        for(unsigned char byte:key)player.add(byte);
        player.field(remaining);
    }
    const auto population=dimension.entities.populationState();
    EntityPopulationState::fields(population,[&](auto value){entities.field(value);});
    std::vector<uint64_t> records;
    for(const auto& e:dimension.entities.entities()) {
        Digest record;
        record.fields(e.type,e.position,e.velocity,e.health,e.ageSeconds,e.actionCooldown,
                      e.behaviorSeed,e.inGround,e.playerOwned,e.projectileDamage,e.stuckSeconds,
                      e.burningSeconds,e.burnDamageSeconds,e.attackPending,e.attackElapsed,
                      e.attackImpactResolved,e.playerHitRemaining,e.sleeping,
                      e.hurtImmunity.remaining,e.hurtImmunity.lastDamage,e.experienceOrb.value,
                      e.experienceOrb.count,e.lootingLevel,e.villager.profession,e.villager.level,
                      e.nativeTickAccumulator,e.portalCooldown,e.portalRetry,e.despawning,
                      e.pluginStateVersion,e.pluginMovement,e.pluginIntentUntil,e.pluginState.size());
        record.item(e.item);
        record.effects(e.effects);
#define REPLAY_NETHER_FIELD(type,name,value) record.field(e.nether.name);
        MC_NETHER_STATE_FIELDS(REPLAY_NETHER_FIELD)
#undef REPLAY_NETHER_FIELD
        const auto& v=e.villager;
        record.fields(v.experience,v.offerSeed,v.claimedBed,v.claimedWorkstation,v.hasBed,
                      v.hasWorkstation,v.professionLocked,v.lastRestockDay,v.restocksToday,
                      v.growthSeconds,v.breedingCooldown,v.defenseCooldown,v.reputation,
                      v.reputationDay,v.tradesToday);
        for(auto use:v.uses)record.add(use);
        for(auto demand:v.demand)record.add(demand);
        for(const auto& food:v.food)record.item(food);
        for(unsigned char byte:e.pluginState)record.add(byte);
        records.push_back(record.hash);
    }
    std::sort(records.begin(),records.end());
    for(auto value:records)entities.add(value);

    std::vector<uint16_t> data;
    for(const auto* chunk:dimension.world.getSimulationChunks()) {
        if(dimension.world.chunkState(chunk->cx,chunk->cz)!=World::QueryState::Known)continue;
        blocks.fields(chunk->cx,chunk->cz);
        chunk->copyRawBlocks(data);
        for(auto id:data)blocks.add(id);
    }
    const auto timers=dimension.world.scheduledSnapshot();
    events.fields(timers.tick,timers.sequence,timers.inTick);
    for(const auto& e:timers.events)
        events.fields(e.position,e.kind,e.due,e.identity,e.sequence,e.value,e.payload);
    events.add(dimension.world.pistonMotions().size());
    for(const auto& motion:dimension.world.pistonMotions()) {
        events.fields(motion.id,motion.base,Redstone::block(motion.piston),motion.extending,
                      motion.age,motion.moves.size(),motion.destroyed.has_value());
        if(motion.destroyed)events.field(*motion.destroyed);
        for(const auto& move:motion.moves)events.fields(move.from,move.to,move.block,move.persistentLeaf);
        events.add(motion.additionalDestroy.size());
        for(const auto& p:motion.additionalDestroy)events.field(p);
    }
    const auto& weather=dimension.weather.saveState();
    environment.fields(host.metadata().seed,host.activeDimension(),dimension.ticks,
                       dimension.daylight.phase(),weather.raining,weather.thundering,
                       weather.rainTicks,weather.thunderTicks,weather.sequence);
    environment.field(host.metadata().dayNightDurationSeconds);
    for(const auto& rule:GAME_RULES)
        if(rule.id!=GameRuleId::DayNightDuration)
            environment.field(dimension.world.gameRules().get(rule.id).number);
    return {player.hash,entities.hash,blocks.hash,events.hash,environment.hash};
}

inline void compare(const std::vector<Frame>& reference,const std::vector<Frame>& replay,int fps) {
    if(reference.size()!=replay.size())throw std::runtime_error("Replay length changed");
    for(size_t i=0;i<reference.size();++i)for(size_t j=0;j<names.size();++j) {
        if(reference[i][j]==replay[i][j])continue;
        throw std::runtime_error("Host replay divergence at tick "+std::to_string(i+1)+
            " in "+names[j]+" fps="+std::to_string(fps)+" expected="+
            std::to_string(reference[i][j])+" actual="+std::to_string(replay[i][j]));
    }
}
} // namespace HostReplay
