#pragma once

#include "entity/EntityModelRegistry.h"
#include "player/PlayerVisual.h"
#include "world/BlockLightLogic.h"

#include <memory>
#include <optional>

class IGameRenderer;

struct PlayerHandTransforms {
    std::optional<glm::mat4> right;
    std::optional<glm::mat4> left;
};

class PlayerRenderer {
public:
    static model::ModelHandle uploadSkinRig(const EntityModelRegistry&,model::ModelRenderer&,bool slim);
    void setSkin(model::ModelHandle model,RenderMaterialHandle material) {
        m_skinRig=model;
        m_skinMaterial=material;
    }
    void bind(const EntityModelRegistry& registry);
    void renderFirstPerson(IGameRenderer& renderer, const glm::mat4& projection,
                           const glm::mat4& right, const std::optional<glm::mat4>& left,
                           SmoothLightSample light);
    void update(const PlayerVisualState& state, float dt);
    PlayerHandTransforms renderThirdPerson(IGameRenderer& renderer,
                                const glm::dvec3& playerPosition,
                                const glm::dvec3& renderOrigin,
                                float yawDegrees, float pitchDegrees,
                                const glm::mat4& viewProjection,
                                SmoothLightSample light,
                                glm::vec3 sleepingFacing = glm::vec3(0.0f));

private:
    std::shared_ptr<const EntityModelDefinition> m_definition;
    EntityModelInstance m_actor;
    model::ModelHandle m_skinRig{};
    RenderMaterialHandle m_skinMaterial{};
    void queue(IGameRenderer&,model::ModelDraw) const;
    struct Arm {
        int bone = -1;
        int hand = -1;
        std::optional<glm::mat4> viewToBone;
    };
    Arm m_right, m_left;
    uint32_t m_lastSwingSequence = 0;
    std::string m_locomotion = "idle";
    int m_headNode = -1;
    bool m_bowCharging = false;
    float m_bowCharge = 0.0f;
    float m_shieldRaise = 0.0f;
    bool m_sleeping = false;
    bool m_swimming = false;
};
