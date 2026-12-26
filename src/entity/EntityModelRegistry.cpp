#include "core/Utf8Path.h"
#include "entity/EntityModelRegistry.h"
#include <chrono>
#include <charconv>
#include "entity/EntityManager.h"
#include "entity/EntityAttackTiming.h"
#include "model/AnimationGraph.h"
#include "model/ModelRenderer.h"
#include "debug/Log.h"

#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

namespace {
EntityAppearanceProfile appearanceProfile(const model::ModelAsset& asset,std::optional<EntityType> type) {
    EntityAppearanceProfile profile;
    using Rule=ModelAttachment::Condition;
    for(int i=0;i<int(asset.nodes.size());++i) {
        const auto& node=asset.nodes[i];
        std::string_view name=node.name;
        if(name.starts_with("socket:") && name.size()>7) profile.sockets.push_back({i,node.name.substr(7)});
        if(type==EntityType::Villager || type==EntityType::ZombieVillager) {
            if(name=="body" || name=="head" || name.starts_with("arm_") || name.starts_with("leg_"))
                profile.juvenileBones.push_back(i);
        }
        if(!name.starts_with("wear:")) continue;
        name.remove_prefix(5);
        const auto colon=name.find(':');
        const auto key=name.substr(0,colon);
        int value=0;
        Rule rule=Rule::Missing;
        if(colon!=name.npos && node.parent>=0 && size_t(node.parent)<asset.nodes.size() &&
           asset.nodes[node.parent].name.starts_with("socket:") && asset.nodes[node.parent].name.size()>7) {
            const auto end=name.data()+name.size();
            const auto parsed=std::from_chars(name.data()+colon+1,end,value);
            if(parsed.ec==std::errc{} && parsed.ptr==end) {
                if(key=="job" && value>0 && value<int(VillagerProfession::Count)) rule=Rule::Profession;
                if(key=="level" && value>=1 && value<=5) rule=Rule::Level;
                if(key=="saddle" && value==1) rule=Rule::Saddle;
                if(key=="variant" && value>=0 && value<3) rule=Rule::Variant;
                if(key=="attack" && value==1) rule=Rule::Attack;
                if(key=="always" && value==0) rule=Rule::Always;
            }
        }
        if(rule==Rule::Missing) LOG_WARN("Missing socket or invalid attachment " << node.name);
        profile.attachments.push_back({i,rule,value});
    }
    return profile;
}

void dressPose(model::Pose& pose,const EntityModelDefinition& def,EntityAppearanceState state,
               int variant,bool attacking) {
    using Rule=ModelAttachment::Condition;
    for(const auto& part:def.appearance.attachments) {
        bool visible=false;
        switch(part.condition) {
        case Rule::Always: visible=true;break;
        case Rule::Profession: visible=!state.juvenile && state.profession==part.value;break;
        case Rule::Level: visible=!state.juvenile && state.profession && state.level==part.value;break;
        case Rule::Saddle: visible=state.saddled;break;
        case Rule::Variant: visible=variant==part.value;break;
        case Rule::Attack: visible=attacking;break;
        case Rule::Missing: break;
        }
        if(!visible) pose.scale[part.node]=glm::vec3(0);
    }
    // Keep the crown and feet at their bind heights before uniform scaling.
    if(state.juvenile) for(int i:def.appearance.juvenileBones) {
        const auto& name=def.asset->nodes[i].name;
        auto& offset=pose.translation[i];
        if(name=="head") {
            constexpr float growth=.30f;
            const int crown=def.appearance.socket("head");
            if(crown>=0) offset.y-=pose.translation[crown].y*growth;
            pose.scale[i]*=1.0f+growth;
        }
        else if(name=="body") {offset.y-=.09f;pose.scale[i]*=glm::vec3(.94f,.91f,.94f);}
        else if(name.starts_with("arm_")) {offset.y-=.12f;offset.x*=.95f;pose.scale[i]*=.84f;}
        else {offset.y*=.92f;pose.scale[i].y*=.92f;}
    }
}

float visualPhase(uint32_t seed) {
    return float((seed*2654435761u)>>8)/16777216.f;
}

std::shared_ptr<const model::ModelAsset> makePlaceholder() {
    auto asset = std::make_shared<model::ModelAsset>();
    asset->materials.push_back({glm::vec4(1, 0, 1, 1), -1,
                                model::AlphaMode::Opaque, 0.5f, true});
    model::Primitive primitive;
    primitive.material = 0;
    const glm::vec3 corners[] = {
        {-.5f,0,-.5f},{.5f,0,-.5f},{.5f,1,-.5f},{-.5f,1,-.5f},
        {-.5f,0,.5f},{.5f,0,.5f},{.5f,1,.5f},{-.5f,1,.5f}};
    const uint32_t faces[][4] = {{0,1,2,3},{5,4,7,6},{4,0,3,7},
        {1,5,6,2},{3,2,6,7},{4,5,1,0}};
    const glm::vec3 normals[] = {{0,0,-1},{0,0,1},{-1,0,0},
        {1,0,0},{0,1,0},{0,-1,0}};
    for (int face = 0; face < 6; ++face) {
        const uint32_t base = static_cast<uint32_t>(primitive.vertices.size());
        const glm::vec2 uv[] = {{0,0},{1,0},{1,1},{0,1}};
        for (int corner = 0; corner < 4; ++corner) {
            model::Vertex vertex;
            vertex.position = corners[faces[face][corner]];
            vertex.normal = normals[face];
            vertex.uv = uv[corner];
            primitive.vertices.push_back(vertex);
        }
        primitive.indices.insert(primitive.indices.end(),
            {base,base+1,base+2,base,base+2,base+3});
    }
    asset->primitives.push_back(std::move(primitive));
    model::Node node;
    node.primitives.push_back(0);
    asset->nodes.push_back(std::move(node));
    asset->sceneRoots.push_back(0);
    asset->boundsMin = {-0.5f, 0.0f, -0.5f};
    asset->boundsMax = {0.5f, 1.0f, 0.5f};
    return asset;
}

std::shared_ptr<const model::AnimationGraphAsset> fallbackGraph(
    const model::ModelAsset& asset, EntityType type) {
    type=entityTemplate(type);
    auto graph = std::make_shared<model::AnimationGraphAsset>();
    graph->layers = {
        {"base", 0, model::LayerBlendMode::Override,
         std::vector<float>(asset.nodes.size(), 1.0f)},
        {"action", 100, model::LayerBlendMode::Override,
         std::vector<float>(asset.nodes.size(), 1.0f)},
        {"reaction", 200, model::LayerBlendMode::Additive,
         std::vector<float>(asset.nodes.size(), 1.0f)},
        {"death", 300, model::LayerBlendMode::Override,
         std::vector<float>(asset.nodes.size(), 1.0f)}
    };
    auto add = [&](const std::string& name, const std::string& layer,
                   bool loop, int priority) {
        const model::AnimationClip* clip = asset.findClip(name);
        model::AnimationActionDefinition action;
        action.name = action.clip = name;
        action.layer = layer;
        action.loop = loop;
        action.duration = clip ? std::max(clip->duration, 0.001f) : 1.0f;
        action.priority = priority;
        graph->actions.emplace(name, action);
        graph->bindings.emplace(name, name);
    };
    add("idle", "base", true, 0);
    add("walk", "base", true, 0);
    add("hurt", "reaction", false, 200);
    add("death", "death", false, 300);
    model::AnimationActionDefinition attack;
    attack.name = attack.clip = "attack";
    attack.layer = "action";
    attack.priority = 100;
    const EntityAttackTiming timing = defaultAttackTiming(type);
    attack.duration = timing.duration;
    attack.events.push_back({attackEventName(timing.event), timing.impact});
    graph->actions.emplace("attack", attack);
    graph->bindings.emplace("attack", "attack");
    return graph;
}

std::string graphContractError(EntityType type,
                               const model::AnimationGraphAsset& graph) {
    type=entityTemplate(type);
    for (const char* semantic : {"idle", "walk", "hurt", "death"})
        if (!graph.findAction(graph.actionFor(semantic)))
            return std::string("missing required semantic action ") + semantic;
    const bool hostile = type == EntityType::Zombie || type == EntityType::Skeleton ||
                         type == EntityType::Spider || type == EntityType::Blastling ||
                         type == EntityType::ZombieVillager || type == EntityType::IronGolem;
    if (!hostile && !nativeNetherMob(type)) return {};
    const model::AnimationActionDefinition* attack =
        graph.findAction(graph.actionFor("attack"));
    if (!attack) return "missing required hostile attack action";
    const char* requiredEvent = type == EntityType::Skeleton ? "shoot" :
        (type == EntityType::Blastling ? "explode" : "melee");
    for (const auto& event : attack->events)
        if (event.name == requiredEvent) return {};
    return std::string("attack is missing required event ") + requiredEvent;
}

void loadRig(EntityModelDefinition& definition, const std::filesystem::path& path) {
    definition.appearance=appearanceProfile(*definition.asset,definition.type);
    const std::filesystem::path graphPath = path.parent_path() /
        (pathToUtf8(path.stem()) + ".anim.json");
    model::AnimationGraphLoadResult loadedGraph =
        model::loadAnimationGraph(graphPath, *definition.asset);
    if (loadedGraph && definition.type) {
        const std::string contract = graphContractError(
            *definition.type, *loadedGraph.graph);
        if (!contract.empty()) {
            loadedGraph.graph.reset();
            loadedGraph.error = pathToUtf8(graphPath) + ": " + contract;
        }
    }
    if (!loadedGraph) {
        if (!definition.type) throw std::runtime_error("Player animation graph: " + loadedGraph.error);
        LOG_WARN("Entity action graph fallback for " << pathToUtf8(graphPath)
                 << ": " << loadedGraph.error);
        definition.graph = fallbackGraph(*definition.asset, *definition.type);
    } else definition.graph = std::move(loadedGraph.graph);
}
}

int EntityAppearanceProfile::socket(std::string_view semantic) const {
    for (const auto& socket : sockets)
        if (socket.semantic == semantic) return socket.node;
    return -1;
}

void EntityModelInstance::bind(const EntityModelDefinition& definition) {
    instance = {};
    mixer.reset(definition.asset.get(), definition.graph.get());
    mixer.play(definition.graph->actionFor("idle"));
}

model::Pose& EntityModelInstance::evaluateLocal(const EntityModelDefinition& definition,
                                               EntityAppearanceState appearance,
                                               int variant, bool attacking) {
    mixer.evaluateLocal(instance.pose);
    dressPose(instance.pose, definition, appearance, variant, attacking);
    return instance.pose;
}

void EntityModelInstance::compose(const EntityModelDefinition& definition) {
    model::composeGlobals(*definition.asset, instance.pose);
    model::updatePalettes(*definition.asset, instance);
    instance.revision = mixer.revision();
    instance.evaluatedBy = nullptr;
}

void EntityModelInstance::queue(const EntityModelDefinition& definition, model::ModelRenderer& renderer,
                                model::ModelDraw draw) const {
    draw.model = definition.handle;
    draw.instance = &instance;
    renderer.queue(draw);
}

void EntityModelRegistry::loadPlayer(
    const std::filesystem::path& assetRoot, model::ModelRenderer& renderer) {
    const auto path = assetRoot / "models/player/player.glb";
    const auto& loaded = renderer.assets().load(path);
    if (!loaded) throw std::runtime_error("Player model: " + loaded.error);
    // A graphics rebuild may change the GPU generation without changing the CPU rig.
    auto definition = std::make_shared<EntityModelDefinition>();
    if (m_player && m_player->asset == loaded.asset) {
        *definition = *m_player;
    } else {
        definition->filename = path.filename();
        definition->asset = loaded.asset;
        loadRig(*definition, path);
    }
    definition->handle = renderer.upload(definition->asset);
    m_player = std::move(definition);
}

EntityModelRegistry::EntityModelRegistry(Loader loader)
    : m_loader(std::move(loader)), m_definitions{{
        {EntityType::Cow,"cow.glb",{},{},{},false},
        {EntityType::Pig,"pig.glb",{},{},{},false},
        {EntityType::Sheep,"sheep.glb",{},{},{},false},
        {EntityType::Chicken,"chicken.glb",{},{},{},false},
        {EntityType::Zombie,"zombie.glb",{},{},{},false},
        {EntityType::Skeleton,"skeleton.glb",{},{},{},false},
        {EntityType::Spider,"spider.glb",{},{},{},false},
        {EntityType::Blastling,"blastling.glb",{},{},{},false},
        {EntityType::Villager,"villager.glb",{},{},{},false},
        {EntityType::ZombieVillager,"zombie_villager.glb",{},{},{},false},
        {EntityType::IronGolem,"iron_golem.glb",{},{},{},false}}},
      m_cache(m_loader), m_placeholder(makePlaceholder()) {
#define NETHER_MODEL(type,egg,key,label,h,x,y,z,s,d,monster,fire) m_definitions.push_back({EntityType::type,key ".glb",{},{},{},false});
    MC_NETHER_MOBS(NETHER_MODEL)
#undef NETHER_MODEL
    m_definitions.push_back({EntityType::GhastFireball,"ghast_fireball.glb",{},{},{},false});
    m_definitions.push_back({EntityType::BlazeFireball,"blaze_fireball.glb",{},{},{},false});
    m_definitions.push_back({EntityType::ThrownPotion,"thrown_potion.glb",{},{},{},false});
    m_definitions.push_back({EntityType::EnderPearl,"ender_pearl.glb",{},{},{},false});
    m_definitions.push_back({EntityType::Slime,"slime.glb",{},{},{},false});
}

void EntityModelRegistry::loadAll(const std::filesystem::path& assetRoot, model::ModelAssetCache* cache) {
    const std::filesystem::path root = assetRoot / "models" / "entities";
    for(const auto& entry:Plugins::content().extensions.entities) {
        const auto type=static_cast<EntityType>(entry.first);const auto& e=entry.second;
        auto it=std::find_if(m_definitions.begin(),m_definitions.end(),[&](const auto& d){return d.type==type;});
        if(it==m_definitions.end()) {
            const auto base=definition(static_cast<EntityType>(e.base));
            m_definitions.push_back({type,e.model.empty()?base.filename:e.model,{},{},{},false});
        } else if(!e.model.empty())it->filename=e.model;
    }
    for (EntityModelDefinition& definition : m_definitions) {
        const std::filesystem::path path = (root / definition.filename).lexically_normal();
        const auto previousAsset=definition.asset;
        const auto registered=Plugins::content().extensions.entities.find(static_cast<uint16_t>(*definition.type));
        auto supplied=registered!=Plugins::content().extensions.entities.end() ? registered->second.asset : nullptr;
        if(!supplied && registered!=Plugins::content().extensions.entities.end() && registered->second.model.empty()) {
            const auto base=Plugins::content().extensions.entities.find(registered->second.base);
            if(base!=Plugins::content().extensions.entities.end()) supplied=base->second.asset;
        }
        const model::LoadResult loaded = supplied ? model::LoadResult{supplied, {}, {}} : (cache ? *cache : m_cache).load(path);
        if (!loaded) LOG_WARN("Entity model fallback for " << pathToUtf8(path) << ": " << loaded.error);
        definition.asset = loaded ? loaded.asset : m_placeholder;
        definition.usesPlaceholder = definition.asset == m_placeholder;
        if(previousAsset==definition.asset && definition.graph) continue;
        // Mixers hold pointers into immutable assets/graphs. A genuine asset
        // replacement retires instances; GPU rebuilds reuse the CPU cache.
        if(previousAsset) clearInstances();
        loadRig(definition, path);
    }
    m_loaded = true;
}

void EntityModelRegistry::uploadAll(model::ModelRenderer& renderer) {
    std::map<const model::ModelAsset*, model::ModelHandle> uploaded;
    for (EntityModelDefinition& definition : m_definitions) {
        if (!definition.asset) definition.asset = m_placeholder;
        auto found = uploaded.find(definition.asset.get());
        if (found == uploaded.end())
            found = uploaded.emplace(definition.asset.get(),
                                     renderer.upload(definition.asset)).first;
        definition.handle = found->second;
    }
}

void EntityModelRegistry::clearInstances() {
    m_instances.clear();
}

bool EntityModelRegistry::hasModel(EntityType type) const {
    return m_loaded && std::any_of(m_definitions.begin(), m_definitions.end(),
        [type](const EntityModelDefinition& definition) { return definition.type == type; });
}

const EntityModelDefinition& EntityModelRegistry::definition(EntityType type) const {
    for (const auto& definition : m_definitions)
        if (definition.type == type) return definition;
    throw std::out_of_range("entity type has no model definition");
}

EntityModelRegistry::InstanceEntry& EntityModelRegistry::ensure(
    EntityType type, uint64_t id) {
    InstanceEntry& entry = m_instances[id];
    if (!entry.initialized || entry.type != type) {
        const auto& current = definition(type);
        entry = {};
        entry.type = type;
        entry.initialized = true;
        auto& p=entry.profile;
        if (type==EntityType::Cow || type==EntityType::Pig || type==EntityType::Sheep ||
            type==EntityType::Hoglin || type==EntityType::Zoglin || type==EntityType::Blastling)
            p={45,25,140,.16f};
        if (type==EntityType::Spider) p={25,15,240,.10f};
        if (!jumpingCube(type) && type!=EntityType::Ghast && type!=EntityType::Strider)
            for (size_t i=0;i<current.asset->nodes.size();++i)
                if (current.asset->nodes[i].name=="head") p.head=int(i);
        entry.bind(current);
    }
    return entry;
}

void EntityModelRegistry::seekAction(EntityType type,uint64_t id,const std::string& semantic,float elapsed) {
    if (!m_loaded) return;
    const auto& graph=*definition(type).graph;
    const auto name=graph.actionFor(semantic);
    const auto* action=graph.findAction(name);
    if (action && elapsed*action->speed<action->duration && playAction(type,id,semantic))
        ensure(type,id).mixer.seek(name,elapsed);
}

const char* EntityPoseController::update(const Entity& e,float dt,EntityMotionState& m,
                                          const EntityVisualProfile& p) {
    const auto& v=e.visual;
    const float speed=std::hypot(e.locomotionVelocity.x,e.locomotionVelocity.z);
    const bool moving=speed>ENTITY_WALK_SPEED_THRESHOLD;
    const bool flying=e.type==EntityType::Ghast || e.type==EntityType::Blaze;
    const bool reset=!m.active || glm::distance(e.position,m.previous)>4.;
    const float phase=visualPhase(e.behaviorSeed);
    const float period=4+5*phase;
    const float cycle=moving || v.looking ? period : std::fmod(e.ageSeconds+phase*period,period);
    const bool variant=!moving && !v.looking && cycle<1.4f;
    const auto direction=moving && !flying ? e.locomotionVelocity : e.facing;
    float target=std::abs(direction.x)+std::abs(direction.z)>.001f ?
        std::atan2(-direction.x,-direction.z) : m.yaw;
    if (reset) {
        m={};
        m.yaw=target;
        m.grounded=v.grounded;
        m.rate=.95f+.1f*phase;
    }
    m.active=true;
    m.dirty=true;
    m.previous=e.position;
    const auto wrap=[](float x){
        constexpr float pi=3.141592654f;
        return x>pi ? x-2*pi : x<-pi ? x+2*pi : x;
    };
    const float limit=glm::radians(p.yawLimit);
    if (v.looking && !moving && !e.sleeping) {
        const float offset=wrap(v.yaw-m.yaw);
        target=v.yaw-std::clamp(offset,-limit*.7f,limit*.7f);
    }
    const float step=glm::radians(p.turnRate)*dt;
    m.yaw=wrap(m.yaw+std::clamp(wrap(target-m.yaw),-step,step));
    const float look=v.looking ? wrap(v.yaw-m.yaw) :
        variant ? glm::radians(15.f)*std::sin(cycle*4.48f) : 0.f;
    const float pitchLimit=glm::radians(p.pitchLimit);
    const float blend=1-std::exp(-dt/p.smoothing);
    m.headYaw+=blend*(std::clamp(look,-limit,limit)-m.headYaw);
    m.pitch+=blend*((v.looking ? std::clamp(v.pitch,-pitchLimit,pitchLimit) : 0.f)-m.pitch);

    m.land=std::max(0.f,m.land-dt);
    if (!m.grounded && v.grounded) m.land=.18f;
    m.grounded=v.grounded;
    const char* loop=moving ? "walk" : "idle";
    if (e.sleeping) loop="sleep";
    else if (flying) loop=glm::length(e.locomotionVelocity)>.95f ? "fly" : "hover";
    else if (!v.grounded && std::abs(e.velocity.y)>.05f) loop=e.velocity.y>0 ? "jump" : "airborne";
    else if (m.land>0) loop="land";
    else if (jumpingCube(e.type)) loop=e.nether.attackTicks<=3 ? "crouch" : "idle";
    else if (variant || e.nether.barterTicks || (e.type==EntityType::ZombifiedPiglin && e.nether.angerTicks)) loop="idle_variant";
    return loop;
}

void EntityModelRegistry::updateVisual(const Entity& e,float dt) {
    if (!m_loaded || nativeProjectile(e.type) || !registeredMob(e.type)) return;
    auto& entry=ensure(e.type,e.id);
    auto& m=entry.motion;
    const auto& def=definition(e.type);
    if (!m.active && (def.usesPlaceholder || Plugins::entityContent(uint16_t(e.type)) ||
                      !def.graph->findAction("idle_variant"))) return;
    const auto loop=EntityPoseController::update(e,dt,m,entry.profile);
    const float speed=std::hypot(e.locomotionVelocity.x,e.locomotionVelocity.z);
    if (m.loop==loop && m.loop!="walk") return;
    const auto* action=def.graph->findAction(loop);
    if (!action) return;
    const float rate=action->loop ? m.rate*(std::string_view(loop)=="walk" ? walkPlaybackRate(speed) : 1.f) : 1.f;
    if (m.loop!=loop || action->loop) {
        entry.mixer.play(action->name,model::PlayPolicy::Replace,rate);
        if (m.loop!=loop && action->loop && action->events.empty())
            entry.mixer.seek(action->name,(m.loop.empty() || std::string_view(loop)=="walk" ?
                visualPhase(e.behaviorSeed)*action->duration : 0.f));
        m.loop=loop;
    }
}

void EntityModelRegistry::setLocomotion(EntityType type, uint64_t id, float speed) {
    if (!m_loaded) return;
    InstanceEntry& entry = ensure(type, id);
    const auto& graph = *definition(type).graph;
    if (entry.motion.active) return;
    const bool walking = speed > ENTITY_WALK_SPEED_THRESHOLD;
    entry.mixer.play(graph.actionFor(walking ? "walk" : "idle"),
                     model::PlayPolicy::Replace,
                     walking ? walkPlaybackRate(speed) : 1.0f);
}

bool EntityModelRegistry::playAction(EntityType type, uint64_t id,
                                     const std::string& semantic,
                                     model::PlayPolicy policy) {
    if (!m_loaded) return false;
    InstanceEntry& entry = ensure(type, id);
    if (semantic=="death") entry.motion.active=false;
    return entry.mixer.play(definition(type).graph->actionFor(semantic), policy);
}

std::vector<model::FiredAnimationEvent> EntityModelRegistry::advance(
    EntityType type, uint64_t id, float dt) {
    if (!m_loaded) return {};
    return ensure(type, id).mixer.advance(dt);
}

bool EntityModelRegistry::playing(EntityType type, uint64_t id,
                                  const std::string& semantic) {
    if (!m_loaded) return false;
    InstanceEntry& entry = ensure(type, id);
    return entry.mixer.playing(definition(type).graph->actionFor(semantic));
}

void EntityModelRegistry::beginFrame() { m_poseCpuMs=m_queueCpuMs=0; }

void EntityModelRegistry::queue(
    EntityType type, uint64_t id, const glm::dvec3& position,
    const glm::vec3& facing, uint32_t behaviorSeed,
    const glm::dvec3& renderOrigin,
    const glm::vec3& cameraPosition, model::ModelRenderer& renderer,
    const glm::vec3& visualTint, SmoothLightSample light, bool sleeping, float scale, EntityAppearanceState appearance) {
    const auto& definition = this->definition(type);
    InstanceEntry& entry = ensure(type, id);
    const auto poseStart=m_measure?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    auto& m=entry.motion;
    const auto variant=appearanceVariant(behaviorSeed);
    const bool attacking=type==EntityType::Ghast && entry.mixer.playing(definition.graph->actionFor("attack"));
    if (m.dirty || entry.instance.revision!=entry.mixer.revision() ||
        entry.appearance!=appearance || entry.variant!=variant || entry.attacking!=attacking) {
        entry.appearance=appearance;
        entry.variant=variant;
        entry.attacking=attacking;
        auto& pose=entry.evaluateLocal(definition,appearance,variant,attacking);
        if (m.active && entry.profile.head>=0 && !sleeping) {
            auto& head=pose.rotation[size_t(entry.profile.head)];
            head=glm::angleAxis(m.headYaw,glm::vec3(0,1,0))*
                 glm::angleAxis(m.pitch,glm::vec3(1,0,0))*head;
        }
        entry.compose(definition);
        m.dirty=false;
    }
    const auto queueStart=m_measure?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(m_measure) m_poseCpuMs+=std::chrono::duration<double,std::milli>(queueStart-poseStart).count();
    const float facingLength = std::hypot(facing.x, facing.z);
    const float yaw = m.active ? m.yaw : facingLength > 0.001f
        ? std::atan2(-facing.x, -facing.z)
        : static_cast<float>(behaviorSeed % 628u) * 0.01f;
    const glm::vec3 localPosition(glm::dvec3(position) - renderOrigin);
    glm::mat4 transform = glm::translate(glm::mat4(1), localPosition) *
        glm::rotate(glm::mat4(1), yaw, glm::vec3(0,1,0));
    transform=transform*glm::scale(glm::mat4(1),glm::vec3(scale));
    if (sleeping)
        transform = transform * glm::translate(
            glm::mat4(1), glm::vec3(0.0f,.45f,0.0f)) *
            glm::rotate(glm::mat4(1), 1.57079632679f, glm::vec3(0,0,1));
    const glm::vec3 delta = localPosition - cameraPosition;
    static const glm::vec3 accents[]={{1,.82f,.57f},{.58f,.87f,1},{1,.52f,.36f}};
    entry.queue(definition,renderer,{.transform=transform, .tint=glm::vec4(visualTint,1.0f),
        .distanceSquared=glm::dot(delta,delta), .light=light, .variant=variant,
        .accent=accents[variant], .attacking=attacking});
    if(m_measure) m_queueCpuMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-queueStart).count();
}

void EntityModelRegistry::endFrame() {}

void EntityModelRegistry::retainInstances(const std::vector<uint64_t>& live) {
    ++m_retentionEpoch;
    for(uint64_t id:live) {const auto found=m_instances.find(id);if(found!=m_instances.end()) found->second.retentionEpoch=m_retentionEpoch;}
    for(auto it=m_instances.begin();it!=m_instances.end();) {
        if(it->second.retentionEpoch!=m_retentionEpoch) it=m_instances.erase(it); else ++it;
    }
}
