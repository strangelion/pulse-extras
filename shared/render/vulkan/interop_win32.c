#include "interop_win32.h"
#include <d3d11_1.h>
#include <string.h>
#include <stdlib.h>

static const GUID dxgi_device_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
static const GUID dxgi_resource1_iid={0x30961379,0x4609,0x4a41,{0x99,0x8e,0x54,0xfe,0x56,0x7e,0xe0,0xc1}};
static const GUID dxgi_mutex_iid={0x9d8e1289,0xd7b3,0x465f,{0x81,0x26,0x25,0x0e,0x34,0x9a,0xf8,0x5d}};
_Static_assert(sizeof(LUID)==VK_LUID_SIZE,"DXGI / Vulkan LUID ABI");
#define PULSE_VK_DX_HANDLE VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT
/* Imported D3D11 textures are only copied via transfer commands, never
 * sampled or rendered to as Vulkan attachments. Keeping usage minimal
 * improves compatibility across integrated, discrete and virtual drivers. */
#define PULSE_VK_DX_USAGE (VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT)
static int dimensions(uint32_t w,uint32_t h){
    return w&&h&&w<=2048&&h<=2048&&(uint64_t)w*h<=PULSE_RENDER_GPU_PIXELS;
}
static int adapter_luid(ID3D11Device *d3d,LUID *luid){
    IDXGIDevice *dxgi=NULL;IDXGIAdapter *adapter=NULL;DXGI_ADAPTER_DESC desc={0};
    int ok=0;
    if(SUCCEEDED(d3d->lpVtbl->QueryInterface(d3d,&dxgi_device_iid,(void **)&dxgi))&&dxgi&&
       SUCCEEDED(dxgi->lpVtbl->GetAdapter(dxgi,&adapter))&&adapter&&
       SUCCEEDED(adapter->lpVtbl->GetDesc(adapter,&desc))){
        *luid=desc.AdapterLuid;ok=1;
    }
    if(adapter)adapter->lpVtbl->Release(adapter);
    if(dxgi)dxgi->lpVtbl->Release(dxgi);
    return ok;
}
VkResult pulse_vk_dx_find_diag(PFN_vkGetInstanceProcAddr get,VkInstance instance,ID3D11Device *d3d,
                               uint32_t w,uint32_t h,PulseVkDxAdapter *out,PulseVkDxReason *out_reason){
    if(out_reason)*out_reason=PULSE_VK_DX_REASON_INVALID_ARG;
    if(!out)return VK_ERROR_INITIALIZATION_FAILED;
    *out=(PulseVkDxAdapter){0};
    if(!get||!instance||!d3d||!dimensions(w,h))return VK_ERROR_INITIALIZATION_FAILED;
    LUID luid;
    if(!adapter_luid(d3d,&luid)){if(out_reason)*out_reason=PULSE_VK_DX_REASON_NO_LUID;return VK_ERROR_INITIALIZATION_FAILED;}
    PFN_vkEnumeratePhysicalDevices enumerate=(PFN_vkEnumeratePhysicalDevices)get(instance,"vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties2 properties=(PFN_vkGetPhysicalDeviceProperties2)get(instance,"vkGetPhysicalDeviceProperties2");
    PFN_vkGetPhysicalDeviceImageFormatProperties2 format=(PFN_vkGetPhysicalDeviceImageFormatProperties2)get(instance,"vkGetPhysicalDeviceImageFormatProperties2");
    PFN_vkGetPhysicalDeviceQueueFamilyProperties families=(PFN_vkGetPhysicalDeviceQueueFamilyProperties)get(instance,"vkGetPhysicalDeviceQueueFamilyProperties");
    PFN_vkEnumerateDeviceExtensionProperties extensions=(PFN_vkEnumerateDeviceExtensionProperties)get(instance,"vkEnumerateDeviceExtensionProperties");
    if(!enumerate||!properties||!format||!families||!extensions){if(out_reason)*out_reason=PULSE_VK_DX_REASON_NO_PROCS;return VK_ERROR_INCOMPATIBLE_DRIVER;}
    uint32_t n=0;VkResult r=enumerate(instance,&n,NULL);
    if(r!=VK_SUCCESS){if(out_reason)*out_reason=PULSE_VK_DX_REASON_NO_DEVICES;return r;}
    if(!n||n>32){if(out_reason)*out_reason=PULSE_VK_DX_REASON_NO_DEVICES;return VK_ERROR_FEATURE_NOT_PRESENT;}
    VkPhysicalDevice devices[32];r=enumerate(instance,&n,devices);if(r!=VK_SUCCESS){if(out_reason)*out_reason=PULSE_VK_DX_REASON_NO_DEVICES;return r;}
    PulseVkDxReason best_reason=PULSE_VK_DX_REASON_LUID_MISMATCH;
    for(uint32_t i=0;i<n;i++){
        VkPhysicalDeviceIDProperties id={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&id};
        properties(devices[i],&p);
        const VkPhysicalDeviceLimits *lim=&p.properties.limits;
        int single_node=id.deviceNodeMask!=0&&(id.deviceNodeMask&(id.deviceNodeMask-1u))==0;
        if(p.properties.apiVersion<VK_API_VERSION_1_1||!id.deviceLUIDValid||!single_node||
           memcmp(id.deviceLUID,&luid,VK_LUID_SIZE))continue;
        if(lim->maxComputeWorkGroupInvocations<64u||lim->maxComputeWorkGroupSize[0]<8u||
           lim->maxComputeWorkGroupSize[1]<8u||lim->maxPushConstantsSize<64u||
           lim->maxComputeWorkGroupCount[0]<256u||lim->maxComputeWorkGroupCount[1]<256u){
            if(best_reason<PULSE_VK_DX_REASON_LIMITS)best_reason=PULSE_VK_DX_REASON_LIMITS;
            continue;
        }
        uint32_t ne=0;r=extensions(devices[i],NULL,&ne,NULL);
        if(r!=VK_SUCCESS||!ne||ne>4096){
            if(best_reason<PULSE_VK_DX_REASON_MISSING_EXT)best_reason=PULSE_VK_DX_REASON_MISSING_EXT;
            continue;
        }
        VkExtensionProperties *list=calloc(ne,sizeof(*list));if(!list)return VK_ERROR_OUT_OF_HOST_MEMORY;
        r=extensions(devices[i],NULL,&ne,list);
        int memory=0,mutex=0;
        if(r==VK_SUCCESS||r==VK_INCOMPLETE)for(uint32_t k=0;k<ne;k++){
            if(!strcmp(list[k].extensionName,VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME))memory=1;
            if(!strcmp(list[k].extensionName,VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME))mutex=1;
        }
        free(list);
        if(!memory||!mutex){
            if(best_reason<PULSE_VK_DX_REASON_MISSING_EXT)best_reason=PULSE_VK_DX_REASON_MISSING_EXT;
            continue;
        }
        VkPhysicalDeviceExternalImageFormatInfo external={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,.handleType=PULSE_VK_DX_HANDLE};
        VkPhysicalDeviceImageFormatInfo2 query={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,.pNext=&external,
            .format=VK_FORMAT_B8G8R8A8_UNORM,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=PULSE_VK_DX_USAGE};
        VkExternalImageFormatProperties ext={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 result={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,.pNext=&ext};
        r=format(devices[i],&query,&result);
        if(r!=VK_SUCCESS){
            if(best_reason<PULSE_VK_DX_REASON_FORMAT)best_reason=PULSE_VK_DX_REASON_FORMAT;
            continue;
        }
        if(!(ext.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)||
           !(ext.externalMemoryProperties.compatibleHandleTypes&PULSE_VK_DX_HANDLE)||
           !(result.imageFormatProperties.sampleCounts&VK_SAMPLE_COUNT_1_BIT)||
           result.imageFormatProperties.maxExtent.width<w||result.imageFormatProperties.maxExtent.height<h){
            if(best_reason<PULSE_VK_DX_REASON_FORMAT)best_reason=PULSE_VK_DX_REASON_FORMAT;
            continue;
        }
        uint32_t count=0;families(devices[i],&count,NULL);if(!count||count>128){best_reason=PULSE_VK_DX_REASON_NO_QUEUE;continue;}
        VkQueueFamilyProperties q[128];families(devices[i],&count,q);
        uint32_t best_family=UINT32_MAX,best_score=0;
        for(uint32_t j=0;j<count;j++){
            uint32_t score=pulse_render_vk_queue_score(q[j].queueFlags,q[j].queueCount);
            if(score>best_score){best_score=score;best_family=j;}
        }
        if(best_family!=UINT32_MAX){
            *out=(PulseVkDxAdapter){devices[i],best_family};
            if(out_reason)*out_reason=PULSE_VK_DX_REASON_OK;
            return VK_SUCCESS;
        }
        best_reason=PULSE_VK_DX_REASON_NO_QUEUE;
    }
    if(out_reason)*out_reason=best_reason;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
VkResult pulse_vk_dx_find(PFN_vkGetInstanceProcAddr get,VkInstance instance,ID3D11Device *d3d,
                          uint32_t w,uint32_t h,PulseVkDxAdapter *out){
    return pulse_vk_dx_find_diag(get,instance,d3d,w,h,out,NULL);
}
static int owner(PulseVkDxBridge *b){return b&&b->owner==GetCurrentThreadId()&&b->device;}
VkResult pulse_vk_dx_destroy(PulseVkDxBridge *b){
    if(!b)return VK_ERROR_INITIALIZATION_FAILED;
    if(b->device&&!owner(b))return VK_ERROR_INITIALIZATION_FAILED;
    if(b->state==PULSE_VK_DX_PENDING||b->state==PULSE_VK_DX_D3D_OWNED||
       (b->export_handle&&b->state==PULSE_VK_DX_OFFERED))return VK_NOT_READY;
    if(b->export_handle)CloseHandle(b->export_handle);
    if(b->peer_process)CloseHandle(b->peer_process);
    if(b->fence)b->DestroyFence(b->device,b->fence,NULL);
    if(b->pool)b->DestroyCommandPool(b->device,b->pool,NULL);
    if(b->image)b->DestroyImage(b->device,b->image,NULL);
    if(b->memory)b->FreeMemory(b->device,b->memory,NULL);
    if(b->mutex)b->mutex->lpVtbl->Release(b->mutex);
    if(b->texture)b->texture->lpVtbl->Release(b->texture);
    *b=(PulseVkDxBridge){0};return VK_SUCCESS;
}
static VkResult create_bridge(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
                            uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h,PulseVkDxDirection direction,int exported){
    if(!b||b->device||!get||!device||!queue||!d3d||!dimensions(w,h)||(direction!=PULSE_VK_DX_TO_D3D&&direction!=PULSE_VK_DX_FROM_D3D))return VK_ERROR_INITIALIZATION_FAILED;
    b->direction=direction;
    b->owner=GetCurrentThreadId();b->device=device;b->queue=queue;b->family=family;b->width=w;b->height=h;
    VkResult r=VK_ERROR_INITIALIZATION_FAILED;
    HANDLE shared=NULL;IDXGIResource1 *resource=NULL;
#define PULSE_VK_DX_LOAD(name) b->name=(PFN_vk##name)get(device,"vk" #name);if(!b->name)goto failed;
    PULSE_VK_DX_DEVICE_FUNCTIONS(PULSE_VK_DX_LOAD)
#undef PULSE_VK_DX_LOAD
    D3D11_TEXTURE2D_DESC d={0};
    d.Width=w;d.Height=h;d.MipLevels=1;d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    if(FAILED(d3d->lpVtbl->CreateTexture2D(d3d,&d,NULL,&b->texture))||
       FAILED(b->texture->lpVtbl->QueryInterface(b->texture,&dxgi_resource1_iid,(void **)&resource))||
       FAILED(b->texture->lpVtbl->QueryInterface(b->texture,&dxgi_mutex_iid,(void **)&b->mutex))||
       FAILED(resource->lpVtbl->CreateSharedHandle(resource,NULL,DXGI_SHARED_RESOURCE_READ|DXGI_SHARED_RESOURCE_WRITE,NULL,&shared)))goto failed;
    resource->lpVtbl->Release(resource);resource=NULL;
    VkExternalMemoryImageCreateInfo external={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,.handleTypes=PULSE_VK_DX_HANDLE};
    VkImageCreateInfo image={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.pNext=&external,.imageType=VK_IMAGE_TYPE_2D,
        .format=VK_FORMAT_B8G8R8A8_UNORM,.extent={w,h,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,
        .tiling=VK_IMAGE_TILING_OPTIMAL,.usage=PULSE_VK_DX_USAGE,.sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
    r=b->CreateImage(device,&image,NULL,&b->image);if(r!=VK_SUCCESS)goto failed;
    VkMemoryRequirements req;b->GetImageMemoryRequirements(device,b->image,&req);
    VkMemoryWin32HandlePropertiesKHR props={.sType=VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    r=b->GetMemoryWin32HandlePropertiesKHR(device,PULSE_VK_DX_HANDLE,shared,&props);if(r!=VK_SUCCESS)goto failed;
    uint32_t bits=props.memoryTypeBits&req.memoryTypeBits,type=0;
    if(!bits){r=VK_ERROR_INVALID_EXTERNAL_HANDLE;goto failed;}
    while(type<32u&&!(bits&(1u<<type)))++type;
    if(type>=32u){r=VK_ERROR_INVALID_EXTERNAL_HANDLE;goto failed;}
    VkMemoryDedicatedAllocateInfo dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.image=b->image};
    VkImportMemoryWin32HandleInfoKHR import={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR,
        .pNext=&dedicated,.handleType=PULSE_VK_DX_HANDLE,.handle=shared};
    VkMemoryAllocateInfo allocation={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&import,
        .allocationSize=req.size,.memoryTypeIndex=type};
    r=b->AllocateMemory(device,&allocation,NULL,&b->memory);if(r!=VK_SUCCESS)goto failed;
    if(exported)b->export_handle=shared;else CloseHandle(shared);
    shared=NULL;
    r=b->BindImageMemory(device,b->image,b->memory,0);if(r!=VK_SUCCESS)goto failed;
    VkCommandPoolCreateInfo pool={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,.queueFamilyIndex=family};
    r=b->CreateCommandPool(device,&pool,NULL,&b->pool);if(r!=VK_SUCCESS)goto failed;
    VkCommandBufferAllocateInfo cb={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=b->pool,
        .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    r=b->AllocateCommandBuffers(device,&cb,&b->command);if(r!=VK_SUCCESS)goto failed;
    VkFenceCreateInfo fence={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    r=b->CreateFence(device,&fence,NULL,&b->fence);if(r!=VK_SUCCESS)goto failed;
    return VK_SUCCESS;
failed:
    if(shared)CloseHandle(shared);
    if(resource)resource->lpVtbl->Release(resource);
    (void)pulse_vk_dx_destroy(b);return r;
}
VkResult pulse_vk_dx_create_direction(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
    uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h,PulseVkDxDirection direction){
    return create_bridge(b,get,device,queue,family,d3d,w,h,direction,0);
}
VkResult pulse_vk_dx_create_export(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
    uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h){
    return create_bridge(b,get,device,queue,family,d3d,w,h,PULSE_VK_DX_TO_D3D,1);
}
VkResult pulse_vk_dx_create(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
                            uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h){
    return pulse_vk_dx_create_direction(b,get,device,queue,family,d3d,w,h,PULSE_VK_DX_TO_D3D);
}
static VkResult submit_copy(PulseVkDxBridge *b,VkBuffer source,VkDeviceSize bytes,
    uint32_t sw,uint32_t sh,uint32_t x,uint32_t y){
    if(!owner(b)||!source||!dimensions(sw,sh)||b->width>sw||b->height>sh||
       x>sw-b->width||y>sh-b->height||bytes<(VkDeviceSize)sw*sh*4u)
        return VK_ERROR_INITIALIZATION_FAILED;
    if(b->direction==PULSE_VK_DX_FROM_D3D&&(x||y||sw!=b->width||sh!=b->height))
        return VK_ERROR_INITIALIZATION_FAILED;
    VkDeviceSize offset=((VkDeviceSize)y*sw+x)*4u;
    VkDeviceSize span=((VkDeviceSize)(b->height-1u)*sw+b->width)*4u;
    if(b->state==PULSE_VK_DX_FAILED)return VK_ERROR_DEVICE_LOST;
    int input_direction=b->direction==PULSE_VK_DX_FROM_D3D;
    if(b->state!=(input_direction?PULSE_VK_DX_OFFERED:PULSE_VK_DX_READY))return VK_NOT_READY;
    VkResult r=b->ResetCommandPool(b->device,b->pool,0);if(r!=VK_SUCCESS)goto failed;
    r=b->ResetFences(b->device,1,&b->fence);if(r!=VK_SUCCESS)goto failed;
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    r=b->BeginCommandBuffer(b->command,&begin);if(r!=VK_SUCCESS)goto failed;
    VkImageSubresourceRange range={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    /* D3D11 texture memory has an implied external GENERAL layout. Acquire
     * from EXTERNAL, keep GENERAL for the copy, return ownership to D3D. */
    VkImageMemoryBarrier image={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.dstAccessMask=input_direction?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout=VK_IMAGE_LAYOUT_GENERAL,.newLayout=VK_IMAGE_LAYOUT_GENERAL,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_EXTERNAL,
        .dstQueueFamilyIndex=b->family,.image=b->image,.subresourceRange=range};
    VkBufferMemoryBarrier input={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=input_direction?(VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT):(VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT),
        .dstAccessMask=input_direction?VK_ACCESS_TRANSFER_WRITE_BIT:VK_ACCESS_TRANSFER_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=source,.offset=offset,.size=span};
    b->CmdPipelineBarrier(b->command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,1,&input,1,&image);
    VkBufferImageCopy region={.bufferOffset=offset,.bufferRowLength=sw,.bufferImageHeight=sh,
        .imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={b->width,b->height,1}};
    if(input_direction){
        b->CmdCopyImageToBuffer(b->command,b->image,VK_IMAGE_LAYOUT_GENERAL,source,1,&region);
        input.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        input.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_TRANSFER_READ_BIT;
        b->CmdPipelineBarrier(b->command,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,1,&input,0,NULL);
    }else b->CmdCopyBufferToImage(b->command,source,b->image,VK_IMAGE_LAYOUT_GENERAL,1,&region);
    image.srcAccessMask=input_direction?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_TRANSFER_WRITE_BIT;image.dstAccessMask=0;
    image.srcQueueFamilyIndex=b->family;image.dstQueueFamilyIndex=VK_QUEUE_FAMILY_EXTERNAL;
    b->CmdPipelineBarrier(b->command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0,0,NULL,0,NULL,1,&image);
    r=b->EndCommandBuffer(b->command);if(r!=VK_SUCCESS)goto failed;
    uint64_t acquire=input_direction?1u:0u,release=input_direction?0u:1u;uint32_t timeout=0;
    VkWin32KeyedMutexAcquireReleaseInfoKHR mutex={.sType=VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR,
        .acquireCount=1,.pAcquireSyncs=&b->memory,.pAcquireKeys=&acquire,.pAcquireTimeouts=&timeout,
        .releaseCount=1,.pReleaseSyncs=&b->memory,.pReleaseKeys=&release};
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.pNext=&mutex,.commandBufferCount=1,.pCommandBuffers=&b->command};
    r=b->QueueSubmit(b->queue,1,&submit,b->fence);if(r!=VK_SUCCESS)goto failed;
    b->state=PULSE_VK_DX_PENDING;return VK_SUCCESS;
failed:
    b->state=PULSE_VK_DX_FAILED;return r;
}
VkResult pulse_vk_dx_submit(PulseVkDxBridge *b,VkBuffer source,VkDeviceSize bytes){
    if(!b)return VK_ERROR_INITIALIZATION_FAILED;
    return submit_copy(b,source,bytes,b->width,b->height,0,0);
}
VkResult pulse_vk_dx_submit_crop(PulseVkDxBridge *b,VkBuffer source,VkDeviceSize bytes,
    uint32_t sw,uint32_t sh,uint32_t x,uint32_t y){
    if(!b||b->direction!=PULSE_VK_DX_TO_D3D)return VK_ERROR_INITIALIZATION_FAILED;
    return submit_copy(b,source,bytes,sw,sh,x,y);
}
VkResult pulse_vk_dx_poll(PulseVkDxBridge *b){
    if(!owner(b))return VK_ERROR_INITIALIZATION_FAILED;
    if(b->state==PULSE_VK_DX_FAILED)return VK_ERROR_DEVICE_LOST;
    if(b->state==(b->direction==PULSE_VK_DX_FROM_D3D?PULSE_VK_DX_READY:PULSE_VK_DX_OFFERED))return VK_SUCCESS;
    if(b->state!=PULSE_VK_DX_PENDING)return VK_NOT_READY;
    VkResult r=b->GetFenceStatus(b->device,b->fence);
    if(r==VK_SUCCESS)b->state=b->direction==PULSE_VK_DX_FROM_D3D?PULSE_VK_DX_READY:PULSE_VK_DX_OFFERED;
    else if(r==VK_ERROR_DEVICE_LOST)b->state=PULSE_VK_DX_FAILED;
    return r;
}
HRESULT pulse_vk_dx_acquire(PulseVkDxBridge *b,ID3D11Texture2D **texture){
    if(!texture)return E_INVALIDARG;
    *texture=NULL;
    if(!owner(b)||b->export_handle)return E_UNEXPECTED;
    int input_direction=b->direction==PULSE_VK_DX_FROM_D3D;
    if(b->state!=(input_direction?PULSE_VK_DX_READY:PULSE_VK_DX_OFFERED))return E_UNEXPECTED;
    HRESULT hr=b->mutex->lpVtbl->AcquireSync(b->mutex,input_direction?0u:1u,0);
    if(hr==S_OK){b->state=PULSE_VK_DX_D3D_OWNED;*texture=b->texture;}
    else if(hr!=WAIT_TIMEOUT)b->state=PULSE_VK_DX_FAILED;
    return hr;
}
HRESULT pulse_vk_dx_release(PulseVkDxBridge *b){
    if(!owner(b)||b->state!=PULSE_VK_DX_D3D_OWNED)return E_UNEXPECTED;
    int input_direction=b->direction==PULSE_VK_DX_FROM_D3D;
    HRESULT hr=b->mutex->lpVtbl->ReleaseSync(b->mutex,input_direction?1u:0u);
    if(hr==S_OK)b->state=input_direction?PULSE_VK_DX_OFFERED:PULSE_VK_DX_READY;
    /* On failure ownership is ambiguous. Keep it latched, don't free
     * resources that may still be held. Caller must isolate/retire group. */
    return hr;
}

HRESULT pulse_vk_dx_duplicate_output(PulseVkDxBridge *b,HANDLE process,HANDLE *remote,LUID *adapter){
    if(!remote||!adapter)return E_INVALIDARG;
    *remote=NULL;*adapter=(LUID){0};
    if(!owner(b)||!b->export_handle||b->peer_process||!process||b->state!=PULSE_VK_DX_READY)return E_INVALIDARG;
    ID3D11Device *device=NULL;b->texture->lpVtbl->GetDevice(b->texture,&device);
    int same=device&&adapter_luid(device,adapter);
    if(device)device->lpVtbl->Release(device);
    if(!same)return E_FAIL;
    HANDLE pinned=NULL;
    if(!DuplicateHandle(GetCurrentProcess(),process,GetCurrentProcess(),&pinned,SYNCHRONIZE,FALSE,0))
        return HRESULT_FROM_WIN32(GetLastError());
    if(!DuplicateHandle(GetCurrentProcess(),b->export_handle,process,remote,0,FALSE,DUPLICATE_SAME_ACCESS)){
        DWORD error=GetLastError();CloseHandle(pinned);return HRESULT_FROM_WIN32(error);
    }
    b->peer_process=pinned;return S_OK;
}
VkResult pulse_vk_dx_reclaim_output(PulseVkDxBridge *b){
    if(!owner(b)||!b->export_handle)return VK_ERROR_INITIALIZATION_FAILED;
    if(b->state==PULSE_VK_DX_FAILED)return VK_ERROR_DEVICE_LOST;
    if(b->state!=PULSE_VK_DX_OFFERED)return VK_NOT_READY;
    HRESULT hr=b->mutex->lpVtbl->AcquireSync(b->mutex,0,0);
    if(hr==WAIT_TIMEOUT&&b->peer_process&&WaitForSingleObject(b->peer_process,0)==WAIT_OBJECT_0){
        /* Only after confirmed peer exit may the producer discard an
           unconsumed offer. No live consumer can acquire key 1 now. */
        hr=b->mutex->lpVtbl->AcquireSync(b->mutex,1,0);
    }
    if(hr==WAIT_TIMEOUT)return VK_NOT_READY;
    if(hr!=S_OK){b->state=PULSE_VK_DX_FAILED;return VK_ERROR_DEVICE_LOST;}
    b->state=PULSE_VK_DX_D3D_OWNED;
    if(b->mutex->lpVtbl->ReleaseSync(b->mutex,0)!=S_OK)return VK_ERROR_DEVICE_LOST;
    b->state=PULSE_VK_DX_READY;
    return VK_SUCCESS;
}
static int peer_owner(const PulseDxPeerOutput *p){
    return p&&p->owner==GetCurrentThreadId()&&p->device&&p->texture&&p->mutex;
}
HRESULT pulse_dx_peer_close(PulseDxPeerOutput *p){
    if(!p)return E_INVALIDARG;
    if(p->owner&&p->owner!=GetCurrentThreadId())return E_UNEXPECTED;
    if(p->held)return E_PENDING;
    if(p->mutex)p->mutex->lpVtbl->Release(p->mutex);
    if(p->texture)p->texture->lpVtbl->Release(p->texture);
    if(p->device)p->device->lpVtbl->Release(p->device);
    *p=(PulseDxPeerOutput){0};return S_OK;
}
HRESULT pulse_dx_peer_open(PulseDxPeerOutput *p,ID3D11Device *device,HANDLE shared,
    LUID adapter,uint32_t w,uint32_t h){
    if(!p||p->owner||!device||!shared||!dimensions(w,h))return E_INVALIDARG;
    LUID actual={0};
    if(!adapter_luid(device,&actual)||memcmp(&actual,&adapter,sizeof(actual)))return E_INVALIDARG;
    static const GUID device1_iid={0xa04bfb29,0x08ef,0x43d6,{0xa4,0x9c,0xa9,0xbd,0xbd,0xcb,0xe6,0x86}};
    static const GUID texture_iid={0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
    ID3D11Device1 *device1=NULL;
    HRESULT hr=device->lpVtbl->QueryInterface(device,&device1_iid,(void **)&device1);
    if(FAILED(hr)||!device1)return FAILED(hr)?hr:E_NOINTERFACE;
    p->owner=GetCurrentThreadId();p->device=device;device->lpVtbl->AddRef(device);
    hr=device1->lpVtbl->OpenSharedResource1(device1,shared,&texture_iid,(void **)&p->texture);
    device1->lpVtbl->Release(device1);
    if(FAILED(hr)||!p->texture)goto failed;
    D3D11_TEXTURE2D_DESC desc={0};p->texture->lpVtbl->GetDesc(p->texture,&desc);
    if(desc.Width!=w||desc.Height!=h||desc.MipLevels!=1||desc.ArraySize!=1||
       desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM||desc.SampleDesc.Count!=1||desc.Usage!=D3D11_USAGE_DEFAULT||
       !(desc.MiscFlags&D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)){
        hr=E_INVALIDARG;goto failed;
    }
    hr=p->texture->lpVtbl->QueryInterface(p->texture,&dxgi_mutex_iid,(void **)&p->mutex);
    if(FAILED(hr)||!p->mutex)goto failed;
    p->width=w;p->height=h;return S_OK;
failed:
    (void)pulse_dx_peer_close(p);return FAILED(hr)?hr:E_FAIL;
}
HRESULT pulse_dx_peer_acquire(PulseDxPeerOutput *p,ID3D11Texture2D **texture){
    if(!texture)return E_INVALIDARG;
    *texture=NULL;
    if(!peer_owner(p)||p->held||p->failed)return E_UNEXPECTED;
    HRESULT hr=p->mutex->lpVtbl->AcquireSync(p->mutex,1,0);
    if(hr==S_OK){p->held=1;*texture=p->texture;}
    else if(hr!=WAIT_TIMEOUT)p->failed=1;
    return hr;
}
HRESULT pulse_dx_peer_release(PulseDxPeerOutput *p,ID3D11DeviceContext *ctx){
    if(!peer_owner(p)||!p->held||!ctx)return E_INVALIDARG;
    ID3D11Device *device=NULL;ctx->lpVtbl->GetDevice(ctx,&device);
    int same=device==p->device;
    if(device)device->lpVtbl->Release(device);
    if(!same)return E_INVALIDARG;
    ctx->lpVtbl->Flush(ctx);
    HRESULT hr=p->mutex->lpVtbl->ReleaseSync(p->mutex,0);
    if(hr==S_OK)p->held=0;
    else p->failed=1; /* ambiguous ownership remains latched */
    return hr;
}
