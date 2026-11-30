#include "present_win32.h"
static int owner(const PulseVkPresent *p){
    return p&&p->group&&p->group->device&&p->group->owner==GetCurrentThreadId();
}
VkResult pulse_vk_present_open(PulseVkPresent *p,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t w,uint32_t h){
    if(!p||p->group||!g||!g->device||g->owner!=GetCurrentThreadId()||!comp||
       !w||!h||w>2048||h>2048||(uint64_t)w*h>PULSE_RENDER_GPU_PIXELS)return VK_ERROR_INITIALIZATION_FAILED;
    /* Reserve shared image and compositor backing (logical bytes). */
    uint64_t reserve=(uint64_t)w*h*8u;
    if(g->clients>=PULSE_VK_SESSION_LIMIT||reserve>PULSE_VK_SESSION_BUDGET-g->reserved)return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    p->group=g;p->reserved=reserve;g->reserved+=reserve;++g->clients;
    VkResult r=pulse_vk_dx_create(&p->bridge,g->get,g->device,g->queue,g->family,g->d3d,w,h);
    if(r!=VK_SUCCESS)goto failed;
    if(!pulse_comp_attach(&p->presenter,comp,window)){r=VK_ERROR_INITIALIZATION_FAILED;goto failed;}
    return VK_SUCCESS;
failed:
    (void)pulse_vk_present_close(p);return r;
}
VkResult pulse_vk_present_submit(PulseVkPresent *p,VkBuffer source,VkDeviceSize bytes){
    if(!owner(p)||p->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(p->failed)return VK_ERROR_DEVICE_LOST;
    if(p->bridge.state!=PULSE_VK_DX_READY){pulse_render_inc(&p->dropped);return VK_NOT_READY;}
    VkResult r=pulse_vk_dx_submit(&p->bridge,source,bytes);
    if(r!=VK_SUCCESS&&r!=VK_NOT_READY&&p->bridge.state==PULSE_VK_DX_FAILED)p->failed=1;
    return r;
}
VkResult pulse_vk_present_poll(PulseVkPresent *p){
    if(!owner(p)||p->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(p->failed)return VK_ERROR_DEVICE_LOST;
    VkResult r=pulse_vk_dx_poll(&p->bridge);
    if(r==VK_NOT_READY)return r;
    if(r!=VK_SUCCESS){p->failed=1;return r;}
    ID3D11Texture2D *image=NULL;
    HRESULT hr=pulse_vk_dx_acquire(&p->bridge,&image);
    if(hr==WAIT_TIMEOUT)return VK_NOT_READY;
    if(hr!=S_OK||!image){p->failed=1;return VK_ERROR_DEVICE_LOST;}
    PulseVkDxDevice *g=p->group;
    int drawn=pulse_comp_present(&p->presenter,g->d3d,g->context,image,p->bridge.width,p->bridge.height);
    g->context->lpVtbl->Flush(g->context);
    hr=pulse_vk_dx_release(&p->bridge);
    if(!drawn||hr!=S_OK){p->failed=1;return VK_ERROR_DEVICE_LOST;}
    pulse_render_inc(&p->frames);return VK_SUCCESS;
}
VkResult pulse_vk_present_close(PulseVkPresent *p){
    if(!p)return VK_ERROR_INITIALIZATION_FAILED;
    if(!p->group)return VK_SUCCESS;
    if(!owner(p))return VK_ERROR_INITIALIZATION_FAILED;
    p->closing=1;
    if(p->bridge.state==PULSE_VK_DX_PENDING)(void)pulse_vk_dx_poll(&p->bridge);
    if(p->bridge.state==PULSE_VK_DX_PENDING||p->bridge.state==PULSE_VK_DX_D3D_OWNED)return VK_NOT_READY;
    pulse_comp_detach(&p->presenter);
    VkResult r=pulse_vk_dx_destroy(&p->bridge);if(r!=VK_SUCCESS)return r;
    p->group->reserved-=p->reserved;--p->group->clients;*p=(PulseVkPresent){0};return VK_SUCCESS;
}
