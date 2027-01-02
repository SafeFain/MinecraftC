#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "plugins/Runtime.h"

using vkp::FrameUniforms;
using vkp::ShadowConstants;
using vkp::ParticleUniforms;
using vkp::CloudUniforms;
using vkp::WireUniforms;

namespace {
// chunk.frag clamps the owning position to the tile interior. When a
// transition grid contains that entire interval its test is constant for
// every fragment, including seam walls. Keep radial cuts and borderline
// float comparisons in the shader. Plugin draws and fog use the full list.
bool outsideLodBand(const DrawCommand& draw) {
    const auto& grids = draw.lodWorldOriginAndGrids;
    const glm::vec2 origin(draw.model[3].x, draw.model[3].z);
    const glm::vec2 phase(grids.x, grids.z);
    const float tile = grids.y > 0.0f ? grids.y : 16.0f;
    const auto rejected = [&](float grid, float limit, bool inner) {
        if (grid < tile || grid > 4096.0f) return false;
        const glm::vec2 base = glm::floor(phase / grid) * grid;
        if (glm::any(glm::greaterThan(phase + tile, base + grid))) return false;
        const float distance = glm::length(origin + (base + 0.5f * grid) - phase);
        return inner ? distance < limit - 0.01f : distance > limit + 0.01f;
    };
    return rejected(grids.y, draw.lodMinimumDistance, true) ||
           rejected(grids.w, draw.lodMaximumDistance, false);
}
}

void VulkanRenderer::Impl::recordShadowPass(VkCommandBuffer command) {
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
                vkCmdBindIndexBuffer(command,index,0,mesh.indexType);
                ShadowConstants constants;
                constants.lightMvp=shadowCascades.lightViewProjection[cascade]*submission.model;
                constants.atlasParams.x=static_cast<float>(submittedShadowAtlasTiles);
                constants.atlasParams.y=submittedChunkEnvironment.shadowOptions.w;
                vkCmdPushConstants(command,shadow.shadowPipelineLayout,
                    VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,sizeof(constants),&constants);
                const uint32_t first = arena ? mesh.firstIndex() + mesh.shadowFirst :
                    static_cast<uint32_t>(submission.mesh->shadowCasterIndexOffset);
                const int32_t vertexBase=arena?static_cast<int32_t>(
                    mesh.vertexOffset/sizeof(MeshVertex)):0;
                const auto& sections = mesh.shadowFirst == 0
                    ? mesh.opaqueSections : mesh.shadowSections;
                sections.draw(constants.lightMvp,
                    static_cast<uint32_t>(submission.mesh->shadowCasterIndexCount), 0.01f,
                    [&](uint32_t start, uint32_t count) {
                        vkCmdDrawIndexed(command, count, 1, first + start, vertexBase, 0);
                        ++performance.drawCalls;
                    });
            }
        }
        if(pluginBackend&&Plugins::runtimeFault().empty())pluginBackend->record(command,shadow.shadowRenderPass,VK_SAMPLE_COUNT_1_BIT,MC_RENDER_SHADOWS,0,true);
        vkCmdEndRenderPass(command);
    }
}

void VulkanRenderer::Impl::drawModels(VkCommandBuffer command,bool depthOnly,bool blended,bool viewModel) {
    if (viewModel ? !hasViewModels : !hasWorldModels) return;
    const VkDeviceSize offset=0;
    if(!depthOnly&&!modelBatches.empty())
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,
            2,1,&chunkBuffers[currentFrame].descriptorSet,0,nullptr);
    VkPipeline boundModelPipeline=VK_NULL_HANDLE;
    VkDescriptorSet boundEmission=VK_NULL_HANDLE;
    VkDescriptorSet boundModelMaterial=VK_NULL_HANDLE, boundModelFrame=VK_NULL_HANDLE;
    VkBuffer boundModelVertex=VK_NULL_HANDLE,boundModelIndex=VK_NULL_HANDLE;
    if(viewModel || !pluginReplaces(MC_RENDER_ENTITIES)) for(const auto& batch:modelBatches) {
        if(batch.blended!=blended || batch.viewModel!=viewModel)continue;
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
        const auto textureMaterial=batch.skinMaterial ? batch.skinMaterial : texture>=0 && static_cast<size_t>(texture)<resource.textureMaterials.size()?resource.textureMaterials[texture]:modelFallbackMaterial;
        const auto descriptor=materials.find(textureMaterial.value); if(descriptor==materials.end()) continue;
        if(boundModelMaterial!=descriptor->second.descriptorSet) {
            boundModelMaterial=descriptor->second.descriptorSet;
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,0,1,&boundModelMaterial,0,nullptr);++performance.descriptorBinds;
        }
        if(!depthOnly) {
            const int index=material.emissiveTexture;
            const auto handle=index>=0 && size_t(index)<resource.textureMaterials.size()
                ? resource.textureMaterials[index] : modelFallbackMaterial;
            const auto mask=materials.find(handle.value);
            if(mask==materials.end()) continue;
            if(boundEmission!=mask->second.descriptorSet) {
                boundEmission=mask->second.descriptorSet;
                vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,
                                        3,1,&boundEmission,0,nullptr);
                ++performance.descriptorBinds;
            }
        }
        const auto frameSet=modelBuffers[currentFrame].pages[batch.page].descriptorSet;
        if(boundModelFrame!=frameSet) {
            boundModelFrame=frameSet;vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,swapchain.modelPipelineLayout,1,1,&frameSet,0,nullptr);++performance.descriptorBinds;
        }
        vkCmdDrawIndexed(command,primitive.indexCount,batch.count,0,0,batch.first);
        ++performance.drawCalls;++performance.modelDrawCalls;
    }
}

void VulkanRenderer::Impl::recordActorShadows(VkCommandBuffer command) {
    const bool draw=submittedChunkEnvironment.actorRange.x>0 && hasWorldModels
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

void VulkanRenderer::Impl::recordScenePass(VkCommandBuffer command, uint32_t imageIndex) {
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
    VkIndexType boundIndexType = VK_INDEX_TYPE_UINT32;
    const auto drawBasicSubmissions = [&](const std::vector<DrawCommand>& draws, bool viewModel=false) {
    for (const DrawCommand& draw : draws) {
        const auto meshIt = meshes.find(draw.mesh.value);
        const auto materialIt = materials.find(draw.material.value);
        if (meshIt == meshes.end() || materialIt == materials.end()) continue;
        const GpuMesh& mesh = meshIt->second;
        const GpuMaterial& material = materialIt->second;
        if (draw.lod && draw.lodMaximumDistance > 0.0f &&
            material.desc.pipeline != MaterialPipeline::UnlitTextured && outsideLodBand(draw))
            continue;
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
        if (boundIndexBuffer != indexBuffer || boundIndexType != mesh.indexType) {
            vkCmdBindIndexBuffer(command, indexBuffer, 0, mesh.indexType);
            boundIndexBuffer = indexBuffer;
            boundIndexType = mesh.indexType;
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
        const uint32_t firstIndex = mesh.firstIndex() + draw.firstIndex;
        const int32_t vertexBase = arenaMesh
            ? static_cast<int32_t>(mesh.vertexOffset / sizeof(MeshVertex))
            : 0;
        const auto issue = [&](uint32_t start, uint32_t length) {
            vkCmdDrawIndexed(command, length, 1, firstIndex + start, vertexBase, 0);
            ++performance.drawCalls;
        };
        if (arenaMesh && !draw.lod && !viewModel && draw.firstIndex == 0 &&
            material.desc.pipeline == MaterialPipeline::ChunkOpaqueCutout) {
            // Bound the maximum horizontal plant displacement from chunk.vert.
            const float wind = (0.026f + 0.048f * std::abs(submittedChunkEnvironment.weatherParams.y)) *
                (1.0f + 0.65f * std::abs(submittedChunkEnvironment.visualParams.x));
            mesh.opaqueSections.draw(constants.modelViewProjection, count, wind + 0.01f, issue);
        } else {
            issue(0, count);
        }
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
        // Sky and clouds only write scene color and depth. Without far
        // terrain or plugin passes the auxiliary attachments are still clear.
        if (!submittedLodDraws.empty() || pluginBackend) {
            const auto clearColor = [&](uint32_t index) {
                clears[clearCount].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                clears[clearCount++].colorAttachment = index;
            };
            if (swapchain.surfaceDataEnabled) clearColor(1);
            if (swapchain.voxelGiEnabled) clearColor(2);
            if (swapchain.waterDepth) clearColor(3);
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
    if (hasViewModels || !submittedViewModels.empty()) {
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
        // Camera-space skins and held meshes share one freshly cleared depth buffer.
        drawModels(command,false,false,true);
        drawBasicSubmissions(submittedViewModels,true);
        drawModels(command,false,true,true);
    }
    vkCmdEndRenderPass(command);
}
