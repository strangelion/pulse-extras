#include "interop_win32.h"
#include <string.h>
#include <stdlib.h>

static const GUID dxgi_device_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
static const GUID dxgi_resource1_iid={0x30961379,0x4609,0x4a41,{0x99,0x8e,0x54,0xfe,0x56,0x7e,0xe0,0xc1}};
static const GUID dxgi_mutex_iid={0x9d8e1289,0xd7b3,0x465f,{0x81,0x26,0x25,0x0e,0x34,0x9a,0xf8,0x5d}};
_Static_assert(sizeof(LUID)==VK_LUID_SIZE,"DXGI / Vulkan LUID ABI");
#define PULSE_VK_DX_HANDLE VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT
#define PULSE_VK_DX_USAGE (VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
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
VkResult pulse_vk_dx_find(PFN_vkGetInstanceProcAddr get,VkInstance instance,ID3D11Device *d3d,
                          uint32_t w,uint32_t h,PulseVkDxAdapter *out){
    if(!out)return VK_ERROR_INITIALIZATION_FAILED;
    *out=(PulseVkDxAdapter){0};
    if(!get||!instance||!d3d||!dimensions(w,h))return VK_ERROR_INITIALIZATION_FAILED;
    LUID luid;
    if(!adapter_luid(d3d,&luid))return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkEnumeratePhysicalDevices enumerate=(PFN_vkEnumeratePhysicalDevices)get(instance,"vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties2 properties=(PFN_vkGetPhysicalDeviceProperties2)get(instance,"vkGetPhysicalDeviceProperties2");
    PFN_vkGetPhysicalDeviceImageFormatProperties2 format=(PFN_vkGetPhysicalDeviceImageFormatProperties2)get(instance,"vkGetPhysicalDeviceImageFormatProperties2");
    PFN_vkGetPhysicalDeviceQueueFamilyProperties families=(PFN_vkGetPhysicalDeviceQueueFamilyProperties)get(instance,"vkGetPhysicalDeviceQueueFamilyProperties");
    PFN_vkEnumerateDeviceExtensionProperties extensions=(PFN_vkEnumerateDeviceExtensionProperties)get(instance,"vkEnumerateDeviceExtensionProperties");
    if(!enumerate||!properties||!format||!families||!extensions)return VK_ERROR_INCOMPATIBLE_DRIVER;
    uint32_t n=0;VkResult r=enumerate(instance,&n,NULL);
    if(r!=VK_SUCCESS)return r;
    if(!n||n>32)return VK_ERROR_FEATURE_NOT_PRESENT;
    VkPhysicalDevice devices[32];r=enumerate(instance,&n,devices);if(r!=VK_SUCCESS)return r;
    for(uint32_t i=0;i<n;i++){
        VkPhysicalDeviceIDProperties id={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&id};
        properties(devices[i],&p);
        if(p.properties.apiVersion<VK_API_VERSION_1_1||!id.deviceLUIDValid||id.deviceNodeMask!=1||
           memcmp(id.deviceLUID,&luid,VK_LUID_SIZE))continue;
        uint32_t ne=0;r=extensions(devices[i],NULL,&ne,NULL);
        if(r!=VK_SUCCESS)return r;
        if(!ne||ne>4096)continue;
        VkExtensionProperties *list=calloc(ne,sizeof(*list));if(!list)return VK_ERROR_OUT_OF_HOST_MEMORY;
        r=extensions(devices[i],NULL,&ne,list);
        int memory=0,mutex=0;
        if(r==VK_SUCCESS)for(uint32_t k=0;k<ne;k++){
            if(!strcmp(list[k].extensionName,VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME))memory=1;
            if(!strcmp(list[k].extensionName,VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME))mutex=1;
        }
        free(list);if(r!=VK_SUCCESS)return r;
        if(!memory||!mutex)continue;
        VkPhysicalDeviceExternalImageFormatInfo external={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,.handleType=PULSE_VK_DX_HANDLE};
        VkPhysicalDeviceImageFormatInfo2 query={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,.pNext=&external,
            .format=VK_FORMAT_B8G8R8A8_UNORM,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=PULSE_VK_DX_USAGE};
        VkExternalImageFormatProperties ext={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 result={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,.pNext=&ext};
        r=format(devices[i],&query,&result);
        if(r==VK_ERROR_FORMAT_NOT_SUPPORTED)continue;
        if(r!=VK_SUCCESS)return r;
        if(!(ext.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)||
           !(ext.externalMemoryProperties.compatibleHandleTypes&PULSE_VK_DX_HANDLE)||
           !(result.imageFormatProperties.sampleCounts&VK_SAMPLE_COUNT_1_BIT)||
           result.imageFormatProperties.maxExtent.width<w||result.imageFormatProperties.maxExtent.height<h)continue;
        uint32_t count=0;families(devices[i],&count,NULL);if(!count||count>128)continue;
        VkQueueFamilyProperties q[128];families(devices[i],&count,q);
        for(uint32_t j=0;j<count;j++)if(q[j].queueCount&&(q[j].queueFlags&(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))==(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT)){
            *out=(PulseVkDxAdapter){devices[i],j};return VK_SUCCESS;
        }
    }
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
static int owner(PulseVkDxBridge *b){return b&&b->owner==GetCurrentThreadId()&&b->device;}
VkResult pulse_vk_dx_destroy(PulseVkDxBridge *b){
    if(!b)return VK_ERROR_INITIALIZATION_FAILED;
    if(b->device&&!owner(b))return VK_ERROR_INITIALIZATION_FAILED;
    if(b->state==PULSE_VK_DX_PENDING||b->state==PULSE_VK_DX_D3D_OWNED)return VK_NOT_READY;
    if(b->fence)b->DestroyFence(b->device,b->fence,NULL);
    if(b->pool)b->DestroyCommandPool(b->device,b->pool,NULL);
    if(b->image)b->DestroyImage(b->device,b->image,NULL);
    if(b->memory)b->FreeMemory(b->device,b->memory,NULL);
    if(b->mutex)b->mutex->lpVtbl->Release(b->mutex);
    if(b->texture)b->texture->lpVtbl->Release(b->texture);
    *b=(PulseVkDxBridge){0};return VK_SUCCESS;
}
VkResult pulse_vk_dx_create_direction(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
                            uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h,PulseVkDxDirection direction){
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
    while(!(bits&(1u<<type)))++type;
    VkMemoryDedicatedAllocateInfo dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.image=b->image};
    VkImportMemoryWin32HandleInfoKHR import={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR,
        .pNext=&dedicated,.handleType=PULSE_VK_DX_HANDLE,.handle=shared};
    VkMemoryAllocateInfo allocation={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&import,
        .allocationSize=req.size,.memoryTypeIndex=type};
    r=b->AllocateMemory(device,&allocation,NULL,&b->memory);if(r!=VK_SUCCESS)goto failed;
    CloseHandle(shared);shared=NULL;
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
VkResult pulse_vk_dx_create(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
                            uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h){
    return pulse_vk_dx_create_direction(b,get,device,queue,family,d3d,w,h,PULSE_VK_DX_TO_D3D);
}
VkResult pulse_vk_dx_submit(PulseVkDxBridge *b,VkBuffer source,VkDeviceSize bytes){
    if(!owner(b)||!source||bytes<(VkDeviceSize)b->width*b->height*4u)return VK_ERROR_INITIALIZATION_FAILED;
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
        .buffer=source,.offset=0,.size=(VkDeviceSize)b->width*b->height*4u};
    b->CmdPipelineBarrier(b->command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,1,&input,1,&image);
    VkBufferImageCopy region={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={b->width,b->height,1}};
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
    if(!owner(b))return E_UNEXPECTED;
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
