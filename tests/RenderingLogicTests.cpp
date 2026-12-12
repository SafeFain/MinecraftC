#include "HeavenContentFixture.h"
#include "renderer/RenderEnvironment.h"
#include "Config.h"
#include "renderer/Camera.h"
#include "renderer/CameraEffects.h"
#include "renderer/CloudRenderData.h"
#include "renderer/HeldItemMesh.h"
#include "renderer/HeldToolModel.h"
#include "model/ModelRenderLogic.h"
#include "renderer/RenderDevice.h"
#include "renderer/ParticleSystem.h"
#include "renderer/Shadow.h"
#include "renderer/VisualQuality.h"
#include "player/PlayerVisual.h"
#include "world/ChunkMeshBuilder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}

bool nearMatrix(const glm::mat4& a, const glm::mat4& b, float epsilon = 0.0001f) {
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            if (std::abs(a[column][row] - b[column][row]) > epsilon) return false;
    return true;
}

// Rasterize emitted surfaces at the exact-cell resolution. This checks every
// mixed-resolution seam, including partial coarse sides and both vertical layers.
void verifyCloudLodSurfaces(const std::vector<CloudInstance>& clouds,
                           const std::vector<CloudInstance>& exact, int radius) {
    constexpr int extent = CLOUD_LOD_RADIUS;
    constexpr int diameter = extent * 2 + 1;
    constexpr size_t area = static_cast<size_t>(diameter * diameter);
    std::vector<uint8_t> occupancy(area, 0);
    std::array<std::vector<uint8_t>, 12> faces;
    for (auto& face : faces) face.resize(area, 0);
    const auto index = [=](int x, int z) {
        return static_cast<size_t>(x + extent + (z + extent) * diameter);
    };
    bool foundCoarse = false;
    bool foundFar = false;
    for (const auto& cloud : clouds) {
        const int x = static_cast<int>(cloud.x) / CLOUD_CELL_SIZE;
        const int z = static_cast<int>(cloud.z) / CLOUD_CELL_SIZE;
        const int w = static_cast<int>(cloud.width) / CLOUD_CELL_SIZE;
        const int d = static_cast<int>(cloud.depth) / CLOUD_CELL_SIZE;
        const int layer = cloud.y == 192.0f ? 0 : 1;
        require((cloud.y == 192.0f && cloud.height == 3.0f) ||
                    (cloud.y == 195.0f && cloud.height == 2.0f),
                "LOD cloud layer heights changed");
        require(w >= 1 && d >= 1 && w <= Config::CLOUD_LOD_MAX_CELL_SCALE &&
                    d <= Config::CLOUD_LOD_MAX_CELL_SCALE &&
                    cloud.width == w * CLOUD_CELL_SIZE &&
                    cloud.depth == d * CLOUD_CELL_SIZE &&
                    x >= -extent && z >= -extent && x + w <= extent + 1 &&
                    z + d <= extent + 1 && cloud.visibleFaces != 0 &&
                    !(cloud.visibleFaces & ~CLOUD_ALL_FACES),
                "LOD cloud dimensions, extent or face mask invalid");
        if (cloud.visibleFaces & (CloudPositiveY | CloudNegativeY)) {
            foundCoarse = foundCoarse || w > 1;
            foundFar = foundFar || std::max(std::abs(x), std::abs(z)) > radius;
            for (int dz = 0; dz < d; ++dz)
                for (int dx = 0; dx < w; ++dx) {
                    auto& covered = occupancy[index(x + dx, z + dz)];
                    require(!(covered & (1u << layer)), "LOD cloud boxes overlap");
                    covered |= static_cast<uint8_t>(1u << layer);
                    if (std::abs(x + dx) <= radius && std::abs(z + dz) <= radius)
                        require(w == 1 && d == 1, "LOD replaced an exact near cloud cell");
                }
        }
        for (int face = 0; face < 6; ++face) {
            if (!(cloud.visibleFaces & (1u << face))) continue;
            const auto add = [&](int fx, int fz) { ++faces[layer * 6 + face][index(fx, fz)]; };
            if (face < 2)
                for (int dx = 0; dx < w; ++dx) add(x + dx, face == 0 ? z : z + d - 1);
            else if (face < 4)
                for (int dz = 0; dz < d; ++dz) add(face == 2 ? x : x + w - 1, z + dz);
            else
                for (int dz = 0; dz < d; ++dz)
                    for (int dx = 0; dx < w; ++dx) add(x + dx, z + dz);
        }
    }
    require(foundCoarse && foundFar, "Cloud LOD did not extend and simplify the near layer");
    const auto occupied = [&](int x, int z, int layer) {
        return x >= -extent && z >= -extent && x <= extent && z <= extent &&
            layer >= 0 && layer < 2 && (occupancy[index(x, z)] & (1u << layer));
    };
    std::vector<uint8_t> exactOccupancy(area, 0);
    for (const auto& cloud : exact)
        exactOccupancy[index(static_cast<int>(cloud.x) / CLOUD_CELL_SIZE,
                             static_cast<int>(cloud.z) / CLOUD_CELL_SIZE)] |=
            cloud.y == 192.0f ? 1 : 2;
    for (int z = -extent; z <= extent; ++z) {
        for (int x = -extent; x <= extent; ++x) {
            if (std::abs(x) <= radius && std::abs(z) <= radius)
                require(occupancy[index(x, z)] == exactOccupancy[index(x, z)],
                        "Cloud LOD changed seeded near cloud occupancy");
            for (int layer = 0; layer < 2; ++layer) {
                const bool filled = occupied(x, z, layer);
                const std::array<bool, 6> expected{
                    filled && !occupied(x, z - 1, layer),
                    filled && !occupied(x, z + 1, layer),
                    filled && !occupied(x - 1, z, layer),
                    filled && !occupied(x + 1, z, layer),
                    filled && !occupied(x, z, layer + 1),
                    filled && !occupied(x, z, layer - 1)};
                for (int face = 0; face < 6; ++face)
                    require(faces[layer * 6 + face][index(x, z)] ==
                                static_cast<uint8_t>(expected[face]),
                            "Cloud LOD has missing, duplicate or interior faces");
            }
        }
    }
}
}

int main() {
    installHeavenFixture();
    const VisualQualityConfig lowVisual = visualQualityConfig(VisualQuality::Low);
    const VisualQualityConfig mediumVisual = visualQualityConfig(VisualQuality::Medium);
    const VisualQualityConfig highVisual = visualQualityConfig(VisualQuality::High);
    const VisualQualityConfig veryHighVisual = visualQualityConfig(VisualQuality::VeryHigh);
    const VisualQualityConfig ultraVisual = visualQualityConfig(VisualQuality::Ultra);
    require(lowVisual.bloomLevels==0&&lowVisual.aoDirections==0&&!lowVisual.materialNormals&&
            mediumVisual.materialNormals&&mediumVisual.voxelClouds&&highVisual.cirrusClouds,
            "quality presets lost their advertised rendering features");
    float actorDistance=0;
    for(auto quality:VISUAL_QUALITY_ORDER) {
        const auto actor=actorShadowBudget(quality);
        require(actor.distance>=actorDistance&&(actor.resolution==0)==(quality==VisualQuality::Low),
                "actor budgets progress with quality");
        actorDistance=actor.distance;
    }
    auto previousVisual=lowVisual;
    for(const auto& visual:{mediumVisual,highVisual,veryHighVisual,ultraVisual}) {
        require((visual.sceneSamples==1||visual.sceneSamples==2||visual.sceneSamples==4)&&
                visual.sceneSamples>=previousVisual.sceneSamples&&visual.bloomLevels>=previousVisual.bloomLevels&&
                visual.aoDirections>=previousVisual.aoDirections,"quality presets must use supported progressive budgets");
        previousVisual=visual;
    }
    require(nextVisualQuality(VisualQuality::Low)==VisualQuality::Medium&&
            nextVisualQuality(VisualQuality::Medium)==VisualQuality::High&&
            nextVisualQuality(VisualQuality::High)==VisualQuality::VeryHigh&&
            nextVisualQuality(VisualQuality::VeryHigh)==VisualQuality::Ultra&&
            nextVisualQuality(VisualQuality::Ultra)==VisualQuality::Low&&
            static_cast<int>(VisualQuality::Ultra)==3&&
            static_cast<int>(VisualQuality::VeryHigh)==4,
            "explicit visual-quality ordering changed legacy persisted values");
    const EnhancedVisualConfig enhancedOff = enhancedVisualConfig(
        VisualQuality::Ultra, false);
    const EnhancedVisualConfig enhancedLow = enhancedVisualConfig(
        VisualQuality::Low, true);
    const EnhancedVisualConfig enhancedMedium = enhancedVisualConfig(
        VisualQuality::Medium, true);
    const EnhancedVisualConfig enhancedHigh = enhancedVisualConfig(
        VisualQuality::High, true);
    const EnhancedVisualConfig enhancedUltra = enhancedVisualConfig(
        VisualQuality::Ultra, true);
    require(enhancedOff.bloomLevels == 0 &&
                enhancedOff.atmosphereStrength == 0.0f &&
                enhancedOff.materialMotionStrength == 0.0f &&
                enhancedOff.ambientParticlesPerSecond == 0.0f &&
                !enhancedOff.usesSurfaceData() &&
                !enhancedOff.usesScreenSpaceReflections() &&
                enhancedLow.bloomLevels == 0 &&!enhancedLow.usesSurfaceData()&&
                enhancedMedium.usesSurfaceData()&&!enhancedMedium.usesScreenSpaceReflections()&&
                enhancedHigh.usesScreenSpaceReflections()&&enhancedUltra.usesScreenSpaceReflections(),
            "enhanced presets lost their feature gates");
    auto previousEnhanced=enhancedLow;
    for(const auto& visual:{enhancedMedium,enhancedHigh,enhancedUltra}) {
        require(visual.bloomLevels>=previousEnhanced.bloomLevels&&
                visual.atmosphereStrength>=previousEnhanced.atmosphereStrength&&visual.atmosphereStrength<=1&&
                visual.materialMotionStrength>=previousEnhanced.materialMotionStrength&&visual.materialMotionStrength<=1&&
                visual.ambientParticlesPerSecond>=previousEnhanced.ambientParticlesPerSecond&&
                visual.aoDirections>=previousEnhanced.aoDirections&&visual.aoSteps>=previousEnhanced.aoSteps&&
                visual.lightShaftSamples>=previousEnhanced.lightShaftSamples&&
                visual.reflectionSteps>=previousEnhanced.reflectionSteps&&visual.reflectionDistance>=previousEnhanced.reflectionDistance&&
                visual.shadowFilterSamples>=previousEnhanced.shadowFilterSamples,
                "enhanced preset budgets must increase with quality");
        previousEnhanced=visual;
    }
    EnhancedVisualSettings custom{};
    custom.enabled = true;
    custom.custom = true;
    custom.bloom = false;
    custom.lightShafts = false;
    custom.reflectionStrength = 50;
    custom.atmosphereStrength = 25;
    custom.materialMotionStrength = 0;
    custom.ambientParticleStrength = 50;
    const EnhancedVisualConfig customized = enhancedVisualConfig(
        VisualQuality::Ultra, custom);
    require(customized.bloomLevels == 0 &&
                customized.aoDirections == 8 &&
                customized.lightShaftSamples == 0 &&
                customized.reflectionSteps == 24 &&
                customized.reflectionStrength == 0.5f &&
                customized.atmosphereStrength == 0.25f &&
                customized.materialMotionStrength == 0.0f &&
                customized.ambientParticlesPerSecond == 6.0f,
            "custom enhanced-visual controls do not scale the quality budget");
    custom.ambientOcclusion = false;
    custom.reflections = false;
    require(!enhancedVisualConfig(VisualQuality::Ultra, custom).usesSurfaceData(),
            "disabling every screen effect still allocates surface resources");
    EnhancedVisualSettings gi;
    gi.enabled=true;
    gi.gi.enabled=true;
    gi.gi.strength=100;
    gi.gi.distance=128;
    gi.gi.temporalStability=100;
    const VoxelGiConfig lowGi=voxelGiConfig(VisualQuality::Low,gi);
    const VoxelGiConfig mediumGi=voxelGiConfig(VisualQuality::Medium,gi);
    const VoxelGiConfig highGi=voxelGiConfig(VisualQuality::High,gi);
    const VoxelGiConfig veryHighGi=voxelGiConfig(VisualQuality::VeryHigh,gi);
    const VoxelGiConfig ultraGi=voxelGiConfig(VisualQuality::Ultra,gi);
    require(lowGi.clipmapResolution==32&&lowGi.clipmapLevels==2&&
            lowGi.coneCount==2&&lowGi.coneSteps==4&&
            mediumGi.clipmapResolution==32&&mediumGi.clipmapLevels==3&&
            mediumGi.coneCount==3&&mediumGi.coneSteps==5&&
            highGi.clipmapResolution==48&&highGi.clipmapLevels==3&&
            highGi.coneCount==4&&highGi.coneSteps==6&&
            veryHighGi.clipmapResolution==64&&veryHighGi.clipmapLevels==3&&
            veryHighGi.coneCount==5&&veryHighGi.coneSteps==7&&
            ultraGi.clipmapResolution==64&&ultraGi.clipmapLevels==4&&
            ultraGi.coneCount==6&&ultraGi.coneSteps==8&&
            std::abs(ultraGi.historyWeight-0.95f)<0.0001f,
            "GI tier budgets or temporal freeze guard changed");
    require(supportsFireflies(Biome::SWAMP) &&
                supportsFireflies(Biome::FOREST) &&
                supportsFireflies(Biome::BIRCH_FOREST) &&
                supportsFireflies(Biome::FLOWER_FOREST) &&
                supportsFireflies(Biome::JUNGLE) &&
                supportsFireflies(Biome::KARST_FOREST) &&
                supportsFireflies(Biome::LUSH_VALLEY) &&
                !supportsFireflies(Biome::PLAINS) &&
                !supportsFireflies(Biome::DESERT),
            "firefly biome allowlist changed unexpectedly");
    require(selectOverworldAmbient(DimensionId::Overworld, Biome::PLAINS,
                                   true, true, 1.0f, 0.0f, 4.0f) ==
                OverworldAmbientKind::Mote &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::DESERT,
                                       false, true, 1.0f, 0.0f, 4.0f) ==
                    OverworldAmbientKind::None &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::SWAMP,
                                       true, true, 0.1f, 0.0f, 8.0f) ==
                    OverworldAmbientKind::Firefly &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::PLAINS,
                                       true, true, 0.1f, 0.0f, 8.0f) ==
                    OverworldAmbientKind::None,
            "Overworld ambient biome and daylight gates changed unexpectedly");
    require(selectOverworldAmbient(DimensionId::Heaven, Biome::SWAMP,
                                   true, true, 0.1f, 0.0f, 12.0f) ==
                OverworldAmbientKind::None &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::SWAMP,
                                       true, false, 0.1f, 0.0f, 12.0f) ==
                    OverworldAmbientKind::None &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::SWAMP,
                                       true, true, 0.1f, 0.5f, 12.0f) ==
                    OverworldAmbientKind::None &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::FOREST,
                                       true, true, 0.3f, 0.0f, 12.0f) ==
                    OverworldAmbientKind::None &&
                selectOverworldAmbient(DimensionId::Overworld, Biome::FOREST,
                                       true, true, 1.0f, 0.0f, 0.0f) ==
                    OverworldAmbientKind::None,
            "Overworld ambient dimension, shelter, weather, twilight, or quality gate failed");
    require(selectCaveAmbient(DimensionId::Overworld,
                              CaveBiome::VerdantGrotto, true, 4.0f) ==
                CaveAmbientKind::Spore &&
                selectCaveAmbient(DimensionId::Overworld,
                                  CaveBiome::DripstoneKarst, true, 4.0f) ==
                    CaveAmbientKind::Dust &&
                selectCaveAmbient(DimensionId::Overworld,
                                  CaveBiome::CrystalHollow, true, 4.0f) ==
                    CaveAmbientKind::Dust &&
                selectCaveAmbient(DimensionId::Overworld,
                                  CaveBiome::VolcanicDepths, true, 4.0f) ==
                    CaveAmbientKind::Ember &&
                selectCaveAmbient(DimensionId::Heaven,
                                  CaveBiome::VerdantGrotto, true, 4.0f) ==
                    CaveAmbientKind::None &&
                selectCaveAmbient(DimensionId::Overworld,
                                  CaveBiome::VerdantGrotto, false, 4.0f) ==
                    CaveAmbientKind::None &&
                selectCaveAmbient(DimensionId::Overworld,
                                  CaveBiome::VerdantGrotto, true, 0.0f) ==
                    CaveAmbientKind::None,
            "cave ambient biome, dimension, shelter, or quality gate failed");
    const CloudView heavenCloudView = cloudView(
        {0.0, 128.0, 0.0}, 0.0f, 128, CloudLayerStyle::Suppressed);
    require(buildCloudInstances(17, 0, 0, 2, CloudLayerStyle::Suppressed).empty() &&
                heavenCloudView.style == CloudLayerStyle::Suppressed,
            "Heaven cloud profile did not suppress voxel cells");
    static_assert(static_cast<int>(ParticleKind::RainSplash) == 4,
                  "particle kind values are part of the shader contract");
    static_assert(static_cast<int>(ParticleKind::Trajectory) == 5,
                  "trajectory marker must use the shader's marker branch");
    static_assert(static_cast<int>(ParticleKind::SkyMote) == 6,
                  "Heaven light dust must use the mote shader branch");
    static_assert(static_cast<int>(ParticleKind::SoftTuft) == 7 &&
                      static_cast<int>(ParticleKind::Sparkle) == 8,
                  "Heaven ambient kinds append after the mote branch");
    static_assert(static_cast<int>(ParticleKind::OverworldMote) == 11 &&
                      static_cast<int>(ParticleKind::Firefly) == 12,
                  "Overworld ambient kinds must match the weather shader branches");
    static_assert(static_cast<int>(ParticleKind::CaveSpore) == 13 &&
                      static_cast<int>(ParticleKind::CaveDust) == 14 &&
                      static_cast<int>(ParticleKind::CaveEmber) == 15,
                  "cave ambient kinds must match the weather shader branches");
    static_assert(OfficialHeaven::MAX_SKY_MOTES_PER_UPDATE == 8 &&
                      OfficialHeaven::MAX_POLLEN_PER_UPDATE == 4 &&
                      OfficialHeaven::MAX_SPARKLE_PER_UPDATE == 6 &&
                      OfficialHeaven::MAX_SKY_MOTES_PER_UPDATE <
                          ParticleSystem::MAX_PARTICLES &&
                      OfficialHeaven::MAX_POLLEN_PER_UPDATE <
                          ParticleSystem::MAX_PARTICLES &&
                      OfficialHeaven::MAX_SPARKLE_PER_UPDATE <
                          ParticleSystem::MAX_PARTICLES,
                  "Heaven ambient particles must stay within the shared particle budget");
    VisualExposure exposure;
    RenderEnvironment exposureEnvironment;
    const float brightExposure = exposure.update(1.0f, 0.0f,
                                                   exposureEnvironment, 0.016f);
    for (int i = 0; i < 120; ++i)
        exposure.update(0.0f, 0.0f, exposureEnvironment, 1.0f / 60.0f);
    require(exposure.value() > brightExposure && exposure.value() <= 1.65f,
            "visual exposure did not adapt toward a bounded cave value");
    require(nextPerspective(nextPerspective(nextPerspective(
                CameraPerspective::FirstPerson))) == CameraPerspective::FirstPerson,
            "perspective cycle did not return to first person");
    PlayerVisualState visualState;
    visualState.grounded = true;
    require(playerLocomotion(visualState) == PlayerLocomotion::Idle,
            "stationary player did not select the idle animation");
    visualState.velocity.x = Config::PLAYER_SPEED;
    require(playerLocomotion(visualState) == PlayerLocomotion::Walk,
            "actual ground velocity did not select the walk animation");
    visualState.sprinting = true;
    require(playerLocomotion(visualState) == PlayerLocomotion::Run,
            "sprinting velocity did not select the run animation");
    require(sprintViewEffectActive(visualState, CameraPerspective::FirstPerson, false),
            "moving first-person sprint did not enable dynamic FOV");
    require(!sprintViewEffectActive(visualState, CameraPerspective::ThirdPersonBack, false) &&
                !sprintViewEffectActive(visualState, CameraPerspective::FirstPerson, true),
            "third-person or flying movement enabled sprint FOV");
    visualState.velocity.x = 0.0f;
    require(!sprintViewEffectActive(visualState, CameraPerspective::FirstPerson, false),
            "stationary sprint input enabled dynamic FOV");
    visualState.pose = PlayerPhysics::Pose::Crouching;
    require(playerLocomotion(visualState) == PlayerLocomotion::SneakIdle,
            "stationary crouching player did not select sneak idle");
    visualState.velocity.x = Config::PLAYER_SPEED * Config::SNEAK_INPUT_FACTOR;
    require(playerLocomotion(visualState) == PlayerLocomotion::SneakWalk &&
                !sprintViewEffectActive(visualState, CameraPerspective::FirstPerson, false),
            "moving crouch did not select sneak walk or incorrectly enabled sprint FOV");
    visualState.pose = PlayerPhysics::Pose::Swimming;
    require(playerLocomotion(visualState) == PlayerLocomotion::Swim,
            "swimming pose did not select swim animation");
    visualState.pose = PlayerPhysics::Pose::Crawling;
    require(playerLocomotion(visualState) == PlayerLocomotion::Crawl,
            "crawl pose did not select crawl animation");
    visualState.pose = PlayerPhysics::Pose::Standing;
    visualState.velocity.x = 0.0f;
    visualState.sprinting = false;
    require(std::abs(dynamicViewFov(
                Config::FOV, Config::SPRINT_FOV_BOOST,
                Config::BOW_FOV_REDUCTION, visualState,
                CameraPerspective::FirstPerson, false, 1.0f) -
            (Config::FOV - Config::BOW_FOV_REDUCTION)) < 0.0001f &&
            dynamicViewFov(
                Config::FOV, Config::SPRINT_FOV_BOOST,
                Config::BOW_FOV_REDUCTION, visualState,
                CameraPerspective::ThirdPersonBack, false, 1.0f) == Config::FOV,
            "bow charge did not narrow only the first-person FOV");
    visualState.velocity.x = Config::SPRINT_SPEED;
    visualState.grounded = false;
    visualState.velocity.y = Config::JUMP_SPEED;
    require(playerLocomotion(visualState) == PlayerLocomotion::Jump,
            "positive airborne velocity did not select the jump animation");
    visualState.velocity.y = -1.0f;
    require(playerLocomotion(visualState) == PlayerLocomotion::Fall,
            "negative airborne velocity did not select the fall animation");
    require(firstPersonSwingTransform(0.0f) == glm::mat4(1.0f) &&
            firstPersonSwingTransform(1.0f) == glm::mat4(1.0f) &&
            firstPersonSwingTransform(0.5f) != glm::mat4(1.0f),
            "first-person swing curve endpoints or motion are incorrect");
    for(const glm::vec3 target:{glm::vec3(.12f,1.33f,-.58f),
                               glm::vec3(.12f,1.33f,-.29f),glm::vec3(-.36f,2,0)}) {
        const glm::vec3 shoulder(-.36f,1.39f,0);
        const auto pose=playerArmGripPose(shoulder,target);
        require(glm::length(shoulder+pose.rotation*(pose.scale*playerWristOffset())-target)<.0001f,
                "player hand misses bow grip/string");
    }
    const TextureData toolTexture=buildHeldToolTexture();
    validateTextureData(toolTexture);
    const auto checkTool=[&](ItemId id,ToolKind kind,ToolTier tier) {
        const HeldToolModel model=buildHeldToolModel(id,kind,tier);
        validateMeshData(model.mesh);
        require(!model.mesh.indices.empty() && !model.ranges.empty(),"missing 3D tool");
        uint32_t covered=0;
        glm::vec3 lo(100),hi(-100);
        for(const auto& v:model.mesh.vertices) {
            lo=glm::min(lo,v.position);hi=glm::max(hi,v.position);
            require(v.uv.x>0 && v.uv.x<1 && v.uv.y>0 && v.uv.y<1,
                    "tool UV out of atlas");
        }
        require(hi.z-lo.z>.05f,"tool model lost thickness");
        for(const auto& r:model.ranges) {
            require(r.firstIndex==covered && r.indexCount>0 && r.indexCount%3==0,
                    "tool component index range invalid");
            covered+=r.indexCount;
        }
        require(covered==model.mesh.indices.size(),"tool index handoff incomplete");
        return model;
    };
    for(const auto kind:{ToolKind::Sword,ToolKind::Pickaxe,ToolKind::Axe,
                        ToolKind::Shovel,ToolKind::Hoe}) {
        std::set<std::pair<float,float>> previous;
        for(const auto tier:{ToolTier::Wood,ToolTier::Stone,ToolTier::Iron,
                            ToolTier::Gold,ToolTier::Diamond}) {
            const auto model=checkTool(ItemId::WOODEN_SWORD,kind,tier);
            std::set<std::pair<float,float>> palette;
            float bottom=0,top=0;
            for(const auto& vertex:model.mesh.vertices){palette.emplace(vertex.uv.x,vertex.uv.y);
                bottom=std::min(bottom,vertex.position.y);top=std::max(top,vertex.position.y);}
            require(palette!=previous,"tool tiers share wrong palette");previous=std::move(palette);
            require(bottom<0&&top>0,"tool grip no longer inside handle");
        }
    }
    const glm::vec3 fishingTip=glm::vec3(heldToolGripTransform(
        ItemId::FISHING_ROD,ToolKind::FishingRod,false)*glm::vec4(0,1.25f,0,1));
    require(fishingTip.y>.8f && fishingTip.z<-.5f,"third-person rod points up and forward");
    checkTool(ItemId::FISHING_ROD,ToolKind::FishingRod,ToolTier::None);
    checkTool(ItemId::SHIELD,ToolKind::Shield,ToolTier::None);
    checkTool(ItemId::FLINT_AND_STEEL,ToolKind::None,ToolTier::None);
    require(!hasHeldToolModel(ItemId::STARSTEP_SCEPTER,ToolKind::None),"scepter model must be supplied by official provider");
    const auto bowModel=checkTool(ItemId::BOW,ToolKind::Bow,ToolTier::None);
    for(const auto part:{HeldToolPart::Body,HeldToolPart::BowUpperInner,HeldToolPart::BowUpperOuter,
            HeldToolPart::BowLowerInner,HeldToolPart::BowLowerOuter,HeldToolPart::StringUpper,HeldToolPart::StringLower,HeldToolPart::Arrow})
        require(std::any_of(bowModel.ranges.begin(),bowModel.ranges.end(),[&](const auto& range){return range.part==part;}),"bow component missing");
    require(!hasHeldToolModel(ItemId::BREAD,ToolKind::None) &&
        buildHeldToolModel(ItemId::BREAD,ToolKind::None,ToolTier::None).mesh.indices.empty(),
        "ordinary items replaced with tool model");
    for(float charge:{0.0f,.5f,1.0f}) {
        const auto point=[&](HeldToolPart part,float end) {
            return glm::vec3(heldToolPartTransform(part,charge)*glm::vec4(0,end,0,1));
        };
        require(glm::length(point(HeldToolPart::BowUpperInner,.5f)-
            point(HeldToolPart::BowUpperOuter,-.5f))<.0001f,"bow elbow disconnected");
        require(glm::length(point(HeldToolPart::BowUpperOuter,.5f)-
            point(HeldToolPart::StringUpper,.5f))<.0001f,"bow string disconnected");
        require(glm::length(point(HeldToolPart::StringUpper,-.5f)-
            point(HeldToolPart::StringLower,.5f))<.0001f,"bow nock disconnected");
        const glm::vec3 nock=glm::vec3(heldToolPartTransform(HeldToolPart::Arrow,charge)[3]);
        require(glm::length(nock-point(HeldToolPart::StringUpper,-.5f))<.0001f,
                "arrow does not follow string");
    }
    require(nearMatrix(heldToolPartTransform(HeldToolPart::StringUpper,-1),
                       heldToolPartTransform(HeldToolPart::StringUpper,0)) &&
            nearMatrix(heldToolPartTransform(HeldToolPart::StringUpper,2),
                       heldToolPartTransform(HeldToolPart::StringUpper,1)),"charge not bounded");
    HeldItemUseState use=advanceHeldItemUseState({},true,.5f,true,.05f);
    require(use.bowCharging && use.bowCharge==.5f && use.shieldRaise>.0f &&
            use.shieldRaise<1,"use state failed to animate");
    use=advanceHeldItemUseState(use,false,1,false,.2f);
    require(!use.bowCharging && use.bowCharge==0 && use.shieldRaise==0,
            "cancelled use state did not reset");
    use=advanceHeldItemUseState({},true,4,true,1);
    require(use.bowCharge==1 && use.shieldRaise==1,"use state overshot");

    const MeshData blockHeldCube = buildHeldCubeMesh({0, 0, 0, 0, 0, 0}, 1, true);
    const MeshData rawHeldCube = buildHeldCubeMesh({0, 0, 0, 0, 0, 0}, 1, false);
    require(!blockHeldCube.indices.empty()&&blockHeldCube.indices==rawHeldCube.indices&&
            blockHeldCube.vertices.size()==rawHeldCube.vertices.size(),"tile orientation changed cube geometry");
    for(size_t i=0;i<blockHeldCube.vertices.size();++i) {
        const auto& flipped=blockHeldCube.vertices[i];const auto& raw=rawHeldCube.vertices[i];
        require(flipped.position==raw.position&&flipped.uv.x==raw.uv.x&&std::abs(flipped.uv.y+raw.uv.y-1)<.0001f,
                "held block UVs did not compensate for atlas flipping");
    }

    Camera sprintCamera(Config::FOV, Config::NEAR_PLANE, Config::FAR_PLANE);
    const glm::mat4 baseProjection = sprintCamera.getProjectionMatrix(16.0f / 9.0f);
    sprintCamera.updateFov(Config::FOV + Config::SPRINT_FOV_BOOST, 1.0f / 60.0f);
    require(sprintCamera.fovDeg() > Config::FOV &&
                sprintCamera.fovDeg() < Config::FOV + Config::SPRINT_FOV_BOOST &&
                !nearMatrix(baseProjection,
                            sprintCamera.getProjectionMatrix(16.0f / 9.0f)),
            "sprint FOV did not smoothly expand or invalidate projection cache");
    for (int i = 0; i < 120; ++i)
        sprintCamera.updateFov(Config::FOV + Config::SPRINT_FOV_BOOST,
                               1.0f / 60.0f);
    require(std::abs(sprintCamera.fovDeg() -
                     (Config::FOV + Config::SPRINT_FOV_BOOST)) < 0.001f,
            "sprint FOV did not converge to its target");
    for (int i = 0; i < 120; ++i)
        sprintCamera.updateFov(Config::FOV, 1.0f / 60.0f);
    require(std::abs(sprintCamera.fovDeg() - Config::FOV) < 0.001f,
            "dynamic FOV did not restore the base field of view");

    Camera thirtyFpsCamera(Config::FOV, Config::NEAR_PLANE, Config::FAR_PLANE);
    Camera oneTwentyFpsCamera(Config::FOV, Config::NEAR_PLANE, Config::FAR_PLANE);
    for (int i = 0; i < 30; ++i)
        thirtyFpsCamera.updateFov(Config::FOV + Config::SPRINT_FOV_BOOST,
                                  1.0f / 30.0f);
    for (int i = 0; i < 120; ++i)
        oneTwentyFpsCamera.updateFov(Config::FOV + Config::SPRINT_FOV_BOOST,
                                     1.0f / 120.0f);
    require(std::abs(thirtyFpsCamera.fovDeg() - oneTwentyFpsCamera.fovDeg()) < 0.0001f,
            "dynamic FOV response changes with frame rate");
    for (BlockId leaf : {BlockId::LEAVES, BlockId::BIRCH_LEAVES,
                         BlockId::SPRUCE_LEAVES, BlockId::JUNGLE_LEAVES,
                         BlockId::ACACIA_LEAVES}) {
        require(getBlockProps(leaf).layer == RenderLayer::Cutout &&
                    getBlockProps(leaf).alpha == 1.0f,
                "leaf blocks must use opaque cutout rendering");
    }
    require(blockFaceRenderData(BlockId::JUNGLE_LEAVES, FaceDir::TOP) == 32.0f &&
                blockFaceRenderData(BlockId::LEAVES, FaceDir::TOP) == 16.0f &&
                blockFaceRenderData(BlockId::JUNGLE_WOOD, FaceDir::TOP) == 0.0f,
            "jungle foliage must preserve cutout while other leaf settings remain optional");

    static_assert(sizeof(MeshVertex) == 44);
    static_assert(offsetof(MeshVertex, px) == 0);
    static_assert(offsetof(MeshVertex, ao) == 12);
    static_assert(offsetof(MeshVertex, u) == 28);
    static_assert(offsetof(MeshVertex, tile) == 36);
    static_assert(offsetof(MeshVertex, face) == 40);
    static_assert(sizeof(ParticleRenderData) == 48);
    static_assert(offsetof(ParticleRenderData, position) == 0);
    static_assert(offsetof(ParticleRenderData, kind) == 12);
    static_assert(offsetof(ParticleRenderData, phase) == 16);
    static_assert(offsetof(ParticleRenderData, texture) == 20);
    static_assert(offsetof(ParticleRenderData, size) == 24);
    static_assert(offsetof(ParticleRenderData, rotation) == 28);
    static_assert(offsetof(ParticleRenderData, color) == 32);
    static_assert(sizeof(CloudInstance) == 32);
    static_assert(offsetof(CloudInstance, x) == 0);
    static_assert(offsetof(CloudInstance, width) == 12);
    static_assert(offsetof(CloudInstance, height) == 20);
    static_assert(offsetof(CloudInstance, visibleFaces) == 24);
    const CloudView negativeCloud = cloudView({-0.5, 64.0, -0.5}, 0.0f, 192);
    require(negativeCloud.centerX == -1 && negativeCloud.centerZ == -1,
            "cloud grid did not use floor coordinates");
    require(negativeCloud.radius == 12,
            "cloud distance did not convert to the expected radius");
    require(cloudView({0.0, 0.0, 0.0}, 0.0f, 4096).radius == MAX_CLOUD_RADIUS,
            "cloud distance exceeded its supported maximum");
    const auto cloudsA = buildCloudInstances(0x123456789abcdef0ULL, -7, 11, 12);
    const auto cloudsB = buildCloudInstances(0x123456789abcdef0ULL, -7, 11, 12);
    const auto cloudsC = buildCloudInstances(0xfedcba9876543210ULL, -7, 11, 12);
    const auto sameClouds = [](const auto& a, const auto& b) {
        return a.size() == b.size() && std::equal(
            a.begin(), a.end(), b.begin(), [](const CloudInstance& left,
                                               const CloudInstance& right) {
                return left.x == right.x && left.y == right.y &&
                    left.z == right.z && left.width == right.width &&
                    left.depth == right.depth && left.height == right.height &&
                    left.visibleFaces == right.visibleFaces;
            });
    };
    require(!cloudsA.empty() && cloudsA.size() <= MAX_CLOUD_INSTANCES,
            "cloud layout was empty or exceeded capacity");
    require(sameClouds(cloudsA, cloudsB),
            "same-seed cloud layout was not deterministic");
    require(!sameClouds(cloudsA, cloudsC),
            "different cloud seeds produced the same layout");
    const auto cloudAt = [&cloudsA](float x, float y, float z) {
        return std::find_if(cloudsA.begin(), cloudsA.end(),
            [=](const CloudInstance& cloud) {
                return cloud.x == x && cloud.y == y && cloud.z == z;
            });
    };
    for (const CloudInstance& cloud : cloudsA) {
        require(cloud.width == CLOUD_CELL_SIZE && cloud.depth == CLOUD_CELL_SIZE,
                "cloud surface cell dimensions are inconsistent");
        require(cloud.visibleFaces != 0 &&
                    (cloud.visibleFaces & ~CLOUD_ALL_FACES) == 0,
                "cloud visible-face mask is invalid");
        const auto requireSide = [&](float dx, float dz, uint32_t face) {
            const bool neighbor = cloudAt(
                cloud.x + dx, cloud.y, cloud.z + dz) != cloudsA.end();
            require(((cloud.visibleFaces & face) != 0) == !neighbor,
                    "cloud shared side face was not culled");
        };
        requireSide(0.0f, -CLOUD_CELL_SIZE, CloudNegativeZ);
        requireSide(0.0f, CLOUD_CELL_SIZE, CloudPositiveZ);
        requireSide(-CLOUD_CELL_SIZE, 0.0f, CloudNegativeX);
        requireSide(CLOUD_CELL_SIZE, 0.0f, CloudPositiveX);
        const float otherLayerY = cloud.y == 192.0f ? 195.0f : 192.0f;
        const bool verticalNeighbor =
            cloudAt(cloud.x, otherLayerY, cloud.z) != cloudsA.end();
        const uint32_t verticalFace = cloud.y == 192.0f
            ? CloudPositiveY : CloudNegativeY;
        require(((cloud.visibleFaces & verticalFace) != 0) == !verticalNeighbor,
                "cloud shared vertical face was not culled");
    }
    const auto lodClouds = buildCloudLodInstances(0x123456789abcdef0ULL, -7, 11, 12);
    require(sameClouds(lodClouds,
                buildCloudLodInstances(0x123456789abcdef0ULL, -7, 11, 12)),
            "Cloud LOD is not deterministic");
    require(!sameClouds(lodClouds,
                buildCloudLodInstances(0xfedcba9876543210ULL, -7, 11, 12)),
            "Cloud LOD ignores the world seed");
    verifyCloudLodSurfaces(lodClouds, cloudsA, 12);
    std::map<std::pair<int,int>,uint8_t> corners;
    for (const auto& cell : lodClouds) {
        if (!(cell.visibleFaces & CloudNegativeY)) continue;
        for (int i = 0; i < 4; ++i) {
            auto point = std::pair{int(cell.x + (i&1)*cell.width),
                                   int(cell.z + (i>>1)*cell.depth)};
            const auto [it, inserted] = corners.emplace(point, cell.cornerDensity[i]);
            require(cell.cornerDensity[i] > 0 && (inserted || it->second == cell.cornerDensity[i]),
                    "cloud thickness differs across a shared corner");
        }
    }
    for (int radius : {1, 6, 32, MAX_CLOUD_RADIUS}) {
        const auto lod = buildCloudLodInstances(77, -17, -31, radius);
        require(lod.size() < 65536 && lod.size() <= MAX_CLOUD_INSTANCES,
                "Cloud LOD exceeded its bounded instance budget");
        verifyCloudLodSurfaces(lod, buildCloudInstances(77, -17, -31, radius), radius);
    }
    require(buildCloudLodInstances(77, 0, 0, 12, CloudLayerStyle::Suppressed).empty(),
            "Cloud LOD leaked ordinary clouds into Heaven");
    for (int radius : {0, MAX_CLOUD_RADIUS + 1}) {
        bool rejected = false;
        try { buildCloudLodInstances(77, 0, 0, radius); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "Cloud LOD accepted an invalid near radius");
    }
    // Drift follows the same world grid; negative coordinates must not truncate.
    const auto drifting = cloudView({-0.5, 64.0, -0.5}, 20.0f, 192);
    require(drifting.centerX == -2 && drifting.centerZ == -1 &&
                std::abs(drifting.origin.x - negativeCloud.origin.x) < 0.0001f,
            "Cloud LOD drift lost its camera-relative negative-coordinate origin");
    const auto nearCloudRegion = cloudNearRegion({-0.5, 64.0, -0.5}, 8);
    require(nearCloudRegion == glm::vec4(-15.5f, -15.5f, 64.0f, 16.0f),
            "Near cloud pass does not match the negative-coordinate streaming circle");
    const auto nearChunk = [&](const glm::vec2& p) {
        return glm::floor((p - glm::vec2(nearCloudRegion)) / nearCloudRegion.w);
    };
    require(glm::dot(nearChunk({-15.0f, -15.0f}), nearChunk({-15.0f, -15.0f})) == 0.0f &&
                glm::dot(nearChunk({113.0f, -15.0f}), nearChunk({113.0f, -15.0f})) == 64.0f &&
                glm::dot(nearChunk({113.0f, 113.0f}), nearChunk({113.0f, 113.0f})) > 64.0f,
            "Near cloud pass includes unloaded corner chunks or excludes the circle edge");
    using CloudKey = std::tuple<int, int, int, int, int>;
    std::map<CloudKey, bool> stableCells;
    const auto key = [](const CloudInstance& cloud, int centerX, int centerZ) {
        return CloudKey{static_cast<int>(cloud.x) / CLOUD_CELL_SIZE + centerX,
                        static_cast<int>(cloud.z) / CLOUD_CELL_SIZE + centerZ,
                        static_cast<int>(cloud.y), static_cast<int>(cloud.width),
                        static_cast<int>(cloud.depth)};
    };
    for (const auto& cloud : lodClouds)
        if (cloud.width > CLOUD_CELL_SIZE &&
            (cloud.visibleFaces & (CloudPositiveY | CloudNegativeY)))
            stableCells.emplace(key(cloud, -7, 11), true);
    size_t stableCount = 0;
    for (const auto& cloud : buildCloudLodInstances(0x123456789abcdef0ULL, -6, 12, 12))
        if ((cloud.visibleFaces & (CloudPositiveY | CloudNegativeY)) &&
            stableCells.count(key(cloud, -6, 12))) ++stableCount;
    require(stableCount > stableCells.size() * 9 / 10,
            "Moving the cloud window resampled stable far cloud cells");
    MeshData validMesh;
    validMesh.vertices = {{{0, 0, 0}, {0, 0}}, {{1, 0, 0}, {1, 0}},
                          {{0, 1, 0}, {0, 1}}};
    validMesh.indices = {0, 1, 2};
    validMesh.opaqueIndexCount = 3;
    validateMeshData(validMesh);
    bool rejectedMesh = false;
    try {
        MeshData invalid = validMesh;
        invalid.indices[2] = 3;
        validateMeshData(invalid);
    } catch (const std::invalid_argument&) {
        rejectedMesh = true;
    }
    require(rejectedMesh, "out-of-range mesh index was accepted");
    std::vector<uint16_t> blocks(Config::CHUNK_VOLUME,
                                static_cast<uint16_t>(BlockId::AIR));
    const int blockIndex = Config::worldYToStorageY(0) *
        Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z;
    blocks[static_cast<size_t>(blockIndex)] = static_cast<uint16_t>(BlockId::STONE);
    int columnMax[Config::CHUNK_SIZE_X][Config::CHUNK_SIZE_Z]{};
    ChunkMesh windingMesh;
    windingMesh.build(0, 0, blocks.data(), columnMax,
        [](int, int, int) { return BlockId::AIR; },
        [](int, int, int) { return LightSample{15, 0}; });
    for (size_t index = 0; index + 2 < windingMesh.indices.size(); index += 3) {
        const MeshVertex& a = windingMesh.vertices[windingMesh.indices[index]];
        const MeshVertex& b = windingMesh.vertices[windingMesh.indices[index + 1]];
        const MeshVertex& c = windingMesh.vertices[windingMesh.indices[index + 2]];
        const glm::vec3 normal = glm::cross(
            glm::vec3(b.px - a.px, b.py - a.py, b.pz - a.pz),
            glm::vec3(c.px - a.px, c.py - a.py, c.pz - a.pz));
        const glm::ivec3 expected = FACE_OFFSETS[static_cast<size_t>(a.face)];
        require(glm::dot(normal, glm::vec3(expected)) > 0.0f,
                "Chunk face winding is not outward CCW");
    }
    for (bool lava : {false, true}) {
        for (int edge : {0, Config::CHUNK_SIZE_X - 1}) {
            for (BlockId lower : {fluidBlockFromAmount(lava, 1),
                                 fluidBlockFromAmount(lava, 8),
                                 fluidBlockFromAmount(lava, 8, true)}) {
                std::fill(blocks.begin(), blocks.end(), static_cast<uint16_t>(BlockId::AIR));
                const auto index = [edge](int y) {
                    return edge + edge * Config::CHUNK_SIZE_X +
                        Config::worldYToStorageY(y) *
                        Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z;
                };
                blocks[static_cast<size_t>(index(-2))] = static_cast<uint16_t>(lower);
                blocks[static_cast<size_t>(index(-1))] =
                    static_cast<uint16_t>(fluidBlockFromAmount(lava, 8, true));
                const auto sample = [&blocks](int wx, int y, int wz) {
                    const int x = wx + Config::CHUNK_SIZE_X;
                    const int z = wz + Config::CHUNK_SIZE_Z;
                    if (x < 0 || x >= Config::CHUNK_SIZE_X ||
                        z < 0 || z >= Config::CHUNK_SIZE_Z || !Config::isValidWorldY(y))
                        return BlockId::AIR;
                    return static_cast<BlockId>(blocks[static_cast<size_t>(x +
                        z * Config::CHUNK_SIZE_X + Config::worldYToStorageY(y) *
                        Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z)]);
                };
                ChunkMesh fluidMesh;
                fluidMesh.build(-Config::CHUNK_SIZE_X, -Config::CHUNK_SIZE_Z,
                    blocks.data(), columnMax, sample,
                    [](int, int, int) { return LightSample{15, 0}; });
                require(fluidMesh.vertices.size() == 40 && fluidMesh.indexCount == 60 &&
                        fluidMesh.indices.size() == fluidMesh.indexCount &&
                        fluidMesh.opaqueIndexCount == 0 && fluidMesh.translucentIndexOffset == 0 &&
                        fluidMesh.translucentIndexCount == 60 && fluidMesh.shadowCasterIndexCount == 0,
                        "fluid column keeps only exterior translucent quads and complete layer metadata");
                size_t connectedSides = 0;
                for (size_t v = 0; v < fluidMesh.vertices.size(); v += 4) {
                    const auto& a = fluidMesh.vertices[v];
                    if (a.face < static_cast<float>(FaceDir::FRONT)) continue;
                    const auto& b = fluidMesh.vertices[v + 1];
                    const auto& c = fluidMesh.vertices[v + 2];
                    const auto& d = fluidMesh.vertices[v + 3];
                    if (b.py != -2.0f) continue;
                    require(a.py == -1.0f && d.py == -1.0f && c.py == -2.0f,
                            "all four lower fluid sides meet the upper cell without a gap");
                    ++connectedSides;
                }
                require(connectedSides == 4, "fluid column lost an exposed connecting side");
                for (const auto& vertex : fluidMesh.vertices)
                    if (vertex.face == static_cast<float>(FaceDir::TOP))
                        require(vertex.py > -1.0f && vertex.py < 0.0f,
                                "uncovered fluid surface retains its lowered height");
            }
        }
    }
    require(isMeshMaterialCompatible(MeshVertexLayout::PositionUv,
                MaterialPipeline::UnlitTextured) &&
            isMeshMaterialCompatible(MeshVertexLayout::Chunk,
                MaterialPipeline::ChunkOpaqueCutout) &&
            isMeshMaterialCompatible(MeshVertexLayout::Chunk,
                MaterialPipeline::ChunkTranslucent) &&
            !isMeshMaterialCompatible(MeshVertexLayout::PositionUv,
                MaterialPipeline::ChunkOpaqueCutout) &&
            !isMeshMaterialCompatible(MeshVertexLayout::Chunk,
                MaterialPipeline::UnlitTextured) &&
            !isMeshMaterialCompatible(MeshVertexLayout::PositionUv,
                MaterialPipeline::UiTextured),
            "mesh/material compatibility matrix is incorrect");
    TextureData validTexture;
    validTexture.width = 1;
    validTexture.height = 1;
    validTexture.pixels = {1, 2, 3, 4};
    validateTextureData(validTexture);
    bool rejectedTexture = false;
    try {
        validTexture.pixels.pop_back();
        validateTextureData(validTexture);
    } catch (const std::invalid_argument&) {
        rejectedTexture = true;
    }
    require(rejectedTexture, "invalid RGBA texture byte count was accepted");
    const glm::vec4 glNear = glm::vec4(0, 0, -1, 1);
    const glm::vec4 vkNear = clipSpaceCorrection() * glNear;
    require(std::abs(vkNear.z) < 0.0001f && vkNear.y == 0.0f,
            "Vulkan clip-space depth conversion is incorrect");
    const glm::vec4 glTop = glm::vec4(0, 1, 0, 1);
    require((clipSpaceCorrection() * glTop).y == -1.0f,
            "Vulkan clip-space Y conversion is incorrect");
    require(model::modelPass(model::AlphaMode::Opaque) ==
                model::ModelPass::Opaque &&
            model::modelPass(model::AlphaMode::Mask) ==
                model::ModelPass::Opaque,
            "opaque and masked model materials were split incorrectly");
    require(model::modelPass(model::AlphaMode::Blend) ==
                model::ModelPass::Blend,
            "blended model material used the opaque pass");
    std::vector<model::BlendSortEntry> blended{{2.0f}, {9.0f}, {4.0f}};
    model::sortBlended(blended);
    require(blended[0].distanceSquared == 9.0f &&
            blended[2].distanceSquared == 2.0f,
            "blended model draws were not sorted far-to-near");
    CameraEffects cameraEffects;
    cameraEffects.reset({0.0, 64.0, 0.0});
    cameraEffects.update({0.0, 64.0, 0.0}, true, false, 0.0f, 0.0f,
                         1.0f / 60.0f);
    require(cameraEffects.movementBlend() == 0.0f,
            "stationary player produced view bobbing");
    constexpr int walkFrames = 60;
    float maxHorizontalBob = 0.0f;
    float maxVerticalBob = 0.0f;
    float maxWalkPitch = 0.0f;
    float maxWalkRoll = 0.0f;
    for (int i = 1; i <= walkFrames; ++i) {
        cameraEffects.update({Config::PLAYER_SPEED *
                                  static_cast<double>(i) / walkFrames,
                              64.0, 0.0},
                             true, false, 0.0f, 0.0f, 1.0f / 60.0f);
        maxHorizontalBob = std::max(
            maxHorizontalBob, std::abs(cameraEffects.translation().x));
        maxVerticalBob = std::max(
            maxVerticalBob, std::abs(cameraEffects.translation().y));
        maxWalkPitch = std::max(
            maxWalkPitch, std::abs(cameraEffects.rotationDegrees().x));
        maxWalkRoll = std::max(
            maxWalkRoll, std::abs(cameraEffects.rotationDegrees().z));
    }
    require(cameraEffects.movementBlend() > 0.8f &&
            glm::length(cameraEffects.translation()) > 0.001f,
            "ground movement did not produce view bobbing");
    require(maxHorizontalBob > 0.030f && maxVerticalBob > 0.050f &&
                maxWalkPitch > 0.35f && maxWalkRoll > 0.55f,
            "walking camera bob is too subtle to remain visibly perceptible");
    require(std::abs(cameraEffects.walkPhase() /
                         (2.0f * 3.14159265358979323846f * Config::PLAYER_SPEED) -
                     0.44f) < 0.001f,
            "walking camera still uses an excessive step frequency");
    require(nearMatrix(cameraEffects.viewTransform(false), glm::mat4(1.0f)),
            "third-person view retained first-person movement motion");

    double fallY = 64.0;
    for (int i = 0; i < 20; ++i) {
        fallY -= 0.2;
        cameraEffects.update({Config::PLAYER_SPEED, fallY, 0.0}, false, false,
                             -12.0f, 0.0f,
                             1.0f / 60.0f);
    }
    require(cameraEffects.translation().y > 0.01f &&
                std::abs(cameraEffects.translation().y) <= 0.0451f &&
                std::abs(cameraEffects.rotationDegrees().x) <= 0.651f,
            "falling camera inertia is missing or exceeds its comfort bound");
    cameraEffects.update({Config::PLAYER_SPEED, fallY, 0.0}, true, false,
                         0.0f, 18.0f,
                         1.0f / 60.0f);
    require(cameraEffects.landingStrength() == 1.0f &&
                std::abs(cameraEffects.translation().y) <= 0.0601f,
            "landing compression did not use a bounded impact strength");
    for (int i = 0; i < 30; ++i)
        cameraEffects.update({Config::PLAYER_SPEED, fallY, 0.0}, true, false,
                             0.0f, 0.0f,
                             1.0f / 60.0f);
    require(cameraEffects.landingStrength() == 0.0f,
            "landing rebound did not settle within its target duration");
    cameraEffects.update({100.0, 90.0, -50.0}, true, false, 0.0f, 0.0f,
                         1.0f / 60.0f);
    require(cameraEffects.walkPhase() == 0.0f &&
                cameraEffects.translation() == glm::vec3(0.0f),
            "teleport generated false movement or landing feedback");

    cameraEffects.onDamage(6.0f);
    require(cameraEffects.trauma() > 0.6f,
            "damage did not produce camera trauma");
    cameraEffects.update({100.0, 90.0, -50.0}, true, false, 0.0f, 0.0f, 0.05f);
    require(glm::length(cameraEffects.rotationDegrees()) > 0.1f,
            "damage trauma did not produce rotational shake");
    for (int i = 0; i < 20; ++i)
        cameraEffects.update({100.0, 90.0, -50.0}, true, false, 0.0f, 0.0f, 0.05f);
    require(cameraEffects.trauma() == 0.0f,
            "damage trauma did not decay to zero");

    DayNightCycle cycle;
    require(DayNightCycle::isDayPhase(0.0f), "sunrise was not day");
    require(DayNightCycle::isDayPhase(0.25f), "noon was not day");
    require(DayNightCycle::isDayPhase(0.5f - 0.000001f),
            "the phase immediately before sunset was not day");
    require(!DayNightCycle::isDayPhase(0.5f),
            "sunset did not enter night immediately");
    require(!DayNightCycle::isDayPhase(0.999999f),
            "the phase immediately before sunrise was not night");
    cycle.setDay();
    require(cycle.phase() == 0.0f && cycle.isDay(),
            "set day did not select sunrise");
    cycle.setNight();
    require(cycle.phase() == 0.5f && cycle.isNight(),
            "set night did not select sunset");
    cycle.update(0.1f, 0, true);
    require(cycle.phase() == 0.5f,
            "zero duration guard changed the current phase");
    cycle.resetMorning();
    const float morning = cycle.phase();
    require(!cycle.isNight(), "morning was classified as night");

    cycle.update(1.0f, 1200, false);
    require(cycle.phase() == morning, "paused cycle advanced");

    cycle.update(0.1f, 1200, true);
    require(cycle.phase() > morning, "active cycle did not advance");

    DayNightCycle longCycle;
    longCycle.setNight();
    for (int i = 0; i < 10000; ++i) longCycle.update(0.1f, UINT32_MAX, true);
    require(longCycle.phase() > 0.5f,
            "long world durations must accumulate sub-float frame increments");

    longCycle.setPhase(std::nextafter(1.0f, 0.0f));
    for (int i = 0; i < 2000; ++i) longCycle.update(0.1f, UINT32_MAX, true);
    require(longCycle.phase() < 1.0f && longCycle.evaluate().dayPhase < 1.0f,
            "long duration near wrap must retain a valid persisted/render phase");

    DayNightCycle nightCycle;
    for (int i = 0; i < 900; ++i) nightCycle.update(0.1f, 60, true);
    require(nightCycle.isNight(), "night phase was not recognized");

    cycle.setPhase(DayNightCycle::STATIC_DAY_PHASE);
    require(std::abs(cycle.phase() - DayNightCycle::STATIC_DAY_PHASE) < 0.0001f,
            "explicit phase did not select noon");

    const RenderEnvironment noon = cycle.evaluate();
    require(noon.daylight > 0.95f, "noon is not daylight");
    require(noon.ambientIntensity >= Config::NIGHT_AMBIENT_MIN &&
            noon.ambientIntensity <= 1.0f,
            "noon ambient is outside expected range");
    const RenderEnvironment rain = applyWeather(noon, 1.0f, 0.0f, 0.0f);
    const RenderEnvironment thunder = applyWeather(noon, 1.0f, 1.0f, 0.0f);
    const RenderEnvironment flash = applyWeather(noon, 1.0f, 1.0f, 1.0f);
    require(rain.directIntensity < noon.directIntensity &&
            thunder.directIntensity < rain.directIntensity,
            "weather did not progressively darken direct light");
    require(rain.starIntensity == 0.0f,
            "overcast weather did not hide stars");
    require(flash.ambientIntensity > thunder.ambientIntensity,
            "lightning flash did not brighten the environment");
    const RenderEnvironment heavenNoon = OfficialHeaven::environment(noon);
    require(heavenNoon.skyStyle == RenderSkyStyle::Layered &&
                heavenNoon.zenithColor.b > noon.zenithColor.b &&
                heavenNoon.horizonColor.r > noon.horizonColor.r &&
                heavenNoon.directIntensity < noon.directIntensity,
            "Heaven sky style did not apply its bright sanctuary palette");
    RenderEnvironment heavenNight = cycle.evaluate();
    heavenNight.daylight = 0.0f;
    heavenNight.starIntensity = 1.0f;
    heavenNight.sunDirection = {0.0f, -1.0f, 0.0f};
    heavenNight = OfficialHeaven::environment(heavenNight);
    require(heavenNight.skyStyle == RenderSkyStyle::Layered &&
                heavenNight.zenithColor.b > heavenNight.zenithColor.r * 2.0f &&
                heavenNight.starIntensity >= 1.0f,
            "Heaven night sky did not retain the indigo starfield contract");
    const glm::vec3 noonCloud = cloudColorForEnvironment(noon);
    const glm::vec3 rainCloud = cloudColorForEnvironment(rain);
    const glm::vec3 thunderCloud = cloudColorForEnvironment(thunder);
    require(glm::length(rainCloud) < glm::length(noonCloud),
            "rain clouds should be darker than clear-day clouds");
    require(glm::length(thunderCloud) < glm::length(rainCloud),
            "thunder clouds should be darker than rain clouds");
    require(shadowConfig(ShadowQuality::Off).cascadeCount == 0 &&
            shadowConfig(ShadowQuality::Low).cascadeCount == 1 &&
            shadowConfig(ShadowQuality::Medium).cascadeCount == 2 &&
            shadowConfig(ShadowQuality::High).cascadeCount == 3,
            "shadow quality did not select the expected cascade count");
    require(shadowConfig(ShadowQuality::Medium).distance == 128.0f &&
            shadowFilterTaps(ShadowQuality::Medium, 0) == 4 &&
            shadowFilterTaps(ShadowQuality::Medium, 1) == 1,
            "medium shadow quality did not apply its reduced distance and filtering");
    require(shadowConfig(ShadowQuality::Low).resolution == 768 &&
            shadowUpdateHz(ShadowQuality::Low) == 10.0f &&
            shadowConfig(ShadowQuality::High).resolution == 1536 &&
            shadowConfig(ShadowQuality::High).cascadeCount == 3 &&
            shadowFilterTaps(ShadowQuality::High, 0) == 4 &&
            shadowFilterTaps(ShadowQuality::High, 2) == 1 &&
            shadowUpdateHz(ShadowQuality::High) == 20.0f,
            "low/high shadow quality performance budgets are invalid");
    const glm::mat4 shadowView = glm::lookAt(glm::vec3(0.0f, 80.0f, 0.0f),
        glm::vec3(0.0f, 80.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 shadowProjection = glm::perspective(
        glm::radians(70.0f), 16.0f / 9.0f, 0.1f, 640.0f);
    const auto cascades = buildShadowCascades(ShadowQuality::Medium,
        glm::inverse(shadowProjection * shadowView), shadowView,
        noon.lightDirection, 0.1f, 128.0f);
    require(cascades.count == 2 && cascades.resolution == 1024 &&
            cascades.splits.x > 0.1f && cascades.splits.x < cascades.splits.y &&
            cascades.splits.y <= 128.0f,
            "shadow cascade splits are invalid or ignored fog-distance clamping");

    require(cascades.texelWorld.x>0 && cascades.texelWorld.x<cascades.texelWorld.y &&
            cascades.inverseDepth.x>cascades.inverseDepth.y,
            "shadow bias must account for each cascade's footprint and depth span");
    const glm::dvec3 origin(-12345.375,0,9001.125);
    const auto snapped=buildShadowCascades(ShadowQuality::Medium,
        glm::inverse(shadowProjection*shadowView),shadowView,noon.lightDirection,0.1f,128.0f,origin);
    for(int i=0;i<snapped.count;++i){
        const glm::vec4 projected=snapped.lightViewProjection[i]*glm::vec4(-glm::vec3(origin),1);
        const glm::vec2 pixel=glm::vec2(projected)*(snapped.resolution*0.5f);
        require(glm::length(pixel-glm::round(pixel))<0.06f,
                "shadow grid must stay anchored to absolute world texels");
    }

    // Advance from noon through half a
    // cycle in bounded frame-sized steps to reach midnight.
    for (int i = 0; i < 6000; ++i) cycle.update(0.1f, 1200, true);
    const RenderEnvironment midnight = cycle.evaluate();
    require(midnight.daylight < 0.05f, "half cycle did not reach night");
    require(midnight.starIntensity > 0.9f, "night sky has no stars");
    require(midnight.ambientIntensity >= Config::NIGHT_AMBIENT_MIN,
            "night ambient fell below playable minimum");
    require(glm::length(cloudColorForEnvironment(midnight)) <
                glm::length(noonCloud),
            "night clouds should be darker than daytime clouds");

    // One complete 10-minute cycle must wrap back to its starting phase.
    cycle.setPhase(DayNightCycle::STATIC_DAY_PHASE);
    const float start = cycle.phase();
    for (int i = 0; i < 6000; ++i) cycle.update(0.1f, 600, true);
    require(std::abs(cycle.phase() - start) < 0.001f,
            "day cycle did not wrap deterministically");

    std::cout << "render environment logic passed\n";
}
