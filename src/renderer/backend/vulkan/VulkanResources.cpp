#include "renderer/backend/vulkan/VulkanResources.h"

#include "debug/Log.h"
#include "renderer/backend/vulkan/VulkanHelpers.h"
#include "renderer/backend/vulkan/VulkanPipelineFactory.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>

namespace vkp {

using vkhelp::require;
using vkhelp::chooseSurfaceFormat;
using vkhelp::chooseExtent;
using vkhelp::chooseSurfaceTransform;
using vkhelp::chooseCompositeAlpha;
using vkhelp::choosePresentMode;
using vkhelp::isSrgbFormat;
using vkhelp::findDepthFormat;

VulkanDeviceContext::~VulkanDeviceContext() {
    if (commandPool && device)
        vkDestroyCommandPool(device, commandPool, nullptr);
    if (allocator) vmaDestroyAllocator(allocator);
    if (device) vkDestroyDevice(device, nullptr);
    if (surface && instance) vkDestroySurfaceKHR(instance, surface, nullptr);
    if (instance) vkDestroyInstance(instance, nullptr);
}

VulkanDescriptorResources::~VulkanDescriptorResources() {
    if (!m_device) return;
    if (descriptorPool) vkDestroyDescriptorPool(m_device, descriptorPool, nullptr);
    if (bloomDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(m_device, bloomDescriptorSetLayout, nullptr);
    if (screenEffectDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(
            m_device, screenEffectDescriptorSetLayout, nullptr);
    if (screenEffectGiDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(
            m_device, screenEffectGiDescriptorSetLayout, nullptr);
    if (voxelGiComputeDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(
            m_device, voxelGiComputeDescriptorSetLayout, nullptr);
    if (postDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(m_device, postDescriptorSetLayout, nullptr);
    if (modelUniformDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(m_device, modelUniformDescriptorSetLayout, nullptr);
    if (chunkDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(m_device, chunkDescriptorSetLayout, nullptr);
    if (skyDescriptorSetLayout)
        vkDestroyDescriptorSetLayout(m_device, skyDescriptorSetLayout, nullptr);
    if (descriptorSetLayout)
        vkDestroyDescriptorSetLayout(m_device, descriptorSetLayout, nullptr);
}

VulkanFrameSync VulkanFrameSync::create(VkDevice device) {
    VulkanFrameSync result;
    result.m_device = device;
    for (size_t i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        require(vkCreateSemaphore(device, &semaphoreInfo, nullptr,
                                  &result.imageAvailable[i]),
                "vkCreateSemaphore");
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        require(vkCreateFence(device, &fenceInfo, nullptr, &result.fences[i]),
                "vkCreateFence");
    }
    return result;
}

void VulkanFrameSync::destroy() {
    if (!m_device) return;
    for (size_t i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        if (fences[i]) vkDestroyFence(m_device, fences[i], nullptr);
        if (imageAvailable[i])
            vkDestroySemaphore(m_device, imageAvailable[i], nullptr);
    }
    fences.fill(VK_NULL_HANDLE);
    imageAvailable.fill(VK_NULL_HANDLE);
}

VulkanFrameSync::~VulkanFrameSync() { destroy(); }

VulkanFrameSync::VulkanFrameSync(VulkanFrameSync&& other) noexcept
    : fences(other.fences),
      imageAvailable(other.imageAvailable),
      m_device(other.m_device) {
    other.fences.fill(VK_NULL_HANDLE);
    other.imageAvailable.fill(VK_NULL_HANDLE);
    other.m_device = VK_NULL_HANDLE;
}

VulkanFrameSync& VulkanFrameSync::operator=(VulkanFrameSync&& other) noexcept {
    if (this == &other) return *this;
    destroy();
    fences = other.fences;
    imageAvailable = other.imageAvailable;
    m_device = other.m_device;
    other.fences.fill(VK_NULL_HANDLE);
    other.imageAvailable.fill(VK_NULL_HANDLE);
    other.m_device = VK_NULL_HANDLE;
    return *this;
}

void VulkanShadowResources::attach(VkDevice device, VmaAllocator allocator) {
    m_device = device;
    m_allocator = allocator;
}

void VulkanShadowResources::destroyImage() {
    imageInitialized = false;
    if (!m_device) return;
    if (shadowFramebuffer) vkDestroyFramebuffer(m_device, shadowFramebuffer, nullptr);
    shadowFramebuffer = VK_NULL_HANDLE;
    if (shadowSampler) vkDestroySampler(m_device, shadowSampler, nullptr);
    shadowSampler = VK_NULL_HANDLE;
    if (shadowImageView) vkDestroyImageView(m_device, shadowImageView, nullptr);
    shadowImageView = VK_NULL_HANDLE;
    if (shadowImage && m_allocator)
        vmaDestroyImage(m_allocator, shadowImage, shadowAllocation);
    shadowImage = VK_NULL_HANDLE;
    shadowAllocation = VK_NULL_HANDLE;
}

void VulkanShadowResources::destroy() {
    if (!m_device) return;
    if (shadowPipeline) vkDestroyPipeline(m_device, shadowPipeline, nullptr);
    shadowPipeline = VK_NULL_HANDLE;
    if (shadowPipelineLayout)
        vkDestroyPipelineLayout(m_device, shadowPipelineLayout, nullptr);
    shadowPipelineLayout = VK_NULL_HANDLE;
    if (shadowRenderPass) vkDestroyRenderPass(m_device, shadowRenderPass, nullptr);
    shadowRenderPass = VK_NULL_HANDLE;
    destroyImage();
}

VulkanSwapchainBundle VulkanSwapchainBundle::createPresentation(const CreateParams& params) {
    VulkanSwapchainBundle result;
    result.m_device = params.device;
    result.m_allocator = params.allocator;
    result.m_commandPool = params.commandPool;
    result.m_descriptorPool = params.descriptorPool;

    VkSurfaceCapabilitiesKHR capabilities{};
    require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(params.physicalDevice,
                params.surface, &capabilities),
            "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    const auto extent = chooseExtent(capabilities, params.windowWidth, params.windowHeight);
    if (!extent) return {};
    uint32_t formatCount = 0;
    uint32_t modeCount = 0;
    require(vkGetPhysicalDeviceSurfaceFormatsKHR(params.physicalDevice,
                params.surface, &formatCount, nullptr),
            "vkGetPhysicalDeviceSurfaceFormatsKHR");
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    require(vkGetPhysicalDeviceSurfaceFormatsKHR(params.physicalDevice,
                params.surface, &formatCount, formats.data()),
            "vkGetPhysicalDeviceSurfaceFormatsKHR");
    require(vkGetPhysicalDeviceSurfacePresentModesKHR(params.physicalDevice,
                params.surface, &modeCount, nullptr),
            "vkGetPhysicalDeviceSurfacePresentModesKHR");
    std::vector<VkPresentModeKHR> modes(modeCount);
    require(vkGetPhysicalDeviceSurfacePresentModesKHR(params.physicalDevice,
                params.surface, &modeCount, modes.data()),
            "vkGetPhysicalDeviceSurfacePresentModesKHR");
    if (formats.empty() || modes.empty())
        throw std::runtime_error("Vulkan surface has no swapchain configuration");
    const VkSurfaceFormatKHR format = chooseSurfaceFormat(formats);
    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0)
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = params.surface;
    info.minImageCount = imageCount;
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = *extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    result.captureSupported = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    if (result.captureSupported) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const uint32_t queueFamilies[]{params.graphicsFamily, params.presentFamily};
    if (params.graphicsFamily != params.presentFamily) {
        info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        info.queueFamilyIndexCount = 2;
        info.pQueueFamilyIndices = queueFamilies;
    } else {
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }
    info.preTransform = chooseSurfaceTransform(capabilities);
    info.compositeAlpha = chooseCompositeAlpha(capabilities.supportedCompositeAlpha);
    info.presentMode = choosePresentMode(modes, params.synchronizePresentation);
    if (!params.synchronizePresentation &&
        info.presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR)
        LOG_WARN("Vulkan benchmark requested unsynchronized presentation, but "
                 "VK_PRESENT_MODE_IMMEDIATE_KHR is unavailable");
    info.clipped = VK_TRUE;
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    const VkResult created = vkCreateSwapchainKHR(params.device, &info, nullptr, &handle);
    if (created == VK_ERROR_OUT_OF_DATE_KHR) return {};
    if (created != VK_SUCCESS) {
        // The window may have been minimized between the query and creation.
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(params.physicalDevice,
                params.surface, &capabilities) == VK_SUCCESS &&
            !chooseExtent(capabilities, params.windowWidth, params.windowHeight))
            return {};
        require(created, "vkCreateSwapchainKHR");
    }
    result.handle = handle;
    result.swapchainFormat = format.format;
    result.framebufferSrgb = isSrgbFormat(result.swapchainFormat);
    result.swapchainExtent = *extent;
    require(vkGetSwapchainImagesKHR(params.device, result.handle, &imageCount,
                                    nullptr),
            "vkGetSwapchainImagesKHR");
    result.images.resize(imageCount);
    require(vkGetSwapchainImagesKHR(params.device, result.handle, &imageCount,
                                    result.images.data()),
            "vkGetSwapchainImagesKHR");

    // ── Image views ─────────────────────────────────────────────────────
    result.imageViews.resize(result.images.size());
    for (size_t i = 0; i < result.images.size(); ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = result.images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = result.swapchainFormat;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        require(vkCreateImageView(params.device, &viewInfo, nullptr,
                                  &result.imageViews[i]),
                "vkCreateImageView");
    }

    result.presentRenderPass = VulkanPipelineFactory(params.device, params.shaderRoot)
        .createPresentPass(result.swapchainFormat);
    result.presentFramebuffers.resize(result.imageViews.size());
    for (size_t i = 0; i < result.imageViews.size(); ++i) {
        VkFramebufferCreateInfo presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        presentInfo.renderPass = result.presentRenderPass;
        presentInfo.attachmentCount = 1;
        presentInfo.pAttachments = &result.imageViews[i];
        presentInfo.width = result.swapchainExtent.width;
        presentInfo.height = result.swapchainExtent.height;
        presentInfo.layers = 1;
        require(vkCreateFramebuffer(params.device, &presentInfo, nullptr,
                                    &result.presentFramebuffers[i]),
                "vkCreateFramebuffer(present)");
    }
    result.commandBuffers.resize(result.images.size());
    VkCommandBufferAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateInfo.commandPool = params.commandPool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = result.commandBuffers.size();
    require(vkAllocateCommandBuffers(params.device, &allocateInfo,
                                     result.commandBuffers.data()),
            "vkAllocateCommandBuffers");
    result.imagesInFlight.assign(result.images.size(), VK_NULL_HANDLE);
    result.renderFinished.assign(result.images.size(), VK_NULL_HANDLE);
    VkSemaphoreCreateInfo presentSemaphore{};
    presentSemaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (auto& semaphore : result.renderFinished)
        require(vkCreateSemaphore(params.device, &presentSemaphore, nullptr, &semaphore),
                "vkCreateSemaphore(present)");

    LOG_INFO("Vulkan swapchain: " << extent->width << "x" << extent->height
             << ", " << imageCount << " images, format "
             << static_cast<int>(result.swapchainFormat) << ", "
             << (result.framebufferSrgb ? "hardware sRGB"
                                        : "shader gamma fallback")
             << ", surface transform " << static_cast<uint32_t>(info.preTransform));
    return result;
}

VulkanSwapchainBundle VulkanSwapchainBundle::create(
    const CreateParams& params, VulkanSwapchainBundle* presentation) {
    auto result = presentation ? std::move(*presentation) : createPresentation(params);
    if (!result.handle) return {};
    result.m_descriptorPool = params.descriptorPool;

    // ── Scene format and sample count ───────────────────────────────────
    const std::array<VkFormat, 3> sceneCandidates{
        VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_R16G16B16A16_SFLOAT,
        result.swapchainFormat};
    for (VkFormat candidate : sceneCandidates) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(params.physicalDevice, candidate,
                                            &properties);
        const VkFormatFeatureFlags required =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((properties.optimalTilingFeatures & required) != required) continue;
        result.sceneFormat = candidate;
        break;
    }
    result.surfaceDataEnabled = params.screenEffectDivisor > 0;
    if (result.surfaceDataEnabled) {
        VkFormatProperties surfaceProperties{};
        vkGetPhysicalDeviceFormatProperties(params.physicalDevice,
            result.surfaceFormat, &surfaceProperties);
        const VkFormatFeatureFlags required =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((surfaceProperties.optimalTilingFeatures & required) != required) {
            result.surfaceDataEnabled = false;
            LOG_WARN("RGBA16F surface data is unavailable; disabling BSL "
                     "screen-space effects");
        }
    }
    VkSampleCountFlagBits desired = params.maxSampleCount >=
            params.requestedSampleCount
        ? params.requestedSampleCount : params.maxSampleCount;
    while (desired > VK_SAMPLE_COUNT_1_BIT) {
        VkImageFormatProperties imageProperties{};
        const VkResult supported = vkGetPhysicalDeviceImageFormatProperties(
            params.physicalDevice, result.sceneFormat, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
            0, &imageProperties);
        bool surfaceSupported = true;
        if (result.surfaceDataEnabled) {
            VkImageFormatProperties surfaceImageProperties{};
            surfaceSupported = vkGetPhysicalDeviceImageFormatProperties(
                params.physicalDevice, result.surfaceFormat,
                VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                    VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                0, &surfaceImageProperties) == VK_SUCCESS &&
                (surfaceImageProperties.sampleCounts & desired) != 0;
        }
        if (supported == VK_SUCCESS && surfaceSupported &&
            (imageProperties.sampleCounts & desired) != 0)
            break;
        desired = desired == VK_SAMPLE_COUNT_4_BIT
            ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
    }
    result.sampleCount = desired;
    LOG_INFO("Vulkan scene target: format "
             << static_cast<int>(result.sceneFormat) << ", "
             << static_cast<uint32_t>(result.sampleCount) << "x MSAA");

    // ── Scene, color (MSAA), and depth resources ────────────────────────
    result.sceneImages.assign(result.images.size(), VK_NULL_HANDLE);
    result.sceneAllocations.assign(result.images.size(), VK_NULL_HANDLE);
    result.sceneImageViews.assign(result.images.size(), VK_NULL_HANDLE);
    VkImageCreateInfo sceneImageInfo{};
    sceneImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    sceneImageInfo.imageType = VK_IMAGE_TYPE_2D;
    sceneImageInfo.extent = {result.swapchainExtent.width,
                             result.swapchainExtent.height, 1};
    sceneImageInfo.mipLevels = 1;
    sceneImageInfo.arrayLayers = 1;
    sceneImageInfo.format = result.sceneFormat;
    sceneImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    sceneImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    sceneImageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT;
    sceneImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    sceneImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    for (size_t i = 0; i < result.images.size(); ++i) {
        require(vmaCreateImage(params.allocator, &sceneImageInfo,
                               &allocationInfo, &result.sceneImages[i],
                               &result.sceneAllocations[i], nullptr),
                "vmaCreateImage(scene)");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = result.sceneImages[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = result.sceneFormat;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        require(vkCreateImageView(params.device, &view, nullptr,
                                  &result.sceneImageViews[i]),
                "vkCreateImageView(scene)");
    }
    if (result.surfaceDataEnabled) {
        const auto createImageSet = [&](VkFormat format, VkExtent2D imageExtent,
                VkSampleCountFlagBits samples, VkImageUsageFlags usage,
                std::vector<VkImage>& images,
                std::vector<VmaAllocation>& allocations,
                std::vector<VkImageView>& views, const char* label) {
            images.assign(result.images.size(), VK_NULL_HANDLE);
            allocations.assign(result.images.size(), VK_NULL_HANDLE);
            views.assign(result.images.size(), VK_NULL_HANDLE);
            VkImageCreateInfo imageInfo = sceneImageInfo;
            imageInfo.format = format;
            imageInfo.extent = {imageExtent.width, imageExtent.height, 1};
            imageInfo.samples = samples;
            imageInfo.usage = usage;
            for (size_t i = 0; i < result.images.size(); ++i) {
                require(vmaCreateImage(params.allocator, &imageInfo,
                                       &allocationInfo, &images[i],
                                       &allocations[i], nullptr), label);
                VkImageViewCreateInfo view{};
                view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                view.image = images[i];
                view.viewType = VK_IMAGE_VIEW_TYPE_2D;
                view.format = format;
                view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                view.subresourceRange.levelCount = 1;
                view.subresourceRange.layerCount = 1;
                require(vkCreateImageView(params.device, &view, nullptr, &views[i]),
                        label);
            }
        };
        createImageSet(result.surfaceFormat, result.swapchainExtent,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            result.surfaceImages, result.surfaceAllocations,
            result.surfaceImageViews, "create surface data");
        if (result.sampleCount != VK_SAMPLE_COUNT_1_BIT) {
            createImageSet(result.surfaceFormat, result.swapchainExtent,
                result.sampleCount,
                VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT |
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                result.surfaceMsaaImages, result.surfaceMsaaAllocations,
                result.surfaceMsaaImageViews, "create MSAA surface data");
        }
        if(params.waterDepth){
            constexpr VkFormat format=VK_FORMAT_R16_SFLOAT;
            constexpr auto resolved=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
            constexpr auto msaa=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
            auto supports=[&](VkImageUsageFlags usage,VkSampleCountFlagBits samples){
                VkImageFormatProperties caps{};
                return vkGetPhysicalDeviceImageFormatProperties(params.physicalDevice,format,
                    VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,&caps)==VK_SUCCESS&&
                    (caps.sampleCounts&samples)!=0;
            };
            const bool multi=result.sampleCount!=VK_SAMPLE_COUNT_1_BIT;
            VkFormatProperties properties{};
            vkGetPhysicalDeviceFormatProperties(params.physicalDevice,format,&properties);
            if(supports(resolved,VK_SAMPLE_COUNT_1_BIT)&&(!multi||supports(msaa,result.sampleCount))&&
               (properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)){
                createImageSet(format,result.swapchainExtent,VK_SAMPLE_COUNT_1_BIT,resolved,
                    result.opaqueDistanceImages,result.opaqueDistanceAllocations,
                    result.opaqueDistanceImageViews,"opaque distance");
                if(multi)createImageSet(format,result.swapchainExtent,result.sampleCount,msaa,
                    result.opaqueDistanceMsaaImages,result.opaqueDistanceMsaaAllocations,
                    result.opaqueDistanceMsaaImageViews,"MSAA opaque distance");
                result.waterDepth=true;
            }else LOG_WARN("R16F water distance unavailable, using analytic fallback");
        }
        const uint32_t divisor = static_cast<uint32_t>(
            std::max(1, params.screenEffectDivisor));
        result.screenEffectExtent = {
            std::max(1u, result.swapchainExtent.width / divisor),
            std::max(1u, result.swapchainExtent.height / divisor)};
        createImageSet(result.surfaceFormat, result.screenEffectExtent,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            result.screenEffectImages, result.screenEffectAllocations,
            result.screenEffectImageViews, "create screen effects");
        result.voxelGiEnabled = params.voxelGiEnabled &&
            params.voxelGiImageViews && params.voxelGiUniformBuffer;
        if (result.voxelGiEnabled) {
            createImageSet(result.surfaceFormat, result.swapchainExtent,
                VK_SAMPLE_COUNT_1_BIT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                result.voxelGiAlbedoImages,
                result.voxelGiAlbedoAllocations,
                result.voxelGiAlbedoImageViews, "create voxel GI albedo");
            if (result.sampleCount != VK_SAMPLE_COUNT_1_BIT) {
                createImageSet(result.surfaceFormat, result.swapchainExtent,
                    result.sampleCount,
                    VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                    result.voxelGiAlbedoMsaaImages,
                    result.voxelGiAlbedoMsaaAllocations,
                    result.voxelGiAlbedoMsaaImageViews,
                    "create MSAA voxel GI albedo");
            }
            createImageSet(result.surfaceFormat, result.screenEffectExtent,
                VK_SAMPLE_COUNT_1_BIT,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                result.voxelGiHistoryImages,
                result.voxelGiHistoryAllocations,
                result.voxelGiHistoryImageViews, "create voxel GI history");
            createImageSet(result.surfaceFormat, result.screenEffectExtent,
                VK_SAMPLE_COUNT_1_BIT,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                result.voxelGiSurfaceHistoryImages,
                result.voxelGiSurfaceHistoryAllocations,
                result.voxelGiSurfaceHistoryImageViews,
                "create voxel GI surface history");
            result.voxelGiHistoryInitialized.assign(result.images.size(), false);
        }
    }
    result.bloomLevelCount = std::clamp(
        params.bloomLevels, 0,
        static_cast<int>(VulkanSwapchainBundle::MAX_BLOOM_LEVELS));
    for (int level = 0; level < result.bloomLevelCount; ++level) {
        const size_t levelIndex = static_cast<size_t>(level);
        const uint32_t divisor = 1u << static_cast<uint32_t>(level + 1);
        result.bloomExtents[levelIndex] = {
            std::max(1u, result.swapchainExtent.width / divisor),
            std::max(1u, result.swapchainExtent.height / divisor)};
        auto& images = result.bloomImages[levelIndex];
        auto& allocations = result.bloomAllocations[levelIndex];
        auto& views = result.bloomImageViews[levelIndex];
        images.assign(result.images.size(), VK_NULL_HANDLE);
        allocations.assign(result.images.size(), VK_NULL_HANDLE);
        views.assign(result.images.size(), VK_NULL_HANDLE);
        VkImageCreateInfo bloomInfo = sceneImageInfo;
        bloomInfo.extent = {result.bloomExtents[levelIndex].width,
                            result.bloomExtents[levelIndex].height, 1};
        for (size_t i = 0; i < result.images.size(); ++i) {
            require(vmaCreateImage(params.allocator, &bloomInfo,
                                   &allocationInfo, &images[i],
                                   &allocations[i], nullptr),
                    "vmaCreateImage(bloom)");
            VkImageViewCreateInfo view{};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = images[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = result.sceneFormat;
            view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            view.subresourceRange.levelCount = 1;
            view.subresourceRange.layerCount = 1;
            require(vkCreateImageView(params.device, &view, nullptr, &views[i]),
                    "vkCreateImageView(bloom)");
        }
    }
    result.depthFormat = findDepthFormat(params.physicalDevice);
    result.depthImages.assign(result.images.size(), VK_NULL_HANDLE);
    result.depthAllocations.assign(result.images.size(), VK_NULL_HANDLE);
    result.depthImageViews.assign(result.images.size(), VK_NULL_HANDLE);
    VkImageCreateInfo depthImageInfo{};
    depthImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    depthImageInfo.imageType = VK_IMAGE_TYPE_2D;
    depthImageInfo.extent = {result.swapchainExtent.width,
                             result.swapchainExtent.height, 1};
    depthImageInfo.mipLevels = 1;
    depthImageInfo.arrayLayers = 1;
    depthImageInfo.format = result.depthFormat;
    depthImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    depthImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthImageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    depthImageInfo.samples = result.sampleCount;
    depthImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    for (size_t i = 0; i < result.images.size(); ++i) {
        require(vmaCreateImage(params.allocator, &depthImageInfo,
                               &allocationInfo, &result.depthImages[i],
                               &result.depthAllocations[i], nullptr),
                "vmaCreateImage");
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = result.depthImages[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = result.depthFormat;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        require(vkCreateImageView(params.device, &viewInfo, nullptr,
                                  &result.depthImageViews[i]),
                "vkCreateImageView");
    }
    if (result.sampleCount != VK_SAMPLE_COUNT_1_BIT) {
        result.colorImages.assign(result.images.size(), VK_NULL_HANDLE);
        result.colorAllocations.assign(result.images.size(), VK_NULL_HANDLE);
        result.colorImageViews.assign(result.images.size(), VK_NULL_HANDLE);
        VkImageCreateInfo colorImageInfo{};
        colorImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        colorImageInfo.imageType = VK_IMAGE_TYPE_2D;
        colorImageInfo.extent = {result.swapchainExtent.width,
                                 result.swapchainExtent.height, 1};
        colorImageInfo.mipLevels = 1;
        colorImageInfo.arrayLayers = 1;
        colorImageInfo.format = result.sceneFormat;
        colorImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        colorImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        colorImageInfo.usage = VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        colorImageInfo.samples = result.sampleCount;
        colorImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        for (size_t i = 0; i < result.images.size(); ++i) {
            require(vmaCreateImage(params.allocator, &colorImageInfo,
                                   &allocationInfo, &result.colorImages[i],
                                   &result.colorAllocations[i], nullptr),
                    "vmaCreateImage");
            VkImageViewCreateInfo view{};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = result.colorImages[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = result.sceneFormat;
            view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            view.subresourceRange.levelCount = 1;
            view.subresourceRange.layerCount = 1;
            require(vkCreateImageView(params.device, &view, nullptr,
                                      &result.colorImageViews[i]),
                    "vkCreateImageView");
        }
    }

    // ── Render passes and pipelines ─────────────────────────────────────
    const VulkanPipelineFactory pipelineFactory(params.device, params.shaderRoot);
    SwapchainPipelineInputs pipelineInputs;
    pipelineInputs.chunkSetLayout = params.blockLayout;
    pipelineInputs.actorPass = params.actorPass;
    pipelineInputs.chunkFrameLayout = params.chunkFrameLayout;
    pipelineInputs.skyLayout = params.skyLayout;
    pipelineInputs.modelLayout = params.modelLayout;
    pipelineInputs.postLayout = params.postLayout;
    pipelineInputs.bloomLayout = params.bloomLayout;
    pipelineInputs.screenEffectLayout = params.screenEffectLayout;
    pipelineInputs.descriptorPool = params.descriptorPool;
    pipelineInputs.sceneFormat = result.sceneFormat;
    pipelineInputs.depthFormat = result.depthFormat;
    pipelineInputs.presentRenderPass = result.presentRenderPass;
    pipelineInputs.sampleCount = result.sampleCount;
    pipelineInputs.waterDepth=result.waterDepth;
    pipelineInputs.opaqueDistanceViews=&result.opaqueDistanceImageViews;
    pipelineInputs.surfaceDataEnabled = result.surfaceDataEnabled;
    pipelineInputs.sceneImageViews = &result.sceneImageViews;
    pipelineInputs.surfaceImageViews = &result.surfaceImageViews;
    pipelineInputs.voxelGiAlbedoImageViews = &result.voxelGiAlbedoImageViews;
    pipelineInputs.screenEffectImageViews = &result.screenEffectImageViews;
    pipelineInputs.voxelGiHistoryImageViews = &result.voxelGiHistoryImageViews;
    pipelineInputs.voxelGiSurfaceHistoryImageViews =
        &result.voxelGiSurfaceHistoryImageViews;
    pipelineInputs.voxelGiImageViews = params.voxelGiImageViews;
    pipelineInputs.voxelGiAuxBuffers = params.voxelGiAuxBuffers;
    pipelineInputs.voxelGiUniformBuffer = params.voxelGiUniformBuffer;
    pipelineInputs.voxelGiEnabled = result.voxelGiEnabled;
    pipelineInputs.screenEffectGiLayout = params.screenEffectGiLayout;
    pipelineInputs.bloomImageViews = &result.bloomImageViews;
    pipelineInputs.bloomLevels = result.bloomLevelCount;
    pipelineInputs.screenEffectDivisor = params.screenEffectDivisor;
    SwapchainPipelineOutputs pipelineOutputs;
    pipelineFactory.createSwapchainSet(pipelineInputs, pipelineOutputs);
    result.renderPass = pipelineOutputs.renderPass;
    result.pipelineLayout = pipelineOutputs.pipelineLayout;
    result.pipeline = pipelineOutputs.pipeline;
    result.translucentPipeline = pipelineOutputs.translucentPipeline;
    result.uiPipeline = pipelineOutputs.uiPipeline;
    result.postPipeline = pipelineOutputs.postPipeline;
    result.postPipelineLayout = pipelineOutputs.postPipelineLayout;
    result.postSampler = pipelineOutputs.postSampler;
    result.postDescriptorSets = std::move(pipelineOutputs.postDescriptorSets);
    result.screenEffectRenderPass = pipelineOutputs.screenEffectRenderPass;
    result.screenEffectPipelineLayout = pipelineOutputs.screenEffectPipelineLayout;
    result.screenEffectPipeline = pipelineOutputs.screenEffectPipeline;
    result.screenEffectDescriptorSets = std::move(
        pipelineOutputs.screenEffectDescriptorSets);
    result.bloomRenderPass = pipelineOutputs.bloomRenderPass;
    result.bloomPipelineLayout = pipelineOutputs.bloomPipelineLayout;
    result.bloomPipeline = pipelineOutputs.bloomPipeline;
    result.bloomDescriptorSets = std::move(
        pipelineOutputs.bloomDescriptorSets);
    result.basicPipeline = pipelineOutputs.basicPipeline;
    result.basicNoCullPipeline = pipelineOutputs.basicNoCullPipeline;
    result.basicNoDepthPipeline = pipelineOutputs.basicNoDepthPipeline;
    result.basicNoDepthNoCullPipeline =
        pipelineOutputs.basicNoDepthNoCullPipeline;
    result.modelPipelineLayout = pipelineOutputs.modelPipelineLayout;
    result.actorPipeline = pipelineOutputs.actorPipeline;
    result.modelOpaquePipeline = pipelineOutputs.modelOpaquePipeline;
    result.modelOpaqueDoubleSidedPipeline =
        pipelineOutputs.modelOpaqueDoubleSidedPipeline;
    result.modelBlendPipeline = pipelineOutputs.modelBlendPipeline;
    result.modelBlendDoubleSidedPipeline =
        pipelineOutputs.modelBlendDoubleSidedPipeline;
    result.wirePipelineLayout = pipelineOutputs.wirePipelineLayout;
    result.wirePipeline = pipelineOutputs.wirePipeline;
    result.particlePipelineLayout = pipelineOutputs.particlePipelineLayout;
    result.particlePipeline = pipelineOutputs.particlePipeline;
    result.skyPipelineLayout = pipelineOutputs.skyPipelineLayout;
    result.cloudPipelineLayout = pipelineOutputs.cloudPipelineLayout;
    result.skyPipeline = pipelineOutputs.skyPipeline;
    result.cloudPipeline = pipelineOutputs.cloudPipeline;

    // ── Framebuffers and command buffers ────────────────────────────────
    result.framebuffers.resize(result.imageViews.size());
    for (size_t i = 0; i < result.imageViews.size(); ++i) {
        const bool multisampled =
            result.sampleCount != VK_SAMPLE_COUNT_1_BIT;
        std::array<VkImageView, 9> attachments{
            multisampled ? result.colorImageViews[i] : result.sceneImageViews[i],
            result.depthImageViews[i],
            result.surfaceDataEnabled && !multisampled
                ? result.surfaceImageViews[i] : result.sceneImageViews[i],
            result.surfaceDataEnabled
                ? (multisampled ? result.surfaceMsaaImageViews[i]
                                : result.surfaceImageViews[i])
                : VK_NULL_HANDLE,
            result.surfaceDataEnabled ? result.surfaceImageViews[i]
                                      : VK_NULL_HANDLE,
            result.voxelGiEnabled
                ? (multisampled ? result.voxelGiAlbedoMsaaImageViews[i]
                                : result.voxelGiAlbedoImageViews[i])
                : VK_NULL_HANDLE,
            result.voxelGiEnabled ? result.voxelGiAlbedoImageViews[i]
                                  : VK_NULL_HANDLE};
        if (result.voxelGiEnabled && !multisampled)
            attachments[3] = result.voxelGiAlbedoImageViews[i];
        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = result.renderPass;
        framebufferInfo.attachmentCount = result.voxelGiEnabled
            ? (multisampled ? 7u : 4u)
            : result.surfaceDataEnabled
                ? (multisampled ? 5u : 3u) : (multisampled ? 3u : 2u);
        if(result.waterDepth){
            if(multisampled)attachments[framebufferInfo.attachmentCount++]=result.opaqueDistanceMsaaImageViews[i];
            attachments[framebufferInfo.attachmentCount++]=result.opaqueDistanceImageViews[i];
        }
        framebufferInfo.pAttachments = attachments.data();
        framebufferInfo.width = result.swapchainExtent.width;
        framebufferInfo.height = result.swapchainExtent.height;
        framebufferInfo.layers = 1;
        require(vkCreateFramebuffer(params.device, &framebufferInfo, nullptr,
                                    &result.framebuffers[i]),
                "vkCreateFramebuffer");

        if (result.surfaceDataEnabled) {
            if (result.screenEffectFramebuffers.empty())
                result.screenEffectFramebuffers.assign(
                    result.images.size(), VK_NULL_HANDLE);
            VkFramebufferCreateInfo screenFramebuffer{};
            screenFramebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            screenFramebuffer.renderPass = result.screenEffectRenderPass;
            screenFramebuffer.attachmentCount = 1;
            screenFramebuffer.pAttachments = &result.screenEffectImageViews[i];
            screenFramebuffer.width = result.screenEffectExtent.width;
            screenFramebuffer.height = result.screenEffectExtent.height;
            screenFramebuffer.layers = 1;
            require(vkCreateFramebuffer(params.device, &screenFramebuffer,
                        nullptr, &result.screenEffectFramebuffers[i]),
                    "vkCreateFramebuffer(screen effect)");
        }

        for (int level = 0; level < result.bloomLevelCount; ++level) {
            const size_t levelIndex = static_cast<size_t>(level);
            auto& bloomFramebuffers = result.bloomFramebuffers[levelIndex];
            if (bloomFramebuffers.empty())
                bloomFramebuffers.assign(result.images.size(), VK_NULL_HANDLE);
            VkFramebufferCreateInfo bloomFramebuffer{};
            bloomFramebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            bloomFramebuffer.renderPass = result.bloomRenderPass;
            bloomFramebuffer.attachmentCount = 1;
            bloomFramebuffer.pAttachments =
                &result.bloomImageViews[levelIndex][i];
            bloomFramebuffer.width = result.bloomExtents[levelIndex].width;
            bloomFramebuffer.height = result.bloomExtents[levelIndex].height;
            bloomFramebuffer.layers = 1;
            require(vkCreateFramebuffer(
                        params.device, &bloomFramebuffer, nullptr,
                        &bloomFramebuffers[i]),
                    "vkCreateFramebuffer(bloom)");
        }
    }
    return result;
}

void VulkanSwapchainBundle::destroy() {
    if (!m_device) return;
    if (!commandBuffers.empty() && m_commandPool)
        vkFreeCommandBuffers(m_device, m_commandPool, commandBuffers.size(),
                             commandBuffers.data());
    commandBuffers.clear();
    for (auto& sets : bloomDescriptorSets) {
        if (!sets.empty() && m_descriptorPool) {
            require(vkFreeDescriptorSets(
                        m_device, m_descriptorPool,
                        static_cast<uint32_t>(sets.size()), sets.data()),
                    "vkFreeDescriptorSets(bloom)");
        }
        sets.clear();
    }
    if (!screenEffectDescriptorSets.empty() && m_descriptorPool) {
        require(vkFreeDescriptorSets(m_device, m_descriptorPool,
                    static_cast<uint32_t>(screenEffectDescriptorSets.size()),
                    screenEffectDescriptorSets.data()),
                "vkFreeDescriptorSets(screen effect)");
    }
    screenEffectDescriptorSets.clear();
    if (!postDescriptorSets.empty() && m_descriptorPool) {
        require(vkFreeDescriptorSets(
                    m_device, m_descriptorPool,
                    static_cast<uint32_t>(postDescriptorSets.size()),
                    postDescriptorSets.data()),
                "vkFreeDescriptorSets(post)");
    }
    postDescriptorSets.clear();
    for (auto& levelFramebuffers : bloomFramebuffers) {
        for (VkFramebuffer framebuffer : levelFramebuffers)
            if (framebuffer) vkDestroyFramebuffer(m_device, framebuffer, nullptr);
        levelFramebuffers.clear();
    }
    for (VkFramebuffer framebuffer : screenEffectFramebuffers)
        if (framebuffer) vkDestroyFramebuffer(m_device, framebuffer, nullptr);
    screenEffectFramebuffers.clear();
    for (VkFramebuffer framebuffer : presentFramebuffers)
        if (framebuffer) vkDestroyFramebuffer(m_device, framebuffer, nullptr);
    presentFramebuffers.clear();
    for (VkFramebuffer framebuffer : framebuffers)
        if (framebuffer) vkDestroyFramebuffer(m_device, framebuffer, nullptr);
    framebuffers.clear();
    if (postPipeline) vkDestroyPipeline(m_device, postPipeline, nullptr);
    postPipeline = VK_NULL_HANDLE;
    if (postPipelineLayout)
        vkDestroyPipelineLayout(m_device, postPipelineLayout, nullptr);
    postPipelineLayout = VK_NULL_HANDLE;
    if (screenEffectPipeline)
        vkDestroyPipeline(m_device, screenEffectPipeline, nullptr);
    screenEffectPipeline = VK_NULL_HANDLE;
    if (screenEffectPipelineLayout)
        vkDestroyPipelineLayout(
            m_device, screenEffectPipelineLayout, nullptr);
    screenEffectPipelineLayout = VK_NULL_HANDLE;
    if (bloomPipeline) vkDestroyPipeline(m_device, bloomPipeline, nullptr);
    bloomPipeline = VK_NULL_HANDLE;
    if (bloomPipelineLayout)
        vkDestroyPipelineLayout(m_device, bloomPipelineLayout, nullptr);
    bloomPipelineLayout = VK_NULL_HANDLE;
    if (postSampler) vkDestroySampler(m_device, postSampler, nullptr);
    postSampler = VK_NULL_HANDLE;
    if (pipeline) vkDestroyPipeline(m_device, pipeline, nullptr);
    pipeline = VK_NULL_HANDLE;
    if (translucentPipeline)
        vkDestroyPipeline(m_device, translucentPipeline, nullptr);
    translucentPipeline = VK_NULL_HANDLE;
    for (VkPipeline* basic : {&basicPipeline, &basicNoCullPipeline,
            &basicNoDepthPipeline, &basicNoDepthNoCullPipeline}) {
        if (*basic) vkDestroyPipeline(m_device, *basic, nullptr);
        *basic = VK_NULL_HANDLE;
    }
    if (uiPipeline) vkDestroyPipeline(m_device, uiPipeline, nullptr);
    uiPipeline = VK_NULL_HANDLE;
    if (skyPipeline) vkDestroyPipeline(m_device, skyPipeline, nullptr);
    skyPipeline = VK_NULL_HANDLE;
    if (cloudPipeline) vkDestroyPipeline(m_device, cloudPipeline, nullptr);
    cloudPipeline = VK_NULL_HANDLE;
    if (wirePipeline) vkDestroyPipeline(m_device, wirePipeline, nullptr);
    wirePipeline = VK_NULL_HANDLE;
    for (VkPipeline* modelPipeline : {&actorPipeline, &modelOpaquePipeline,
            &modelOpaqueDoubleSidedPipeline, &modelBlendPipeline,
            &modelBlendDoubleSidedPipeline}) {
        if (*modelPipeline) vkDestroyPipeline(m_device, *modelPipeline, nullptr);
        *modelPipeline = VK_NULL_HANDLE;
    }
    if (particlePipeline) vkDestroyPipeline(m_device, particlePipeline, nullptr);
    particlePipeline = VK_NULL_HANDLE;
    if (particlePipelineLayout)
        vkDestroyPipelineLayout(m_device, particlePipelineLayout, nullptr);
    particlePipelineLayout = VK_NULL_HANDLE;
    if (skyPipelineLayout)
        vkDestroyPipelineLayout(m_device, skyPipelineLayout, nullptr);
    skyPipelineLayout = VK_NULL_HANDLE;
    if (cloudPipelineLayout)
        vkDestroyPipelineLayout(m_device, cloudPipelineLayout, nullptr);
    cloudPipelineLayout = VK_NULL_HANDLE;
    if (wirePipelineLayout)
        vkDestroyPipelineLayout(m_device, wirePipelineLayout, nullptr);
    wirePipelineLayout = VK_NULL_HANDLE;
    if (modelPipelineLayout)
        vkDestroyPipelineLayout(m_device, modelPipelineLayout, nullptr);
    modelPipelineLayout = VK_NULL_HANDLE;
    if (pipelineLayout) vkDestroyPipelineLayout(m_device, pipelineLayout, nullptr);
    pipelineLayout = VK_NULL_HANDLE;
    if (presentRenderPass)
        vkDestroyRenderPass(m_device, presentRenderPass, nullptr);
    presentRenderPass = VK_NULL_HANDLE;
    if (bloomRenderPass)
        vkDestroyRenderPass(m_device, bloomRenderPass, nullptr);
    bloomRenderPass = VK_NULL_HANDLE;
    if (screenEffectRenderPass)
        vkDestroyRenderPass(m_device, screenEffectRenderPass, nullptr);
    screenEffectRenderPass = VK_NULL_HANDLE;
    if (renderPass) vkDestroyRenderPass(m_device, renderPass, nullptr);
    renderPass = VK_NULL_HANDLE;
    for (VkImageView view : depthImageViews)
        if (view) vkDestroyImageView(m_device, view, nullptr);
    depthImageViews.clear();
    if (m_allocator) {
        for (size_t i = 0; i < depthImages.size(); ++i) {
            if (depthImages[i])
                vmaDestroyImage(m_allocator, depthImages[i], depthAllocations[i]);
        }
    }
    depthImages.clear();
    depthAllocations.clear();
    const auto destroyImageSet = [&](std::vector<VkImage>& images,
            std::vector<VmaAllocation>& allocations,
            std::vector<VkImageView>& views) {
        for (VkImageView view : views)
            if (view) vkDestroyImageView(m_device, view, nullptr);
        views.clear();
        if (m_allocator) {
            for (size_t i = 0; i < images.size(); ++i)
                if (images[i])
                    vmaDestroyImage(m_allocator, images[i], allocations[i]);
        }
        images.clear();
        allocations.clear();
    };
    destroyImageSet(opaqueDistanceImages,opaqueDistanceAllocations,opaqueDistanceImageViews);
    destroyImageSet(opaqueDistanceMsaaImages,opaqueDistanceMsaaAllocations,opaqueDistanceMsaaImageViews);
    destroyImageSet(surfaceImages, surfaceAllocations, surfaceImageViews);
    destroyImageSet(surfaceMsaaImages, surfaceMsaaAllocations,
                    surfaceMsaaImageViews);
    destroyImageSet(screenEffectImages, screenEffectAllocations,
                    screenEffectImageViews);
    destroyImageSet(voxelGiAlbedoImages, voxelGiAlbedoAllocations,
                    voxelGiAlbedoImageViews);
    destroyImageSet(voxelGiAlbedoMsaaImages, voxelGiAlbedoMsaaAllocations,
                    voxelGiAlbedoMsaaImageViews);
    destroyImageSet(voxelGiHistoryImages, voxelGiHistoryAllocations,
                    voxelGiHistoryImageViews);
    destroyImageSet(voxelGiSurfaceHistoryImages,
                    voxelGiSurfaceHistoryAllocations,
                    voxelGiSurfaceHistoryImageViews);
    voxelGiHistoryInitialized.clear();
    surfaceDataEnabled = false;
    waterDepth = false;
    voxelGiEnabled = false;
    for (size_t level = 0; level < MAX_BLOOM_LEVELS; ++level) {
        for (VkImageView view : bloomImageViews[level])
            if (view) vkDestroyImageView(m_device, view, nullptr);
        bloomImageViews[level].clear();
        if (m_allocator) {
            for (size_t i = 0; i < bloomImages[level].size(); ++i)
                if (bloomImages[level][i])
                    vmaDestroyImage(m_allocator, bloomImages[level][i],
                                    bloomAllocations[level][i]);
        }
        bloomImages[level].clear();
        bloomAllocations[level].clear();
    }
    bloomLevelCount = 0;
    for (VkImageView view : colorImageViews)
        if (view) vkDestroyImageView(m_device, view, nullptr);
    colorImageViews.clear();
    if (m_allocator) {
        for (size_t i = 0; i < colorImages.size(); ++i) {
            if (colorImages[i])
                vmaDestroyImage(m_allocator, colorImages[i], colorAllocations[i]);
        }
    }
    colorImages.clear();
    colorAllocations.clear();
    for (VkImageView view : sceneImageViews)
        if (view) vkDestroyImageView(m_device, view, nullptr);
    sceneImageViews.clear();
    if (m_allocator) {
        for (size_t i = 0; i < sceneImages.size(); ++i) {
            if (sceneImages[i])
                vmaDestroyImage(m_allocator, sceneImages[i], sceneAllocations[i]);
        }
    }
    sceneImages.clear();
    sceneAllocations.clear();
    for (VkImageView view : imageViews)
        if (view) vkDestroyImageView(m_device, view, nullptr);
    imageViews.clear();
    images.clear();
    imagesInFlight.clear();
    for (auto semaphore : renderFinished)
        if (semaphore) vkDestroySemaphore(m_device, semaphore, nullptr);
    renderFinished.clear();
    if (handle) vkDestroySwapchainKHR(m_device, handle, nullptr);
    handle = VK_NULL_HANDLE;
}

VulkanSwapchainBundle::VulkanSwapchainBundle(
    VulkanSwapchainBundle&& other) noexcept
    : handle(other.handle),
      swapchainFormat(other.swapchainFormat),
      captureSupported(other.captureSupported),
      sceneFormat(other.sceneFormat),
      surfaceFormat(other.surfaceFormat),
      depthFormat(other.depthFormat),
      framebufferSrgb(other.framebufferSrgb),
      swapchainExtent(other.swapchainExtent),
      sampleCount(other.sampleCount),
      images(std::move(other.images)),
      imageViews(std::move(other.imageViews)),
      colorImages(std::move(other.colorImages)),
      colorAllocations(std::move(other.colorAllocations)),
      colorImageViews(std::move(other.colorImageViews)),
      sceneImages(std::move(other.sceneImages)),
      sceneAllocations(std::move(other.sceneAllocations)),
      sceneImageViews(std::move(other.sceneImageViews)),
      depthImages(std::move(other.depthImages)),
      depthAllocations(std::move(other.depthAllocations)),
      depthImageViews(std::move(other.depthImageViews)),
      surfaceImages(std::move(other.surfaceImages)),
      surfaceAllocations(std::move(other.surfaceAllocations)),
      surfaceImageViews(std::move(other.surfaceImageViews)),
      surfaceMsaaImages(std::move(other.surfaceMsaaImages)),
      surfaceMsaaAllocations(std::move(other.surfaceMsaaAllocations)),
      surfaceMsaaImageViews(std::move(other.surfaceMsaaImageViews)),
      opaqueDistanceImages(std::move(other.opaqueDistanceImages)),
      opaqueDistanceAllocations(std::move(other.opaqueDistanceAllocations)),
      opaqueDistanceImageViews(std::move(other.opaqueDistanceImageViews)),
      opaqueDistanceMsaaImages(std::move(other.opaqueDistanceMsaaImages)),
      opaqueDistanceMsaaAllocations(std::move(other.opaqueDistanceMsaaAllocations)),
      opaqueDistanceMsaaImageViews(std::move(other.opaqueDistanceMsaaImageViews)),
      voxelGiAlbedoImages(std::move(other.voxelGiAlbedoImages)),
      voxelGiAlbedoAllocations(std::move(other.voxelGiAlbedoAllocations)),
      voxelGiAlbedoImageViews(std::move(other.voxelGiAlbedoImageViews)),
      voxelGiAlbedoMsaaImages(std::move(other.voxelGiAlbedoMsaaImages)),
      voxelGiAlbedoMsaaAllocations(
          std::move(other.voxelGiAlbedoMsaaAllocations)),
      voxelGiAlbedoMsaaImageViews(
          std::move(other.voxelGiAlbedoMsaaImageViews)),
      screenEffectExtent(other.screenEffectExtent),
      screenEffectImages(std::move(other.screenEffectImages)),
      screenEffectAllocations(std::move(other.screenEffectAllocations)),
      screenEffectImageViews(std::move(other.screenEffectImageViews)),
      voxelGiHistoryImages(std::move(other.voxelGiHistoryImages)),
      voxelGiHistoryAllocations(std::move(other.voxelGiHistoryAllocations)),
      voxelGiHistoryImageViews(std::move(other.voxelGiHistoryImageViews)),
      voxelGiSurfaceHistoryImages(
          std::move(other.voxelGiSurfaceHistoryImages)),
      voxelGiSurfaceHistoryAllocations(
          std::move(other.voxelGiSurfaceHistoryAllocations)),
      voxelGiSurfaceHistoryImageViews(
          std::move(other.voxelGiSurfaceHistoryImageViews)),
      voxelGiHistoryInitialized(std::move(other.voxelGiHistoryInitialized)),
      screenEffectFramebuffers(std::move(other.screenEffectFramebuffers)),
      surfaceDataEnabled(other.surfaceDataEnabled),
      waterDepth(other.waterDepth),
      voxelGiEnabled(other.voxelGiEnabled),
      bloomLevelCount(other.bloomLevelCount),
      bloomExtents(other.bloomExtents),
      bloomImages(std::move(other.bloomImages)),
      bloomAllocations(std::move(other.bloomAllocations)),
      bloomImageViews(std::move(other.bloomImageViews)),
      bloomFramebuffers(std::move(other.bloomFramebuffers)),
      bloomDescriptorSets(std::move(other.bloomDescriptorSets)),
      renderPass(other.renderPass),
      presentRenderPass(other.presentRenderPass),
      pipelineLayout(other.pipelineLayout),
      pipeline(other.pipeline),
      translucentPipeline(other.translucentPipeline),
      uiPipeline(other.uiPipeline),
      postPipeline(other.postPipeline),
      postPipelineLayout(other.postPipelineLayout),
      postSampler(other.postSampler),
      postDescriptorSets(std::move(other.postDescriptorSets)),
      screenEffectRenderPass(other.screenEffectRenderPass),
      screenEffectPipelineLayout(other.screenEffectPipelineLayout),
      screenEffectPipeline(other.screenEffectPipeline),
      screenEffectDescriptorSets(std::move(other.screenEffectDescriptorSets)),
      bloomRenderPass(other.bloomRenderPass),
      bloomPipelineLayout(other.bloomPipelineLayout),
      bloomPipeline(other.bloomPipeline),
      basicPipeline(other.basicPipeline),
      basicNoCullPipeline(other.basicNoCullPipeline),
      basicNoDepthPipeline(other.basicNoDepthPipeline),
      basicNoDepthNoCullPipeline(other.basicNoDepthNoCullPipeline),
      modelPipelineLayout(other.modelPipelineLayout),
      actorPipeline(other.actorPipeline),
      modelOpaquePipeline(other.modelOpaquePipeline),
      modelOpaqueDoubleSidedPipeline(other.modelOpaqueDoubleSidedPipeline),
      modelBlendPipeline(other.modelBlendPipeline),
      modelBlendDoubleSidedPipeline(other.modelBlendDoubleSidedPipeline),
      wirePipelineLayout(other.wirePipelineLayout),
      wirePipeline(other.wirePipeline),
      particlePipelineLayout(other.particlePipelineLayout),
      particlePipeline(other.particlePipeline),
      skyPipelineLayout(other.skyPipelineLayout),
      cloudPipelineLayout(other.cloudPipelineLayout),
      skyPipeline(other.skyPipeline),
      cloudPipeline(other.cloudPipeline),
      framebuffers(std::move(other.framebuffers)),
      presentFramebuffers(std::move(other.presentFramebuffers)),
      commandBuffers(std::move(other.commandBuffers)),
      imagesInFlight(std::move(other.imagesInFlight)),
      renderFinished(std::move(other.renderFinished)),
      m_device(other.m_device),
      m_allocator(other.m_allocator),
      m_commandPool(other.m_commandPool),
      m_descriptorPool(other.m_descriptorPool) {
    other.handle = VK_NULL_HANDLE;
    other.m_device = VK_NULL_HANDLE;
    other.m_allocator = VK_NULL_HANDLE;
    other.m_commandPool = VK_NULL_HANDLE;
    other.m_descriptorPool = VK_NULL_HANDLE;
}

VulkanSwapchainBundle& VulkanSwapchainBundle::operator=(
    VulkanSwapchainBundle&& other) noexcept {
    if (this == &other) return *this;
    destroy();
    handle = other.handle;
    swapchainFormat = other.swapchainFormat;
    captureSupported = other.captureSupported;
    sceneFormat = other.sceneFormat;
    surfaceFormat = other.surfaceFormat;
    depthFormat = other.depthFormat;
    framebufferSrgb = other.framebufferSrgb;
    swapchainExtent = other.swapchainExtent;
    sampleCount = other.sampleCount;
    images = std::move(other.images);
    imageViews = std::move(other.imageViews);
    colorImages = std::move(other.colorImages);
    colorAllocations = std::move(other.colorAllocations);
    colorImageViews = std::move(other.colorImageViews);
    sceneImages = std::move(other.sceneImages);
    sceneAllocations = std::move(other.sceneAllocations);
    sceneImageViews = std::move(other.sceneImageViews);
    depthImages = std::move(other.depthImages);
    depthAllocations = std::move(other.depthAllocations);
    depthImageViews = std::move(other.depthImageViews);
    surfaceImages = std::move(other.surfaceImages);
    surfaceAllocations = std::move(other.surfaceAllocations);
    surfaceImageViews = std::move(other.surfaceImageViews);
    surfaceMsaaImages = std::move(other.surfaceMsaaImages);
    surfaceMsaaAllocations = std::move(other.surfaceMsaaAllocations);
    surfaceMsaaImageViews = std::move(other.surfaceMsaaImageViews);
    opaqueDistanceImages = std::move(other.opaqueDistanceImages);
    opaqueDistanceAllocations = std::move(other.opaqueDistanceAllocations);
    opaqueDistanceImageViews = std::move(other.opaqueDistanceImageViews);
    opaqueDistanceMsaaImages = std::move(other.opaqueDistanceMsaaImages);
    opaqueDistanceMsaaAllocations = std::move(other.opaqueDistanceMsaaAllocations);
    opaqueDistanceMsaaImageViews = std::move(other.opaqueDistanceMsaaImageViews);
    screenEffectExtent = other.screenEffectExtent;
    screenEffectImages = std::move(other.screenEffectImages);
    screenEffectAllocations = std::move(other.screenEffectAllocations);
    screenEffectImageViews = std::move(other.screenEffectImageViews);
    voxelGiAlbedoImages = std::move(other.voxelGiAlbedoImages);
    voxelGiAlbedoAllocations = std::move(other.voxelGiAlbedoAllocations);
    voxelGiAlbedoImageViews = std::move(other.voxelGiAlbedoImageViews);
    voxelGiAlbedoMsaaImages = std::move(other.voxelGiAlbedoMsaaImages);
    voxelGiAlbedoMsaaAllocations =
        std::move(other.voxelGiAlbedoMsaaAllocations);
    voxelGiAlbedoMsaaImageViews =
        std::move(other.voxelGiAlbedoMsaaImageViews);
    voxelGiHistoryImages = std::move(other.voxelGiHistoryImages);
    voxelGiHistoryAllocations = std::move(other.voxelGiHistoryAllocations);
    voxelGiHistoryImageViews = std::move(other.voxelGiHistoryImageViews);
    voxelGiSurfaceHistoryImages =
        std::move(other.voxelGiSurfaceHistoryImages);
    voxelGiSurfaceHistoryAllocations =
        std::move(other.voxelGiSurfaceHistoryAllocations);
    voxelGiSurfaceHistoryImageViews =
        std::move(other.voxelGiSurfaceHistoryImageViews);
    voxelGiHistoryInitialized = std::move(other.voxelGiHistoryInitialized);
    screenEffectFramebuffers = std::move(other.screenEffectFramebuffers);
    surfaceDataEnabled = other.surfaceDataEnabled;
    waterDepth = other.waterDepth;
    voxelGiEnabled = other.voxelGiEnabled;
    bloomLevelCount = other.bloomLevelCount;
    bloomExtents = other.bloomExtents;
    bloomImages = std::move(other.bloomImages);
    bloomAllocations = std::move(other.bloomAllocations);
    bloomImageViews = std::move(other.bloomImageViews);
    bloomFramebuffers = std::move(other.bloomFramebuffers);
    bloomDescriptorSets = std::move(other.bloomDescriptorSets);
    renderPass = other.renderPass;
    presentRenderPass = other.presentRenderPass;
    pipelineLayout = other.pipelineLayout;
    pipeline = other.pipeline;
    translucentPipeline = other.translucentPipeline;
    uiPipeline = other.uiPipeline;
    postPipeline = other.postPipeline;
    postPipelineLayout = other.postPipelineLayout;
    postSampler = other.postSampler;
    postDescriptorSets = std::move(other.postDescriptorSets);
    screenEffectRenderPass = other.screenEffectRenderPass;
    screenEffectPipelineLayout = other.screenEffectPipelineLayout;
    screenEffectPipeline = other.screenEffectPipeline;
    screenEffectDescriptorSets = std::move(other.screenEffectDescriptorSets);
    bloomRenderPass = other.bloomRenderPass;
    bloomPipelineLayout = other.bloomPipelineLayout;
    bloomPipeline = other.bloomPipeline;
    basicPipeline = other.basicPipeline;
    basicNoCullPipeline = other.basicNoCullPipeline;
    basicNoDepthPipeline = other.basicNoDepthPipeline;
    basicNoDepthNoCullPipeline = other.basicNoDepthNoCullPipeline;
    modelPipelineLayout = other.modelPipelineLayout;
    actorPipeline = other.actorPipeline;
    modelOpaquePipeline = other.modelOpaquePipeline;
    modelOpaqueDoubleSidedPipeline = other.modelOpaqueDoubleSidedPipeline;
    modelBlendPipeline = other.modelBlendPipeline;
    modelBlendDoubleSidedPipeline = other.modelBlendDoubleSidedPipeline;
    wirePipelineLayout = other.wirePipelineLayout;
    wirePipeline = other.wirePipeline;
    particlePipelineLayout = other.particlePipelineLayout;
    particlePipeline = other.particlePipeline;
    skyPipelineLayout = other.skyPipelineLayout;
    cloudPipelineLayout = other.cloudPipelineLayout;
    skyPipeline = other.skyPipeline;
    cloudPipeline = other.cloudPipeline;
    framebuffers = std::move(other.framebuffers);
    presentFramebuffers = std::move(other.presentFramebuffers);
    commandBuffers = std::move(other.commandBuffers);
    imagesInFlight = std::move(other.imagesInFlight);
    renderFinished = std::move(other.renderFinished);
    m_device = other.m_device;
    m_allocator = other.m_allocator;
    m_commandPool = other.m_commandPool;
    m_descriptorPool = other.m_descriptorPool;
    other.handle = VK_NULL_HANDLE;
    other.m_device = VK_NULL_HANDLE;
    other.m_allocator = VK_NULL_HANDLE;
    other.m_commandPool = VK_NULL_HANDLE;
    other.m_descriptorPool = VK_NULL_HANDLE;
    return *this;
}

}  // namespace vkp
