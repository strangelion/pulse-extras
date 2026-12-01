#include "session_win32.h"

static int group_owner(const PulseVkDxDevice *g){
    return g&&g->owner==GetCurrentThreadId()&&g->device;
}
static int session_owner(const PulseVkDxSession *s){return s&&group_owner(s->group);}
VkResult pulse_vk_session_device_close(PulseVkDxDevice *g){
    if(!g)return VK_ERROR_INITIALIZATION_FAILED;
    if(g->owner&&g->owner!=GetCurrentThreadId())return VK_ERROR_INITIALIZATION_FAILED;
    if(g->clients)return VK_NOT_READY;
    if(g->device&&g->DestroyDevice)g->DestroyDevice(g->device,NULL);
    if(g->instance&&g->DestroyInstance)g->DestroyInstance(g->instance,NULL);
    if(g->context)g->context->lpVtbl->Release(g->context);
    if(g->d3d)g->d3d->lpVtbl->Release(g->d3d);
    if(g->loader)FreeLibrary(g->loader);
    *g=(PulseVkDxDevice){0};return VK_SUCCESS;
}
VkResult pulse_vk_session_device_open(PulseVkDxDevice *g,ID3D11Device *d3d){
    if(!g||g->owner||!d3d)return VK_ERROR_INITIALIZATION_FAILED;
    g->owner=GetCurrentThreadId();g->loader=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    VkResult r=VK_ERROR_INCOMPATIBLE_DRIVER;
    if(!g->loader)goto failed;
    PFN_vkGetInstanceProcAddr get=(PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(g->loader,"vkGetInstanceProcAddr");
    if(!get)goto failed;
    PFN_vkCreateInstance create=(PFN_vkCreateInstance)get(NULL,"vkCreateInstance");
    PFN_vkEnumerateInstanceVersion enum_version=(PFN_vkEnumerateInstanceVersion)get(NULL,"vkEnumerateInstanceVersion");
    g->DestroyInstance=(PFN_vkDestroyInstance)(void *)GetProcAddress(g->loader,"vkDestroyInstance");
    if(!create||!g->DestroyInstance)goto failed;
    if(enum_version){
        uint32_t loader_version=0;
        if(enum_version(&loader_version)!=VK_SUCCESS||loader_version<VK_API_VERSION_1_1)goto failed;
    }else goto failed;
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="Pulse render",.apiVersion=VK_API_VERSION_1_1};
    VkInstanceCreateInfo ii={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    r=create(&ii,NULL,&g->instance);if(r!=VK_SUCCESS)goto failed;
    PulseVkDxAdapter a={0};
    r=pulse_vk_dx_find(get,g->instance,d3d,64,64,&a);if(r!=VK_SUCCESS)goto failed;
    g->physical=a.physical;g->family=a.family;
    PFN_vkCreateDevice create_device=(PFN_vkCreateDevice)get(g->instance,"vkCreateDevice");
    PFN_vkGetPhysicalDeviceMemoryProperties properties=(PFN_vkGetPhysicalDeviceMemoryProperties)get(g->instance,"vkGetPhysicalDeviceMemoryProperties");
    PFN_vkGetPhysicalDeviceProperties device_props=(PFN_vkGetPhysicalDeviceProperties)get(g->instance,"vkGetPhysicalDeviceProperties");
    g->get=(PFN_vkGetDeviceProcAddr)get(g->instance,"vkGetDeviceProcAddr");
    g->DestroyDevice=(PFN_vkDestroyDevice)(void *)GetProcAddress(g->loader,"vkDestroyDevice");
    if(!create_device||!properties||!g->get||!g->DestroyDevice){r=VK_ERROR_INCOMPATIBLE_DRIVER;goto failed;}
    properties(g->physical,&g->memory);
    g->non_coherent_atom_size=1;
    if(device_props){
        VkPhysicalDeviceProperties dp={0};
        device_props(g->physical,&dp);
        if(dp.limits.nonCoherentAtomSize>1)g->non_coherent_atom_size=dp.limits.nonCoherentAtomSize;
    }
    float priority=1;
    const char *ext[]={VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME};
    VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=g->family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&qi,
        .enabledExtensionCount=2,.ppEnabledExtensionNames=ext};
    r=create_device(g->physical,&di,NULL,&g->device);if(r!=VK_SUCCESS)goto failed;
#define LOAD(name) g->name=(PFN_vk##name)g->get(g->device,"vk" #name);if(!g->name){r=VK_ERROR_INCOMPATIBLE_DRIVER;goto failed;}
    LOAD(CreateBuffer) LOAD(DestroyBuffer) LOAD(GetBufferMemoryRequirements)
    LOAD(AllocateMemory) LOAD(FreeMemory) LOAD(BindBufferMemory)
#undef LOAD
    g->FlushMappedMemoryRanges=(PFN_vkFlushMappedMemoryRanges)g->get(g->device,"vkFlushMappedMemoryRanges");
    PFN_vkGetDeviceQueue queue=(PFN_vkGetDeviceQueue)g->get(g->device,"vkGetDeviceQueue");
    if(!queue){r=VK_ERROR_INCOMPATIBLE_DRIVER;goto failed;}
    queue(g->device,g->family,0,&g->queue);
    if(!g->queue){r=VK_ERROR_INITIALIZATION_FAILED;goto failed;}
    g->d3d=d3d;d3d->lpVtbl->AddRef(d3d);
    d3d->lpVtbl->GetImmediateContext(d3d,&g->context);
    if(!g->context){r=VK_ERROR_INITIALIZATION_FAILED;goto failed;}
    return VK_SUCCESS;
failed:
    (void)pulse_vk_session_device_close(g);return r;
}
static int fits(uint32_t w,uint32_t h){
    return w&&h&&w<=2048&&h<=2048&&(uint64_t)w*h<=PULSE_RENDER_GPU_PIXELS;
}
static VkResult allocate_buffer(PulseVkDxSession *s,unsigned index){
    PulseVkDxDevice *g=s->group;
    VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=s->bytes[index],
        .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkResult r=g->CreateBuffer(g->device,&info,NULL,&s->buffers[index]);if(r!=VK_SUCCESS)return r;
    VkMemoryRequirements req;g->GetBufferMemoryRequirements(g->device,s->buffers[index],&req);
    if(!req.size||req.size>PULSE_VK_SESSION_BUDGET-g->reserved)return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    uint32_t props[32]={0};
    uint32_t count=g->memory.memoryTypeCount<=32u?g->memory.memoryTypeCount:32u;
    for(uint32_t i=0;i<count;i++)props[i]=g->memory.memoryTypes[i].propertyFlags;
    uint32_t type=pulse_render_vk_select_memory(req.memoryTypeBits,props,count,PULSE_VK_MEM_DEVICE_LOCAL,NULL);
    if(type==UINT32_MAX)return VK_ERROR_FEATURE_NOT_PRESENT;
    VkMemoryAllocateInfo mi={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    r=g->AllocateMemory(g->device,&mi,NULL,&s->memory[index]);if(r!=VK_SUCCESS)return r;
    g->reserved+=req.size;s->reserved+=req.size;
    return g->BindBufferMemory(g->device,s->buffers[index],s->memory[index],0);
}
VkResult pulse_vk_session_open(PulseVkDxSession *s,PulseVkDxDevice *g,
    uint32_t sw,uint32_t sh,uint32_t w,uint32_t h,const uint32_t *spirv,size_t size){
    if(!s||s->group||!group_owner(g)||!fits(sw,sh)||!fits(w,h)||w>sw||h>sh)return VK_ERROR_INITIALIZATION_FAILED;
    /* Reserve logical imported image bytes, plus actual buffer allocations.
     * Driver metadata/tiling padding and pipeline objects are not counted. */
    uint64_t images=((uint64_t)sw*sh+(uint64_t)w*h)*4u;
    if(g->clients>=PULSE_VK_SESSION_LIMIT||images>PULSE_VK_SESSION_BUDGET-g->reserved)return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    s->group=g;s->reserved=images;g->reserved+=images;++g->clients;
    s->source_width=sw;s->source_height=sh;s->width=w;s->height=h;
    s->bytes[0]=(VkDeviceSize)sw*sh*4u;s->bytes[1]=(VkDeviceSize)w*h*4u;
    VkResult r=allocate_buffer(s,0);if(r!=VK_SUCCESS)goto failed;
    r=allocate_buffer(s,1);if(r!=VK_SUCCESS)goto failed;
    r=pulse_vk_lens_create_with_proc(&s->lens,g->get,g->device,g->queue,g->family,spirv,size);if(r!=VK_SUCCESS)goto failed;
    r=pulse_vk_dx_create_direction(&s->input,g->get,g->device,g->queue,g->family,g->d3d,sw,sh,PULSE_VK_DX_FROM_D3D);if(r!=VK_SUCCESS)goto failed;
    r=pulse_vk_dx_create(&s->output,g->get,g->device,g->queue,g->family,g->d3d,w,h);if(r!=VK_SUCCESS)goto failed;
    return VK_SUCCESS;
failed:
    (void)pulse_vk_session_close(s);return r;
}
static int texture_fits(PulseVkDxDevice *g,ID3D11Texture2D *texture,uint32_t x,uint32_t y,uint32_t w,uint32_t h){
    if(!texture)return 0;
    ID3D11Device *device=NULL;texture->lpVtbl->GetDevice(texture,&device);
    int same=device==g->d3d;
    if(device)device->lpVtbl->Release(device);
    D3D11_TEXTURE2D_DESC d={0};texture->lpVtbl->GetDesc(texture,&d);
    return same&&d.Format==DXGI_FORMAT_B8G8R8A8_UNORM&&d.SampleDesc.Count==1&&
        d.ArraySize==1&&d.MipLevels==1&&d.Usage==D3D11_USAGE_DEFAULT&&
        w<=d.Width&&h<=d.Height&&x<=d.Width-w&&y<=d.Height-h;
}
static VkResult fail(PulseVkDxSession *s,VkResult r){
    s->state=PULSE_VK_SESSION_FAILED;return r;
}
VkResult pulse_vk_session_submit(PulseVkDxSession *s,ID3D11Texture2D *source,
    uint32_t left,uint32_t top,PulseVkLensConfig c){
    if(!session_owner(s))return VK_ERROR_INITIALIZATION_FAILED;
    if(s->state==PULSE_VK_SESSION_FAILED)return VK_ERROR_DEVICE_LOST;
    if(s->state!=PULSE_VK_SESSION_IDLE){pulse_render_inc(&s->dropped);return VK_NOT_READY;}
    if(!pulse_vk_lens_config_valid(c)||c.source_width!=s->source_width||c.source_height!=s->source_height||
       c.source_stride!=s->source_width||c.width!=s->width||c.height!=s->height||
       !texture_fits(s->group,source,left,top,s->source_width,s->source_height)||
       source==s->input.texture||source==s->output.texture)return VK_ERROR_INITIALIZATION_FAILED;
    ID3D11Texture2D *shared=NULL;
    HRESULT hr=pulse_vk_dx_acquire(&s->input,&shared);
    if(hr==WAIT_TIMEOUT)return VK_NOT_READY;
    if(hr!=S_OK||!shared)return fail(s,VK_ERROR_DEVICE_LOST);
    ID3D11DeviceContext *ctx=s->group->context;
    D3D11_BOX box={left,top,0,left+s->source_width,top+s->source_height,1};
    ctx->lpVtbl->CopySubresourceRegion(ctx,(ID3D11Resource *)shared,0,0,0,0,(ID3D11Resource *)source,0,&box);
    ctx->lpVtbl->Flush(ctx);
    if(pulse_vk_dx_release(&s->input)!=S_OK)return fail(s,VK_ERROR_DEVICE_LOST);
    /* All three submissions use the same queue. Existing transfer and
     * compute barriers supply visibility; no intermediate CPU fence wait. */
    VkResult r=pulse_vk_dx_submit(&s->input,s->buffers[0],s->bytes[0]);if(r!=VK_SUCCESS)return fail(s,r);
    r=pulse_vk_lens_submit(&s->lens,c,s->buffers[0],s->bytes[0],s->buffers[1],s->bytes[1]);if(r!=VK_SUCCESS)return fail(s,r);
    r=pulse_vk_dx_submit(&s->output,s->buffers[1],s->bytes[1]);if(r!=VK_SUCCESS)return fail(s,r);
    s->state=PULSE_VK_SESSION_PENDING;pulse_render_inc(&s->submitted);return VK_SUCCESS;
}
/* Poll every in-flight component even if an earlier operation failed;
 * this is necessary for safe partial-submit cleanup. */
static VkResult drain(PulseVkDxSession *s){
    VkResult result=VK_SUCCESS,r;
    if(s->input.state==PULSE_VK_DX_PENDING){
        r=pulse_vk_dx_poll(&s->input);if(r!=VK_SUCCESS)result=r;
    }
    if(s->lens.pending){
        r=pulse_vk_lens_poll(&s->lens);if(r!=VK_SUCCESS&&result==VK_SUCCESS)result=r;
    }
    if(s->output.state==PULSE_VK_DX_PENDING){
        r=pulse_vk_dx_poll(&s->output);if(r!=VK_SUCCESS&&result==VK_SUCCESS)result=r;
    }
    return result;
}
VkResult pulse_vk_session_poll(PulseVkDxSession *s){
    if(!session_owner(s))return VK_ERROR_INITIALIZATION_FAILED;
    if(s->state==PULSE_VK_SESSION_FAILED)return VK_ERROR_DEVICE_LOST;
    if(s->state==PULSE_VK_SESSION_OUTPUT)return VK_SUCCESS;
    if(s->state!=PULSE_VK_SESSION_PENDING)return VK_NOT_READY;
    VkResult r=drain(s);
    if(r==VK_NOT_READY)return r;
    if(r!=VK_SUCCESS)return fail(s,r);
    if(s->input.state!=PULSE_VK_DX_READY||s->lens.pending||s->output.state!=PULSE_VK_DX_OFFERED)
        return fail(s,VK_ERROR_DEVICE_LOST);
    s->state=PULSE_VK_SESSION_OUTPUT;return VK_SUCCESS;
}
VkResult pulse_vk_session_copy(PulseVkDxSession *s,ID3D11Texture2D *dest,uint32_t left,uint32_t top){
    if(!session_owner(s))return VK_ERROR_INITIALIZATION_FAILED;
    if(s->state==PULSE_VK_SESSION_FAILED)return VK_ERROR_DEVICE_LOST;
    if(s->state!=PULSE_VK_SESSION_OUTPUT)return VK_NOT_READY;
    if(!texture_fits(s->group,dest,left,top,s->width,s->height)||dest==s->input.texture||dest==s->output.texture)
        return VK_ERROR_INITIALIZATION_FAILED;
    ID3D11Texture2D *shared=NULL;HRESULT hr=pulse_vk_dx_acquire(&s->output,&shared);
    if(hr==WAIT_TIMEOUT)return VK_NOT_READY;
    if(hr!=S_OK||!shared)return fail(s,VK_ERROR_DEVICE_LOST);
    ID3D11DeviceContext *ctx=s->group->context;
    ctx->lpVtbl->CopySubresourceRegion(ctx,(ID3D11Resource *)dest,0,left,top,0,(ID3D11Resource *)shared,0,NULL);
    ctx->lpVtbl->Flush(ctx);
    if(pulse_vk_dx_release(&s->output)!=S_OK)return fail(s,VK_ERROR_DEVICE_LOST);
    s->state=PULSE_VK_SESSION_IDLE;pulse_render_inc(&s->completed);return VK_SUCCESS;
}
VkResult pulse_vk_session_discard(PulseVkDxSession *s){
    if(!session_owner(s))return VK_ERROR_INITIALIZATION_FAILED;
    if(s->state!=PULSE_VK_SESSION_OUTPUT)return VK_NOT_READY;
    ID3D11Texture2D *unused=NULL;HRESULT hr=pulse_vk_dx_acquire(&s->output,&unused);
    if(hr==WAIT_TIMEOUT)return VK_NOT_READY;
    if(hr!=S_OK||!unused||pulse_vk_dx_release(&s->output)!=S_OK)return fail(s,VK_ERROR_DEVICE_LOST);
    s->state=PULSE_VK_SESSION_IDLE;pulse_render_inc(&s->dropped);return VK_SUCCESS;
}
VkResult pulse_vk_session_close(PulseVkDxSession *s){
    if(!s)return VK_ERROR_INITIALIZATION_FAILED;
    if(!s->group)return VK_SUCCESS;
    if(!session_owner(s))return VK_ERROR_INITIALIZATION_FAILED;
    s->state=PULSE_VK_SESSION_FAILED; /* no further admission */
    (void)drain(s);
    if(s->lens.pending||s->input.state==PULSE_VK_DX_PENDING||s->output.state==PULSE_VK_DX_PENDING||
       s->input.state==PULSE_VK_DX_D3D_OWNED||s->output.state==PULSE_VK_DX_D3D_OWNED)return VK_NOT_READY;
    PulseVkDxDevice *g=s->group;
    (void)pulse_vk_lens_destroy(&s->lens);(void)pulse_vk_dx_destroy(&s->input);(void)pulse_vk_dx_destroy(&s->output);
    for(unsigned i=0;i<2;i++){
        if(s->buffers[i])g->DestroyBuffer(g->device,s->buffers[i],NULL);
        if(s->memory[i])g->FreeMemory(g->device,s->memory[i],NULL);
    }
    g->reserved-=s->reserved;--g->clients;*s=(PulseVkDxSession){0};return VK_SUCCESS;
}
