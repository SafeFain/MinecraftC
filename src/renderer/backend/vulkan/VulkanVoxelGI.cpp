#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "core/AssetStore.h"
#include "debug/Log.h"

using vkhelp::require;
using vkp::VoxelGiScreenUniforms;
using vkp::VoxelGiInjectConstants;

VoxelGiConfig VulkanRenderer::Impl::effectiveVoxelGiConfig() const {
    auto config = diagnosticGiConfig.value_or(voxelGiConfig(visualQuality, enhancedVisualSettings));
    config.enabled = config.enabled && independentBlend;
    return config;
}

void VulkanRenderer::Impl::applyVoxelGiConfigChange(const VoxelGiConfig& before,
                              const VoxelGiConfig& after) {
    const auto change = voxelGiConfigChange(before, after);
    if (change.resetCache) {
        voxelGiCache.reset();
        voxelGiUpdates.clear();
    }
    if (change.resetHistory) ++voxelGiHistoryRevision;
}

void VulkanRenderer::Impl::configureVisualQuality(VisualQuality quality) {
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

void VulkanRenderer::Impl::configureEnhancedVisuals(bool enabled) {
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

void VulkanRenderer::Impl::configureEnhancedVisualSettings(const EnhancedVisualSettings& settings) {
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

void VulkanRenderer::Impl::beginVoxelGiFrame(const glm::dvec3& camera, uint64_t sceneId) {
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

void VulkanRenderer::Impl::submitVoxelGiChunk(const Chunk& chunk) {
    if (voxelGiRuntime.active) voxelGiCache.submit(chunk);
}

void VulkanRenderer::Impl::endVoxelGiFrame() {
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

VkShaderModule VulkanRenderer::Impl::loadVoxelGiShader(const std::string& name) {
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

VulkanRenderer::Impl::VoxelGiImage VulkanRenderer::Impl::createVoxelGiImage(VkFormat format, uint32_t resolution,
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

void VulkanRenderer::Impl::destroyVoxelGiImage(VoxelGiImage& image) {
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

void VulkanRenderer::Impl::destroyVoxelGiResources() {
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

void VulkanRenderer::Impl::ensureVoxelGiResources(const VoxelGiConfig& config) {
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

VoxelGiInjectConstants VulkanRenderer::Impl::voxelGiInjectionConstants() const {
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

void VulkanRenderer::Impl::prepareVoxelGiUploads() {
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

void VulkanRenderer::Impl::prepareVoxelGiUniform(uint32_t imageIndex) {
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

void VulkanRenderer::Impl::recordVoxelGiInjection(VkCommandBuffer command) {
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
