#pragma once

#include "entity/EntityLogic.h"
#include "model/GltfLoader.h"
#include "model/AnimationMixer.h"
#include "model/ModelRenderer.h"
#include "world/BlockLightLogic.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace model { class ModelRenderer; }

struct ModelSocket {
    int node;
    std::string semantic;
};
struct ModelAttachment {
    enum class Condition { Always, Profession, Level, Saddle, Variant, Attack, Missing };
    int node;
    Condition condition;
    int value;
};
struct EntityAppearanceProfile {
    int socket(std::string_view semantic) const;
    std::vector<ModelSocket> sockets;
    std::vector<ModelAttachment> attachments;
    std::vector<int> juvenileBones;
};

struct EntityModelDefinition {
    // Players are presentation-only and never consume a serialized entity ID.
    std::optional<EntityType> type;
    std::filesystem::path filename;
    std::shared_ptr<const model::ModelAsset> asset;
    std::shared_ptr<const model::AnimationGraphAsset> graph;
    model::ModelHandle handle{};
    bool usesPlaceholder = false;
    EntityAppearanceProfile appearance{};
};

// Mutable state belongs to one actor. Definitions and GPU resources are shared.
struct EntityModelInstance {
    model::ModelInstance instance;
    model::AnimationMixer mixer;

    void bind(const EntityModelDefinition&);
    model::Pose& evaluateLocal(const EntityModelDefinition&, EntityAppearanceState = {},
                               int variant = 0, bool attacking = false);
    void compose(const EntityModelDefinition&);
    void queue(const EntityModelDefinition&, model::ModelRenderer&, model::ModelDraw draw) const;
};

struct Entity;
struct EntityVisualProfile {
    float yawLimit=65, pitchLimit=35, turnRate=180, smoothing=.12f;
    int head=-1;
};
struct EntityMotionState {
    glm::dvec3 previous{};
    float yaw=0, headYaw=0, pitch=0, land=0, rate=1;
    bool active=false, grounded=false, dirty=true;
    std::string loop;
};

class EntityPoseController {
public:
    static const char* update(const Entity&,float,EntityMotionState&,const EntityVisualProfile&);
};

class EntityModelRegistry {
public:
    using Loader = std::function<model::LoadResult(const std::filesystem::path&)>;
    explicit EntityModelRegistry(Loader loader = [](const std::filesystem::path& path) { return model::loadGltf(path); });

    const std::shared_ptr<const EntityModelDefinition>& playerDefinition() const { return m_player; }
    void loadPlayer(
        const std::filesystem::path& assetRoot, model::ModelRenderer& renderer);
    void loadAll(const std::filesystem::path& assetRoot, model::ModelAssetCache* cache = nullptr);
    void clearInstances();
    void shareAssets(const EntityModelRegistry& source) {
        clearInstances();m_definitions=source.m_definitions;m_cache=source.m_cache;
        m_placeholder=source.m_placeholder;m_player=source.m_player;m_loaded=source.m_loaded;
    }
    void uploadAll(model::ModelRenderer& renderer);
    const EntityModelDefinition& definition(EntityType type) const;
    bool hasModel(EntityType type) const;
    void updateVisual(const Entity&,float);
    void seekAction(EntityType,uint64_t,const std::string&,float);
    void setLocomotion(EntityType type, uint64_t id, float speed);
    bool playAction(EntityType type, uint64_t id, const std::string& semantic,
                    model::PlayPolicy policy = model::PlayPolicy::Replace);
    std::vector<model::FiredAnimationEvent> advance(EntityType type, uint64_t id,
                                                     float dt);
    bool playing(EntityType type, uint64_t id, const std::string& semantic);
    void beginFrame();
    void queue(EntityType type, uint64_t id, const glm::dvec3& position,
               const glm::vec3& facing, uint32_t behaviorSeed,
               const glm::dvec3& renderOrigin, const glm::vec3& cameraPosition,
               model::ModelRenderer& renderer, const glm::vec3& visualTint,
               SmoothLightSample light = {}, bool sleeping = false, float scale = 1.0f,
               EntityAppearanceState appearance = {});
    void endFrame();
    void retainInstances(const std::vector<uint64_t>& live);
    void measurePerformance(bool enabled) { m_measure=enabled; }
    double poseCpuMs() const { return m_poseCpuMs; }
    double queueCpuMs() const { return m_queueCpuMs; }

private:
    Loader m_loader;
    std::vector<EntityModelDefinition> m_definitions;
    model::ModelAssetCache m_cache;
    std::shared_ptr<const model::ModelAsset> m_placeholder;
    std::shared_ptr<const EntityModelDefinition> m_player;
    struct InstanceEntry : EntityModelInstance {
        EntityMotionState motion;
        EntityAppearanceState appearance{};
        int variant=-1;
        bool attacking=false;
        EntityVisualProfile profile;
        EntityType type = EntityType::Cow;
        bool initialized = false;
        uint64_t retentionEpoch=0;
    };
    std::map<uint64_t, InstanceEntry> m_instances;
    uint64_t m_retentionEpoch=0;
    bool m_loaded=false;
    bool m_measure=false;
    double m_poseCpuMs=0, m_queueCpuMs=0;
    InstanceEntry& ensure(EntityType type, uint64_t id);
};
