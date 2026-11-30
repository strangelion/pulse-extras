/* Explicit owner-thread hardware rendering. A reference-counted device
 * group can serve multiple HWNDs; each retains its own composition target,
 * texture and capture state. No process-global pool or cross-thread context. */
#ifndef PULSE_SHELF_GPU_WIN32_H
#define PULSE_SHELF_GPU_WIN32_H
#include "composition_win32.h"
#include "d2d_win32.h"
#include "policy.h"
#include "liquid_win32.h"
typedef HRESULT (WINAPI *ShelfD3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,
    const D3D_FEATURE_LEVEL *,UINT,UINT,ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef HRESULT (WINAPI *ShelfCompCreate)(IDXGIDevice *,REFIID,void **);
typedef struct {
    HMODULE d3d,dcomp;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    DWORD thread;
    uint32_t refs,used,mip_supported;
    void *active; /* one immediate-context paint lease */
} PulseGpuPool;
static inline void pulse_gpu_pool_release(PulseGpuPool *p){
    if(!p)return;
    if(p->thread!=GetCurrentThreadId()||!p->refs)return;
    if(--p->refs)return;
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
static inline PulseGpuPool *pulse_gpu_pool_create(void){
    PulseGpuPool *p=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*p));
    if(!p)return NULL;
    p->refs=1;p->thread=GetCurrentThreadId();
    p->d3d=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    p->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!p->d3d||!p->dcomp)goto failed;
    ShelfD3DCreate create=(ShelfD3DCreate)(void *)GetProcAddress(p->d3d,"D3D11CreateDevice");
    if(!create||FAILED(create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,&p->device,NULL,&p->context)))goto failed;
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
    uint64_t texture_allocations,surface_allocations,presentations;
} ShelfGpu;
static inline void shelf_gpu_release(ShelfGpu *g) {
    pulse_comp_detach(&g->presenter);
    pulse_liquid_dispose(&g->liquid);
    pulse_d2d_dispose(&g->vector);
    if(g->mip_view)g->mip_view->lpVtbl->Release(g->mip_view);
    if(g->mips)g->mips->lpVtbl->Release(g->mips);
    if(g->texture)g->texture->lpVtbl->Release(g->texture);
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
static inline int shelf_gpu_begin(ShelfGpu *g,int w,int h,int roundness,BYTE alpha,int font_height,uint32_t quality) {
    if(!g->pool||g->pool->thread!=GetCurrentThreadId()||g->pool->active||g->presenter.failed||w<=0||h<=0||
       FAILED(g->device->lpVtbl->GetDeviceRemovedReason(g->device)))return 0;
    UINT q=pulse_render_gpu_samples((uint32_t)w,(uint32_t)h,quality,g->mip_supported);
    if(!q)return 0;
    PulseRenderCapacity capacity={0};uint32_t bytes=0;
    int lens=pulse_liquid_enabled(g->presenter.window);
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
    g->pool->used=g->pool->used-g->reserved+bytes;g->reserved=bytes;
    UINT cw=capacity.width,ch=capacity.height;
    if(!g->texture||g->width!=cw||g->height!=ch||g->scale!=q){
        pulse_liquid_bitmap_release(&g->liquid);
        pulse_d2d_release_target(&g->vector);
        if(g->mip_view){g->mip_view->lpVtbl->Release(g->mip_view);g->mip_view=NULL;}
        if(g->mips){g->mips->lpVtbl->Release(g->mips);g->mips=NULL;}
        if(g->texture){g->texture->lpVtbl->Release(g->texture);g->texture=NULL;}
        D3D11_TEXTURE2D_DESC desc={0};
        desc.Width=cw;desc.Height=ch;desc.MipLevels=1;desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
        desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(g->device->lpVtbl->CreateTexture2D(g->device,&desc,NULL,&g->texture)))return 0;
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
        g->width=cw;g->height=ch;g->scale=q;pulse_render_inc(&g->texture_allocations);
    }
    if(pulse_liquid_enabled(g->presenter.window))
        (void)pulse_liquid_prepare(&g->liquid,g->presenter.window,g->device,g->context,w,h,roundness,quality);
    else if(g->liquid.dup||g->liquid.input)pulse_liquid_capture_release(&g->liquid);
    return pulse_d2d_gpu_begin(&g->vector,w*(int)q,h*(int)q,roundness*(int)q,alpha,font_height*(int)q);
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
    g->pool->active=NULL;
    return 1;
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
