#include "entity/EntityPresenter.h"

#include "entity/EntityAttackTiming.h"
#include "entity/EntityManager.h"
#include "renderer/GameRenderer.h"
#include "world/WorldViews.h"

#include <cmath>
#include <string>

namespace {

glm::vec3 renderColor(EntityType type) {
    switch (type) {
        case EntityType::Item: return {0.95f, 0.78f, 0.22f};
        case EntityType::Cow: return {0.34f, 0.20f, 0.12f};
        case EntityType::Pig: return {0.92f, 0.52f, 0.58f};
        case EntityType::Sheep: return {0.88f, 0.88f, 0.82f};
        case EntityType::Chicken: return {0.92f, 0.90f, 0.72f};
        case EntityType::Zombie: return {0.20f, 0.48f, 0.28f};
        case EntityType::Skeleton: return {0.72f, 0.72f, 0.68f};
        case EntityType::Spider: return {0.16f, 0.08f, 0.07f};
        case EntityType::Blastling: return {0.35f, 0.72f, 0.30f};
        case EntityType::Villager: return {0.56f, 0.36f, 0.22f};
        case EntityType::ZombieVillager: return {0.27f, 0.48f, 0.29f};
        case EntityType::IronGolem: return {.78f, .79f, .70f};
        case EntityType::Arrow: return {0.58f, 0.42f, 0.20f};
        case EntityType::PrimedTnt: return {0.86f, 0.18f, 0.12f};
    }
    return {1.0f, 0.0f, 1.0f};
}

int compatibilityTexture(EntityType type) {
    switch (type) {
        case EntityType::Cow: return 0;
        case EntityType::Pig: return 1;
        case EntityType::Sheep: return 2;
        case EntityType::Chicken: return 3;
        case EntityType::Zombie: return 4;
        case EntityType::Skeleton: return 5;
        case EntityType::Spider: return 6;
        case EntityType::Blastling: return 7;
        case EntityType::Villager: return 9;
        case EntityType::ZombieVillager: return 10;
        case EntityType::IronGolem: return 11;
        case EntityType::Item:
        case EntityType::Arrow:
        case EntityType::PrimedTnt: return 8;
    }
    return 8;
}

} // namespace

void EntityPresenter::initializeModels(const std::filesystem::path& assetRoot,
                                       IGameRenderer& renderer) {
    m_modelRegistry.loadAll(assetRoot, renderer.capabilities().gameplay
        ? &renderer.modelRenderer().assets() : nullptr);
    if (renderer.capabilities().gameplay)
        m_modelRegistry.uploadAll(renderer.modelRenderer());
}

void EntityPresenter::shareAssetsFrom(const EntityPresenter& source) {
    m_modelRegistry.shareAssets(source.m_modelRegistry);
}

void EntityPresenter::beginTick(const EntityManager& entities) const {
    // Never reuse a position that was interpolated for an earlier draw.
    m_alpha=1;
    capture(entities);
    m_origins.clear();
    m_origins.reserve(entities.entities().size());
    for(const auto& e:entities.entities())m_origins.emplace(e.id,Origin{e.type,e.position});
}

void EntityPresenter::setInterpolation(double alpha) const {
    m_alpha=glm::clamp(alpha,0.,1.);
}

void EntityPresenter::capture(const EntityManager& entities) const {
    auto& frame=m_frame;
    frame.actors.clear();
    frame.drops.clear();
    frame.orbs.clear();
    frame.dead=entities.deadEntityRenders();
    for(const auto& e:entities.entities()) {
        auto position=e.position;
        if(m_alpha<1) {
            const auto previous=m_origins.find(e.id);
            if(previous!=m_origins.end() && previous->second.type==e.type) {
                const auto& origin=previous->second.position;
                const auto delta=e.position-origin;
                if(glm::dot(delta,delta)<=16.)position=glm::mix(origin,e.position,m_alpha);
            }
        }
        if(e.type==EntityType::Item) {
            frame.drops.push_back({position,e.ageSeconds,e.behaviorSeed,e.item,e.pluginState});
        } else if(e.type==EntityType::ExperienceOrb) {
            if(e.health>0)frame.orbs.push_back({position,e.ageSeconds,e.experienceOrb.value});
        } else {
            frame.actors.push_back({e.id,e.type,position,e.facing,EntityManager::entitySize(e),
                e.behaviorSeed,e.ageSeconds,e.hurtFlashSeconds,e.burningSeconds,
                EntityManager::visualScale(e),e.sleeping,entityAppearance(e)});
        }
    }
}

void EntityPresenter::render(IGameRenderer& renderer,
                             const glm::mat4& viewProjection,
                             const glm::dvec3& renderOrigin,
                             const ILightSampler& world) const {
    m_modelRegistry.beginFrame();
    for (const auto& entity : m_frame.actors) {
        glm::vec3 color = renderColor(entity.type);
        glm::vec3 visualTint(1.0f);
        if (entity.type == EntityType::PrimedTnt) {
            const float flash = std::fmod(entity.ageSeconds, 0.25f) < 0.10f
                ? 1.0f : 0.0f;
            color = glm::mix(glm::vec3(0.86f, 0.18f, 0.12f),
                             glm::vec3(1.0f), flash);
        } else if (entity.hurtFlashSeconds > 0.0f) {
            color = {1.0f, 0.16f, 0.16f};
            visualTint = color;
        } else if (entity.burningSeconds > 0.0f) {
            const float pulse = 0.08f * std::sin(entity.ageSeconds * 18.0f);
            color = {1.0f, 0.32f + pulse, 0.08f};
            visualTint = color;
        }
        const glm::vec3 position(
            glm::dvec3(entity.position) - renderOrigin);
        const glm::vec3 size = entity.size;
        const SmoothLightSample light = world.sampleLight(
            entity.position + glm::dvec3(0.0, size.y * 0.5, 0.0));
        if (m_modelRegistry.hasModel(entity.type) &&
            renderer.capabilities().gameplay) {
            m_modelRegistry.queue(entity.type, entity.id, entity.position,
                entity.facing, entity.behaviorSeed,
                renderOrigin, glm::vec3(0.0f), renderer.modelRenderer(),
                visualTint, light, entity.sleeping,
                entity.scale, entity.appearance);
            continue;
        }
        const float facingLength = std::hypot(entity.facing.x, entity.facing.z);
        const float yaw = facingLength > 0.001f
            ? std::atan2(-entity.facing.x, -entity.facing.z)
            : static_cast<float>(entity.behaviorSeed % 628u) * 0.01f;
        renderer.renderCompatibilityEntityCube(
            position, size, color, compatibilityTexture(entity.type), yaw,
            viewProjection, light);
    }
    for (const auto& dead : m_frame.dead) {
        if (!m_modelRegistry.hasModel(dead.type) ||
            !renderer.capabilities().gameplay) continue;
        m_modelRegistry.queue(dead.type, dead.id, dead.position,
            dead.facing, dead.behaviorSeed, renderOrigin,
            glm::vec3(0.0f), renderer.modelRenderer(),
            glm::vec3(1.0f),
            world.sampleLight(dead.position + glm::dvec3(0.0, 0.8 * dead.scale, 0.0)), false, dead.scale, dead.appearance);
    }
    m_modelRegistry.endFrame();
    std::vector<uint64_t> liveModels;
    liveModels.reserve(m_frame.actors.size()+m_frame.dead.size());
    for (const auto& entity : m_frame.actors) liveModels.push_back(entity.id);
    for (const auto& entity : m_frame.dead)
        liveModels.push_back(entity.id);
    m_modelRegistry.retainInstances(liveModels);
    renderer.flushModels(viewProjection);
}

bool EntityPresenter::hasVisual(EntityType type) const {
    return m_modelRegistry.hasModel(type);
}

void EntityPresenter::clearInstances() { m_frame={}; m_origins.clear(); m_alpha=1; m_modelRegistry.clearInstances(); }

bool EntityPresenter::play(EntityType type, uint64_t id,
                           std::string_view action) {
    return m_modelRegistry.playAction(type, id, std::string(action));
}

EntityAttackTiming EntityPresenter::attackTiming(EntityType type) const {
    const EntityAttackTiming fallback = defaultAttackTiming(type);
    if (!m_modelRegistry.hasModel(type)) return fallback;
    const auto& definition = m_modelRegistry.definition(type);
    if (!definition.graph) return fallback;
    const auto* action =
        definition.graph->findAction(definition.graph->actionFor("attack"));
    if (!action) return fallback;
    const float speed = std::isfinite(action->speed) && action->speed > 0.0f
        ? action->speed : 1.0f;
    EntityAttackTiming timing = fallback;
    timing.duration = action->duration / speed;
    timing.event = EntityAttackEvent::None;
    for (const auto& event : action->events) {
        const EntityAttackEvent kind = attackEventFromName(event.name);
        if (kind == EntityAttackEvent::None) continue;
        timing.event = kind;
        timing.impact = event.time / speed;
        break;
    }
    return timing;
}

void EntityPresenter::updateVisual(const Entity& entity,float dt) {
    m_modelRegistry.updateVisual(entity,dt);
}
void EntityPresenter::seekAction(EntityType type,uint64_t id,std::string_view action,float elapsed) {
    m_modelRegistry.seekAction(type,id,std::string(action),elapsed);
}

void EntityPresenter::setLocomotion(EntityType type, uint64_t id, float speed) {
    m_modelRegistry.setLocomotion(type, id, speed);
}

void EntityPresenter::advance(EntityType type, uint64_t id, float dt) {
    // Animation events remain presentation-local; simulation owns combat events.
    (void)m_modelRegistry.advance(type, id, dt);
}
