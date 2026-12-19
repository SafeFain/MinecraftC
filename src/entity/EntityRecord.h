#pragma once
#include "game/Experience.h"
#include "entity/EntityAttack.h"
#include <cmath>

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "entity/NetherMobs.h"
#include "game/Item.h"
#include "game/StatusEffects.h"
#include "game/VillagerTrade.h"

// Per-dimension clocks are independent of the lifetime of individual chunks.
struct EntityPopulationState {
    uint32_t spawnSequence=0, experienceRandom=0x639ba17d;
    uint64_t spawnPlayerCursor=0, villageLifeCursor=0;
    float spawn=0, spawner=0, villageLife=0, experienceMerge=0, hostPickup=0;

    bool operator==(const EntityPopulationState&) const = default;
    bool valid() const {
        return experienceRandom && spawn>=0 && spawn<4 && spawner>=0 && spawner<1 &&
            villageLife>=0 && std::isfinite(villageLife) && experienceMerge>=0 &&
            experienceMerge<1 && hostPickup>=0 && hostPickup<=.101f;
    }
    template<class State,class Field>
    static void fields(State& s,Field field) {
        field(s.spawnSequence); field(s.experienceRandom);
        field(s.spawnPlayerCursor); field(s.villageLifeCursor);
        field(s.spawn); field(s.spawner); field(s.villageLife);
        field(s.experienceMerge); field(s.hostPickup);
    }
};

// The attack clock and impact latch must be restored together. A visual
// animation or a new runtime ID cannot tell whether damage was delivered.
struct EntitySimulationState {
    float actionCooldown=0,stuckSeconds=0,burningSeconds=0,burnDamageSeconds=0;
    float immunity=0,lastDamage=0,nativeAccumulator=0,portalCooldown=0,portalRetry=0;
    float attackElapsed=0;
    EntityAttackTiming attack;
    uint8_t flags=0;
    enum Flag : uint8_t { Provoked=1, Sleeping=2, Attacking=4, ImpactResolved=8 };
    template<class State,class Field>
    static void fields(State& s,Field visit) {
        visit(s.actionCooldown);visit(s.stuckSeconds);visit(s.burningSeconds);visit(s.burnDamageSeconds);
        visit(s.immunity);visit(s.lastDamage);visit(s.nativeAccumulator);
        visit(s.portalCooldown);visit(s.portalRetry);visit(s.attackElapsed);
        visit(s.attack.duration);visit(s.attack.impact);
    }
    bool valid() const {
        bool ok=true;
        fields(*this,[&](float value){if(!std::isfinite(value)||value<0)ok=false;});
        return ok && nativeAccumulator<1 && flags<16 && attack.event<=EntityAttackEvent::Explode &&
            attack.duration>0 && (attack.event==EntityAttackEvent::None || attack.impact<=attack.duration);
    }
};

// Durable entity partition shared by chunk persistence, entity transfer
// journals and the simulation. Runtime-only data (navigation, AI state,
// statistics, render state and runtime IDs) is never part of this record.
// WorldMetadata::PersistedEntity is an alias of this type so the save format
// and every existing spelling stay unchanged.
struct EntityRecord {
    uint16_t type = 0;
    glm::dvec3 position{0.0};
    glm::vec3 velocity{0.0f};
    float health = 0.0f;
    float ageSeconds = 0.0f;
    ItemStack item;
    uint32_t behaviorSeed = 0;
    uint8_t flags = 0;
    float projectileDamage = 0.0f;
    VillagerData villager;
    std::string pluginState="{}";
    uint32_t pluginStateVersion=0;
    NetherMobState nether;
    std::vector<ActiveStatusEffect> effects;
    ExperienceOrbState experienceOrb;
    EntitySimulationState simulation{};
};
