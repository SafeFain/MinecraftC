#include "world/ChunkMeshState.h"
#include "world/WorldPresentation.h"
#include "renderer/NetherEnvironment.h"
#include "plugins/Runtime.h"
#include "app/GameScenePresenter.h"
#include "plugins/EnvironmentPresentation.h"

#include "Config.h"
#include "app/GameSession.h"
#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/Window.h"
#endif
#include "entity/EntityPresenter.h"
#include "game/FallingBlockState.h"
#include "entity/ProjectileCollision.h"
#include "game/ClientSettings.h"
#include "game/Localization.h"
#include "player/Player.h"
#include "renderer/GameRenderer.h"
#include "renderer/Shadow.h"
#include "ui/Menu.h"
#include "world/ChunkMesh.h"

#include <algorithm>
#include <cmath>
#include <set>

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.window;
#endif

struct GameScenePresenter::SkinResource {
    IGameRenderer& renderer;
    Skins::Appearance appearance;
    RenderTextureHandle texture{};
    RenderMaterialHandle material{};
    SkinResource(IGameRenderer& device,const Skins::Appearance& skin)
        :renderer(device),appearance(skin) {}
    ~SkinResource() {
        // Rooms are immutable between joins. Retire only on departure or graphics reset.
        if(texture) {
            renderer.waitIdle();
            if(material) renderer.destroyMaterial(material);
            renderer.destroyTexture(texture);
        }
    }
    void upload() {
        const auto pixels=Skins::visible(appearance);
        TextureData data;
        data.width=data.height=64;
        data.pixels.assign(pixels.begin(),pixels.end());
        TextureSamplerDesc sampler;
        sampler.addressU=sampler.addressV=TextureAddressMode::ClampToEdge;
        texture=renderer.createTexture(data,sampler);
        MaterialDesc desc;
        desc.pipeline=MaterialPipeline::UiTextured;
        desc.baseColorTexture=texture;
        material=renderer.createMaterial(desc);
    }
};

void GameScenePresenter::prepareSkins(const GameSession& session,IGameRenderer& renderer) {
    if(!playerModels.playerDefinition()) return;
    // Remote ID zero belongs to the host when rendering a guest's view.
    constexpr uint64_t local=UINT64_MAX;
    std::erase_if(skins,[&](const auto& entry) {
        return entry.first!=local && !session.peerSkin(entry.first);
    });
    const auto prepare=[&](uint64_t id,const Skins::Appearance& appearance) {
        auto& slot=skins[id];
        if(slot && slot->appearance==appearance) return;
        auto next=std::make_shared<SkinResource>(renderer,appearance);
        auto& rig=skinRigs[appearance.slim];
        if(!rig) rig=PlayerRenderer::uploadSkinRig(playerModels,renderer.modelRenderer(),appearance.slim);
        next->upload();
        slot=std::move(next);
    };
    prepare(local,session.playerSkin());
    const auto& own=*skins.at(local);
    playerRenderer.setSkin(skinRigs[own.appearance.slim],own.material);
    for(const auto& peer:session.remotePlayers())
        if(const auto* skin=session.peerSkin(peer.id)) prepare(peer.id,*skin);
}

void GameScenePresenter::render(
    const GameSession& session, IGameRenderer& renderer,
    const ClientSettings& settings, Window& window,
    const Localization& localization, GameState state,
    bool showFirstPersonItem, float dt, RuntimeClock::Tick now) {
    // ── 3D Rendering ──────────────────────────────────────────
    if (state == GameState::Playing ||
        state == GameState::Paused) {
        prepareSkins(session,renderer);
        glm::mat4 view       = cameraEffects.viewTransform(
                                   perspective ==
                                       CameraPerspective::FirstPerson) *
                               camera.getViewMatrix();
        glm::mat4 projection = camera.getProjectionMatrix(window.aspectRatio());
        glm::mat4 vp         = projection * view;

        Frustum frustum;
        frustum.extractFromVP(vp);
        float lightningFlash = 0.0f;
        for (const auto& event : session.lightningState())
            lightningFlash = std::max(
                lightningFlash, std::clamp(event.seconds / 0.2f, 0.0f, 1.0f));
        RenderEnvironment environment = applyWeather(
            session.daylightState().evaluate(), session.weatherState().rainGradient(),
            session.weatherState().thunderGradient(), lightningFlash);

        bool renderClouds=settings.renderClouds;
        if(session.activeDimension()==DimensionId::Nether) {
            environment=netherEnvironment(session.worldState().netherTerrain(),session.presentedPlayer().getPosition());
            renderClouds=false;
        }
        environment=Plugins::applyEnvironment(environment,static_cast<uint32_t>(session.activeDimension()),renderClouds);
        auto pluginEnvironment=Plugins::event(MC_ENVIRONMENT);
        auto copyColor=[](float* destination,const glm::vec3& source){for(int i=0;i<3;++i)destination[i]=source[i];};
        copyColor(pluginEnvironment.environment.zenith,environment.zenithColor);copyColor(pluginEnvironment.environment.horizon,environment.horizonColor);
        copyColor(pluginEnvironment.environment.fog,environment.fogColor);copyColor(pluginEnvironment.environment.ambient_color,environment.ambientColor);copyColor(pluginEnvironment.environment.direct_color,environment.directColor);
        pluginEnvironment.environment.ambient_intensity=environment.ambientIntensity;pluginEnvironment.environment.direct_intensity=environment.directIntensity;
        Plugins::dispatch(pluginEnvironment);
        auto color=[](const float* c){return glm::vec3(c[0],c[1],c[2]);};
        environment.zenithColor=color(pluginEnvironment.environment.zenith);environment.horizonColor=color(pluginEnvironment.environment.horizon);environment.fogColor=color(pluginEnvironment.environment.fog);
        environment.ambientColor=color(pluginEnvironment.environment.ambient_color);environment.directColor=color(pluginEnvironment.environment.direct_color);
        environment.ambientIntensity=pluginEnvironment.environment.ambient_intensity;environment.directIntensity=pluginEnvironment.environment.direct_intensity;
        renderer.beginFrame();
        renderer.renderSky(
            environment, glm::inverse(vp), camera.m_position,
            renderClouds);
        renderer.setEnvironment(environment, camera.m_position);
        renderer.setViewProjection(vp);
        renderer.setFrustum(frustum);

        const glm::dvec3 playerPosition = session.presentedPlayer().getPosition();
        const glm::dvec3 renderOrigin(
            playerPosition.x, 0.0, playerPosition.z);
        uint64_t giSceneId=session.metadata().seed;
        for(unsigned char c:Plugins::dimensionKey(session.activeDimension()))giSceneId=(giSceneId^c)*1099511628211ULL;
        renderer.beginVoxelGiFrame(
            renderOrigin + glm::dvec3(camera.m_position), giSceneId);
        for (const Chunk* chunk : session.worldState().getActiveChunks())
            renderer.submitVoxelGiChunk(*chunk);
        renderer.endVoxelGiFrame();
        const bool hasLod = session.worldPresentation().lodEnabled() &&
            !session.worldPresentation().lodSubmissions().empty();
        glm::mat4 lodVp = vp;
        Frustum lodFrustum;
        std::vector<const LodRenderSubmission*> visibleLod;
        if (hasLod) {
            const float lodFar = std::max(
                session.worldPresentation().lodDistanceChunks() * Config::CHUNK_SIZE_X + 64.0f,
                renderClouds ? Config::CLOUD_LOD_DISTANCE * 1.5f : 0.0f);
            lodVp = glm::perspective(
                glm::radians(camera.fovDeg()), window.aspectRatio(),
                8.0f, lodFar) * view;
            lodFrustum.extractFromVP(lodVp);
            visibleLod.reserve(session.worldPresentation().lodSubmissions().size());
            for (const auto& lod : session.worldPresentation().lodSubmissions()) {
                const glm::vec3 minimum(lod.model[3].x,
                    static_cast<float>(Config::WORLD_MIN_Y), lod.model[3].z);
                const glm::vec3 maximum(minimum.x + lod.tileSize,
                    static_cast<float>(Config::WORLD_MAX_Y),
                    minimum.z + lod.tileSize);
                if (lodFrustum.intersectsAABB(minimum, maximum))
                    visibleLod.push_back(&lod);
            }
        }
        if (renderClouds) {
            // Clouds extend to their own horizon even without terrain LOD. Use
            // the far-terrain projection when present so their depths agree.
            const glm::mat4 cloudVp = visibleLod.empty() ? glm::perspective(
                glm::radians(camera.fovDeg()), window.aspectRatio(), 8.0f,
                Config::CLOUD_LOD_DISTANCE * 1.5f) * view : lodVp;
            renderer.renderClouds(
                playerPosition, cloudVp,
                session.metadata().seed,
                static_cast<float>(RuntimeClock::seconds(now)),
                settings.cloudRenderDistance);
        }

        if (!visibleLod.empty()) {
            for (const LodRenderSubmission* lod : visibleLod)
                renderer.renderLod(*lod->mesh, lod->model, lodVp,
                    lod->worldOriginAndGrids, lod->minimumDistance,
                    lod->maximumDistance, false);
            std::vector<const LodRenderSubmission*> translucentLod =
                std::move(visibleLod);
            std::sort(translucentLod.begin(), translucentLod.end(),
                [](const LodRenderSubmission* a, const LodRenderSubmission* b) {
                    return a->distance2 > b->distance2;
                });
            for (const LodRenderSubmission* lod : translucentLod) {
                renderer.renderLod(*lod->mesh, lod->model, lodVp, lod->worldOriginAndGrids,
                    lod->minimumDistance, lod->maximumDistance, true);
            }
        }

        visibleChunks.clear();
        std::vector<ShadowChunkSubmission> shadowChunks;
        const float shadowDistance = shadowConfig(settings.shadowQuality).distance;
        if (visibleChunks.capacity() < session.worldState().getActiveChunks().size())
            visibleChunks.reserve(session.worldState().getActiveChunks().size());
        int rendered = 0;
        for (const auto* chunk : session.worldState().getActiveChunks()) {
            const ChunkMesh& mesh = session.worldPresentation().meshState(*chunk).getMesh();
            if (!mesh.gpuReady || mesh.indexCount == 0) continue;

            // Tighter AABB: use actual max block height instead of full chunk height
            int chunkMaxY = chunk->getGlobalMaxY();
            glm::vec3 aabbMin(
                static_cast<float>(chunk->worldX() - renderOrigin.x),
                static_cast<float>(Config::WORLD_MIN_Y),
                static_cast<float>(chunk->worldZ() - renderOrigin.z));
            glm::vec3 aabbMax(aabbMin.x + Config::CHUNK_SIZE_X,
                              static_cast<float>(chunkMaxY + 1),
                              aabbMin.z + Config::CHUNK_SIZE_Z);

            glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(
                aabbMin.x, 0.0f, aabbMin.z));
            const float shadowMargin = shadowDistance + 32.0f;
            if (shadowDistance > 0.0f &&
                aabbMin.x <= shadowMargin && aabbMax.x >= -shadowMargin &&
                aabbMin.z <= shadowMargin && aabbMax.z >= -shadowMargin)
                shadowChunks.push_back({&mesh, model, aabbMin, aabbMax});
            if (!frustum.intersectsAABB(aabbMin, aabbMax)) continue;

            glm::vec3 center(
                aabbMin.x + Config::CHUNK_SIZE_X * 0.5f,
                (Config::WORLD_MIN_Y + chunkMaxY + 1) * 0.5f,
                aabbMin.z + Config::CHUNK_SIZE_Z * 0.5f);
            glm::vec3 delta = center - camera.m_position;
            visibleChunks.push_back({chunk, model, glm::dot(delta, delta)});
        }

        renderer.renderChunkShadows(settings.shadowQuality,
            glm::inverse(vp), view, renderOrigin, shadowChunks);
        renderer.bindBlockShader();
        for (const auto& visible : visibleChunks) {
            renderer.renderChunk(
                session.worldPresentation().meshState(*visible.chunk).getMesh(), visible.model, vp, false);
            ++rendered;
        }

        std::sort(visibleChunks.begin(), visibleChunks.end(),
            [](const GameScenePresenter::VisibleChunk& a,
               const GameScenePresenter::VisibleChunk& b) {
                return a.distance2 > b.distance2;
            });
        renderer.beginTranslucent();
        for (const auto& visible : visibleChunks) {
            renderer.renderChunk(
                session.worldPresentation().meshState(*visible.chunk).getMesh(), visible.model, vp, true);
        }
        renderer.endTranslucent();

        const auto* presenter=session.entityPresenter();
        if (presenter) {
            if(!session.tickInProgress())presenter->capture(session.entityState());
            presenter->render(renderer,vp,renderOrigin,session.worldState());
            for(const auto& entity:presenter->frame().drops) {
                const auto falling=FallingBlockState::decode(entity.pluginState);
                heldItemRenderer.renderDropped(entity.item,vp,
                    glm::vec3(entity.position-renderOrigin),entity.ageSeconds,entity.behaviorSeed,
                    session.worldState().sampleLight(entity.position+glm::dvec3(0,.25,0)),falling?falling->block:BlockId::AIR);
            }
        }
        std::set<uint64_t> moving;
        for(const auto& motion:session.worldState().pistonMotions()) {
            moving.insert(motion.id);auto& presentation=pistonPresentation[motion.id];
            if(presentation.age!=motion.age){presentation.age=motion.age;presentation.elapsed=0;}
            presentation.elapsed=std::min(.05f,presentation.elapsed+std::max(0.f,dt));
            const double progress=std::min(1.,(double(motion.age)+presentation.elapsed*20)*.5);
            const auto direction=glm::dvec3(Redstone::vector(Redstone::offset(motion.extending?motion.piston.facing:Redstone::opposite(motion.piston.facing))));
            const auto draw=[&](Redstone::Position from,BlockId block) {
                const auto minimum=glm::dvec3(Redstone::vector(from))+direction*progress;
                heldItemRenderer.renderMovingBlock(block,vp,glm::vec3(minimum-renderOrigin),session.worldState().sampleLight(minimum+glm::dvec3(.5)));
            };
            for(const auto& move:motion.moves)draw(move.from,static_cast<BlockId>(move.block));
            draw(motion.extending?motion.base:motion.head(),motion.headBlock());
        }
        for(auto it=pistonPresentation.begin();it!=pistonPresentation.end();)if(!moving.count(it->first))it=pistonPresentation.erase(it);else ++it;
        std::set<uint64_t> present;
        for (const auto& remote : session.remotePlayers()) {
            present.insert(remote.id);
            auto found = remotePlayerModels.find(remote.id);
            if (found == remotePlayerModels.end()) {
                auto& created = remotePlayerModels[remote.id]; created.model.bind(playerModels);
                created.position = remote.position; created.yaw = remote.yaw; created.pitch = remote.pitch;
                found = remotePlayerModels.find(remote.id);
            }
            auto& visual = found->second;
            if(auto it=skins.find(remote.id);it!=skins.end())
                visual.model.setSkin(skinRigs[it->second->appearance.slim],it->second->material);
            else visual.model.setSkin({},{});
            const float blend = session.joiningLan() ? 1 - std::exp(-std::max(0.0f, dt) / .05f) : 1;
            visual.position = glm::distance(visual.position, remote.position) > 4 ? remote.position : glm::mix(visual.position, remote.position, static_cast<double>(blend));
            visual.yaw += std::remainder(remote.yaw - visual.yaw, 360.0f) * blend;
            visual.pitch = glm::mix(visual.pitch, remote.pitch, blend);
            visual.model.update(remote.visual, dt);
            visual.use = advanceHeldItemUseState(visual.use, remote.visual.bowCharging, remote.visual.bowCharge, remote.visual.blocking, dt);
            if (remote.mode == GameMode::Spectator) continue;
            const auto hands = visual.model.renderThirdPerson(renderer, visual.position, renderOrigin, visual.yaw, visual.pitch, vp,
                session.worldState().sampleLight(visual.position + glm::dvec3(0, 1.6, 0)), remote.sleepFacing);
            if (!remote.visual.sleeping) heldItemRenderer.renderThirdPerson(remote.mainhand, vp, remote.offhand, hands, &visual.use);
            if (hands.right && remote.mainhand.id == ItemId::FISHING_ROD)
                heldItemRenderer.renderFishing(remote.fishing, renderOrigin, HeldItemRenderer::thirdPersonFishingTip(*hands.right), vp);
        }
        for (auto it = remotePlayerModels.begin(); it != remotePlayerModels.end();)
            if (!present.count(it->first)) it = remotePlayerModels.erase(it); else ++it;
        glm::vec3 fishingTip(0);
        bool fishingTipVisible=false;
        if (perspective != CameraPerspective::FirstPerson &&
            !session.presentedPlayer().isSpectator()) {
            const PlayerHandTransforms hands = playerRenderer.renderThirdPerson(
                renderer, session.presentedPlayer().getPosition(), renderOrigin,
                session.presentedPlayer().getYaw(), session.presentedPlayer().getPitch(), vp,
                session.worldState().sampleLight(session.presentedPlayer().getEyePosition()),
                session.sleepFacing());
            if (hands.right && session.presentedPlayer().activeItem().id==ItemId::FISHING_ROD) {
                fishingTip=HeldItemRenderer::thirdPersonFishingTip(*hands.right);
                fishingTipVisible=true;
            }
            if (!session.isSleeping())
                heldItemRenderer.renderThirdPerson(
                    session.presentedPlayer().activeItem(), vp,
                    session.presentedPlayer().inventory().offhand(),hands);
        }
        if (perspective==CameraPerspective::FirstPerson && showFirstPersonItem &&
            session.presentedPlayer().activeItem().id==ItemId::FISHING_ROD) {
            fishingTip=heldItemRenderer.firstPersonFishingTip(
                session.presentedPlayer().visualState().swingProgress,
                session.presentedPlayer().attackStrength(),window.aspectRatio(),
                cameraEffects.viewModelTransform(),vp);
            fishingTipVisible=true;
        }
        if (fishingTipVisible)
            heldItemRenderer.renderFishing(session.fishingState(),renderOrigin,fishingTip,vp);
        session.particleState().buildRenderData(renderOrigin, particleRenderData);
        // Reserve room for gameplay entities even when weather fills the particle budget.
        const size_t orbCount=presenter?presenter->frame().orbs.size():0;
        const size_t reserved=std::min<size_t>(orbCount,ParticleSystem::MAX_PARTICLES);
        if(particleRenderData.size()>ParticleSystem::MAX_PARTICLES-reserved)particleRenderData.resize(ParticleSystem::MAX_PARTICLES-reserved);
        if(presenter)for(const auto& entity:presenter->frame().orbs) {
            if(particleRenderData.size()>=ParticleSystem::MAX_PARTICLES)break;
            const float size=.24f+.035f*std::log2(float(entity.value)+1);
            particleRenderData.push_back({glm::vec3(entity.position-renderOrigin)+glm::vec3(0,.15f,0),
                float(ParticleKind::ExperienceOrb),entity.ageSeconds,0,size,0,glm::vec4(1)});
        }
        appendBowTrajectory(session, renderOrigin);
        const auto* activeBehavior=Plugins::itemBehavior(session.presentedPlayer().activeItem().id);
        const auto activeAction=activeBehavior?Plugins::content().extensions.actions.find(activeBehavior->action):Plugins::content().extensions.actions.end();
        const bool markedAction=activeAction!=Plugins::content().extensions.actions.end()&&activeAction->second.invalidMarker;
        const auto actionPreview=session.presentedPlayer().pluginTarget();
        if (!markedAction && particleRenderData.size() < ParticleSystem::MAX_PARTICLES) {
            if (const auto target = actionPreview) {
                particleRenderData.push_back({glm::vec3(*target-renderOrigin)+glm::vec3(0,.05f,0),
                    static_cast<float>(ParticleKind::Trajectory),0,0,.35f,0});
            }
        }
        const float particleIntensity = environment.particleIntensity>=0
            ? environment.particleIntensity : session.weatherState().rainGradient();
        renderer.renderParticles(
            particleRenderData, vp,
            camera.right,
            glm::normalize(glm::cross(camera.forward, camera.right)),
            particleIntensity);

        // Wireframe highlight
        auto highlighted = session.presentedPlayer().getHighlightedBlock();
        if (highlighted) {
            glm::vec3 pos(
                static_cast<float>(highlighted->x - renderOrigin.x),
                static_cast<float>(highlighted->y),
                static_cast<float>(highlighted->z - renderOrigin.z));
            const BlockId highlightedBlock = session.worldState().getBlock(
                highlighted->x, highlighted->y, highlighted->z);
            const BlockCollisionBoxes boxes = blockSelectionBoxes(highlightedBlock);
            if (boxes.count == 0) {
                renderer.renderWireframe(pos, glm::vec3(1.0f), vp);
            } else {
                for (uint8_t i = 0; i < boxes.count; ++i) {
                    const BlockCollisionBox& box = boxes.boxes[i];
                    renderer.renderWireframe(pos + box.min,
                        box.max - box.min, vp);
                }
            }
        }
        if (const auto target = markedAction?actionPreview:std::optional<glm::dvec3>{}) {
            const glm::vec3 marker(
                static_cast<float>(target->x - 0.4 - renderOrigin.x),
                static_cast<float>(target->y - 0.01),
                static_cast<float>(target->z - 0.4 - renderOrigin.z));
            renderer.renderWireframe(marker, glm::vec3(0.8f, 0.08f, 0.8f), vp,
                                     glm::vec3(0.15f, 0.9f, 0.95f));
        } else if (markedAction && session.presentedPlayer().pluginCooldown(activeAction->first)<=0.0f) {
            const auto invalid = session.worldState().raycast(
                session.presentedPlayer().getEyePosition(), session.presentedPlayer().getForward(), activeAction->second.range);
            if (invalid) {
                const glm::vec3 marker(
                    static_cast<float>(invalid->blockPos.x - renderOrigin.x),
                    static_cast<float>(invalid->blockPos.y),
                    static_cast<float>(invalid->blockPos.z - renderOrigin.z));
                renderer.renderWireframe(marker, glm::vec3(1.0f), vp,
                                         glm::vec3(0.95f, 0.2f, 0.2f));
            }
        }

        const SmoothLightSample eyeLight =
            session.worldState().sampleLight(session.presentedPlayer().getEyePosition());
        if (perspective == CameraPerspective::FirstPerson &&
            showFirstPersonItem && !session.presentedPlayer().isSpectator() &&
            !session.isPlayerDead() && !session.isSleeping())
            heldItemRenderer.renderFirstPerson(playerRenderer,
                session.presentedPlayer().activeItem(),session.presentedPlayer().inventory().offhand(),
                session.presentedPlayer().visualState().swingProgress,
                session.presentedPlayer().attackStrength(),
                window.aspectRatio(),
                cameraEffects.viewModelTransform(), eyeLight);

        PostProcessState postProcess;
        postProcess.environment = environment;
        postProcess.inverseViewProjection = glm::inverse(vp);
        postProcess.cameraPosition = camera.m_position;
        postProcess.worldOrigin = renderOrigin;
        postProcess.sceneId = giSceneId;
        postProcess.exposure = visualExposure.update(
            eyeLight.sky, eyeLight.block, environment, dt);
        postProcess.underwater = session.presentedPlayer().underwater() ? 1.0f : 0.0f;
        postProcess.hurt = cameraEffects.trauma();
        renderer.finishScene(postProcess);

        // Title bar info
        if (state == GameState::Playing) {
            titleUpdateSeconds += dt;
            if (titleUpdateSeconds >= 0.25f) {
                titleUpdateSeconds = 0.0f;
                int fps = dt > 0.0f ? static_cast<int>(1.0f / dt) : 999;
                const VoxelGiStatus gi = renderer.voxelGiStatus();
                const std::string giInfo = !gi.requested ? "" : !gi.active
                    ? " | GI: " + localization.text("settings.gi_inactive")
                    : " | GI: " + std::to_string(static_cast<int>(gi.validVoxelFraction * 100)) +
                        "% | GI queue: " + std::to_string(gi.pendingSlices) +
                        " | GI chunks: " + std::to_string(gi.sourceChunks);
                window.setTitle(
                    "MinecraftC" + (session.presentedPlayer().isFlying()
                        ? " [" + localization.text("window.fly") + "]" : "") +
                    " | FPS: " + std::to_string(fps) +
                    (session.metadata().gameRules.boolean(GameRuleId::ReducedDebugInfo) ? std::string{} :
                    " | XYZ: " + std::to_string(static_cast<int>(std::floor(session.presentedPlayer().getPosition().x))) +
                    "," + std::to_string(static_cast<int>(std::floor(session.presentedPlayer().getPosition().y))) +
                    "," + std::to_string(static_cast<int>(std::floor(session.presentedPlayer().getPosition().z))) +
                    " | " + localization.text("window.chunks") + ": " +
                    std::to_string(rendered) +
                    "/" + std::to_string(session.worldState().getActiveChunks().size()) + giInfo)
                );
            }
        } else {
            window.setTitle(
                "MinecraftC [" + localization.text("window.paused") + "]");
        }
    } else {
        skins.clear();
        remotePlayerModels.clear();
        // MainMenu: just clear the screen
        renderer.beginFrame();
        renderer.finishScene({});
    }
}

void GameScenePresenter::appendBowTrajectory(
    const GameSession& session, const glm::dvec3& renderOrigin) {
    const auto launch = session.presentedPlayer().bowLaunchPreview();
    if (!launch || particleRenderData.size() >= ParticleSystem::MAX_PARTICLES) return;
    constexpr double stepSeconds = 0.10;
    constexpr int pointCount = 32;
    const auto blockHit = projectileBlockHit(
        launch->origin, launch->velocity, pointCount * stepSeconds,
        [&session](int x, int y, int z) {
            return session.worldState().getBlock(x, y, z);
        });
    for (int point = 1; point <= pointCount; ++point) {
        if (blockHit && point * stepSeconds >= *blockHit) break;
        const glm::dvec3 current = projectilePosition(
            launch->origin, launch->velocity, point * stepSeconds);
        if (particleRenderData.size() >= ParticleSystem::MAX_PARTICLES) break;
        const float fade = static_cast<float>(point - 1) /
            static_cast<float>(pointCount);
        particleRenderData.push_back({
            glm::vec3(current - renderOrigin),
            static_cast<float>(ParticleKind::Trajectory),
            0.08f + fade * 0.68f, 0.0f, 0.13f, 0.0f});
    }
}


GameScenePresenter::GameScenePresenter()
    : camera(Config::FOV, Config::NEAR_PLANE, Config::FAR_PLANE) {}

void GameScenePresenter::initialize(
    IGameRenderer& renderer, const std::filesystem::path& assetRoot) {
    playerModels.loadPlayer(assetRoot, renderer.modelRenderer());
    playerRenderer.bind(playerModels);
    heldItemRenderer.initialize(renderer, assetRoot);
}

void GameScenePresenter::resetGraphics() {
    skins.clear();
    skinRigs[0]=skinRigs[1]={};
    remotePlayerModels.clear();
    heldItemRenderer.reset();
}

void GameScenePresenter::restoreGraphics(
    IGameRenderer& renderer, const std::filesystem::path& assetRoot) {
    initialize(renderer, assetRoot);
}

void GameScenePresenter::resetForWorld(const glm::dvec3& playerPosition) {
    if (playerModels.playerDefinition()) playerRenderer.bind(playerModels);
    perspective = CameraPerspective::FirstPerson;
    resetPlayerFeedback(playerPosition);
    visibleChunks.clear();
    remotePlayerModels.clear();
    particleRenderData.clear();
    titleUpdateSeconds = 0.0f;
}

void GameScenePresenter::resetPlayerFeedback(
    const glm::dvec3& playerPosition) {
    cameraEffects.reset(playerPosition);
    visualExposure.reset();
}

void GameScenePresenter::updateCamera(
    const IBlockView& world, const Player& player, float dt, bool playerDead,
    bool sleeping, const glm::ivec3& sleepBed,
    const glm::vec3& sleepFacing, float sleepProgress, glm::dvec3 interpolation,
    std::optional<glm::vec2> angles) {
    const auto view=angles.value_or(glm::vec2(player.getYaw(),player.getPitch()));
    const float yawRad=glm::radians(view.x),pitchRad=glm::radians(view.y);
    const glm::vec3 forward{std::cos(pitchRad)*std::sin(yawRad),std::sin(pitchRad),
                            std::cos(pitchRad)*std::cos(yawRad)};
    const PlayerVisualState visual = player.visualState();
    PlayerVisualState renderVisual=visual;
    if(playerDead || player.isSpectator() || sleeping) {
        renderVisual.bowCharging=false;renderVisual.bowCharge=0;renderVisual.blocking=false;
    }
    playerRenderer.update(renderVisual, dt);
    heldItemRenderer.updateUseState(renderVisual.bowCharging,renderVisual.bowCharge,
                                   renderVisual.blocking,dt);
    camera.updateFov(dynamicViewFov(
        Config::FOV, Config::SPRINT_FOV_BOOST, Config::BOW_FOV_REDUCTION,
        visual, perspective, player.isFlying(),
        playerDead ? 0.0f : player.bowCharge()), dt);
    cameraEffects.update(player.getPosition(), player.onGround(),
        player.isFlying(), player.velocity().y, player.landingSpeed(), dt);
    glm::dvec3 eye = player.getEyePosition()+interpolation;
    if (sleeping) {
        const glm::vec3 facing = glm::length(sleepFacing) > 0.01f
            ? glm::normalize(sleepFacing) : glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::dvec3 bedView = glm::dvec3(sleepBed) +
            glm::dvec3(0.5, 0.72, 0.5) + glm::dvec3(facing * 0.30f);
        // PlayerVisualState carries the direction of the animation: entering
        // goes 0→1, while leaving goes 1→0. Using it here keeps the camera
        // attached to the bed during the first leave frame and restores the
        // original eye position smoothly.
        const float cameraProgress = std::clamp(
            visual.sleeping ? visual.sleepProgress : sleepProgress, 0.0f, 1.0f);
        const float eased = cameraProgress * cameraProgress *
            (3.0f - 2.0f * cameraProgress);
        eye = glm::mix(eye, bedView, static_cast<double>(eased));
        cameraWorldPosition = eye;
    } else {
        cameraWorldPosition = resolveThirdPersonCamera(
            world, eye, forward, perspective);
    }
    const glm::dvec3 cameraLocal = cameraWorldPosition -
        glm::dvec3(player.getPosition().x, 0.0, player.getPosition().z);
    camera.setPosition(glm::vec3(cameraLocal));
    if (sleeping) {
        const float yaw = glm::degrees(std::atan2(sleepFacing.x, sleepFacing.z));
        camera.updateVectors(yaw, -18.0f);
    } else if (perspective == CameraPerspective::ThirdPersonFront)
        camera.updateVectors(view.x + 180.0f, -view.y);
    else
        camera.updateVectors(view.x, view.y);
}

void GameScenePresenter::onPlayerDamaged(float amount) {
    cameraEffects.onDamage(amount);
}

void GameScenePresenter::cyclePerspective() {
    perspective = nextPerspective(perspective);
}
