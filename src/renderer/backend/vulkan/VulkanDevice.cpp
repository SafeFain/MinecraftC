#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "core/Window.h"
#include "debug/Log.h"
#include <set>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

using vkhelp::require;
using vkhelp::QueueFamilies;
using vkhelp::findQueueFamilies;
using vkhelp::supportsDeviceExtension;
#if defined(__APPLE__)
using vkhelp::supportsInstanceExtension;
#endif
using vkhelp::supportsSwapchain;
using vkhelp::loadRgbaTexture;

VulkanRenderer::Impl::Impl(Window& owner, std::filesystem::path root, bool startup)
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

void VulkanRenderer::Impl::createGameResources() {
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

VulkanRenderer::Impl::~Impl() { cleanup(); }

void VulkanRenderer::Impl::createInstance() {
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

void VulkanRenderer::Impl::pickPhysicalDevice() {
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

void VulkanRenderer::Impl::createDevice() {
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

void VulkanRenderer::Impl::createAllocator() {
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

void VulkanRenderer::Impl::createCommandPool() {
    VkCommandPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT |
                 VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    info.queueFamilyIndex = graphicsFamily;
    require(vkCreateCommandPool(device, &info, nullptr, &commandPool),
            "vkCreateCommandPool");
}

void VulkanRenderer::Impl::cleanup() {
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
