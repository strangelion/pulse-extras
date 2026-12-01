#include "compute.h"

VkResult pulse_vk_compute_destroy(PulseVkCompute *l){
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
    *l=(PulseVkCompute){0};return VK_SUCCESS;
}
VkResult pulse_vk_compute_create(PulseVkCompute *l,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,uint32_t family,
                              const uint32_t *spirv,size_t bytes,uint32_t count,uint32_t push_bytes){
    if(!l||l->device||!get||!device||!queue||!spirv||bytes<20||bytes>65536||bytes%4||
       spirv[0]!=0x07230203u||count<2||count>4||!push_bytes||push_bytes>128||push_bytes%4)return VK_ERROR_INITIALIZATION_FAILED;
    l->device=device;l->queue=queue;l->bindings=count;l->push_bytes=push_bytes;
#define PULSE_VK_COMPUTE_LOAD(name) l->name=(PFN_vk##name)get(device,"vk" #name);if(!l->name){*l=(PulseVkCompute){0};return VK_ERROR_INITIALIZATION_FAILED;}
    PULSE_VK_COMPUTE_FUNCTIONS(PULSE_VK_COMPUTE_LOAD)
#undef PULSE_VK_COMPUTE_LOAD
    VkShaderModule shader=VK_NULL_HANDLE;
    VkDescriptorSetLayoutBinding bindings[4]={0};
    for(uint32_t i=0;i<count;i++)bindings[i]=(VkDescriptorSetLayoutBinding){.binding=i,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo sl={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=count,.pBindings=bindings};
    VkResult r=l->CreateDescriptorSetLayout(device,&sl,NULL,&l->set_layout);
    if(r!=VK_SUCCESS)goto failed;
    VkPushConstantRange range={.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT,.size=push_bytes};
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
    VkDescriptorPoolSize pool_size={VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,count};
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
    (void)pulse_vk_compute_destroy(l);return r;
}
VkResult pulse_vk_compute_poll(PulseVkCompute *l){
    if(!l||!l->device)return VK_ERROR_INITIALIZATION_FAILED;
    if(l->failed)return VK_ERROR_DEVICE_LOST;
    if(!l->pending)return VK_SUCCESS;
    VkResult r=l->GetFenceStatus(l->device,l->fence);
    if(r==VK_SUCCESS)l->pending=0;
    else if(r==VK_ERROR_DEVICE_LOST){l->pending=0;l->failed=1;}
    return r;
}
VkResult pulse_vk_compute_submit(PulseVkCompute *l,const VkDescriptorBufferInfo *buffers,uint32_t count,
    const void *params,uint32_t param_bytes,uint32_t gx,uint32_t gy){
    if(!l||!l->device||!l->pipeline)return VK_ERROR_INITIALIZATION_FAILED;
    if(l->failed)return VK_ERROR_DEVICE_LOST;
    if(l->pending)return VK_NOT_READY;
    if(!buffers||count!=l->bindings||count<2||count>4||!params||param_bytes!=l->push_bytes||
       !gx||!gy||gx>256||gy>256)return VK_ERROR_INITIALIZATION_FAILED;
    for(uint32_t i=0;i<count;i++){
        if(!buffers[i].buffer||buffers[i].offset||!buffers[i].range||buffers[i].range>16u*1024u*1024u)
            return VK_ERROR_INITIALIZATION_FAILED;
        for(uint32_t j=0;j<i;j++)if(buffers[i].buffer==buffers[j].buffer)return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult r=l->ResetCommandPool(l->device,l->commands,0);if(r!=VK_SUCCESS)goto failed;
    r=l->ResetFences(l->device,1,&l->fence);if(r!=VK_SUCCESS)goto failed;
    VkWriteDescriptorSet writes[4]={0};
    VkBufferMemoryBarrier incoming[4]={0};
    for(uint32_t i=0;i<count;i++){
        writes[i]=(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=l->set,.dstBinding=i,
            .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&buffers[i]};
        incoming[i]=(VkBufferMemoryBarrier){.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask=i+1==count?VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
            .buffer=buffers[i].buffer,.offset=0,.size=buffers[i].range};
    }
    l->UpdateDescriptorSets(l->device,count,writes,0,NULL);
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    r=l->BeginCommandBuffer(l->command,&begin);if(r!=VK_SUCCESS)goto failed;
    l->CmdPipelineBarrier(l->command,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,NULL,count,incoming,0,NULL);
    l->CmdBindPipeline(l->command,VK_PIPELINE_BIND_POINT_COMPUTE,l->pipeline);
    l->CmdBindDescriptorSets(l->command,VK_PIPELINE_BIND_POINT_COMPUTE,l->layout,0,1,&l->set,0,NULL);
    l->CmdPushConstants(l->command,l->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,param_bytes,params);
    l->CmdDispatch(l->command,gx,gy,1);
    VkBufferMemoryBarrier outgoing={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_SHADER_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=buffers[count-1].buffer,.offset=0,.size=buffers[count-1].range};
    l->CmdPipelineBarrier(l->command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,NULL,1,&outgoing,0,NULL);
    r=l->EndCommandBuffer(l->command);if(r!=VK_SUCCESS)goto failed;
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&l->command};
    r=l->QueueSubmit(l->queue,1,&submit,l->fence);if(r!=VK_SUCCESS)goto failed;
    l->pending=1;return VK_SUCCESS;
failed:
    if(r==VK_ERROR_DEVICE_LOST)l->failed=1;
    return r;
}
