#pragma once

#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

#include "game/Weather.h"
#include "minecraftc/extensions.h"
#include "game/GameRules.h"
#include "world/Block.h"
#include "world/Biome.h"
#include "world/CaveGenerator.h"
#include "renderer/VisualQuality.h"
#include <cstddef>
#include <map>

class IEnvironmentView;

enum class ParticleKind : uint8_t {
    Rain, Snow, Lightning, BlockDebris, RainSplash, Trajectory, SkyMote,
    SoftTuft, Sparkle, CriticalHit, SweepAttack, OverworldMote,
    Firefly, CaveSpore, CaveDust, CaveEmber, Plugin, NetherMote, ExperienceOrb
};

inline bool supportsFireflies(Biome biome) {
    return biome == Biome::SWAMP || biome == Biome::FOREST ||
        biome == Biome::BIRCH_FOREST || biome == Biome::FLOWER_FOREST ||
        biome == Biome::JUNGLE || biome == Biome::KARST_FOREST ||
        biome == Biome::LUSH_VALLEY;
}

enum class OverworldAmbientKind : uint8_t { None, Mote, Firefly };
enum class CaveAmbientKind : uint8_t { None, Spore, Dust, Ember };

inline CaveAmbientKind selectCaveAmbient(
    DimensionId dimension, CaveBiome biome, bool underground,
    float particlesPerSecond) {
    if (dimension != DimensionId::Overworld || !underground ||
        particlesPerSecond <= 0.0f) return CaveAmbientKind::None;
    switch (biome) {
        case CaveBiome::VerdantGrotto: return CaveAmbientKind::Spore;
        case CaveBiome::DripstoneKarst:
        case CaveBiome::CrystalHollow: return CaveAmbientKind::Dust;
        case CaveBiome::VolcanicDepths: return CaveAmbientKind::Ember;
        case CaveBiome::Neutral: return CaveAmbientKind::None;
    }
    return CaveAmbientKind::None;
}

inline OverworldAmbientKind selectOverworldAmbient(
    DimensionId dimension, Biome biome, bool vegetated, bool outdoors,
    float daylight, float rainIntensity, float particlesPerSecond) {
    if (dimension != DimensionId::Overworld || particlesPerSecond <= 0.0f ||
        !outdoors || rainIntensity > 0.01f) {
        return OverworldAmbientKind::None;
    }
    if (daylight >= 0.35f && vegetated)
        return OverworldAmbientKind::Mote;
    if (daylight <= 0.25f && supportsFireflies(biome))
        return OverworldAmbientKind::Firefly;
    return OverworldAmbientKind::None;
}

struct ParticleRenderData {
    glm::vec3 position{0.0f};
    float kind = 0.0f;
    float phase = 0.0f;
    float texture = 0.0f;
    float size = 1.0f;
    float rotation = 0.0f;
    glm::vec4 color{1.0f};
};

class ParticleSystem {
public:
    static constexpr size_t MAX_PARTICLES = 2048;

    void setEnhancedVisuals(bool enabled, VisualQuality quality);
    void setEnhancedVisuals(const EnhancedVisualSettings& settings,
                            VisualQuality quality);

    void clear();
    void update(const IEnvironmentView& world, const glm::dvec3& viewer, float dt,
                float rainIntensity, uint64_t seed,
                DimensionId dimension = DimensionId::Overworld,
                float daylight = 1.0f);
    void emitBlockBreak(const glm::ivec3& position, BlockId block);
    void emitExplosion(const glm::dvec3& position);
    void emitCriticalHit(const glm::dvec3& position);
    void emitFishingSplash(const glm::dvec3& position, bool bite);
    void emitSweepAttack(const glm::dvec3& position);
    bool emitPlugin(const MC_ParticleEmission&);
    bool emitPluginV2(const MC_ParticleInstanceV2&);
    void appendLightning(const glm::dvec3& position);
    std::vector<ParticleRenderData> buildRenderData(
        const glm::dvec3& renderOrigin) const;
    void buildRenderData(const glm::dvec3& renderOrigin,
                         std::vector<ParticleRenderData>& output) const;

    size_t size() const { return m_particles.size(); }

private:
    struct Particle {
        ParticleKind kind = ParticleKind::Rain;
        glm::dvec3 position{0.0};
        glm::vec3 velocity{0.0f};
        float age = 0.0f;
        float lifetime = 1.0f;
        float phase = 0.0f;
        float texture = 0.0f;
        float size = 1.0f;
        float rotation = 0.0f;
        float angularVelocity = 0.0f;
        float gravity=0;
        glm::vec4 color{1.0f};
        bool advanced=false,collision=true,ambient=false;
        uint32_t shape=0;
        std::array<std::array<float,4>,3> drift{};
    };

    std::vector<Particle> m_particles;
    uint64_t m_randomState = 1;
    uint32_t m_pluginEmitted=0;
    uint32_t m_ambientDimension=MC_INVALID_DIMENSION;
    std::map<std::string,std::vector<std::max_align_t>> m_ambientState;
    float m_weatherEmission = 0.0f;
    float m_overworldAmbientEmission = 0.0f;
    float m_skyDaylight = 1.0f;
    EnhancedVisualConfig m_enhancedVisual{};

    uint64_t randomBits();
    float randomFloat();
    void emitWeatherParticle(const IEnvironmentView& world, const glm::dvec3& viewer,
                             uint64_t seed);

    void emitOverworldAmbient(const IEnvironmentView& world, const glm::dvec3& viewer,
                              uint64_t seed, bool firefly);
    void emitCaveAmbient(const IEnvironmentView& world, const glm::dvec3& viewer,
                         uint64_t seed, CaveAmbientKind kind);
};
