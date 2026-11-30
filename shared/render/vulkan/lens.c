#include "lens.h"

VkResult pulse_vk_lens_create_with_proc(PulseVkLens *l,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,uint32_t family,const uint32_t *spirv,size_t bytes){
    return pulse_vk_compute_create(l,get,device,queue,family,spirv,bytes,2,sizeof(PulseVkLensConstants));
}
VkResult pulse_vk_lens_poll(PulseVkLens *l){return pulse_vk_compute_poll(l);}
VkResult pulse_vk_lens_destroy(PulseVkLens *l){return pulse_vk_compute_destroy(l);}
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
    VkDescriptorBufferInfo buffers[2]={{source,0,src_size},{target,0,dst_size}};
    return pulse_vk_compute_submit(l,buffers,2,&params,sizeof(params),(c.width+7u)/8u,(c.height+7u)/8u);
}
#ifndef VK_NO_PROTOTYPES
VkResult pulse_vk_lens_create(PulseVkLens *l,VkDevice device,VkQueue queue,uint32_t family,const uint32_t *spirv,size_t bytes){
    return pulse_vk_lens_create_with_proc(l,vkGetDeviceProcAddr,device,queue,family,spirv,bytes);
}
#endif
