#include "pet_render_ipc.h"
#include "../render/vulkan/present_win32.h"
#include "../render/composition_shared_win32.h"
#include "pulse_batch_spv.h"
#include <string.h>
#include <stdio.h>

#define BATCH_LIMIT 4u
_Static_assert(PET_RENDER_SLOTS+1u<=PULSE_VK_SESSION_LIMIT,"one compute scene plus exported outputs");
#define CACHE_LIMIT 8u
#define ATLAS_W ((PET_FRAME_WIDTH+1u)*4u)
#define ATLAS_H ((PET_FRAME_HEIGHT+1u)*2u)
#define OUTPUT_DEFAULT_FACTOR 2u
typedef HRESULT (WINAPI *D3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,UINT,UINT,
    ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef struct {
    HANDLE process,issued_handle,notify;
    pet_render_mailbox *box;
    PulseVkPresent output;
    PulseCompChain chain;
    ULONGLONG present_since,present_retry_at;
    unsigned failed,copy_ready;
} BrokerSlot;
typedef struct {
    uint64_t last;
    uint8_t cell[PET_FRAME_BYTES];
} CacheCell;
typedef struct {
    PulseVkScene scene;
    CacheCell cache[CACHE_LIMIT];
    uint8_t snapshot[PET_FRAME_BYTES];
    uint64_t clock,dispatches,sprites,hits,uploads;
    uint32_t slots[BATCH_LIMIT],x[BATCH_LIMIT],y[BATCH_LIMIT];
    uint32_t count,width,height,phase,transfers,collecting;
    ULONGLONG since;
} BrokerBatch;
static void fail_slot(BrokerSlot *s){
    s->failed=1;
    if(s->box){
        InterlockedCompareExchange64(&s->box->failure,pet_gpu_error(PET_GPU_STAGE_ADMISSION,ERROR_GEN_FAILURE),0);
        pet_render_publish_state(s->box,s->notify,PET_RENDER_FAILED);
    }
}
static int release_output(BrokerSlot *s){
    /* Only reclaim the exact handle the broker published, and only if the
       child did not take it. Never act on arbitrary mailbox handle values. */
    if(s->box&&s->issued_handle){
        LONG64 expected=(LONG64)(uintptr_t)s->issued_handle;
        if(InterlockedCompareExchange64(&s->box->texture,0,expected)==expected&&
           WaitForSingleObject(s->process,0)==WAIT_TIMEOUT){
            HANDLE local=NULL;
            if(DuplicateHandle(s->process,s->issued_handle,GetCurrentProcess(),&local,0,FALSE,DUPLICATE_CLOSE_SOURCE))CloseHandle(local);
        }
        s->issued_handle=NULL;
    }
    if(pulse_vk_present_close(&s->output)!=VK_SUCCESS)return 0;
    pulse_comp_chain_close(&s->chain);
    s->copy_ready=0;s->present_since=0;s->present_retry_at=0;
    return 1;
}
static int release_slot(BrokerSlot *s,pet_render_registration *reg){
    if(!release_output(s))return 0;
    if(s->box)UnmapViewOfFile(s->box);
    if(s->process)CloseHandle(s->process);
    if(s->notify)CloseHandle(s->notify);
    ZeroMemory(s,sizeof(*s));
    reg->mapping=reg->process=reg->notify=0;reg->present_preference=0;
    InterlockedExchange(&reg->state,PET_RENDER_FREE);return 1;
}
static void admit_output(BrokerSlot *s,pet_render_registration *reg,PulseVkDxDevice *g,int ready){
    if(s->box&&!ready){
        InterlockedExchange64(&s->box->failure,pet_gpu_error(PET_GPU_STAGE_ADMISSION,ERROR_NOT_SUPPORTED));
        fail_slot(s);return;
    }
    if(!s->process||!s->box||s->box->magic!=PET_RENDER_MAGIC||
       WaitForSingleObject(s->process,0)!=WAIT_TIMEOUT||pet_render_read(&s->box->cancel)){
        fail_slot(s);return;
    }
    unsigned w=s->box->width,h=s->box->height;
    if(!pet_render_size(w,h)){fail_slot(s);return;}
    HANDLE remote=NULL;LUID luid={0};
    /* Preference is supervisor-owned. No client-supplied HWND or PID. */
    if(reg->present_preference==PET_RENDER_COMPOSITION){
        VkResult result=pulse_vk_present_open_buffer(&s->output,g,w,h);
        if(result==VK_SUCCESS){
            /* Charge bridge and two back buffers before allocation. */
            uint64_t extra=(uint64_t)w*h*4u;
            if(extra<=PULSE_VK_SESSION_BUDGET-g->reserved){
                g->reserved+=extra;s->output.reserved+=extra;
                HRESULT hr=pulse_comp_chain_open(&s->chain,g->d3d,w,h);
                if(hr==S_OK&&pulse_comp_chain_duplicate(&s->chain,s->process,&remote)==S_OK){
                    s->box->present_mode=PET_RENDER_COMPOSITION;
                    s->issued_handle=remote;
                    InterlockedExchange64(&s->box->texture,(LONG64)(uintptr_t)remote);
                    pet_render_publish_state(s->box,s->notify,PET_RENDER_IDLE);return;
                }
            }
        }
        pulse_comp_chain_close(&s->chain);
        if(pulse_vk_present_close(&s->output)!=VK_SUCCESS){fail_slot(s);return;}
    }
    s->box->present_mode=PET_RENDER_TEXTURE;
    VkResult result=pulse_vk_present_open_export(&s->output,g,w,h);
    if(result!=VK_SUCCESS){
        InterlockedExchange64(&s->box->failure,pet_gpu_error(PET_GPU_STAGE_EXPORT,(uint32_t)result));
        fail_slot(s);return;
    }
    HRESULT hr=pulse_vk_dx_duplicate_output(&s->output.bridge,s->process,&remote,&luid);
    if(hr!=S_OK){
        InterlockedExchange64(&s->box->failure,pet_gpu_error(PET_GPU_STAGE_DUPLICATE,(uint32_t)hr));
        fail_slot(s);return;
    }
    s->box->adapter=luid;
    s->issued_handle=remote;
    InterlockedExchange64(&s->box->texture,(LONG64)(uintptr_t)remote);
    pet_render_publish_state(s->box,s->notify,PET_RENDER_IDLE);
}
static void admit(BrokerSlot *s,pet_render_registration *reg,PulseVkDxDevice *g,int ready){
    s->process=(HANDLE)(uintptr_t)reg->process;
    s->notify=(HANDLE)(uintptr_t)reg->notify;
    HANDLE map=(HANDLE)(uintptr_t)reg->mapping;
    if(map){s->box=MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(*s->box));CloseHandle(map);}
    if(s->box)InterlockedExchange(&s->box->notify_ready,s->notify?1:0);
    admit_output(s,reg,g,ready);
}
static int cache_region(BrokerBatch *b,const uint8_t *rgba,uint32_t *pinned,PulseBatchRegion *region){
    /* Snapshot exactly once before comparison/upload. Never retain shared
       memory as a cache key; different assets may have identical pixels. */
    memcpy(b->snapshot,rgba,sizeof(b->snapshot));
    unsigned index=CACHE_LIMIT,evict=CACHE_LIMIT;
    for(unsigned i=0;i<CACHE_LIMIT;i++){
        if(b->cache[i].last&&!memcmp(b->cache[i].cell,b->snapshot,sizeof(b->snapshot))){index=i;break;}
        if(!(*pinned&(1u<<i))&&(evict==CACHE_LIMIT||b->cache[i].last<b->cache[evict].last))evict=i;
    }
    int hit=index<CACHE_LIMIT;
    if(!hit)index=evict;
    uint32_t page=0;
    if(index>=CACHE_LIMIT||!pulse_batch_grid_region(ATLAS_W,ATLAS_H,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,index,&page,region)||page)
        return 0;
    if(!hit){
        if(pulse_vk_scene_upload(&b->scene,*region,b->snapshot,sizeof(b->snapshot),
            PET_FRAME_WIDTH,PET_FRAME_HEIGHT,0,0)!=VK_SUCCESS)return 0;
        memcpy(b->cache[index].cell,b->snapshot,sizeof(b->snapshot));
        pulse_render_inc(&b->uploads);
    }else pulse_render_inc(&b->hits);
    b->cache[index].last=++b->clock;*pinned|=1u<<index;
    return 1;
}
static int batch_owns(const BrokerBatch *b,unsigned slot){
    if(!b->phase)return 0;
    for(unsigned i=0;i<b->count;i++)if(b->slots[i]==slot)return 1;
    return 0;
}
/* One short wait per partial batch. Do not wait for a full batch or
 * stall a single active client. No timer or polling while idle. */
static int batch_collect(BrokerBatch *b,unsigned requests,unsigned eligible){
    if(!requests){b->collecting=0;return 0;}
    if(requests<BATCH_LIMIT&&eligible>1&&!b->collecting){
        b->collecting=1;return 1;
    }
    b->collecting=0;return 0;
}
/* No compute or crop transfer may still reference the scene. Drop the
 * cache metadata whenever the underlying atlas buffer is replaced. */
static void batch_expand(BrokerBatch *b,BrokerSlot *slots,PulseVkDxDevice *g,uint64_t requests){
    if(b->phase||!b->scene.group||b->scene.width>=PET_FRAME_WIDTH*4u)return;
    for(unsigned i=0;i<PET_RENDER_SLOTS;i++){
        if(!(requests&pet_render_slot_bit(i)))continue;
        BrokerSlot *s=&slots[i];
        if(!s->box||s->failed||!s->output.group||pet_render_read(&s->box->cancel)||
           pet_render_read(&s->box->state)!=PET_RENDER_REQUEST)continue;
        unsigned factor=pet_render_batch_factor(OUTPUT_DEFAULT_FACTOR,s->output.bridge.width,s->output.bridge.height);
        if(factor==OUTPUT_DEFAULT_FACTOR)continue;
        if(pulse_vk_scene_close(&b->scene)!=VK_SUCCESS)ExitProcess(2);
        for(unsigned j=0;j<CACHE_LIMIT;j++)b->cache[j].last=0;
        b->clock=0;
        if(pulse_vk_scene_open_compute(&b->scene,g,PET_FRAME_WIDTH*factor,PET_FRAME_HEIGHT*factor,
            ATLAS_W,ATLAS_H,BATCH_LIMIT,pulse_lens_spv,sizeof(pulse_lens_spv))!=VK_SUCCESS)ExitProcess(2);
        return;
    }
}

static unsigned batch_submit(BrokerBatch *b,BrokerSlot *slots,unsigned cursor,uint64_t requests){
    PulseBatchItem items[BATCH_LIMIT];pet_render_tile_key keys[BATCH_LIMIT];
    unsigned unique=0;uint32_t pinned=0;
    b->count=0;b->width=0;b->height=0;b->transfers=0;
    uint32_t row_x=0,row_y=0,row_h=0;
    for(unsigned i=0;i<PET_RENDER_SLOTS&&b->count<BATCH_LIMIT;i++){
        unsigned index=(cursor+i)%PET_RENDER_SLOTS;
        if(!(requests&pet_render_slot_bit(index)))continue;
        BrokerSlot *s=&slots[index];pet_render_mailbox *box=s->box;
        if(!box||s->failed||!s->output.group||pet_render_read(&box->cancel)||
           WaitForSingleObject(s->process,0)!=WAIT_TIMEOUT||
           pet_render_read(&box->state)!=PET_RENDER_REQUEST||
           s->output.bridge.state!=PULSE_VK_DX_READY)continue;
        uint32_t opacity=box->opacity,w=s->output.bridge.width,h=s->output.bridge.height;
        if(opacity>255u){fail_slot(s);continue;}
        /* Two cells per row at maximum scale; compact rows at other
           sizes so the shader dispatch never covers unused capacity. */
        uint32_t next_x=row_x,next_y=row_y,next_h=row_h;
        if(next_x+w>b->scene.width){next_y+=next_h;next_x=0;next_h=0;}
        /* Conservative admission: never claim a request without room for
         * a distinct tile. Duplicate outputs may leave more room later. */
        if(next_y+h>b->scene.height)break;
        if(InterlockedCompareExchange(&box->state,PET_RENDER_BUSY,PET_RENDER_REQUEST)!=PET_RENDER_REQUEST)continue;
        PulseBatchRegion region={0};
        if(!cache_region(b,box->rgba,&pinned,&region))ExitProcess(2);
        unsigned n=b->count++;
        b->slots[n]=index;
        pet_render_tile_key key={region.x,region.y,w,h,opacity};
        unsigned tile=pet_render_tile_find(keys,unique,key);
        if(tile<unique){
            /* Every client still receives its own synchronized crop and
             * presentation. Only the identical compute output is shared. */
            b->x[n]=(uint32_t)items[tile].x;b->y[n]=(uint32_t)items[tile].y;
            continue;
        }
        row_x=next_x;row_y=next_y;row_h=next_h;
        b->x[n]=row_x;b->y[n]=row_y;
        keys[unique]=key;
        items[unique++]=(PulseBatchItem){.x=(int32_t)row_x,.y=(int32_t)row_y,.w=(int32_t)w,.h=(int32_t)h,
            .clip_left=(int32_t)row_x,.clip_top=(int32_t)row_y,
            .clip_right=(int32_t)(row_x+w),.clip_bottom=(int32_t)(row_y+h),
            .u=region.x,.v=region.y,.uw=region.w,.vh=region.h,
            .color=(opacity<<24)|0xffffffu,.kind=PULSE_BATCH_SPRITE};
        row_x+=w;if(h>row_h)row_h=h;
        if(row_x>b->width)b->width=row_x;
        if(row_y+row_h>b->height)b->height=row_y+row_h;
    }
    if(!b->count)return cursor;
    if(pulse_vk_scene_submit_extent(&b->scene,b->width,b->height,items,unique,0)!=VK_SUCCESS)ExitProcess(2);
    b->phase=1;b->since=GetTickCount64();pulse_render_inc(&b->dispatches);b->sprites+=b->count;
    return pet_render_next_cursor(b->slots[b->count-1]);
}
static void batch_poll(BrokerBatch *b,BrokerSlot *slots){
    if(!b->phase)return;
    if(GetTickCount64()-b->since>=1500u)ExitProcess(2);
    if(b->phase==1){
        VkResult r=pulse_vk_scene_poll(&b->scene);
        if(r==VK_NOT_READY)return;
        if(r!=VK_SUCCESS)ExitProcess(2);
        for(unsigned i=0;i<b->count;i++){
            BrokerSlot *s=&slots[b->slots[i]];
            if(pet_render_read(&s->box->cancel)||WaitForSingleObject(s->process,0)!=WAIT_TIMEOUT)continue;
            if(pulse_vk_dx_submit_crop(&s->output.bridge,b->scene.buffers[3].buffer,b->scene.buffers[3].bytes,
                b->width,b->height,b->x[i],b->y[i])!=VK_SUCCESS)ExitProcess(2);
            b->transfers|=1u<<i;
        }
        b->phase=2;
    }
    for(unsigned i=0;i<b->count;i++)if(b->transfers&(1u<<i)){
        BrokerSlot *s=&slots[b->slots[i]];
        VkResult r=pulse_vk_dx_poll(&s->output.bridge);
        if(r==VK_NOT_READY)continue;
        if(r!=VK_SUCCESS)ExitProcess(2);
        b->transfers&=~(1u<<i);
        if(s->chain.owner)s->present_since=GetTickCount64();
        else pet_render_publish_state(s->box,s->notify,PET_RENDER_FRAME);
    }
    /* Only the GPU copies pin the shared output. A slow consumer owns
       its separate texture, not the batch output or shared atlas. */
    if(!b->transfers){b->phase=0;b->count=0;}
}
/* A full flip queue delays only its own slot, not the shared output. */
static void present_chain(BrokerSlot *s,PulseVkDxDevice *g,DWORD *delay){
    if(!s->chain.owner||!s->present_since){fail_slot(s);*delay=0;return;}
    const ULONGLONG now=GetTickCount64();
    if(now-s->present_since>=500u){
        InterlockedExchange64(&s->box->failure,pet_gpu_error(PET_GPU_STAGE_PRESENT,WAIT_TIMEOUT));
        fail_slot(s);*delay=0;return;
    }
    DWORD retry=pet_render_retry_wait(now,s->present_retry_at);
    if(retry){if(*delay>retry)*delay=retry;return;}
    s->present_retry_at=0;
    HRESULT hr;
    if(!s->copy_ready){
        ID3D11Texture2D *image=NULL;
        hr=pulse_vk_dx_acquire(&s->output.bridge,&image);
        if(hr==WAIT_TIMEOUT){s->present_retry_at=GetTickCount64()+8u;if(*delay>8u)*delay=8u;return;}
        if(hr!=S_OK||!image)goto failed;
        hr=pulse_comp_chain_copy(&s->chain,g->d3d,g->context,image);
        HRESULT release=pulse_vk_dx_release(&s->output.bridge);
        if(release!=S_OK)ExitProcess(2);
        if(hr!=S_OK)goto failed;
        s->copy_ready=1;
    }
    hr=pulse_comp_chain_present(&s->chain);
    if(hr==DXGI_ERROR_WAS_STILL_DRAWING){s->present_retry_at=GetTickCount64()+8u;if(*delay>8u)*delay=8u;return;}
    if(hr!=S_OK)goto failed;
    s->copy_ready=0;s->present_since=0;
    pet_render_publish_state(s->box,s->notify,PET_RENDER_FRAME);
    return;
failed:
    InterlockedExchange64(&s->box->failure,pet_gpu_error(PET_GPU_STAGE_PRESENT,(uint32_t)hr));
    fail_slot(s);*delay=0;
}
int pet_render_broker_run(HANDLE mapping,HANDLE wake){
    pet_render_control *control=MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(*control));
    if(!control||control->magic!=PET_RENDER_MAGIC||control->version!=PET_RENDER_CONTROL_VERSION){
        if(control)UnmapViewOfFile(control);return 1;
    }
    BrokerSlot *slots=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,PET_RENDER_SLOTS*sizeof(*slots));
    BrokerBatch *batch=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*batch));
    if(!slots||!batch){if(slots)HeapFree(GetProcessHeap(),0,slots);if(batch)HeapFree(GetProcessHeap(),0,batch);
        UnmapViewOfFile(control);return 1;}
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
    int ready=group.device&&pulse_vk_scene_open_compute(&batch->scene,&group,
        PET_FRAME_WIDTH*OUTPUT_DEFAULT_FACTOR,PET_FRAME_HEIGHT*OUTPUT_DEFAULT_FACTOR,
        ATLAS_W,ATLAS_H,BATCH_LIMIT,pulse_lens_spv,sizeof(pulse_lens_spv))==VK_SUCCESS;
    InterlockedExchange(&control->availability,ready?PET_RENDER_IDLE:PET_RENDER_FAILED);
    unsigned cursor=0;
    uint64_t metrics_at=0;
    BOOL metrics_published=FALSE;
    for(;;){
        batch_poll(batch,slots);
        HANDLE waits[PET_RENDER_SLOTS+1]={wake};DWORD nwait=1,delay=batch->phase?8u:INFINITE;
        uint64_t requests=0;unsigned request_count=0,eligible=0;
        for(unsigned i=0;i<PET_RENDER_SLOTS;i++){
            BrokerSlot *s=&slots[i];pet_render_registration *reg=&control->slots[i];
            if(pet_render_read(&reg->state)!=PET_RENDER_REGISTERED)continue;
            if(!s->process&&!s->box)admit(s,reg,&group,ready);
            int dead=!s->process||WaitForSingleObject(s->process,0)!=WAIT_TIMEOUT;
            LONG state=s->box?pet_render_read(&s->box->state):PET_RENDER_FAILED;
            LONG cancel=s->box?pet_render_read(&s->box->cancel):PET_RENDER_CANCEL;
            if(batch_owns(batch,i)){if(!dead)waits[nwait++]=s->process;continue;}
            if(!dead&&!s->failed&&cancel!=PET_RENDER_CANCEL&&state==PET_RENDER_PAUSED){
                waits[nwait++]=s->process;continue;
            }
            if(!dead&&!s->failed&&(cancel==PET_RENDER_RECYCLE||cancel==PET_RENDER_DOWNGRADE)&&s->chain.owner){
                /* The broker owns both the composition chain and bridge;
                   no foreign keyed mutex ownership. Batch fences retired.
                   A bind failure may request one texture-only generation. */
                if(cancel==PET_RENDER_DOWNGRADE)reg->present_preference=PET_RENDER_TEXTURE;
                if(!release_output(s)){if(delay>8u)delay=8u;waits[nwait++]=s->process;continue;}
                pet_render_publish_state(s->box,s->notify,PET_RENDER_PAUSED);
                waits[nwait++]=s->process;continue;
            }
            if(dead||s->failed||cancel){
                if(release_slot(s,reg))continue;
                /* A live, cancelled consumer may still hold its texture.
                   Do not block unrelated slots or destroy ambiguous ownership. */
                if(dead){ExitProcess(2);}
                if(delay>8u)delay=8u;
                waits[nwait++]=s->process;
                continue;
            }
            waits[nwait++]=s->process;
            if(state==PET_RENDER_WAIT&&!s->output.group){
                admit_output(s,reg,&group,ready);
                state=pet_render_read(&s->box->state);
                if(state==PET_RENDER_FAILED){delay=0;continue;}
            }
            if(state==PET_RENDER_BUSY&&s->chain.owner){
                present_chain(s,&group,&delay);
            }else if(state==PET_RENDER_ACK){
                VkResult r=s->chain.owner?VK_SUCCESS:pulse_vk_present_poll(&s->output);
                if(r==VK_SUCCESS)pet_render_publish_state(s->box,s->notify,PET_RENDER_IDLE);
                else if(r==VK_NOT_READY){if(delay>8u)delay=8u;}
                else fail_slot(s);
            }else if(state!=PET_RENDER_IDLE&&state!=PET_RENDER_REQUEST&&state!=PET_RENDER_FRAME){
                fail_slot(s);delay=0;
            }
            /* Reuse lifecycle observations for a compact readiness mask.
             * Requests published after this snapshot signal the wake event. */
            if(!batch->phase&&!s->failed&&!cancel&&s->output.group&&
               s->output.bridge.state==PULSE_VK_DX_READY){
                if(state==PET_RENDER_REQUEST){requests|=pet_render_slot_bit(i);++request_count;}
                if(state==PET_RENDER_IDLE||state==PET_RENDER_REQUEST)++eligible;
            }
        }
        if(!batch->phase&&ready&&!pet_render_read(&control->shutdown)){
            if(batch_collect(batch,request_count,eligible)){
                if(delay>2u)delay=2u;
            }else{
                if(requests){
                    batch_expand(batch,slots,&group,requests);
                    cursor=batch_submit(batch,slots,cursor,requests);
                }
                if(batch->phase&&delay>8u)delay=8u;
            }
        }
        if(pet_render_read(&control->shutdown)){
            unsigned remaining=0;
            for(unsigned i=0;i<PET_RENDER_SLOTS;i++)
                if(pet_render_read(&control->slots[i].state)==PET_RENDER_REGISTERED)++remaining;
            if(!remaining&&!batch->phase)break;
        }
        uint64_t now=GetTickCount64();
        if(pet_render_metrics_due(now,metrics_at,metrics_published,delay)){
            unsigned active_slots=0,paused_slots=0,light_slots=0;
            for(unsigned i=0;i<PET_RENDER_SLOTS;i++){
                BrokerSlot *s=&slots[i];
                if(!s->box||s->failed)continue;
                if(s->output.group){++active_slots;if(s->chain.owner)++light_slots;}
                else if(pet_render_read(&s->box->state)==PET_RENDER_PAUSED)++paused_slots;
            }
            InterlockedExchange64(&control->gpu_reserved_bytes,(LONG64)group.reserved);
            InterlockedExchange(&control->active_slots,(LONG)active_slots);
            InterlockedExchange(&control->paused_slots,(LONG)paused_slots);
            InterlockedExchange(&control->light_slots,(LONG)light_slots);
            InterlockedExchange(&control->metrics_ready,ready?1:0);
            InterlockedExchange64(&control->dispatches,(LONG64)batch->dispatches);
            InterlockedExchange64(&control->sprites,(LONG64)batch->sprites);
            InterlockedExchange64(&control->hits,(LONG64)batch->hits);
            InterlockedExchange64(&control->uploads,(LONG64)batch->uploads);
            metrics_at=now;metrics_published=TRUE;
        }
        if(WaitForMultipleObjects(nwait,waits,FALSE,delay)==WAIT_FAILED)ExitProcess(2);
    }
    fprintf(stderr,"Companion broker: dispatches=%llu sprites=%llu cache-hits=%llu uploads=%llu\n",
        (unsigned long long)batch->dispatches,(unsigned long long)batch->sprites,
        (unsigned long long)batch->hits,(unsigned long long)batch->uploads);
    if(pulse_vk_scene_close(&batch->scene)!=VK_SUCCESS||pulse_vk_session_device_close(&group)!=VK_SUCCESS)ExitProcess(2);
    if(dx)FreeLibrary(dx);
    HeapFree(GetProcessHeap(),0,batch);HeapFree(GetProcessHeap(),0,slots);UnmapViewOfFile(control);
    return 0;
}
