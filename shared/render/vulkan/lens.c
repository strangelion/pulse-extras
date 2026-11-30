#include "lens.h"

VkResult pulse_vk_lens_destroy(PulseVkLens *l){
    if(!l)return VK_ERROR_INITIALIZATION_FAILED;
    if(l->pending)return VK_NOT_READY;
    if(l->device){
        if(l->fence)l->DestroyFence(l->device,l->fence,NULL);
        if(l->commands)l->DestroyCommandPool(l->device,l->commands,NULL);
        if(l->descriptors)l->DestroyDescriptorPool(l->device,l->descriptors,NULL);
        if(l->pipeline)l->DestroyPipeline(l->device,l->pipeline,NULL);
        if(l->layout)l->DestroyPipelineLayout(l->device,l->layout,NULL);
        if(l->set_layout)l->DestroyDescriptorSetLayout(l->device,l->set_layout,NULL);
    }
    *l=(PulseVkLens){0};return VK_SUCCESS;
}
VkResult pulse_vk_lens_create_with_proc(PulseVkLens *l,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,uint32_t family,
                              const uint32_t *spirv,size_t bytes){
    if(!l||l->device||!get||!device||!queue||!spirv||bytes<20||bytes>65536||bytes%4||
       spirv[0]!=0x07230203u)return VK_ERROR_INITIALIZATION_FAILED;
    l->device=device;l->queue=queue;
#define PULSE_VK_LENS_LOAD(name) l->name=(PFN_vk##name)get(device,"vk" #name);if(!l->name){*l=(PulseVkLens){0};return VK_ERROR_INITIALIZATION_FAILED;}
    PULSE_VK_LENS_FUNCTIONS(PULSE_VK_LENS_LOAD)
#undef PULSE_VK_LENS_LOAD
    VkShaderModule shader=VK_NULL_HANDLE;
    VkDescriptorSetLayoutBinding bindings[2]={
        {.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding=1,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo sl={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=2,.pBindings=bindings};
    VkResult r=l->CreateDescriptorSetLayout(device,&sl,NULL,&l->set_layout);
    if(r!=VK_SUCCESS)goto failed;
    VkPushConstantRange range={.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT,.size=sizeof(PulseVkLensConstants)};
    VkPipelineLayoutCreateInfo pl={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,.pSetLayouts=&l->set_layout,
        .pushConstantRangeCount=1,.pPushConstantRanges=&range};
    r=l->CreatePipelineLayout(device,&pl,NULL,&l->layout);if(r!=VK_SUCCESS)goto failed;
    VkShaderModuleCreateInfo sm={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=bytes,.pCode=spirv};
    r=l->CreateShaderModule(device,&sm,NULL,&shader);if(r!=VK_SUCCESS)goto failed;
    VkComputePipelineCreateInfo cp={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=shader,.pName="main"},
        .layout=l->layout};
    r=l->CreateComputePipelines(device,VK_NULL_HANDLE,1,&cp,NULL,&l->pipeline);
    l->DestroyShaderModule(device,shader,NULL);shader=VK_NULL_HANDLE;
    if(r!=VK_SUCCESS)goto failed;
    VkDescriptorPoolSize pool_size={VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2};
    VkDescriptorPoolCreateInfo dp={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=1,.pPoolSizes=&pool_size};
    r=l->CreateDescriptorPool(device,&dp,NULL,&l->descriptors);if(r!=VK_SUCCESS)goto failed;
    VkDescriptorSetAllocateInfo ds={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=l->descriptors,
        .descriptorSetCount=1,.pSetLayouts=&l->set_layout};
    r=l->AllocateDescriptorSets(device,&ds,&l->set);if(r!=VK_SUCCESS)goto failed;
    VkCommandPoolCreateInfo pool={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,.queueFamilyIndex=family};
    r=l->CreateCommandPool(device,&pool,NULL,&l->commands);if(r!=VK_SUCCESS)goto failed;
    VkCommandBufferAllocateInfo cb={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=l->commands,
        .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    r=l->AllocateCommandBuffers(device,&cb,&l->command);if(r!=VK_SUCCESS)goto failed;
    VkFenceCreateInfo fence={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    r=l->CreateFence(device,&fence,NULL,&l->fence);if(r!=VK_SUCCESS)goto failed;
    return VK_SUCCESS;
failed:
    if(shader)l->DestroyShaderModule(device,shader,NULL);
    (void)pulse_vk_lens_destroy(l);return r;
}
VkResult pulse_vk_lens_poll(PulseVkLens *l){
    if(!l||!l->device)return VK_ERROR_INITIALIZATION_FAILED;
    if(l->failed)return VK_ERROR_DEVICE_LOST;
    if(!l->pending)return VK_SUCCESS;
    VkResult r=l->GetFenceStatus(l->device,l->fence);
    if(r==VK_SUCCESS)l->pending=0;
    else if(r==VK_ERROR_DEVICE_LOST){l->pending=0;l->failed=1;}
    return r;
}
VkResult pulse_vk_lens_submit(PulseVkLens *l,PulseVkLensConfig c,VkBuffer source,VkDeviceSize source_bytes,
                              VkBuffer target,VkDeviceSize target_bytes){
    if(!l||!l->device||!l->pipeline)return VK_ERROR_INITIALIZATION_FAILED;
    if(l->failed)return VK_ERROR_DEVICE_LOST;
    if(l->pending)return VK_NOT_READY;
    if(!pulse_vk_lens_config_valid(c)||!source||!target||source==target)return VK_ERROR_INITIALIZATION_FAILED;
    VkDeviceSize src_size=(VkDeviceSize)c.source_stride*c.source_height*4u,dst_size=(VkDeviceSize)c.width*c.height*4u;
    if(source_bytes<src_size||target_bytes<dst_size)return VK_ERROR_INITIALIZATION_FAILED;
    PulseLensOptions v=pulse_render_lens_clamp(c.optics);
    PulseVkLensConstants params={
        {(float)c.width,(float)c.height,(float)pulse_render_radius(c.radius,c.width,c.height),(float)v.refraction},
        {(float)c.x,(float)c.y,(float)c.source_width,(float)c.source_height},
        {(float)c.source_stride,0,(float)v.blur,(float)v.dispersion},
        {(float)v.highlight/100.0f,0,0,0}};
    VkResult r=l->ResetCommandPool(l->device,l->commands,0);if(r!=VK_SUCCESS)goto failed;
    r=l->ResetFences(l->device,1,&l->fence);if(r!=VK_SUCCESS)goto failed;
    VkDescriptorBufferInfo buffers[2]={{source,0,src_size},{target,0,dst_size}};
    VkWriteDescriptorSet writes[2]={
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=l->set,.dstBinding=0,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&buffers[0]},
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=l->set,.dstBinding=1,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&buffers[1]}};
    l->UpdateDescriptorSets(l->device,2,writes,0,NULL);
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    r=l->BeginCommandBuffer(l->command,&begin);if(r!=VK_SUCCESS)goto failed;
    VkBufferMemoryBarrier incoming={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_SHADER_READ_BIT,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.buffer=source,.offset=0,.size=src_size};
    l->CmdPipelineBarrier(l->command,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,NULL,1,&incoming,0,NULL);
    l->CmdBindPipeline(l->command,VK_PIPELINE_BIND_POINT_COMPUTE,l->pipeline);
    l->CmdBindDescriptorSets(l->command,VK_PIPELINE_BIND_POINT_COMPUTE,l->layout,0,1,&l->set,0,NULL);
    l->CmdPushConstants(l->command,l->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),&params);
    l->CmdDispatch(l->command,(c.width+7u)/8u,(c.height+7u)/8u,1);
    VkBufferMemoryBarrier outgoing={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_SHADER_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.buffer=target,.offset=0,.size=dst_size};
    l->CmdPipelineBarrier(l->command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0,0,NULL,1,&outgoing,0,NULL);
    r=l->EndCommandBuffer(l->command);if(r!=VK_SUCCESS)goto failed;
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&l->command};
    r=l->QueueSubmit(l->queue,1,&submit,l->fence);if(r!=VK_SUCCESS)goto failed;
    l->pending=1;return VK_SUCCESS;
failed:
    if(r==VK_ERROR_DEVICE_LOST)l->failed=1;
    return r;
}

#ifndef VK_NO_PROTOTYPES
VkResult pulse_vk_lens_create(PulseVkLens *l,VkDevice device,VkQueue queue,uint32_t family,const uint32_t *spirv,size_t bytes){
    return pulse_vk_lens_create_with_proc(l,vkGetDeviceProcAddr,device,queue,family,spirv,bytes);
}
#endif
