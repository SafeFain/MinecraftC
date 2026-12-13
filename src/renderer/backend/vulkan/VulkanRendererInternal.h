#pragma once

#include "renderer/backend/vulkan/VulkanStartup.h"
#include "renderer/backend/vulkan/VulkanGlass.h"
#include <future>

#include "plugins/Runtime.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"

#include "core/AssetStore.h"
#include "core/RuntimeClock.h"
#include "core/Window.h"
#include "debug/Log.h"
#include "model/ModelRenderer.h"
#include "model/ModelRenderLogic.h"
#include "renderer/BlockAtlasData.h"
#include "renderer/CloudRenderData.h"
#include "renderer/backend/vulkan/VulkanHelpers.h"
#include "renderer/backend/vulkan/VulkanPluginBackend.h"
#include "renderer/backend/vulkan/VulkanIndexRebase.h"
#include "renderer/backend/vulkan/VulkanPipelineFactory.h"
#include "renderer/backend/vulkan/VulkanResources.h"
#include "plugins/ContentQueries.h"
#include "Config.h"
#include "world/Block.h"

#include <glm/gtc/matrix_transform.hpp>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <tuple>
#include <map>
#include <vector>

namespace {

// Pure Vulkan helpers live in VulkanHelpers; expose them unqualified here.
using vkhelp::require;
using vkhelp::QueueFamilies;
using vkhelp::findQueueFamilies;
using vkhelp::supportsDeviceExtension;
#if defined(__APPLE__)
using vkhelp::supportsInstanceExtension;
#endif
using vkhelp::supportsSwapchain;
using vkhelp::chooseSurfaceFormat;
using vkhelp::isSrgbFormat;
using vkhelp::choosePresentMode;
using vkhelp::chooseCompositeAlpha;
using vkhelp::chooseSurfaceTransform;
using vkhelp::chooseExtent;
using vkhelp::findDepthFormat;
using vkhelp::loadRgbaTexture;

// Push-constant and uniform-buffer layouts live with the pipeline factory.
using vkp::FrameUniforms;
using vkp::ChunkEnvironmentUniforms;
using vkp::ShadowConstants;
using vkp::ParticleUniforms;
using vkp::SkyUniforms;
using vkp::CloudUniforms;
using vkp::WireUniforms;
using vkp::UiConstants;
using vkp::PostConstants;
using vkp::BloomConstants;
using vkp::VoxelGiScreenUniforms;
using vkp::VoxelGiInjectConstants;
using vkp::ModelEnvironment;
using vkp::ModelGpuInstance;

static_assert(sizeof(ParticleRenderData) == 48);
static_assert(offsetof(ParticleRenderData,color)==32);
static_assert(offsetof(ParticleRenderData, position) == 0);
static_assert(offsetof(ParticleRenderData, kind) == 12);
static_assert(offsetof(ParticleRenderData, phase) == 16);
static_assert(offsetof(ParticleRenderData, texture) == 20);
static_assert(offsetof(ParticleRenderData, size) == 24);
static_assert(offsetof(ParticleRenderData, rotation) == 28);
static_assert(sizeof(CloudInstance) == 32);
static_assert(offsetof(CloudInstance, cornerDensity) == 28);
static_assert(offsetof(CloudInstance, width) == 12);
static_assert(offsetof(CloudInstance, height) == 20);
static_assert(offsetof(CloudInstance, visibleFaces) == 24);

} // namespace

struct VulkanRenderer::Impl : vkp::VulkanDeviceContext {
    static constexpr size_t FRAMES_IN_FLIGHT = 2;

    struct Buffer {
        VkBuffer handle = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };
    struct GpuMesh {
        Buffer vertex;
        Buffer index;
        uint32_t arenaPage = std::numeric_limits<uint32_t>::max();
        VkDeviceSize vertexOffset = 0;
        VkDeviceSize indexOffset = 0;
        VkDeviceSize vertexBytes = 0;
        VkDeviceSize indexBytes = 0;
        uint32_t indexCount = 0;
        MeshVertexLayout layout = MeshVertexLayout::PositionUv;
    };
    struct GpuTexture {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
    };
    struct VoxelGiImage {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        bool initialized = false;
    };
    struct VoxelGiGpuLevel {
        VoxelGiImage albedoOpacity;
        VoxelGiImage lightValidity;
        VoxelGiImage irradiance;
        Buffer auxiliary;
        std::vector<uint8_t> auxiliaryBytes;
        VkDescriptorSet computeSet = VK_NULL_HANDLE;
        VoxelGiDirtyRegions dirty;
        size_t validVoxels = 0;
        VoxelGiInjectConstants lighting{};
        bool lightingInitialized = false;
        std::vector<uint8_t> albedoBytes;
        std::vector<uint8_t> lightBytes;
    };
    struct VoxelGiGpuResources {
        std::array<VoxelGiGpuLevel, 4> levels{};
        std::array<VkImageView, 4> irradianceViews{};
        std::array<VkDescriptorBufferInfo, 4> auxiliaryInfos{};
        std::array<Buffer, FRAMES_IN_FLIGHT> uniforms{};
        VkSampler sampler = VK_NULL_HANDLE;
        VkPipelineLayout computePipelineLayout = VK_NULL_HANDLE;
        VkPipeline computePipeline = VK_NULL_HANDLE;
        int resolution = 0;
        int levelCount = 0;
    } voxelGiGpu;
    struct GpuMaterial {
        MaterialDesc desc{};
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    };
    struct UiSubmission {
        std::vector<UiMeshVertex> vertices;
        std::vector<uint32_t> indices;
        RenderMaterialHandle material{};
        glm::mat4 projection{1.0f};
        std::optional<UiGlassStyle> glass;
    };
    struct UiFrameBuffers {
        Buffer vertex;
        Buffer index;
        size_t vertexCapacity = 0;
        size_t indexCapacity = 0;
    };
    struct ParticleFrameBuffer {
        Buffer instance;
        size_t capacity = 0;
    };
    struct SkyFrameBuffer {
        Buffer uniform;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    };
    struct ChunkFrameBuffer {
        Buffer uniform;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    };
    struct CloudFrameBuffer {
        Buffer instance;
        size_t capacity = 0;
        uint64_t revision = 0;
    };
    struct ModelPrimitive {
        Buffer vertex;
        Buffer index;
        uint32_t indexCount = 0;
        int material = -1;

    };
    struct ModelResource {
        std::shared_ptr<const model::ModelAsset> asset;
        std::vector<ModelPrimitive> primitives;
        std::vector<RenderTextureHandle> textures;
        std::vector<RenderMaterialHandle> textureMaterials;
        std::vector<model::DrawBinding> bindings;
        std::shared_ptr<model::ModelInstance> bindInstance;
        bool hasOpaque=false,hasBlend=false;
    };
    struct ModelFramePage {
        std::array<Buffer,3> buffers{};
        std::array<size_t,3> capacities{};
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
        std::vector<ModelEnvironment> environments;
        std::vector<ModelGpuInstance> instances;
        std::vector<glm::mat4> palettes;
        uint32_t paletteSource=0;
    };
    struct ModelFrameBuffer {
        std::vector<ModelFramePage> pages;
    };
    struct ModelBatch {
        uint32_t model=0, primitive=0, page=0, first=0, count=0;
        bool blended=false;
    };
    struct ModelPassSubmission {
        model::ModelDraw draw;
        glm::mat4 viewProjection{1.0f};
        RenderEnvironment environment;
        glm::vec3 cameraPosition{0.0f};
        float fogStart = 0.0f;
        float fogEnd = 1.0f;
    };
    struct PendingBufferUpload {
        VkBuffer destination = VK_NULL_HANDLE;
        VkDeviceSize destinationOffset = 0;
        std::vector<uint8_t> bytes;
        std::vector<VkBufferCopy> regions;
    };
    struct PreparedBufferCopy {
        VkBuffer destination = VK_NULL_HANDLE;
        VkDeviceSize sourceOffset = 0;
        VkDeviceSize destinationOffset = 0;
        VkDeviceSize size = 0;
        std::vector<VkBufferCopy> regions;
    };
    struct PendingImageUpload {
        VkImage destination = VK_NULL_HANDLE;
        uint32_t mipLevels = 1;
        std::vector<uint8_t> bytes;
        std::vector<VkBufferImageCopy> regions;
        VkImageLayout oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageLayout finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    struct PreparedImageCopy {
        VkImage destination = VK_NULL_HANDLE;
        uint32_t mipLevels = 1;
        std::vector<VkBufferImageCopy> regions;
        VkImageLayout oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageLayout finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    struct UploadFrameBuffer {
        Buffer staging;
        VkDeviceSize capacity = 0;
    };
    struct FreeRange {
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
    };
    struct ChunkArenaPage {
        Buffer vertex;
        Buffer index;
        VkDeviceSize vertexCapacity = 0;
        VkDeviceSize indexCapacity = 0;
        std::vector<FreeRange> freeVertices;
        std::vector<FreeRange> freeIndices;
    };

    explicit Impl(Window& owner, std::filesystem::path root, bool startup = false)
        : window(owner), assetRoot(std::move(root)) {
        createInstance();
        surface = reinterpret_cast<VkSurfaceKHR>(
            window.createVulkanSurface(reinterpret_cast<void*>(instance)));
        pickPhysicalDevice();
        createDevice();
        LOG_INFO("Vulkan device initialized");
        createAllocator();
        LOG_INFO("Vulkan memory allocator initialized");
        createCommandPool();
        LOG_INFO("Vulkan command pool initialized");
        frameSync = vkp::VulkanFrameSync::create(device);
        LOG_INFO("Vulkan synchronization initialized");
        if (startup) {
            presentationOnly = true;
            island = loadRgbaTexture(assetRoot / "startup" / "island.png");
            if (island.width != 96 || island.height != 384)
                throw std::runtime_error("Invalid startup island layers");
            createSwapchain();
        } else {
            createGameResources();
        }
    }

    bool presentationOnly = false;
    bool startupLogged = false;
    TextureData island;
    std::future<BlockAtlasData> startupAtlas;

    void createGameResources() {
        createTimingPools();
        createDescriptorLayout();
        createDescriptorPool();
        descriptors.attach(device);
        LOG_INFO("Vulkan descriptor resources initialized");
        {
            const vkp::VulkanPipelineFactory pipelineFactory(
                device, assetRoot / "shaders" / "vulkan");
            vkp::ShadowPipelineOutputs shadowOutputs;
            pipelineFactory.createShadowSet(
                {physicalDevice, descriptors.descriptorSetLayout}, shadowOutputs);
            actorMap.attach(device,allocator);
            actorMap.shadowFormat=shadowOutputs.shadowFormat;
            shadow.attach(device, allocator);
            shadow.shadowFormat = shadowOutputs.shadowFormat;
            shadow.shadowRenderPass = shadowOutputs.shadowRenderPass;
            shadow.shadowPipelineLayout = shadowOutputs.shadowPipelineLayout;
            shadow.shadowPipeline = shadowOutputs.shadowPipeline;
        }
        createShadowImage(ShadowQuality::Low);
        createSkyResources();
        LOG_INFO("Vulkan frame resources initialized");
        presentationOnly = false;
        createSwapchain();
        LOG_INFO("VulkanRenderer initialized with VMA");
    }

    std::unique_ptr<vkp::VulkanPluginBackend> pluginBackend;
    ~Impl() { cleanup(); }

    Buffer materialSequences;
    Buffer identitySequences;

    Window& window;
    std::filesystem::path assetRoot;
    bool presentationSuspended = false;
    VkSampleCountFlagBits maxSampleCount = VK_SAMPLE_COUNT_1_BIT;
    VkSampleCountFlagBits requestedSampleCount = VK_SAMPLE_COUNT_2_BIT;
    bool enhancedVisuals = false;
    EnhancedVisualSettings enhancedVisualSettings{};
    ShadowCascades shadowCascades{};
    ShadowCascades shadowBaseCascades{};
    std::vector<ShadowChunkSubmission> submittedShadowChunks;
    bool shadowUpdateQueued = false;
    RuntimeClock::Tick lastShadowUpdate = 0;
    glm::dvec3 lastShadowWorldOrigin{0.0};
    glm::vec3 lastShadowDirection{0.0f};
    VkDescriptorSet shadowAtlasSet = VK_NULL_HANDLE;
    uint32_t submittedShadowAtlasTiles = 1;
    std::unordered_map<uint32_t, GpuMesh> meshes;
    std::unordered_map<uint32_t, GpuTexture> textures;
    std::unordered_map<uint32_t, GpuMaterial> materials;
    uint32_t nextMeshHandle = 1;
    uint32_t nextTextureHandle = 1;
    uint32_t nextMaterialHandle = 1;
    // RAII resource groups, declared after the plain state so their
    // destructors run before the VulkanDeviceContext base releases the
    // device/allocator; cleanup() releases the dynamic resources first.
    vkp::VulkanDescriptorResources descriptors;
    vkp::VulkanFrameSync frameSync;
    vkp::VulkanShadowResources shadow;
    vkp::VulkanShadowResources actorMap;
    int actorResolution=0;
    uint64_t shadowSignature=0;
    glm::mat4 lastShadowView{0};
    vkp::VulkanSwapchainBundle swapchain;
    size_t currentFrame = 0;
    bool swapchainDirty = false;
    bool independentBlend = false;
    bool firstFrameLogged = false;
    FrameData submittedFrame{};
    std::vector<DrawCommand> submittedDraws;
    std::vector<DrawCommand> submittedLodDraws;
    std::vector<DrawCommand> submittedViewModels;
    bool queueViewModel = false;
    std::vector<UiSubmission> submittedUi;
    std::unique_ptr<vkp::VulkanGlass> menuGlass;
    std::optional<size_t> glassBoundary;
    bool glassFailed = false;
    std::array<UiFrameBuffers, FRAMES_IN_FLIGHT> uiBuffers{};
    std::array<ParticleFrameBuffer, FRAMES_IN_FLIGHT> particleBuffers{};
    std::array<SkyFrameBuffer, FRAMES_IN_FLIGHT> skyBuffers{};
    std::array<ChunkFrameBuffer, FRAMES_IN_FLIGHT> chunkBuffers{};
    std::array<CloudFrameBuffer, FRAMES_IN_FLIGHT> cloudBuffers{};
    std::array<ModelFrameBuffer, FRAMES_IN_FLIGHT> modelBuffers{};
    std::array<UploadFrameBuffer, FRAMES_IN_FLIGHT> uploadBuffers{};
    std::vector<ChunkArenaPage> chunkArenaPages;
    std::vector<ParticleRenderData> submittedParticles;
    SkyUniforms submittedSky{};
    ChunkEnvironmentUniforms submittedChunkEnvironment{};
    bool skyQueued = false;
    std::vector<CloudInstance> cloudInstances;
    glm::vec3 cloudOrigin{0.0f};
    glm::vec3 cloudColor{1.0f};
    glm::mat4 cloudViewProjection{1.0f};
    glm::vec4 cloudNearRegion{0.0f};
    uint64_t cloudRevision = 0;
    uint64_t cloudCacheSeed = 0;
    int cloudCacheCenterX = 0;
    int cloudCacheCenterZ = 0;
    int cloudCacheRadius = -1;
    bool cloudsQueued = false;
    glm::mat4 wireModelViewProjection{1.0f};
    glm::vec3 wireColor{0.0f};
    bool wireQueued = false;
    glm::mat4 particleViewProjection{1.0f};
    glm::vec3 particleCameraRight{1.0f,0.0f,0.0f};
    glm::vec3 particleCameraUp{0.0f,1.0f,0.0f};
    float particleIntensity = 0.0f;
    float particleTime = 0.0f;
    RenderMaterialHandle particleMaterial{};
    RenderMaterialHandle modelFallbackMaterial{};
    std::vector<ModelResource> models;
    std::vector<ModelPassSubmission> submittedModelOpaque;
    std::vector<ModelPassSubmission> submittedModelBlend;
    std::vector<ModelBatch> modelBatches;
    uint32_t modelGeneration=1;
    bool modelBatching=true;
    size_t modelPageBytes=0;
    std::vector<PendingBufferUpload> pendingBufferUploads;
    std::vector<PreparedBufferCopy> preparedBufferCopies;
    std::vector<PendingImageUpload> pendingImageUploads;
    std::vector<PreparedImageCopy> preparedImageCopies;
    std::array<std::vector<GpuMesh>, FRAMES_IN_FLIGHT> retiredMeshes{};
    bool frameBegun = false;
    bool drawQueued = false;
    VisualQuality visualQuality = VisualQuality::Medium;
    PostProcessState postProcess{};
    VoxelGiSceneCache voxelGiCache;
    VoxelGiStatus voxelGiRuntime{};
    RuntimeClock::Tick voxelGiRetryAt{};
    std::vector<VoxelGiSliceUpdate> voxelGiUpdates;
    bool voxelGiHistoryValid = false;
    std::vector<glm::mat4> voxelGiPreviousViewProjection;
    std::vector<glm::dvec3> voxelGiPreviousCameraWorld;
    std::vector<glm::dvec3> voxelGiPreviousWorldOrigin;
    uint64_t voxelGiLastSceneId = std::numeric_limits<uint64_t>::max();
    glm::dvec3 voxelGiLastCamera{0.0};
    uint64_t voxelGiHistoryRevision = 1;
    uint64_t voxelGiSourceRevision = 0;
    bool voxelGiContentUpdating = false;
    std::vector<uint64_t> voxelGiPreviousHistoryRevision;
    std::vector<RuntimeClock::Tick> voxelGiPreviousHistoryTime;
    std::vector<uint32_t> voxelGiHistoryPhase;
    size_t voxelGiRelightCursor = 0;
    bool voxelGiEnvironmentUpdating = false;
    RuntimeClock::Tick voxelGiCacheStart = 0;
    std::array<VkQueryPool, FRAMES_IN_FLIGHT> timingPools{};
    std::array<uint64_t, FRAMES_IN_FLIGHT> timingSamples{};
    uint64_t timingSequence = 0;
    uint32_t timestampBits = 0;
    float timestampPeriod = 0;
    Buffer diagnosticCapture;
    bool diagnosticCapturePending = false;
    VkExtent2D diagnosticCaptureExtent{};
    std::optional<VoxelGiConfig> diagnosticGiConfig;
    bool diagnosticGiReuseMask = false;
    std::optional<double> diagnosticGiTime;
    std::optional<float> diagnosticParticleTime;
    std::optional<float> diagnosticSceneTime;
    bool sceneFinished = false;
    RendererPerformanceStats performance{};

    VoxelGiConfig effectiveVoxelGiConfig() const {
        auto config = diagnosticGiConfig.value_or(voxelGiConfig(visualQuality, enhancedVisualSettings));
        config.enabled = config.enabled && independentBlend;
        return config;
    }

    void recordDiagnosticCapture(VkCommandBuffer command, uint32_t imageIndex) {
        if (!diagnosticCapturePending) return;
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = swapchain.images[imageIndex];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent = {diagnosticCaptureExtent.width,diagnosticCaptureExtent.height,1};
        vkCmdCopyImageToBuffer(command,barrier.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            diagnosticCapture.handle,1,&copy);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; barrier.dstAccessMask = 0;
        VkBufferMemoryBarrier host{};
        host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = diagnosticCapture.handle; host.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            0,0,nullptr,1,&host,1,&barrier);
        diagnosticCapturePending = false;
    }

    void createTimingPools() {
        if (!timestampBits || !(timestampPeriod > 0)) return;
        VkQueryPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        info.queryType = VK_QUERY_TYPE_TIMESTAMP; info.queryCount = 8;
        for (auto& pool : timingPools) {
            if (vkCreateQueryPool(device, &info, nullptr, &pool) == VK_SUCCESS) continue;
            for (auto& created : timingPools) {
                if (created) vkDestroyQueryPool(device, created, nullptr);
                created = VK_NULL_HANDLE;
            }
            LOG_WARN("GPU timestamp allocation unavailable");
            break;
        }
    }

    void timestamp(VkCommandBuffer command, uint32_t query,
                   VkPipelineStageFlagBits stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT) {
        if (timingPools[currentFrame])
            vkCmdWriteTimestamp(command, stage, timingPools[currentFrame], query);
    }

    void readTimingPool() {
        voxelGiRuntime.gpuTimingAvailable = false;
        if (!timingPools[currentFrame] || !timingSamples[currentFrame]) return;
        std::array<std::array<uint64_t, 2>, 8> values{};
        // The ordinary frame fence has already signaled. Never add WAIT_BIT.
        const auto result = vkGetQueryPoolResults(device, timingPools[currentFrame], 0, 8,
            sizeof(values), values.data(), sizeof(values[0]),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (result != VK_SUCCESS) return;
        for (const auto& v : values) if (!v[1]) return;
        const uint64_t mask = timestampBits >= 64 ? UINT64_MAX : (uint64_t(1) << timestampBits) - 1;
        const auto ms = [&](int first, int last) {
            return double((values[last][0] - values[first][0]) & mask) * timestampPeriod / 1000000.0;
        };
        voxelGiRuntime.gpuTimingAvailable = true;
        voxelGiRuntime.gpuInjectionMs = ms(1,2);
        voxelGiRuntime.gpuScreenMs = ms(3,4);
        voxelGiRuntime.gpuCompositeMs = ms(5,6);
        voxelGiRuntime.gpuFrameMs = ms(0,7);
        voxelGiRuntime.gpuSampleId = timingSamples[currentFrame];
    }

    void createInstance() {
        std::vector<std::string> extensionStorage =
            window.requiredVulkanInstanceExtensions();
        bool enumeratePortability = false;
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
        const bool configureSimulator = supportsInstanceExtension(
            VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);
        if (configureSimulator &&
            std::find(extensionStorage.begin(), extensionStorage.end(),
                      VK_EXT_LAYER_SETTINGS_EXTENSION_NAME) ==
                extensionStorage.end())
            extensionStorage.emplace_back(VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);
#endif
#if defined(__APPLE__)
        enumeratePortability = supportsInstanceExtension(
            VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        if (enumeratePortability &&
            std::find(extensionStorage.begin(), extensionStorage.end(),
                      VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) ==
                extensionStorage.end())
            extensionStorage.emplace_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
#endif
        std::vector<const char*> extensions;
        extensions.reserve(extensionStorage.size());
        for (const std::string& extension : extensionStorage)
            extensions.push_back(extension.c_str());
        VkApplicationInfo application{};
        application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        application.pApplicationName = "MinecraftC Vulkan Basic Renderer";
        application.applicationVersion = VK_MAKE_VERSION(
            MINECRAFTC_VERSION_MAJOR,
            MINECRAFTC_VERSION_MINOR,
            MINECRAFTC_VERSION_PATCH);
        application.pEngineName = "MinecraftC";
        application.engineVersion = VK_MAKE_VERSION(1, 0, 0);
        application.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
#if defined(__APPLE__) && TARGET_OS_SIMULATOR
        const VkBool32 disableArgumentBuffers = VK_FALSE;
        const VkLayerSettingEXT simulatorSetting{
            "MoltenVK",
            "MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS",
            VK_LAYER_SETTING_TYPE_BOOL32_EXT,
            1,
            &disableArgumentBuffers};
        const VkLayerSettingsCreateInfoEXT simulatorSettings{
            VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT,
            nullptr,
            1,
            &simulatorSetting};
        if (configureSimulator) info.pNext = &simulatorSettings;
#endif
#if defined(__APPLE__)
        if (enumeratePortability)
            info.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#else
        (void)enumeratePortability;
#endif
        info.pApplicationInfo = &application;
        info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        require(vkCreateInstance(&info, nullptr, &instance), "vkCreateInstance");
    }

    void pickPhysicalDevice() {
        uint32_t count = 0;
        require(vkEnumeratePhysicalDevices(instance, &count, nullptr),
                "vkEnumeratePhysicalDevices");
        if (count == 0) throw std::runtime_error("No Vulkan physical device is available");
        std::vector<VkPhysicalDevice> devices(count);
        require(vkEnumeratePhysicalDevices(instance, &count, devices.data()),
                "vkEnumeratePhysicalDevices");
        for (VkPhysicalDevice candidate : devices) {
            const QueueFamilies queues = findQueueFamilies(candidate, surface);
            if (!queues.complete() || !supportsSwapchain(candidate)) continue;
            uint32_t formatCount = 0;
            uint32_t modeCount = 0;
            require(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface,
                        &formatCount, nullptr), "vkGetPhysicalDeviceSurfaceFormatsKHR");
            require(vkGetPhysicalDeviceSurfacePresentModesKHR(candidate, surface,
                        &modeCount, nullptr), "vkGetPhysicalDeviceSurfacePresentModesKHR");
            if (formatCount == 0 || modeCount == 0) continue;
            physicalDevice = candidate;
            graphicsFamily = *queues.graphics;
            presentFamily = *queues.present;
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(candidate, &properties);
            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
            timestampBits = families[graphicsFamily].timestampValidBits;
            timestampPeriod = properties.limits.timestampPeriod;
            VkFormatProperties attributeFormat{};
            VkFormatProperties irradianceFormat{};
            vkGetPhysicalDeviceFormatProperties(
                candidate, VK_FORMAT_R8G8B8A8_UNORM, &attributeFormat);
            vkGetPhysicalDeviceFormatProperties(
                candidate, VK_FORMAT_R16G16B16A16_SFLOAT, &irradianceFormat);
            const VkFormatFeatureFlags attributeRequired =
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            const auto supportsVolume = [&](VkFormat format, VkImageUsageFlags usage) {
                VkImageFormatProperties imageProperties{};
                return vkGetPhysicalDeviceImageFormatProperties(candidate, format,
                    VK_IMAGE_TYPE_3D, VK_IMAGE_TILING_OPTIMAL, usage, 0,
                    &imageProperties) == VK_SUCCESS &&
                    imageProperties.maxExtent.width >= 64 &&
                    imageProperties.maxExtent.height >= 64 &&
                    imageProperties.maxExtent.depth >= 64;
            };
            VoxelGiDeviceSupport giSupport;
            giSupport.maximum3dDimension = properties.limits.maxImageDimension3D;
            giSupport.sampledImagesPerStage =
                properties.limits.maxPerStageDescriptorSampledImages;
            giSupport.sampledImagesPerSet =
                properties.limits.maxDescriptorSetSampledImages;
            giSupport.storageImagesPerStage =
                properties.limits.maxPerStageDescriptorStorageImages;
            giSupport.storageImagesPerSet =
                properties.limits.maxDescriptorSetStorageImages;
            giSupport.attributeSampling =
                (attributeFormat.optimalTilingFeatures & attributeRequired) ==
                    attributeRequired && supportsVolume(VK_FORMAT_R8G8B8A8_UNORM,
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            giSupport.irradianceSampling =
                (irradianceFormat.optimalTilingFeatures &
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
            giSupport.irradianceStorage =
                (irradianceFormat.optimalTilingFeatures &
                    VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0 &&
                supportsVolume(VK_FORMAT_R16G16B16A16_SFLOAT,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
            giSupport.storageBuffersPerStage = properties.limits.maxPerStageDescriptorStorageBuffers;
            giSupport.storageBuffersPerSet = properties.limits.maxDescriptorSetStorageBuffers;
            giSupport.maximumStorageBufferRange = properties.limits.maxStorageBufferRange;
            voxelGiRuntime.availability = voxelGiAvailability(giSupport);
            const VkSampleCountFlags counts =
                properties.limits.framebufferColorSampleCounts &
                properties.limits.framebufferDepthSampleCounts;
            maxSampleCount = (counts & VK_SAMPLE_COUNT_4_BIT) ? VK_SAMPLE_COUNT_4_BIT :
                (counts & VK_SAMPLE_COUNT_2_BIT) ? VK_SAMPLE_COUNT_2_BIT :
                VK_SAMPLE_COUNT_1_BIT;
            swapchain.sampleCount = maxSampleCount >= requestedSampleCount
                ? requestedSampleCount : maxSampleCount;
            LOG_INFO("Vulkan device: " << properties.deviceName);
            LOG_INFO("Vulkan MSAA: " << static_cast<uint32_t>(swapchain.sampleCount) << "x");
            return;
        }
        throw std::runtime_error("No Vulkan device supports graphics and presentation");
    }

    void applyVoxelGiConfigChange(const VoxelGiConfig& before,
                                  const VoxelGiConfig& after) {
        const auto change = voxelGiConfigChange(before, after);
        if (change.resetCache) {
            voxelGiCache.reset();
            voxelGiUpdates.clear();
        }
        if (change.resetHistory) ++voxelGiHistoryRevision;
    }

    void configureVisualQuality(VisualQuality quality) {
        if (visualQuality == quality) return;
        const EnhancedVisualConfig previous = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        const VoxelGiConfig previousGi = effectiveVoxelGiConfig();
        const bool glassResize = menuGlass && ((visualQuality == VisualQuality::Low) != (quality == VisualQuality::Low));
        visualQuality = quality;
        const int samples = visualQualityConfig(quality).sceneSamples;
        requestedSampleCount = samples >= 4 ? VK_SAMPLE_COUNT_4_BIT :
            samples >= 2 ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
        const VkSampleCountFlagBits effective = maxSampleCount >= requestedSampleCount
            ? requestedSampleCount : maxSampleCount;
        const EnhancedVisualConfig current = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        const VoxelGiConfig currentGi = effectiveVoxelGiConfig();
        applyVoxelGiConfigChange(previousGi, currentGi);
        const bool resourcesChanged = previous.bloomLevels != current.bloomLevels ||
            previous.screenEffectDivisor != current.screenEffectDivisor ||
            previous.usesScreenSpaceReflections()!=current.usesScreenSpaceReflections() ||
            previousGi.enabled != currentGi.enabled ||
            previousGi.clipmapResolution != currentGi.clipmapResolution ||
            previousGi.clipmapLevels != currentGi.clipmapLevels;
        if (effective == swapchain.sampleCount && !resourcesChanged && !glassResize) return;
        swapchain.sampleCount = effective;
        swapchainDirty = true;
        LOG_INFO("Vulkan visual quality selected " << samples
                 << "x scene MSAA; effective "
                 << static_cast<uint32_t>(swapchain.sampleCount) << "x");
    }

    void configureEnhancedVisuals(bool enabled) {
        if (enhancedVisualSettings.enabled == enabled) return;
        const EnhancedVisualConfig previous = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        const VoxelGiConfig previousGi = effectiveVoxelGiConfig();
        enhancedVisuals = enabled;
        enhancedVisualSettings.enabled = enabled;
        const EnhancedVisualConfig current = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        const VoxelGiConfig currentGi = effectiveVoxelGiConfig();
        applyVoxelGiConfigChange(previousGi, currentGi);
        if (previous.bloomLevels != current.bloomLevels ||
            previous.screenEffectDivisor != current.screenEffectDivisor ||
            previous.usesScreenSpaceReflections()!=current.usesScreenSpaceReflections() ||
            previousGi.enabled != currentGi.enabled)
            swapchainDirty = true;
    }

    void configureEnhancedVisualSettings(const EnhancedVisualSettings& settings) {
        const EnhancedVisualConfig previous = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        const VoxelGiConfig previousGi = effectiveVoxelGiConfig();
        enhancedVisualSettings = settings;
        enhancedVisuals = settings.enabled;
        const EnhancedVisualConfig current = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        const VoxelGiConfig currentGi = effectiveVoxelGiConfig();
        applyVoxelGiConfigChange(previousGi, currentGi);
        if (previous.bloomLevels != current.bloomLevels ||
            previous.screenEffectDivisor != current.screenEffectDivisor ||
            previous.usesScreenSpaceReflections()!=current.usesScreenSpaceReflections() ||
            previousGi.enabled != currentGi.enabled ||
            previousGi.clipmapResolution != currentGi.clipmapResolution ||
            previousGi.clipmapLevels != currentGi.clipmapLevels)
            swapchainDirty = true;
    }

    void beginVoxelGiFrame(const glm::dvec3& camera, uint64_t sceneId) {
        const VoxelGiConfig config = effectiveVoxelGiConfig();
        voxelGiRuntime.requested = config.enabled;
        voxelGiRuntime.active = config.enabled && swapchain.voxelGiEnabled &&
            voxelGiGpu.levelCount > 0 &&
            voxelGiRuntime.availability == VoxelGiAvailability::Available;
        if (!voxelGiRuntime.active) {
            voxelGiRuntime.cpuCacheMs = voxelGiRuntime.cpuCoarseMs = 0;
            voxelGiRuntime.coarseVoxels = voxelGiRuntime.pendingCoarseChunks = 0;
            return;
        }
        if (sceneId != voxelGiLastSceneId ||
            glm::distance(camera, voxelGiLastCamera) > 12.0) {
            voxelGiHistoryValid = false;
            std::fill(swapchain.voxelGiHistoryInitialized.begin(),
                      swapchain.voxelGiHistoryInitialized.end(), false);
        }
        voxelGiLastSceneId = sceneId;
        voxelGiLastCamera = camera;
        voxelGiCache.configure(config);
        voxelGiCacheStart = RuntimeClock{}.now();
        voxelGiCache.beginFrame(camera, sceneId);
    }

    void submitVoxelGiChunk(const Chunk& chunk) {
        if (voxelGiRuntime.active) voxelGiCache.submit(chunk);
    }

    void endVoxelGiFrame() {
        if (!voxelGiRuntime.active) {
            voxelGiUpdates.clear();
            return;
        }
        const auto coarseStart = RuntimeClock{}.now();
        voxelGiCache.endFrame();
        const auto coarseEnd = RuntimeClock{}.now();
        voxelGiRuntime.cpuCoarseMs = RuntimeClock::seconds(
            RuntimeClock::elapsed(coarseStart, coarseEnd)) * 1000.0;
        voxelGiRuntime.cpuCacheMs = RuntimeClock::seconds(
            RuntimeClock::elapsed(voxelGiCacheStart, coarseStart)) * 1000.0;
        voxelGiRuntime.pendingCoarseChunks = voxelGiCache.pendingCoarseChunks();
        voxelGiRuntime.coarseVoxels = voxelGiCache.coarseVoxelsBuilt();
        if (voxelGiSourceRevision != voxelGiCache.contentRevision()) {
            voxelGiContentUpdating = true;
            voxelGiSourceRevision = voxelGiCache.contentRevision();
        }
        const VoxelGiConfig& config = voxelGiCache.config();
        voxelGiUpdates = voxelGiCache.takeUpdates(config.updateSlicesPerFrame);
        voxelGiRuntime.cpuCacheMs += RuntimeClock::seconds(
            RuntimeClock::elapsed(coarseEnd, RuntimeClock{}.now())) * 1000.0;
        voxelGiRuntime.pendingSlices = voxelGiCache.pendingSlices();
        voxelGiRuntime.sourceChunks = voxelGiCache.cachedChunks();
        // Source edits can take several bounded frames to reach every plane.
        // Each intermediate lighting result must reject the previous revision.
        if (voxelGiContentUpdating) {
            ++voxelGiHistoryRevision;
            voxelGiContentUpdating = voxelGiRuntime.pendingSlices > 0 ||
                voxelGiRuntime.pendingCoarseChunks > 0;
        }
    }

    void createDevice() {
        const std::set<uint32_t> uniqueFamilies{graphicsFamily, presentFamily};
        constexpr float priority = 1.0f;
        std::vector<VkDeviceQueueCreateInfo> queues;
        for (uint32_t family : uniqueFamilies) {
            VkDeviceQueueCreateInfo queue{};
            queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queue.queueFamilyIndex = family;
            queue.queueCount = 1;
            queue.pQueuePriorities = &priority;
            queues.push_back(queue);
        }
        std::vector<const char*> extensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
#if defined(__APPLE__)
        constexpr const char* portabilitySubset = "VK_KHR_portability_subset";
        if (supportsDeviceExtension(
                physicalDevice, portabilitySubset))
            extensions.push_back(portabilitySubset);
#endif
        VkPhysicalDeviceFeatures supported{}, enabled{};
        vkGetPhysicalDeviceFeatures(physicalDevice, &supported);
        independentBlend = supported.independentBlend == VK_TRUE;
        enabled.independentBlend = supported.independentBlend;
        VkDeviceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.queueCreateInfoCount = static_cast<uint32_t>(queues.size());
        info.pQueueCreateInfos = queues.data();
        info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        info.pEnabledFeatures = &enabled;
        require(vkCreateDevice(physicalDevice, &info, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, graphicsFamily, 0, &graphicsQueue);
        vkGetDeviceQueue(device, presentFamily, 0, &presentQueue);
    }

    void createAllocator() {
        VmaVulkanFunctions functions{};
        functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
        VmaAllocatorCreateInfo info{};
        info.instance = instance;
        info.physicalDevice = physicalDevice;
        info.device = device;
        info.vulkanApiVersion = VK_API_VERSION_1_0;
        info.pVulkanFunctions = &functions;
        require(vmaCreateAllocator(&info, &allocator), "vmaCreateAllocator");
    }

    void createCommandPool() {
        VkCommandPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT |
                     VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        info.queueFamilyIndex = graphicsFamily;
        require(vkCreateCommandPool(device, &info, nullptr, &commandPool),
                "vkCreateCommandPool");
    }

    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                        VmaMemoryUsage memoryUsage, VmaAllocationCreateFlags flags = 0) {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = size;
        bufferInfo.usage = usage;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo allocationInfo{};
        allocationInfo.usage = memoryUsage;
        allocationInfo.flags = flags;
        VmaAllocationInfo resultInfo{};
        Buffer result;
        require(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
                                &result.handle, &result.allocation, &resultInfo),
                "vmaCreateBuffer");
        result.mapped = resultInfo.pMappedData;
        return result;
    }

    void destroyBuffer(Buffer& buffer) {
        if (buffer.handle) {
            pendingBufferUploads.erase(std::remove_if(
                pendingBufferUploads.begin(), pendingBufferUploads.end(),
                [&](const PendingBufferUpload& upload) {
                    return upload.destination == buffer.handle;
                }), pendingBufferUploads.end());
        }
        if (buffer.handle) vmaDestroyBuffer(allocator, buffer.handle, buffer.allocation);
        buffer = {};
    }

    VkShaderModule loadVoxelGiShader(const std::string& name) {
        const std::vector<uint8_t> bytes = AssetStore(assetRoot).readBinary(
            "shaders/vulkan/" + name);
        if (bytes.empty() || bytes.size() % sizeof(uint32_t) != 0)
            throw std::runtime_error("Invalid voxel GI SPIR-V: " + name);
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = bytes.size();
        info.pCode = reinterpret_cast<const uint32_t*>(bytes.data());
        VkShaderModule module = VK_NULL_HANDLE;
        require(vkCreateShaderModule(device, &info, nullptr, &module),
                "vkCreateShaderModule(voxel GI)");
        return module;
    }

    VoxelGiImage createVoxelGiImage(VkFormat format, uint32_t resolution,
                                    VkImageUsageFlags usage) {
        VoxelGiImage result;
        VkImageCreateInfo image{};
        image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image.imageType = VK_IMAGE_TYPE_3D;
        image.extent = {resolution, resolution, resolution};
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.format = format;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        image.usage = usage;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        require(vmaCreateImage(allocator, &image, &allocation, &result.image,
                               &result.allocation, nullptr),
                "vmaCreateImage(voxel GI)");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = result.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_3D;
        view.format = format;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        const VkResult viewResult = vkCreateImageView(device, &view, nullptr, &result.view);
        if (viewResult != VK_SUCCESS) {
            vmaDestroyImage(allocator, result.image, result.allocation);
            require(viewResult, "vkCreateImageView(voxel GI)");
        }
        return result;
    }

    void destroyVoxelGiImage(VoxelGiImage& image) {
        pendingImageUploads.erase(std::remove_if(
            pendingImageUploads.begin(), pendingImageUploads.end(),
            [&](const PendingImageUpload& upload) {
                return upload.destination == image.image;
            }), pendingImageUploads.end());
        if (image.view) vkDestroyImageView(device, image.view, nullptr);
        if (image.image)
            vmaDestroyImage(allocator, image.image, image.allocation);
        image = {};
    }

    void destroyVoxelGiResources() {
        if (!device || !allocator) return;
        for (VoxelGiGpuLevel& level : voxelGiGpu.levels) {
            if (level.computeSet && descriptors.descriptorPool)
                vkFreeDescriptorSets(device, descriptors.descriptorPool, 1,
                                     &level.computeSet);
            level.computeSet = VK_NULL_HANDLE;
            destroyBuffer(level.auxiliary);
            level.auxiliaryBytes.clear();
            destroyVoxelGiImage(level.irradiance);
            destroyVoxelGiImage(level.lightValidity);
            destroyVoxelGiImage(level.albedoOpacity);
            level.albedoBytes.clear();
            level.lightBytes.clear();
            level.dirty.clear();
        }
        for (Buffer& uniform : voxelGiGpu.uniforms) destroyBuffer(uniform);
        if (voxelGiGpu.computePipeline)
            vkDestroyPipeline(device, voxelGiGpu.computePipeline, nullptr);
        if (voxelGiGpu.computePipelineLayout)
            vkDestroyPipelineLayout(device, voxelGiGpu.computePipelineLayout, nullptr);
        if (voxelGiGpu.sampler)
            vkDestroySampler(device, voxelGiGpu.sampler, nullptr);
        voxelGiGpu = {};
        voxelGiRuntime.validVoxelFraction = 0.0f;
        voxelGiRuntime.pendingSlices = 0;
        voxelGiRuntime.sourceChunks = 0;
        voxelGiRuntime.pendingCoarseChunks = 0;
        voxelGiHistoryValid = false;
    }

    void ensureVoxelGiResources(const VoxelGiConfig& config) {
        if (!config.enabled ||
            voxelGiRuntime.availability != VoxelGiAvailability::Available) {
            if (voxelGiGpu.levelCount > 0) destroyVoxelGiResources();
            voxelGiRuntime.active = false;
            return;
        }
        if (voxelGiGpu.resolution == config.clipmapResolution &&
            voxelGiGpu.levelCount == config.clipmapLevels) {
            voxelGiRuntime.active = true;
            return;
        }
        if (voxelGiGpu.levelCount > 0) destroyVoxelGiResources();
        try {
            voxelGiGpu.resolution = config.clipmapResolution;
            voxelGiGpu.levelCount = config.clipmapLevels;
            VkSamplerCreateInfo sampler{};
            sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            // GI uses validity-aware texelFetch filtering, with no filtered
            // format or blit capability requirement and no toroidal mip seams.
            sampler.magFilter = VK_FILTER_NEAREST;
            sampler.minFilter = VK_FILTER_NEAREST;
            sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            sampler.maxLod = 0.0f;
            require(vkCreateSampler(device, &sampler, nullptr,
                                    &voxelGiGpu.sampler),
                    "vkCreateSampler(voxel GI)");
            for (Buffer& uniform : voxelGiGpu.uniforms)
                uniform = createBuffer(sizeof(VoxelGiScreenUniforms),
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                        VMA_ALLOCATION_CREATE_MAPPED_BIT);
            VkPushConstantRange push{};
            push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            push.size = sizeof(VoxelGiInjectConstants);
            VkPipelineLayoutCreateInfo layout{};
            layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            layout.setLayoutCount = 1;
            layout.pSetLayouts = &descriptors.voxelGiComputeDescriptorSetLayout;
            layout.pushConstantRangeCount = 1;
            layout.pPushConstantRanges = &push;
            require(vkCreatePipelineLayout(device, &layout, nullptr,
                        &voxelGiGpu.computePipelineLayout),
                    "vkCreatePipelineLayout(voxel GI)");
            VkShaderModule shader = loadVoxelGiShader("voxel_gi_inject.comp.spv");
            VkComputePipelineCreateInfo pipeline{};
            pipeline.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
            pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main", nullptr};
            pipeline.layout = voxelGiGpu.computePipelineLayout;
            const VkResult pipelineResult = vkCreateComputePipelines(
                device, VK_NULL_HANDLE, 1, &pipeline, nullptr,
                &voxelGiGpu.computePipeline);
            vkDestroyShaderModule(device, shader, nullptr);
            require(pipelineResult, "vkCreateComputePipelines(voxel GI)");
            const size_t voxelCount = static_cast<size_t>(
                config.clipmapResolution) * config.clipmapResolution *
                config.clipmapResolution;
            for (int index = 0; index < config.clipmapLevels; ++index) {
                VoxelGiGpuLevel& level = voxelGiGpu.levels[
                    static_cast<size_t>(index)];
                level.albedoOpacity = createVoxelGiImage(
                    VK_FORMAT_R8G8B8A8_UNORM, config.clipmapResolution,
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                level.lightValidity = createVoxelGiImage(
                    VK_FORMAT_R8G8B8A8_UNORM, config.clipmapResolution,
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                level.irradiance = createVoxelGiImage(
                    VK_FORMAT_R16G16B16A16_SFLOAT, config.clipmapResolution,
                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                level.auxiliary = createBuffer(voxelCount * sizeof(VoxelGiAux),
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
                level.auxiliaryBytes.assign(voxelCount * sizeof(VoxelGiAux),0);
                voxelGiGpu.auxiliaryInfos[static_cast<size_t>(index)] =
                    {level.auxiliary.handle,0,voxelCount * sizeof(VoxelGiAux)};
                level.albedoBytes.assign(voxelCount * 4, 0);
                level.lightBytes.assign(voxelCount * 4, 0);
                voxelGiGpu.irradianceViews[static_cast<size_t>(index)] =
                    level.irradiance.view;
                VkDescriptorSetAllocateInfo allocate{};
                allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                allocate.descriptorPool = descriptors.descriptorPool;
                allocate.descriptorSetCount = 1;
                allocate.pSetLayouts = &descriptors.voxelGiComputeDescriptorSetLayout;
                require(vkAllocateDescriptorSets(device, &allocate,
                                                  &level.computeSet),
                        "vkAllocateDescriptorSets(voxel GI)");
                std::array<VkDescriptorImageInfo, 3> images{{
                    {voxelGiGpu.sampler, level.albedoOpacity.view,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                    {voxelGiGpu.sampler, level.lightValidity.view,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                    {VK_NULL_HANDLE, level.irradiance.view,
                     VK_IMAGE_LAYOUT_GENERAL}}};
                std::array<VkWriteDescriptorSet, 4> writes{};
                for (uint32_t binding = 0; binding < 3; ++binding) {
                    writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[binding].dstSet = level.computeSet;
                    writes[binding].dstBinding = binding;
                    writes[binding].descriptorCount = 1;
                    writes[binding].descriptorType = binding == 2
                        ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                        : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    writes[binding].pImageInfo = &images[binding];
                }
                writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[3].dstSet = level.computeSet; writes[3].dstBinding = 3;
                writes[3].descriptorCount = 1; writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[3].pBufferInfo = &voxelGiGpu.auxiliaryInfos[static_cast<size_t>(index)];
                vkUpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
            }
            for (int index = config.clipmapLevels; index < 4; ++index) {
                voxelGiGpu.auxiliaryInfos[static_cast<size_t>(index)] =
                    voxelGiGpu.auxiliaryInfos[static_cast<size_t>(config.clipmapLevels-1)];
                voxelGiGpu.irradianceViews[static_cast<size_t>(index)] =
                    voxelGiGpu.irradianceViews[static_cast<size_t>(
                        config.clipmapLevels - 1)];
            }
            voxelGiCache.reset();
            voxelGiUpdates.clear();
            voxelGiHistoryValid = false;
            voxelGiRuntime.active = true;
            LOG_INFO("Voxel GI allocated " << config.clipmapResolution << "^3 x "
                     << config.clipmapLevels << " clipmaps");
        } catch (const std::exception& error) {
            LOG_WARN("Voxel GI allocation failed; continuing without GI: "
                     << error.what());
            destroyVoxelGiResources();
            voxelGiRuntime.availability = VoxelGiAvailability::AllocationFailed;
            voxelGiRetryAt = RuntimeClock{}.now();
            voxelGiRuntime.active = false;
        }
    }

    template<typename T>
    Buffer uploadDeviceBuffer(const std::vector<T>& data, VkBufferUsageFlags usage) {
        const VkDeviceSize size = data.size() * sizeof(T);
        Buffer target = createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
        PendingBufferUpload upload;
        upload.destination = target.handle;
        upload.bytes.resize(static_cast<size_t>(size));
        std::memcpy(upload.bytes.data(), data.data(), static_cast<size_t>(size));
        pendingBufferUploads.push_back(std::move(upload));
        return target;
    }

    GpuMesh createGeometry(const MeshData& data) {
        GpuMesh result;
        result.vertex = data.layout == MeshVertexLayout::Chunk
            ? uploadDeviceBuffer(data.chunkVertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)
            : uploadDeviceBuffer(data.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        try {
            result.index = uploadDeviceBuffer(
            data.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        } catch (...) {
            destroyBuffer(result.vertex);
            throw;
        }
        result.indexCount = static_cast<uint32_t>(data.indices.size());
        result.layout = data.layout;
        return result;
    }

    static std::optional<VkDeviceSize> allocateRange(
        std::vector<FreeRange>& ranges, VkDeviceSize size) {
        for (size_t index = 0; index < ranges.size(); ++index) {
            if (ranges[index].size < size) continue;
            const VkDeviceSize offset = ranges[index].offset;
            ranges[index].offset += size;
            ranges[index].size -= size;
            if (ranges[index].size == 0) ranges.erase(ranges.begin() + index);
            return offset;
        }
        return std::nullopt;
    }

    static void releaseRange(std::vector<FreeRange>& ranges,
                             VkDeviceSize offset, VkDeviceSize size) {
        if (size == 0) return;
        ranges.push_back({offset, size});
        std::sort(ranges.begin(), ranges.end(),
            [](const FreeRange& a, const FreeRange& b) {
                return a.offset < b.offset;
            });
        size_t output = 0;
        for (const FreeRange& range : ranges) {
            if (output > 0 &&
                ranges[output - 1].offset + ranges[output - 1].size == range.offset) {
                ranges[output - 1].size += range.size;
            } else {
                ranges[output++] = range;
            }
        }
        ranges.resize(output);
    }

    uint32_t createChunkArenaPage(VkDeviceSize vertexBytes,
                                  VkDeviceSize indexBytes) {
        constexpr VkDeviceSize INITIAL_VERTEX_BYTES = 8u * 1024u * 1024u;
        constexpr VkDeviceSize INITIAL_INDEX_BYTES = 2u * 1024u * 1024u;
        ChunkArenaPage page;
        page.vertexCapacity = std::max(INITIAL_VERTEX_BYTES, vertexBytes);
        page.indexCapacity = std::max(INITIAL_INDEX_BYTES, indexBytes);
        page.vertex = createBuffer(page.vertexCapacity,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
        try {
            page.index = createBuffer(page.indexCapacity,
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
        } catch (...) {
            destroyBuffer(page.vertex);
            throw;
        }
        page.freeVertices.push_back({0, page.vertexCapacity});
        page.freeIndices.push_back({0, page.indexCapacity});
        LOG_INFO("Vulkan Chunk arena page: " << page.vertexCapacity
                 << " vertex bytes, " << page.indexCapacity << " index bytes");
        chunkArenaPages.push_back(std::move(page));
        return static_cast<uint32_t>(chunkArenaPages.size() - 1);
    }

    GpuMesh createChunkGeometry(const ChunkMesh& mesh) {
        GpuMesh result;
        result.vertexBytes = mesh.vertices.size() * sizeof(MeshVertex);
        result.indexBytes = mesh.indices.size() * sizeof(uint32_t);
        std::optional<VkDeviceSize> vertexOffset;
        std::optional<VkDeviceSize> indexOffset;
        for (uint32_t pageIndex = 0; pageIndex < chunkArenaPages.size(); ++pageIndex) {
            ChunkArenaPage& page = chunkArenaPages[pageIndex];
            vertexOffset = allocateRange(page.freeVertices, result.vertexBytes);
            if (!vertexOffset) continue;
            indexOffset = allocateRange(page.freeIndices, result.indexBytes);
            if (indexOffset) {
                result.arenaPage = pageIndex;
                break;
            }
            releaseRange(page.freeVertices, *vertexOffset, result.vertexBytes);
            vertexOffset.reset();
        }
        if (result.arenaPage == std::numeric_limits<uint32_t>::max()) {
            result.arenaPage = createChunkArenaPage(
                result.vertexBytes, result.indexBytes);
            ChunkArenaPage& page = chunkArenaPages[result.arenaPage];
            vertexOffset = allocateRange(page.freeVertices, result.vertexBytes);
            indexOffset = allocateRange(page.freeIndices, result.indexBytes);
        }
        if (!vertexOffset || !indexOffset)
            throw std::runtime_error("Vulkan Chunk arena allocation failed");
        result.vertexOffset = *vertexOffset;
        result.indexOffset = *indexOffset;
        ChunkArenaPage& page = chunkArenaPages[result.arenaPage];
        try {
            PendingBufferUpload vertices;
            vertices.destination = page.vertex.handle;
            vertices.destinationOffset = result.vertexOffset;
            vertices.bytes.resize(static_cast<size_t>(result.vertexBytes));
            std::memcpy(vertices.bytes.data(), mesh.vertices.data(), vertices.bytes.size());
            pendingBufferUploads.push_back(std::move(vertices));
            PendingBufferUpload indices;
            indices.destination = page.index.handle;
            indices.destinationOffset = result.indexOffset;
            indices.bytes.resize(static_cast<size_t>(result.indexBytes));
            if (result.vertexOffset % sizeof(MeshVertex) != 0)
                throw std::runtime_error("Vulkan Chunk vertex arena is misaligned");
            const VkDeviceSize vertexBase64 = result.vertexOffset / sizeof(MeshVertex);
            if (vertexBase64 > static_cast<VkDeviceSize>(
                    std::numeric_limits<int32_t>::max()))
                throw std::overflow_error("Vulkan Chunk vertex base exceeds int32_t");
            std::memcpy(indices.bytes.data(), mesh.indices.data(),
                        indices.bytes.size());
            pendingBufferUploads.push_back(std::move(indices));
        } catch (...) {
            destroyGpuMesh(result);
            throw;
        }
        result.indexCount = static_cast<uint32_t>(mesh.indices.size());
        result.layout = MeshVertexLayout::Chunk;
        return result;
    }

    void destroyGpuMesh(GpuMesh& mesh) {
        if (mesh.arenaPage != std::numeric_limits<uint32_t>::max()) {
            ChunkArenaPage& page = chunkArenaPages.at(mesh.arenaPage);
            pendingBufferUploads.erase(std::remove_if(
                pendingBufferUploads.begin(), pendingBufferUploads.end(),
                [&](const PendingBufferUpload& upload) {
                    return (upload.destination == page.vertex.handle &&
                            upload.destinationOffset == mesh.vertexOffset) ||
                           (upload.destination == page.index.handle &&
                            upload.destinationOffset == mesh.indexOffset);
                }), pendingBufferUploads.end());
            releaseRange(page.freeVertices, mesh.vertexOffset, mesh.vertexBytes);
            releaseRange(page.freeIndices, mesh.indexOffset, mesh.indexBytes);
        } else {
            destroyBuffer(mesh.index);
            destroyBuffer(mesh.vertex);
        }
        mesh = {};
    }

    GpuTexture createTextureResource(const TextureData& data,
                                     const TextureSamplerDesc& samplerDesc) {
        GpuTexture result;
        VkDeviceSize byteCount = data.pixels.size();
        for (const auto& mip : data.mipLevels) byteCount += mip.pixels.size();
        try {
            VkImageCreateInfo imageInfo{};
            imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            imageInfo.extent = {data.width, data.height, 1};
            imageInfo.mipLevels = static_cast<uint32_t>(data.mipLevels.size() + 1);
            imageInfo.arrayLayers = 1;
            const VkFormat textureFormat = data.format == TextureFormat::Rgba8Srgb
                ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
            imageInfo.format = textureFormat;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT;
            imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            VmaAllocationCreateInfo allocationInfo{};
            allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            require(vmaCreateImage(allocator, &imageInfo, &allocationInfo,
                                   &result.image, &result.allocation, nullptr),
                    "vmaCreateImage");
            PendingImageUpload upload;
            upload.destination = result.image;
            upload.mipLevels = imageInfo.mipLevels;
            upload.bytes.resize(static_cast<size_t>(byteCount));
            std::memcpy(upload.bytes.data(), data.pixels.data(), data.pixels.size());
            size_t mappedOffset = data.pixels.size();
            for (const auto& mip : data.mipLevels) {
                std::memcpy(upload.bytes.data() + mappedOffset,
                            mip.pixels.data(), mip.pixels.size());
                mappedOffset += mip.pixels.size();
            }
            upload.regions.resize(imageInfo.mipLevels);
            VkDeviceSize offset = 0;
            for (uint32_t level = 0; level < imageInfo.mipLevels; ++level) {
                const uint32_t width = level == 0 ? data.width
                    : data.mipLevels[level - 1].width;
                const uint32_t height = level == 0 ? data.height
                    : data.mipLevels[level - 1].height;
                auto& copy = upload.regions[level];
                copy.bufferOffset = offset;
                copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                copy.imageSubresource.mipLevel = level;
                copy.imageSubresource.layerCount = 1;
                copy.imageExtent = {width, height, 1};
                offset += static_cast<VkDeviceSize>(width) * height * 4u;
            }
            pendingImageUploads.push_back(std::move(upload));
        } catch (...) {
            if (result.image)
                vmaDestroyImage(allocator, result.image, result.allocation);
            throw;
        }

        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = result.image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = data.format == TextureFormat::Rgba8Srgb
            ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = static_cast<uint32_t>(data.mipLevels.size() + 1);
        viewInfo.subresourceRange.layerCount = 1;
        require(vkCreateImageView(device, &viewInfo, nullptr, &result.view),
                "vkCreateImageView");

        VkSamplerCreateInfo samplerInfo{};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = samplerDesc.magFilter == TextureFilter::Nearest
            ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        samplerInfo.minFilter = (samplerDesc.minFilter == TextureFilter::Linear || samplerDesc.minFilter == TextureFilter::LinearMipmapNearest || samplerDesc.minFilter == TextureFilter::LinearMipmapLinear)
            ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = (samplerDesc.minFilter == TextureFilter::NearestMipmapLinear || samplerDesc.minFilter == TextureFilter::LinearMipmapLinear)
            ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerDesc.addressU == TextureAddressMode::Repeat
            ? VK_SAMPLER_ADDRESS_MODE_REPEAT : samplerDesc.addressU == TextureAddressMode::MirroredRepeat ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = samplerDesc.addressV == TextureAddressMode::Repeat
            ? VK_SAMPLER_ADDRESS_MODE_REPEAT : samplerDesc.addressV == TextureAddressMode::MirroredRepeat ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        samplerInfo.maxAnisotropy = 1.0f;
        samplerInfo.maxLod = static_cast<float>(data.mipLevels.size());
        require(vkCreateSampler(device, &samplerInfo, nullptr, &result.sampler),
                "vkCreateSampler");
        LOG_INFO("Vulkan texture queued (" << data.width << "x"
                 << data.height << (data.format == TextureFormat::Rgba8Srgb
                    ? " sRGB, " : " linear, ") << data.mipLevels.size() + 1
                 << " mip levels)");
        return result;
    }

    void createDescriptorLayout() {
        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        for (uint32_t binding = 0; binding < bindings.size(); ++binding) {
            bindings[binding].binding = binding;
            bindings[binding].descriptorType = binding == 3 ?
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[binding].descriptorCount = 1;
            bindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = bindings.size();
        info.pBindings = bindings.data();
        require(vkCreateDescriptorSetLayout(device, &info, nullptr, &descriptors.descriptorSetLayout),
                "vkCreateDescriptorSetLayout");

        VkDescriptorSetLayoutBinding skyBinding{};
        skyBinding.binding = 0;
        skyBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        skyBinding.descriptorCount = 1;
        skyBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        info.bindingCount = 1;
        info.pBindings = &skyBinding;
        require(vkCreateDescriptorSetLayout(
                    device, &info, nullptr, &descriptors.skyDescriptorSetLayout),
                "vkCreateDescriptorSetLayout");

        std::array<VkDescriptorSetLayoutBinding,3> chunkBindings{};
        chunkBindings[0]=skyBinding;
        chunkBindings[0].stageFlags=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
        chunkBindings[1].binding=1;
        chunkBindings[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        chunkBindings[1].descriptorCount=1;
        chunkBindings[1].stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
        chunkBindings[2]=chunkBindings[1];
        chunkBindings[2].binding=2;
        info.bindingCount = chunkBindings.size();
        info.pBindings = chunkBindings.data();
        require(vkCreateDescriptorSetLayout(
                    device, &info, nullptr, &descriptors.chunkDescriptorSetLayout),
                "vkCreateDescriptorSetLayout");

        std::array<VkDescriptorSetLayoutBinding,3> modelBindings{};
        for(uint32_t i=0;i<3;++i) modelBindings[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
            static_cast<VkShaderStageFlags>(i==2 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT),nullptr};
        info.bindingCount=modelBindings.size(); info.pBindings=modelBindings.data();
        require(vkCreateDescriptorSetLayout(device,&info,nullptr,&descriptors.modelUniformDescriptorSetLayout),
                "vkCreateDescriptorSetLayout(model)");

        std::array<VkDescriptorSetLayoutBinding,8> postBindings{};
        for (uint32_t binding = 0; binding < postBindings.size(); ++binding) {
            postBindings[binding].binding = binding;
            postBindings[binding].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            postBindings[binding].descriptorCount = 1;
            postBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        info.bindingCount = postBindings.size();
        info.pBindings = postBindings.data();
        require(vkCreateDescriptorSetLayout(
                    device, &info, nullptr, &descriptors.postDescriptorSetLayout),
                "vkCreateDescriptorSetLayout(post)");
        info.bindingCount = 1;
        info.pBindings = postBindings.data();
        require(vkCreateDescriptorSetLayout(
                    device, &info, nullptr, &descriptors.bloomDescriptorSetLayout),
                "vkCreateDescriptorSetLayout(bloom)");
        VkDescriptorSetLayoutBinding screenEffectBinding = postBindings[5];
        screenEffectBinding.binding = 0;
        info.bindingCount = 1;
        info.pBindings = &screenEffectBinding;
        require(vkCreateDescriptorSetLayout(
                    device, &info, nullptr,
                    &descriptors.screenEffectDescriptorSetLayout),
                "vkCreateDescriptorSetLayout(screen effect)");
        std::array<VkDescriptorSetLayoutBinding, 13> giScreenBindings{};
        for (uint32_t binding = 0; binding < 8; ++binding) {
            giScreenBindings[binding].binding = binding;
            giScreenBindings[binding].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            giScreenBindings[binding].descriptorCount = 1;
            giScreenBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        giScreenBindings[8].binding = 10;
        giScreenBindings[8].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        giScreenBindings[8].descriptorCount = 1;
        giScreenBindings[8].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        for (uint32_t i = 0; i < 4; ++i)
            giScreenBindings[9+i] = {11+i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                                     VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        info.bindingCount = giScreenBindings.size();
        info.pBindings = giScreenBindings.data();
        require(vkCreateDescriptorSetLayout(device, &info, nullptr,
                    &descriptors.screenEffectGiDescriptorSetLayout),
                "vkCreateDescriptorSetLayout(voxel GI screen effect)");
        std::array<VkDescriptorSetLayoutBinding, 4> giComputeBindings{};
        for (uint32_t binding = 0; binding < 2; ++binding) {
            giComputeBindings[binding].binding = binding;
            giComputeBindings[binding].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            giComputeBindings[binding].descriptorCount = 1;
            giComputeBindings[binding].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        giComputeBindings[2].binding = 2;
        giComputeBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        giComputeBindings[2].descriptorCount = 1;
        giComputeBindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        giComputeBindings[3] = {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                                VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        info.bindingCount = giComputeBindings.size();
        info.pBindings = giComputeBindings.data();
        require(vkCreateDescriptorSetLayout(device, &info, nullptr,
                    &descriptors.voxelGiComputeDescriptorSetLayout),
                "vkCreateDescriptorSetLayout(voxel GI injection)");
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physicalDevice, &properties);

    }

    void createDescriptorPool() {
        const std::array<VkDescriptorPoolSize, 5> poolSizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 12288},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             static_cast<uint32_t>(FRAMES_IN_FLIGHT * 2 + 32)},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
             static_cast<uint32_t>(FRAMES_IN_FLIGHT)},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,4352}}};
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        poolInfo.maxSets = 4096 + static_cast<uint32_t>(FRAMES_IN_FLIGHT * 3);
        poolInfo.poolSizeCount = poolSizes.size();
        poolInfo.pPoolSizes = poolSizes.data();
        require(vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptors.descriptorPool),
                "vkCreateDescriptorPool");
        // An empty sequence view for UI/model/particle materials using this layout.
        identitySequences = createBuffer(272, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VMA_MEMORY_USAGE_AUTO, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
        std::memset(identitySequences.mapped, 0, 272);
        require(vmaFlushAllocation(allocator, identitySequences.allocation, 0, 272), "flush identity sequences");
    }

    void createShadowImage(ShadowQuality quality, int actorSize=1) {
        const ShadowConfig config=shadowConfig(quality);
        allocateShadow(shadow,quality,config.resolution,config.cascadeCount,false);
        if(actorSize!=actorResolution) {
            allocateShadow(actorMap,quality,actorSize,1,true);
            actorResolution=actorSize;
        }
    }

    void allocateShadow(vkp::VulkanShadowResources& target, ShadowQuality quality,
                        int resolution, int count, bool actor) {
        const int columns=count==1?1:2;
        const int rows=(count+columns-1)/columns;
        target.destroyImage();target.shadowQuality=quality;
        VkImageCreateInfo image{};image.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image.imageType=VK_IMAGE_TYPE_2D;image.format=target.shadowFormat;
        image.extent={static_cast<uint32_t>(resolution*columns),
                      static_cast<uint32_t>(resolution*rows),1};
        image.mipLevels=1;image.arrayLayers=1;image.samples=VK_SAMPLE_COUNT_1_BIT;
        image.tiling=VK_IMAGE_TILING_OPTIMAL;image.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|
            VK_IMAGE_USAGE_SAMPLED_BIT;image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo allocation{};allocation.usage=VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        require(vmaCreateImage(allocator,&image,&allocation,&target.shadowImage,&target.shadowAllocation,nullptr),"vmaCreateImage(shadow)");
        VkImageViewCreateInfo view{};view.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;view.image=target.shadowImage;
        view.viewType=VK_IMAGE_VIEW_TYPE_2D;view.format=target.shadowFormat;
        view.subresourceRange.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;view.subresourceRange.levelCount=1;
        view.subresourceRange.layerCount=1;
        require(vkCreateImageView(device,&view,nullptr,&target.shadowImageView),"vkCreateImageView(shadow)");
        VkSamplerCreateInfo sampler{};sampler.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler.magFilter=VK_FILTER_NEAREST;sampler.minFilter=VK_FILTER_NEAREST;
        sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sampler.maxLod=0.0f;
        require(vkCreateSampler(device,&sampler,nullptr,&target.shadowSampler),"vkCreateSampler(shadow)");
        VkFramebufferCreateInfo framebuffer{};framebuffer.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebuffer.renderPass=shadow.shadowRenderPass;framebuffer.attachmentCount=1;
        framebuffer.pAttachments=&target.shadowImageView;framebuffer.width=image.extent.width;
        framebuffer.height=image.extent.height;framebuffer.layers=1;
        require(vkCreateFramebuffer(device,&framebuffer,nullptr,&target.shadowFramebuffer),"vkCreateFramebuffer(shadow)");
        VkDescriptorImageInfo imageInfo{target.shadowSampler,target.shadowImageView,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        for(auto& frame:chunkBuffers) if(frame.descriptorSet){
            VkWriteDescriptorSet write{};write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;write.dstSet=frame.descriptorSet;
            write.dstBinding=actor?2:1;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo=&imageInfo;vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
    }

    void createSkyResources() {
        for (SkyFrameBuffer& frame : skyBuffers) {
            frame.uniform = createBuffer(
                sizeof(SkyUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VMA_MEMORY_USAGE_AUTO,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
            VkDescriptorSetAllocateInfo allocate{};
            allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            allocate.descriptorPool = descriptors.descriptorPool;
            allocate.descriptorSetCount = 1;
            allocate.pSetLayouts = &descriptors.skyDescriptorSetLayout;
            require(vkAllocateDescriptorSets(device, &allocate, &frame.descriptorSet),
                    "vkAllocateDescriptorSets");
            VkDescriptorBufferInfo bufferInfo{
                frame.uniform.handle, 0, sizeof(SkyUniforms)};
            VkWriteDescriptorSet write{};write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet=frame.descriptorSet;write.dstBinding=0;write.descriptorCount=1;
            write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;write.pBufferInfo=&bufferInfo;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
        for (ChunkFrameBuffer& frame : chunkBuffers) {
            frame.uniform = createBuffer(
                sizeof(ChunkEnvironmentUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VMA_MEMORY_USAGE_AUTO,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
            VkDescriptorSetAllocateInfo allocate{};
            allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            allocate.descriptorPool = descriptors.descriptorPool;
            allocate.descriptorSetCount = 1;
            allocate.pSetLayouts = &descriptors.chunkDescriptorSetLayout;
            require(vkAllocateDescriptorSets(device, &allocate, &frame.descriptorSet),
                    "vkAllocateDescriptorSets");
            VkDescriptorBufferInfo bufferInfo{
                frame.uniform.handle, 0, sizeof(ChunkEnvironmentUniforms)};
            VkDescriptorImageInfo imageInfo{shadow.shadowSampler,shadow.shadowImageView,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            std::array<VkWriteDescriptorSet,3> writes{};
            writes[0].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[0].dstSet=frame.descriptorSet;
            writes[0].dstBinding=0;writes[0].descriptorCount=1;
            writes[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;writes[0].pBufferInfo=&bufferInfo;
            writes[1].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[1].dstSet=frame.descriptorSet;
            writes[1].dstBinding=1;writes[1].descriptorCount=1;
            writes[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[1].pImageInfo=&imageInfo;
            VkDescriptorImageInfo actors{actorMap.shadowSampler,actorMap.shadowImageView,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            writes[2]=writes[1];
            writes[2].dstBinding=2;
            writes[2].pImageInfo=&actors;
            vkUpdateDescriptorSets(device,writes.size(),writes.data(),0,nullptr);
        }
    }

    VkDescriptorSet createMaterialDescriptor(const GpuTexture& texture,
                                             const GpuTexture& normal,
                                             const GpuTexture& properties, bool blockAtlas = false) {
        VkDescriptorSetAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocate.descriptorPool = descriptors.descriptorPool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &descriptors.descriptorSetLayout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        require(vkAllocateDescriptorSets(device, &allocate, &set),
                "vkAllocateDescriptorSets");
        const std::array<const GpuTexture*, 3> textures{
            &texture, &normal, &properties};
        std::array<VkDescriptorImageInfo, 3> imageInfos{};
        std::array<VkWriteDescriptorSet, 3> writes{};
        for (uint32_t binding = 0; binding < writes.size(); ++binding) {
            imageInfos[binding].sampler = textures[binding]->sampler;
            imageInfos[binding].imageView = textures[binding]->view;
            imageInfos[binding].imageLayout =
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[binding].dstSet = set;
            writes[binding].dstBinding = binding;
            writes[binding].descriptorCount = 1;
            writes[binding].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[binding].pImageInfo = &imageInfos[binding];
        }
        vkUpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
        VkDescriptorBufferInfo sequenceInfo{blockAtlas ? materialSequences.handle : identitySequences.handle,
            0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet sequenceWrite{}; sequenceWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sequenceWrite.dstSet = set; sequenceWrite.dstBinding = 3; sequenceWrite.descriptorCount = 1;
        sequenceWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        sequenceWrite.pBufferInfo = &sequenceInfo;
        vkUpdateDescriptorSets(device, 1, &sequenceWrite, 0, nullptr);
        return set;
    }

    void createSwapchain() {
        vkp::VulkanSwapchainBundle::CreateParams params;
        params.device = device;
        params.allocator = allocator;
        params.commandPool = commandPool;
        params.descriptorPool = descriptors.descriptorPool;
        params.physicalDevice = physicalDevice;
        params.surface = surface;
        params.graphicsFamily = graphicsFamily;
        params.presentFamily = presentFamily;
        params.windowWidth = window.width();
        params.windowHeight = window.height();
        params.synchronizePresentation = window.synchronizePresentation();
        if (presentationOnly) {
            swapchain = vkp::VulkanSwapchainBundle::createPresentation(params);
            swapchainDirty = !swapchain.handle;
            return;
        }
        const VoxelGiConfig giConfig = effectiveVoxelGiConfig();
        voxelGiRuntime.requested = giConfig.enabled;
        if (voxelGiRuntime.availability == VoxelGiAvailability::AllocationFailed)
            voxelGiRuntime.availability = VoxelGiAvailability::Available;
        ensureVoxelGiResources(giConfig);
        params.blockLayout = descriptors.descriptorSetLayout;
        params.actorPass=shadow.shadowRenderPass;
        params.chunkFrameLayout = descriptors.chunkDescriptorSetLayout;
        params.skyLayout = descriptors.skyDescriptorSetLayout;
        params.modelLayout = descriptors.modelUniformDescriptorSetLayout;
        params.postLayout = descriptors.postDescriptorSetLayout;
        params.bloomLayout = descriptors.bloomDescriptorSetLayout;
        params.screenEffectLayout = descriptors.screenEffectDescriptorSetLayout;
        params.screenEffectGiLayout =
            descriptors.screenEffectGiDescriptorSetLayout;
        params.voxelGiEnabled = voxelGiRuntime.active;
        params.voxelGiImageViews = voxelGiRuntime.active
            ? &voxelGiGpu.irradianceViews : nullptr;
        params.voxelGiAuxBuffers = voxelGiRuntime.active ? &voxelGiGpu.auxiliaryInfos : nullptr;
        params.voxelGiUniformBuffer = voxelGiRuntime.active
            ? voxelGiGpu.uniforms[0].handle : VK_NULL_HANDLE;
        const EnhancedVisualConfig enhanced = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        params.bloomLevels = enhanced.bloomLevels;
        params.waterDepth=independentBlend&&enhanced.usesScreenSpaceReflections();
        params.screenEffectDivisor = independentBlend ? enhanced.screenEffectDivisor : 0;
        params.requestedSampleCount = requestedSampleCount;
        params.maxSampleCount = maxSampleCount;
        params.shaderRoot = assetRoot / "shaders" / "vulkan";
        try {
            try {
                // Promote the initial swapchain in place, including its per-image
                // semaphores and fences. Ordinary rebuilds start with an empty bundle.
                swapchain = vkp::VulkanSwapchainBundle::create(
                    params, swapchain.handle ? &swapchain : nullptr);
            } catch (const std::exception& e) {
                if(!params.waterDepth)throw;
                LOG_WARN("Retrying without water distance: " << e.what());
                params.waterDepth=false;
                swapchain = vkp::VulkanSwapchainBundle::create(params);
            }
        } catch (const std::exception& error) {
            if (!params.voxelGiEnabled) throw;
            LOG_WARN("Voxel GI swapchain resources failed; retrying without GI: "
                     << error.what());
            destroyVoxelGiResources();
            voxelGiRuntime.availability =
                VoxelGiAvailability::AllocationFailed;
            voxelGiRetryAt = RuntimeClock{}.now();
            voxelGiRuntime.active = false;
            params.voxelGiEnabled = false;
            params.voxelGiImageViews = nullptr;
            params.voxelGiAuxBuffers = nullptr;
            params.voxelGiUniformBuffer = VK_NULL_HANDLE;
            swapchain = vkp::VulkanSwapchainBundle::create(params);
        }
        voxelGiPreviousViewProjection.assign(
            swapchain.images.size(), glm::mat4(1.0f));
        voxelGiPreviousCameraWorld.assign(
            swapchain.images.size(), glm::dvec3(0.0));
        voxelGiPreviousWorldOrigin.assign(
            swapchain.images.size(), glm::dvec3(0.0));
        voxelGiPreviousHistoryRevision.assign(swapchain.images.size(), 0);
        voxelGiPreviousHistoryTime.assign(swapchain.images.size(), 0);
        voxelGiHistoryPhase.assign(swapchain.images.size(), 0);
        voxelGiHistoryValid = false;
        // Restoration can leave the SDL pixel size unchanged, with no resize event.
        swapchainDirty = !swapchain.handle;
    }


    void prepareUiBuffers() {
        size_t vertexCount = 0, indexCount = 0;
        for (const auto& batch : submittedUi) {
            vertexCount += batch.vertices.size();
            indexCount += batch.indices.size();
        }
        if (vertexCount == 0 || indexCount == 0) return;
        UiFrameBuffers& buffers = uiBuffers[currentFrame];
        auto grow = [&](Buffer& buffer, size_t& capacity, size_t required,
                        size_t elementSize, VkBufferUsageFlags usage) {
            if (capacity >= required) return;
            destroyBuffer(buffer);
            capacity = std::max(required, capacity ? capacity * 2 : size_t{4096});
            buffer = createBuffer(capacity * elementSize, usage,
                VMA_MEMORY_USAGE_AUTO,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
        };
        grow(buffers.vertex, buffers.vertexCapacity, vertexCount,
             sizeof(UiMeshVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        grow(buffers.index, buffers.indexCapacity, indexCount,
             sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        auto* vertices = static_cast<UiMeshVertex*>(buffers.vertex.mapped);
        auto* indices = static_cast<uint32_t*>(buffers.index.mapped);
        size_t vertexOffset = 0, indexOffset = 0;
        for (const auto& batch : submittedUi) {
            std::copy(batch.vertices.begin(), batch.vertices.end(),
                      vertices + vertexOffset);
            if (vertexOffset > std::numeric_limits<uint32_t>::max())
                throw std::overflow_error("Vulkan UI vertex base exceeds uint32_t");
            const uint32_t vertexBase = static_cast<uint32_t>(vertexOffset);
            for (size_t index = 0; index < batch.indices.size(); ++index)
                indices[indexOffset + index] = rebaseVulkanIndex(
                    batch.indices[index], vertexBase);
            vertexOffset += batch.vertices.size();
            indexOffset += batch.indices.size();
        }
        require(vmaFlushAllocation(allocator,buffers.vertex.allocation,0,
                    vertexCount*sizeof(UiMeshVertex)),"vmaFlushAllocation");
        require(vmaFlushAllocation(allocator,buffers.index.allocation,0,
                    indexCount*sizeof(uint32_t)),"vmaFlushAllocation");
    }

    VoxelGiInjectConstants voxelGiInjectionConstants() const {
        VoxelGiInjectConstants result;
        result.skyColorDaylight = glm::vec4(postProcess.environment.ambientColor *
            postProcess.environment.ambientIntensity,
                                            postProcess.environment.daylight);
        result.blockColorWeather = glm::vec4(glm::vec3(1.0f, 0.56f, 0.25f),
            std::clamp(postProcess.environment.rainIntensity * 0.6f +
                postProcess.environment.thunderIntensity * 0.4f, 0.0f, 1.0f));
        result.directColorIntensity = glm::vec4(postProcess.environment.directColor,
            postProcess.environment.directIntensity);
        result.lightDirection = glm::vec4(postProcess.environment.lightDirection,0.0f);
        return result;
    }

    void prepareVoxelGiUploads() {
        voxelGiRuntime.uploadedBytes = 0;
        voxelGiRuntime.injectedVoxels = 0;
        if (!voxelGiRuntime.active || voxelGiGpu.levelCount <= 0) return;
        const auto lighting = voxelGiInjectionConstants();
        const auto delta = [](const VoxelGiInjectConstants& a, const VoxelGiInjectConstants& b) {
            float difference = 0;
            for (const auto v : {glm::abs(a.skyColorDaylight-b.skyColorDaylight),
                    glm::abs(a.blockColorWeather-b.blockColorWeather),
                    glm::abs(a.directColorIntensity-b.directColorIntensity),
                    glm::abs(a.lightDirection-b.lightDirection)})
                for (int c = 0; c < 4; ++c) difference = std::max(difference, v[c]);
            return difference;
        };
        bool abrupt = false;
        for (int i = 0; i < voxelGiGpu.levelCount; ++i) {
            const auto& level = voxelGiGpu.levels[size_t(i)];
            abrupt |= !level.lightingInitialized || delta(lighting, level.lighting) > 0.15f;
        }
        voxelGiEnvironmentUpdating = false;
        if (abrupt) {
            for (int i = 0; i < voxelGiGpu.levelCount; ++i) {
                auto& level = voxelGiGpu.levels[size_t(i)];
                level.dirty.markFull(); level.lighting = lighting;
                level.lightingInitialized = true;
            }
            ++voxelGiHistoryRevision;
            voxelGiEnvironmentUpdating = true;
        } else {
            // Merge requests into the latest light, rotating to avoid starving
            // outer levels while time/weather continue to change.
            for (int offset = 0; offset < voxelGiGpu.levelCount; ++offset) {
                const size_t i = (voxelGiRelightCursor + offset) % voxelGiGpu.levelCount;
                auto& level = voxelGiGpu.levels[i];
                if (delta(lighting, level.lighting) <= 0.01f) continue;
                level.dirty.markFull(); level.lighting = lighting;
                voxelGiRelightCursor = (i + 1) % voxelGiGpu.levelCount;
                voxelGiEnvironmentUpdating = true;
                break;
            }
        }
        const int resolution = voxelGiGpu.resolution;
        std::array<VoxelGiDirtyRegions, 4> changed;
        for (const VoxelGiSliceUpdate& update : voxelGiUpdates) {
            if (update.level < 0 || update.level >= voxelGiGpu.levelCount ||
                update.axis < 0 || update.axis > 2 ||
                (!update.voxels.empty() && update.voxels.size() !=
                    static_cast<size_t>(resolution * resolution))) continue;
            VoxelGiGpuLevel& level = voxelGiGpu.levels[static_cast<size_t>(update.level)];
            const int layer = voxelGiPositiveMod(update.layer, resolution);
            const int firstAxis = update.axis == 0 ? 1 : 0;
            const int secondAxis = update.axis == 2 ? 1 : 2;
            for (int v = 0; v < resolution; ++v) {
                for (int u = 0; u < resolution; ++u) {
                    glm::ivec3 cell(0);
                    cell[update.axis] = layer;
                    cell[firstAxis] = u;
                    cell[secondAxis] = v;
                    const size_t index = static_cast<size_t>(
                        cell.x + resolution * (cell.y + resolution * cell.z)) * 4;
                    const VoxelGiPacked voxel = update.voxels.empty() ? VoxelGiPacked{}
                        : update.voxels[static_cast<size_t>(u + v * resolution)];
                    std::memcpy(level.auxiliaryBytes.data() + index/4*sizeof(VoxelGiAux),
                                &voxel.aux,sizeof(VoxelGiAux));
                    level.albedoBytes[index] = voxel.red;
                    level.albedoBytes[index + 1] = voxel.green;
                    level.albedoBytes[index + 2] = voxel.blue;
                    level.albedoBytes[index + 3] = voxel.opacity;
                    level.lightBytes[index] = voxel.skyLight;
                    level.lightBytes[index + 1] = voxel.blockLight;
                    level.lightBytes[index + 2] = voxel.emission;
                    if (level.lightBytes[index + 3]) --level.validVoxels;
                    level.lightBytes[index + 3] = voxel.valid;
                    if (voxel.valid) ++level.validVoxels;
                }
            }
            changed[static_cast<size_t>(update.level)].mark(update.axis, layer);
            level.dirty.mark(update.axis, layer);
        }
        voxelGiCache.recycleUpdates(voxelGiUpdates);
        for (int levelIndex = 0; levelIndex < voxelGiGpu.levelCount; ++levelIndex) {
            VoxelGiGpuLevel& level = voxelGiGpu.levels[
                static_cast<size_t>(levelIndex)];
            auto& changes = changed[static_cast<size_t>(levelIndex)];
            const bool fullUpload = !level.albedoOpacity.initialized ||
                                    !level.lightValidity.initialized;
            if (fullUpload) {
                changes.markFull();
                level.dirty.markFull();
            }
            const auto regions = changes.regions(resolution);
            if (regions.empty()) continue;
            auto queue = [&](VoxelGiImage& image,
                             const std::vector<uint8_t>& source) {
                PendingImageUpload upload;
                upload.destination = image.image;
                upload.oldLayout = image.initialized
                    ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                    : VK_IMAGE_LAYOUT_UNDEFINED;
                upload.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                for (const auto& box : regions) {
                    VkBufferImageCopy region{};
                    region.bufferOffset = upload.bytes.size();
                    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                    region.imageSubresource.layerCount = 1;
                    region.imageOffset = {box.offset.x, box.offset.y, box.offset.z};
                    region.imageExtent = {static_cast<uint32_t>(box.extent.x),
                        static_cast<uint32_t>(box.extent.y), static_cast<uint32_t>(box.extent.z)};
                    packVoxelGiRegion(source, resolution, box, upload.bytes);
                    upload.regions.push_back(region);
                }
                voxelGiRuntime.uploadedBytes += upload.bytes.size();
                pendingImageUploads.push_back(std::move(upload));
                image.initialized = true;
            };
            queue(level.albedoOpacity, level.albedoBytes);
            queue(level.lightValidity, level.lightBytes);
            PendingBufferUpload auxiliary;
            auxiliary.destination = level.auxiliary.handle;
            for (const auto& box : regions)
                for (int z = 0; z < box.extent.z; ++z)
                    for (int y = 0; y < box.extent.y; ++y) {
                        const size_t destination = size_t(box.offset.x + resolution *
                            (box.offset.y+y + resolution*(box.offset.z+z))) * sizeof(VoxelGiAux);
                        const size_t bytes = size_t(box.extent.x)*sizeof(VoxelGiAux);
                        const size_t source = auxiliary.bytes.size();
                        auxiliary.bytes.insert(auxiliary.bytes.end(),
                            level.auxiliaryBytes.begin()+destination,
                            level.auxiliaryBytes.begin()+destination+bytes);
                        if (!auxiliary.regions.empty() &&
                            auxiliary.regions.back().dstOffset+auxiliary.regions.back().size == destination)
                            auxiliary.regions.back().size += bytes;
                        else auxiliary.regions.push_back({source,destination,bytes});
                    }
            voxelGiRuntime.uploadedBytes += auxiliary.bytes.size();
            pendingBufferUploads.push_back(std::move(auxiliary));
        }
        size_t valid = 0;
        for (int level = 0; level < voxelGiGpu.levelCount; ++level)
            valid += voxelGiGpu.levels[static_cast<size_t>(level)].validVoxels;
        voxelGiRuntime.validVoxelFraction = static_cast<float>(valid) /
            static_cast<float>(resolution * resolution * resolution * voxelGiGpu.levelCount);
    }

    void prepareVoxelGiUniform(uint32_t imageIndex) {
        if (!swapchain.voxelGiEnabled || imageIndex >= swapchain.images.size())
            return;
        if (voxelGiPreviousViewProjection.size() != swapchain.images.size()) {
            voxelGiPreviousViewProjection.assign(
                swapchain.images.size(), glm::mat4(1.0f));
            voxelGiPreviousCameraWorld.assign(
                swapchain.images.size(), glm::dvec3(0.0));
            voxelGiPreviousWorldOrigin.assign(
                swapchain.images.size(), glm::dvec3(0.0));
        }
        const glm::mat4 viewProjection = glm::inverse(
            postProcess.inverseViewProjection);
        const glm::mat4 correctedViewProjection =
            clipSpaceCorrection() * viewProjection;
        VoxelGiScreenUniforms uniforms;
        uniforms.inverseViewProjection = glm::inverse(correctedViewProjection);
        uniforms.previousViewProjection =
            voxelGiPreviousViewProjection[imageIndex];
        uniforms.cameraWorld = glm::vec4(
            glm::vec3(postProcess.worldOrigin) + postProcess.cameraPosition, 1.0f);
        uniforms.previousCameraWorld = glm::vec4(
            glm::vec3(voxelGiPreviousCameraWorld[imageIndex]), 1.0f);
        uniforms.currentWorldOrigin = glm::vec4(
            glm::vec3(postProcess.worldOrigin), 0.0f);
        uniforms.previousWorldOrigin = glm::vec4(
            glm::vec3(voxelGiPreviousWorldOrigin[imageIndex]), 0.0f);
        const VoxelGiConfig config = effectiveVoxelGiConfig();
        for (int level = 0; level < config.clipmapLevels; ++level) {
            const VoxelGiLevelMapping mapping = voxelGiCache.levelMapping(level);
            uniforms.minimumCellAndSize[static_cast<size_t>(level)] = glm::vec4(
                mapping.minimumCell, static_cast<float>(mapping.cellSize));
        }
        uniforms.config = {static_cast<float>(config.clipmapResolution),
            static_cast<float>(config.clipmapLevels),
            static_cast<float>(config.coneCount),
            static_cast<float>(config.coneSteps)};
        float rotationDelta = 0.0f;
        for (int column = 0; column < 3; ++column)
            for (int row = 0; row < 3; ++row)
                rotationDelta = std::max(rotationDelta, std::abs(
                    correctedViewProjection[column][row] -
                    voxelGiPreviousViewProjection[imageIndex][column][row]));
        const bool historyAvailable = voxelGiHistoryValid &&
            swapchain.voxelGiHistoryInitialized[imageIndex] &&
            postProcess.sceneId == voxelGiLastSceneId && rotationDelta < 0.45f &&
            voxelGiPreviousHistoryRevision[imageIndex] == voxelGiHistoryRevision;
        const auto now = diagnosticGiTime ? RuntimeClock::fromSeconds(*diagnosticGiTime)
                                          : RuntimeClock{}.now();
        const double historyAge = RuntimeClock::seconds(RuntimeClock::elapsed(
            voxelGiPreviousHistoryTime[imageIndex], now));
        uniforms.temporal = {config.strength, historyAvailable ? 1.0f : 0.0f,
            voxelGiHistoryWeight(config.historyWeight, historyAge), config.distance};
        uniforms.sampling = {float(voxelGiHistoryPhase[imageIndex]++ & 1u),
            config.temporalReuse && historyAvailable && uniforms.temporal.z > 0 &&
                !voxelGiEnvironmentUpdating ? 1.0f : 0.0f,
            config.reflectedGain, config.emissionGain};
        uniforms.traversal.x = config.emptySpaceSkipping &&
            voxelGiRuntime.pendingSlices == 0 && voxelGiRuntime.pendingCoarseChunks == 0 ? 1.0f : 0.0f;
        uniforms.traversal.y = diagnosticGiReuseMask ? 1.0f : 0.0f;
        uniforms.traversal.z = float(std::max(config.reuseTileSize, 1));
        voxelGiPreviousHistoryTime[imageIndex] = now;
        voxelGiPreviousHistoryRevision[imageIndex] = voxelGiHistoryRevision;
        Buffer& buffer = voxelGiGpu.uniforms[currentFrame];
        std::memcpy(buffer.mapped, &uniforms, sizeof(uniforms));
        require(vmaFlushAllocation(allocator, buffer.allocation, 0,
                                   sizeof(uniforms)),
                "vmaFlushAllocation(voxel GI uniforms)");
        const VkDescriptorBufferInfo bufferInfo{
            buffer.handle, 0, sizeof(VoxelGiScreenUniforms)};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = swapchain.screenEffectDescriptorSets[imageIndex];
        write.dstBinding = 10;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &bufferInfo;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        voxelGiPreviousViewProjection[imageIndex] = correctedViewProjection;
        voxelGiPreviousCameraWorld[imageIndex] =
            postProcess.worldOrigin + glm::dvec3(postProcess.cameraPosition);
        voxelGiPreviousWorldOrigin[imageIndex] = postProcess.worldOrigin;
    }

    void prepareBufferUploads() {
        preparedBufferCopies.clear();
        preparedImageCopies.clear();
        if (pendingBufferUploads.empty() && pendingImageUploads.empty()) return;
        VkDeviceSize required = 0;
        for (const PendingBufferUpload& upload : pendingBufferUploads) {
            required = (required + 15u) & ~VkDeviceSize{15u};
            required += upload.bytes.size();
        }
        for (const PendingImageUpload& upload : pendingImageUploads) {
            required = (required + 15u) & ~VkDeviceSize{15u};
            required += upload.bytes.size();
        }
        UploadFrameBuffer& frame = uploadBuffers[currentFrame];
        if (frame.capacity < required) {
            destroyBuffer(frame.staging);
            frame.capacity = std::max(required,
                frame.capacity ? frame.capacity * 2 : VkDeviceSize{4u * 1024u * 1024u});
            frame.staging = createBuffer(frame.capacity,
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
            LOG_INFO("Vulkan upload staging capacity: " << frame.capacity << " bytes");
        }
        VkDeviceSize offset = 0;
        for (const PendingBufferUpload& upload : pendingBufferUploads) {
            offset = (offset + 15u) & ~VkDeviceSize{15u};
            std::memcpy(static_cast<uint8_t*>(frame.staging.mapped) + offset,
                        upload.bytes.data(), upload.bytes.size());
            preparedBufferCopies.push_back({upload.destination, offset,
                upload.destinationOffset,
                static_cast<VkDeviceSize>(upload.bytes.size()),upload.regions});
            for (auto& region : preparedBufferCopies.back().regions) region.srcOffset += offset;
            offset += upload.bytes.size();
        }
        for (const PendingImageUpload& upload : pendingImageUploads) {
            offset = (offset + 15u) & ~VkDeviceSize{15u};
            std::memcpy(static_cast<uint8_t*>(frame.staging.mapped) + offset,
                        upload.bytes.data(), upload.bytes.size());
            PreparedImageCopy prepared;
            prepared.destination = upload.destination;
            prepared.mipLevels = upload.mipLevels;
            prepared.regions = upload.regions;
            prepared.oldLayout = upload.oldLayout;
            prepared.finalLayout = upload.finalLayout;
            for (VkBufferImageCopy& region : prepared.regions)
                region.bufferOffset += offset;
            preparedImageCopies.push_back(std::move(prepared));
            offset += upload.bytes.size();
        }
        require(vmaFlushAllocation(allocator, frame.staging.allocation, 0, offset),
                "vmaFlushAllocation");
        performance.uploadBytes = static_cast<uint64_t>(offset);
        pendingBufferUploads.clear();
        pendingImageUploads.clear();
    }

    void prepareParticleBuffer() {
        if (submittedParticles.empty()) return;
        ParticleFrameBuffer& frame=particleBuffers[currentFrame];
        if(frame.capacity<submittedParticles.size()){
            destroyBuffer(frame.instance);
            const size_t doubled=frame.capacity?frame.capacity*2:size_t{256};
            frame.capacity=std::min(ParticleSystem::MAX_PARTICLES,
                std::max(submittedParticles.size(),doubled));
            frame.instance=createBuffer(
                frame.capacity*sizeof(ParticleRenderData),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VMA_MEMORY_USAGE_AUTO,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
        }
        const VkDeviceSize bytes=
            submittedParticles.size()*sizeof(ParticleRenderData);
        std::memcpy(frame.instance.mapped,submittedParticles.data(),bytes);
        require(vmaFlushAllocation(allocator,frame.instance.allocation,0,bytes),
                "vmaFlushAllocation");
    }

#include "renderer/backend/vulkan/VulkanModelFrames.inl"

    void prepareSkyBuffer() {
        if (!skyQueued) return;
        SkyFrameBuffer& frame = skyBuffers[currentFrame];
        std::memcpy(frame.uniform.mapped, &submittedSky, sizeof(submittedSky));
        require(vmaFlushAllocation(allocator, frame.uniform.allocation, 0,
                                   sizeof(submittedSky)),
                "vmaFlushAllocation");
    }

    void prepareChunkBuffer() {
        // Preserve coordinate hashing across floating-origin rebases without
        // converting large absolute world positions to floats in the shader.
        for (int axis = 0; axis < 3; ++axis) {
            const double integer = std::floor(postProcess.worldOrigin[axis]);
            submittedChunkEnvironment.materialOrigin[axis] = static_cast<uint32_t>(static_cast<int64_t>(integer));
            submittedChunkEnvironment.materialOriginFraction[axis] = static_cast<float>(postProcess.worldOrigin[axis] - integer);
        }
        auto& lighting=submittedChunkEnvironment;
        if(diagnosticSceneTime)lighting.weatherParams.x=*diagnosticSceneTime;
        if(modelBatches.empty()||pluginReplaces(MC_RENDER_SHADOWS)||pluginReplaces(MC_RENDER_ENTITIES))
            lighting.actorRange=glm::vec4(0);
        lighting.cloudGrid=glm::vec4(cloudOrigin.x,cloudOrigin.z,0,
            cloudsQueued?lighting.weatherParams.w:0.0f);
        lighting.inverseVP=postProcess.inverseViewProjection*glm::inverse(clipSpaceCorrection());
        lighting.vp=glm::inverse(lighting.inverseVP);
        lighting.horizon={postProcess.environment.horizonColor,swapchain.waterDepth?1.f:0.f};
        lighting.zenith={postProcess.environment.zenithColor,postProcess.underwater};
        ChunkFrameBuffer& frame = chunkBuffers[currentFrame];
        std::memcpy(frame.uniform.mapped, &submittedChunkEnvironment,
                    sizeof(submittedChunkEnvironment));
        require(vmaFlushAllocation(allocator, frame.uniform.allocation, 0,
                                   sizeof(submittedChunkEnvironment)),
                "vmaFlushAllocation");
    }

    void prepareCloudBuffer() {
        if (!cloudsQueued || cloudInstances.empty()) return;
        CloudFrameBuffer& frame = cloudBuffers[currentFrame];
        if (frame.capacity < cloudInstances.size()) {
            destroyBuffer(frame.instance);
            frame.capacity = std::min(MAX_CLOUD_INSTANCES,
                std::max(cloudInstances.size(), frame.capacity
                    ? frame.capacity * 2 : size_t{256}));
            frame.instance = createBuffer(
                frame.capacity * sizeof(CloudInstance),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
            frame.revision = 0;
        }
        if (frame.revision == cloudRevision) return;
        const VkDeviceSize bytes = cloudInstances.size() * sizeof(CloudInstance);
        std::memcpy(frame.instance.mapped, cloudInstances.data(), bytes);
        require(vmaFlushAllocation(allocator, frame.instance.allocation, 0, bytes),
                "vmaFlushAllocation");
        frame.revision = cloudRevision;
    }

    void preparePlugins(uint32_t imageIndex) {
        if(Plugins::content().extensions.renderPasses.empty())return;
        try {
            if(!pluginBackend)pluginBackend=std::make_unique<vkp::VulkanPluginBackend>(device,allocator,commandPool,graphicsQueue);
            std::array<std::vector<vkp::PluginSceneSubmission>,MC_RENDER_STAGE_COUNT> scenes;
            auto basic=[&](const DrawCommand& draw) {
                const auto it=meshes.find(draw.mesh.value);if(it==meshes.end())return;
                const auto& mesh=it->second;const bool arena=mesh.arenaPage!=std::numeric_limits<uint32_t>::max();
                vkp::PluginSceneSubmission p;p.vertex=arena?chunkArenaPages[mesh.arenaPage].vertex.handle:mesh.vertex.handle;p.index=arena?chunkArenaPages[mesh.arenaPage].index.handle:mesh.index.handle;
                p.count=draw.indexCount?draw.indexCount:mesh.indexCount;p.first=draw.firstIndex+(arena?static_cast<uint32_t>(mesh.indexOffset/4):0);p.base=arena?static_cast<int32_t>(mesh.vertexOffset/sizeof(MeshVertex)):0;
                p.stride=mesh.layout==MeshVertexLayout::Chunk?sizeof(MeshVertex):sizeof(BasicMeshVertex);p.uvOffset=mesh.layout==MeshVertexLayout::Chunk?28:12;
                p.transform=(draw.useCustomViewProjection?draw.viewProjection:submittedFrame.projection*submittedFrame.view)*draw.model;p.tint=draw.tint;p.lod=draw.lod;
                const auto material=materials.find(draw.material.value);const auto stage=material!=materials.end()&&material->second.desc.pipeline==MaterialPipeline::ChunkTranslucent?static_cast<uint32_t>(MC_RENDER_TRANSLUCENT):draw.extensionStage;
                scenes.at(stage).push_back(p);
            };
            for(const auto& draw:submittedLodDraws)basic(draw);
            for(const auto& draw:submittedDraws)basic(draw);
            const bool entityPass=std::any_of(Plugins::content().extensions.renderPasses.begin(),Plugins::content().extensions.renderPasses.end(),[](const auto& p){return p.stage==MC_RENDER_ENTITIES;});
            auto model=[&](const ModelPassSubmission& submission,ModelResource& resource,ModelPrimitive& primitive,const model::Material& material,const model::DrawBinding& binding) {
                if(!entityPass)return;
                vkp::PluginSceneSubmission p;p.vertex=primitive.vertex.handle;p.index=primitive.index.handle;p.count=primitive.indexCount;p.stride=sizeof(model::Vertex);p.uvOffset=offsetof(model::Vertex,uv);
                glm::mat4 node(1);if(submission.draw.snapshot&&binding.node>=0&&static_cast<size_t>(binding.node)<submission.draw.snapshot->pose.global.size()&&binding.skin<0)node=submission.draw.snapshot->pose.global[binding.node];
                p.transform=submission.viewProjection*submission.draw.transform*node;p.tint=submission.draw.tint*material.baseColor;
                if(binding.skin>=0&&submission.draw.snapshot&&static_cast<size_t>(binding.skin)<submission.draw.snapshot->jointPalettes.size()) {
                    const auto& palette=submission.draw.snapshot->jointPalettes[static_cast<size_t>(binding.skin)];
                    const auto& source=resource.asset->primitives[static_cast<size_t>(&primitive-resource.primitives.data())];
                    p.posedVertices.reserve(source.vertices.size());
                    for(const auto& vertex:source.vertices) {
                        glm::mat4 skin(0);
                        for(int j=0;j<4;++j)skin+=vertex.weights[j]*(vertex.joints[j]<palette.size()?palette[vertex.joints[j]]:glm::mat4(1));
                        const auto position=glm::vec3(skin*glm::vec4(vertex.position,1));
                        p.posedVertices.push_back({{position.x,position.y,position.z},{vertex.uv.x,vertex.uv.y}});
                    }
                }
                scenes[MC_RENDER_ENTITIES].push_back(std::move(p));
            };
            forEachModelPrimitive(submittedModelOpaque,false,model);forEachModelPrimitive(submittedModelBlend,true,model);
            if(shadowUpdateQueued&&shadowCascades.count>0) {
                const auto config=shadowConfig(shadow.shadowQuality);const int columns=config.cascadeCount==1?1:2;
                for(int cascade=0;cascade<shadowCascades.count;++cascade)for(const auto& submission:submittedShadowChunks) {
                    if(!submission.mesh||!submission.mesh->gpuReady||!submission.mesh->shadowCasterIndexCount)continue;
                    DrawCommand draw;draw.mesh=submission.mesh->renderHandle;draw.model=submission.model;draw.indexCount=static_cast<uint32_t>(submission.mesh->shadowCasterIndexCount);draw.firstIndex=static_cast<uint32_t>(submission.mesh->shadowCasterIndexOffset);draw.viewProjection=shadowCascades.lightViewProjection[cascade];draw.useCustomViewProjection=true;draw.extensionStage=MC_RENDER_SHADOWS;
                    const auto previous=scenes[MC_RENDER_SHADOWS].size();basic(draw);if(scenes[MC_RENDER_SHADOWS].size()==previous)continue;auto& p=scenes[MC_RENDER_SHADOWS].back();p.viewport={static_cast<float>((cascade%columns)*config.resolution),static_cast<float>((cascade/columns)*config.resolution),static_cast<float>(config.resolution),static_cast<float>(config.resolution),0,1};p.scissor={{(cascade%columns)*config.resolution,(cascade/columns)*config.resolution},{static_cast<uint32_t>(config.resolution),static_cast<uint32_t>(config.resolution)}};
                }
            }
            pluginBackend->prepare(static_cast<uint32_t>(currentFrame),swapchain.swapchainExtent.width,swapchain.swapchainExtent.height,static_cast<double>(RuntimeClock{}.now())*1e-9,submittedFrame.projection*submittedFrame.view,postProcess.worldOrigin,swapchain.sceneImageViews.at(imageIndex),swapchain.postSampler,scenes);
            pluginBackend->validate(swapchain.renderPass,swapchain.presentRenderPass,shadow.shadowRenderPass,swapchain.sampleCount,swapchain.waterDepth?4u:swapchain.voxelGiEnabled?3u:swapchain.surfaceDataEnabled?2u:1u);
        }catch(const std::exception& error){Plugins::setRuntimeFault(std::string("Plugin rendering failed: ")+error.what());}
    }
    bool pluginReplaces(uint32_t stage) const {return Plugins::runtimeFault().empty()&&pluginBackend&&pluginBackend->replaces(stage);}
    void pluginSceneStage(VkCommandBuffer command,uint32_t stage,int phase=0) {
        if(!pluginBackend||!Plugins::runtimeFault().empty())return;
        const auto colors=swapchain.waterDepth?4u:swapchain.voxelGiEnabled?3u:swapchain.surfaceDataEnabled?2u:1u;
        pluginBackend->record(command,swapchain.renderPass,swapchain.sampleCount,stage,colors,false,phase);
    }
    void recordCommandBuffer(uint32_t imageIndex) {
        VkCommandBuffer command = swapchain.commandBuffers[imageIndex];
        require(vkResetCommandBuffer(command, 0), "vkResetCommandBuffer");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer");
        if (timingPools[currentFrame])
            vkCmdResetQueryPool(command, timingPools[currentFrame], 0, 8);
        timestamp(command, 0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        recordUploads(command);
        timestamp(command, 1);
        recordVoxelGiInjection(command);
        timestamp(command, 2);
        if(pluginBackend&&Plugins::runtimeFault().empty())pluginBackend->targets(command);
        recordShadowPass(command);
        recordActorShadows(command);
        recordScenePass(command, imageIndex);
        timestamp(command, 3);
        recordScreenEffectPass(command, imageIndex);
        timestamp(command, 4);
        recordBloomPasses(command, imageIndex);
        // Only glass frames split the ordinary post/UI pass at the backdrop boundary.
        timestamp(command, 5);
        recordPostPass(command, imageIndex);
        timestamp(command, 6);
        recordUiPass(command,imageIndex);
        timestamp(command, 7);
        recordDiagnosticCapture(command, imageIndex);
        require(vkEndCommandBuffer(command), "vkEndCommandBuffer");
    }

    void recordUploads(VkCommandBuffer command) {
        if (!preparedBufferCopies.empty() || !preparedImageCopies.empty()) {
            const VkBuffer staging = uploadBuffers[currentFrame].staging.handle;
            std::vector<VkImageMemoryBarrier> imageBarriers;
            imageBarriers.reserve(preparedImageCopies.size());
            for (const PreparedImageCopy& copy : preparedImageCopies) {
                VkImageMemoryBarrier barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barrier.oldLayout = copy.oldLayout;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = copy.destination;
                barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                barrier.subresourceRange.levelCount = copy.mipLevels;
                barrier.subresourceRange.layerCount = 1;
                barrier.srcAccessMask = copy.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED
                    ? 0 : VK_ACCESS_SHADER_READ_BIT;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                imageBarriers.push_back(barrier);
            }
            if (!imageBarriers.empty())
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                    static_cast<uint32_t>(imageBarriers.size()), imageBarriers.data());
            if (!preparedBufferCopies.empty()) {
                VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                        VK_ACCESS_INDEX_READ_BIT,VK_ACCESS_TRANSFER_WRITE_BIT};
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&before,0,nullptr,0,nullptr);
            }
            for (const PreparedBufferCopy& copy : preparedBufferCopies) {
                const VkBufferCopy region{copy.sourceOffset,
                                          copy.destinationOffset, copy.size};
                vkCmdCopyBuffer(command, staging, copy.destination,
                    copy.regions.empty() ? 1 : static_cast<uint32_t>(copy.regions.size()),
                    copy.regions.empty() ? &region : copy.regions.data());
            }
            for (const PreparedImageCopy& copy : preparedImageCopies)
                vkCmdCopyBufferToImage(command, staging, copy.destination,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    static_cast<uint32_t>(copy.regions.size()), copy.regions.data());
            if (!preparedBufferCopies.empty()) {
                VkMemoryBarrier barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                        VK_ACCESS_INDEX_READ_BIT |
                                        VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    0, 1, &barrier, 0, nullptr, 0, nullptr);
            }
            if (!imageBarriers.empty()) {
                for (VkImageMemoryBarrier& barrier : imageBarriers) {
                    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    const size_t index = static_cast<size_t>(
                        &barrier - imageBarriers.data());
                    barrier.newLayout = preparedImageCopies[index].finalLayout;
                    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                }
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                    0, nullptr, static_cast<uint32_t>(imageBarriers.size()),
                    imageBarriers.data());
            }
        }
    }

    void recordVoxelGiInjection(VkCommandBuffer command) {
        if (!voxelGiRuntime.active || !voxelGiGpu.computePipeline) return;
        const uint32_t resolution = static_cast<uint32_t>(voxelGiGpu.resolution);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                          voxelGiGpu.computePipeline);
        for (int levelIndex = 0; levelIndex < voxelGiGpu.levelCount; ++levelIndex) {
            VoxelGiGpuLevel& level = voxelGiGpu.levels[
                static_cast<size_t>(levelIndex)];
            if (!level.albedoOpacity.initialized || !level.lightValidity.initialized) continue;
            if (!level.irradiance.initialized) level.dirty.markFull();
            auto constants = level.lighting;
            const auto regions = level.dirty.regions(static_cast<int>(resolution));
            if (regions.empty()) continue;
            VkImageMemoryBarrier toGeneral{};
            toGeneral.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toGeneral.oldLayout = level.irradiance.initialized
                ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                : VK_IMAGE_LAYOUT_UNDEFINED;
            toGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            toGeneral.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toGeneral.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toGeneral.image = level.irradiance.image;
            toGeneral.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            toGeneral.subresourceRange.levelCount = 1;
            toGeneral.subresourceRange.layerCount = 1;
            toGeneral.srcAccessMask = level.irradiance.initialized
                ? VK_ACCESS_SHADER_READ_BIT : 0;
            toGeneral.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(command, level.irradiance.initialized
                    ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                1, &toGeneral);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                voxelGiGpu.computePipelineLayout, 0, 1, &level.computeSet,
                0, nullptr);
            for (const auto& region : regions) {
                constants.regionOffset = glm::ivec4(region.offset, 0);
                constants.regionExtent = glm::ivec4(region.extent, 0);
                vkCmdPushConstants(command, voxelGiGpu.computePipelineLayout,
                    VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
                vkCmdDispatch(command, (region.extent.x + 3u) / 4u,
                    (region.extent.y + 3u) / 4u, (region.extent.z + 3u) / 4u);
                voxelGiRuntime.injectedVoxels += region.voxelCount();
            }

            VkImageMemoryBarrier readable = toGeneral;
            readable.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            readable.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            readable.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            readable.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                1, &readable);
            level.irradiance.initialized = true;
            level.dirty.clear();
        }
    }

    void recordShadowPass(VkCommandBuffer command) {
        // Chunk descriptors expose this sampled image even without shadow casters.
        // Initialize its contents and readable layout before the first scene.
        if (!shadow.imageInitialized) {
            const ShadowConfig config = shadowConfig(shadow.shadowQuality);
            const int columns = config.cascadeCount == 1 ? 1 : 2;
            VkClearValue clear{}; clear.depthStencil = {1.0f, 0};
            VkRenderPassBeginInfo pass{}; pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            pass.renderPass = shadow.shadowRenderPass; pass.framebuffer = shadow.shadowFramebuffer;
            pass.renderArea.extent = {uint32_t(config.resolution * columns),
                uint32_t(config.resolution * ((config.cascadeCount + columns - 1) / columns))};
            pass.clearValueCount = 1; pass.pClearValues = &clear;
            vkCmdBeginRenderPass(command, &pass, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdEndRenderPass(command);
            shadow.imageInitialized = true;
        }
        if (shadowUpdateQueued && shadowCascades.count > 0 &&
            !submittedShadowChunks.empty() && shadowAtlasSet) {
            const ShadowConfig config=shadowConfig(shadow.shadowQuality);
            const int columns=config.cascadeCount==1?1:2;
            const int rows=(config.cascadeCount+columns-1)/columns;
            VkClearValue shadowClear{};shadowClear.depthStencil={1.0f,0};
            VkRenderPassBeginInfo shadowPass{};shadowPass.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            shadowPass.renderPass=shadow.shadowRenderPass;shadowPass.framebuffer=shadow.shadowFramebuffer;
            shadowPass.renderArea.extent={static_cast<uint32_t>(config.resolution*columns),
                                          static_cast<uint32_t>(config.resolution*rows)};
            shadowPass.clearValueCount=1;shadowPass.pClearValues=&shadowClear;
            vkCmdBeginRenderPass(command,&shadowPass,VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,shadow.shadowPipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,
                shadow.shadowPipelineLayout,0,1,&shadowAtlasSet,0,nullptr);
            const VkDeviceSize zero=0;
            for(int cascade=0;cascade<shadowCascades.count;++cascade){
                const VkViewport shadowViewport{static_cast<float>((cascade%columns)*config.resolution),
                    static_cast<float>((cascade/columns)*config.resolution),
                    static_cast<float>(config.resolution),static_cast<float>(config.resolution),0.0f,1.0f};
                const VkRect2D shadowScissor{{(cascade%columns)*config.resolution,
                                               (cascade/columns)*config.resolution},
                    {static_cast<uint32_t>(config.resolution),static_cast<uint32_t>(config.resolution)}};
                vkCmdSetViewport(command,0,1,&shadowViewport);vkCmdSetScissor(command,0,1,&shadowScissor);
                if(!pluginReplaces(MC_RENDER_SHADOWS))for(const ShadowChunkSubmission& submission:submittedShadowChunks){
                    if(!submission.mesh||!submission.mesh->gpuReady||
                       submission.mesh->shadowCasterIndexCount==0)continue;
                    if(!shadowIntersectsAabb(shadowCascades.lightViewProjection[cascade],
                        submission.aabbMin,submission.aabbMax,true))continue;
                    const auto meshIt=meshes.find(submission.mesh->renderHandle.value);
                    if(meshIt==meshes.end())continue;
                    const GpuMesh& mesh=meshIt->second;
                    const bool arena=mesh.arenaPage!=std::numeric_limits<uint32_t>::max();
                    const VkBuffer vertex=arena?chunkArenaPages[mesh.arenaPage].vertex.handle:mesh.vertex.handle;
                    const VkBuffer index=arena?chunkArenaPages[mesh.arenaPage].index.handle:mesh.index.handle;
                    vkCmdBindVertexBuffers(command,0,1,&vertex,&zero);
                    vkCmdBindIndexBuffer(command,index,0,VK_INDEX_TYPE_UINT32);
                    ShadowConstants constants;
                    constants.lightMvp=shadowCascades.lightViewProjection[cascade]*submission.model;
                    constants.atlasParams.x=static_cast<float>(submittedShadowAtlasTiles);
                    constants.atlasParams.y=submittedChunkEnvironment.shadowOptions.w;
                    vkCmdPushConstants(command,shadow.shadowPipelineLayout,
                        VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,sizeof(constants),&constants);
                    uint32_t first=static_cast<uint32_t>(submission.mesh->shadowCasterIndexOffset);
                    if(arena)first+=static_cast<uint32_t>(mesh.indexOffset/sizeof(uint32_t));
                    const int32_t vertexBase=arena?static_cast<int32_t>(
                        mesh.vertexOffset/sizeof(MeshVertex)):0;
                    vkCmdDrawIndexed(command,static_cast<uint32_t>(submission.mesh->shadowCasterIndexCount),
                                     1,first,vertexBase,0);
                    ++performance.drawCalls;
                }
            }
            if(pluginBackend&&Plugins::runtimeFault().empty())pluginBackend->record(command,shadow.shadowRenderPass,VK_SAMPLE_COUNT_1_BIT,MC_RENDER_SHADOWS,0,true);
            vkCmdEndRenderPass(command);
        }
    }

    void drawModels(VkCommandBuffer command,bool depthOnly,bool blended=false) {
        const VkDeviceSize offset=0;
        if(!depthOnly&&!modelBatches.empty())
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,
                2,1,&chunkBuffers[currentFrame].descriptorSet,0,nullptr);
        VkPipeline boundModelPipeline=VK_NULL_HANDLE;
        VkDescriptorSet boundModelMaterial=VK_NULL_HANDLE, boundModelFrame=VK_NULL_HANDLE;
        VkBuffer boundModelVertex=VK_NULL_HANDLE,boundModelIndex=VK_NULL_HANDLE;
        if(!pluginReplaces(MC_RENDER_ENTITIES)) for(const auto& batch:modelBatches) {
            if(batch.blended!=blended)continue;
            auto& resource=models[batch.model-1]; auto& primitive=resource.primitives[batch.primitive];
            const model::Material fallback;
            const auto& material=primitive.material>=0 ? resource.asset->materials[primitive.material]:fallback;
            const auto pipeline=depthOnly?swapchain.actorPipeline:batch.blended
                ? (material.doubleSided?swapchain.modelBlendDoubleSidedPipeline:swapchain.modelBlendPipeline)
                : (material.doubleSided?swapchain.modelOpaqueDoubleSidedPipeline:swapchain.modelOpaquePipeline);
            if(boundModelPipeline!=pipeline) {vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);boundModelPipeline=pipeline;++performance.pipelineBinds;}
            if(boundModelVertex!=primitive.vertex.handle) {vkCmdBindVertexBuffers(command,0,1,&primitive.vertex.handle,&offset);boundModelVertex=primitive.vertex.handle;++performance.vertexBufferBinds;}
            if(boundModelIndex!=primitive.index.handle) {vkCmdBindIndexBuffer(command,primitive.index.handle,0,VK_INDEX_TYPE_UINT32);boundModelIndex=primitive.index.handle;++performance.vertexBufferBinds;}
            const int texture=material.texture>=0?material.texture:material.image;
            const auto textureMaterial=texture>=0 && static_cast<size_t>(texture)<resource.textureMaterials.size()?resource.textureMaterials[texture]:modelFallbackMaterial;
            const auto descriptor=materials.find(textureMaterial.value); if(descriptor==materials.end()) continue;
            if(boundModelMaterial!=descriptor->second.descriptorSet) {
                boundModelMaterial=descriptor->second.descriptorSet;
                vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,0,1,&boundModelMaterial,0,nullptr);++performance.descriptorBinds;
            }
            const auto frameSet=modelBuffers[currentFrame].pages[batch.page].descriptorSet;
            if(boundModelFrame!=frameSet) {
                boundModelFrame=frameSet;vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,1,1,&frameSet,0,nullptr);++performance.descriptorBinds;
            }
            vkCmdDrawIndexed(command,primitive.indexCount,batch.count,0,0,batch.first);
            ++performance.drawCalls;++performance.modelDrawCalls;
        }
    }

    void recordActorShadows(VkCommandBuffer command) {
        const bool draw=submittedChunkEnvironment.actorRange.x>0 && !modelBatches.empty()
            && !pluginReplaces(MC_RENDER_SHADOWS);
        if(!draw&&actorMap.imageInitialized)return;
        const uint32_t size=static_cast<uint32_t>(actorResolution);
        VkClearValue clear{};clear.depthStencil={1.0f,0};
        VkRenderPassBeginInfo pass{};
        pass.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass=shadow.shadowRenderPass;
        pass.framebuffer=actorMap.shadowFramebuffer;
        pass.renderArea.extent={size,size};
        pass.clearValueCount=1;
        pass.pClearValues=&clear;
        vkCmdBeginRenderPass(command,&pass,VK_SUBPASS_CONTENTS_INLINE);
        if(draw){
            const VkViewport viewport{0,0,float(size),float(size),0,1};
            vkCmdSetViewport(command,0,1,&viewport);
            vkCmdSetScissor(command,0,1,&pass.renderArea);
            vkCmdPushConstants(command,swapchain.modelPipelineLayout,VK_SHADER_STAGE_VERTEX_BIT,
                0,sizeof(glm::mat4),&submittedChunkEnvironment.actorMatrix);
            drawModels(command,true);
        }
        vkCmdEndRenderPass(command);
        actorMap.imageInitialized=true;
    }

    void recordScenePass(VkCommandBuffer command, uint32_t imageIndex) {
        std::array<VkClearValue, 9> clear{};
        clear[0].color.float32[0] = submittedFrame.clearColor.r;
        clear[0].color.float32[1] = submittedFrame.clearColor.g;
        clear[0].color.float32[2] = submittedFrame.clearColor.b;
        clear[0].color.float32[3] = submittedFrame.clearColor.a;
        clear[1].depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo render{};
        render.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        render.renderPass = swapchain.renderPass;
        render.framebuffer = swapchain.framebuffers[imageIndex];
        render.renderArea.extent = swapchain.swapchainExtent;
        const bool multisampled =
            swapchain.sampleCount != VK_SAMPLE_COUNT_1_BIT;
        render.clearValueCount = swapchain.voxelGiEnabled
            ? (multisampled ? 6u : 4u)
            : swapchain.surfaceDataEnabled
                ? (multisampled ? 4u : 3u) : (multisampled ? 3u : 2u);
        if(swapchain.waterDepth)render.clearValueCount+=multisampled?2u:1u;
        render.pClearValues = clear.data();
        vkCmdBeginRenderPass(command, &render, VK_SUBPASS_CONTENTS_INLINE);
        VkPipeline boundPipeline = VK_NULL_HANDLE;
        const VkViewport viewport{0.0f, 0.0f,
            static_cast<float>(swapchain.swapchainExtent.width),
            static_cast<float>(swapchain.swapchainExtent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, swapchain.swapchainExtent};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &scissor);
        const VkDeviceSize offset = 0;
        pluginSceneStage(command,MC_RENDER_SKY);
        if (skyQueued&&!pluginReplaces(MC_RENDER_SKY)) {
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              swapchain.skyPipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                swapchain.skyPipelineLayout, 0, 1,
                &skyBuffers[currentFrame].descriptorSet, 0, nullptr);
            vkCmdDraw(command, 3, 1, 0, 0);
            ++performance.drawCalls;
            ++performance.pipelineBinds;
            ++performance.descriptorBinds;
        }
        const auto drawClouds = [&](const glm::mat4& viewProjection,
                                    const glm::vec4& nearRegion) {
            if (!cloudsQueued || cloudInstances.empty()) return;
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              swapchain.cloudPipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                swapchain.cloudPipelineLayout,0,1,&chunkBuffers[currentFrame].descriptorSet,0,nullptr);
            ++performance.descriptorBinds;
            const VkBuffer buffer = cloudBuffers[currentFrame].instance.handle;
            vkCmdBindVertexBuffers(command, 0, 1, &buffer, &offset);
            const CloudUniforms constants{
                clipSpaceCorrection() * viewProjection,
                glm::vec4(cloudOrigin, visualQuality == VisualQuality::Ultra ? 1.f :
                    visualQuality == VisualQuality::VeryHigh ? 0.85f :
                    visualQuality == VisualQuality::High ? 0.65f : 0.30f),
                glm::vec4(cloudColor, submittedChunkEnvironment.cameraPosition.y),
                glm::vec4(glm::normalize(glm::vec3(submittedChunkEnvironment.lightDirection)),
                          postProcess.environment.rainIntensity), nearRegion};
            vkCmdPushConstants(command, swapchain.cloudPipelineLayout,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(constants), &constants);
            vkCmdDraw(command, 36,
                      static_cast<uint32_t>(cloudInstances.size()), 0, 0);
            ++performance.drawCalls;
            ++performance.pipelineBinds;
            ++performance.vertexBufferBinds;
        };
        drawClouds(cloudViewProjection, glm::vec4(0.0f));
        VkDescriptorSet boundMaterialSet = VK_NULL_HANDLE;
        VkDescriptorSet boundChunkSet = VK_NULL_HANDLE;
        VkBuffer boundVertexBuffer = VK_NULL_HANDLE;
        VkBuffer boundIndexBuffer = VK_NULL_HANDLE;
        const auto drawBasicSubmissions = [&](const std::vector<DrawCommand>& draws, bool viewModel=false) {
        for (const DrawCommand& draw : draws) {
            const auto meshIt = meshes.find(draw.mesh.value);
            const auto materialIt = materials.find(draw.material.value);
            if (meshIt == meshes.end() || materialIt == materials.end()) continue;
            const GpuMesh& mesh = meshIt->second;
            const GpuMaterial& material = materialIt->second;
            VkPipeline requestedPipeline = swapchain.pipeline;
            if (material.desc.pipeline == MaterialPipeline::ChunkTranslucent)
                requestedPipeline = swapchain.translucentPipeline;
            else if (material.desc.pipeline == MaterialPipeline::UnlitTextured) {
                if (material.desc.depthTest)
                    requestedPipeline = material.desc.backfaceCull
                        ? swapchain.basicPipeline : swapchain.basicNoCullPipeline;
                else
                    requestedPipeline = material.desc.backfaceCull
                        ? swapchain.basicNoDepthPipeline : swapchain.basicNoDepthNoCullPipeline;
            }
            if (requestedPipeline != boundPipeline) {
                vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  requestedPipeline);
                boundPipeline = requestedPipeline;
                ++performance.pipelineBinds;
            }
            const bool arenaMesh =
                mesh.arenaPage != std::numeric_limits<uint32_t>::max();
            const VkBuffer vertexBuffer = arenaMesh
                ? chunkArenaPages[mesh.arenaPage].vertex.handle : mesh.vertex.handle;
            const VkBuffer indexBuffer = arenaMesh
                ? chunkArenaPages[mesh.arenaPage].index.handle : mesh.index.handle;
            if (boundVertexBuffer != vertexBuffer) {
                vkCmdBindVertexBuffers(command, 0, 1, &vertexBuffer, &offset);
                boundVertexBuffer = vertexBuffer;
                ++performance.vertexBufferBinds;
            }
            if (boundIndexBuffer != indexBuffer) {
                vkCmdBindIndexBuffer(command, indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                boundIndexBuffer = indexBuffer;
                ++performance.vertexBufferBinds;
            }
            if (boundMaterialSet != material.descriptorSet) {
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        swapchain.pipelineLayout, 0, 1,
                                        &material.descriptorSet, 0, nullptr);
                boundMaterialSet = material.descriptorSet;
                ++performance.descriptorBinds;
            }
            if (boundChunkSet != chunkBuffers[currentFrame].descriptorSet) {
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    swapchain.pipelineLayout, 1, 1, &chunkBuffers[currentFrame].descriptorSet,
                    0, nullptr);
                boundChunkSet = chunkBuffers[currentFrame].descriptorSet;
                ++performance.descriptorBinds;
            }
            const uint32_t count = draw.indexCount ? draw.indexCount : mesh.indexCount;
            const glm::mat4 drawViewProjection = draw.useCustomViewProjection
                ? draw.viewProjection : submittedFrame.projection * submittedFrame.view;
            // The hand uses its own perspective. Pass the two inverse projection
            // scales to reconstruct view-relative normals without another matrix.
            glm::vec2 viewScale(0);
            if (viewModel)
                viewScale = {1.0f/drawViewProjection[0][0],1.0f/drawViewProjection[1][1]};
            const FrameUniforms constants{
                clipSpaceCorrection() * drawViewProjection * draw.model,
                {static_cast<float>(material.desc.atlasTilesPerSide),
                 material.desc.smoothLighting ? 1.0f : 0.0f,
                 material.desc.alphaCutoff,
                 draw.lod ? draw.lodMinimumDistance : 0.0f},
                glm::vec4(glm::vec3(draw.model[3]),
                          draw.lod ? draw.lodMaximumDistance : 0.0f), draw.tint,
                material.desc.pipeline==MaterialPipeline::UnlitTextured
                    ? glm::vec4(draw.worldLight,viewScale) : draw.lodWorldOriginAndGrids};
            vkCmdPushConstants(command, swapchain.pipelineLayout,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(constants), &constants);
            const uint32_t firstIndex = arenaMesh
                ? static_cast<uint32_t>(mesh.indexOffset / sizeof(uint32_t)) +
                    draw.firstIndex
                : draw.firstIndex;
            const int32_t vertexBase = arenaMesh
                ? static_cast<int32_t>(mesh.vertexOffset / sizeof(MeshVertex))
                : 0;
            vkCmdDrawIndexed(command, count, 1, firstIndex, vertexBase, 0);
            ++performance.drawCalls;
        }
        };
        if(!pluginReplaces(MC_RENDER_TERRAIN))drawBasicSubmissions(submittedLodDraws);
        pluginSceneStage(command,MC_RENDER_TERRAIN,1);
        boundPipeline=VK_NULL_HANDLE;boundMaterialSet=VK_NULL_HANDLE;boundVertexBuffer=boundIndexBuffer=VK_NULL_HANDLE;
        if (!submittedLodDraws.empty() || cloudsQueued) {
            std::array<VkClearAttachment, 4> clears{};
            uint32_t clearCount = 1;
            clears[0].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            clears[0].clearValue.depthStencil = {1.0f, 0};
            // Near terrain/clouds use another projection. The depth clear must also
            // retire LOD surface data, or post effects pair stale far normals
            // and GI albedo with the new near depth buffer.
            if (swapchain.surfaceDataEnabled) {
                clears[clearCount].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                clears[clearCount].colorAttachment = 1;
                ++clearCount;
            }
            if (swapchain.voxelGiEnabled) {
                clears[clearCount].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                clears[clearCount].colorAttachment = 2;
                ++clearCount;
            }
            if(swapchain.waterDepth){
                clears[clearCount].aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
                clears[clearCount++].colorAttachment=3;
            }
            VkClearRect clearRect{};
            clearRect.rect = scissor;
            clearRect.layerCount = 1;
            vkCmdClearAttachments(command, clearCount, clears.data(), 1,
                                  &clearRect);
            boundPipeline = VK_NULL_HANDLE;
            boundMaterialSet = VK_NULL_HANDLE;
            boundChunkSet = VK_NULL_HANDLE;
            boundVertexBuffer = VK_NULL_HANDLE;
            boundIndexBuffer = VK_NULL_HANDLE;
        }
        // Reproject the cloud geometry visible in the near camera after the far
        // depth clear. Near terrain can then occlude it with matching depths,
        // including when the player flies through or above the cloud layer.
        drawClouds(submittedFrame.projection * submittedFrame.view, cloudNearRegion);
        if (cloudsQueued) boundPipeline = VK_NULL_HANDLE;
        // Solid models must be present in the opaque distance buffer before water.
        drawModels(command,false);
        boundPipeline=VK_NULL_HANDLE;
        boundMaterialSet=boundChunkSet=VK_NULL_HANDLE;
        boundVertexBuffer=boundIndexBuffer=VK_NULL_HANDLE;
        if(!pluginBackend)drawBasicSubmissions(submittedDraws);
        else {
            std::vector<DrawCommand> retained;retained.reserve(submittedDraws.size());
            for(const auto& draw:submittedDraws) {
                const auto material=materials.find(draw.material.value);
                const auto stage=material!=materials.end()&&material->second.desc.pipeline==MaterialPipeline::ChunkTranslucent?static_cast<uint32_t>(MC_RENDER_TRANSLUCENT):draw.extensionStage;
                if(!pluginReplaces(stage))retained.push_back(draw);
            }
            drawBasicSubmissions(retained);
        }
        pluginSceneStage(command,MC_RENDER_TERRAIN,2);
        pluginSceneStage(command,MC_RENDER_TRANSLUCENT);
        pluginSceneStage(command,MC_RENDER_ENTITIES);
        boundPipeline=VK_NULL_HANDLE;boundMaterialSet=VK_NULL_HANDLE;boundVertexBuffer=boundIndexBuffer=VK_NULL_HANDLE;
        drawModels(command,false,true);
        if(!submittedParticles.empty()){
            const auto material=materials.find(particleMaterial.value);
            if(material!=materials.end()){
                vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  swapchain.particlePipeline);
                const VkBuffer buffer=particleBuffers[currentFrame].instance.handle;
                vkCmdBindVertexBuffers(command,0,1,&buffer,&offset);
                vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,
                    swapchain.particlePipelineLayout,0,1,&material->second.descriptorSet,
                    0,nullptr);
                ParticleUniforms constants;
                constants.viewProjection=clipSpaceCorrection()*
                    particleViewProjection;
                constants.cameraRightTime=glm::vec4(particleCameraRight,particleTime);
                constants.cameraUpIntensity=glm::vec4(particleCameraUp,
                                                       particleIntensity);
                constants.atlasParams.x=static_cast<float>(
                    material->second.desc.atlasTilesPerSide);
                constants.atlasParams.y=0.0f;
                vkCmdPushConstants(command,swapchain.particlePipelineLayout,
                    VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,sizeof(constants),&constants);
                vkCmdDraw(command,6,static_cast<uint32_t>(submittedParticles.size()),
                          0,0);
            }
        }
        if (wireQueued) {
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              swapchain.wirePipeline);
            const WireUniforms constants{wireModelViewProjection,
                {0.0f, wireColor.r, wireColor.g, wireColor.b}};
            vkCmdPushConstants(command, swapchain.wirePipelineLayout,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(constants), &constants);
            vkCmdDraw(command, 24, 1, 0, 0);
        }
        if (!submittedViewModels.empty()) {
            VkClearAttachment attachment{};
            attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            attachment.clearValue.depthStencil = {1.0f, 0};
            VkClearRect rect{};
            rect.rect.extent = swapchain.swapchainExtent;
            rect.layerCount = 1;
            vkCmdClearAttachments(command, 1, &attachment, 1, &rect);
            boundPipeline = VK_NULL_HANDLE;
            boundMaterialSet = VK_NULL_HANDLE;
            boundChunkSet = VK_NULL_HANDLE;
            boundVertexBuffer = VK_NULL_HANDLE;
            boundIndexBuffer = VK_NULL_HANDLE;
            drawBasicSubmissions(submittedViewModels,true);
        }
        vkCmdEndRenderPass(command);
    }

    PostConstants buildPostConstants() const {
        const VisualQualityConfig visual = visualQualityConfig(visualQuality);
        const EnhancedVisualConfig enhanced = enhancedVisualConfig(
            visualQuality, enhancedVisualSettings);
        PostConstants result;
        if (enhancedVisuals) {
            result.exposureBloom = {
                std::clamp(postProcess.exposure, 0.75f, 1.65f),
                enhanced.bloomLevels > 0
                    ? 0.13f * enhanced.bloomStrength : 0.0f,
                enhanced.atmosphereStrength,
                enhanced.ambientOcclusionStrength};
        } else {
            result.exposureBloom = {
                std::clamp(postProcess.exposure, 0.75f, 1.65f),
                visual.bloomLevels > 0
                    ? 0.07f + visual.bloomLevels * 0.012f : 0.0f,
                visual.bloomLevels > 0
                    ? 1.15f + visual.bloomLevels * 0.18f : 1.0f,
                visual.bloomLevels <= 0 ? 0.0f :
                    visual.bloomLevels <= 3 ? 4.0f :
                    visual.bloomLevels <= 5 ? 8.0f : 12.0f};
        }
        result.effects = {
            std::clamp(postProcess.underwater, 0.0f, 1.0f),
            std::clamp(postProcess.hurt, 0.0f, 1.0f),
            swapchain.framebufferSrgb ? 0.0f : 1.0f,
            enhancedVisuals ? 1.0f : 0.0f};
        result.texelTime = {
            1.0f / std::max(1u, swapchain.swapchainExtent.width),
            1.0f / std::max(1u, swapchain.swapchainExtent.height),
            diagnosticSceneTime.value_or(static_cast<float>(RuntimeClock::seconds(RuntimeClock{}.now()))),
            static_cast<float>(enhanced.bloomLevels)};
        result.environment = {
            postProcess.environment.rainIntensity,
            postProcess.environment.thunderIntensity,
            postProcess.environment.lightningFlash,
            postProcess.environment.daylight};
        result.celestial = {
            postProcess.environment.sunDirection,
            postProcess.environment.gradeStrength};
        result.gradeScreen={postProcess.environment.gradeColor,0};
        if (swapchain.surfaceDataEnabled) {
            result.gradeScreen = {
                postProcess.environment.gradeColor,
                static_cast<float>(enhanced.screenEffectDivisor) *
                    (swapchain.voxelGiEnabled ? -1.0f : 1.0f)};
            result.reflection = {
                static_cast<float>(enhanced.reflectionSteps),
                static_cast<float>(enhanced.reflectionRefineSteps),
                enhanced.reflectionDistance,
                enhanced.reflectionStrength};
        }
        const glm::mat4 viewProjection = glm::inverse(
            postProcess.inverseViewProjection);
        const glm::vec3 sunPoint = postProcess.cameraPosition +
            postProcess.environment.sunDirection * 1000.0f;
        const glm::vec4 sunClip = clipSpaceCorrection() * viewProjection *
            glm::vec4(sunPoint, 1.0f);
        const bool sunVisible = sunClip.w > 0.0f &&
            postProcess.environment.sunDirection.y > -0.03f;
        const glm::vec2 sunNdc = sunVisible
            ? glm::vec2(sunClip) / sunClip.w : glm::vec2(-4.0f);
        // Exact integer packing keeps grading and screen quality inside the
        // portable 128-byte push-constant limit shared by all post passes.
        const uint32_t screenPolicy=(sunVisible?1u:0u)|
            ((uint32_t(enhanced.aoDirections)&15u)<<1u)|
            ((uint32_t(enhanced.aoSteps)&7u)<<5u)|
            ((uint32_t(enhanced.lightShaftSamples)&31u)<<8u)|
            ((postProcess.environment.skyFlags&SkyNoLightShafts)?8192u:0u);
        result.sunScreen = {sunNdc * 0.5f + 0.5f,
                            static_cast<float>(screenPolicy),
                            enhanced.lightShaftStrength};
        return result;
    }

    void recordScreenEffectPass(VkCommandBuffer command, uint32_t imageIndex) {
        if (!swapchain.surfaceDataEnabled) return;
        if (swapchain.voxelGiEnabled &&
            !swapchain.voxelGiHistoryInitialized[imageIndex]) {
            std::array<VkImageMemoryBarrier, 2> initialize{};
            for (VkImageMemoryBarrier& barrier : initialize) {
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                barrier.subresourceRange.levelCount = 1;
                barrier.subresourceRange.layerCount = 1;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            }
            initialize[0].image = swapchain.voxelGiHistoryImages[imageIndex];
            initialize[1].image =
                swapchain.voxelGiSurfaceHistoryImages[imageIndex];
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                static_cast<uint32_t>(initialize.size()), initialize.data());
            const VkClearColorValue zero{{0.0f, 0.0f, 0.0f, 1.0f}};
            const VkImageSubresourceRange range{
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(command,
                swapchain.voxelGiHistoryImages[imageIndex],
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
            vkCmdClearColorImage(command,
                swapchain.voxelGiSurfaceHistoryImages[imageIndex],
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
            for (VkImageMemoryBarrier& barrier : initialize) {
                barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            }
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                static_cast<uint32_t>(initialize.size()), initialize.data());
        }
        VkClearValue clear{};
        clear.color.float32[0] = 1.0f;
        VkRenderPassBeginInfo pass{};
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass = swapchain.screenEffectRenderPass;
        pass.framebuffer = swapchain.screenEffectFramebuffers[imageIndex];
        pass.renderArea.extent = swapchain.screenEffectExtent;
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        vkCmdBeginRenderPass(command, &pass, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport{0.0f, 0.0f,
            static_cast<float>(swapchain.screenEffectExtent.width),
            static_cast<float>(swapchain.screenEffectExtent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, swapchain.screenEffectExtent};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &scissor);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          swapchain.screenEffectPipeline);
        const VkDescriptorSet descriptor =
            swapchain.screenEffectDescriptorSets[imageIndex];
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
            swapchain.screenEffectPipelineLayout, 0, 1, &descriptor, 0, nullptr);
        const PostConstants constants = buildPostConstants();
        vkCmdPushConstants(command, swapchain.screenEffectPipelineLayout,
            VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
        vkCmdDraw(command, 3, 1, 0, 0);
        vkCmdEndRenderPass(command);
        if (swapchain.voxelGiEnabled) {
            std::array<VkImageMemoryBarrier, 4> copyBarriers{};
            copyBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            copyBarriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            copyBarriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            copyBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            copyBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            copyBarriers[0].image = swapchain.screenEffectImages[imageIndex];
            copyBarriers[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copyBarriers[0].subresourceRange.levelCount = 1;
            copyBarriers[0].subresourceRange.layerCount = 1;
            copyBarriers[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT |
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            copyBarriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            copyBarriers[1] = copyBarriers[0];
            copyBarriers[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            copyBarriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            copyBarriers[1].image = swapchain.voxelGiHistoryImages[imageIndex];
            copyBarriers[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            copyBarriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            copyBarriers[2] = copyBarriers[0];
            copyBarriers[2].image = swapchain.surfaceImages[imageIndex];
            copyBarriers[3] = copyBarriers[1];
            copyBarriers[3].image =
                swapchain.voxelGiSurfaceHistoryImages[imageIndex];
            vkCmdPipelineBarrier(command,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                copyBarriers.size(), copyBarriers.data());
            VkImageCopy copy{};
            copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.srcSubresource.layerCount = 1;
            copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.dstSubresource.layerCount = 1;
            copy.extent = {swapchain.screenEffectExtent.width,
                           swapchain.screenEffectExtent.height, 1};
            vkCmdCopyImage(command, swapchain.screenEffectImages[imageIndex],
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                swapchain.voxelGiHistoryImages[imageIndex],
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            VkImageBlit surfaceBlit{};
            surfaceBlit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            surfaceBlit.srcSubresource.layerCount = 1;
            surfaceBlit.srcOffsets[1] = {
                static_cast<int32_t>(swapchain.swapchainExtent.width),
                static_cast<int32_t>(swapchain.swapchainExtent.height), 1};
            surfaceBlit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            surfaceBlit.dstSubresource.layerCount = 1;
            surfaceBlit.dstOffsets[1] = {
                static_cast<int32_t>(swapchain.screenEffectExtent.width),
                static_cast<int32_t>(swapchain.screenEffectExtent.height), 1};
            vkCmdBlitImage(command, swapchain.surfaceImages[imageIndex],
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                swapchain.voxelGiSurfaceHistoryImages[imageIndex],
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &surfaceBlit,
                VK_FILTER_NEAREST);
            copyBarriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            copyBarriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            copyBarriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            copyBarriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            copyBarriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            copyBarriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            copyBarriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            copyBarriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            copyBarriers[2] = copyBarriers[0];
            copyBarriers[2].image = swapchain.surfaceImages[imageIndex];
            copyBarriers[3] = copyBarriers[1];
            copyBarriers[3].image =
                swapchain.voxelGiSurfaceHistoryImages[imageIndex];
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                copyBarriers.size(), copyBarriers.data());
            swapchain.voxelGiHistoryInitialized[imageIndex] = true;
            voxelGiHistoryValid = true;
        }
        ++performance.drawCalls;
        ++performance.pipelineBinds;
        ++performance.descriptorBinds;
    }

    void recordBloomPasses(VkCommandBuffer command, uint32_t imageIndex) {
        if (swapchain.bloomLevelCount <= 0) return;
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          swapchain.bloomPipeline);
        VkExtent2D sourceExtent = swapchain.swapchainExtent;
        for (int level = 0; level < swapchain.bloomLevelCount; ++level) {
            const size_t levelIndex = static_cast<size_t>(level);
            VkRenderPassBeginInfo pass{};
            pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            pass.renderPass = swapchain.bloomRenderPass;
            pass.framebuffer = swapchain.bloomFramebuffers[levelIndex][imageIndex];
            pass.renderArea.extent = swapchain.bloomExtents[levelIndex];
            vkCmdBeginRenderPass(command, &pass, VK_SUBPASS_CONTENTS_INLINE);
            const VkExtent2D extent = swapchain.bloomExtents[levelIndex];
            const VkViewport viewport{0.0f, 0.0f,
                static_cast<float>(extent.width), static_cast<float>(extent.height),
                0.0f, 1.0f};
            const VkRect2D scissor{{0, 0}, extent};
            vkCmdSetViewport(command, 0, 1, &viewport);
            vkCmdSetScissor(command, 0, 1, &scissor);
            const VkDescriptorSet descriptor =
                swapchain.bloomDescriptorSets[levelIndex][imageIndex];
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                swapchain.bloomPipelineLayout, 0, 1, &descriptor, 0, nullptr);
            BloomConstants constants;
            constants.sourceTexelAndExtract = {
                1.0f / std::max(1u, sourceExtent.width),
                1.0f / std::max(1u, sourceExtent.height),
                level == 0 ? 1.0f : 0.0f, 0.0f};
            vkCmdPushConstants(command, swapchain.bloomPipelineLayout,
                VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
            vkCmdDraw(command, 3, 1, 0, 0);
            vkCmdEndRenderPass(command);
            sourceExtent = extent;
            ++performance.drawCalls;
            ++performance.descriptorBinds;
        }
        ++performance.pipelineBinds;
    }

    void prepareMenuGlass() {
        if (!glassBoundary || menuGlass || glassFailed) return;
        try {
            auto resources = std::make_unique<vkp::VulkanGlass>();
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
            constexpr uint32_t divisor = 4;
#else
            const uint32_t divisor = visualQuality == VisualQuality::Low ? 4 : 2;
#endif
            resources->initialize(*this,swapchain,assetRoot / "shaders" / "vulkan",
                                  FRAMES_IN_FLIGHT,divisor);
            menuGlass = std::move(resources);
        } catch (const std::exception& error) {
            glassFailed = true;
            LOG_WARN("Menu glass unavailable, using rounded controls: " << error.what());
        }
    }

    void beginPresent(VkCommandBuffer command, uint32_t imageIndex) {
        VkClearValue presentClear{};
        presentClear.color.float32[3] = 1.0f;
        VkRenderPassBeginInfo present{};
        present.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        present.renderPass = swapchain.presentRenderPass;
        present.framebuffer = swapchain.presentFramebuffers[imageIndex];
        present.renderArea.extent = swapchain.swapchainExtent;
        present.clearValueCount = 1;
        present.pClearValues = &presentClear;
        vkCmdBeginRenderPass(command, &present, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport{0.0f, 0.0f,
            static_cast<float>(swapchain.swapchainExtent.width),
            static_cast<float>(swapchain.swapchainExtent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, swapchain.swapchainExtent};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &scissor);
    }

    void recordPostPass(VkCommandBuffer command, uint32_t imageIndex) {
        if (glassBoundary && menuGlass) menuGlass->beginBackdrop(command,currentFrame);
        else beginPresent(command,imageIndex);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, swapchain.postPipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
            swapchain.postPipelineLayout, 0, 1, &swapchain.postDescriptorSets[imageIndex], 0, nullptr);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.postPipelineLayout,
            1,1,&chunkBuffers[currentFrame].descriptorSet,0,nullptr);
        const PostConstants postConstants = buildPostConstants();
        vkCmdPushConstants(command, swapchain.postPipelineLayout,
            VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(postConstants), &postConstants);
        if(!pluginReplaces(MC_RENDER_POST))vkCmdDraw(command, 3, 1, 0, 0);
        if(pluginBackend&&Plugins::runtimeFault().empty())pluginBackend->record(command,swapchain.presentRenderPass,VK_SAMPLE_COUNT_1_BIT,MC_RENDER_POST,1);
        ++performance.drawCalls;
        ++performance.pipelineBinds;
        ++performance.descriptorBinds;
    }

    void recordUiPass(VkCommandBuffer command, uint32_t imageIndex) {
        if (!submittedUi.empty()) {
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.uiPipeline);
            const UiFrameBuffers& buffers=uiBuffers[currentFrame];
            const VkDeviceSize uiOffset=0;
            vkCmdBindVertexBuffers(command,0,1,&buffers.vertex.handle,&uiOffset);
            vkCmdBindIndexBuffer(command,buffers.index.handle,0,VK_INDEX_TYPE_UINT32);
            uint32_t firstIndex=0;
            for (size_t i=0; i<submittedUi.size(); ++i) {
                if (menuGlass && glassBoundary == i) {
                    menuGlass->composite(command,currentFrame,swapchain.presentRenderPass,
                                         swapchain.presentFramebuffers[imageIndex]);
                    performance.drawCalls += 3;
                    performance.pipelineBinds += 3;
                    performance.descriptorBinds += 3;
                    vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.uiPipeline);
                }
                const UiSubmission& batch = submittedUi[i];
                if (menuGlass && batch.glass) {
                    menuGlass->draw(command,currentFrame,*batch.glass,batch.projection);
                    ++performance.drawCalls;
                    ++performance.pipelineBinds;
                    ++performance.descriptorBinds;
                    vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.uiPipeline);
                    firstIndex += static_cast<uint32_t>(batch.indices.size());
                    continue;
                }
                const auto material=materials.find(batch.material.value);
                if(material==materials.end())continue;
                vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,
                    swapchain.pipelineLayout,0,1,&material->second.descriptorSet,0,nullptr);
                const UiConstants constants{batch.projection,
                    {swapchain.framebufferSrgb ? 0.0f : 1.0f, 0.0f, 0.0f, 0.0f}};
                vkCmdPushConstants(command,swapchain.pipelineLayout,
                    VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,sizeof(constants),&constants);
                vkCmdDrawIndexed(command,static_cast<uint32_t>(batch.indices.size()),
                    1,firstIndex,0,0);
                firstIndex+=static_cast<uint32_t>(batch.indices.size());
            }
        }
        vkCmdEndRenderPass(command);
    }

    void recordStartup(uint32_t imageIndex, double seconds) {
        const auto cmd = swapchain.commandBuffers[imageIndex];
        require(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer(startup)");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        require(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer(startup)");
        VkClearValue background{};
        background.color = swapchain.framebufferSrgb
            ? VkClearColorValue{{.003035f, .006512f, .024158f, 1.f}}
            : VkClearColorValue{{10.f/255, 19.f/255, 43.f/255, 1.f}};
        VkRenderPassBeginInfo pass{};
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass = swapchain.presentRenderPass;
        pass.framebuffer = swapchain.presentFramebuffers[imageIndex];
        pass.renderArea.extent = swapchain.swapchainExtent;
        pass.clearValueCount = 1;
        pass.pClearValues = &background;
        vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
        vkp::drawIsland(cmd, pass.renderArea.extent, swapchain.framebufferSrgb,
                        island.pixels, seconds);
        vkCmdEndRenderPass(cmd);
        require(vkEndCommandBuffer(cmd), "vkEndCommandBuffer(startup)");
    }

    bool drawFrame(std::optional<double> startupTime = std::nullopt) {
        if (window.isMinimized() || window.width() <= 0 || window.height() <= 0)
            return false;
        if (presentationSuspended) {
            resumePresentation();
            if (presentationSuspended || !swapchain.handle) return false;
        }
        if (voxelGiRuntime.availability == VoxelGiAvailability::AllocationFailed &&
            effectiveVoxelGiConfig().enabled &&
            RuntimeClock::seconds(RuntimeClock::elapsed(voxelGiRetryAt,
                RuntimeClock{}.now())) >= 5.0)
            swapchainDirty = true;
        if (swapchainDirty) recreateSwapchain();
        if (!swapchain.handle) return false;
        performance = {};
        RuntimeClock clock;
        auto mark = clock.now();
        require(vkWaitForFences(device, 1, &frameSync.fences[currentFrame], VK_TRUE,
                                UINT64_MAX), "vkWaitForFences");
        performance.cpuWaitMs += RuntimeClock::seconds(
            RuntimeClock::elapsed(mark, clock.now())) * 1000.0;
        readTimingPool();
        for (GpuMesh& mesh : retiredMeshes[currentFrame]) {
            destroyGpuMesh(mesh);
        }
        retiredMeshes[currentFrame].clear();
        uint32_t imageIndex = 0;
        const VkResult acquire = vkAcquireNextImageKHR(
            device, swapchain.handle, UINT64_MAX, frameSync.imageAvailable[currentFrame],
            VK_NULL_HANDLE, &imageIndex);
        if (acquire == VK_ERROR_SURFACE_LOST_KHR) {
            suspendPresentation();
            return false;
        }
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchainDirty = true;
            return false;
        }
        if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR)
            require(acquire, "vkAcquireNextImageKHR");
        mark = clock.now();
        if (swapchain.imagesInFlight[imageIndex] != VK_NULL_HANDLE)
            require(vkWaitForFences(device, 1, &swapchain.imagesInFlight[imageIndex], VK_TRUE,
                                    UINT64_MAX), "vkWaitForFences");
        performance.cpuWaitMs += RuntimeClock::seconds(
            RuntimeClock::elapsed(mark, clock.now())) * 1000.0;
        swapchain.imagesInFlight[imageIndex] = frameSync.fences[currentFrame];
        mark = clock.now();
        if (startupTime) {
            recordStartup(imageIndex, *startupTime);
        } else {
            preparePlugins(imageIndex);
            if(diagnosticSceneTime)submittedSky.weather.w=*diagnosticSceneTime;
            prepareSkyBuffer();
            prepareModelBuffer();
            prepareChunkBuffer();
            prepareCloudBuffer();
            prepareParticleBuffer();
            prepareMenuGlass();
            prepareUiBuffers();
            const auto giPackStart = clock.now();
            prepareVoxelGiUploads();
            voxelGiRuntime.cpuPackMs = RuntimeClock::seconds(
                RuntimeClock::elapsed(giPackStart, clock.now())) * 1000.0;
            prepareBufferUploads();
            prepareVoxelGiUniform(imageIndex);
            performance.cpuPrepareMs = RuntimeClock::seconds(
                RuntimeClock::elapsed(mark, clock.now())) * 1000.0;
            mark = clock.now();
            recordCommandBuffer(imageIndex);
            performance.cpuRecordMs = RuntimeClock::seconds(
                RuntimeClock::elapsed(mark, clock.now())) * 1000.0;
        }
        mark = clock.now();
        require(vkResetFences(device, 1, &frameSync.fences[currentFrame]), "vkResetFences");
        const VkPipelineStageFlags waitStage =
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &frameSync.imageAvailable[currentFrame];
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &swapchain.commandBuffers[imageIndex];
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &swapchain.renderFinished[imageIndex];
        require(vkQueueSubmit(graphicsQueue, 1, &submit, frameSync.fences[currentFrame]),
                "vkQueueSubmit");
        if (!startupTime && timingPools[currentFrame]) timingSamples[currentFrame] = ++timingSequence;
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &swapchain.renderFinished[imageIndex];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain.handle;
        present.pImageIndices = &imageIndex;
        const VkResult result = vkQueuePresentKHR(presentQueue, &present);
        performance.cpuSubmitMs = RuntimeClock::seconds(
            RuntimeClock::elapsed(mark, clock.now())) * 1000.0;
        if (result == VK_ERROR_SURFACE_LOST_KHR) {
            suspendPresentation();
        } else if (result == VK_ERROR_OUT_OF_DATE_KHR ||
            result == VK_SUBOPTIMAL_KHR ||
            (result == VK_SUCCESS && acquire == VK_SUBOPTIMAL_KHR)) {
            swapchainDirty = true;
        } else if (result != VK_SUCCESS) {
            require(result, "vkQueuePresentKHR");
        }
        currentFrame = (currentFrame + 1) % FRAMES_IN_FLIGHT;
        if (!vkp::presented(result)) return false;
        if (startupTime) {
            if (!startupLogged) LOG_INFO("Vulkan startup frame presented");
            startupLogged = true;
        } else if (!firstFrameLogged) {
            LOG_INFO("Vulkan first frame presented");
            firstFrameLogged = true;
            island = {};
        }
        return true;
    }

    void recreateSwapchain() {
        if (presentationSuspended || !surface) return;
        if (window.isMinimized() || window.width() <= 0 || window.height() <= 0)
            return;
        if (swapchain.handle) {
            require(vkDeviceWaitIdle(device), "vkDeviceWaitIdle");
            if (pluginBackend) pluginBackend->invalidate();
            menuGlass.reset();
            glassFailed = false;
            // Some drivers reject a second live swapchain on the same surface.
            swapchain = vkp::VulkanSwapchainBundle{};
        }
        createSwapchain();
    }

    void suspendPresentation() {
        if (presentationSuspended) return;
        if (device) require(vkDeviceWaitIdle(device), "vkDeviceWaitIdle");
        if(pluginBackend)pluginBackend->invalidate();
        menuGlass.reset();
        glassFailed = false;
        swapchain = vkp::VulkanSwapchainBundle{};
        if (surface && instance) vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
        presentationSuspended = true;
        swapchainDirty = false;
        LOG_INFO("Vulkan presentation suspended");
    }

    void resumePresentation() {
        if (!presentationSuspended) return;
        if (window.isMinimized() || window.width() <= 0 || window.height() <= 0)
            return;
        VkSurfaceKHR replacement = reinterpret_cast<VkSurfaceKHR>(
            window.createVulkanSurface(reinterpret_cast<void*>(instance)));
        VkBool32 supported = VK_FALSE;
        const VkResult supportResult = vkGetPhysicalDeviceSurfaceSupportKHR(
            physicalDevice, presentFamily, replacement, &supported);
        if (supportResult != VK_SUCCESS || !supported) {
            vkDestroySurfaceKHR(instance, replacement, nullptr);
            require(supportResult, "vkGetPhysicalDeviceSurfaceSupportKHR");
            throw std::runtime_error(
                "Vulkan presentation queue does not support the restored surface");
        }
        surface = replacement;
        try {
            createSwapchain();
            presentationSuspended = false;
            LOG_INFO("Vulkan presentation resumed");
        } catch (...) {
            if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
            surface = VK_NULL_HANDLE;
            throw;
        }
    }

    void cleanup() {
        if (device) vkDeviceWaitIdle(device);
        pluginBackend.reset();
        for (auto& pool : timingPools) {
            if (pool) vkDestroyQueryPool(device, pool, nullptr);
            pool = VK_NULL_HANDLE;
        }
        if (allocator) {
            destroyBuffer(diagnosticCapture);
            destroyVoxelGiResources();
            destroyBuffer(materialSequences);
            destroyBuffer(identitySequences);
            for (auto& [id, mesh] : meshes) {
                (void)id;
                destroyGpuMesh(mesh);
            }
            meshes.clear();
            for (auto& retired : retiredMeshes) {
                for (GpuMesh& mesh : retired) {
                    destroyGpuMesh(mesh);
                }
                retired.clear();
            }
            for (ChunkArenaPage& page : chunkArenaPages) {
                destroyBuffer(page.index);
                destroyBuffer(page.vertex);
            }
            chunkArenaPages.clear();
            for (auto& [id, texture] : textures) {
                (void)id;
                if (texture.sampler) vkDestroySampler(device, texture.sampler, nullptr);
                if (texture.view) vkDestroyImageView(device, texture.view, nullptr);
                if (texture.image)
                    vmaDestroyImage(allocator, texture.image, texture.allocation);
            }
            textures.clear();
            pendingImageUploads.clear();
            for (auto& buffers : uiBuffers) {
                destroyBuffer(buffers.index);
                destroyBuffer(buffers.vertex);
            }
            for (auto& buffer : particleBuffers)
                destroyBuffer(buffer.instance);
            for (auto& buffer : skyBuffers)
                destroyBuffer(buffer.uniform);
            for (auto& buffer : chunkBuffers)
                destroyBuffer(buffer.uniform);
            for (auto& buffer : cloudBuffers)
                destroyBuffer(buffer.instance);
            for (auto& frame : modelBuffers)
                for(auto& page:frame.pages) for(auto& buffer:page.buffers) destroyBuffer(buffer);
            for (auto& buffer : uploadBuffers)
                destroyBuffer(buffer.staging);
        }
        materials.clear();
    }

};
