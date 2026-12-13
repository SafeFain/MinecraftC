#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "core/Window.h"
#include "renderer/backend/vulkan/VulkanStartup.h"
#include "plugins/Runtime.h"
#include "debug/Log.h"

using vkhelp::require;

void VulkanRenderer::Impl::recordDiagnosticCapture(VkCommandBuffer command, uint32_t imageIndex) {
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

void VulkanRenderer::Impl::createTimingPools() {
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

void VulkanRenderer::Impl::timestamp(VkCommandBuffer command, uint32_t query,
               VkPipelineStageFlagBits stage) {
    if (timingPools[currentFrame])
        vkCmdWriteTimestamp(command, stage, timingPools[currentFrame], query);
}

void VulkanRenderer::Impl::readTimingPool() {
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

void VulkanRenderer::Impl::createSwapchain() {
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

void VulkanRenderer::Impl::recordCommandBuffer(uint32_t imageIndex) {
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

void VulkanRenderer::Impl::recordStartup(uint32_t imageIndex, double seconds) {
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

bool VulkanRenderer::Impl::drawFrame(std::optional<double> startupTime) {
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

void VulkanRenderer::Impl::recreateSwapchain() {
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

void VulkanRenderer::Impl::suspendPresentation() {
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

void VulkanRenderer::Impl::resumePresentation() {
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
