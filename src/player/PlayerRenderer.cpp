#include "player/PlayerRenderer.h"
#include "player/SkinGeometry.h"

#include "debug/Log.h"
#include "model/AnimationGraph.h"
#include "model/ModelRenderer.h"
#include "renderer/GameRenderer.h"
#include "Config.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

model::ModelHandle PlayerRenderer::uploadSkinRig(const EntityModelRegistry& registry,
                                                 model::ModelRenderer& renderer,bool slim) {
    auto asset=std::make_shared<model::ModelAsset>(*registry.playerDefinition()->asset);
    auto& mesh=asset->primitives.at(0);
    auto& material=asset->materials.at(mesh.material);
    material.alphaMode=model::AlphaMode::Mask;
    material.alphaCutoff=.5f;
    mesh.vertices.clear();
    mesh.indices.clear();
    mesh.boundsMin=glm::vec3(10);
    mesh.boundsMax=glm::vec3(-10);
    const auto& joints=asset->skins.at(0).joints;
    for(int part=0;part<Skins::Count;++part) {
        const auto bone=std::find_if(joints.begin(),joints.end(),[&](int i) {
            return asset->nodes.at(i).name==Skins::joints[part];
        });
        if(bone==joints.end()) throw std::runtime_error("Missing player skin joint");
        for(bool outer:{false,true}) for(int side=0;side<6;++side) {
            auto f=Skins::surface(part,side,outer,slim);
            const auto base=static_cast<uint32_t>(mesh.vertices.size());
            for(glm::vec2 corner:{glm::vec2(0,0),glm::vec2(1,0),glm::vec2(1,1),glm::vec2(0,1)}) {
                model::Vertex v;
                v.position=f.origin+f.across*corner.x+f.down*corner.y;
                v.normal=f.normal;
                v.uv=(glm::vec2(f.uv.x,f.uv.y)+corner*glm::vec2(f.uv.w,f.uv.h))/64.f;
                v.joints.x=static_cast<uint32_t>(bone-joints.begin());
                mesh.vertices.push_back(v);
                mesh.boundsMin=glm::min(mesh.boundsMin,v.position);
                mesh.boundsMax=glm::max(mesh.boundsMax,v.position);
            }
            if(glm::dot(glm::cross(f.across,f.down),f.normal)>0)
                mesh.indices.insert(mesh.indices.end(),{base,base+1,base+2,base,base+2,base+3});
            else mesh.indices.insert(mesh.indices.end(),{base,base+2,base+1,base,base+3,base+2});
        }
    }
    return renderer.upload(asset);
}

void PlayerRenderer::queue(IGameRenderer& renderer,model::ModelDraw draw) const {
    draw.model=m_skinRig?m_skinRig:m_definition->handle;
    draw.skinMaterial=m_skinMaterial;
    draw.instance=&m_actor.instance;
    renderer.modelRenderer().queue(draw);
}

void PlayerRenderer::bind(const EntityModelRegistry& registry) {
    *this = PlayerRenderer{};
    m_definition = registry.playerDefinition();
    if (!m_definition) throw std::logic_error("Player model has not been registered");
    m_actor.bind(*m_definition);
    const auto& asset = *m_definition->asset;
    const auto& profile = m_definition->appearance;
    const auto arm = [&](const char* hand, const char* frame) {
        Arm result;
        result.hand = profile.socket(hand);
        const int view = profile.socket(frame);
        if (result.hand >= 0) result.bone = asset.nodes[result.hand].parent;
        if (result.bone < 0) {
            LOG_WARN("Missing player attachment socket " << hand);
            result.hand = -1;
            if (view >= 0) result.bone = asset.nodes[view].parent;
        }
        if (view >= 0 && result.bone >= 0 && asset.nodes[view].parent == result.bone &&
            std::abs(glm::determinant(asset.bindGlobals[view])) > 1e-7f) {
            result.viewToBone = glm::inverse(asset.bindGlobals[view]) * asset.bindGlobals[result.bone];
        } else {
            LOG_WARN("Missing or invalid player view socket " << frame);
        }
        return result;
    };
    m_right = arm("hand_r", "view_arm_r");
    m_left = arm("hand_l", "view_arm_l");
    const int head = profile.socket("head");
    if (head >= 0) m_headNode = asset.nodes[head].parent;
}

void PlayerRenderer::update(const PlayerVisualState& state, float dt) {
    if (!m_definition) return;
    m_sleeping = state.sleeping;
    m_bowCharging=state.bowCharging && !state.sleeping;
    m_bowCharge=m_bowCharging ? std::clamp(state.bowCharge,0.0f,1.0f) : 0.0f;
    const float target=state.blocking && !state.sleeping ? 1.0f : 0.0f;
    const float step=std::max(dt,0.0f)*8.0f;
    m_shieldRaise+=std::clamp(target-m_shieldRaise,-step,step);
    m_swimming = state.pose == PlayerPhysics::Pose::Swimming;
    if (state.sleeping) {
        if (m_locomotion != "idle") {
            m_actor.mixer.play(m_definition->graph->actionFor("idle"), model::PlayPolicy::Replace);
            m_locomotion = "idle";
        }
        m_actor.mixer.advance(dt);
        return;
    }
    const float horizontal = std::hypot(state.velocity.x, state.velocity.z);
    std::string locomotion;
    float speed = 1.0f;
    switch (playerLocomotion(state)) {
        case PlayerLocomotion::Idle: locomotion = "idle"; break;
        case PlayerLocomotion::Jump: locomotion = "jump"; break;
        case PlayerLocomotion::Fall: locomotion = "fall"; break;
        case PlayerLocomotion::Run:
            locomotion = "run";
            speed = std::max(.8f, horizontal / Config::SPRINT_SPEED);
            break;
        case PlayerLocomotion::Walk:
            locomotion = "walk";
            speed = std::max(.65f, horizontal / Config::PLAYER_SPEED);
            break;
        case PlayerLocomotion::SneakIdle: locomotion = "sneak_idle"; break;
        case PlayerLocomotion::SneakWalk:
            locomotion = "sneak_walk";
            speed = std::max(.65f, horizontal /
                (Config::PLAYER_SPEED * Config::SNEAK_INPUT_FACTOR));
            break;
        case PlayerLocomotion::Swim:
            locomotion = "swim";
            speed = std::max(.65f, horizontal / Config::PLAYER_SPEED);
            break;
        case PlayerLocomotion::Crawl:
            locomotion = "crawl";
            speed = std::max(.65f, horizontal /
                (Config::PLAYER_SPEED * Config::SNEAK_INPUT_FACTOR));
            break;
    }
    if (locomotion != m_locomotion) {
        m_actor.mixer.play(m_definition->graph->actionFor(locomotion), model::PlayPolicy::Replace, speed);
        m_locomotion = locomotion;
    } else if (locomotion == "walk" || locomotion == "run" ||
               locomotion == "sneak_walk" || locomotion == "swim" ||
               locomotion == "crawl")
        m_actor.mixer.play(m_definition->graph->actionFor(locomotion), model::PlayPolicy::Replace, speed);
    if (state.swingSequence != m_lastSwingSequence) {
        m_lastSwingSequence = state.swingSequence;
        m_actor.mixer.play(m_definition->graph->actionFor("swing"));
    }
    m_actor.mixer.advance(dt);
}

PlayerHandTransforms PlayerRenderer::renderThirdPerson(
    IGameRenderer& renderer, const glm::dvec3& position,
    const glm::dvec3& renderOrigin, float yawDegrees, float pitchDegrees,
    const glm::mat4& viewProjection, SmoothLightSample light,
    glm::vec3 sleepingFacing) {
    if (!m_definition || !m_definition->handle) return {};
    auto& pose = m_actor.evaluateLocal(*m_definition);
    // Local forward is -Z, so positive X pitch looks up. Swimmers pitch
    // their whole body, while crawlers keep their torso parallel to the ground.
    const float aimPitch = m_swimming ? 0.0f : glm::radians(std::clamp(pitchDegrees,-70.0f,70.0f));
    if (m_headNode >= 0 && !m_sleeping) {
        const size_t head=static_cast<size_t>(m_headNode);
        pose.rotation[head] = glm::angleAxis(aimPitch,glm::vec3(1,0,0)) * pose.rotation[head];
    }
    // Action overlays rotate around the authored shoulder pivots.
    if(!m_sleeping) {
        if(m_bowCharging && m_right.bone>=0 && m_left.bone>=0) {
            const size_t right=static_cast<size_t>(m_right.bone);
            const size_t left=static_cast<size_t>(m_left.bone);
            const glm::mat4 aim=glm::rotate(glm::mat4(1),aimPitch,glm::vec3(1,0,0));
            const glm::vec3 grip=pose.translation[right]+glm::vec3(-.24f,-.06f,-.58f);
            const glm::vec3 nock=grip+glm::vec3(aim*glm::vec4(0,0,.70f*(.03f+.38f*m_bowCharge),0));
            const auto rightPose=playerArmGripPose(pose.translation[right],grip);
            const auto leftPose=playerArmGripPose(pose.translation[left],nock);
            pose.rotation[right]=rightPose.rotation;
            pose.scale[right]=rightPose.scale;
            pose.rotation[left]=leftPose.rotation;
            pose.scale[left]=leftPose.scale;
        } else if(m_shieldRaise>0.0f && m_left.bone>=0) {
            const size_t i=static_cast<size_t>(m_left.bone);
            const glm::quat raised=glm::angleAxis(glm::radians(80.0f),glm::vec3(1,0,0));
            pose.rotation[i]=glm::slerp(pose.rotation[i],raised,m_shieldRaise);
        }

    }
    m_actor.compose(*m_definition);
    const glm::vec3 local=glm::vec3(position-renderOrigin);
    const float facingYaw = m_sleeping && glm::length(sleepingFacing) > 0.01f
        ? glm::degrees(std::atan2(sleepingFacing.x, sleepingFacing.z))
        : yawDegrees;
    glm::mat4 world = glm::translate(glm::mat4(1), local) *
        glm::rotate(glm::mat4(1), glm::radians(facingYaw + 180.0f),
                    glm::vec3(0, 1, 0));
    if (m_swimming)
        world *= glm::rotate(glm::mat4(1), glm::radians(pitchDegrees),
                             glm::vec3(1, 0, 0));
    if (m_sleeping) {
        world = glm::translate(glm::mat4(1), local + glm::vec3(0.0f, 0.42f, 0.0f)) *
            glm::rotate(glm::mat4(1), glm::radians(facingYaw + 180.0f),
                        glm::vec3(0, 1, 0)) *
            glm::rotate(glm::mat4(1), glm::radians(90.0f),
                        glm::vec3(0, 0, 1));
    }
    queue(renderer, {.transform=world, .light=light});
    renderer.flushModels(viewProjection);
    PlayerHandTransforms hands;
    if (m_right.hand >= 0) hands.right = world * pose.global[m_right.hand];
    if (m_left.hand >= 0) hands.left = world * pose.global[m_left.hand];
    if (m_bowCharging && hands.right) {
        // Keep the animated wrist position, but exclude arm stretch from item orientation.
        const int parent = m_definition->asset->nodes[m_right.bone].parent;
        const glm::vec4 wrist = (*hands.right)[3];
        hands.right = world * (parent >= 0 ? pose.global[parent] : glm::mat4(1)) *
            glm::rotate(glm::mat4(1), aimPitch, glm::vec3(1,0,0));
        (*hands.right)[3] = wrist;
    }
    return hands;
}

void PlayerRenderer::renderFirstPerson(IGameRenderer& renderer, const glm::mat4& projection,
                                       const glm::mat4& right, const std::optional<glm::mat4>& left,
                                       SmoothLightSample light) {
    if (!m_definition || !m_definition->handle) return;
    if (!m_right.viewToBone && !(left && m_left.viewToBone)) return;
    // The view frame replaces animated shoulder transforms, never the animation clock.
    // Collapse the other branches exactly as for hidden entity attachments.
    const auto& asset = *m_definition->asset;
    auto& pose = m_actor.instance.pose;
    model::resetPose(asset, pose);
    for (const auto& skin : asset.skins)
        for (int joint : skin.joints)
            if (asset.nodes[joint].parent >= 0) pose.scale[joint] = glm::vec3(0);
    const auto place = [&](const Arm& arm, const glm::mat4& frame) {
        if (!arm.viewToBone) return;
        const glm::mat4 transform = frame * arm.viewToBone.value();
        glm::mat3 basis(transform);
        for (int i=0; i<3; ++i) {
            const float length = glm::length(basis[i]);
            if (!(length > 1e-6f)) {
                pose.scale[arm.bone] = glm::vec3(0);
                return;
            }
            pose.scale[arm.bone][i] = length;
            basis[i] /= length;
        }
        pose.rotation[arm.bone] = glm::quat_cast(basis);
        pose.translation[arm.bone] = glm::vec3(transform[3]);
    };
    place(m_right, right);
    if (left) place(m_left, *left);
    m_actor.compose(*m_definition);
    if (light.sky < 0) light = {1,0};
    queue(renderer, {.light=light, .viewModel=true});
    renderer.flushModels(projection);
}
