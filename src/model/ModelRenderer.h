#pragma once

#include "model/ModelAnimation.h"
#include "renderer/RenderHandles.h"
#include "model/GltfLoader.h"
#include "renderer/RenderEnvironment.h"
#include "world/BlockLightLogic.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

class VulkanRenderer;

namespace model {

struct ModelHandle {
    uint32_t value = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return value != 0; }
    bool operator==(ModelHandle other) const { return value==other.value && generation==other.generation; }
    bool operator!=(ModelHandle other) const { return !(*this==other); }
    bool operator<(ModelHandle other) const { return generation==other.generation ? value<other.value : generation<other.generation; }
};

struct ModelDraw {
    ModelHandle model{};
    glm::mat4 transform{1.0f};
    const ModelInstance* instance = nullptr;
    glm::vec4 tint{1.0f};
    float distanceSquared = 0.0f;
    SmoothLightSample light{1.0f,0.0f};
    std::shared_ptr<const ModelInstance> snapshot{};
    uint8_t variant=0;
    glm::vec3 accent{1};
    bool attacking=false;
    bool viewModel=false;
    RenderMaterialHandle skinMaterial{};
};

class IModelRenderBackend {
public:
    virtual ~IModelRenderBackend() = default;
    virtual ModelHandle upload(std::shared_ptr<const ModelAsset> asset) = 0;
    virtual void queue(const ModelDraw& draw) = 0;
    virtual void flushOpaque(const glm::mat4& viewProjection,
        const RenderEnvironment& environment, const glm::vec3& cameraPosition,
        float fogStart, float fogEnd) = 0;
    virtual void flushBlend(const glm::mat4& viewProjection,
        const RenderEnvironment& environment, const glm::vec3& cameraPosition,
        float fogStart, float fogEnd) = 0;
    virtual void clear() = 0;
    virtual void setBatching(bool enabled, std::size_t pageBytes) { (void)enabled; (void)pageBytes; }
};

class ModelRenderer {
public:
    explicit ModelRenderer(std::unique_ptr<IModelRenderBackend> backend,
                           std::shared_ptr<ModelAssetCache> assets = {});
    ~ModelRenderer();
    ModelRenderer(const ModelRenderer&) = delete;
    ModelRenderer& operator=(const ModelRenderer&) = delete;

    ModelHandle upload(std::shared_ptr<const ModelAsset> asset);
    void queue(const ModelDraw& draw);
    void flushOpaque(const glm::mat4& viewProjection,
                     const RenderEnvironment& environment,
                     const glm::vec3& cameraPosition,
                     float fogStart, float fogEnd);
    void flushBlend(const glm::mat4& viewProjection,
                    const RenderEnvironment& environment,
                    const glm::vec3& cameraPosition,
                    float fogStart, float fogEnd);
    void clear();
    void setBatching(bool enabled, std::size_t pageBytes = 0) { m_backend->setBatching(enabled, pageBytes); }
    ModelAssetCache& assets() { return *m_assets; }

private:
    std::unique_ptr<IModelRenderBackend> m_backend;
    std::shared_ptr<ModelAssetCache> m_assets;
};

std::unique_ptr<ModelRenderer> createVulkanModelRenderer(
    ::VulkanRenderer& renderer, std::shared_ptr<ModelAssetCache> assets = {});

} // namespace model
