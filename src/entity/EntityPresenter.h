#pragma once

#include "entity/EntityModelRegistry.h"
#include "entity/EntityPresentation.h"
#include "entity/EntityManager.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

#include <glm/glm.hpp>

class IGameRenderer;
class ILightSampler;

// Owns all entity model assets, animation instances and per-frame model
// drawing. EntityManager only knows this through IEntityPresentation.
class EntityPresenter final : public IEntityPresentation {
public:
    void initializeModels(const std::filesystem::path& assetRoot,
                          IGameRenderer& renderer);
    // Reuses the loaded definitions, GPU handles and immutable animation graphs
    // of another dimension. Instances stay per-dimension.
    void shareAssetsFrom(const EntityPresenter& source);
    struct Actor {
        uint64_t id;
        EntityType type;
        glm::dvec3 position;
        glm::vec3 facing, size;
        uint32_t behaviorSeed;
        float ageSeconds, hurtFlashSeconds, burningSeconds, scale;
        bool sleeping;
        EntityAppearanceState appearance;
    };
    struct Drop {
        glm::dvec3 position;
        float ageSeconds;
        uint32_t behaviorSeed;
        ItemStack item;
        std::string pluginState;
    };
    struct Orb { glm::dvec3 position; float ageSeconds; uint32_t value; };
    struct Frame {
        std::vector<Actor> actors;
        std::vector<Drop> drops;
        std::vector<Orb> orbs;
        std::vector<DeadEntityRender> dead;
    };
    void beginTick(const EntityManager& entities) const;
    void setInterpolation(double alpha) const;
    void capture(const EntityManager& entities) const;
    const Frame& frame() const { return m_frame; }
    void render(IGameRenderer& renderer, const glm::mat4& viewProjection,
                const glm::dvec3& renderOrigin,
                const ILightSampler& world) const;

    bool hasVisual(EntityType type) const override;
    void clearInstances() override;
    bool play(EntityType type, uint64_t id, std::string_view action) override;
    EntityAttackTiming attackTiming(EntityType type) const override;
    void updateVisual(const Entity&,float) override;
    void seekAction(EntityType,uint64_t,std::string_view,float) override;
    void setLocomotion(EntityType type, uint64_t id, float speed) override;
    void advance(EntityType type, uint64_t id, float dt) override;

private:
    // Drawing and animation queries run from const session views.
    struct Origin { EntityType type; glm::dvec3 position; };
    mutable std::unordered_map<uint64_t,Origin> m_origins;
    mutable double m_alpha=1;
    mutable Frame m_frame;
    mutable EntityModelRegistry m_modelRegistry;
};
