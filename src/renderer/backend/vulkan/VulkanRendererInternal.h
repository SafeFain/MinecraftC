#pragma once

#include "renderer/backend/vulkan/VulkanGlass.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"

#include "core/RuntimeClock.h"
#include "model/ModelRenderer.h"
#include "model/ModelRenderLogic.h"
#include "renderer/BlockAtlasData.h"
#include "renderer/CloudRenderData.h"
#include "renderer/backend/vulkan/VulkanChunkGeometry.h"
#include "renderer/backend/vulkan/VulkanHelpers.h"
#include "renderer/backend/vulkan/VulkanPluginBackend.h"
#include "renderer/backend/vulkan/VulkanPipelineFactory.h"
#include "renderer/backend/vulkan/VulkanResources.h"
#include "Config.h"
#include "world/Block.h"

#include <glm/gtc/matrix_transform.hpp>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <future>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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
        uint32_t shadowFirst = 0;
        VkIndexType indexType = VK_INDEX_TYPE_UINT32;
        vkp::ChunkSections opaqueSections, shadowSections;
        uint32_t firstIndex() const {
            return static_cast<uint32_t>(indexOffset /
                (indexType == VK_INDEX_TYPE_UINT16 ? sizeof(uint16_t) : sizeof(uint32_t)));
        }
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
        vkp::VoxelGiInjectConstants lighting{};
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
        std::vector<vkp::ModelEnvironment> environments;
        std::vector<vkp::ModelGpuInstance> instances;
        std::vector<glm::mat4> palettes;
        uint32_t paletteSource=0;
    };
    struct ModelFrameBuffer {
        std::vector<ModelFramePage> pages;
    };
    struct ModelBatch {
        uint32_t model=0, primitive=0, page=0, first=0, count=0;
        bool blended=false, viewModel=false;
        RenderMaterialHandle skinMaterial{};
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

    explicit Impl(Window& owner, std::filesystem::path root, bool startup = false);

    bool presentationOnly = false;
    bool startupLogged = false;
    TextureData island;
    std::future<BlockAtlasData> startupAtlas;

    void createGameResources();

    std::unique_ptr<vkp::VulkanPluginBackend> pluginBackend;
    ~Impl();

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
    vkp::SkyUniforms submittedSky{};
    vkp::ChunkEnvironmentUniforms submittedChunkEnvironment{};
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
    bool hasViewModels=false, hasWorldModels=false;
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

    // VulkanDevice.cpp
    void createInstance();
    void pickPhysicalDevice();
    void createDevice();
    void createAllocator();
    void createCommandPool();
    void cleanup();

    // VulkanFrame.cpp
    void recordDiagnosticCapture(VkCommandBuffer command, uint32_t imageIndex);
    void createTimingPools();
    void timestamp(VkCommandBuffer command, uint32_t query,
                   VkPipelineStageFlagBits stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    void readTimingPool();
    void createSwapchain();
    void recordCommandBuffer(uint32_t imageIndex);
    void recordStartup(uint32_t imageIndex, double seconds);
    bool drawFrame(std::optional<double> startupTime = std::nullopt);
    void recreateSwapchain();
    void suspendPresentation();
    void resumePresentation();

    // VulkanFramePreparation.cpp
    void prepareUiBuffers();
    void prepareBufferUploads();
    void prepareParticleBuffer();
    template<typename Callback>
    void forEachModelPrimitive(const std::vector<ModelPassSubmission>& submissions,
                               bool blended, Callback&& callback);
    void prepareModelBuffer();
    void prepareSkyBuffer();
    void prepareChunkBuffer();
    void prepareCloudBuffer();
    void preparePlugins(uint32_t imageIndex);
    bool pluginReplaces(uint32_t stage) const;
    void pluginSceneStage(VkCommandBuffer command,uint32_t stage,int phase=0);
    void recordUploads(VkCommandBuffer command);

    // VulkanGpuResources.cpp
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                        VmaMemoryUsage memoryUsage, VmaAllocationCreateFlags flags = 0);
    void destroyBuffer(Buffer& buffer);
    GpuMesh createGeometry(const MeshData& data);
    static std::optional<VkDeviceSize> allocateRange(
        std::vector<FreeRange>& ranges, VkDeviceSize size);
    static void releaseRange(std::vector<FreeRange>& ranges,
                             VkDeviceSize offset, VkDeviceSize size);
    uint32_t createChunkArenaPage(VkDeviceSize vertexBytes,
                                  VkDeviceSize indexBytes);
    GpuMesh createChunkGeometry(const ChunkMesh& mesh);
    void destroyGpuMesh(GpuMesh& mesh);
    GpuTexture createTextureResource(const TextureData& data,
                                     const TextureSamplerDesc& samplerDesc);
    void createDescriptorLayout();
    void createDescriptorPool();
    void createShadowImage(ShadowQuality quality, int actorSize=1);
    void allocateShadow(vkp::VulkanShadowResources& target, ShadowQuality quality,
                        int resolution, int count, bool actor);
    void createSkyResources();
    VkDescriptorSet createMaterialDescriptor(const GpuTexture& texture,
                                             const GpuTexture& normal,
                                             const GpuTexture& properties, bool blockAtlas = false);

    // VulkanVoxelGI.cpp
    VoxelGiConfig effectiveVoxelGiConfig() const;
    void applyVoxelGiConfigChange(const VoxelGiConfig& before,
                                  const VoxelGiConfig& after);
    void configureVisualQuality(VisualQuality quality);
    void configureEnhancedVisuals(bool enabled);
    void configureEnhancedVisualSettings(const EnhancedVisualSettings& settings);
    void beginVoxelGiFrame(const glm::dvec3& camera, uint64_t sceneId);
    void submitVoxelGiChunk(const Chunk& chunk);
    void endVoxelGiFrame();
    VkShaderModule loadVoxelGiShader(const std::string& name);
    VoxelGiImage createVoxelGiImage(VkFormat format, uint32_t resolution,
                                    VkImageUsageFlags usage);
    void destroyVoxelGiImage(VoxelGiImage& image);
    void destroyVoxelGiResources();
    void ensureVoxelGiResources(const VoxelGiConfig& config);
    vkp::VoxelGiInjectConstants voxelGiInjectionConstants() const;
    void prepareVoxelGiUploads();
    void prepareVoxelGiUniform(uint32_t imageIndex);
    void recordVoxelGiInjection(VkCommandBuffer command);

    // VulkanScenePass.cpp
    void recordShadowPass(VkCommandBuffer command);
    void drawModels(VkCommandBuffer command,bool depthOnly,bool blended=false,bool viewModel=false);
    void recordActorShadows(VkCommandBuffer command);
    void recordScenePass(VkCommandBuffer command, uint32_t imageIndex);

    // VulkanPostProcess.cpp
    vkp::PostConstants buildPostConstants() const;
    void recordScreenEffectPass(VkCommandBuffer command, uint32_t imageIndex);
    void recordBloomPasses(VkCommandBuffer command, uint32_t imageIndex);
    void prepareMenuGlass();
    void beginPresent(VkCommandBuffer command, uint32_t imageIndex);
    void recordPostPass(VkCommandBuffer command, uint32_t imageIndex);
    void recordUiPass(VkCommandBuffer command, uint32_t imageIndex);
};
