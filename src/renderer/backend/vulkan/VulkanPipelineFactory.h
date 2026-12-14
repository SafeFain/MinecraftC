#pragma once

#include "model/ModelAsset.h"

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <vector>

// Pipeline and render-pass creation for the Vulkan backend. Creation is
// grouped by lifecycle:
//   - createSwapchainSet: render passes and every pipeline that references
//     them; they are recreated together whenever the swapchain is rebuilt.
//   - createShadowSet: the shadow render pass/pipeline, created once with the
//     device and independent of the swapchain.
// The factory owns no Vulkan handles; outputs are stored by the caller.

namespace vkp {

// ── Push-constant and uniform-buffer layouts (shader ABI) ───────────────

struct FrameUniforms {
    glm::mat4 modelViewProjection{1.0f};
    glm::vec4 atlasAndLighting{1.0f, 1.0f, 0.0f, 0.0f};
    glm::vec4 chunkOrigin{0.0f};
    glm::vec4 tint{1.0f};
    glm::vec4 lodWorldOrigin{0.0f};
};

struct ChunkEnvironmentUniforms {
    glm::vec4 cameraPosition{0.0f};
    glm::vec4 lightDirection{0.0f};
    glm::vec4 directColorIntensity{0.0f};
    glm::vec4 ambientColorIntensity{0.0f};
    glm::vec4 fogColorDistance{0.0f};
    glm::vec4 materialParams{0.0f};
    glm::vec4 weatherParams{0.0f};
    glm::vec4 visualParams{0.0f};
    std::array<glm::mat4, 4> shadowMatrices{};
    glm::vec4 shadowSplits{0.0f};
    glm::vec4 shadowOptions{0.0f};
    glm::uvec4 materialOrigin{0u};
    glm::vec4 materialOriginFraction{0.0f};
    glm::vec4 cascadeTexel{0}, cascadeDepth{0};
    glm::mat4 actorMatrix{1};
    glm::vec4 actorRange{0}, cloudGrid{0};
    std::array<glm::uvec4,32> coverage{};
    glm::mat4 inverseVP{1},vp{1};
    glm::vec4 horizon{0},zenith{0};
    glm::uvec4 terrainTiles{~0u};
    std::array<glm::uvec4,32> thickClouds{};
};

struct ShadowConstants {
    glm::mat4 lightMvp{1.0f};
    glm::vec4 atlasParams{1.0f};
};

struct ParticleUniforms {
    glm::mat4 viewProjection{1.0f};
    glm::vec4 cameraRightTime{0.0f};
    glm::vec4 cameraUpIntensity{0.0f};
    glm::vec4 atlasParams{1.0f};
};

struct SkyUniforms {
    glm::mat4 inverseViewProjection{1.0f};
    glm::vec4 cameraPosition{0.0f};
    glm::vec4 sunDirection{0.0f};
    glm::vec4 moonDirection{0.0f};
    glm::vec4 zenithColor{0.0f};
    glm::vec4 horizonColor{0.0f};
    glm::vec4 weather{0.0f};
    glm::vec4 options{0.0f};
    std::array<glm::vec4,12> layers{};
};

struct CloudUniforms {
    glm::mat4 viewProjection{1.0f};
    glm::vec4 origin{0.0f};
    glm::vec4 color{1.0f};
    glm::vec4 lighting{0.0f, 1.0f, 0.0f, 0.0f};
    glm::vec4 nearRegion{0.0f};
};

struct WireUniforms {
    glm::mat4 modelViewProjection{1.0f};
    glm::vec4 options{0.0f};
};

struct UiConstants {
    glm::mat4 projection{1.0f};
    glm::vec4 options{0.0f};
};

struct PostConstants {
    glm::vec4 exposureBloom{1.0f, 0.0f, 1.0f, 0.0f};
    glm::vec4 effects{0.0f};
    glm::vec4 texelTime{0.0f};
    glm::vec4 environment{0.0f};
    glm::vec4 celestial{0.0f};
    glm::vec4 gradeScreen{0.0f};
    glm::vec4 reflection{0.0f};
    glm::vec4 sunScreen{0.0f};
};

struct VoxelGiScreenUniforms {
    glm::mat4 inverseViewProjection{1.0f};
    glm::mat4 previousViewProjection{1.0f};
    glm::vec4 cameraWorld{0.0f};
    glm::vec4 previousCameraWorld{0.0f};
    glm::vec4 currentWorldOrigin{0.0f};
    glm::vec4 previousWorldOrigin{0.0f};
    std::array<glm::vec4, 4> minimumCellAndSize{};
    glm::vec4 config{0.0f};
    glm::vec4 temporal{0.0f};
    glm::vec4 sampling{0.0f}; // checker phase, reuse, reflected/emissive gains
    glm::vec4 traversal{0.0f}; // conservative hierarchy enabled
};

struct VoxelGiInjectConstants {
    glm::vec4 skyColorDaylight{0.0f};
    glm::vec4 blockColorWeather{0.0f};
    glm::vec4 directColorIntensity{0.0f};
    glm::vec4 lightDirection{0.0f};
    glm::ivec4 regionOffset{0};
    glm::ivec4 regionExtent{0};
};

struct BloomConstants {
    glm::vec4 sourceTexelAndExtract{0.0f};
};

struct ModelEnvironment {
    glm::mat4 viewProjection{1.0f};
    glm::vec4 cameraFogStart{0.0f};
    glm::vec4 fogColorEnd{0.0f};
    glm::vec4 lightDirection{0.0f};
    glm::vec4 directColor{0.0f};
    glm::vec4 ambientColor{0.0f};
    glm::vec4 options{0.0f};
};
struct ModelGpuInstance {
    glm::mat4 transform{1.0f};
    glm::vec4 baseColor{1.0f};
    glm::vec4 params{0.0f};
    glm::uvec4 indices{0}; // palette offset, joint count, environment index, packed sky/block
    glm::vec4 emission{0};
    glm::vec4 accent{1};
};
static_assert(sizeof(ModelEnvironment)==160);
static_assert(sizeof(ModelGpuInstance)==144);
static_assert(offsetof(ModelGpuInstance,emission)==112);
static_assert(offsetof(ModelGpuInstance,accent)==128);
static_assert(offsetof(ModelGpuInstance,indices)==96);

static_assert(sizeof(SkyUniforms) == 368);
static_assert(offsetof(SkyUniforms, weather) == 144);
static_assert(offsetof(SkyUniforms, options) == 160);
static_assert(offsetof(SkyUniforms, layers) == 176);
static_assert(sizeof(CloudUniforms) == 128);
static_assert(offsetof(CloudUniforms, nearRegion) == 112);
static_assert(sizeof(FrameUniforms) == 128);
static_assert(offsetof(FrameUniforms, chunkOrigin) == 80);
static_assert(offsetof(ChunkEnvironmentUniforms, thickClouds) == 1264);
static_assert(sizeof(ChunkEnvironmentUniforms) == 1776);
static_assert(offsetof(ChunkEnvironmentUniforms, terrainTiles) == 1248);
static_assert(offsetof(ChunkEnvironmentUniforms, cascadeTexel) == 448);
static_assert(offsetof(ChunkEnvironmentUniforms, actorMatrix) == 480);
static_assert(offsetof(ChunkEnvironmentUniforms, coverage) == 576);
static_assert(offsetof(ChunkEnvironmentUniforms, inverseVP) == 1088);
static_assert(offsetof(ChunkEnvironmentUniforms, horizon) == 1216);
static_assert(offsetof(ChunkEnvironmentUniforms, materialParams) == 80);
static_assert(offsetof(ChunkEnvironmentUniforms, weatherParams) == 96);
static_assert(offsetof(ChunkEnvironmentUniforms, visualParams) == 112);
static_assert(sizeof(WireUniforms) == 80);
static_assert(sizeof(UiConstants) == 80);
static_assert(sizeof(PostConstants) == 128);
static_assert(sizeof(VoxelGiScreenUniforms) == 320);
static_assert(offsetof(VoxelGiScreenUniforms, sampling) == 288);
static_assert(offsetof(VoxelGiScreenUniforms, traversal) == 304);
static_assert(sizeof(VoxelGiInjectConstants) == 96);
static_assert(offsetof(VoxelGiInjectConstants, regionOffset) == 64);
static_assert(offsetof(VoxelGiInjectConstants, regionExtent) == 80);
static_assert(sizeof(BloomConstants) == 16);


// ── Factory inputs/outputs ──────────────────────────────────────────────

struct SwapchainPipelineInputs {
    VkDescriptorSetLayout chunkSetLayout = VK_NULL_HANDLE;
    VkRenderPass actorPass = VK_NULL_HANDLE;
    VkDescriptorSetLayout chunkFrameLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout skyLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout modelLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout postLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout bloomLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout screenEffectLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout screenEffectGiLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkFormat sceneFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkRenderPass presentRenderPass = VK_NULL_HANDLE;
    VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
    bool surfaceDataEnabled = false;
    bool waterDepth = false;
    const std::vector<VkImageView>* opaqueDistanceViews = nullptr;
    // Live scene image views used to bind the post-pass descriptors; the
    // caller rebuilds them before invoking createSwapchainSet.
    const std::vector<VkImageView>* sceneImageViews = nullptr;
    const std::vector<VkImageView>* surfaceImageViews = nullptr;
    const std::vector<VkImageView>* voxelGiAlbedoImageViews = nullptr;
    const std::vector<VkImageView>* screenEffectImageViews = nullptr;
    const std::vector<VkImageView>* voxelGiHistoryImageViews = nullptr;
    const std::vector<VkImageView>* voxelGiSurfaceHistoryImageViews = nullptr;
    const std::array<VkImageView, 4>* voxelGiImageViews = nullptr;
    const std::array<VkDescriptorBufferInfo, 4>* voxelGiAuxBuffers = nullptr;
    VkBuffer voxelGiUniformBuffer = VK_NULL_HANDLE;
    bool voxelGiEnabled = false;
    const std::array<std::vector<VkImageView>, 4>* bloomImageViews = nullptr;
    int bloomLevels = 0;
    int screenEffectDivisor = 0;
};

struct SwapchainPipelineOutputs {
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline translucentPipeline = VK_NULL_HANDLE;
    VkPipeline uiPipeline = VK_NULL_HANDLE;
    VkPipeline postPipeline = VK_NULL_HANDLE;
    VkPipelineLayout postPipelineLayout = VK_NULL_HANDLE;
    VkSampler postSampler = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> postDescriptorSets;
    VkRenderPass screenEffectRenderPass = VK_NULL_HANDLE;
    VkPipelineLayout screenEffectPipelineLayout = VK_NULL_HANDLE;
    VkPipeline screenEffectPipeline = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> screenEffectDescriptorSets;
    VkRenderPass bloomRenderPass = VK_NULL_HANDLE;
    VkPipelineLayout bloomPipelineLayout = VK_NULL_HANDLE;
    VkPipeline bloomPipeline = VK_NULL_HANDLE;
    std::array<std::vector<VkDescriptorSet>, 4> bloomDescriptorSets;
    VkPipeline basicPipeline = VK_NULL_HANDLE;
    VkPipeline basicNoCullPipeline = VK_NULL_HANDLE;
    VkPipeline basicNoDepthPipeline = VK_NULL_HANDLE;
    VkPipeline basicNoDepthNoCullPipeline = VK_NULL_HANDLE;
    VkPipelineLayout modelPipelineLayout = VK_NULL_HANDLE;
    VkPipeline actorPipeline = VK_NULL_HANDLE;
    VkPipeline modelOpaquePipeline = VK_NULL_HANDLE;
    VkPipeline modelOpaqueDoubleSidedPipeline = VK_NULL_HANDLE;
    VkPipeline modelBlendPipeline = VK_NULL_HANDLE;
    VkPipeline modelBlendDoubleSidedPipeline = VK_NULL_HANDLE;
    VkPipelineLayout wirePipelineLayout = VK_NULL_HANDLE;
    VkPipeline wirePipeline = VK_NULL_HANDLE;
    VkPipelineLayout particlePipelineLayout = VK_NULL_HANDLE;
    VkPipeline particlePipeline = VK_NULL_HANDLE;
    VkPipelineLayout skyPipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayout cloudPipelineLayout = VK_NULL_HANDLE;
    VkPipeline skyPipeline = VK_NULL_HANDLE;
    VkPipeline cloudPipeline = VK_NULL_HANDLE;
};

struct ShadowPipelineInputs {
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDescriptorSetLayout chunkSetLayout = VK_NULL_HANDLE;
};

struct ShadowPipelineOutputs {
    VkFormat shadowFormat = VK_FORMAT_UNDEFINED;
    VkRenderPass shadowRenderPass = VK_NULL_HANDLE;
    VkPipelineLayout shadowPipelineLayout = VK_NULL_HANDLE;
    VkPipeline shadowPipeline = VK_NULL_HANDLE;
};

class VulkanPipelineFactory {
public:
    VulkanPipelineFactory(VkDevice device, std::filesystem::path shaderRoot);

    // Render passes plus every pipeline that references them, in the exact
    // creation order the swapchain rebuild path expects.
    VkRenderPass createPresentPass(VkFormat format, bool sampled = false) const;
    void createSwapchainSet(const SwapchainPipelineInputs& inputs,
                            SwapchainPipelineOutputs& outputs) const;
    void createShadowSet(const ShadowPipelineInputs& inputs,
                         ShadowPipelineOutputs& outputs) const;

    VkShaderModule loadShader(const std::filesystem::path& path) const;
private:
    void createSecondaryPipelines(const SwapchainPipelineInputs& inputs,
                                  SwapchainPipelineOutputs& outputs) const;

    VkDevice m_device = VK_NULL_HANDLE;
    std::filesystem::path m_shaderRoot;
};

}  // namespace vkp
