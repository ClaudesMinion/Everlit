// Auto HDR. An SDR game keeps drawing into 8-bit images, which are ours (Pictures), and each one is drawn into the real HDR10
// swapchain image before anything else happens to the frame. The game's images are what it asked for in every way, so views,
// clears and copies of any kind work.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <vector>
#include <vulkan/vulkan.h>
#include "../env.hpp"
#include "amdnr_expand_frag_spv.h"
#include "amdnr_expand_vert_spv.h"

#define EVERLIT_EXPAND_FUNCTIONS(X) X(CreateSampler) X(DestroySampler) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
    X(CreateShaderModule) X(DestroyShaderModule) X(CreateGraphicsPipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) \
    X(UpdateDescriptorSets) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
    X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdSetViewport) X(CmdSetScissor) X(CmdPushConstants) X(CmdDraw)
namespace amdnr {
class Expand {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    static bool takes(VkFormat f) { return f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_R8G8B8A8_UNORM || srgb(f); }
    static bool srgb(VkFormat f) { return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB; }   // the sampler undoes sRGB
    struct Picture { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkDescriptorSet set = VK_NULL_HANDLE; };
    struct Pictures { std::vector<Picture> all; VkDescriptorPool pool = VK_NULL_HANDLE; };

    bool prepare(VkDevice d, PFN_vkGetDeviceProcAddr gdpa) {   // not while recording: it builds the pipeline
        if (pipeline_) return true;
        dev_ = d;
#define X(f) f = reinterpret_cast<PFN_vk##f>(gdpa(d, "vk" #f)); if (!f) return false;
        EVERLIT_EXPAND_FUNCTIONS(X)
#undef X
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        if (!sampler_ && CreateSampler(d, &si, nullptr, &sampler_)) return false;
        VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &sampler_};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 1; li.pBindings = &b;
        if (!sets_ && CreateDescriptorSetLayout(d, &li, nullptr, &sets_)) return false;
        const VkPushConstantRange pr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
        VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pi.setLayoutCount = 1; pi.pSetLayouts = &sets_; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
        if (!layout_ && CreatePipelineLayout(d, &pi, nullptr, &layout_)) return false;
        VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = sizeof amdnr_expand_vert_spv; mi.pCode = amdnr_expand_vert_spv; const bool a = !CreateShaderModule(d, &mi, nullptr, &vs);
        mi.codeSize = sizeof amdnr_expand_frag_spv; mi.pCode = amdnr_expand_frag_spv; const bool c = !CreateShaderModule(d, &mi, nullptr, &fs);
        if (a && c) {
            VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
            st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = vs; st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = fs; st[0].pName = st[1].pName = "main";
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = vp.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.lineWidth = 1;
            VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState at{}; at.colorWriteMask = 15;
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &at;
            const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dy.dynamicStateCount = 2; dy.pDynamicStates = dyn;
            const VkFormat out = kFormat; VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; ri.colorAttachmentCount = 1; ri.pColorAttachmentFormats = &out;
            VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri}; gi.stageCount = 2; gi.pStages = st; gi.pVertexInputState = &vi; gi.pInputAssemblyState = &ia;
            gi.pViewportState = &vp; gi.pRasterizationState = &rs; gi.pMultisampleState = &ms; gi.pColorBlendState = &cb; gi.pDynamicState = &dy; gi.layout = layout_;
            if (CreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gi, nullptr, &pipeline_)) pipeline_ = VK_NULL_HANDLE;
        }
        if (vs) DestroyShaderModule(d, vs, nullptr);
        if (fs) DestroyShaderModule(d, fs, nullptr);
        return pipeline_ != VK_NULL_HANDLE;
    }
    // The images the game gets: as its swapchain's would have been. `list`: its own list of view formats, if it gave one.
    bool make(Pictures& p, size_t n, const VkSwapchainCreateInfoKHR& ci, const VkImageFormatListCreateInfo* list, const VkPhysicalDeviceMemoryProperties& mem) {
        const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(n)};
        VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = uint32_t(n); di.poolSizeCount = 1; di.pPoolSizes = &ps;
        if (CreateDescriptorPool(dev_, &di, nullptr, &p.pool)) { p.pool = VK_NULL_HANDLE; return false; }
        p.all.resize(n);
        for (Picture& x : p.all) {
            VkImageFormatListCreateInfo fl{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
            VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ii.imageType = VK_IMAGE_TYPE_2D; ii.format = ci.imageFormat; ii.extent = {ci.imageExtent.width, ci.imageExtent.height, 1}; ii.mipLevels = ii.arrayLayers = 1;
            ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = ci.imageUsage | VK_IMAGE_USAGE_SAMPLED_BIT;
            ii.sharingMode = ci.imageSharingMode; ii.queueFamilyIndexCount = ci.queueFamilyIndexCount; ii.pQueueFamilyIndices = ci.pQueueFamilyIndices;
            if (ci.flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR) {
                ii.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
                if (list) { fl.viewFormatCount = list->viewFormatCount; fl.pViewFormats = list->pViewFormats; ii.pNext = &fl; }
            }
            if (CreateImage(dev_, &ii, nullptr, &x.image)) { x.image = VK_NULL_HANDLE; return false; }
            VkMemoryRequirements q; GetImageMemoryRequirements(dev_, x.image, &q);
            VkMemoryDedicatedAllocateInfo de{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO}; de.image = x.image;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &de}; ai.allocationSize = q.size; ai.memoryTypeIndex = UINT32_MAX;
            for (uint32_t i = 0; i < mem.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; ++i)
                if ((q.memoryTypeBits >> i & 1) && (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) ai.memoryTypeIndex = i;
            if (ai.memoryTypeIndex == UINT32_MAX || AllocateMemory(dev_, &ai, nullptr, &x.memory)) { x.memory = VK_NULL_HANDLE; return false; }
            if (BindImageMemory(dev_, x.image, x.memory, 0)) return false;
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = x.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ci.imageFormat; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageViewUsageCreateInfo vu{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr, VK_IMAGE_USAGE_SAMPLED_BIT}; vi.pNext = &vu;
            if (CreateImageView(dev_, &vi, nullptr, &x.view)) { x.view = VK_NULL_HANDLE; return false; }
            VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; sa.descriptorPool = p.pool; sa.descriptorSetCount = 1; sa.pSetLayouts = &sets_;
            if (AllocateDescriptorSets(dev_, &sa, &x.set)) return false;
            const VkDescriptorImageInfo in{VK_NULL_HANDLE, x.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = x.set; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &in;
            UpdateDescriptorSets(dev_, 1, &w, 0, nullptr);
        }
        return true;
    }
    void free(Pictures& p) {
        for (Picture& x : p.all) {
            if (x.view) DestroyImageView(dev_, x.view, nullptr);
            if (x.image) DestroyImage(dev_, x.image, nullptr);
            if (x.memory) FreeMemory(dev_, x.memory, nullptr);
        }
        if (p.pool) DestroyDescriptorPool(dev_, p.pool, nullptr);
        p = {};
    }
    // Draws `from` (SHADER_READ_ONLY) over all of `to` (COLOR_ATTACHMENT, kFormat)
    void record(VkCommandBuffer c, const Picture& from, VkImageView to, VkExtent2D size, float paper, float peak, bool decode) const {
        VkRenderingAttachmentInfo ra{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        ra.imageView = to; ra.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; ra.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; ra.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO}; ri.renderArea.extent = size; ri.layerCount = 1; ri.colorAttachmentCount = 1; ri.pColorAttachments = &ra;
        CmdBeginRendering(c, &ri);
        CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
        CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &from.set, 0, nullptr);
        const VkViewport vp{0, 0, float(size.width), float(size.height), 0, 1}; const VkRect2D all{{0, 0}, size};
        CmdSetViewport(c, 0, 1, &vp); CmdSetScissor(c, 0, 1, &all);
        const struct { float paper, peak, knee; uint32_t decode; } k{paper, peak, knee(), decode};
        CmdPushConstants(c, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof k, &k);
        CmdDraw(c, 3, 1, 0, 0);
        CmdEndRendering(c);
    }
    void shutdown() {
        if (pipeline_) DestroyPipeline(dev_, pipeline_, nullptr);
        if (layout_) DestroyPipelineLayout(dev_, layout_, nullptr);
        if (sets_) DestroyDescriptorSetLayout(dev_, sets_, nullptr);
        if (sampler_) DestroySampler(dev_, sampler_, nullptr);
        pipeline_ = VK_NULL_HANDLE; layout_ = VK_NULL_HANDLE; sets_ = VK_NULL_HANDLE; sampler_ = VK_NULL_HANDLE;
    }
    static float knee() {   // where, in linear light, the brightening starts. EVERLIT_HDR_KNEE: for tuning
        static const float k = [] { const char* e = own_env("HDR_KNEE"); const float v = e ? std::strtof(e, nullptr) : 0.6f; return v >= 0.3f && v <= 0.95f ? v : 0.6f; }();
        return k;
    }
private:
#define X(f) PFN_vk##f f = nullptr;
    EVERLIT_EXPAND_FUNCTIONS(X)
#undef X
    VkDevice dev_ = VK_NULL_HANDLE; VkSampler sampler_ = VK_NULL_HANDLE; VkDescriptorSetLayout sets_ = VK_NULL_HANDLE; VkPipelineLayout layout_ = VK_NULL_HANDLE; VkPipeline pipeline_ = VK_NULL_HANDLE;
};
}  // namespace amdnr
