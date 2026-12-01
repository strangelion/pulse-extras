#include "pet_render_ipc.h"
#include "../render/vulkan/present_win32.h"
#include "pulse_batch_spv.h"
#include <string.h>
typedef HRESULT (WINAPI *D3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,UINT,UINT,
    ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef struct {
    HANDLE process;
    pet_render_mailbox *box;
    PulseVkScene scene;
    ULONGLONG since;
    unsigned failed,cached;
    uint8_t cell[PET_FRAME_BYTES];
} BrokerSlot;
static void fail_slot(BrokerSlot *s){
    s->failed=1;
    if(s->box)InterlockedExchange(&s->box->state,PET_RENDER_FAILED);
}
static int release_slot(BrokerSlot *s,pet_render_registration *reg){
    if(pulse_vk_scene_close(&s->scene)!=VK_SUCCESS)return 0;
    if(s->box)UnmapViewOfFile(s->box);
    if(s->process)CloseHandle(s->process);
    ZeroMemory(s,sizeof(*s));
    reg->mapping=reg->process=0;
    InterlockedExchange(&reg->state,PET_RENDER_FREE);return 1;
}
static void admit(BrokerSlot *s,pet_render_registration *reg,PulseVkDxDevice *g){
    s->process=(HANDLE)(uintptr_t)reg->process;
    HANDLE map=(HANDLE)(uintptr_t)reg->mapping;
    if(map){s->box=MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(*s->box));CloseHandle(map);}
    if(!s->process||!s->box||s->box->magic!=PET_RENDER_MAGIC||
       !pet_render_size(s->box->width,s->box->height)||!g->device||
       WaitForSingleObject(s->process,0)!=WAIT_TIMEOUT||pet_render_read(&s->box->cancel)){
        fail_slot(s);return;
    }
    unsigned w=s->box->width,h=s->box->height;
    HANDLE remote=NULL;LUID luid={0};
    if(pulse_vk_scene_open_export(&s->scene,g,w,h,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,1,
           pulse_lens_spv,sizeof(pulse_lens_spv))!=VK_SUCCESS||
       pulse_vk_scene_duplicate_output(&s->scene,s->process,&remote,&luid)!=S_OK){
        fail_slot(s);return;
    }
    s->box->adapter=luid;
    InterlockedExchange64(&s->box->texture,(LONG64)(uintptr_t)remote);
    InterlockedExchange(&s->box->state,PET_RENDER_IDLE);
}
int pet_render_broker_run(HANDLE mapping,HANDLE wake){
    pet_render_control *control=MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(*control));
    if(!control||control->magic!=PET_RENDER_MAGIC||control->version!=1){
        if(control)UnmapViewOfFile(control);
        return 1;
    }
    BrokerSlot *slots=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,PET_RENDER_SLOTS*sizeof(*slots));
    if(!slots){UnmapViewOfFile(control);return 1;}
    HMODULE dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    ID3D11Device *device=NULL;ID3D11DeviceContext *ctx=NULL;PulseVkDxDevice group={0};
    if(dx&&!GetSystemMetrics(SM_REMOTESESSION)){
        D3DCreate create=(D3DCreate)(void *)GetProcAddress(dx,"D3D11CreateDevice");
        if(create&&SUCCEEDED(create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
           NULL,0,D3D11_SDK_VERSION,&device,NULL,&ctx))&&device)
            (void)pulse_vk_session_device_open(&group,device);
    }
    if(ctx)ctx->lpVtbl->Release(ctx);
    if(device)device->lpVtbl->Release(device);
    InterlockedExchange(&control->availability,group.device?PET_RENDER_IDLE:PET_RENDER_FAILED);
    unsigned cursor=0;
    for(;;){
        HANDLE waits[PET_RENDER_SLOTS+1]={wake};DWORD nwait=1,delay=INFINITE;
        for(unsigned i=0;i<PET_RENDER_SLOTS;i++){
            unsigned index=(cursor+i)%PET_RENDER_SLOTS;
            BrokerSlot *s=&slots[index];pet_render_registration *reg=&control->slots[index];
            if(pet_render_read(&reg->state)!=PET_RENDER_REGISTERED)continue;
            if(!s->process&&!s->box)admit(s,reg,&group);
            int dead=!s->process||WaitForSingleObject(s->process,0)!=WAIT_TIMEOUT;
            if(dead){
                if(!release_slot(s,reg)){
                    if(!s->since)s->since=GetTickCount64();
                    if(GetTickCount64()-s->since>=1500u)ExitProcess(2);
                    delay=8;
                }
                continue;
            }
            waits[nwait++]=s->process;
            if(s->failed){if(!s->scene.phase&&release_slot(s,reg))--nwait;continue;}
            pet_render_mailbox *box=s->box;
            LONG state=pet_render_read(&box->state);
            if(pet_render_read(&box->cancel)){
                if(!s->scene.phase){if(release_slot(s,reg))--nwait;continue;}
                if(state==PET_RENDER_BUSY||state==PET_RENDER_ACK){
                    VkResult r=pulse_vk_scene_poll(&s->scene);
                    if(r!=VK_NOT_READY&&r!=VK_SUCCESS)fail_slot(s);
                    else if(r==VK_SUCCESS){if(release_slot(s,reg))--nwait;}
                    else if(s->scene.present.bridge.state==PULSE_VK_DX_OFFERED&&state==PET_RENDER_BUSY)
                        InterlockedExchange(&box->state,PET_RENDER_FRAME);
                    else if(GetTickCount64()-s->since>=1500u)ExitProcess(2);
                    else delay=8;
                }
                continue;
            }
            if(state==PET_RENDER_REQUEST){
                uint32_t opacity=box->opacity;
                if(opacity>255u){fail_slot(s);continue;}
                InterlockedExchange(&box->state,PET_RENDER_BUSY);
                if(!s->cached||memcmp(s->cell,box->rgba,sizeof(s->cell))){
                    memcpy(s->cell,box->rgba,sizeof(s->cell));s->cached=1;
                    if(pulse_vk_scene_upload(&s->scene,(PulseBatchRegion){0,0,PET_FRAME_WIDTH,PET_FRAME_HEIGHT},
                        s->cell,sizeof(s->cell),PET_FRAME_WIDTH,PET_FRAME_HEIGHT,0,0)!=VK_SUCCESS){
                        fail_slot(s);continue;
                    }
                }
                PulseBatchItem item={.w=(int32_t)s->scene.width,.h=(int32_t)s->scene.height,
                    .clip_right=(int32_t)s->scene.width,.clip_bottom=(int32_t)s->scene.height,
                    .uw=PET_FRAME_WIDTH,.vh=PET_FRAME_HEIGHT,.color=(opacity<<24)|0xffffffu,.kind=PULSE_BATCH_SPRITE};
                if(pulse_vk_scene_submit(&s->scene,&item,1,0)!=VK_SUCCESS){fail_slot(s);continue;}
                s->since=GetTickCount64();delay=8;
            }else if(state==PET_RENDER_BUSY||state==PET_RENDER_ACK){
                VkResult r=pulse_vk_scene_poll(&s->scene);
                if(r==VK_SUCCESS)InterlockedExchange(&box->state,PET_RENDER_IDLE);
                else if(r!=VK_NOT_READY)fail_slot(s);
                else if(state==PET_RENDER_BUSY&&s->scene.present.bridge.state==PULSE_VK_DX_OFFERED)
                    InterlockedExchange(&box->state,PET_RENDER_FRAME);
                else if(GetTickCount64()-s->since>=1500u)ExitProcess(2);
                else delay=8;
            }else if(state!=PET_RENDER_IDLE&&state!=PET_RENDER_FRAME)fail_slot(s);
        }
        if(pet_render_read(&control->shutdown)){
            unsigned remaining=0;
            for(unsigned i=0;i<PET_RENDER_SLOTS;i++)
                if(pet_render_read(&control->slots[i].state)==PET_RENDER_REGISTERED)++remaining;
            if(!remaining)break;
        }
        cursor=(cursor+1)%PET_RENDER_SLOTS;
        if(WaitForMultipleObjects(nwait,waits,FALSE,delay)==WAIT_FAILED)ExitProcess(2);
    }
    if(pulse_vk_session_device_close(&group)!=VK_SUCCESS)ExitProcess(2);
    if(dx)FreeLibrary(dx);
    HeapFree(GetProcessHeap(),0,slots);UnmapViewOfFile(control);
    return 0;
}
