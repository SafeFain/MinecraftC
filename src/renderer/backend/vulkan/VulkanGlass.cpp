#include "renderer/backend/vulkan/VulkanGlass.h"
#include "renderer/backend/vulkan/VulkanHelpers.h"
#include "renderer/backend/vulkan/VulkanPipelineFactory.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vkp {
namespace {
using vkhelp::require;

void beginTarget(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, VkExtent2D extent) {
    VkClearValue clear{};
    clear.color.float32[3] = 1;
    VkRenderPassBeginInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    info.renderPass = pass;
    info.framebuffer = fb;
    info.renderArea.extent = extent;
    info.clearValueCount = 1;
    info.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
    const VkRect2D scissor{{0,0},extent};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&scissor);
}

void finishTarget(VkCommandBuffer cmd) {
    vkCmdEndRenderPass(cmd);
    // Keep dependencies identical to the present pass for pipeline compatibility.
    // Its final layout transition is followed by a write -> sample dependency.
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&barrier,0,nullptr,0,nullptr);
}
} // namespace

VulkanGlass::~VulkanGlass() {
    if (!device) return;
    vkDestroyPipeline(device,pipeline,nullptr);
    vkDestroyPipelineLayout(device,layout,nullptr);
    vkDestroyDescriptorPool(device,pool,nullptr);
    vkDestroyDescriptorSetLayout(device,inputs,nullptr);
    vkDestroySampler(device,sampler,nullptr);
    for (auto& f : frames) {
        for (auto* t : {&f.background,&f.horizontal,&f.blurred}) {
            vkDestroyFramebuffer(device,t->framebuffer,nullptr);
            vkDestroyImageView(device,t->view,nullptr);
            if (t->image) vmaDestroyImage(allocator,t->image,t->memory);
        }
    }
    vkDestroyRenderPass(device,pass,nullptr);
}

void VulkanGlass::initialize(const VulkanDeviceContext& ctx, const VulkanSwapchainBundle& swap,
                             const std::filesystem::path& root, uint32_t flights, uint32_t divisor) {
    device = ctx.device;
    allocator = ctx.allocator;
    full = swap.swapchainExtent;
    small = {(full.width+divisor-1)/divisor,(full.height+divisor-1)/divisor};
    manualGamma = swap.framebufferSrgb ? 0.f : 1.f;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(ctx.physicalDevice,swap.swapchainFormat,&properties);
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    if ((properties.optimalTilingFeatures & needed) != needed)
        throw std::runtime_error("Menu backdrop format cannot be filtered");

    VulkanPipelineFactory factory(device,root);
    pass = factory.createPresentPass(swap.swapchainFormat,true);
    VkSamplerCreateInfo sample{};
    sample.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sample.minFilter = sample.magFilter = VK_FILTER_LINEAR;
    sample.addressModeU = sample.addressModeV = sample.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    require(vkCreateSampler(device,&sample,nullptr,&sampler),"menu sampler");

    std::array<VkDescriptorSetLayoutBinding,2> bindings{};
    for (uint32_t i=0;i<2;++i)
        bindings[i] = {i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo set{};
    set.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set.bindingCount = 2;
    set.pBindings = bindings.data();
    require(vkCreateDescriptorSetLayout(device,&set,nullptr,&inputs),"menu descriptors");
    VkDescriptorPoolSize count{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,6*flights};
    VkDescriptorPoolCreateInfo sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    sizes.maxSets = 3*flights;
    sizes.poolSizeCount = 1;
    sizes.pPoolSizes = &count;
    require(vkCreateDescriptorPool(device,&sizes,nullptr,&pool),"menu pool");

    auto createTarget = [&](Target& t, VkExtent2D extent) {
        VkImageCreateInfo image{};
        image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = swap.swapchainFormat;
        image.extent = {extent.width,extent.height,1};
        image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo memory{};
        memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        require(vmaCreateImage(allocator,&image,&memory,&t.image,&t.memory,nullptr),"menu image");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = t.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        require(vkCreateImageView(device,&view,nullptr,&t.view),"menu view");
        VkFramebufferCreateInfo fb{};
        fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb.renderPass = pass;
        fb.attachmentCount = 1;
        fb.pAttachments = &t.view;
        fb.width = extent.width;
        fb.height = extent.height;
        fb.layers = 1;
        require(vkCreateFramebuffer(device,&fb,nullptr,&t.framebuffer),"menu framebuffer");
    };
    auto bindInputs = [&](Target& t, VkImageView sharp, VkImageView soft) {
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &inputs;
        require(vkAllocateDescriptorSets(device,&alloc,&t.inputs),"menu input set");
        for (uint32_t i=0;i<2;++i) {
            VkDescriptorImageInfo source{sampler,i ? soft : sharp,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = t.inputs;
            write.dstBinding = i;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.descriptorCount = 1;
            write.pImageInfo = &source;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
    };
    frames.resize(flights);
    for (auto& f : frames) {
        createTarget(f.background,full);
        createTarget(f.horizontal,small);
        createTarget(f.blurred,small);
        bindInputs(f.background,f.background.view,f.background.view);
        bindInputs(f.horizontal,f.horizontal.view,f.horizontal.view);
        bindInputs(f.blurred,f.background.view,f.blurred.view);
    }

    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(Constants)};
    VkPipelineLayoutCreateInfo pl{};
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &inputs;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    require(vkCreatePipelineLayout(device,&pl,nullptr,&layout),"menu pipeline layout");
    struct Modules {
        VkDevice device;
        VkShaderModule vertex{}, fragment{};
        ~Modules() {
            vkDestroyShaderModule(device,vertex,nullptr);
            vkDestroyShaderModule(device,fragment,nullptr);
        }
    } modules{device};
    modules.vertex = factory.loadShader(root/"post.vert.spv");
    modules.fragment = factory.loadShader(root/"menu_glass.frag.spv");
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i=0;i<2;++i) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = i ? modules.fragment : modules.vertex;
        stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vertex{};
    vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo color{};
    color.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    color.attachmentCount = 1;
    color.pAttachments = &blend;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &ms;
    info.pColorBlendState = &color;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    info.renderPass = pass;
    require(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&info,nullptr,&pipeline),"menu pipeline");
}

void VulkanGlass::submit(VkCommandBuffer cmd, VkDescriptorSet set, const Constants& c) const {
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,nullptr);
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(c),&c);
    vkCmdDraw(cmd,3,1,0,0);
}

void VulkanGlass::beginBackdrop(VkCommandBuffer cmd, size_t frame) const {
    beginTarget(cmd,pass,frames[frame].background.framebuffer,full);
}

void VulkanGlass::composite(VkCommandBuffer cmd, size_t frame, VkRenderPass present, VkFramebuffer fb) const {
    const auto& f = frames[frame];
    Constants c;
    c.interaction.w = manualGamma;
    finishTarget(cmd);
    beginTarget(cmd,pass,f.horizontal.framebuffer,small);
    c.sampling = {1.f/small.width,0,1,0};
    submit(cmd,f.background.inputs,c);
    finishTarget(cmd);
    beginTarget(cmd,pass,f.blurred.framebuffer,small);
    c.sampling = {0,1.f/small.height,1,0};
    submit(cmd,f.horizontal.inputs,c);
    finishTarget(cmd);
    beginTarget(cmd,present,fb,full);
    c.sampling = {};
    submit(cmd,f.blurred.inputs,c);
}

void VulkanGlass::draw(VkCommandBuffer cmd, size_t frame, const UiGlassStyle& style,
                       const glm::mat4& projection) const {
    const auto& b = style.bounds;
    const glm::vec2 size(full.width,full.height);
    const auto pixel = [&](float x,float y) {
        return (glm::vec2(projection*glm::vec4(x,y,0,1)) + 1.f)*.5f*size;
    };
    const glm::vec2 origin = pixel(b.x,b.y+b.w);
    const glm::vec2 extent = pixel(b.x+b.z,b.y)-origin;
    const glm::vec2 lo = glm::clamp(glm::floor(origin-1.f),glm::vec2(0),size);
    const glm::vec2 hi = glm::clamp(glm::ceil(origin+extent+1.f),glm::vec2(0),size);
    if (hi.x<=lo.x || hi.y<=lo.y) return;
    const VkRect2D clip{{int32_t(lo.x),int32_t(lo.y)},{uint32_t(hi.x-lo.x),uint32_t(hi.y-lo.y)}};
    vkCmdSetScissor(cmd,0,1,&clip);
    Constants c;
    c.rect = {origin,extent};
    c.tint = style.tint;
    c.shape = {style.radius,extent.y/b.w,style.panel ? 1.f : 0.f,style.opacity};
    c.interaction = {style.hover,style.focus,style.press,manualGamma};
    c.sampling = {style.light.x,1.f-style.light.y,2,0};
    submit(cmd,frames[frame].blurred.inputs,c);
    const VkRect2D restore{{0,0},full};
    vkCmdSetScissor(cmd,0,1,&restore);
}

} // namespace vkp
