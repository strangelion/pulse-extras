/* Bounded reusable storage-buffer compute executor. Caller owns buffers
 * and serializes device/queue access. Last binding is write-only output;
 * all others are read-only. No wait, CPU mapping, or dynamic frame queue. */
#ifndef PULSE_VK_COMPUTE_H
#define PULSE_VK_COMPUTE_H
#include <vulkan/vulkan.h>
#include <stdint.h>
#include <stddef.h>
#define PULSE_VK_COMPUTE_FUNCTIONS(X) \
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
    uint32_t pending,failed,bindings,push_bytes;
#define PULSE_VK_COMPUTE_DECL(name) PFN_vk##name name;
    PULSE_VK_COMPUTE_FUNCTIONS(PULSE_VK_COMPUTE_DECL)
#undef PULSE_VK_COMPUTE_DECL
} PulseVkCompute;


VkResult pulse_vk_compute_create(PulseVkCompute *l,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
    uint32_t family,const uint32_t *spirv,size_t bytes,uint32_t bindings,uint32_t push_bytes);
VkResult pulse_vk_compute_submit(PulseVkCompute *l,const VkDescriptorBufferInfo *buffers,uint32_t count,
    const void *params,uint32_t param_bytes,uint32_t groups_x,uint32_t groups_y);
VkResult pulse_vk_compute_poll(PulseVkCompute *l);
VkResult pulse_vk_compute_destroy(PulseVkCompute *l);
#endif
