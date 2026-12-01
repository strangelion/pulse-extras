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
pet_vk *pet_vk_open(HWND window,unsigned width,unsigned height){
    if(!window||!width||!height||width>PET_FRAME_WIDTH*2u||height>PET_FRAME_HEIGHT*2u||
       GetSystemMetrics(SM_REMOTESESSION))return NULL;
    pet_vk *v=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*v));
    if(!v)return NULL;
    v->window=window;v->width=width;v->height=height;
    ID3D11Device *device=NULL;
    ID3D11DeviceContext *context=NULL;
    IDXGIDevice *dxgi=NULL;
    v->dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    v->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!v->dx||!v->dcomp)goto failed;
    D3DCreate create=(D3DCreate)(void *)GetProcAddress(v->dx,"D3D11CreateDevice");
    CompCreate comp=(CompCreate)(void *)GetProcAddress(v->dcomp,"DCompositionCreateDevice");
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    if(!create||!comp||FAILED(create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
       NULL,0,D3D11_SDK_VERSION,&device,NULL,&context))||!device||!context)goto failed;
    if(FAILED(device->lpVtbl->QueryInterface(device,&dxgi_iid,(void **)&dxgi))||!dxgi||
       FAILED(comp(dxgi,&comp_iid,(void **)&v->comp))||!v->comp)goto failed;
    if(pulse_vk_session_device_open(&v->group,device)!=VK_SUCCESS||
       pulse_vk_scene_open(&v->scene,&v->group,v->comp,window,width,height,
           PET_FRAME_WIDTH,PET_FRAME_HEIGHT,1,pulse_lens_spv,sizeof(pulse_lens_spv))!=VK_SUCCESS)goto failed;
    dxgi->lpVtbl->Release(dxgi);context->lpVtbl->Release(context);device->lpVtbl->Release(device);
    return v;
failed:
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
    if(!region)return 0;
    if(v->queued_region)DeleteObject(v->queued_region);
    v->queued_region=region;v->opacity=opacity;v->queued=1;
    return 1;
}
int pet_vk_restore_cpu(const pet_vk *v,uint8_t *bgra,size_t bytes){
    if(!v||!v->has_cell)return 1; /* initial DIB is already complete */
    return pulse_sprite_rgba_to_bgra(v->cell,sizeof(v->cell),PET_FRAME_WIDTH,PET_FRAME_HEIGHT,
        0,0,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,bgra,bytes,v->width,v->height);
}
int pet_vk_tick(pet_vk *v){
    if(!v||v->retiring)return -1;
    int completed=0;
    if(v->scene.phase){
        VkResult r=pulse_vk_scene_poll(&v->scene);
        if(r==VK_NOT_READY)return GetTickCount64()-v->submitted_at>=500u?-1:0;
        if(r!=VK_SUCCESS)return -1;
        if(!v->pending_region||!SetWindowRgn(v->window,v->pending_region,TRUE))return -1;
        v->pending_region=NULL;
        completed=1;
    }
    if(v->queued){
        PulseBatchRegion region={0,0,PET_FRAME_WIDTH,PET_FRAME_HEIGHT};
        VkResult r=VK_SUCCESS;
        /* Compare owned bytes, not asset addresses that may be recycled. */
        if(!v->cached||memcmp(v->uploaded_cell,v->cell,sizeof(v->cell))){
            r=pulse_vk_scene_upload(&v->scene,region,v->cell,sizeof(v->cell),
                PET_FRAME_WIDTH,PET_FRAME_HEIGHT,0,0);
            if(r!=VK_SUCCESS)return -1;
            memcpy(v->uploaded_cell,v->cell,sizeof(v->cell));v->cached=1;
        }
        PulseBatchItem item={.w=(int32_t)v->width,.h=(int32_t)v->height,
            .clip_right=(int32_t)v->width,.clip_bottom=(int32_t)v->height,
            .uw=PET_FRAME_WIDTH,.vh=PET_FRAME_HEIGHT,.color=((uint32_t)v->opacity<<24)|0xffffffu,
            .kind=PULSE_BATCH_SPRITE};
        r=pulse_vk_scene_submit(&v->scene,&item,1,0);
        if(r!=VK_SUCCESS)return -1;
        v->submitted_at=GetTickCount64();
        v->pending_region=v->queued_region;v->queued_region=NULL;v->queued=0;
    }
    return completed;
}
int pet_vk_busy(const pet_vk *v){return v&&(v->scene.phase||v->queued);}
void pet_vk_retire(pet_vk *v){
    if(!v||v->retiring)return;
    v->retiring=1;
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
    if(v->comp)v->comp->lpVtbl->Release(v->comp);
    if(v->dcomp)FreeLibrary(v->dcomp);
    if(v->dx)FreeLibrary(v->dx);
    HeapFree(GetProcessHeap(),0,v);*ptr=NULL;return 1;
}
