#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "debug/Log.h"
#include "plugins/Runtime.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

using vkp::UiConstants;
using vkp::PostConstants;
using vkp::BloomConstants;

PostConstants VulkanRenderer::Impl::buildPostConstants() const {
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

void VulkanRenderer::Impl::recordScreenEffectPass(VkCommandBuffer command, uint32_t imageIndex) {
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

void VulkanRenderer::Impl::recordBloomPasses(VkCommandBuffer command, uint32_t imageIndex) {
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

void VulkanRenderer::Impl::prepareMenuGlass() {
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

void VulkanRenderer::Impl::beginPresent(VkCommandBuffer command, uint32_t imageIndex) {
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

void VulkanRenderer::Impl::recordPostPass(VkCommandBuffer command, uint32_t imageIndex) {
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

void VulkanRenderer::Impl::recordUiPass(VkCommandBuffer command, uint32_t imageIndex) {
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
