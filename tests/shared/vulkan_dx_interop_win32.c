/* Isolated hardware admission fixture. No desktop capture. Only test
 * code maps a D3D staging texture. Missing ICD/LUID/extensions is a
 * documented skip; failure after matching capabilities is a hard error. */
#include "../../shared/render/vulkan/interop_win32.h"
#include "../../shared/render/vulkan/present_win32.h"
#include "../../shared/render/vulkan/live_win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
#define OK(x) do {VkResult r_=(x);if(r_!=VK_SUCCESS){fprintf(stderr,"FAIL line %d: %s = %d\n",__LINE__,#x,(int)r_);exit(1);}}while(0)
typedef HRESULT (WINAPI *D3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,UINT,UINT,
    ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
static void verify_live_frames(ID3D11Device *d3d,ID3D11Texture2D *source,ID3D11Texture2D *dest){
    PulseVkLive *live=NULL;
    PulseVkLiveFrame frame={.sw=64,.sh=64,.x=16,.y=16,.w=33,.h=31,.radius=12,
        .crop_left=-800,.crop_top=10,.optics={11,0,0,0,0},.generation=1,.sampled_at=GetTickCount64()};
    int result;
    ULONGLONG start=GetTickCount64();
    do{
        result=pulse_vk_live_try(&live,d3d,source,dest,&frame);
        CHECK(result>=0);
        if(!result)Sleep(1);
    }while(!result&&GetTickCount64()-start<5000);
    CHECK(result==1);
    /* Publish an invalidated view first, then advance generation before
       every poll so no exact-generation result can ever be accepted. */
    ++frame.crop_left;
    ++frame.generation;
    frame.sampled_at=GetTickCount64();
    CHECK(pulse_vk_live_try(&live,d3d,source,dest,&frame)==0);
    start=GetTickCount64();
    do{
        ++frame.generation;
        frame.sampled_at=GetTickCount64();
        result=pulse_vk_live_try(&live,d3d,source,dest,&frame);
        CHECK(result>=0);
        if(!result)Sleep(1);
    }while(!result&&GetTickCount64()-start<5000);
    CHECK(result==1);
    /* An incompatible crop must immediately fall back, even if its
       size and local origin are unchanged. A retired capture starts empty. */
    ++frame.crop_left;
    CHECK(pulse_vk_live_try(&live,d3d,source,dest,&frame)==0);
    pulse_vk_live_release(&live);
    CHECK(!live);
    CHECK(pulse_vk_live_try(&live,d3d,source,dest,&frame)==0);
    ++frame.generation;
    /* An expired in-flight frame must never be copied. */
    Sleep(120);
    CHECK(pulse_vk_live_try(&live,d3d,source,dest,&frame)==0);
    pulse_vk_live_release(&live);
    CHECK(!live);
    puts("PASS: live Vulkan publishes under advancing capture generations, rejects old crop and expired input, and resets on capture retirement");
}
/* Test-only bootstrap: no named mapping, no inherited broad process
 * handle. Parent launches its own fixture in a kill-on-close job and
 * passes only a read-only mapping handle. The texture handle is
 * duplicated directly into the suspended child. */
typedef struct {uint64_t handle;LUID adapter;uint32_t index,frames;} PeerDescriptor;
typedef struct {HANDLE process,job;} PeerChild;
static uint32_t peer_color(unsigned index,unsigned pass){
    return 0xff000000u|((index+1u)*41u<<16)|((pass+1u)*53u<<8)|17u;
}
static int peer_main(const char *arg){
    char *end=NULL;
    unsigned long long value=strtoull(arg,&end,10);
    CHECK(value&&end&&!*end);
    HANDLE mapping=(HANDLE)(uintptr_t)value;
    const PeerDescriptor *view=MapViewOfFile(mapping,FILE_MAP_READ,0,0,sizeof(*view));
    CHECK(view);PeerDescriptor desc=*view;
    CHECK(UnmapViewOfFile(view)&&CloseHandle(mapping));
    CHECK(desc.handle&&desc.index<2u&&desc.frames==2u);
    HMODULE dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(dx);
    D3DCreate create=(D3DCreate)(void *)GetProcAddress(dx,"D3D11CreateDevice");CHECK(create);
    ID3D11Device *device=NULL;ID3D11DeviceContext *ctx=NULL;
    CHECK(SUCCEEDED(create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,&device,NULL,&ctx))&&device&&ctx);
    PulseDxPeerOutput peer={0};
    HANDLE shared=(HANDLE)(uintptr_t)desc.handle;
    CHECK(pulse_dx_peer_open(&peer,device,shared,desc.adapter,64,64)==S_OK);
    CHECK(CloseHandle(shared));
    D3D11_TEXTURE2D_DESC td={0};
    td.Width=64;td.Height=64;td.MipLevels=1;td.ArraySize=1;td.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *read=NULL;
    CHECK(SUCCEEDED(device->lpVtbl->CreateTexture2D(device,&td,NULL,&read)));
    for(unsigned pass=0;pass<desc.frames;pass++){
        ID3D11Texture2D *image=NULL;HRESULT hr;
        ULONGLONG start=GetTickCount64();
        while((hr=pulse_dx_peer_acquire(&peer,&image))==WAIT_TIMEOUT&&GetTickCount64()-start<10000)Sleep(1);
        CHECK(hr==S_OK&&image);
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)image);
        CHECK(pulse_dx_peer_release(&peer,ctx)==S_OK);
        D3D11_MAPPED_SUBRESOURCE map={0};
        CHECK(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&map)));
        for(unsigned y=0;y<64;y++){
            const uint32_t *row=(const uint32_t *)((const unsigned char *)map.pData+y*map.RowPitch);
            for(unsigned x=0;x<64;x++)CHECK(row[x]==peer_color(desc.index,pass));
        }
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
    }
    CHECK(pulse_dx_peer_close(&peer)==S_OK);
    read->lpVtbl->Release(read);ctx->lpVtbl->Release(ctx);device->lpVtbl->Release(device);
    FreeLibrary(dx);return 0;
}
static PeerChild start_peer(PulseVkPresent *output,unsigned index){
    PeerChild result={0};
    HANDLE map=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,sizeof(PeerDescriptor),NULL);
    CHECK(map);
    PeerDescriptor *desc=MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(*desc));CHECK(desc);
    HANDLE inherit=NULL;
    CHECK(DuplicateHandle(GetCurrentProcess(),map,GetCurrentProcess(),&inherit,SECTION_MAP_READ,TRUE,0));
    result.job=CreateJobObjectW(NULL,NULL);CHECK(result.job);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit={0};
    limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limit.BasicLimitInformation.ActiveProcessLimit=1;
    CHECK(SetInformationJobObject(result.job,JobObjectExtendedLimitInformation,&limit,sizeof(limit)));
    SIZE_T bytes=0;InitializeProcThreadAttributeList(NULL,2,0,&bytes);
    CHECK(bytes&&bytes<=65536u);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs=malloc(bytes);CHECK(attrs);
    CHECK(InitializeProcThreadAttributeList(attrs,2,0,&bytes));
    CHECK(UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,&inherit,sizeof(inherit),NULL,NULL));
    CHECK(UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,&result.job,sizeof(result.job),NULL,NULL));
    wchar_t exe[1024],cmd[1200];DWORD n=GetModuleFileNameW(NULL,exe,1024);
    CHECK(n&&n<1024);
    int len=swprintf(cmd,1200,L"\"%ls\" --peer %llu",exe,(unsigned long long)(uintptr_t)inherit);
    CHECK(len>0&&len<1200);
    STARTUPINFOEXW si={0};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=attrs;
    PROCESS_INFORMATION child={0};
    CHECK(CreateProcessW(exe,cmd,NULL,NULL,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED|CREATE_NO_WINDOW,
        NULL,NULL,&si.StartupInfo,&child));
    result.process=child.hProcess;
    DeleteProcThreadAttributeList(attrs);free(attrs);CloseHandle(inherit);
    HANDLE remote=NULL;LUID adapter={0};
    CHECK(pulse_vk_dx_duplicate_output(&output->bridge,result.process,&remote,&adapter)==S_OK);
    HANDLE extra=NULL;LUID ignored={0};
    CHECK(pulse_vk_dx_duplicate_output(&output->bridge,result.process,&extra,&ignored)==E_INVALIDARG&&!extra);
    *desc=(PeerDescriptor){(uint64_t)(uintptr_t)remote,adapter,index,2};
    UnmapViewOfFile(desc);CloseHandle(map);
    CHECK(ResumeThread(child.hThread)==1);CloseHandle(child.hThread);
    return result;
}
static void verify_peer_scenes(PulseVkDxDevice *group,const char *shader_path){
    FILE *shader=fopen(shader_path,"rb");CHECK(shader&&fseek(shader,0,SEEK_END)==0);
    long length=ftell(shader);CHECK(length>=20&&length<=65536&&length%4==0);
    CHECK(fseek(shader,0,SEEK_SET)==0);
    uint32_t *code=malloc((size_t)length);
    CHECK(code&&fread(code,1,(size_t)length,shader)==(size_t)length);fclose(shader);
    PulseVkScene batch={0};PulseVkPresent outputs[2]={{0},{0}};
    PeerChild peers[2]={{0},{0}};
    OK(pulse_vk_scene_open_compute(&batch,group,192,192,4,4,2,code,(size_t)length));
    free(code);
    for(unsigned i=0;i<2;i++){
        OK(pulse_vk_present_open_export(&outputs[i],group,64,64));
        peers[i]=start_peer(&outputs[i],i);
    }
    CHECK(group->clients==3);
    /* Nonzero x/y, padded row stride, and smaller-than-capacity
       dispatch. Both outputs originate in a single compute submission. */
    for(unsigned pass=0;pass<2;pass++){
        PulseBatchItem items[2]={{0},{0}};
        for(unsigned i=0;i<2;i++){
            uint32_t color=peer_color(i,pass);
            uint8_t rgba[4]={(uint8_t)(color>>16),(uint8_t)(color>>8),(uint8_t)color,255};
            OK(pulse_vk_scene_upload(&batch,(PulseBatchRegion){i*2,0,1,1},rgba,4,1,1,0,0));
            int32_t x=(int32_t)(i*64u+8u),y=(int32_t)(i*16u+8u);
            items[i]=(PulseBatchItem){.x=x,.y=y,.w=64,.h=64,
                .clip_left=x,.clip_top=y,.clip_right=x+64,.clip_bottom=y+64,
                .u=i*2,.uw=1,.vh=1,.color=0xffffffffu,.kind=PULSE_BATCH_SPRITE};
        }
        CHECK(pulse_vk_scene_submit_extent(&batch,193,96,items,2,0)==VK_ERROR_INITIALIZATION_FAILED);
        OK(pulse_vk_scene_submit_extent(&batch,144,96,items,2,0));
        CHECK(pulse_vk_scene_submit_extent(&batch,144,96,items,2,0)==VK_NOT_READY);
        VkResult r;ULONGLONG start=GetTickCount64();
        while((r=pulse_vk_scene_poll(&batch))==VK_NOT_READY&&GetTickCount64()-start<10000)Sleep(1);
        OK(r);
        for(unsigned i=0;i<2;i++){
            CHECK(pulse_vk_dx_submit_crop(&outputs[i].bridge,batch.buffers[3].buffer,batch.buffers[3].bytes,144,96,81,0)==VK_ERROR_INITIALIZATION_FAILED);
            OK(pulse_vk_dx_submit_crop(&outputs[i].bridge,batch.buffers[3].buffer,batch.buffers[3].bytes,
                144,96,(uint32_t)items[i].x,(uint32_t)items[i].y));
        }
        unsigned done=0;start=GetTickCount64();
        while(done!=3u&&GetTickCount64()-start<10000){
            for(unsigned i=0;i<2;i++)if(!(done&(1u<<i))){
                r=pulse_vk_present_poll(&outputs[i]);
                CHECK(r==VK_SUCCESS||r==VK_NOT_READY);
                if(r==VK_SUCCESS)done|=1u<<i;
            }
            if(done!=3u)Sleep(1);
        }
        CHECK(done==3u);
    }
    for(unsigned i=0;i<2;i++){
        DWORD code_exit=1;
        CHECK(WaitForSingleObject(peers[i].process,10000)==WAIT_OBJECT_0);
        CHECK(GetExitCodeProcess(peers[i].process,&code_exit)&&code_exit==0);
        CHECK(outputs[i].frames==2);
        OK(pulse_vk_present_close(&outputs[i]));
        CloseHandle(peers[i].process);CloseHandle(peers[i].job);
    }
    OK(pulse_vk_scene_close(&batch));
    CHECK(!group->clients&&!group->reserved);
    puts("PASS: one compute dispatch per frame, cropped outputs to two real D3D-only child processes");
}
int main(int argc,char **argv){
    if(argc==3&&!strcmp(argv[1],"--peer"))return peer_main(argv[2]);
    CHECK(argc==3);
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
    /* Simulate broker/client GPU ownership with two independent D3D
       devices. A real process transfer uses the identical NT handle
       primitive with an authenticated process handle. */
    ID3D11Device *peer_device=NULL;ID3D11DeviceContext *peer_ctx=NULL;
    CHECK(SUCCEEDED(create_d3d(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,&peer_device,NULL,&peer_ctx))&&peer_device&&peer_ctx);
    PulseVkDxBridge exported={0};
    OK(pulse_vk_dx_create_export(&exported,dp,device,queue,adapter.family,d3d,64,64));
    HANDLE peer_handle=NULL;LUID peer_luid={0};
    CHECK(pulse_vk_dx_duplicate_output(&exported,GetCurrentProcess(),&peer_handle,&peer_luid)==S_OK&&peer_handle);
    PulseDxPeerOutput peer={0};
    LUID wrong_luid=peer_luid;wrong_luid.LowPart^=1u;
    CHECK(pulse_dx_peer_open(&peer,peer_device,peer_handle,wrong_luid,64,64)==E_INVALIDARG&&!peer.owner);
    CHECK(pulse_dx_peer_open(&peer,peer_device,peer_handle,peer_luid,63,64)==E_INVALIDARG&&!peer.owner);
    CHECK(pulse_dx_peer_open(&peer,peer_device,peer_handle,peer_luid,64,64)==S_OK);
    CloseHandle(peer_handle);
    ID3D11Texture2D *peer_read=NULL,*peer_image=NULL;
    CHECK(SUCCEEDED(peer_device->lpVtbl->CreateTexture2D(peer_device,&staging,NULL,&peer_read)));
    CHECK(pulse_vk_dx_reclaim_output(&exported)==VK_NOT_READY);
    for(unsigned pass=0;pass<2;pass++){
        uint32_t pattern=pass?0x80112233u:0xff778899u;
        for(unsigned i=0;i<64u*64u;i++)((uint32_t *)mapped)[i]=pattern^(i&255u);
        OK(pulse_vk_dx_submit(&exported,source,bi.size));
        ULONGLONG start=GetTickCount64();
        while((r=pulse_vk_dx_poll(&exported))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
        OK(r);
        CHECK(pulse_vk_dx_reclaim_output(&exported)==VK_NOT_READY);
        CHECK(pulse_vk_dx_destroy(&exported)==VK_NOT_READY);
        CHECK(pulse_vk_dx_acquire(&exported,&peer_image)==E_UNEXPECTED&&!peer_image);
        CHECK(pulse_dx_peer_acquire(&peer,&peer_image)==S_OK&&peer_image);
        CHECK(pulse_dx_peer_close(&peer)==E_PENDING);
        CHECK(pulse_dx_peer_release(&peer,ctx)==E_INVALIDARG);
        peer_ctx->lpVtbl->CopyResource(peer_ctx,(ID3D11Resource *)peer_read,(ID3D11Resource *)peer_image);
        CHECK(pulse_dx_peer_release(&peer,peer_ctx)==S_OK);
        start=GetTickCount64();
        while((r=pulse_vk_dx_reclaim_output(&exported))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
        OK(r);
        D3D11_MAPPED_SUBRESOURCE map={0};
        CHECK(SUCCEEDED(peer_ctx->lpVtbl->Map(peer_ctx,(ID3D11Resource *)peer_read,0,D3D11_MAP_READ,0,&map)));
        for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++){
            const uint32_t *row=(const uint32_t *)((const unsigned char *)map.pData+y*map.RowPitch);
            CHECK(row[x]==(pattern^((y*64u+x)&255u)));
        }
        peer_ctx->lpVtbl->Unmap(peer_ctx,(ID3D11Resource *)peer_read,0);
    }
    CHECK(pulse_dx_peer_close(&peer)==S_OK);
    OK(pulse_vk_dx_destroy(&exported));
    peer_read->lpVtbl->Release(peer_read);
    peer_ctx->lpVtbl->Release(peer_ctx);peer_device->lpVtbl->Release(peer_device);
    puts("PASS: exported Vulkan output, distinct D3D device, two frames and keyed-mutex reclamation");
    /* Exercise actual HWND presenter on compatible hardware. The
       original group owns a separate instance; use its queue below. */
    read->lpVtbl->Release(read);OK(pulse_vk_dx_destroy(&b));
    UnmapMemory(device,mem);DestroyBuffer(device,source,NULL);FreeMemory(device,mem,NULL);
    DestroyDevice(device,NULL);
    /* Public session fixture: two frames, same pipeline and buffers. */
    FILE *shader=fopen(argv[1],"rb");CHECK(shader);
    CHECK(fseek(shader,0,SEEK_END)==0);
    long length=ftell(shader);CHECK(length>=20&&length<=65536&&length%4==0);
    CHECK(fseek(shader,0,SEEK_SET)==0);
    uint32_t *code=malloc((size_t)length);CHECK(code&&fread(code,1,(size_t)length,shader)==(size_t)length);fclose(shader);
    PulseVkDxDevice group={0};OK(pulse_vk_session_device_open(&group,d3d));
    PulseVkDxSession session={0},second={0};
    CHECK(pulse_vk_session_open(&session,&group,UINT32_MAX,64,33,31,code,(size_t)length)==VK_ERROR_INITIALIZATION_FAILED);
    OK(pulse_vk_session_open(&session,&group,64,64,33,31,code,(size_t)length));
    OK(pulse_vk_session_open(&second,&group,64,64,33,31,code,(size_t)length));free(code);
    CHECK(group.clients==2&&group.reserved>0&&group.reserved<=PULSE_VK_SESSION_BUDGET);
    CHECK(pulse_vk_session_device_close(&group)==VK_NOT_READY);
    OK(pulse_vk_session_close(&second));CHECK(group.clients==1&&group.reserved==session.reserved);
    D3D11_TEXTURE2D_DESC td=staging;td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=0;
    ID3D11Texture2D *ramp_texture=NULL,*result_texture=NULL;
    CHECK(SUCCEEDED(d3d->lpVtbl->CreateTexture2D(d3d,&td,NULL,&ramp_texture)));
    td.Width=33;td.Height=31;
    CHECK(SUCCEEDED(d3d->lpVtbl->CreateTexture2D(d3d,&td,NULL,&result_texture)));
    uint32_t *ramp=malloc(64u*64u*4u);CHECK(ramp);
    for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++)ramp[y*64+x]=0xff000000u|(x*4u<<16)|(x*4u<<8)|x*4u;
    ctx->lpVtbl->UpdateSubresource(ctx,(ID3D11Resource *)ramp_texture,0,NULL,ramp,64u*4u,0);free(ramp);
    staging.Width=33;staging.Height=31;read=NULL;
    CHECK(SUCCEEDED(d3d->lpVtbl->CreateTexture2D(d3d,&staging,NULL,&read)));
    PulseVkLensConfig cfg={.source_width=64,.source_height=64,.source_stride=64,.x=16,.y=16,.width=33,.height=31,.radius=12};
    CHECK(pulse_vk_session_copy(&session,result_texture,0,0)==VK_NOT_READY);
    CHECK(pulse_vk_session_submit(&session,ramp_texture,1,0,cfg)==VK_ERROR_INITIALIZATION_FAILED);
    unsigned baseline=0;
    for(unsigned pass=0;pass<2;pass++){
        cfg.optics.refraction=pass?11u:0u;
        OK(pulse_vk_session_submit(&session,ramp_texture,0,0,cfg));
        CHECK(pulse_vk_session_submit(&session,ramp_texture,0,0,cfg)==VK_NOT_READY);
        ULONGLONG start=GetTickCount64();
        while((r=pulse_vk_session_poll(&session))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
        OK(r);
        CHECK(pulse_vk_session_copy(&session,result_texture,1,0)==VK_ERROR_INITIALIZATION_FAILED);
        OK(pulse_vk_session_copy(&session,result_texture,0,0));
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)result_texture);
        D3D11_MAPPED_SUBRESOURCE map={0};
        CHECK(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&map)));
        const uint32_t *row=(const uint32_t *)((const unsigned char *)map.pData+15*map.RowPitch);
        unsigned edge=row[2]&255u;CHECK((row[16]&255u)==128&&(row[16]>>24)==255);
        if(!pass){baseline=edge;CHECK(baseline==72);}else CHECK(edge>baseline+4);
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
    }
    CHECK(session.submitted==2&&session.completed==2&&session.dropped==2);
    /* Close during a pending frame, then drain without submitting more. */
    OK(pulse_vk_session_submit(&session,ramp_texture,0,0,cfg));
    ULONGLONG start=GetTickCount64();
    while((r=pulse_vk_session_close(&session))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
    OK(r);CHECK(!group.clients&&!group.reserved);
    verify_live_frames(d3d,ramp_texture,result_texture);
    read->lpVtbl->Release(read);ramp_texture->lpVtbl->Release(ramp_texture);result_texture->lpVtbl->Release(result_texture);
    HMODULE dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(dcomp){
        typedef HRESULT (WINAPI *CompCreate)(IDXGIDevice *,REFIID,void **);
        CompCreate make=(CompCreate)(void *)GetProcAddress(dcomp,"DCompositionCreateDevice");
        static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
        static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
        IDXGIDevice *dxgi=NULL;PulseCompDevice *comp=NULL;
        if(make&&SUCCEEDED(d3d->lpVtbl->QueryInterface(d3d,&dxgi_iid,(void **)&dxgi))&&
            SUCCEEDED(make(dxgi,&comp_iid,(void **)&comp))){
            HWND window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,L"STATIC",L"Vulkan fixture",
                WS_POPUP,0,0,64,64,NULL,NULL,NULL,NULL);
            CHECK(window);
            PulseVkPresent presenter={0};OK(pulse_vk_present_open(&presenter,&group,comp,window,64,64));
            VkBuffer frame;VkDeviceMemory fm;void *data=NULL;
            OK(group.CreateBuffer(group.device,&bi,NULL,&frame));
            group.GetBufferMemoryRequirements(group.device,frame,&req);
            type=UINT32_MAX;
            for(uint32_t i=0;i<group.memory.memoryTypeCount;i++)
                if((req.memoryTypeBits&(1u<<i))&&(group.memory.memoryTypes[i].propertyFlags&
                   (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==
                   (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){type=i;break;}
            CHECK(type!=UINT32_MAX&&req.size<=16u*1024u*1024u);
            mi.allocationSize=req.size;mi.memoryTypeIndex=type;
            OK(group.AllocateMemory(group.device,&mi,NULL,&fm));OK(group.BindBufferMemory(group.device,frame,fm,0));
            PFN_vkMapMemory map_frame=(PFN_vkMapMemory)group.get(group.device,"vkMapMemory");
            PFN_vkUnmapMemory unmap_frame=(PFN_vkUnmapMemory)group.get(group.device,"vkUnmapMemory");
            CHECK(map_frame&&unmap_frame);OK(map_frame(group.device,fm,0,bi.size,0,&data));
            for(unsigned i=0;i<64u*64u;i++)((uint32_t *)data)[i]=0xff4477aau;
            unmap_frame(group.device,fm);
            OK(pulse_vk_present_submit(&presenter,frame,bi.size));
            CHECK(pulse_vk_present_submit(&presenter,frame,bi.size)==VK_NOT_READY);
            start=GetTickCount64();
            while((r=pulse_vk_present_poll(&presenter))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
            OK(r);CHECK(presenter.frames==1&&presenter.presenter.rooted);
            OK(pulse_vk_present_close(&presenter));CHECK(!group.clients&&!group.reserved);
            group.DestroyBuffer(group.device,frame,NULL);group.FreeMemory(group.device,fm,NULL);
            DestroyWindow(window);
            puts("PASS: Vulkan buffer -> DComp HWND committed (hidden fixture)");
            /* Reopen on a fresh HWND: exercise upload, sprite compute,
               nonblocking present, repeat without upload and pending close. */
            window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,L"STATIC",L"Vulkan sprite fixture",
                WS_POPUP,0,0,64,64,NULL,NULL,NULL,NULL);
            CHECK(window);
            FILE *batch_shader=fopen(argv[2],"rb");CHECK(batch_shader&&fseek(batch_shader,0,SEEK_END)==0);
            long batch_length=ftell(batch_shader);CHECK(batch_length>=20&&batch_length<=65536&&batch_length%4==0);
            CHECK(fseek(batch_shader,0,SEEK_SET)==0);
            uint32_t *batch_code=malloc((size_t)batch_length);
            CHECK(batch_code&&fread(batch_code,1,(size_t)batch_length,batch_shader)==(size_t)batch_length);fclose(batch_shader);
            PulseVkScene scene={0};
            CHECK(pulse_vk_scene_open(&scene,&group,comp,window,64,64,2048,2048,1,batch_code,(size_t)batch_length)==VK_ERROR_INITIALIZATION_FAILED);
            OK(pulse_vk_scene_open(&scene,&group,comp,window,64,64,16,16,1,batch_code,(size_t)batch_length));
            free(batch_code);
            CHECK(group.clients==2&&group.reserved>0&&pulse_vk_session_device_close(&group)==VK_NOT_READY);
            const uint8_t rgba[16]={255,0,0,128,0,255,0,255,0,0,255,255,255,255,255,0};
            PulseBatchRegion region={2,2,2,2};
            OK(pulse_vk_scene_upload(&scene,region,rgba,sizeof(rgba),2,2,0,0));
            PulseBatchItem item={.w=64,.h=64,.clip_right=64,.clip_bottom=64,
                .u=2,.v=2,.uw=2,.vh=2,.color=0xffffffffu,.kind=PULSE_BATCH_SPRITE};
            CHECK(pulse_vk_scene_poll(&scene)==VK_NOT_READY);
            for(unsigned pass=0;pass<2;pass++){
                item.color=pass?0x80ffffffu:0xffffffffu;
                OK(pulse_vk_scene_submit(&scene,&item,1,0));
                CHECK(pulse_vk_scene_submit(&scene,&item,1,0)==VK_NOT_READY);
                CHECK(pulse_vk_scene_upload(&scene,region,rgba,sizeof(rgba),2,2,0,0)==VK_NOT_READY);
                start=GetTickCount64();
                while((r=pulse_vk_scene_poll(&scene))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
                OK(r);
            }
            CHECK(scene.present.frames==2&&scene.present.presenter.rooted);
            OK(pulse_vk_scene_submit(&scene,&item,1,0));
            start=GetTickCount64();
            while((r=pulse_vk_scene_close(&scene))==VK_NOT_READY&&GetTickCount64()-start<5000)Sleep(1);
            OK(r);CHECK(!group.clients&&!group.reserved);
            DestroyWindow(window);comp->lpVtbl->Release(comp);
            puts("PASS: RGBA sprite -> Vulkan batch -> DComp HWND, cached second frame and pending close");
        }else puts("SKIP: DirectComposition unavailable");
        if(dxgi)dxgi->lpVtbl->Release(dxgi);
        FreeLibrary(dcomp);
    }else puts("SKIP: DirectComposition DLL unavailable");
    verify_peer_scenes(&group,argv[2]);
    OK(pulse_vk_session_device_close(&group));
    puts("PASS: public Vulkan session; two frames, shared device budget, pending-close drain and verified distortion");

done:
    if(instance&&destroy_instance)destroy_instance(instance,NULL);
    if(ctx)ctx->lpVtbl->Release(ctx);
    if(d3d)d3d->lpVtbl->Release(d3d);
    if(dx)FreeLibrary(dx);
    if(vk)FreeLibrary(vk);
    return 0;
}
