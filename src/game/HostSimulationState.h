#pragma once

#include <cstdint>
#include <glm/glm.hpp>

// The local actor's continuation state. Inventory, effects, XP, health and
// dimension positions are stored in their existing metadata fields.
struct HostSimulationState {
    uint64_t equipmentRandom=0x6a09e667f3bcc909ULL;
    glm::vec3 velocity{0};
    float yaw=0, pitch=0, fallDistance=0;
    int32_t air=300;
    uint32_t environmentTicks=0, burnTicks=0;
    float burning=0, attackTicks=100, immunity=0, lastDamage=0;
    float survivalRemainder=0, effectRemainder=0, actionCooldown=0;
    uint8_t slot=0, grounded=0, flying=0;
    double portalInside=0;
    float portalCooldown=0, portalRetry=0;

    struct Fishing {
        uint64_t random=1;
        glm::dvec3 position{0};
        glm::vec3 velocity{0};
        glm::ivec3 surface{0};
        double remainder=0;
        float animation=0, bite=0, remaining=0, cooldown=0;
        float approachDuration=0, angle=0, wake=0;
        uint8_t phase=0, luck=0, lure=0;
        int32_t slot=-1;
        uint16_t rodDamage=0;
    } fishing;

    // Keep both directions in the same explicit v27 wire order.
    template<class State,class Field>
    static void fields(State& s,Field field) {
        field(s.equipmentRandom); field(s.velocity); field(s.yaw); field(s.pitch);
        field(s.fallDistance); field(s.air); field(s.environmentTicks); field(s.burnTicks);
        field(s.burning); field(s.attackTicks); field(s.immunity); field(s.lastDamage);
        field(s.survivalRemainder); field(s.effectRemainder); field(s.actionCooldown);
        field(s.slot); field(s.grounded); field(s.flying);
        field(s.portalInside); field(s.portalCooldown); field(s.portalRetry);
        auto& f=s.fishing;
        field(f.random); field(f.position); field(f.velocity); field(f.surface);
        field(f.remainder); field(f.animation); field(f.bite); field(f.remaining);
        field(f.cooldown); field(f.approachDuration); field(f.angle); field(f.wake);
        field(f.phase); field(f.luck); field(f.lure); field(f.slot); field(f.rodDamage);
    }
};
