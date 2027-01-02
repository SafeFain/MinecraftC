#include "renderer/backend/vulkan/VulkanRendererInternal.h"

#include "debug/Log.h"

using vkhelp::require;
using vkp::ChunkEnvironmentUniforms;
using vkp::SkyUniforms;

VulkanRenderer::Impl::Buffer VulkanRenderer::Impl::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                    VmaMemoryUsage memoryUsage, VmaAllocationCreateFlags flags) {
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = memoryUsage;
    allocationInfo.flags = flags;
    VmaAllocationInfo resultInfo{};
    Buffer result;
    require(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
                            &result.handle, &result.allocation, &resultInfo),
            "vmaCreateBuffer");
    result.mapped = resultInfo.pMappedData;
    return result;
}

void VulkanRenderer::Impl::destroyBuffer(Buffer& buffer) {
    if (buffer.handle) {
        pendingBufferUploads.erase(std::remove_if(
            pendingBufferUploads.begin(), pendingBufferUploads.end(),
            [&](const PendingBufferUpload& upload) {
                return upload.destination == buffer.handle;
            }), pendingBufferUploads.end());
    }
    if (buffer.handle) vmaDestroyBuffer(allocator, buffer.handle, buffer.allocation);
    buffer = {};
}

VulkanRenderer::Impl::GpuMesh VulkanRenderer::Impl::createGeometry(const MeshData& data) {
    GpuMesh result;
    result.vertex = data.layout == MeshVertexLayout::Chunk
        ? uploadDeviceBuffer(data.chunkVertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)
        : uploadDeviceBuffer(data.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    try {
        result.index = uploadDeviceBuffer(
        data.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    } catch (...) {
        destroyBuffer(result.vertex);
        throw;
    }
    result.indexCount = static_cast<uint32_t>(data.indices.size());
    result.layout = data.layout;
    return result;
}

std::optional<VkDeviceSize> VulkanRenderer::Impl::allocateRange(
    std::vector<FreeRange>& ranges, VkDeviceSize size) {
    for (size_t index = 0; index < ranges.size(); ++index) {
        if (ranges[index].size < size) continue;
        const VkDeviceSize offset = ranges[index].offset;
        ranges[index].offset += size;
        ranges[index].size -= size;
        if (ranges[index].size == 0) ranges.erase(ranges.begin() + index);
        return offset;
    }
    return std::nullopt;
}

void VulkanRenderer::Impl::releaseRange(std::vector<FreeRange>& ranges,
                         VkDeviceSize offset, VkDeviceSize size) {
    if (size == 0) return;
    ranges.push_back({offset, size});
    std::sort(ranges.begin(), ranges.end(),
        [](const FreeRange& a, const FreeRange& b) {
            return a.offset < b.offset;
        });
    size_t output = 0;
    for (const FreeRange& range : ranges) {
        if (output > 0 &&
            ranges[output - 1].offset + ranges[output - 1].size == range.offset) {
            ranges[output - 1].size += range.size;
        } else {
            ranges[output++] = range;
        }
    }
    ranges.resize(output);
}

uint32_t VulkanRenderer::Impl::createChunkArenaPage(VkDeviceSize vertexBytes,
                              VkDeviceSize indexBytes) {
    constexpr VkDeviceSize INITIAL_VERTEX_BYTES = 8u * 1024u * 1024u;
    // Most chunks share opaque and shadow indices and use local 16-bit
    // addressing. Keep the vertex page size and halve its index reservation.
    constexpr VkDeviceSize INITIAL_INDEX_BYTES = 1024u * 1024u;
    ChunkArenaPage page;
    page.vertexCapacity = std::max(INITIAL_VERTEX_BYTES, vertexBytes);
    page.indexCapacity = std::max(INITIAL_INDEX_BYTES, indexBytes);
    page.vertex = createBuffer(page.vertexCapacity,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
    try {
        page.index = createBuffer(page.indexCapacity,
            VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
    } catch (...) {
        destroyBuffer(page.vertex);
        throw;
    }
    page.freeVertices.push_back({0, page.vertexCapacity});
    page.freeIndices.push_back({0, page.indexCapacity});
    LOG_INFO("Vulkan Chunk arena page: " << page.vertexCapacity
             << " vertex bytes, " << page.indexCapacity << " index bytes");
    chunkArenaPages.push_back(std::move(page));
    return static_cast<uint32_t>(chunkArenaPages.size() - 1);
}

VulkanRenderer::Impl::GpuMesh VulkanRenderer::Impl::createChunkGeometry(const ChunkMesh& mesh) {
    GpuMesh result;
    result.vertexBytes = mesh.vertices.size() * sizeof(MeshVertex);
    const std::span<const uint32_t> indices(mesh.indices);
    const auto layout = vkp::chunkIndexLayout(indices, mesh.opaqueIndexCount,
        mesh.translucentIndexOffset + mesh.translucentIndexCount,
        mesh.shadowCasterIndexOffset, mesh.shadowCasterIndexCount);
    result.indexBytes = layout.byteSize();
    result.indexCount = layout.count;
    result.indexType = layout.narrow ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    result.shadowFirst = layout.shadowFirst;
    if (mesh.opaqueIndexCount > indices.size() ||
        mesh.shadowCasterIndexOffset > indices.size() ||
        mesh.shadowCasterIndexCount > indices.size() - mesh.shadowCasterIndexOffset)
        throw std::invalid_argument("Invalid chunk index ranges");
    result.opaqueSections.build(mesh.vertices, indices.first(mesh.opaqueIndexCount));
    if (mesh.shadowCasterIndexCount && layout.shadowFirst != 0)
        result.shadowSections.build(mesh.vertices,
            indices.subspan(layout.shadowFirst, mesh.shadowCasterIndexCount));
    std::optional<VkDeviceSize> vertexOffset;
    std::optional<VkDeviceSize> indexOffset;
    for (uint32_t pageIndex = 0; pageIndex < chunkArenaPages.size(); ++pageIndex) {
        ChunkArenaPage& page = chunkArenaPages[pageIndex];
        vertexOffset = allocateRange(page.freeVertices, result.vertexBytes);
        if (!vertexOffset) continue;
        indexOffset = allocateRange(page.freeIndices, result.indexBytes);
        if (indexOffset) {
            result.arenaPage = pageIndex;
            break;
        }
        releaseRange(page.freeVertices, *vertexOffset, result.vertexBytes);
        vertexOffset.reset();
    }
    if (result.arenaPage == std::numeric_limits<uint32_t>::max()) {
        result.arenaPage = createChunkArenaPage(
            result.vertexBytes, result.indexBytes);
        ChunkArenaPage& page = chunkArenaPages[result.arenaPage];
        vertexOffset = allocateRange(page.freeVertices, result.vertexBytes);
        indexOffset = allocateRange(page.freeIndices, result.indexBytes);
    }
    if (!vertexOffset || !indexOffset)
        throw std::runtime_error("Vulkan Chunk arena allocation failed");
    result.vertexOffset = *vertexOffset;
    result.indexOffset = *indexOffset;
    ChunkArenaPage& page = chunkArenaPages[result.arenaPage];
    try {
        PendingBufferUpload vertices;
        vertices.destination = page.vertex.handle;
        vertices.destinationOffset = result.vertexOffset;
        vertices.bytes.resize(static_cast<size_t>(result.vertexBytes));
        std::memcpy(vertices.bytes.data(), mesh.vertices.data(), vertices.bytes.size());
        pendingBufferUploads.push_back(std::move(vertices));
        PendingBufferUpload indexUpload;
        indexUpload.destination = page.index.handle;
        indexUpload.destinationOffset = result.indexOffset;
        if (result.vertexOffset % sizeof(MeshVertex) != 0)
            throw std::runtime_error("Vulkan Chunk vertex arena is misaligned");
        const VkDeviceSize vertexBase64 = result.vertexOffset / sizeof(MeshVertex);
        if (vertexBase64 > static_cast<VkDeviceSize>(
                std::numeric_limits<int32_t>::max()))
            throw std::overflow_error("Vulkan Chunk vertex base exceeds int32_t");
        layout.encode(indices, indexUpload.bytes);
        pendingBufferUploads.push_back(std::move(indexUpload));
    } catch (...) {
        destroyGpuMesh(result);
        throw;
    }
    result.layout = MeshVertexLayout::Chunk;
    return result;
}

void VulkanRenderer::Impl::destroyGpuMesh(GpuMesh& mesh) {
    if (mesh.arenaPage != std::numeric_limits<uint32_t>::max()) {
        ChunkArenaPage& page = chunkArenaPages.at(mesh.arenaPage);
        pendingBufferUploads.erase(std::remove_if(
            pendingBufferUploads.begin(), pendingBufferUploads.end(),
            [&](const PendingBufferUpload& upload) {
                return (upload.destination == page.vertex.handle &&
                        upload.destinationOffset == mesh.vertexOffset) ||
                       (upload.destination == page.index.handle &&
                        upload.destinationOffset == mesh.indexOffset);
            }), pendingBufferUploads.end());
        releaseRange(page.freeVertices, mesh.vertexOffset, mesh.vertexBytes);
        releaseRange(page.freeIndices, mesh.indexOffset, mesh.indexBytes);
    } else {
        destroyBuffer(mesh.index);
        destroyBuffer(mesh.vertex);
    }
    mesh = {};
}

VulkanRenderer::Impl::GpuTexture VulkanRenderer::Impl::createTextureResource(const TextureData& data,
                                 const TextureSamplerDesc& samplerDesc) {
    GpuTexture result;
    VkDeviceSize byteCount = data.pixels.size();
    for (const auto& mip : data.mipLevels) byteCount += mip.pixels.size();
    try {
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.extent = {data.width, data.height, 1};
        imageInfo.mipLevels = static_cast<uint32_t>(data.mipLevels.size() + 1);
        imageInfo.arrayLayers = 1;
        const VkFormat textureFormat = data.format == TextureFormat::Rgba8Srgb
            ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        imageInfo.format = textureFormat;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                          VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo allocationInfo{};
        allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        require(vmaCreateImage(allocator, &imageInfo, &allocationInfo,
                               &result.image, &result.allocation, nullptr),
                "vmaCreateImage");
        PendingImageUpload upload;
        upload.destination = result.image;
        upload.mipLevels = imageInfo.mipLevels;
        upload.bytes.resize(static_cast<size_t>(byteCount));
        std::memcpy(upload.bytes.data(), data.pixels.data(), data.pixels.size());
        size_t mappedOffset = data.pixels.size();
        for (const auto& mip : data.mipLevels) {
            std::memcpy(upload.bytes.data() + mappedOffset,
                        mip.pixels.data(), mip.pixels.size());
            mappedOffset += mip.pixels.size();
        }
        upload.regions.resize(imageInfo.mipLevels);
        VkDeviceSize offset = 0;
        for (uint32_t level = 0; level < imageInfo.mipLevels; ++level) {
            const uint32_t width = level == 0 ? data.width
                : data.mipLevels[level - 1].width;
            const uint32_t height = level == 0 ? data.height
                : data.mipLevels[level - 1].height;
            auto& copy = upload.regions[level];
            copy.bufferOffset = offset;
            copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.mipLevel = level;
            copy.imageSubresource.layerCount = 1;
            copy.imageExtent = {width, height, 1};
            offset += static_cast<VkDeviceSize>(width) * height * 4u;
        }
        pendingImageUploads.push_back(std::move(upload));
    } catch (...) {
        if (result.image)
            vmaDestroyImage(allocator, result.image, result.allocation);
        throw;
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = result.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = data.format == TextureFormat::Rgba8Srgb
        ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = static_cast<uint32_t>(data.mipLevels.size() + 1);
    viewInfo.subresourceRange.layerCount = 1;
    require(vkCreateImageView(device, &viewInfo, nullptr, &result.view),
            "vkCreateImageView");

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = samplerDesc.magFilter == TextureFilter::Nearest
        ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    samplerInfo.minFilter = (samplerDesc.minFilter == TextureFilter::Linear || samplerDesc.minFilter == TextureFilter::LinearMipmapNearest || samplerDesc.minFilter == TextureFilter::LinearMipmapLinear)
        ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = (samplerDesc.minFilter == TextureFilter::NearestMipmapLinear || samplerDesc.minFilter == TextureFilter::LinearMipmapLinear)
        ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = samplerDesc.addressU == TextureAddressMode::Repeat
        ? VK_SAMPLER_ADDRESS_MODE_REPEAT : samplerDesc.addressU == TextureAddressMode::MirroredRepeat ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = samplerDesc.addressV == TextureAddressMode::Repeat
        ? VK_SAMPLER_ADDRESS_MODE_REPEAT : samplerDesc.addressV == TextureAddressMode::MirroredRepeat ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.maxAnisotropy = 1.0f;
    samplerInfo.maxLod = static_cast<float>(data.mipLevels.size());
    require(vkCreateSampler(device, &samplerInfo, nullptr, &result.sampler),
            "vkCreateSampler");
    LOG_INFO("Vulkan texture queued (" << data.width << "x"
             << data.height << (data.format == TextureFormat::Rgba8Srgb
                ? " sRGB, " : " linear, ") << data.mipLevels.size() + 1
             << " mip levels)");
    return result;
}

void VulkanRenderer::Impl::createDescriptorLayout() {
    std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
    for (uint32_t binding = 0; binding < bindings.size(); ++binding) {
        bindings[binding].binding = binding;
        bindings[binding].descriptorType = binding == 3 ?
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[binding].descriptorCount = 1;
        bindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = bindings.size();
    info.pBindings = bindings.data();
    require(vkCreateDescriptorSetLayout(device, &info, nullptr, &descriptors.descriptorSetLayout),
            "vkCreateDescriptorSetLayout");

    VkDescriptorSetLayoutBinding skyBinding{};
    skyBinding.binding = 0;
    skyBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    skyBinding.descriptorCount = 1;
    skyBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    info.bindingCount = 1;
    info.pBindings = &skyBinding;
    require(vkCreateDescriptorSetLayout(
                device, &info, nullptr, &descriptors.skyDescriptorSetLayout),
            "vkCreateDescriptorSetLayout");

    std::array<VkDescriptorSetLayoutBinding,3> chunkBindings{};
    chunkBindings[0]=skyBinding;
    chunkBindings[0].stageFlags=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
    chunkBindings[1].binding=1;
    chunkBindings[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    chunkBindings[1].descriptorCount=1;
    chunkBindings[1].stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
    chunkBindings[2]=chunkBindings[1];
    chunkBindings[2].binding=2;
    info.bindingCount = chunkBindings.size();
    info.pBindings = chunkBindings.data();
    require(vkCreateDescriptorSetLayout(
                device, &info, nullptr, &descriptors.chunkDescriptorSetLayout),
            "vkCreateDescriptorSetLayout");

    std::array<VkDescriptorSetLayoutBinding,3> modelBindings{};
    for(uint32_t i=0;i<3;++i) modelBindings[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
        static_cast<VkShaderStageFlags>(i==2 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT),nullptr};
    info.bindingCount=modelBindings.size(); info.pBindings=modelBindings.data();
    require(vkCreateDescriptorSetLayout(device,&info,nullptr,&descriptors.modelUniformDescriptorSetLayout),
            "vkCreateDescriptorSetLayout(model)");

    std::array<VkDescriptorSetLayoutBinding,8> postBindings{};
    for (uint32_t binding = 0; binding < postBindings.size(); ++binding) {
        postBindings[binding].binding = binding;
        postBindings[binding].descriptorType =
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        postBindings[binding].descriptorCount = 1;
        postBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    info.bindingCount = postBindings.size();
    info.pBindings = postBindings.data();
    require(vkCreateDescriptorSetLayout(
                device, &info, nullptr, &descriptors.postDescriptorSetLayout),
            "vkCreateDescriptorSetLayout(post)");
    info.bindingCount = 1;
    info.pBindings = postBindings.data();
    require(vkCreateDescriptorSetLayout(
                device, &info, nullptr, &descriptors.bloomDescriptorSetLayout),
            "vkCreateDescriptorSetLayout(bloom)");
    VkDescriptorSetLayoutBinding screenEffectBinding = postBindings[5];
    screenEffectBinding.binding = 0;
    info.bindingCount = 1;
    info.pBindings = &screenEffectBinding;
    require(vkCreateDescriptorSetLayout(
                device, &info, nullptr,
                &descriptors.screenEffectDescriptorSetLayout),
            "vkCreateDescriptorSetLayout(screen effect)");
    std::array<VkDescriptorSetLayoutBinding, 13> giScreenBindings{};
    for (uint32_t binding = 0; binding < 8; ++binding) {
        giScreenBindings[binding].binding = binding;
        giScreenBindings[binding].descriptorType =
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        giScreenBindings[binding].descriptorCount = 1;
        giScreenBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    giScreenBindings[8].binding = 10;
    giScreenBindings[8].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    giScreenBindings[8].descriptorCount = 1;
    giScreenBindings[8].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    for (uint32_t i = 0; i < 4; ++i)
        giScreenBindings[9+i] = {11+i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                                 VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
    info.bindingCount = giScreenBindings.size();
    info.pBindings = giScreenBindings.data();
    require(vkCreateDescriptorSetLayout(device, &info, nullptr,
                &descriptors.screenEffectGiDescriptorSetLayout),
            "vkCreateDescriptorSetLayout(voxel GI screen effect)");
    std::array<VkDescriptorSetLayoutBinding, 4> giComputeBindings{};
    for (uint32_t binding = 0; binding < 2; ++binding) {
        giComputeBindings[binding].binding = binding;
        giComputeBindings[binding].descriptorType =
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        giComputeBindings[binding].descriptorCount = 1;
        giComputeBindings[binding].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    giComputeBindings[2].binding = 2;
    giComputeBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    giComputeBindings[2].descriptorCount = 1;
    giComputeBindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    giComputeBindings[3] = {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                            VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    info.bindingCount = giComputeBindings.size();
    info.pBindings = giComputeBindings.data();
    require(vkCreateDescriptorSetLayout(device, &info, nullptr,
                &descriptors.voxelGiComputeDescriptorSetLayout),
            "vkCreateDescriptorSetLayout(voxel GI injection)");
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &properties);

}

void VulkanRenderer::Impl::createDescriptorPool() {
    const std::array<VkDescriptorPoolSize, 5> poolSizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 12288},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
         static_cast<uint32_t>(FRAMES_IN_FLIGHT * 2 + 32)},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
         static_cast<uint32_t>(FRAMES_IN_FLIGHT)},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,4352}}};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets = 4096 + static_cast<uint32_t>(FRAMES_IN_FLIGHT * 3);
    poolInfo.poolSizeCount = poolSizes.size();
    poolInfo.pPoolSizes = poolSizes.data();
    require(vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptors.descriptorPool),
            "vkCreateDescriptorPool");
    // An empty sequence view for UI/model/particle materials using this layout.
    identitySequences = createBuffer(272, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_MEMORY_USAGE_AUTO, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
        VMA_ALLOCATION_CREATE_MAPPED_BIT);
    std::memset(identitySequences.mapped, 0, 272);
    require(vmaFlushAllocation(allocator, identitySequences.allocation, 0, 272), "flush identity sequences");
}

void VulkanRenderer::Impl::createShadowImage(ShadowQuality quality, int actorSize) {
    const ShadowConfig config=shadowConfig(quality);
    allocateShadow(shadow,quality,config.resolution,config.cascadeCount,false);
    if(actorSize!=actorResolution) {
        allocateShadow(actorMap,quality,actorSize,1,true);
        actorResolution=actorSize;
    }
}

void VulkanRenderer::Impl::allocateShadow(vkp::VulkanShadowResources& target, ShadowQuality quality,
                    int resolution, int count, bool actor) {
    const int columns=count==1?1:2;
    const int rows=(count+columns-1)/columns;
    target.destroyImage();target.shadowQuality=quality;
    VkImageCreateInfo image{};image.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.imageType=VK_IMAGE_TYPE_2D;image.format=target.shadowFormat;
    image.extent={static_cast<uint32_t>(resolution*columns),
                  static_cast<uint32_t>(resolution*rows),1};
    image.mipLevels=1;image.arrayLayers=1;image.samples=VK_SAMPLE_COUNT_1_BIT;
    image.tiling=VK_IMAGE_TILING_OPTIMAL;image.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|
        VK_IMAGE_USAGE_SAMPLED_BIT;image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo allocation{};allocation.usage=VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    require(vmaCreateImage(allocator,&image,&allocation,&target.shadowImage,&target.shadowAllocation,nullptr),"vmaCreateImage(shadow)");
    VkImageViewCreateInfo view{};view.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;view.image=target.shadowImage;
    view.viewType=VK_IMAGE_VIEW_TYPE_2D;view.format=target.shadowFormat;
    view.subresourceRange.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;view.subresourceRange.levelCount=1;
    view.subresourceRange.layerCount=1;
    require(vkCreateImageView(device,&view,nullptr,&target.shadowImageView),"vkCreateImageView(shadow)");
    VkSamplerCreateInfo sampler{};sampler.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter=VK_FILTER_NEAREST;sampler.minFilter=VK_FILTER_NEAREST;
    sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sampler.maxLod=0.0f;
    require(vkCreateSampler(device,&sampler,nullptr,&target.shadowSampler),"vkCreateSampler(shadow)");
    VkFramebufferCreateInfo framebuffer{};framebuffer.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebuffer.renderPass=shadow.shadowRenderPass;framebuffer.attachmentCount=1;
    framebuffer.pAttachments=&target.shadowImageView;framebuffer.width=image.extent.width;
    framebuffer.height=image.extent.height;framebuffer.layers=1;
    require(vkCreateFramebuffer(device,&framebuffer,nullptr,&target.shadowFramebuffer),"vkCreateFramebuffer(shadow)");
    VkDescriptorImageInfo imageInfo{target.shadowSampler,target.shadowImageView,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    for(auto& frame:chunkBuffers) if(frame.descriptorSet){
        VkWriteDescriptorSet write{};write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;write.dstSet=frame.descriptorSet;
        write.dstBinding=actor?2:1;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo=&imageInfo;vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }
}

void VulkanRenderer::Impl::createSkyResources() {
    for (SkyFrameBuffer& frame : skyBuffers) {
        frame.uniform = createBuffer(
            sizeof(SkyUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT);
        VkDescriptorSetAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocate.descriptorPool = descriptors.descriptorPool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &descriptors.skyDescriptorSetLayout;
        require(vkAllocateDescriptorSets(device, &allocate, &frame.descriptorSet),
                "vkAllocateDescriptorSets");
        VkDescriptorBufferInfo bufferInfo{
            frame.uniform.handle, 0, sizeof(SkyUniforms)};
        VkWriteDescriptorSet write{};write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet=frame.descriptorSet;write.dstBinding=0;write.descriptorCount=1;
        write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;write.pBufferInfo=&bufferInfo;
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }
    for (ChunkFrameBuffer& frame : chunkBuffers) {
        frame.uniform = createBuffer(
            sizeof(ChunkEnvironmentUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT);
        VkDescriptorSetAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocate.descriptorPool = descriptors.descriptorPool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &descriptors.chunkDescriptorSetLayout;
        require(vkAllocateDescriptorSets(device, &allocate, &frame.descriptorSet),
                "vkAllocateDescriptorSets");
        VkDescriptorBufferInfo bufferInfo{
            frame.uniform.handle, 0, sizeof(ChunkEnvironmentUniforms)};
        VkDescriptorImageInfo imageInfo{shadow.shadowSampler,shadow.shadowImageView,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet,3> writes{};
        writes[0].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[0].dstSet=frame.descriptorSet;
        writes[0].dstBinding=0;writes[0].descriptorCount=1;
        writes[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;writes[0].pBufferInfo=&bufferInfo;
        writes[1].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[1].dstSet=frame.descriptorSet;
        writes[1].dstBinding=1;writes[1].descriptorCount=1;
        writes[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[1].pImageInfo=&imageInfo;
        VkDescriptorImageInfo actors{actorMap.shadowSampler,actorMap.shadowImageView,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        writes[2]=writes[1];
        writes[2].dstBinding=2;
        writes[2].pImageInfo=&actors;
        vkUpdateDescriptorSets(device,writes.size(),writes.data(),0,nullptr);
    }
}

VkDescriptorSet VulkanRenderer::Impl::createMaterialDescriptor(const GpuTexture& texture,
                                         const GpuTexture& normal,
                                         const GpuTexture& properties, bool blockAtlas) {
    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = descriptors.descriptorPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &descriptors.descriptorSetLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    require(vkAllocateDescriptorSets(device, &allocate, &set),
            "vkAllocateDescriptorSets");
    const std::array<const GpuTexture*, 3> textures{
        &texture, &normal, &properties};
    std::array<VkDescriptorImageInfo, 3> imageInfos{};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (uint32_t binding = 0; binding < writes.size(); ++binding) {
        imageInfos[binding].sampler = textures[binding]->sampler;
        imageInfos[binding].imageView = textures[binding]->view;
        imageInfos[binding].imageLayout =
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[binding].dstSet = set;
        writes[binding].dstBinding = binding;
        writes[binding].descriptorCount = 1;
        writes[binding].descriptorType =
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[binding].pImageInfo = &imageInfos[binding];
    }
    vkUpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
    VkDescriptorBufferInfo sequenceInfo{blockAtlas ? materialSequences.handle : identitySequences.handle,
        0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet sequenceWrite{}; sequenceWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    sequenceWrite.dstSet = set; sequenceWrite.dstBinding = 3; sequenceWrite.descriptorCount = 1;
    sequenceWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sequenceWrite.pBufferInfo = &sequenceInfo;
    vkUpdateDescriptorSets(device, 1, &sequenceWrite, 0, nullptr);
    return set;
}
