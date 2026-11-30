/* Isolated hardware admission fixture. No desktop capture. Only test
 * code maps a D3D staging texture. Missing ICD/LUID/extensions is a
 * documented skip; failure after matching capabilities is a hard error. */
#include "../../shared/render/vulkan/interop_win32.h"
#include "../../shared/render/vulkan/lens.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
#define OK(x) do {VkResult r_=(x);if(r_!=VK_SUCCESS){fprintf(stderr,"FAIL line %d: %s = %d\n",__LINE__,#x,(int)r_);exit(1);}}while(0)
typedef HRESULT (WINAPI *D3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,UINT,UINT,
    ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
int main(int argc,char **argv){
    CHECK(argc==2);
    HMODULE vk=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    VkInstance instance=VK_NULL_HANDLE;
    ID3D11Device *d3d=NULL;ID3D11DeviceContext *ctx=NULL;
    PFN_vkDestroyInstance destroy_instance=NULL;
    if(!vk||!dx){puts("SKIP: system Vulkan/D3D11 loader unavailable");goto done;}
    PFN_vkGetInstanceProcAddr get=(PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(vk,"vkGetInstanceProcAddr");
    D3DCreate create_d3d=(D3DCreate)(void *)GetProcAddress(dx,"D3D11CreateDevice");
    CHECK(get&&create_d3d);
    if(FAILED(create_d3d(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,NULL,0,D3D11_SDK_VERSION,&d3d,NULL,&ctx))){
        puts("SKIP: hardware D3D11 unavailable");goto done;
    }
    PFN_vkCreateInstance create=(PFN_vkCreateInstance)get(NULL,"vkCreateInstance");CHECK(create);
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="Pulse DXGI Vulkan fixture",.apiVersion=VK_API_VERSION_1_1};
    VkInstanceCreateInfo ii={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkResult r=create(&ii,NULL,&instance);
    if(r==VK_ERROR_INCOMPATIBLE_DRIVER){printf("SKIP: Vulkan 1.1 ICD unavailable (%d)\n",(int)r);goto done;}
    OK(r);
    destroy_instance=(PFN_vkDestroyInstance)get(instance,"vkDestroyInstance");CHECK(destroy_instance);
    PulseVkDxAdapter adapter={0};r=pulse_vk_dx_find(get,instance,d3d,64,64,&adapter);
    if(r==VK_ERROR_FEATURE_NOT_PRESENT||r==VK_ERROR_FORMAT_NOT_SUPPORTED||r==VK_ERROR_INCOMPATIBLE_DRIVER){
        printf("SKIP: same-adapter BGRA8 import/keyed mutex unavailable (%d)\n",(int)r);goto done;
    }
    OK(r);
    PFN_vkCreateDevice create_device=(PFN_vkCreateDevice)get(instance,"vkCreateDevice");
    PFN_vkGetDeviceProcAddr dp=(PFN_vkGetDeviceProcAddr)get(instance,"vkGetDeviceProcAddr");
    PFN_vkGetPhysicalDeviceMemoryProperties memory_properties=(PFN_vkGetPhysicalDeviceMemoryProperties)get(instance,"vkGetPhysicalDeviceMemoryProperties");
    CHECK(create_device&&dp&&memory_properties);
    float priority=1;
    const char *extensions[]={VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME};
    VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=adapter.family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&qi,
        .enabledExtensionCount=2,.ppEnabledExtensionNames=extensions};
    VkDevice device;OK(create_device(adapter.physical,&di,NULL,&device));
#define LOAD(name) PFN_vk##name name=(PFN_vk##name)dp(device,"vk" #name);CHECK(name)
    LOAD(DestroyDevice);LOAD(GetDeviceQueue);LOAD(CreateBuffer);LOAD(DestroyBuffer);
    LOAD(GetBufferMemoryRequirements);LOAD(AllocateMemory);LOAD(FreeMemory);LOAD(BindBufferMemory);LOAD(MapMemory);LOAD(UnmapMemory);
#undef LOAD
    VkQueue queue;GetDeviceQueue(device,adapter.family,0,&queue);CHECK(queue);
    PulseVkDxBridge b={0};OK(pulse_vk_dx_create(&b,dp,device,queue,adapter.family,d3d,64,64));
    VkBuffer source;VkDeviceMemory mem;void *mapped=NULL;
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=64u*64u*4u,
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    OK(CreateBuffer(device,&bi,NULL,&source));
    VkMemoryRequirements req;GetBufferMemoryRequirements(device,source,&req);
    VkPhysicalDeviceMemoryProperties props;memory_properties(adapter.physical,&props);
    uint32_t type=UINT32_MAX;
    for(uint32_t i=0;i<props.memoryTypeCount;i++)
        if((req.memoryTypeBits&(1u<<i))&&(props.memoryTypes[i].propertyFlags&
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){type=i;break;}
    CHECK(type!=UINT32_MAX&&req.size<=16u*1024u*1024u);
    VkMemoryAllocateInfo mi={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    OK(AllocateMemory(device,&mi,NULL,&mem));OK(BindBufferMemory(device,source,mem,0));OK(MapMemory(device,mem,0,bi.size,0,&mapped));
    D3D11_TEXTURE2D_DESC staging={0};
    staging.Width=64;staging.Height=64;staging.MipLevels=1;staging.ArraySize=1;staging.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    staging.SampleDesc.Count=1;staging.Usage=D3D11_USAGE_STAGING;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *read=NULL;CHECK(SUCCEEDED(d3d->lpVtbl->CreateTexture2D(d3d,&staging,NULL,&read)));
    for(unsigned pass=0;pass<2;pass++){
        uint32_t pattern=pass?0xff1122eeu:0xff44cc33u;
        for(unsigned i=0;i<64u*64u;i++)((uint32_t *)mapped)[i]=pattern^(i&255u);
        CHECK(pulse_vk_dx_submit(&b,source,4)==VK_ERROR_INITIALIZATION_FAILED);
        OK(pulse_vk_dx_submit(&b,source,bi.size));
        CHECK(pulse_vk_dx_submit(&b,source,bi.size)==VK_NOT_READY);
        CHECK(pulse_vk_dx_destroy(&b)==VK_NOT_READY);
        ULONGLONG start=GetTickCount64();
        while((r=pulse_vk_dx_poll(&b))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
        OK(r);ID3D11Texture2D *texture=NULL;
        CHECK(pulse_vk_dx_acquire(&b,&texture)==S_OK&&texture);
        CHECK(pulse_vk_dx_destroy(&b)==VK_NOT_READY);
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)texture);
        ctx->lpVtbl->Flush(ctx);CHECK(pulse_vk_dx_release(&b)==S_OK);
        D3D11_MAPPED_SUBRESOURCE map={0};
        CHECK(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&map)));
        for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++){
            const uint32_t *row=(const uint32_t *)((const unsigned char *)map.pData+y*map.RowPitch);
            CHECK(row[x]==(pattern^((y*64u+x)&255u)));
        }
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
    }
    puts("PASS: same-LUID BGRA8 external memory, Vulkan buffer-to-image copy, keyed mutex 0->1->0, two D3D readbacks");
    read->lpVtbl->Release(read);OK(pulse_vk_dx_destroy(&b));
    UnmapMemory(device,mem);DestroyBuffer(device,source,NULL);FreeMemory(device,mem,NULL);
    /* Full synthetic GPU data path: D3D11 input -> imported image ->
     * device-local storage buffers -> Vulkan shader -> imported output ->
     * D3D11 staging readback. CPU is not a bridge. */
    FILE *shader=fopen(argv[1],"rb");CHECK(shader);
    CHECK(fseek(shader,0,SEEK_END)==0);
    long length=ftell(shader);CHECK(length>=20&&length<=65536&&length%4==0);
    CHECK(fseek(shader,0,SEEK_SET)==0);
    uint32_t *code=malloc((size_t)length);CHECK(code&&fread(code,1,(size_t)length,shader)==(size_t)length);fclose(shader);
    PulseVkLens lens={0};
    OK(pulse_vk_lens_create_with_proc(&lens,dp,device,queue,adapter.family,code,(size_t)length));free(code);
    PulseVkDxBridge input={0},output={0};
    OK(pulse_vk_dx_create_direction(&input,dp,device,queue,adapter.family,d3d,64,64,PULSE_VK_DX_FROM_D3D));
    OK(pulse_vk_dx_create(&output,dp,device,queue,adapter.family,d3d,33,31));
    VkBuffer gpu_buffer[2]={0};VkDeviceMemory gpu_memory[2]={0};
    VkDeviceSize sizes[2]={64u*64u*4u,33u*31u*4u};
    for(unsigned i=0;i<2;i++){
        VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=sizes[i],
            .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
        OK(CreateBuffer(device,&info,NULL,&gpu_buffer[i]));
        GetBufferMemoryRequirements(device,gpu_buffer[i],&req);type=UINT32_MAX;
        for(uint32_t j=0;j<props.memoryTypeCount;j++)
            if((req.memoryTypeBits&(1u<<j))&&(props.memoryTypes[j].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)){type=j;break;}
        CHECK(type!=UINT32_MAX&&req.size<=16u*1024u*1024u);
        mi.allocationSize=req.size;mi.memoryTypeIndex=type;
        OK(AllocateMemory(device,&mi,NULL,&gpu_memory[i]));
        OK(BindBufferMemory(device,gpu_buffer[i],gpu_memory[i],0));
    }
    uint32_t *ramp=malloc(64u*64u*4u);CHECK(ramp);
    for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++)ramp[y*64+x]=0xff000000u|(x*4u<<16)|(x*4u<<8)|x*4u;
    staging.Width=33;staging.Height=31;read=NULL;
    CHECK(SUCCEEDED(d3d->lpVtbl->CreateTexture2D(d3d,&staging,NULL,&read)));
    PulseVkLensConfig cfg={.source_width=64,.source_height=64,.source_stride=64,.x=16,.y=16,.width=33,.height=31,.radius=12};
    CHECK(pulse_vk_dx_submit(&input,gpu_buffer[0],sizes[0])==VK_NOT_READY);
    ID3D11Texture2D *texture=NULL;
    CHECK(pulse_vk_dx_acquire(&input,&texture)==S_OK&&texture);
    ctx->lpVtbl->UpdateSubresource(ctx,(ID3D11Resource *)texture,0,NULL,ramp,64u*4u,0);
    ctx->lpVtbl->Flush(ctx);CHECK(pulse_vk_dx_release(&input)==S_OK);free(ramp);
    CHECK(pulse_vk_dx_acquire(&input,&texture)==E_UNEXPECTED&&!texture);
    OK(pulse_vk_dx_submit(&input,gpu_buffer[0],sizes[0]));
    CHECK(pulse_vk_dx_destroy(&input)==VK_NOT_READY);
    ULONGLONG start=GetTickCount64();
    while((r=pulse_vk_dx_poll(&input))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
    OK(r);CHECK(input.state==PULSE_VK_DX_READY);
    unsigned baseline=0;
    for(unsigned pass=0;pass<2;pass++){
        cfg.optics.refraction=pass?11u:0u;
        OK(pulse_vk_lens_submit(&lens,cfg,gpu_buffer[0],sizes[0],gpu_buffer[1],sizes[1]));
        start=GetTickCount64();
        while((r=pulse_vk_lens_poll(&lens))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
        OK(r);
        OK(pulse_vk_dx_submit(&output,gpu_buffer[1],sizes[1]));
        start=GetTickCount64();
        while((r=pulse_vk_dx_poll(&output))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
        OK(r);CHECK(pulse_vk_dx_acquire(&output,&texture)==S_OK&&texture);
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)texture);
        ctx->lpVtbl->Flush(ctx);CHECK(pulse_vk_dx_release(&output)==S_OK);
        D3D11_MAPPED_SUBRESOURCE map={0};
        CHECK(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&map)));
        const uint32_t *row=(const uint32_t *)((const unsigned char *)map.pData+15*map.RowPitch);
        unsigned edge=row[2]&255u;CHECK((row[16]&255u)==128&&(row[16]>>24)==255);
        if(!pass){baseline=edge;CHECK(baseline==72);}else CHECK(edge>baseline+4);
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
    }
    puts("PASS: D3D11 input -> Vulkan lens compute -> D3D11 output; device-local buffers, verified edge distortion");
    read->lpVtbl->Release(read);OK(pulse_vk_lens_destroy(&lens));OK(pulse_vk_dx_destroy(&input));OK(pulse_vk_dx_destroy(&output));
    for(unsigned i=0;i<2;i++){DestroyBuffer(device,gpu_buffer[i],NULL);FreeMemory(device,gpu_memory[i],NULL);}
    DestroyDevice(device,NULL);
done:
    if(instance&&destroy_instance)destroy_instance(instance,NULL);
    if(ctx)ctx->lpVtbl->Release(ctx);
    if(d3d)d3d->lpVtbl->Release(d3d);
    if(dx)FreeLibrary(dx);
    if(vk)FreeLibrary(vk);
    return 0;
}
