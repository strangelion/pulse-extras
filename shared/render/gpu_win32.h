/* Explicit owner-thread hardware rendering. A reference-counted device
 * group can serve multiple HWNDs; each retains its own composition target,
 * texture and capture state. No process-global pool or cross-thread context. */
#ifndef PULSE_SHELF_GPU_WIN32_H
#define PULSE_SHELF_GPU_WIN32_H
#include "composition_win32.h"
#include "d2d_win32.h"
#include "policy.h"
#include "liquid_win32.h"
#include "timing_win32.h"
typedef HRESULT (WINAPI *ShelfD3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,
    const D3D_FEATURE_LEVEL *,UINT,UINT,ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef HRESULT (WINAPI *ShelfCompCreate)(IDXGIDevice *,REFIID,void **);
typedef struct {
    ID3D11Texture2D *texture;
    UINT width,height;
    ULONGLONG retired_at;
} PulseGpuIdle;
typedef struct {
    HMODULE d3d,dcomp;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    DWORD thread;
    uint32_t refs,used,mip_supported;
    D3D_FEATURE_LEVEL feature_level;
    uint32_t is_warp;
    void *active; /* one immediate-context paint lease */
    PulseGpuIdle idle[PULSE_GPU_IDLE_SLOTS];
    uint32_t idle_bytes;
    uint64_t idle_hits,idle_evictions;
} PulseGpuPool;
static inline void pulse_gpu_idle_evict(PulseGpuPool *p,unsigned i){
    PulseGpuIdle *e=&p->idle[i];
    if(!e->texture)return;
    p->idle_bytes-=e->width*e->height*4u;
    e->texture->lpVtbl->Release(e->texture);
    *e=(PulseGpuIdle){0};
    pulse_render_inc(&p->idle_evictions);
}
static inline void pulse_gpu_idle_trim(PulseGpuPool *p,ULONGLONG now){
    for(unsigned i=0;i<PULSE_GPU_IDLE_SLOTS;i++)
        if(p->idle[i].texture&&(now-p->idle[i].retired_at>=PULSE_GPU_IDLE_MS||
           FAILED(p->device->lpVtbl->GetDeviceRemovedReason(p->device))))pulse_gpu_idle_evict(p,i);
}
static inline int pulse_gpu_idle_evict_oldest(PulseGpuPool *p){
    unsigned oldest=PULSE_GPU_IDLE_SLOTS;
    for(unsigned i=0;i<PULSE_GPU_IDLE_SLOTS;i++)if(p->idle[i].texture&&
       (oldest==PULSE_GPU_IDLE_SLOTS||p->idle[i].retired_at<p->idle[oldest].retired_at))oldest=i;
    if(oldest==PULSE_GPU_IDLE_SLOTS)return 0;
    pulse_gpu_idle_evict(p,oldest);return 1;
}
static inline ID3D11Texture2D *pulse_gpu_idle_take(PulseGpuPool *p,UINT w,UINT h){
    pulse_gpu_idle_trim(p,GetTickCount64());
    for(unsigned i=0;i<PULSE_GPU_IDLE_SLOTS;i++){
        PulseGpuIdle *e=&p->idle[i];
        if(e->texture&&e->width==w&&e->height==h){
            ID3D11Texture2D *texture=e->texture;
            p->idle_bytes-=w*h*4u;*e=(PulseGpuIdle){0};
            pulse_render_inc(&p->idle_hits);return texture;
        }
    }
    return NULL;
}
/* Takes ownership only on success. Source textures from a desktop lens,
 * failed frame or other sensitive producer must never be offered. Clear
 * every pixel before retirement; commands stay on the same GPU context. */
static inline int pulse_gpu_idle_put(PulseGpuPool *p,ID3D11Texture2D *texture,UINT w,UINT h){
    if(!texture||!p->device||!p->context||p->refs<2||!w||!h||
       (uint64_t)w*h>PULSE_RENDER_GPU_PIXELS||
       FAILED(p->device->lpVtbl->GetDeviceRemovedReason(p->device)))return 0;
    uint32_t bytes=w*h*4u;
    pulse_gpu_idle_trim(p,GetTickCount64());
    while(!pulse_render_idle_fits(p->used,p->idle_bytes,bytes)){
        if(!pulse_gpu_idle_evict_oldest(p))return 0;
    }
    unsigned slot=PULSE_GPU_IDLE_SLOTS;
    for(unsigned i=0;i<PULSE_GPU_IDLE_SLOTS;i++)if(!p->idle[i].texture){slot=i;break;}
    if(slot==PULSE_GPU_IDLE_SLOTS){
        if(!pulse_gpu_idle_evict_oldest(p))return 0;
        for(unsigned i=0;i<PULSE_GPU_IDLE_SLOTS;i++)if(!p->idle[i].texture){slot=i;break;}
    }
    if(slot==PULSE_GPU_IDLE_SLOTS)return 0;
    ID3D11RenderTargetView *view=NULL;
    if(FAILED(p->device->lpVtbl->CreateRenderTargetView(p->device,(ID3D11Resource *)texture,NULL,&view)))return 0;
    const FLOAT clear[4]={0,0,0,0};
    p->context->lpVtbl->ClearRenderTargetView(p->context,view,clear);
    view->lpVtbl->Release(view);
    p->idle[slot]=(PulseGpuIdle){texture,w,h,GetTickCount64()};
    p->idle_bytes+=bytes;return 1;
}
static inline void pulse_gpu_pool_release(PulseGpuPool *p){
    if(!p)return;
    if(p->thread!=GetCurrentThreadId()||!p->refs)return;
    if(--p->refs)return;
    for(unsigned i=0;i<PULSE_GPU_IDLE_SLOTS;i++)pulse_gpu_idle_evict(p,i);
    if(p->context){p->context->lpVtbl->ClearState(p->context);p->context->lpVtbl->Release(p->context);}
    if(p->device)p->device->lpVtbl->Release(p->device);
    if(p->dcomp)FreeLibrary(p->dcomp);
    if(p->d3d)FreeLibrary(p->d3d);
    HeapFree(GetProcessHeap(),0,p);
}
static inline PulseGpuPool *pulse_gpu_pool_retain(PulseGpuPool *p){
    if(!p||p->thread!=GetCurrentThreadId()||!p->refs||p->refs>=128||
       FAILED(p->device->lpVtbl->GetDeviceRemovedReason(p->device)))return NULL;
    ++p->refs;return p;
}
static inline HRESULT pulse_gpu_try_d3d(ShelfD3DCreate create,D3D_DRIVER_TYPE driver,
    ID3D11Device **device,D3D_FEATURE_LEVEL *level,ID3D11DeviceContext **context){
    static const D3D_FEATURE_LEVEL levels[]={
        D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,D3D_FEATURE_LEVEL_10_0,D3D_FEATURE_LEVEL_9_3
    };
    HRESULT hr=create(NULL,driver,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels,(UINT)(sizeof(levels)/sizeof(levels[0])),D3D11_SDK_VERSION,device,level,context);
    if(hr==E_INVALIDARG){
        /* Pre-11.1 runtimes reject D3D_FEATURE_LEVEL_11_1 with E_INVALIDARG. */
        hr=create(NULL,driver,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels+1,(UINT)(sizeof(levels)/sizeof(levels[0])-1u),D3D11_SDK_VERSION,device,level,context);
    }
    return hr;
}
static inline PulseGpuPool *pulse_gpu_pool_create(void){
    PulseGpuPool *p=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*p));
    if(!p)return NULL;
    p->refs=1;p->thread=GetCurrentThreadId();
    p->d3d=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    p->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!p->d3d||!p->dcomp)goto failed;
    ShelfD3DCreate create=(ShelfD3DCreate)(void *)GetProcAddress(p->d3d,"D3D11CreateDevice");
    if(!create)goto failed;
    HRESULT hr=pulse_gpu_try_d3d(create,D3D_DRIVER_TYPE_HARDWARE,&p->device,&p->feature_level,&p->context);
    if(FAILED(hr)){
        WCHAR warp_env[2]={0};
        if(GetEnvironmentVariableW(L"PULSE_SHELF_WARP",warp_env,2)==1&&warp_env[0]==L'1'){
            if(p->context){p->context->lpVtbl->Release(p->context);p->context=NULL;}
            if(p->device){p->device->lpVtbl->Release(p->device);p->device=NULL;}
            hr=pulse_gpu_try_d3d(create,D3D_DRIVER_TYPE_WARP,&p->device,&p->feature_level,&p->context);
            if(SUCCEEDED(hr))p->is_warp=1;
        }
    }
    if(FAILED(hr)||!p->device||!p->context)goto failed;
    UINT support=0;
    if(SUCCEEDED(p->device->lpVtbl->CheckFormatSupport(p->device,DXGI_FORMAT_B8G8R8A8_UNORM,&support)))
        p->mip_supported=(support&D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)!=0;
    return p;
failed:
    pulse_gpu_pool_release(p);return NULL;
}
typedef struct {
    PulseGpuPool *pool;
    ID3D11Device *device; /* borrowed from pool */
    ID3D11DeviceContext *context;
    PulseCompDevice *composition;
    PulseCompPresenter presenter;
    ID3D11Texture2D *texture,*mips;
    ID3D11ShaderResourceView *mip_view;
    PulseD2D vector;
    PulseLiquid liquid;
    UINT width,height,scale,mip_supported,reserved;
    uint64_t texture_allocations,texture_reuses,surface_allocations,presentations;
    uint32_t private_texture,quality_seen,interval_ms;
    PulseFrameBudget budget,gpu_budget;
    PulseGpuTiming timing;
    uint32_t timing_epoch;
    uint64_t last_frame_ms;
    uint32_t timing_cold;
} ShelfGpu;
static inline void shelf_gpu_release(ShelfGpu *g) {
    int failed=g->presenter.failed||g->vector.failed;
    if(g->timing.active)pulse_gpu_timing_finish(&g->timing,g->context,0);
    pulse_gpu_timing_dispose(&g->timing);
    pulse_comp_detach(&g->presenter);
    pulse_liquid_dispose(&g->liquid);
    pulse_d2d_dispose(&g->vector);
    if(g->mip_view)g->mip_view->lpVtbl->Release(g->mip_view);
    if(g->mips)g->mips->lpVtbl->Release(g->mips);
    if(g->texture){
        /* Release the active reservation before admitting an idle texture.
         * Never park a failed, in-flight or desktop-derived frame. */
        int parked=0;
        if(g->pool&&!g->pool->active&&!g->private_texture&&g->presentations&&!failed&&g->reserved<=g->pool->used){
            g->pool->used-=g->reserved;g->reserved=0;
            parked=pulse_gpu_idle_put(g->pool,g->texture,g->width,g->height);
        }
        if(!parked)g->texture->lpVtbl->Release(g->texture);
    }
    if(g->composition)g->composition->lpVtbl->Release(g->composition);
    if(g->pool){
        if(g->pool->active==g)g->pool->active=NULL;
        if(g->reserved<=g->pool->used)g->pool->used-=g->reserved;
        pulse_gpu_pool_release(g->pool);
    }
    HeapFree(GetProcessHeap(),0,g);
}
static inline ShelfGpu *pulse_gpu_create(HWND w,PulseGpuPool *shared) {
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    ShelfGpu *g=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*g));
    if(!g)return NULL;
    g->pool=shared?pulse_gpu_pool_retain(shared):pulse_gpu_pool_create();
    if(!g->pool||g->pool->active)goto failed;
    g->device=g->pool->device;g->context=g->pool->context;g->mip_supported=g->pool->mip_supported;
    ShelfCompCreate composition=(ShelfCompCreate)(void *)GetProcAddress(g->pool->dcomp,"DCompositionCreateDevice");
    if(!composition)goto failed;
    IDXGIDevice *dxgi=NULL;
    if(FAILED(g->device->lpVtbl->QueryInterface(g->device,&dxgi_iid,(void **)&dxgi)))goto failed;
    HRESULT hr=composition(dxgi,&comp_iid,(void **)&g->composition);
    dxgi->lpVtbl->Release(dxgi);
    if(FAILED(hr)||!pulse_comp_attach(&g->presenter,g->composition,w))goto failed;
    return g;
failed:
    shelf_gpu_release(g);return NULL;
}
static inline ShelfGpu *shelf_gpu_create(HWND w){return pulse_gpu_create(w,NULL);}
static inline int pulse_gpu_begin_optics(ShelfGpu *g,int w,int h,int roundness,BYTE alpha,int font_height,uint32_t quality,PulseLensOptions optics) {
    if(!g->pool||g->pool->thread!=GetCurrentThreadId()||g->pool->active||g->presenter.failed||w<=0||h<=0||
       FAILED(g->device->lpVtbl->GetDeviceRemovedReason(g->device)))return 0;
    uint64_t now=GetTickCount64(),gpu_us=0;
    if(g->quality_seen!=quality+1u||(g->last_frame_ms&&now-g->last_frame_ms>2000u)){
        g->quality_seen=quality+1u;
        ++g->timing_epoch;
        pulse_render_budget_reset(&g->budget);pulse_render_budget_reset(&g->gpu_budget);
    }
    g->last_frame_ms=now;
    if(pulse_gpu_timing_poll(&g->timing,g->context,g->timing_epoch,now,&gpu_us))
        pulse_render_budget_note(&g->gpu_budget,gpu_us,g->interval_ms?g->interval_ms:16u);
    int lens=pulse_liquid_enabled(g->presenter.window);
    UINT q=lens?1u:pulse_render_budget_samples(g->gpu_budget,pulse_render_budget_samples(g->budget,
        pulse_render_gpu_samples((uint32_t)w,(uint32_t)h,quality,g->mip_supported)));
    if(!q)return 0;
    pulse_gpu_idle_trim(g->pool,GetTickCount64());
    PulseRenderCapacity capacity={0};uint32_t bytes=0;
    if(lens)g->private_texture=1; /* permanently exclude this renderer from retirement */
    for(;q;q/=2){
        capacity=pulse_render_gpu_capacity((uint32_t)w*q,(uint32_t)h*q,g->scale==q?g->width:0,g->scale==q?g->height:0);
        bytes=pulse_render_gpu_backing(capacity.width,capacity.height,q,lens);
        if(pulse_render_pool_fits(g->pool->used,g->reserved,bytes,PULSE_GPU_POOL_BUDGET))break;
        /* Drop oversized retained capacity before reducing samples. */
        capacity=pulse_render_gpu_capacity((uint32_t)w*q,(uint32_t)h*q,0,0);
        bytes=pulse_render_gpu_backing(capacity.width,capacity.height,q,lens);
        if(pulse_render_pool_fits(g->pool->used,g->reserved,bytes,PULSE_GPU_POOL_BUDGET))break;
    }
    if(!q||!capacity.width)return 0;
    g->pool->active=g;
    while((uint64_t)g->pool->used-g->reserved+bytes+g->pool->idle_bytes>PULSE_GPU_POOL_BUDGET)
        if(!pulse_gpu_idle_evict_oldest(g->pool))return 0;
    g->pool->used=g->pool->used-g->reserved+bytes;g->reserved=bytes;
    UINT cw=capacity.width,ch=capacity.height;
    g->timing_cold=0;
    if(!g->texture||g->width!=cw||g->height!=ch||g->scale!=q){
        g->timing_cold=1;
        pulse_liquid_bitmap_release(&g->liquid);
        pulse_d2d_release_target(&g->vector);
        if(g->mip_view){g->mip_view->lpVtbl->Release(g->mip_view);g->mip_view=NULL;}
        if(g->mips){g->mips->lpVtbl->Release(g->mips);g->mips=NULL;}
        if(g->texture){g->texture->lpVtbl->Release(g->texture);g->texture=NULL;}
        D3D11_TEXTURE2D_DESC desc={0};
        desc.Width=cw;desc.Height=ch;desc.MipLevels=1;desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
        desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(!g->private_texture)g->texture=pulse_gpu_idle_take(g->pool,cw,ch);
        if(g->texture)pulse_render_inc(&g->texture_reuses);
        else{
            if(FAILED(g->device->lpVtbl->CreateTexture2D(g->device,&desc,NULL,&g->texture)))return 0;
            pulse_render_inc(&g->texture_allocations);
        }
        static const GUID surface_iid={0xcafcb56c,0x6ac3,0x4889,{0xbf,0x47,0x9e,0x23,0xbb,0xd2,0x60,0xec}};
        IDXGISurface *surface=NULL;
        if(FAILED(g->texture->lpVtbl->QueryInterface(g->texture,&surface_iid,(void **)&surface)))return 0;
        int ok=pulse_d2d_gpu_target(&g->vector,surface);
        surface->lpVtbl->Release(surface);
        if(!ok)return 0;
        if(q>1){
            desc.MipLevels=q==4?3:2;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if(FAILED(g->device->lpVtbl->CreateTexture2D(g->device,&desc,NULL,&g->mips))||
               FAILED(g->device->lpVtbl->CreateShaderResourceView(g->device,(ID3D11Resource *)g->mips,NULL,&g->mip_view)))return 0;
        }
        g->width=cw;g->height=ch;g->scale=q;
    }
    if(pulse_render_d3d_supports_timing((uint32_t)g->pool->feature_level))
        (void)pulse_gpu_timing_start(&g->timing,g->device,g->context,g->timing_epoch);
    if(pulse_liquid_enabled(g->presenter.window))
        (void)pulse_liquid_prepare(&g->liquid,g->presenter.window,g->device,g->context,w,h,roundness,quality,optics,
            g->budget.average_us>(g->interval_ms?g->interval_ms:16u)*800u||g->gpu_budget.average_us>(g->interval_ms?g->interval_ms:16u)*800u);
    else if(g->liquid.dup||g->liquid.input)pulse_liquid_capture_release(&g->liquid);
    return pulse_d2d_gpu_begin(&g->vector,w*(int)q,h*(int)q,roundness*(int)q,alpha,font_height*(int)q);
}
static inline int shelf_gpu_begin(ShelfGpu *g,int w,int h,int roundness,BYTE alpha,int font_height,uint32_t quality){
    return pulse_gpu_begin_optics(g,w,h,roundness,alpha,font_height,quality,pulse_render_lens_default());
}
static inline int shelf_gpu_present(ShelfGpu *g,int w,int h) {
    /* GPU begin clears the entire capacity texture to transparent before
     * drawing the logical masked scene. Copy all padding too, so shrinking
     * does not leave old pixels. HWND/region clip the oversized visual. */
    if(!g->pool||g->pool->active!=g||w<=0||h<=0||!g->scale||g->vector.scene_width!=w*(int)g->scale||g->vector.scene_height!=h*(int)g->scale||
       !pulse_d2d_end(&g->vector))return 0;
    UINT cw=g->width/g->scale,ch=g->height/g->scale,mip=g->scale==4?2:g->scale==2?1:0;
    ID3D11Texture2D *source=g->texture;
    if(mip){
        if(!g->mips||!g->mip_view)return 0;
        g->context->lpVtbl->CopySubresourceRegion(g->context,(ID3D11Resource *)g->mips,0,0,0,0,(ID3D11Resource *)source,0,NULL);
        g->context->lpVtbl->GenerateMips(g->context,g->mip_view);
        source=g->mips;
    }
    int replaced=!g->presenter.surface||g->presenter.width!=cw||g->presenter.height!=ch;
    if(!pulse_comp_present_mip(&g->presenter,g->device,g->context,source,cw,ch,mip))return 0;
    pulse_render_inc(&g->presentations);
    if(replaced)pulse_render_inc(&g->surface_allocations);
    pulse_gpu_timing_finish(&g->timing,g->context,!g->timing_cold&&!replaced);
    g->pool->active=NULL;
    return 1;
}
static inline void pulse_gpu_note_frame(ShelfGpu *g,uint64_t us,int warm){
    if(warm)pulse_render_budget_note(&g->budget,us,g->interval_ms?g->interval_ms:16u);
}
static inline uint32_t shelf_gpu_logical_bytes(const ShelfGpu *g) {
    if(!g->scale)return 0;
    uint32_t source=g->width*g->height*4u;
    uint32_t surface=source/(g->scale*g->scale);
    return source+surface+(g->scale>1?source+source/4u+(g->scale==4?source/16u:0):0)+
        (g->liquid.iw*g->liquid.ih+g->liquid.ow*g->liquid.oh)*4u;
}
static inline DWORD shelf_render_window_style(void) {
    WCHAR value[2]={0};
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    return !high&&!GetSystemMetrics(SM_REMOTESESSION)&&
        GetEnvironmentVariableW(L"PULSE_SHELF_GPU",value,2)==1&&value[0]==L'1'
        ?WS_EX_NOREDIRECTIONBITMAP:WS_EX_LAYERED;
}
#endif
