#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "debug/Log.h"
#include "plugins/Runtime.h"
#include "plugins/ContentQueries.h"
#include "renderer/backend/vulkan/VulkanIndexRebase.h"
#include <map>

using vkhelp::require;
using vkp::ModelEnvironment;
using vkp::ModelGpuInstance;

void VulkanRenderer::Impl::prepareUiBuffers() {
    size_t vertexCount = 0, indexCount = 0;
    for (const auto& batch : submittedUi) {
        vertexCount += batch.vertices.size();
        indexCount += batch.indices.size();
    }
    if (vertexCount == 0 || indexCount == 0) return;
    UiFrameBuffers& buffers = uiBuffers[currentFrame];
    auto grow = [&](Buffer& buffer, size_t& capacity, size_t required,
                    size_t elementSize, VkBufferUsageFlags usage) {
        if (capacity >= required) return;
        destroyBuffer(buffer);
        capacity = std::max(required, capacity ? capacity * 2 : size_t{4096});
        buffer = createBuffer(capacity * elementSize, usage,
            VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT);
    };
    grow(buffers.vertex, buffers.vertexCapacity, vertexCount,
         sizeof(UiMeshVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    grow(buffers.index, buffers.indexCapacity, indexCount,
         sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    auto* vertices = static_cast<UiMeshVertex*>(buffers.vertex.mapped);
    auto* indices = static_cast<uint32_t*>(buffers.index.mapped);
    size_t vertexOffset = 0, indexOffset = 0;
    for (const auto& batch : submittedUi) {
        std::copy(batch.vertices.begin(), batch.vertices.end(),
                  vertices + vertexOffset);
        if (vertexOffset > std::numeric_limits<uint32_t>::max())
            throw std::overflow_error("Vulkan UI vertex base exceeds uint32_t");
        const uint32_t vertexBase = static_cast<uint32_t>(vertexOffset);
        for (size_t index = 0; index < batch.indices.size(); ++index)
            indices[indexOffset + index] = rebaseVulkanIndex(
                batch.indices[index], vertexBase);
        vertexOffset += batch.vertices.size();
        indexOffset += batch.indices.size();
    }
    require(vmaFlushAllocation(allocator,buffers.vertex.allocation,0,
                vertexCount*sizeof(UiMeshVertex)),"vmaFlushAllocation");
    require(vmaFlushAllocation(allocator,buffers.index.allocation,0,
                indexCount*sizeof(uint32_t)),"vmaFlushAllocation");
}

void VulkanRenderer::Impl::prepareBufferUploads() {
    preparedBufferCopies.clear();
    preparedImageCopies.clear();
    if (pendingBufferUploads.empty() && pendingImageUploads.empty()) return;
    VkDeviceSize required = 0;
    for (const PendingBufferUpload& upload : pendingBufferUploads) {
        required = (required + 15u) & ~VkDeviceSize{15u};
        required += upload.bytes.size();
    }
    for (const PendingImageUpload& upload : pendingImageUploads) {
        required = (required + 15u) & ~VkDeviceSize{15u};
        required += upload.bytes.size();
    }
    UploadFrameBuffer& frame = uploadBuffers[currentFrame];
    if (frame.capacity < required) {
        destroyBuffer(frame.staging);
        frame.capacity = std::max(required,
            frame.capacity ? frame.capacity * 2 : VkDeviceSize{4u * 1024u * 1024u});
        frame.staging = createBuffer(frame.capacity,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT);
        LOG_INFO("Vulkan upload staging capacity: " << frame.capacity << " bytes");
    }
    VkDeviceSize offset = 0;
    for (const PendingBufferUpload& upload : pendingBufferUploads) {
        offset = (offset + 15u) & ~VkDeviceSize{15u};
        std::memcpy(static_cast<uint8_t*>(frame.staging.mapped) + offset,
                    upload.bytes.data(), upload.bytes.size());
        preparedBufferCopies.push_back({upload.destination, offset,
            upload.destinationOffset,
            static_cast<VkDeviceSize>(upload.bytes.size()),upload.regions});
        for (auto& region : preparedBufferCopies.back().regions) region.srcOffset += offset;
        offset += upload.bytes.size();
    }
    for (const PendingImageUpload& upload : pendingImageUploads) {
        offset = (offset + 15u) & ~VkDeviceSize{15u};
        std::memcpy(static_cast<uint8_t*>(frame.staging.mapped) + offset,
                    upload.bytes.data(), upload.bytes.size());
        PreparedImageCopy prepared;
        prepared.destination = upload.destination;
        prepared.mipLevels = upload.mipLevels;
        prepared.regions = upload.regions;
        prepared.oldLayout = upload.oldLayout;
        prepared.finalLayout = upload.finalLayout;
        for (VkBufferImageCopy& region : prepared.regions)
            region.bufferOffset += offset;
        preparedImageCopies.push_back(std::move(prepared));
        offset += upload.bytes.size();
    }
    require(vmaFlushAllocation(allocator, frame.staging.allocation, 0, offset),
            "vmaFlushAllocation");
    performance.uploadBytes = static_cast<uint64_t>(offset);
    pendingBufferUploads.clear();
    pendingImageUploads.clear();
}

void VulkanRenderer::Impl::prepareParticleBuffer() {
    if (submittedParticles.empty()) return;
    ParticleFrameBuffer& frame=particleBuffers[currentFrame];
    if(frame.capacity<submittedParticles.size()){
        destroyBuffer(frame.instance);
        const size_t doubled=frame.capacity?frame.capacity*2:size_t{256};
        frame.capacity=std::min(ParticleSystem::MAX_PARTICLES,
            std::max(submittedParticles.size(),doubled));
        frame.instance=createBuffer(
            frame.capacity*sizeof(ParticleRenderData),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|
                VMA_ALLOCATION_CREATE_MAPPED_BIT);
    }
    const VkDeviceSize bytes=
        submittedParticles.size()*sizeof(ParticleRenderData);
    std::memcpy(frame.instance.mapped,submittedParticles.data(),bytes);
    require(vmaFlushAllocation(allocator,frame.instance.allocation,0,bytes),
            "vmaFlushAllocation");
}

template<typename Callback>
void VulkanRenderer::Impl::forEachModelPrimitive(const std::vector<ModelPassSubmission>& submissions,
                           bool blended, Callback&& callback) {
    for (const auto& submission : submissions) {
        const auto handle=submission.draw.model;
        if (!handle || handle.generation!=modelGeneration || handle.value>models.size()) continue;
        auto& resource=models[handle.value-1];
        for (const auto& binding:resource.bindings) {
            auto& primitive=resource.primitives[static_cast<size_t>(binding.primitive)];
            const model::Material fallback;
            const auto& material=primitive.material>=0 ? resource.asset->materials[primitive.material] : fallback;
            if ((material.alphaMode==model::AlphaMode::Blend)!=blended) continue;
            // A fully collapsed rigid attachment cannot cover any pixels.
            if(binding.skin<0 && binding.node>=0 && submission.draw.snapshot) {
                const auto& globals=submission.draw.snapshot->pose.global;
                if(size_t(binding.node)<globals.size()) {
                    const auto& matrix=globals[binding.node];
                    if(matrix[0]==glm::vec4(0) && matrix[1]==glm::vec4(0) && matrix[2]==glm::vec4(0))
                        continue;
                }
            }
            callback(submission,resource,primitive,material,binding);
        }
    }
}

void VulkanRenderer::Impl::prepareModelBuffer() {
    modelBatches.clear();
    hasViewModels=hasWorldModels=false;
    auto& frame=modelBuffers[currentFrame];
    for(auto& page:frame.pages) {
        page.environments.clear(); page.instances.clear(); page.palettes.clear();
    }
    struct Item {
        const ModelPassSubmission* submission;
        model::DrawBinding binding;
        uint32_t context;
        bool blend;
    };
    std::vector<Item> opaque,blend;
    opaque.reserve(submittedModelOpaque.size());
    blend.reserve(submittedModelBlend.size());
    std::vector<ModelEnvironment> contexts;
    const auto collect=[&](auto& target,bool blended) {
        forEachModelPrimitive(blended?submittedModelBlend:submittedModelOpaque,blended,
            [&](const auto& submission,auto&,auto&,const auto&,const auto& binding) {
                ModelEnvironment environment;
                environment.viewProjection=clipSpaceCorrection()*submission.viewProjection;
                environment.cameraFogStart={submission.cameraPosition,submission.fogStart};
                environment.fogColorEnd={submission.environment.fogColor,submission.fogEnd};
                environment.lightDirection={submission.environment.lightDirection,0};
                environment.directColor={submission.environment.directColor*submission.environment.directIntensity,0};
                environment.ambientColor={submission.environment.ambientColor*submission.environment.ambientIntensity,0};
                environment.options.x=submission.environment.rainIntensity;
                environment.options.y=(submission.environment.skyFlags&SkyCavernAmbient)?0.6f:0.f;
                environment.options.z=submittedChunkEnvironment.fogColorDistance.w;
                environment.options.w=submission.draw.viewModel ? 1.f : 0.f;
                if(submission.draw.viewModel) hasViewModels=true;
                else hasWorldModels=true;
                uint32_t context=0;
                while(context<contexts.size() && std::memcmp(&environment,&contexts[context],sizeof(environment))!=0) ++context;
                if(context==contexts.size()) contexts.push_back(environment);
                target.push_back({&submission,binding,context,blended});
            });
    };
    collect(opaque,false); collect(blend,true);
    std::stable_sort(opaque.begin(),opaque.end(),[](const auto& a,const auto& b) {
        return std::make_tuple(a.context,a.submission->draw.model.value,a.binding.primitive)<
               std::make_tuple(b.context,b.submission->draw.model.value,b.binding.primitive);
    });
    // Blend was already stably sorted by distance at submission. Never sort
    // it by material; only consecutive compatible entries may coalesce.
    VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(physicalDevice,&properties);
    const size_t limit=modelPageBytes ? std::min(modelPageBytes,static_cast<size_t>(properties.limits.maxStorageBufferRange))
                                     : static_cast<size_t>(properties.limits.maxStorageBufferRange);
    if(limit<std::max(sizeof(ModelEnvironment),model::MAX_JOINTS*sizeof(glm::mat4)))
        throw std::runtime_error("model storage page cannot hold one skin");
    uint32_t activePages=0,currentPalettePage=0;
    // Single-binding skins never need a lookup for cross-primitive reuse.
    std::map<std::pair<const model::ModelInstance*,int>,std::pair<uint32_t,uint32_t>> paletteLocations;
    std::map<uint32_t,uint32_t> instancePages;
    auto addPage=[&](uint32_t paletteSource) {
        const uint32_t index=activePages++;
        if(index==frame.pages.size()) frame.pages.emplace_back();
        frame.pages[index].paletteSource=paletteSource;
        return index;
    };
    addPage(0);instancePages[0]=0;
    const auto append=[&](const Item& item) {
        const auto& draw=item.submission->draw;
        auto& resource=models[draw.model.value-1];
        const auto& binding=item.binding;
        const auto& snapshot=*(draw.snapshot ? draw.snapshot : resource.bindInstance);
        const std::vector<glm::mat4>* palette=nullptr;
        if(binding.skin>=0 && static_cast<size_t>(binding.skin)<snapshot.jointPalettes.size())
            palette=&snapshot.jointPalettes[binding.skin];
        const auto key=std::make_pair(&snapshot,binding.skin);
        uint32_t palettePage=0,paletteOffset=0;
        if(palette && !palette->empty()) {
            const bool shared=resource.bindings.size()>1 || !draw.snapshot || draw.snapshot==resource.bindInstance;
            auto found=shared ? paletteLocations.find(key) : paletteLocations.end();
            if(found==paletteLocations.end()) {
                if((frame.pages[currentPalettePage].palettes.size()+palette->size())*sizeof(glm::mat4)>limit) {
                    currentPalettePage=addPage(activePages);
                    instancePages[currentPalettePage]=currentPalettePage;
                }
                auto& owner=frame.pages[currentPalettePage];
                palettePage=currentPalettePage;paletteOffset=static_cast<uint32_t>(owner.palettes.size());
                owner.palettes.insert(owner.palettes.end(),palette->begin(),palette->end());
                if(shared) paletteLocations.emplace(key,std::make_pair(palettePage,paletteOffset));
            } else {palettePage=found->second.first;paletteOffset=found->second.second;}
        }
        uint32_t pageIndex=instancePages.at(palettePage);
        if((frame.pages[pageIndex].instances.size()+1)*sizeof(ModelGpuInstance)>limit ||
           (frame.pages[pageIndex].environments.size()+1)*sizeof(ModelEnvironment)>limit) {
            pageIndex=addPage(palettePage);instancePages[palettePage]=pageIndex;
        }
        auto& page=frame.pages[pageIndex];
        ModelGpuInstance instance;
        instance.transform=draw.transform;
        if(binding.skin<0 && binding.node>=0 && static_cast<size_t>(binding.node)<snapshot.pose.global.size())
            instance.transform*=snapshot.pose.global[binding.node];
        if(palette && !palette->empty()) {
            instance.indices.x=paletteOffset;
            instance.indices.y=static_cast<uint32_t>(palette->size());
        }
        const auto& context=contexts[item.context];
        uint32_t environmentIndex=0;
        while(environmentIndex<page.environments.size() && std::memcmp(&context,&page.environments[environmentIndex],sizeof(context))!=0) ++environmentIndex;
        instance.indices.z=environmentIndex;
        if(environmentIndex==page.environments.size()) page.environments.push_back(context);
        const auto& primitive=resource.primitives[binding.primitive];
        const model::Material fallback;
        const auto& material=primitive.material>=0 ? resource.asset->materials[primitive.material] : fallback;
        const int texture=material.texture>=0 ? material.texture : material.image;
        const bool textured=texture>=0 && static_cast<size_t>(texture)<resource.textureMaterials.size();
        instance.indices.w=glm::packUnorm2x16(glm::vec2(draw.light.sky,draw.light.block));
        instance.baseColor=material.baseColor*draw.tint;
        const float intensity=material.appearanceAtlas && draw.attacking ? 1.15f : 1.f;
        instance.emission={material.emissiveFactor*intensity,material.emissiveTexture>=0 ? 1.f:0.f};
        instance.accent={draw.accent,material.appearanceAtlas ? float(draw.variant%3)+1.f:0.f};
        instance.params={material.alphaMode==model::AlphaMode::Mask ? material.alphaCutoff:0,
                         textured?1.0f:0.0f,0,item.blend?1.0f:0.0f};
        const uint32_t first=static_cast<uint32_t>(page.instances.size());
        bool merge=false;
        if(modelBatching && !modelBatches.empty()) {
            const auto& last=modelBatches.back();
            merge=last.model==draw.model.value && last.primitive==static_cast<uint32_t>(binding.primitive) &&
                last.page==pageIndex && last.first+last.count==first && last.blended==item.blend && last.viewModel==draw.viewModel &&
                last.skinMaterial==draw.skinMaterial &&
                page.instances.back().indices.z==instance.indices.z;
        }
        if(merge) ++modelBatches.back().count;
        else modelBatches.push_back({draw.model.value,static_cast<uint32_t>(binding.primitive),pageIndex,first,1,item.blend,draw.viewModel,draw.skinMaterial});
        page.instances.push_back(instance);
    };
    for(const auto& item:opaque) append(item);
    for(const auto& item:blend) append(item);
    for(auto& page:frame.pages) {
        if(page.instances.empty()) continue;
        if(!page.descriptorSet) {
            VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocate.descriptorPool=descriptors.descriptorPool; allocate.descriptorSetCount=1;
            allocate.pSetLayouts=&descriptors.modelUniformDescriptorSetLayout;
            require(vkAllocateDescriptorSets(device,&allocate,&page.descriptorSet),"allocate model frame descriptors");
        }
        const std::array<size_t,3> sizes{page.environments.size()*sizeof(ModelEnvironment),
            page.instances.size()*sizeof(ModelGpuInstance),page.palettes.size()*sizeof(glm::mat4)};
        const std::array<const void*,3> sources{page.environments.data(),page.instances.data(),page.palettes.data()};
        for(uint32_t i=0;i<3;++i) {
            const auto needed=std::max(sizes[i],sizeof(glm::mat4));
            if(page.capacities[i]<needed) {
                destroyBuffer(page.buffers[i]);
                page.capacities[i]=std::min(limit,std::max(needed,page.capacities[i]?page.capacities[i]*2:size_t{4096}));
                page.buffers[i]=createBuffer(page.capacities[i],VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VMA_MEMORY_USAGE_AUTO,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT);
            }
            if(sizes[i]) std::memcpy(page.buffers[i].mapped,sources[i],sizes[i]);
            require(vmaFlushAllocation(allocator,page.buffers[i].allocation,0,needed),"flush model frame");
            const auto& descriptorPage=i==2?frame.pages[page.paletteSource]:page;
            const VkDescriptorBufferInfo bufferInfo{descriptorPage.buffers[i].handle,0,descriptorPage.capacities[i]};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet=page.descriptorSet; write.dstBinding=i; write.descriptorCount=1;
            write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo=&bufferInfo;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
        performance.modelPaletteBytes+=sizes[2]; performance.modelInstanceBytes+=sizes[1];
        performance.modelInstances+=static_cast<uint32_t>(page.instances.size());
    }
}

void VulkanRenderer::Impl::prepareSkyBuffer() {
    if (!skyQueued) return;
    SkyFrameBuffer& frame = skyBuffers[currentFrame];
    std::memcpy(frame.uniform.mapped, &submittedSky, sizeof(submittedSky));
    require(vmaFlushAllocation(allocator, frame.uniform.allocation, 0,
                               sizeof(submittedSky)),
            "vmaFlushAllocation");
}

void VulkanRenderer::Impl::prepareChunkBuffer() {
    // Preserve coordinate hashing across floating-origin rebases without
    // converting large absolute world positions to floats in the shader.
    for (int axis = 0; axis < 3; ++axis) {
        const double integer = std::floor(postProcess.worldOrigin[axis]);
        submittedChunkEnvironment.materialOrigin[axis] = static_cast<uint32_t>(static_cast<int64_t>(integer));
        submittedChunkEnvironment.materialOriginFraction[axis] = static_cast<float>(postProcess.worldOrigin[axis] - integer);
    }
    auto& lighting=submittedChunkEnvironment;
    if(diagnosticSceneTime)lighting.weatherParams.x=*diagnosticSceneTime;
    if(!hasWorldModels||pluginReplaces(MC_RENDER_SHADOWS)||pluginReplaces(MC_RENDER_ENTITIES))
        lighting.actorRange=glm::vec4(0);
    lighting.cloudGrid=glm::vec4(cloudOrigin.x,cloudOrigin.z,0,
        cloudsQueued?lighting.weatherParams.w:0.0f);
    lighting.inverseVP=postProcess.inverseViewProjection*glm::inverse(clipSpaceCorrection());
    lighting.vp=glm::inverse(lighting.inverseVP);
    lighting.horizon={postProcess.environment.horizonColor,swapchain.waterDepth?1.f:0.f};
    lighting.zenith={postProcess.environment.zenithColor,postProcess.underwater};
    ChunkFrameBuffer& frame = chunkBuffers[currentFrame];
    std::memcpy(frame.uniform.mapped, &submittedChunkEnvironment,
                sizeof(submittedChunkEnvironment));
    require(vmaFlushAllocation(allocator, frame.uniform.allocation, 0,
                               sizeof(submittedChunkEnvironment)),
            "vmaFlushAllocation");
}

void VulkanRenderer::Impl::prepareCloudBuffer() {
    if (!cloudsQueued || cloudInstances.empty()) return;
    CloudFrameBuffer& frame = cloudBuffers[currentFrame];
    if (frame.capacity < cloudInstances.size()) {
        destroyBuffer(frame.instance);
        frame.capacity = std::min(MAX_CLOUD_INSTANCES,
            std::max(cloudInstances.size(), frame.capacity
                ? frame.capacity * 2 : size_t{256}));
        frame.instance = createBuffer(
            frame.capacity * sizeof(CloudInstance),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT);
        frame.revision = 0;
    }
    if (frame.revision == cloudRevision) return;
    const VkDeviceSize bytes = cloudInstances.size() * sizeof(CloudInstance);
    std::memcpy(frame.instance.mapped, cloudInstances.data(), bytes);
    require(vmaFlushAllocation(allocator, frame.instance.allocation, 0, bytes),
            "vmaFlushAllocation");
    frame.revision = cloudRevision;
}

void VulkanRenderer::Impl::preparePlugins(uint32_t imageIndex) {
    if(Plugins::content().extensions.renderPasses.empty())return;
    try {
        if(!pluginBackend)pluginBackend=std::make_unique<vkp::VulkanPluginBackend>(device,allocator,commandPool,graphicsQueue);
        std::array<std::vector<vkp::PluginSceneSubmission>,MC_RENDER_STAGE_COUNT> scenes;
        auto basic=[&](const DrawCommand& draw) {
            const auto it=meshes.find(draw.mesh.value);if(it==meshes.end())return;
            const auto& mesh=it->second;const bool arena=mesh.arenaPage!=std::numeric_limits<uint32_t>::max();
            vkp::PluginSceneSubmission p;p.vertex=arena?chunkArenaPages[mesh.arenaPage].vertex.handle:mesh.vertex.handle;p.index=arena?chunkArenaPages[mesh.arenaPage].index.handle:mesh.index.handle;
            p.indexType = mesh.indexType;
            p.count = draw.indexCount ? draw.indexCount : mesh.indexCount;
            p.first = mesh.firstIndex() + (draw.extensionStage == MC_RENDER_SHADOWS && arena
                ? mesh.shadowFirst : draw.firstIndex);
            p.base=arena?static_cast<int32_t>(mesh.vertexOffset/sizeof(MeshVertex)):0;
            p.stride=mesh.layout==MeshVertexLayout::Chunk?sizeof(MeshVertex):sizeof(BasicMeshVertex);p.uvOffset=mesh.layout==MeshVertexLayout::Chunk?28:12;
            p.transform=(draw.useCustomViewProjection?draw.viewProjection:submittedFrame.projection*submittedFrame.view)*draw.model;p.tint=draw.tint;p.lod=draw.lod;
            const auto material=materials.find(draw.material.value);const auto stage=material!=materials.end()&&material->second.desc.pipeline==MaterialPipeline::ChunkTranslucent?static_cast<uint32_t>(MC_RENDER_TRANSLUCENT):draw.extensionStage;
            scenes.at(stage).push_back(p);
        };
        for(const auto& draw:submittedLodDraws)basic(draw);
        for(const auto& draw:submittedDraws)basic(draw);
        const bool entityPass=std::any_of(Plugins::content().extensions.renderPasses.begin(),Plugins::content().extensions.renderPasses.end(),[](const auto& p){return p.stage==MC_RENDER_ENTITIES;});
        auto model=[&](const ModelPassSubmission& submission,ModelResource& resource,ModelPrimitive& primitive,const model::Material& material,const model::DrawBinding& binding) {
            if(!entityPass || submission.draw.viewModel)return;
            vkp::PluginSceneSubmission p;p.vertex=primitive.vertex.handle;p.index=primitive.index.handle;p.count=primitive.indexCount;p.stride=sizeof(model::Vertex);p.uvOffset=offsetof(model::Vertex,uv);
            glm::mat4 node(1);if(submission.draw.snapshot&&binding.node>=0&&static_cast<size_t>(binding.node)<submission.draw.snapshot->pose.global.size()&&binding.skin<0)node=submission.draw.snapshot->pose.global[binding.node];
            p.transform=submission.viewProjection*submission.draw.transform*node;p.tint=submission.draw.tint*material.baseColor;
            if(binding.skin>=0&&submission.draw.snapshot&&static_cast<size_t>(binding.skin)<submission.draw.snapshot->jointPalettes.size()) {
                const auto& palette=submission.draw.snapshot->jointPalettes[static_cast<size_t>(binding.skin)];
                const auto& source=resource.asset->primitives[static_cast<size_t>(&primitive-resource.primitives.data())];
                p.posedVertices.reserve(source.vertices.size());
                for(const auto& vertex:source.vertices) {
                    glm::mat4 skin(0);
                    for(int j=0;j<4;++j)skin+=vertex.weights[j]*(vertex.joints[j]<palette.size()?palette[vertex.joints[j]]:glm::mat4(1));
                    const auto position=glm::vec3(skin*glm::vec4(vertex.position,1));
                    p.posedVertices.push_back({{position.x,position.y,position.z},{vertex.uv.x,vertex.uv.y}});
                }
            }
            scenes[MC_RENDER_ENTITIES].push_back(std::move(p));
        };
        forEachModelPrimitive(submittedModelOpaque,false,model);forEachModelPrimitive(submittedModelBlend,true,model);
        if(shadowUpdateQueued&&shadowCascades.count>0) {
            const auto config=shadowConfig(shadow.shadowQuality);const int columns=config.cascadeCount==1?1:2;
            for(int cascade=0;cascade<shadowCascades.count;++cascade)for(const auto& submission:submittedShadowChunks) {
                if(!submission.mesh||!submission.mesh->gpuReady||!submission.mesh->shadowCasterIndexCount)continue;
                DrawCommand draw;draw.mesh=submission.mesh->renderHandle;draw.model=submission.model;draw.indexCount=static_cast<uint32_t>(submission.mesh->shadowCasterIndexCount);draw.firstIndex=static_cast<uint32_t>(submission.mesh->shadowCasterIndexOffset);draw.viewProjection=shadowCascades.lightViewProjection[cascade];draw.useCustomViewProjection=true;draw.extensionStage=MC_RENDER_SHADOWS;
                const auto previous=scenes[MC_RENDER_SHADOWS].size();basic(draw);if(scenes[MC_RENDER_SHADOWS].size()==previous)continue;auto& p=scenes[MC_RENDER_SHADOWS].back();p.viewport={static_cast<float>((cascade%columns)*config.resolution),static_cast<float>((cascade/columns)*config.resolution),static_cast<float>(config.resolution),static_cast<float>(config.resolution),0,1};p.scissor={{(cascade%columns)*config.resolution,(cascade/columns)*config.resolution},{static_cast<uint32_t>(config.resolution),static_cast<uint32_t>(config.resolution)}};
            }
        }
        pluginBackend->prepare(static_cast<uint32_t>(currentFrame),swapchain.swapchainExtent.width,swapchain.swapchainExtent.height,static_cast<double>(RuntimeClock{}.now())*1e-9,submittedFrame.projection*submittedFrame.view,postProcess.worldOrigin,swapchain.sceneImageViews.at(imageIndex),swapchain.postSampler,scenes);
        pluginBackend->validate(swapchain.renderPass,swapchain.presentRenderPass,shadow.shadowRenderPass,swapchain.sampleCount,swapchain.waterDepth?4u:swapchain.voxelGiEnabled?3u:swapchain.surfaceDataEnabled?2u:1u);
    }catch(const std::exception& error){Plugins::setRuntimeFault(std::string("Plugin rendering failed: ")+error.what());}
}

bool VulkanRenderer::Impl::pluginReplaces(uint32_t stage) const {return Plugins::runtimeFault().empty()&&pluginBackend&&pluginBackend->replaces(stage);}

void VulkanRenderer::Impl::pluginSceneStage(VkCommandBuffer command,uint32_t stage,int phase) {
    if(!pluginBackend||!Plugins::runtimeFault().empty())return;
    const auto colors=swapchain.waterDepth?4u:swapchain.voxelGiEnabled?3u:swapchain.surfaceDataEnabled?2u:1u;
    pluginBackend->record(command,swapchain.renderPass,swapchain.sampleCount,stage,colors,false,phase);
}

void VulkanRenderer::Impl::recordUploads(VkCommandBuffer command) {
    if (!preparedBufferCopies.empty() || !preparedImageCopies.empty()) {
        const VkBuffer staging = uploadBuffers[currentFrame].staging.handle;
        std::vector<VkImageMemoryBarrier> imageBarriers;
        imageBarriers.reserve(preparedImageCopies.size());
        for (const PreparedImageCopy& copy : preparedImageCopies) {
            VkImageMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout = copy.oldLayout;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = copy.destination;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.levelCount = copy.mipLevels;
            barrier.subresourceRange.layerCount = 1;
            barrier.srcAccessMask = copy.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED
                ? 0 : VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            imageBarriers.push_back(barrier);
        }
        if (!imageBarriers.empty())
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                static_cast<uint32_t>(imageBarriers.size()), imageBarriers.data());
        if (!preparedBufferCopies.empty()) {
            VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                    VK_ACCESS_INDEX_READ_BIT,VK_ACCESS_TRANSFER_WRITE_BIT};
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&before,0,nullptr,0,nullptr);
        }
        for (const PreparedBufferCopy& copy : preparedBufferCopies) {
            const VkBufferCopy region{copy.sourceOffset,
                                      copy.destinationOffset, copy.size};
            vkCmdCopyBuffer(command, staging, copy.destination,
                copy.regions.empty() ? 1 : static_cast<uint32_t>(copy.regions.size()),
                copy.regions.empty() ? &region : copy.regions.data());
        }
        for (const PreparedImageCopy& copy : preparedImageCopies)
            vkCmdCopyBufferToImage(command, staging, copy.destination,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                static_cast<uint32_t>(copy.regions.size()), copy.regions.data());
        if (!preparedBufferCopies.empty()) {
            VkMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                    VK_ACCESS_INDEX_READ_BIT |
                                    VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
        if (!imageBarriers.empty()) {
            for (VkImageMemoryBarrier& barrier : imageBarriers) {
                barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                const size_t index = static_cast<size_t>(
                    &barrier - imageBarriers.data());
                barrier.newLayout = preparedImageCopies[index].finalLayout;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            }
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                0, nullptr, static_cast<uint32_t>(imageBarriers.size()),
                imageBarriers.data());
        }
    }
}
