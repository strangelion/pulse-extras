/* Optional Vulkan 1.0 compute backend. Requires official Vulkan headers
 * and loader at build time; existing Win32 DLLs do not link this module.
 * One job in flight per instance, externally synchronized owner/queue.
 * The caller owns source/target buffers and keeps them alive until poll
 * returns success. Buffers must be exclusive to this queue family (or
 * concurrent-sharing), nonoverlapping, with STORAGE_BUFFER usage.
 * External-memory ownership/layout and capture consent belong to caller.
 */
#ifndef PULSE_RENDER_VULKAN_LENS_H
#define PULSE_RENDER_VULKAN_LENS_H
#include <vulkan/vulkan.h>
#include "../policy.h"
#include <stddef.h>

typedef struct {
    uint32_t source_width,source_height,source_stride;
    uint32_t x,y,width,height,radius;
    PulseLensOptions optics;
} PulseVkLensConfig;

typedef struct {float shape[4],crop[4],sampling[4],effects[4];} PulseVkLensConstants;
_Static_assert(sizeof(PulseVkLensConstants)==64,"Vulkan lens push constant ABI");

#define PULSE_VK_LENS_FUNCTIONS(X) \
    X(DestroyFence) \
    X(DestroyCommandPool) \
    X(DestroyDescriptorPool) \
    X(DestroyPipeline) \
    X(DestroyPipelineLayout) \
    X(DestroyDescriptorSetLayout) \
    X(CreateDescriptorSetLayout) \
    X(CreatePipelineLayout) \
    X(CreateShaderModule) \
    X(CreateComputePipelines) \
    X(DestroyShaderModule) \
    X(CreateDescriptorPool) \
    X(AllocateDescriptorSets) \
    X(CreateCommandPool) \
    X(AllocateCommandBuffers) \
    X(CreateFence) \
    X(GetFenceStatus) \
    X(ResetCommandPool) \
    X(ResetFences) \
    X(UpdateDescriptorSets) \
    X(BeginCommandBuffer) \
    X(CmdPipelineBarrier) \
    X(CmdBindPipeline) \
    X(CmdBindDescriptorSets) \
    X(CmdPushConstants) \
    X(CmdDispatch) \
    X(EndCommandBuffer) \
    X(QueueSubmit)

typedef struct {
    VkDevice device;
    VkQueue queue;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkDescriptorPool descriptors;
    VkDescriptorSet set;
    VkCommandPool commands;
    VkCommandBuffer command;
    VkFence fence;
    uint32_t pending,failed;
#define PULSE_VK_LENS_DECL(name) PFN_vk##name name;
    PULSE_VK_LENS_FUNCTIONS(PULSE_VK_LENS_DECL)
#undef PULSE_VK_LENS_DECL
} PulseVkLens;

static inline int pulse_vk_lens_config_valid(PulseVkLensConfig c){
    if(!c.source_width||!c.source_height||!c.width||!c.height||
       c.source_width>2048||c.source_height>2048||c.source_stride<c.source_width||
       c.source_stride>2048||c.width>c.source_width||c.height>c.source_height||
       c.x>c.source_width-c.width||c.y>c.source_height-c.height)return 0;
    return (uint64_t)c.source_stride*c.source_height<=PULSE_RENDER_GPU_PIXELS&&
        (uint64_t)c.width*c.height<=PULSE_RENDER_GPU_PIXELS;
}

VkResult pulse_vk_lens_create_with_proc(PulseVkLens *lens,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,uint32_t family,
                              const uint32_t *spirv,size_t bytes);
#ifndef VK_NO_PROTOTYPES
VkResult pulse_vk_lens_create(PulseVkLens *lens,VkDevice device,VkQueue queue,uint32_t family,
                              const uint32_t *spirv,size_t bytes);
#endif
VkResult pulse_vk_lens_submit(PulseVkLens *lens,PulseVkLensConfig config,
                              VkBuffer source,VkDeviceSize source_bytes,VkBuffer target,VkDeviceSize target_bytes);
/* Nonblocking. VK_NOT_READY means keep resources alive. No wait or flush. */
VkResult pulse_vk_lens_poll(PulseVkLens *lens);
/* Returns VK_NOT_READY instead of destroying a pending job. */
VkResult pulse_vk_lens_destroy(PulseVkLens *lens);
#endif
