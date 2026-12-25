#pragma once

#include "renderer/GameRenderer.h"

#include <filesystem>
#include <array>
#include <memory>

class Window;
struct UiGlassStyle;
struct BlockAtlasData;
namespace model { class VulkanModelBackend; class ModelAssetCache; }

class VulkanRenderer final : public IGameRenderer {
public:
    VulkanRenderer();
    void startPresentation(Window& window, const std::filesystem::path& assetRoot);
    bool presentStartup(double seconds);
    void prepareStartupAtlas();
    bool finishStartupAtlas();
    void waitForStartupAtlas();
    bool firstFramePresented() const;
    VulkanRenderer(Window& window, const std::filesystem::path& assetRoot);
    ~VulkanRenderer();
    void setModelAssets(std::shared_ptr<model::ModelAssetCache> assets) { m_modelAssets=std::move(assets); }

    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    bool pluginDraw(size_t,const MC_RenderDraw&) override;
    bool pluginSceneDraw(size_t,uint64_t,MC_RenderHandle) override;
    bool pluginUpdateBuffer(size_t,MC_RenderHandle,const void*,uint32_t) override;
    RenderDeviceCapabilities capabilities() const override;
    RenderMeshHandle createMesh(const MeshData& data) override;
    void destroyMesh(RenderMeshHandle handle) override;
    RenderTextureHandle createTexture(
        const TextureData& data, const TextureSamplerDesc& sampler) override;
    void destroyTexture(RenderTextureHandle handle) override;
    RenderMaterialHandle createMaterial(const MaterialDesc& desc) override;
    void destroyMaterial(RenderMaterialHandle handle) override;
    void beginFrame(const FrameData& frame) override;
    void draw(const DrawCommand& command) override;
    void endFrame() override;
    void resize(int width, int height) override;
    void waitIdle() override;
    uint64_t submittedTimingId() const;
    uint64_t allocatedBytes() const;
    std::string performanceDevice() const;
    RendererPerformanceStats performanceStats() const override;

    void initialize(Window& window,
                    const std::filesystem::path& assetRoot) override;
    void reinitialize(const std::filesystem::path& assetRoot) override;
    void suspendPresentation() override;
    void resumePresentation() override;
    void beginFrame() override;
    void setVisualQuality(VisualQuality quality) override;
    void setEnhancedVisuals(bool enabled) override;
    void setEnhancedVisualSettings(const EnhancedVisualSettings& settings) override;
    void setLeafTransparency(bool enabled) override;
    void beginVoxelGiFrame(const glm::dvec3&, uint64_t) override;
    void submitVoxelGiChunk(const Chunk&) override;
    void endVoxelGiFrame() override;
    VoxelGiStatus voxelGiStatus() const override;
    void finishScene(const PostProcessState& state) override;
    void setEnvironment(const RenderEnvironment&, const glm::vec3&) override;
    void renderSky(const RenderEnvironment&, const glm::mat4&, const glm::vec3&,
                   bool) override;
    void renderChunk(const ChunkMesh&, const glm::mat4&, const glm::mat4&,
                     bool translucent = false) override;
    void renderLod(const ChunkMesh&, const glm::mat4&, const glm::mat4&,
                   const glm::vec4& worldOriginAndGrids,
                   float minimumDistance, float maximumDistance,
                   bool translucent = false) override;
    void renderChunkShadows(ShadowQuality, const glm::mat4&, const glm::mat4&,
                            const glm::dvec3&,
                            const std::vector<ShadowChunkSubmission>&) override;
    void uploadChunkMesh(ChunkMesh&) override;
    void releaseChunkMesh(ChunkMesh&) override;
    void beginTranslucent() override;
    void endTranslucent() override;
    void bindBlockShader() const override;
    void unbindBlockShader() const override;
    void renderWireframe(const glm::vec3&, const glm::vec3&,
                         const glm::mat4&,
                         const glm::vec3& color = glm::vec3(0.0f)) override;
    void renderEntity(const glm::vec3&, const glm::vec3&, const glm::vec3&, int,
                      const glm::mat4&) override;
    void renderCompatibilityEntityCube(const glm::vec3&, const glm::vec3&,
        const glm::vec3&, int, float, const glm::mat4&,
        SmoothLightSample = {}) override;
    model::ModelRenderer& modelRenderer() override;
    void flushModels(const glm::mat4&) override;
    void beginViewModel(const glm::mat4& projection) override;
    void renderEntityPart(const glm::vec3&, const glm::vec3&, const glm::vec3&,
        float, const glm::vec3&, int, const glm::mat4&,
        SmoothLightSample = {1.0f, 0.0f}) override;
    void renderParticles(const std::vector<ParticleRenderData>&, const glm::mat4&,
        const glm::vec3&, const glm::vec3&, float) override;
    void renderClouds(const glm::dvec3&, const glm::mat4&, uint64_t, float,
                      int) override;
    void setViewProjection(const glm::mat4& value) override;
    void setFrustum(const Frustum& value) override { m_frustum = value; }
    const Frustum& getFrustum() const override { return m_frustum; }
    RenderTextureHandle getBlockAtlasTexture() const override { return m_blockAtlas; }
    uint32_t blockAtlasTilesPerSide() const override { return m_blockAtlasTilesPerSide; }
    bool menuGlassAvailable() const;
    void markMenuBackdrop();
    void queueUiBatch(const std::vector<UiMeshVertex>& vertices,
                      const std::vector<uint32_t>& indices,
                      RenderMaterialHandle material,
                      const glm::mat4& projection, const UiGlassStyle* glass = nullptr);

private:
    friend class model::VulkanModelBackend;
    friend class VulkanDiagnostics;
    void initializeMaterials(const BlockAtlasData& atlas);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    Window* m_window = nullptr;
    std::filesystem::path m_assetRoot;
    RenderTextureHandle m_blockAtlas{};
    RenderTextureHandle m_blockNormalAtlas{};
    RenderTextureHandle m_blockPropertyAtlas{};
    RenderTextureHandle m_neutralNormalTexture{};
    RenderTextureHandle m_neutralPropertyTexture{};
    uint32_t m_blockAtlasTilesPerSide = 0;
    RenderMaterialHandle m_chunkOpaque{};
    RenderMaterialHandle m_chunkTranslucent{};
    RenderTextureHandle m_entityAtlas{};
    RenderMaterialHandle m_entityMaterial{};
    std::array<RenderMeshHandle, 11> m_compatibilityCubes{};
    glm::mat4 m_viewProjection{1.0f};
    Frustum m_frustum;
    RenderEnvironment m_environment;
    glm::vec3 m_cameraPosition{0.0f};
    VisualQuality m_visualQuality = VisualQuality::Medium;
    bool m_enhancedVisuals = false;
    EnhancedVisualSettings m_enhancedVisualSettings{};
    bool m_leafTransparency = false;
    std::unique_ptr<model::ModelRenderer> m_modelRenderer;
    std::shared_ptr<model::ModelAssetCache> m_modelAssets;
};
