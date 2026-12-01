#include "pet_vulkan_win32.h"
#include "../render/vulkan/present_win32.h"
#include "pulse_batch_spv.h"
#include "../render/sprite.h"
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
    int peer_pending,presented;
    pet_render_diag *diag;
    HRGN queued_region,pending_region;
    BYTE opacity;
    int queued,retiring,cached,has_cell;
    uint8_t uploaded_cell[PET_FRAME_BYTES];
    ULONGLONG submitted_at;
    uint8_t cell[PET_FRAME_BYTES];
};
static HRGN hit_region(const uint8_t *bgra,unsigned w,unsigned h,BYTE opacity){
    size_t bytes=sizeof(RGNDATAHEADER)+PET_VK_REGION_LIMIT*sizeof(RECT);
    RGNDATA *data=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,bytes);
    if(!data)return NULL;
    RECT *rects=(RECT *)(void *)data->Buffer;
    DWORD count=0;
    RECT bound={(LONG)w,(LONG)h,0,0};
    HRGN region=NULL;
    for(unsigned y=0;y<h;y++){
        unsigned x=0;
        while(x<w){
            while(x<w&&((unsigned)bgra[((size_t)y*w+x)*4u+3]*opacity+127u)/255u==0)++x;
            unsigned left=x;
            while(x<w&&((unsigned)bgra[((size_t)y*w+x)*4u+3]*opacity+127u)/255u!=0)++x;
            if(left==x)break;
            if(count==PET_VK_REGION_LIMIT)goto done;
            rects[count++]=(RECT){(LONG)left,(LONG)y,(LONG)x,(LONG)y+1};
            if((LONG)left<bound.left)bound.left=(LONG)left;
            if((LONG)x>bound.right)bound.right=(LONG)x;
            if((LONG)y<bound.top)bound.top=(LONG)y;
            bound.bottom=(LONG)y+1;
        }
    }
    if(!count){region=CreateRectRgn(0,0,0,0);goto done;}
    data->rdh=(RGNDATAHEADER){sizeof(RGNDATAHEADER),RDH_RECTANGLES,count,(DWORD)(count*sizeof(RECT)),bound};
    region=ExtCreateRegion(NULL,(DWORD)(sizeof(RGNDATAHEADER)+count*sizeof(RECT)),data);
done:
    HeapFree(GetProcessHeap(),0,data);
    return region;
}
pet_vk *pet_vk_open(HWND window,unsigned width,unsigned height,pet_render_mailbox *mailbox,HANDLE wake,pet_render_diag *diag){
    if(!window||!width||!height||width>PET_FRAME_WIDTH*2u||height>PET_FRAME_HEIGHT*2u||
       GetSystemMetrics(SM_REMOTESESSION)){
        pet_render_failure(diag,PET_GPU_STAGE_REMOTE,ERROR_NOT_SUPPORTED);return NULL;
    }
    pet_vk *v=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*v));
    if(!v){pet_render_failure(diag,PET_GPU_STAGE_ALLOC,ERROR_NOT_ENOUGH_MEMORY);return NULL;}
    v->diag=diag;
    v->window=window;v->width=width;v->height=height;
    ID3D11Device *device=NULL;
    ID3D11DeviceContext *context=NULL;
    IDXGIDevice *dxgi=NULL;
    v->dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    v->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!v->dx||!v->dcomp){pet_render_failure(diag,PET_GPU_STAGE_LOAD,GetLastError());goto failed;}
    D3DCreate create=(D3DCreate)(void *)GetProcAddress(v->dx,"D3D11CreateDevice");
    CompCreate comp=(CompCreate)(void *)GetProcAddress(v->dcomp,"DCompositionCreateDevice");
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    if(!create||!comp){pet_render_failure(diag,PET_GPU_STAGE_LOAD,ERROR_PROC_NOT_FOUND);goto failed;}
    HRESULT hr=create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,&device,NULL,&context);
    if(FAILED(hr)||!device||!context){pet_render_failure(diag,PET_GPU_STAGE_D3D,(uint32_t)hr);goto failed;}
    hr=device->lpVtbl->QueryInterface(device,&dxgi_iid,(void **)&dxgi);
    if(FAILED(hr)||!dxgi){pet_render_failure(diag,PET_GPU_STAGE_DXGI,(uint32_t)hr);goto failed;}
    hr=comp(dxgi,&comp_iid,(void **)&v->comp);
    if(FAILED(hr)||!v->comp){pet_render_failure(diag,PET_GPU_STAGE_DCOMP,(uint32_t)hr);goto failed;}
    if(mailbox&&wake&&mailbox->magic==PET_RENDER_MAGIC&&mailbox->width==width&&mailbox->height==height&&
       !pet_render_read(&mailbox->cancel)&&pet_render_read(&mailbox->state)!=PET_RENDER_FAILED){
        hr=pulse_comp_attach_result(&v->peer_present,v->comp,window);
        if(hr!=S_OK){pet_render_failure(diag,PET_GPU_STAGE_ATTACH,(uint32_t)hr);goto failed;}
        v->mailbox=mailbox;v->wake=wake;v->peer_device=device;v->peer_ctx=context;
        device=NULL;context=NULL;v->submitted_at=GetTickCount64();SetEvent(wake);
    }else{
        if(mailbox&&wake){
            LONG64 failure=InterlockedCompareExchange64(&mailbox->failure,0,0);
            if(failure)pet_render_failure(diag,(unsigned)((uint64_t)failure>>32),(uint32_t)failure);
            InterlockedExchange(&mailbox->cancel,1);SetEvent(wake);
        }
        VkResult result=pulse_vk_session_device_open(&v->group,device);
        if(result!=VK_SUCCESS){pet_render_failure(diag,PET_GPU_STAGE_LOCAL_DEVICE,(uint32_t)result);goto failed;}
        result=pulse_vk_scene_open(&v->scene,&v->group,v->comp,window,width,height,
            PET_FRAME_WIDTH,PET_FRAME_HEIGHT,1,pulse_lens_spv,sizeof(pulse_lens_spv));
        if(result!=VK_SUCCESS){pet_render_failure(diag,PET_GPU_STAGE_LOCAL_SCENE,(uint32_t)result);goto failed;}
    }
    dxgi->lpVtbl->Release(dxgi);if(context)context->lpVtbl->Release(context);if(device)device->lpVtbl->Release(device);
    return v;
failed:
    if(mailbox&&wake&&mailbox->magic==PET_RENDER_MAGIC){
        InterlockedExchange(&mailbox->cancel,1);SetEvent(wake);
        HANDLE unused=(HANDLE)(uintptr_t)InterlockedExchange64(&mailbox->texture,0);
        if(unused)CloseHandle(unused);
    }
    if(dxgi)dxgi->lpVtbl->Release(dxgi);
    if(context)context->lpVtbl->Release(context);
    if(device)device->lpVtbl->Release(device);
    (void)pet_vk_close(&v);
    return NULL;
}
int pet_vk_queue(pet_vk *v,const uint8_t *atlas,unsigned stride,unsigned sx,unsigned sy,
    const uint8_t *bgra,BYTE opacity){
    /* Caller already validated the complete source grid with frame_scaled. */
    if(!v||v->retiring||!atlas||!bgra||stride<PET_FRAME_WIDTH||sx>stride-PET_FRAME_WIDTH)return 0;
    /* Copy first: a region admission failure must still preserve the
       latest requested frame for the CPU fallback. */
    for(unsigned y=0;y<PET_FRAME_HEIGHT;y++)
        memcpy(v->cell+(size_t)y*PET_FRAME_WIDTH*4u,
            atlas+((size_t)(sy+y)*stride+sx)*4u,PET_FRAME_WIDTH*4u);
    v->has_cell=1;
    HRGN region=hit_region(bgra,v->width,v->height,opacity);
    if(!region){pet_render_failure(v->diag,PET_GPU_STAGE_REGION,GetLastError());return 0;}
    if(v->queued_region)DeleteObject(v->queued_region);
    v->queued_region=region;v->opacity=opacity;v->queued=1;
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
static int peer_tick(pet_vk *v){
    pet_render_mailbox *m=v->mailbox;
    LONG state=pet_render_read(&m->state);
    if(state==PET_RENDER_FAILED||pet_render_read(&m->cancel)){
        uint64_t failure=(uint64_t)InterlockedCompareExchange64(&m->failure,0,0);
        return gpu_error(v,failure?(unsigned)(failure>>32):PET_GPU_STAGE_ADMISSION,(uint32_t)failure);
    }
    if(!v->peer.owner){
        if(state!=PET_RENDER_IDLE)return GetTickCount64()-v->submitted_at>=3000u?gpu_error(v,PET_GPU_STAGE_WAIT,WAIT_TIMEOUT):0;
        HANDLE shared=(HANDLE)(uintptr_t)InterlockedExchange64(&m->texture,0);
        if(!shared)return gpu_error(v,PET_GPU_STAGE_HANDLE,ERROR_INVALID_HANDLE);
        HRESULT hr=pulse_dx_peer_open(&v->peer,v->peer_device,shared,m->adapter,v->width,v->height);
        CloseHandle(shared);if(hr!=S_OK)return gpu_error(v,PET_GPU_STAGE_IMPORT,(uint32_t)hr);
    }
    int completed=0;
    if(v->peer_pending){
        if(state!=PET_RENDER_FRAME)return GetTickCount64()-v->submitted_at>=(v->presented?500u:1500u)?gpu_error(v,PET_GPU_STAGE_FRAME_WAIT,WAIT_TIMEOUT):0;
        ID3D11Texture2D *image=NULL;
        HRESULT hr=pulse_dx_peer_acquire(&v->peer,&image);
        if(hr==WAIT_TIMEOUT)return GetTickCount64()-v->submitted_at>=(v->presented?500u:1500u)?gpu_error(v,PET_GPU_STAGE_ACQUIRE,(uint32_t)hr):0;
        if(hr!=S_OK||!image)return gpu_error(v,PET_GPU_STAGE_ACQUIRE,(uint32_t)hr);
        int drawn=pulse_comp_present(&v->peer_present,v->peer_device,v->peer_ctx,image,v->width,v->height);
        hr=pulse_dx_peer_release(&v->peer,v->peer_ctx);
        if(hr!=S_OK)return gpu_error(v,PET_GPU_STAGE_RELEASE,(uint32_t)hr);
        InterlockedCompareExchange(&m->state,PET_RENDER_ACK,PET_RENDER_FRAME);SetEvent(v->wake);
        if(!drawn)return gpu_error(v,PET_GPU_STAGE_PRESENT,0);
        if(!v->pending_region||!SetWindowRgn(v->window,v->pending_region,TRUE))return gpu_error(v,PET_GPU_STAGE_REGION,GetLastError());
        v->pending_region=NULL;v->peer_pending=0;v->presented=1;completed=1;
        state=pet_render_read(&m->state);
    }
    if(v->queued&&state==PET_RENDER_IDLE){
        memcpy(m->rgba,v->cell,sizeof(v->cell));m->opacity=v->opacity;
        if(InterlockedCompareExchange(&m->state,PET_RENDER_REQUEST,PET_RENDER_IDLE)!=PET_RENDER_IDLE)return gpu_error(v,PET_GPU_STAGE_QUEUE,ERROR_BUSY);
        SetEvent(v->wake);v->submitted_at=GetTickCount64();
        v->pending_region=v->queued_region;v->queued_region=NULL;v->queued=0;v->peer_pending=1;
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
        if(!v->pending_region||!SetWindowRgn(v->window,v->pending_region,TRUE))return gpu_error(v,PET_GPU_STAGE_REGION,GetLastError());
        v->pending_region=NULL;v->presented=1;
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
        v->pending_region=v->queued_region;v->queued_region=NULL;v->queued=0;
    }
    return completed;
}
int pet_vk_is_shared(const pet_vk *v){return v&&v->mailbox!=NULL;}
int pet_vk_copy_cell(const pet_vk *v,uint8_t *cell,size_t bytes){
    if(!v||!v->has_cell||!cell||bytes<sizeof(v->cell))return 0;
    memcpy(cell,v->cell,sizeof(v->cell));return 1;
}
int pet_vk_busy(const pet_vk *v){return v&&(v->scene.phase||v->queued||v->peer_pending);}
void pet_vk_retire(pet_vk *v){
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
        InterlockedExchange(&v->mailbox->cancel,1);SetEvent(v->wake);
        HANDLE unused=(HANDLE)(uintptr_t)InterlockedExchange64(&v->mailbox->texture,0);
        if(unused)CloseHandle(unused);
        pulse_comp_detach(&v->peer_present);
    }
    pulse_comp_detach(&v->scene.present.presenter);
    if(v->queued_region){DeleteObject(v->queued_region);v->queued_region=NULL;}
    if(v->pending_region){DeleteObject(v->pending_region);v->pending_region=NULL;}
    v->queued=0;
}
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
    HeapFree(GetProcessHeap(),0,v);*ptr=NULL;return 1;
}
