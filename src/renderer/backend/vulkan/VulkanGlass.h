#pragma once

#include "renderer/UIRenderBackend.h"
#include "renderer/backend/vulkan/VulkanResources.h"

namespace vkp {

// Created lazily, once for the current presentation size. Each flight slot
// owns its attachments and descriptors until its fence signals.
class VulkanGlass {
public:
    VulkanGlass() = default;
    VulkanGlass(const VulkanGlass&) = delete;
    VulkanGlass& operator=(const VulkanGlass&) = delete;
    ~VulkanGlass();

    void initialize(const VulkanDeviceContext&, const VulkanSwapchainBundle&,
                    const std::filesystem::path& shaderRoot, uint32_t flights, uint32_t divisor);
    void beginBackdrop(VkCommandBuffer, size_t frame) const;
    void composite(VkCommandBuffer, size_t frame, VkRenderPass, VkFramebuffer) const;
    void draw(VkCommandBuffer, size_t frame, const UiGlassStyle&, const glm::mat4& projection) const;

private:
    struct Target {
        VkImage image{};
        VmaAllocation memory{};
        VkImageView view{};
        VkFramebuffer framebuffer{};
        VkDescriptorSet inputs{};
    };
    struct Frame { Target background, horizontal, blurred; };
    struct Constants {
        glm::vec4 rect{}; // Top-left origin and size, framebuffer pixels
        glm::vec4 tint{};
        glm::vec4 shape{}; // Radius, scale, panel, opacity
        glm::vec4 interaction{}; // Hover, focus, press, manual gamma
        glm::vec4 sampling{}; // Light position or blur step, mode, divisor
    };
    static_assert(sizeof(Constants) == 80);
    void submit(VkCommandBuffer, VkDescriptorSet, const Constants&) const;

    VkDevice device{};
    VmaAllocator allocator{};
    VkExtent2D full{}, small{};
    VkRenderPass pass{};
    VkDescriptorPool pool{};
    VkDescriptorSetLayout inputs{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkSampler sampler{};
    std::vector<Frame> frames;
    float manualGamma = 0;
};

} // namespace vkp
