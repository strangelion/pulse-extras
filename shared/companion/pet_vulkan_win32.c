#include "pet_vulkan_win32.h"
#include "../render/vulkan/present_win32.h"
#include "../render/composition_shared_win32.h"
#include "pulse_batch_spv.h"
#include "../render/sprite.h"
#include "../render/hit_mask.h"
#include <string.h>

#define PET_VK_REGION_LIMIT 8192u
typedef HRESULT (WINAPI *D3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,UINT,UINT,
    ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef HRESULT (WINAPI *CompCreate)(IDXGIDevice *,REFIID,void **);
struct pet_vk {
    HWND window;
    unsigned width,height;
    HMODULE dx,dcomp;
    PulseCompDevice *comp;
    PulseVkDxDevice group;
    PulseVkScene scene;
    pet_render_mailbox *mailbox;
    HANDLE wake;
    ID3D11Device *peer_device;
    ID3D11DeviceContext *peer_ctx;
    PulseDxPeerOutput peer;
    PulseCompPresenter peer_present;
    int peer_pending,presented,peer_bound,light;
    pet_render_diag *diag;
    HRGN queued_region,pending_region;
    /* Three compact exact coverage masks, rotated at submit/present. */
    uint8_t *shape_storage,*queued_shape,*pending_shape,*applied_shape;
    size_t shape_bytes;
    BOOL pending_shape_valid,applied_shape_valid;
    BOOL queued_gaze,pending_gaze;
    DWORD queued_gaze_tick,pending_gaze_tick;
    BYTE opacity;
    int queued,retiring,cached,has_cell,cell_accepted;
    uint8_t *uploaded_cell; /* allocated only for independent Vulkan */
    ULONGLONG submitted_at;
    uint8_t cell[PET_FRAME_BYTES];
};
/* Find the next matching bit without scanning homogeneous bytes pixel by
 * pixel. The exclusive end may fall inside a byte or on an odd-width row. */
static size_t hit_next(const uint8_t *mask,size_t i,size_t end,int set){
    while(i<end&&(i&7u)){
        if(pulse_hit_mask_test(mask,i)==set)return i;
        ++i;
    }
    const uint8_t skip=set?0u:255u;
    while(end-i>=8u&&mask[i/8u]==skip)i+=8u;
    while(i<end&&pulse_hit_mask_test(mask,i)!=set)++i;
    return i;
}
static HRGN hit_region(const uint8_t *mask,unsigned w,unsigned h){
    const size_t bytes=sizeof(RGNDATAHEADER)+PET_VK_REGION_LIMIT*sizeof(RECT);
    RGNDATA *data=NULL;
    DWORD count=0;
    RECT bound={(LONG)w,(LONG)h,0,0};
    HRGN region=NULL;
    DWORD error=ERROR_SUCCESS;
    for(unsigned y=0;y<h;){
        unsigned bottom=y+1u;
        const size_t start=(size_t)y*w,end=start+w;
        /* A band of identical byte-aligned rows has exactly the same
         * horizontal runs. Emit one rectangle per run for the entire band.
         * Unaligned rows use the exact bit iterator without coalescing. */
        if(!(w&7u)){
            const size_t row_bytes=w/8u;
            while(bottom<h&&!memcmp(mask+start/8u,mask+(size_t)bottom*row_bytes,row_bytes))++bottom;
        }
        size_t pos=start;
        while(pos<end){
            const size_t left=hit_next(mask,pos,end,1);
            if(left==end)break;
            pos=hit_next(mask,left,end,0);
            if(count==PET_VK_REGION_LIMIT){error=ERROR_NOT_ENOUGH_MEMORY;goto done;}
            /* Only initialized header/rectangles are passed to GDI. Empty
             * coverage does not allocate the temporary region buffer. */
            if(!data){
                data=HeapAlloc(GetProcessHeap(),0,bytes);
                if(!data){error=ERROR_NOT_ENOUGH_MEMORY;goto done;}
            }
            RECT *rects=(RECT *)(void *)data->Buffer;
            const LONG x0=(LONG)(left-start),x1=(LONG)(pos-start);
            rects[count++]=(RECT){x0,(LONG)y,x1,(LONG)bottom};
            if(x0<bound.left)bound.left=x0;
            if(x1>bound.right)bound.right=x1;
            if((LONG)y<bound.top)bound.top=(LONG)y;
            bound.bottom=(LONG)bottom;
        }
        y=bottom;
    }
    if(!count){region=CreateRectRgn(0,0,0,0);if(!region)error=GetLastError();goto done;}
    data->rdh=(RGNDATAHEADER){sizeof(RGNDATAHEADER),RDH_RECTANGLES,count,(DWORD)(count*sizeof(RECT)),bound};
    region=ExtCreateRegion(NULL,(DWORD)(sizeof(RGNDATAHEADER)+count*sizeof(RECT)),data);
    if(!region)error=GetLastError();
done:
    if(data)HeapFree(GetProcessHeap(),0,data);
    if(!region)SetLastError(error);
    return region;
}
static HRESULT open_device(pet_vk *v,ID3D11Device **device,ID3D11DeviceContext **context){
    IDXGIDevice *dxgi=NULL;
    v->dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!v->dcomp)v->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!v->dx||!v->dcomp){
        pet_render_failure(v->diag,PET_GPU_STAGE_LOAD,GetLastError());return E_FAIL;
    }
    D3DCreate create=(D3DCreate)(void *)GetProcAddress(v->dx,"D3D11CreateDevice");
    CompCreate comp=(CompCreate)(void *)GetProcAddress(v->dcomp,"DCompositionCreateDevice");
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    if(!create||!comp){pet_render_failure(v->diag,PET_GPU_STAGE_LOAD,ERROR_PROC_NOT_FOUND);return E_FAIL;}
    HRESULT hr=create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,device,NULL,context);
    if(FAILED(hr)||!*device||!*context){pet_render_failure(v->diag,PET_GPU_STAGE_D3D,(uint32_t)hr);return FAILED(hr)?hr:E_FAIL;}
    hr=(*device)->lpVtbl->QueryInterface(*device,&dxgi_iid,(void **)&dxgi);
    if(FAILED(hr)||!dxgi){pet_render_failure(v->diag,PET_GPU_STAGE_DXGI,(uint32_t)hr);return FAILED(hr)?hr:E_FAIL;}
    hr=comp(dxgi,&comp_iid,(void **)&v->comp);
    dxgi->lpVtbl->Release(dxgi);
    if(FAILED(hr)||!v->comp){pet_render_failure(v->diag,PET_GPU_STAGE_DCOMP,(uint32_t)hr);return FAILED(hr)?hr:E_FAIL;}
    return S_OK;
}
pet_vk *pet_vk_open(HWND window,unsigned width,unsigned height,pet_render_mailbox *mailbox,HANDLE wake,pet_render_diag *diag){
    if(!window||!width||!height||width>PET_FRAME_WIDTH*2u||height>PET_FRAME_HEIGHT*2u||
       GetSystemMetrics(SM_REMOTESESSION)){
        pet_render_failure(diag,PET_GPU_STAGE_REMOTE,ERROR_NOT_SUPPORTED);return NULL;
    }
    pet_vk *v=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*v));
    if(!v){pet_render_failure(diag,PET_GPU_STAGE_ALLOC,ERROR_NOT_ENOUGH_MEMORY);return NULL;}
    v->diag=diag;v->window=window;v->width=width;v->height=height;
    v->shape_bytes=pulse_hit_mask_bytes((size_t)width*height);
    v->shape_storage=HeapAlloc(GetProcessHeap(),0,3u*v->shape_bytes);
    if(!v->shape_storage){pet_render_failure(diag,PET_GPU_STAGE_ALLOC,ERROR_NOT_ENOUGH_MEMORY);HeapFree(GetProcessHeap(),0,v);return NULL;}
    v->queued_shape=v->shape_storage;
    v->pending_shape=v->queued_shape+v->shape_bytes;
    v->applied_shape=v->pending_shape+v->shape_bytes;
    if(mailbox&&wake&&mailbox->magic==PET_RENDER_MAGIC&&
       pet_render_read(&mailbox->state)!=PET_RENDER_FAILED&&
       (pet_render_read(&mailbox->cancel)==PET_RENDER_RECYCLE||
        (!pet_render_read(&mailbox->cancel)&&mailbox->width==width&&mailbox->height==height))){
        /* Wait for the negotiated presentation mode before loading D3D.
           The lightweight path never creates a per-pet rendering device. */
        v->mailbox=mailbox;v->wake=wake;v->submitted_at=GetTickCount64();SetEvent(wake);
        return v;
    }
    if(mailbox&&wake&&mailbox->magic==PET_RENDER_MAGIC){
        LONG64 failure=InterlockedCompareExchange64(&mailbox->failure,0,0);
        if(failure)pet_render_failure(diag,(unsigned)((uint64_t)failure>>32),(uint32_t)failure);
        InterlockedExchange(&mailbox->cancel,1);SetEvent(wake);
        HANDLE unused=(HANDLE)(uintptr_t)InterlockedExchange64(&mailbox->texture,0);
        if(unused)CloseHandle(unused);
    }
    ID3D11Device *device=NULL;ID3D11DeviceContext *context=NULL;
    v->uploaded_cell=HeapAlloc(GetProcessHeap(),0,PET_FRAME_BYTES);
    if(!v->uploaded_cell){pet_render_failure(diag,PET_GPU_STAGE_ALLOC,ERROR_NOT_ENOUGH_MEMORY);goto failed;}
    if(open_device(v,&device,&context)!=S_OK)goto failed;
    VkResult result=pulse_vk_session_device_open(&v->group,device);
    if(result!=VK_SUCCESS){pet_render_failure(diag,PET_GPU_STAGE_LOCAL_DEVICE,(uint32_t)result);goto failed;}
    result=pulse_vk_scene_open(&v->scene,&v->group,v->comp,window,width,height,
        PET_FRAME_WIDTH,PET_FRAME_HEIGHT,1,pulse_lens_spv,sizeof(pulse_lens_spv));
    if(result!=VK_SUCCESS){pet_render_failure(diag,PET_GPU_STAGE_LOCAL_SCENE,(uint32_t)result);goto failed;}
    context->lpVtbl->Release(context);device->lpVtbl->Release(device);return v;
failed:
    if(context)context->lpVtbl->Release(context);
    if(device)device->lpVtbl->Release(device);
    (void)pet_vk_close(&v);return NULL;
}
/* Compare owned content, not potentially recycled atlas addresses.
 * The most recent accepted cell is either queued, in flight or presented. */
static int same_cell(const pet_vk *v,const uint8_t *atlas,unsigned stride,unsigned sx,unsigned sy,BYTE opacity){
    if(!v->cell_accepted||v->opacity!=opacity)return 0;
    for(unsigned y=0;y<PET_FRAME_HEIGHT;y++)
        if(memcmp(v->cell+(size_t)y*PET_FRAME_WIDTH*4u,
            atlas+((size_t)(sy+y)*stride+sx)*4u,PET_FRAME_WIDTH*4u))return 0;
    return 1;
}
int pet_vk_queue(pet_vk *v,const uint8_t *atlas,unsigned stride,unsigned sx,unsigned sy,
    const uint8_t *bgra,BYTE opacity,BOOL gaze_measure,DWORD gaze_sample_tick){
    /* Caller already validated the complete source grid with frame_scaled. */
    if(!v||v->retiring||!atlas||!bgra||stride<PET_FRAME_WIDTH||sx>stride-PET_FRAME_WIDTH)return 0;
    /* Identical requests need no new region, mailbox request or GPU frame.
     * The caller still updates placement and polls any outstanding work. */
    if(same_cell(v,atlas,stride,sx,sy,opacity))return 1;
    v->cell_accepted=0;
    /* Copy first: a region admission failure must still preserve the
       latest requested frame for the CPU fallback. */
    for(unsigned y=0;y<PET_FRAME_HEIGHT;y++)
        memcpy(v->cell+(size_t)y*PET_FRAME_WIDTH*4u,
            atlas+((size_t)(sy+y)*stride+sx)*4u,PET_FRAME_WIDTH*4u);
    v->has_cell=1;
    pulse_hit_mask_build(v->queued_shape,bgra,(size_t)v->width*v->height,opacity);
    /* Compare with the preceding submitted shape, or the applied shape
     * if no frame is pending. The queued frame may be replaced freely. */
    const uint8_t *previous=v->pending_shape_valid?v->pending_shape:(v->applied_shape_valid?v->applied_shape:NULL);
    HRGN region=NULL;
    if(!previous||memcmp(previous,v->queued_shape,v->shape_bytes)){
        region=hit_region(v->queued_shape,v->width,v->height);
        if(!region){pet_render_failure(v->diag,PET_GPU_STAGE_REGION,GetLastError());return 0;}
    }
    if(v->queued_region)DeleteObject(v->queued_region);
    v->queued_region=region;v->opacity=opacity;v->queued=1;v->cell_accepted=1;
    v->queued_gaze=gaze_measure;v->queued_gaze_tick=gaze_sample_tick;
    return 1;
}
int pet_vk_restore_cpu(const pet_vk *v,uint8_t *bgra,size_t bytes){
    if(!v||!v->has_cell)return 1; /* initial DIB is already complete */
    return pulse_sprite_rgba_to_bgra(v->cell,sizeof(v->cell),PET_FRAME_WIDTH,PET_FRAME_HEIGHT,
        0,0,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,bgra,bytes,v->width,v->height);
}
static int gpu_error(pet_vk *v,unsigned stage,uint32_t code){
    pet_render_failure(v->diag,stage,code);return -1;
}
/* A NULL pending HRGN is intentional only for an exactly equal shape.
 * The OS owns a successfully installed HRGN; masks remain caller-owned. */
static void submit_shape(pet_vk *v){
    uint8_t *old=v->pending_shape;v->pending_shape=v->queued_shape;v->queued_shape=old;
    v->pending_shape_valid=TRUE;
    v->pending_gaze=v->queued_gaze;v->pending_gaze_tick=v->queued_gaze_tick;v->queued_gaze=FALSE;
    v->pending_region=v->queued_region;v->queued_region=NULL;v->queued=0;
}
static int present_shape(pet_vk *v){
    if(!v->pending_shape_valid)return gpu_error(v,PET_GPU_STAGE_REGION,ERROR_INVALID_DATA);
    if(v->pending_region){
        if(!SetWindowRgn(v->window,v->pending_region,TRUE))
            return gpu_error(v,PET_GPU_STAGE_REGION,GetLastError());
        v->pending_region=NULL;
    }else if(!v->applied_shape_valid||memcmp(v->applied_shape,v->pending_shape,v->shape_bytes))
        return gpu_error(v,PET_GPU_STAGE_REGION,ERROR_INVALID_DATA);
    uint8_t *old=v->applied_shape;v->applied_shape=v->pending_shape;v->pending_shape=old;
    v->applied_shape_valid=TRUE;v->pending_shape_valid=FALSE;
    pet_render_gaze_latency_note(v->diag,v->pending_gaze,v->pending_gaze_tick);
    v->pending_gaze=FALSE;
    return 0;
}
static int peer_tick(pet_vk *v){
    pet_render_mailbox *m=v->mailbox;
    LONG state=pet_render_read(&m->state),cancel=pet_render_read(&m->cancel);
    if(!v->peer_bound&&(cancel==PET_RENDER_RECYCLE||cancel==PET_RENDER_DOWNGRADE)&&state!=PET_RENDER_FAILED){
        if(state==PET_RENDER_PAUSED&&pet_render_resume(m,v->width,v->height)){
            SetEvent(v->wake);state=PET_RENDER_WAIT;
        }
        return GetTickCount64()-v->submitted_at>=3000u?gpu_error(v,PET_GPU_STAGE_WAIT,WAIT_TIMEOUT):0;
    }
    if(state==PET_RENDER_FAILED||pet_render_read(&m->cancel)){
        uint64_t failure=(uint64_t)InterlockedCompareExchange64(&m->failure,0,0);
        return gpu_error(v,failure?(unsigned)(failure>>32):PET_GPU_STAGE_ADMISSION,(uint32_t)failure);
    }
    if(!v->peer_bound){
        if(state!=PET_RENDER_IDLE)return GetTickCount64()-v->submitted_at>=3000u?gpu_error(v,PET_GPU_STAGE_WAIT,WAIT_TIMEOUT):0;
        HANDLE shared=(HANDLE)(uintptr_t)InterlockedExchange64(&m->texture,0);
        if(!shared)return gpu_error(v,PET_GPU_STAGE_HANDLE,ERROR_INVALID_HANDLE);
        HRESULT hr=E_INVALIDARG;
        if(m->present_mode==PET_RENDER_COMPOSITION){
            unsigned stage=PET_GPU_STAGE_LIGHT_DEVICE;
            v->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
            hr=v->dcomp?pulse_comp_create_light(v->dcomp,&v->comp):HRESULT_FROM_WIN32(GetLastError());
            if(hr==S_OK){stage=PET_GPU_STAGE_LIGHT_TARGET;hr=pulse_comp_attach_result(&v->peer_present,v->comp,v->window);}
            if(hr==S_OK){stage=PET_GPU_STAGE_LIGHT_BIND;hr=pulse_comp_bind_shared(&v->peer_present,shared);}
            if(hr==S_OK)v->light=1;
            else{
                /* Keep the original queued frame. Ask this same broker
                   for its established D3D texture transport, once. */
                pet_render_failure(v->diag,stage,(uint32_t)hr);
                pulse_comp_detach(&v->peer_present);
                if(v->comp){v->comp->lpVtbl->Release(v->comp);v->comp=NULL;}
                if(v->dcomp){FreeLibrary(v->dcomp);v->dcomp=NULL;}
                CloseHandle(shared);
                InterlockedExchange(&m->cancel,PET_RENDER_DOWNGRADE);
                SetEvent(v->wake);v->submitted_at=GetTickCount64();
                return 0;
            }
        }else if(m->present_mode==PET_RENDER_TEXTURE){
            hr=open_device(v,&v->peer_device,&v->peer_ctx);
            if(hr==S_OK)hr=pulse_comp_attach_result(&v->peer_present,v->comp,v->window);
            if(hr==S_OK)hr=pulse_dx_peer_open(&v->peer,v->peer_device,shared,m->adapter,v->width,v->height);
        }
        CloseHandle(shared);if(hr!=S_OK)return gpu_error(v,PET_GPU_STAGE_IMPORT,(uint32_t)hr);
        v->peer_bound=1;
    }
    int completed=0;
    if(v->peer_pending){
        if(state!=PET_RENDER_FRAME)return GetTickCount64()-v->submitted_at>=(v->presented?500u:1500u)?gpu_error(v,PET_GPU_STAGE_FRAME_WAIT,WAIT_TIMEOUT):0;
        if(!v->light){
        ID3D11Texture2D *image=NULL;
        HRESULT hr=pulse_dx_peer_acquire(&v->peer,&image);
        if(hr==WAIT_TIMEOUT)return GetTickCount64()-v->submitted_at>=(v->presented?500u:1500u)?gpu_error(v,PET_GPU_STAGE_ACQUIRE,(uint32_t)hr):0;
        if(hr!=S_OK||!image)return gpu_error(v,PET_GPU_STAGE_ACQUIRE,(uint32_t)hr);
        int drawn=pulse_comp_present(&v->peer_present,v->peer_device,v->peer_ctx,image,v->width,v->height);
        hr=pulse_dx_peer_release(&v->peer,v->peer_ctx);
        if(hr!=S_OK)return gpu_error(v,PET_GPU_STAGE_RELEASE,(uint32_t)hr);
        if(!drawn)return gpu_error(v,PET_GPU_STAGE_PRESENT,0);
        }
        InterlockedCompareExchange(&m->state,PET_RENDER_ACK,PET_RENDER_FRAME);SetEvent(v->wake);
        if(present_shape(v)<0)return -1;
        v->peer_pending=0;v->presented=1;completed=1;
        state=pet_render_read(&m->state);
    }
    if(v->queued&&state==PET_RENDER_IDLE){
        memcpy(m->rgba,v->cell,sizeof(v->cell));m->opacity=v->opacity;
        if(InterlockedCompareExchange(&m->state,PET_RENDER_REQUEST,PET_RENDER_IDLE)!=PET_RENDER_IDLE)return gpu_error(v,PET_GPU_STAGE_QUEUE,ERROR_BUSY);
        SetEvent(v->wake);v->submitted_at=GetTickCount64();
        submit_shape(v);v->peer_pending=1;
    }else if(v->queued&&!completed&&GetTickCount64()-v->submitted_at>=(v->presented?500u:1500u))return gpu_error(v,PET_GPU_STAGE_QUEUE,WAIT_TIMEOUT);
    return completed;
}
int pet_vk_tick(pet_vk *v){
    if(!v||v->retiring)return -1;
    if(v->mailbox)return peer_tick(v);
    int completed=0;
    if(v->scene.phase){
        VkResult r=pulse_vk_scene_poll(&v->scene);
        if(r==VK_NOT_READY)return GetTickCount64()-v->submitted_at>=(v->presented?500u:1500u)?gpu_error(v,PET_GPU_STAGE_LOCAL_FRAME,WAIT_TIMEOUT):0;
        if(r!=VK_SUCCESS)return gpu_error(v,PET_GPU_STAGE_LOCAL_FRAME,(uint32_t)r);
        if(present_shape(v)<0)return -1;
        v->presented=1;
        completed=1;
    }
    if(v->queued){
        PulseBatchRegion region={0,0,PET_FRAME_WIDTH,PET_FRAME_HEIGHT};
        VkResult r=VK_SUCCESS;
        /* Compare owned bytes, not asset addresses that may be recycled. */
        if(!v->cached||memcmp(v->uploaded_cell,v->cell,sizeof(v->cell))){
            r=pulse_vk_scene_upload(&v->scene,region,v->cell,sizeof(v->cell),
                PET_FRAME_WIDTH,PET_FRAME_HEIGHT,0,0);
            if(r!=VK_SUCCESS)return gpu_error(v,PET_GPU_STAGE_LOCAL_FRAME,(uint32_t)r);
            memcpy(v->uploaded_cell,v->cell,sizeof(v->cell));v->cached=1;
        }
        PulseBatchItem item={.w=(int32_t)v->width,.h=(int32_t)v->height,
            .clip_right=(int32_t)v->width,.clip_bottom=(int32_t)v->height,
            .uw=PET_FRAME_WIDTH,.vh=PET_FRAME_HEIGHT,.color=((uint32_t)v->opacity<<24)|0xffffffu,
            .kind=PULSE_BATCH_SPRITE};
        r=pulse_vk_scene_submit(&v->scene,&item,1,0);
        if(r!=VK_SUCCESS)return gpu_error(v,PET_GPU_STAGE_LOCAL_FRAME,(uint32_t)r);
        v->submitted_at=GetTickCount64();
        submit_shape(v);
    }
    return completed;
}
int pet_vk_is_shared(const pet_vk *v){return v&&v->mailbox!=NULL;}
unsigned pet_vk_render_mode(const pet_vk *v){return v&&v->light?PET_RENDER_SHARED_LIGHT:(pet_vk_is_shared(v)?PET_RENDER_SHARED:PET_RENDER_LOCAL);}
int pet_vk_copy_cell(const pet_vk *v,uint8_t *cell,size_t bytes){
    if(!v||!v->has_cell||!cell||bytes<sizeof(v->cell))return 0;
    memcpy(cell,v->cell,sizeof(v->cell));return 1;
}
int pet_vk_busy(const pet_vk *v){return v&&(v->scene.phase||v->queued||v->peer_pending);}
DWORD pet_vk_poll_ms(const pet_vk *v,unsigned population){
    const BOOL stable=v&&v->presented&&v->light;
    const BOOL notified=stable&&v->mailbox&&pet_render_read(&v->mailbox->notify_ready)==1;
    return pet_render_completion_poll_ms(stable,notified,population);
}
static void retire(pet_vk *v,BOOL recycle){
    if(!v||v->retiring)return;
    v->retiring=1;
    if(v->mailbox){
        /* Release an offered frame without drawing on cooperative cancel.
           A frame still in flight stays owned by the broker until exit. */
        if(v->peer.owner&&pet_render_read(&v->mailbox->state)==PET_RENDER_FRAME){
            ID3D11Texture2D *image=NULL;
            if(pulse_dx_peer_acquire(&v->peer,&image)==S_OK&&pulse_dx_peer_release(&v->peer,v->peer_ctx)==S_OK)
                InterlockedCompareExchange(&v->mailbox->state,PET_RENDER_ACK,PET_RENDER_FRAME);
        }
        pulse_comp_detach(&v->peer_present);
        HANDLE unused=(HANDLE)(uintptr_t)InterlockedExchange64(&v->mailbox->texture,0);
        if(unused)CloseHandle(unused);
        InterlockedExchange(&v->mailbox->cancel,recycle&&v->light&&v->peer_bound?
            PET_RENDER_RECYCLE:PET_RENDER_CANCEL);SetEvent(v->wake);
    }
    pulse_comp_detach(&v->scene.present.presenter);
    if(v->queued_region){DeleteObject(v->queued_region);v->queued_region=NULL;}
    if(v->pending_region){DeleteObject(v->pending_region);v->pending_region=NULL;}
    v->queued=0;
}
void pet_vk_retire(pet_vk *v){retire(v,FALSE);}
void pet_vk_retire_recycle(pet_vk *v){retire(v,TRUE);}
int pet_vk_close(pet_vk **ptr){
    if(!ptr||!*ptr)return 1;
    pet_vk *v=*ptr;
    pet_vk_retire(v);
    if(pulse_vk_scene_close(&v->scene)!=VK_SUCCESS)return 0;
    if(pulse_vk_session_device_close(&v->group)!=VK_SUCCESS)return 0;
    if(pulse_dx_peer_close(&v->peer)!=S_OK)return 0;
    if(v->peer_ctx)v->peer_ctx->lpVtbl->Release(v->peer_ctx);
    if(v->peer_device)v->peer_device->lpVtbl->Release(v->peer_device);
    if(v->comp)v->comp->lpVtbl->Release(v->comp);
    if(v->dcomp)FreeLibrary(v->dcomp);
    if(v->dx)FreeLibrary(v->dx);
    if(v->uploaded_cell)HeapFree(GetProcessHeap(),0,v->uploaded_cell);
    if(v->shape_storage)HeapFree(GetProcessHeap(),0,v->shape_storage);
    HeapFree(GetProcessHeap(),0,v);*ptr=NULL;return 1;
}
