#include "TestSupport.h"
#include "entity/EntityModelRegistry.h"
#include "entity/EntityManager.h"
#include "plugins/ContentMutation.h"
#include "plugins/ContentQueries.h"

#include <cstdlib>
#include <iostream>
#include <map>

namespace {
struct CaptureBackend final : model::IModelRenderBackend {
    model::Pose pose;
    uint8_t variant=0;
    model::ModelHandle upload(std::shared_ptr<const model::ModelAsset>) override {return {1,1};}
    void queue(const model::ModelDraw& draw) override {
        pose=draw.instance->pose;
        variant=draw.variant;
    }
    void flushOpaque(const glm::mat4&,const RenderEnvironment&,const glm::vec3&,float,float) override {}
    void flushBlend(const glm::mat4&,const RenderEnvironment&,const glm::vec3&,float,float) override {}
    void clear() override {}
};
void require(bool value, const char* message) {
    if (!value) { std::cerr << "FAILED: " << message << '\n'; std::exit(1); }
}
}

int main() try {
    for (auto type:{EntityType::Slime,EntityType::MagmaCube})
        for (uint8_t size=0;size<3;++size)
            require(entityVisualScale(type,size,false)==float(1u<<size),"jumping cube visual size");
    require(entityVisualScale(EntityType::Villager,2,true)==.5f &&
            entityVisualScale(EntityType::ZombieVillager,2,true)==.5f &&
            entityVisualScale(EntityType::Cow,2,true)==1.f,"juvenile scale limited to villagers");
    Entity mob;
    mob.type=EntityType::Slime;
    mob.visual.grounded=true;
    mob.nether.attackTicks=2;
    EntityMotionState motion;
    const auto step=[&] {return std::string_view(EntityPoseController::update(mob,.016f,motion,{}));};
    require(step()=="crouch","pre-jump compression");
    mob.visual.grounded=false; mob.velocity.y=4;
    require(step()=="jump","rising");
    mob.velocity.y=-2;
    require(step()=="airborne","falling");
    mob.visual.grounded=true;
    require(step()=="land","landing edge");
    mob.type=EntityType::Blaze;
    require(step()=="hover","stationary flight");
    mob.locomotionVelocity={0,2,0};
    require(step()=="fly","vertical flight");
    mob.type=EntityType::Villager;
    mob.sleeping=true;
    require(step()=="sleep","sleep overrides movement");
    mob.sleeping=false;
    mob.visual.looking=true; mob.visual.yaw=3; mob.visual.pitch=1.5f;
    mob.locomotionVelocity={0,0,-1};
    EntityMotionState slow,fast;
    for (int i=0;i<30;++i) EntityPoseController::update(mob,1.f/30,slow,{});
    for (int i=0;i<120;++i) EntityPoseController::update(mob,1.f/120,fast,{});
    require(std::abs(slow.headYaw-fast.headYaw)<.0001f && fast.headYaw<=glm::radians(65.f) &&
            fast.pitch<=glm::radians(35.f),"time-based constrained aim");
    fast.yaw=3.13f;
    mob.locomotionVelocity={.01f,0,1};
    EntityPoseController::update(mob,.016f,fast,{});
    require(fast.yaw<-3.f,"shortest arc across pi");
    mob.position.x=20;
    mob.locomotionVelocity={0,0,-1};
    EntityPoseController::update(mob,.016f,fast,{});
    require(std::abs(fast.yaw)<.001f,"teleport clears turning history");
    std::map<std::string, int> loads;
    EntityModelRegistry registry([&](const std::filesystem::path& path) {
        ++loads[path.filename().string()];
        model::LoadResult result;
        if (path.filename() == "pig.glb") {
            result.error = "fixture missing";
            return result;
        }
        auto asset = std::make_shared<model::ModelAsset>();
        const bool infected=path.filename()=="zombie_villager.glb";
        if(path.filename()=="villager.glb" || infected) {
            asset->nodes.resize(6);
            auto& nodes=asset->nodes;
            nodes[0].name="head";
            nodes[0].translation.y=infected ? 1.30f : 1.35f;
            nodes[1].name="socket:head";
            nodes[1].parent=0;
            nodes[1].translation.y=infected ? .5f : .4f;
            nodes[2].name="wear:job:1";
            nodes[2].parent=1;
            nodes[3].name="wear:level:3";
            nodes[3].parent=1;
            nodes[4].name="wear:always:0"; // intentionally orphaned
            nodes[5].name="leg_l";
            nodes[5].translation.y=.76f;
        }
        asset->animations.push_back({"idle", 1.0f, {}});
        result.asset = std::move(asset);
        return result;
    });
    registry.loadAll("fixtures");
    auto backend=std::make_unique<CaptureBackend>();
    auto& capture=*backend;
    model::ModelRenderer renderer(std::move(backend));
    registry.uploadAll(renderer);
    auto dress=[&](EntityAppearanceState state) {
        registry.queue(EntityType::Villager,78,{},glm::vec3(0,0,-1),314,{}, {},renderer,
                       glm::vec3(1),{},false,state.juvenile?.5f:1.f,state);
    };
    dress({1,3});
    const auto variant=capture.variant;
    require(capture.pose.scale[2].x==1 && capture.pose.scale[3].x==1 &&
            capture.pose.scale[4].x==0,"profession, badge and orphan fallback");
    dress({2,1});
    require(capture.pose.scale[2].x==0 && capture.pose.scale[3].x==0,"same-tick outfit invalidation");
    dress({1,3,true});
    require(capture.pose.scale[2].x==0 && capture.pose.scale[0].x>1 &&
            std::abs(capture.pose.global[1][3].y-1.75f)<.0001f &&
            std::abs(capture.pose.global[5][3].y-.76f*capture.pose.scale[5].y)<.0001f,
            "juvenile proportions preserve crown and feet");
    dress({1,3});
    require(capture.pose.scale[0].x==1 && capture.variant==variant,"adult proportions and stable seed");
    registry.queue(EntityType::ZombieVillager,79,{},glm::vec3(0,0,-1),314,{}, {},renderer,
                   glm::vec3(1),{},false,.5f,{1,3,true});
    require(capture.pose.scale[0]==glm::vec3(1.30f) &&
            std::abs(capture.pose.global[1][3].y-1.80f)<.0001f,
            "juvenile crown compensation must follow the actual head size");
    require(loads["cow.glb"] == 1, "cow model was not loaded exactly once");
    require(registry.definition(EntityType::Cow).graph != nullptr &&
            registry.definition(EntityType::Cow).graph->findAction("idle") != nullptr,
            "missing action graph did not create a safe idle fallback");
    require(registry.definition(EntityType::Pig).usesPlaceholder,
            "missing model did not use the placeholder");
    require(registry.definition(EntityType::Pig).asset->materials[0].baseColor ==
                glm::vec4(1.0f, 0.0f, 1.0f, 1.0f),
            "placeholder was not visibly magenta");
    require(registry.playAction(EntityType::Zombie, 42, "attack"),
            "fallback graph did not preserve hostile attack timing");
    const auto impact=[&](EntityType type) {
        const auto* action=registry.definition(type).graph->findAction("attack");
        require(action&&!action->events.empty(),"fallback attack has no event definition");
        return action->events.front().time+.001f;
    };
    const auto fallbackEvents = registry.advance(EntityType::Zombie, 42, impact(EntityType::Zombie));
    require(fallbackEvents.size() == 1 && fallbackEvents[0].name == "melee",
            "fallback hostile attack did not emit its gameplay event");
    require(registry.playAction(EntityType::Skeleton, 43, "attack"),
            "fallback graph did not preserve skeleton attack timing");
    const auto skeletonEvents = registry.advance(EntityType::Skeleton, 43, impact(EntityType::Skeleton));
    require(skeletonEvents.size() == 1 && skeletonEvents[0].name == "shoot",
            "fallback skeleton attack did not emit shoot");
    require(registry.playAction(EntityType::Blastling, 44, "attack"),
            "fallback graph did not preserve blastling attack timing");
    const auto blastlingEvents = registry.advance(EntityType::Blastling, 44, impact(EntityType::Blastling));
    require(blastlingEvents.size() == 1 && blastlingEvents[0].name == "explode",
            "fallback blastling attack did not emit explode");
    registry.beginFrame();registry.endFrame();
    require(registry.playing(EntityType::Zombie,42,"attack"),"invisible entity lost its animation state");
    const auto graph=registry.definition(EntityType::Zombie).graph;
    registry.loadAll("fixtures");
    require(loads["cow.glb"]==1 && registry.definition(EntityType::Zombie).graph==graph && registry.playing(EntityType::Zombie,42,"attack"),
            "resource reinitialization reloaded immutable graphs or reset animation state");
    registry.retainInstances({});
    require(!registry.playing(EntityType::Zombie,42,"attack"),"retired entity kept its animation state");
    auto supplied=std::make_shared<model::ModelAsset>();
    supplied->animations.push_back({"idle",1.0f,{}});
    Plugins::EntityContent plugin;
    plugin.key="registry_test:mob";plugin.id=4096;plugin.base=static_cast<uint16_t>(EntityType::Cow);
    plugin.model="unavailable/model.gltf";plugin.asset=supplied;
    Plugins::mutableContentState().extensions.entities.emplace(plugin.id,plugin);
    auto base=plugin;base.id=static_cast<uint16_t>(EntityType::Cow);base.key="registry_test:cow";
    Plugins::mutableContentState().extensions.entities.emplace(base.id,base);
    auto inherited=plugin;inherited.id=4097;inherited.key="registry_test:inherited";inherited.model.clear();inherited.asset.reset();
    Plugins::mutableContentState().extensions.entities.emplace(inherited.id,inherited);
    EntityModelRegistry isolated([](const auto&) {model::LoadResult failure;failure.error="independent cache has no alias";return failure;});
    isolated.loadAll("fixtures");
    require(isolated.definition(static_cast<EntityType>(plugin.id)).asset==supplied &&
        !isolated.definition(static_cast<EntityType>(plugin.id)).usesPlaceholder,"registered asset relied on a cache alias");
    require(isolated.definition(static_cast<EntityType>(inherited.id)).asset==supplied,
        "template model inheritance relied on a cache alias");
    Plugins::mutableContentState().extensions.entities.erase(plugin.id);
    Plugins::mutableContentState().extensions.entities.erase(base.id);
    Plugins::mutableContentState().extensions.entities.erase(inherited.id);
    std::cout << "entity model registry tests passed\n";
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
