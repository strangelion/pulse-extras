#include "present_win32.h"
#include <string.h>
static int owner(const PulseVkPresent *p){
    return p&&p->group&&p->group->device&&p->group->owner==GetCurrentThreadId();
}
static VkResult present_open(PulseVkPresent *p,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t w,uint32_t h,int exported){
    if(!p||p->group||!g||!g->device||g->owner!=GetCurrentThreadId()||(!exported&&!comp)||
       !w||!h||w>2048||h>2048||(uint64_t)w*h>PULSE_RENDER_GPU_PIXELS)return VK_ERROR_INITIALIZATION_FAILED;
    /* Reserve shared image and compositor backing (logical bytes). */
    uint64_t reserve=(uint64_t)w*h*8u;
    if(g->clients>=PULSE_VK_SESSION_LIMIT||reserve>PULSE_VK_SESSION_BUDGET-g->reserved)return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    p->group=g;p->reserved=reserve;g->reserved+=reserve;++g->clients;
    VkResult r=exported==1?pulse_vk_dx_create_export(&p->bridge,g->get,g->device,g->queue,g->family,g->d3d,w,h):
        pulse_vk_dx_create(&p->bridge,g->get,g->device,g->queue,g->family,g->d3d,w,h);
    if(r!=VK_SUCCESS)goto failed;
    if(!exported&&!pulse_comp_attach(&p->presenter,comp,window)){r=VK_ERROR_INITIALIZATION_FAILED;goto failed;}
    return VK_SUCCESS;
failed:
    (void)pulse_vk_present_close(p);return r;
}
VkResult pulse_vk_present_open(PulseVkPresent *p,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t w,uint32_t h){
    return present_open(p,g,comp,window,w,h,0);
}
VkResult pulse_vk_present_open_export(PulseVkPresent *p,PulseVkDxDevice *g,uint32_t w,uint32_t h){
    return present_open(p,g,NULL,NULL,w,h,1);
}
VkResult pulse_vk_present_open_buffer(PulseVkPresent *p,PulseVkDxDevice *g,uint32_t w,uint32_t h){
    return present_open(p,g,NULL,NULL,w,h,2);
}
VkResult pulse_vk_present_submit(PulseVkPresent *p,VkBuffer source,VkDeviceSize bytes){
    if(!owner(p)||p->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(p->failed)return VK_ERROR_DEVICE_LOST;
    if(p->bridge.export_handle&&!p->bridge.peer_process)return VK_ERROR_INITIALIZATION_FAILED;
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
    if(p->bridge.export_handle){
        r=pulse_vk_dx_reclaim_output(&p->bridge);
        if(r==VK_SUCCESS)pulse_render_inc(&p->frames);
        else if(r!=VK_NOT_READY)p->failed=1;
        return r;
    }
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
    if(p->bridge.export_handle&&p->bridge.state==PULSE_VK_DX_OFFERED){
        VkResult reclaim=pulse_vk_dx_reclaim_output(&p->bridge);
        if(reclaim!=VK_SUCCESS&&p->bridge.state!=PULSE_VK_DX_FAILED)return reclaim;
    }
    pulse_comp_detach(&p->presenter);
    VkResult r=pulse_vk_dx_destroy(&p->bridge);if(r!=VK_SUCCESS)return r;
    p->group->reserved-=p->reserved;--p->group->clients;*p=(PulseVkPresent){0};return VK_SUCCESS;
}

static int scene_owner(const PulseVkScene *s){
    return s&&s->group&&s->group->device&&s->group->owner==GetCurrentThreadId();
}
static int scene_dims(uint32_t w,uint32_t h){
    return w&&h&&w<=2048u&&h<=2048u&&(uint64_t)w*h<=PULSE_RENDER_GPU_PIXELS;
}
static VkResult flush_buffer(PulseVkDxDevice *g,const PulseVkSceneBuffer *b,VkDeviceSize size){
    if(b->coherent||!size)return VK_SUCCESS;
    if(!g->FlushMappedMemoryRanges)return VK_ERROR_FEATURE_NOT_PRESENT;
    VkDeviceSize atom=g->non_coherent_atom_size>1?g->non_coherent_atom_size:1;
    VkDeviceSize aligned=pulse_render_align_up(size,atom);
    if(aligned>b->alloc_size)aligned=VK_WHOLE_SIZE;
    VkMappedMemoryRange range={.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,.memory=b->memory,.offset=0,.size=aligned};
    return g->FlushMappedMemoryRanges(g->device,1,&range);
}
static VkResult scene_buffer(PulseVkScene *s,unsigned i,VkDeviceSize bytes,int upload,
    PFN_vkMapMemory map){
    PulseVkDxDevice *g=s->group;PulseVkSceneBuffer *b=&s->buffers[i];
    b->bytes=bytes;
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,
        .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|(upload?0u:VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkResult r=g->CreateBuffer(g->device,&bi,NULL,&b->buffer);if(r!=VK_SUCCESS)return r;
    VkMemoryRequirements req;g->GetBufferMemoryRequirements(g->device,b->buffer,&req);
    if(!req.size||g->reserved>PULSE_VK_SESSION_BUDGET||
       req.size>PULSE_VK_SESSION_BUDGET-g->reserved)return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    uint32_t props[32]={0};
    uint32_t count=g->memory.memoryTypeCount<=32u?g->memory.memoryTypeCount:32u;
    for(uint32_t j=0;j<count;j++)props[j]=g->memory.memoryTypes[j].propertyFlags;
    int coherent=1;
    uint32_t type=pulse_render_vk_select_memory(req.memoryTypeBits,props,count,
        upload?PULSE_VK_MEM_HOST_UPLOAD:PULSE_VK_MEM_DEVICE_LOCAL,&coherent);
    if(type==UINT32_MAX||(upload&&!coherent&&!g->FlushMappedMemoryRanges))return VK_ERROR_FEATURE_NOT_PRESENT;
    VkMemoryAllocateInfo mi={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    r=g->AllocateMemory(g->device,&mi,NULL,&b->memory);if(r!=VK_SUCCESS)return r;
    b->alloc_size=req.size;b->coherent=(uint32_t)(coherent!=0);
    g->reserved+=req.size;s->reserved+=req.size;
    r=g->BindBufferMemory(g->device,b->buffer,b->memory,0);if(r!=VK_SUCCESS)return r;
    if(upload){
        r=map(g->device,b->memory,0,bytes,0,&b->mapped);if(r!=VK_SUCCESS)return r;
        memset(b->mapped,0,(size_t)bytes);
        r=flush_buffer(g,b,bytes);if(r!=VK_SUCCESS)return r;
    }
    return VK_SUCCESS;
}
static VkResult scene_open(PulseVkScene *s,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,
    const uint32_t *spirv,size_t bytes,int exported){
    if(!s||s->group||!g||!g->device||g->owner!=GetCurrentThreadId()||
       !scene_dims(w,h)||!scene_dims(aw,ah)||!max_items||max_items>PULSE_BATCH_MAX_ITEMS)
        return VK_ERROR_INITIALIZATION_FAILED;
    uint32_t tiles=((w+7u)/8u)*((h+7u)/8u);
    if(tiles>PULSE_BATCH_MAX_TILES)return VK_ERROR_INITIALIZATION_FAILED;
    if(g->clients>=PULSE_VK_SESSION_LIMIT-(exported==2?0u:1u))return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    PFN_vkMapMemory map=(PFN_vkMapMemory)g->get(g->device,"vkMapMemory");
    PFN_vkUnmapMemory unmap=(PFN_vkUnmapMemory)g->get(g->device,"vkUnmapMemory");
    if(!map||!unmap)return VK_ERROR_FEATURE_NOT_PRESENT;
    s->group=g;++g->clients;s->unmap=unmap;
    s->width=w;s->height=h;s->aw=aw;s->ah=ah;s->max_items=max_items;s->tiles=tiles;
    uint64_t refs=(uint64_t)tiles*max_items;
    if(refs>PULSE_BATCH_MAX_REFS)refs=PULSE_BATCH_MAX_REFS;
    s->bin_words=tiles+1u+(uint32_t)refs;
    VkResult r=VK_ERROR_OUT_OF_HOST_MEMORY;
    s->scratch=HeapAlloc(GetProcessHeap(),0,(size_t)tiles*sizeof(uint32_t));
    if(!s->scratch)goto failed;
    r=scene_buffer(s,0,(VkDeviceSize)aw*ah*4u,1,map);if(r!=VK_SUCCESS)goto failed;
    r=scene_buffer(s,1,(VkDeviceSize)max_items*sizeof(PulseBatchItem),1,map);if(r!=VK_SUCCESS)goto failed;
    r=scene_buffer(s,2,(VkDeviceSize)s->bin_words*4u,1,map);if(r!=VK_SUCCESS)goto failed;
    r=scene_buffer(s,3,(VkDeviceSize)w*h*4u,0,map);if(r!=VK_SUCCESS)goto failed;
    r=pulse_vk_batch_create(&s->batch,g->get,g->device,g->queue,g->family,spirv,bytes);
    if(r!=VK_SUCCESS)goto failed;
    if(exported!=2){
        r=exported?pulse_vk_present_open_export(&s->present,g,w,h):
            pulse_vk_present_open(&s->present,g,comp,window,w,h);
        if(r!=VK_SUCCESS)goto failed;
    }
    return VK_SUCCESS;
failed:
    (void)pulse_vk_scene_close(s);return r;
}
VkResult pulse_vk_scene_open(PulseVkScene *s,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,
    const uint32_t *spirv,size_t bytes){
    return scene_open(s,g,comp,window,w,h,aw,ah,max_items,spirv,bytes,0);
}
VkResult pulse_vk_scene_open_compute(PulseVkScene *s,PulseVkDxDevice *g,
    uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,const uint32_t *spirv,size_t bytes){
    return scene_open(s,g,NULL,NULL,w,h,aw,ah,max_items,spirv,bytes,2);
}
VkResult pulse_vk_scene_open_export(PulseVkScene *s,PulseVkDxDevice *g,
    uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,const uint32_t *spirv,size_t bytes){
    return scene_open(s,g,NULL,NULL,w,h,aw,ah,max_items,spirv,bytes,1);
}
HRESULT pulse_vk_scene_duplicate_output(PulseVkScene *s,HANDLE process,HANDLE *remote,LUID *adapter){
    if(!scene_owner(s)||s->closing||s->phase||s->failed)return E_INVALIDARG;
    return pulse_vk_dx_duplicate_output(&s->present.bridge,process,remote,adapter);
}
VkResult pulse_vk_scene_upload(PulseVkScene *s,PulseBatchRegion region,
    const uint8_t *rgba,size_t bytes,uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy){
    if(!scene_owner(s)||s->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(s->failed)return VK_ERROR_DEVICE_LOST;
    if(s->phase)return VK_NOT_READY;
    if(!pulse_batch_atlas_rgba(s->buffers[0].mapped,(size_t)s->aw*s->ah,s->aw,s->ah,
        region,rgba,bytes,stride,rows,sx,sy))return VK_ERROR_INITIALIZATION_FAILED;
    return flush_buffer(s->group,&s->buffers[0],s->buffers[0].bytes);
}
VkResult pulse_vk_scene_upload_pbgra(PulseVkScene *s,PulseBatchRegion region,
    const uint8_t *pbgra,size_t bytes,uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy){
    if(!scene_owner(s)||s->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(s->failed)return VK_ERROR_DEVICE_LOST;
    if(s->phase)return VK_NOT_READY;
    if(!pulse_batch_atlas_pbgra(s->buffers[0].mapped,(size_t)s->aw*s->ah,s->aw,s->ah,
        region,pbgra,bytes,stride,rows,sx,sy))return VK_ERROR_INITIALIZATION_FAILED;
    return flush_buffer(s->group,&s->buffers[0],s->buffers[0].bytes);
}
VkResult pulse_vk_scene_submit_extent(PulseVkScene *s,uint32_t w,uint32_t h,
    const PulseBatchItem *items,uint32_t count,uint32_t clear){
    if(!scene_owner(s)||s->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(s->failed)return VK_ERROR_DEVICE_LOST;
    if(s->phase)return VK_NOT_READY;
    if(s->present.bridge.export_handle&&!s->present.bridge.peer_process)return VK_ERROR_INITIALIZATION_FAILED;
    if(count>s->max_items||(!items&&count))return VK_ERROR_INITIALIZATION_FAILED;
    if(!w||!h||w>s->width||h>s->height||(s->present.group&&(w!=s->width||h!=s->height)))
        return VK_ERROR_INITIALIZATION_FAILED;
    PulseBatchConfig cfg={w,h,s->aw,s->ah,count,(w+7u)/8u,(h+7u)/8u,clear};
    PulseVkSceneBuffer *b=s->buffers;
    if(count)memmove(b[1].mapped,items,(size_t)count*sizeof(*items));
    uint32_t words=pulse_batch_build(cfg,b[1].mapped,b[2].mapped,s->bin_words,s->scratch,s->tiles);
    if(!words)return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r=flush_buffer(s->group,&b[1],(VkDeviceSize)(count?count:1u)*sizeof(PulseBatchItem));
    if(r!=VK_SUCCESS){if(r==VK_ERROR_DEVICE_LOST)s->failed=1;return r;}
    r=flush_buffer(s->group,&b[2],(VkDeviceSize)words*4u);
    if(r!=VK_SUCCESS){if(r==VK_ERROR_DEVICE_LOST)s->failed=1;return r;}
    r=pulse_vk_batch_submit(&s->batch,cfg,words,b[0].buffer,b[0].bytes,
        b[1].buffer,b[1].bytes,b[2].buffer,b[2].bytes,b[3].buffer,b[3].bytes);
    if(r==VK_SUCCESS)s->phase=1;
    else if(r==VK_ERROR_DEVICE_LOST)s->failed=1;
    return r;
}
VkResult pulse_vk_scene_submit(PulseVkScene *s,const PulseBatchItem *items,uint32_t count,uint32_t clear){
    if(!s)return VK_ERROR_INITIALIZATION_FAILED;
    return pulse_vk_scene_submit_extent(s,s->width,s->height,items,count,clear);
}
VkResult pulse_vk_scene_poll(PulseVkScene *s){
    if(!scene_owner(s)||s->closing)return VK_ERROR_INITIALIZATION_FAILED;
    if(s->failed)return VK_ERROR_DEVICE_LOST;
    if(!s->phase)return VK_NOT_READY;
    VkResult r;
    if(s->phase==1){
        r=pulse_vk_compute_poll(&s->batch);if(r!=VK_SUCCESS)goto result;
        if(!s->present.group){s->phase=0;return VK_SUCCESS;}
        r=pulse_vk_present_submit(&s->present,s->buffers[3].buffer,s->buffers[3].bytes);
        if(r!=VK_SUCCESS)goto result;
        s->phase=2;
    }
    r=pulse_vk_present_poll(&s->present);
    if(r==VK_SUCCESS)s->phase=0;
result:
    if(r!=VK_SUCCESS&&r!=VK_NOT_READY)s->failed=1;
    return r;
}
VkResult pulse_vk_scene_close(PulseVkScene *s){
    if(!s)return VK_ERROR_INITIALIZATION_FAILED;
    if(!s->group)return VK_SUCCESS;
    if(!scene_owner(s))return VK_ERROR_INITIALIZATION_FAILED;
    s->closing=1;
    if(s->batch.pending)(void)pulse_vk_compute_poll(&s->batch);
    if(s->batch.pending)return VK_NOT_READY;
    VkResult r=pulse_vk_present_close(&s->present);if(r!=VK_SUCCESS)return r;
    r=pulse_vk_compute_destroy(&s->batch);if(r!=VK_SUCCESS)return r;
    PulseVkDxDevice *g=s->group;
    for(unsigned i=0;i<4;i++){
        PulseVkSceneBuffer *b=&s->buffers[i];
        if(b->mapped)s->unmap(g->device,b->memory);
        if(b->buffer)g->DestroyBuffer(g->device,b->buffer,NULL);
        if(b->memory)g->FreeMemory(g->device,b->memory,NULL);
    }
    if(s->scratch)HeapFree(GetProcessHeap(),0,s->scratch);
    g->reserved-=s->reserved;--g->clients;*s=(PulseVkScene){0};return VK_SUCCESS;
}
