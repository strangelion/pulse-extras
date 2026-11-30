/* Explicit opt-in hardware rendering for native shelf windows. No
 * per-frame CPU readback, no WARP allocation, no global device or hooks.
 * All objects are owned by the HWND's heap cache and owner thread. */
#ifndef PULSE_SHELF_GPU_WIN32_H
#define PULSE_SHELF_GPU_WIN32_H
#include "composition_win32.h"
#include "../render/d2d_win32.h"
#include "../render/policy.h"
typedef HRESULT (WINAPI *ShelfD3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,
    const D3D_FEATURE_LEVEL *,UINT,UINT,ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef HRESULT (WINAPI *ShelfCompCreate)(IDXGIDevice *,REFIID,void **);
typedef struct {
    HMODULE d3d,dcomp;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    PulseCompDevice *composition;
    PulseCompPresenter presenter;
    ID3D11Texture2D *texture;
    PulseD2D vector;
    UINT width,height;
    uint64_t texture_allocations,surface_allocations,presentations;
} ShelfGpu;
static inline void shelf_gpu_release(ShelfGpu *g) {
    pulse_comp_detach(&g->presenter);
    pulse_d2d_dispose(&g->vector);
    if(g->texture)g->texture->lpVtbl->Release(g->texture);
    if(g->composition)g->composition->lpVtbl->Release(g->composition);
    if(g->context){g->context->lpVtbl->ClearState(g->context);g->context->lpVtbl->Release(g->context);}
    if(g->device)g->device->lpVtbl->Release(g->device);
    if(g->dcomp)FreeLibrary(g->dcomp);
    if(g->d3d)FreeLibrary(g->d3d);
    HeapFree(GetProcessHeap(),0,g);
}
static inline ShelfGpu *shelf_gpu_create(HWND w) {
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    ShelfGpu *g=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*g));
    if(!g)return NULL;
    g->d3d=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    g->dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!g->d3d||!g->dcomp)goto failed;
    ShelfD3DCreate create=(ShelfD3DCreate)(void *)GetProcAddress(g->d3d,"D3D11CreateDevice");
    ShelfCompCreate composition=(ShelfCompCreate)(void *)GetProcAddress(g->dcomp,"DCompositionCreateDevice");
    if(!create||!composition||FAILED(create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,&g->device,NULL,&g->context)))goto failed;
    IDXGIDevice *dxgi=NULL;
    if(FAILED(g->device->lpVtbl->QueryInterface(g->device,&dxgi_iid,(void **)&dxgi)))goto failed;
    HRESULT hr=composition(dxgi,&comp_iid,(void **)&g->composition);
    dxgi->lpVtbl->Release(dxgi);
    if(FAILED(hr)||!pulse_comp_attach(&g->presenter,g->composition,w))goto failed;
    return g;
failed:
    shelf_gpu_release(g);return NULL;
}
static inline int shelf_gpu_begin(ShelfGpu *g,int w,int h,int roundness,BYTE alpha,int font_height) {
    if(g->presenter.failed||w<=0||h<=0||
       FAILED(g->device->lpVtbl->GetDeviceRemovedReason(g->device)))return 0;
    PulseRenderCapacity capacity=pulse_render_gpu_capacity((uint32_t)w,(uint32_t)h,g->width,g->height);
    if(!capacity.width)return 0;
    UINT cw=capacity.width,ch=capacity.height;
    if(!g->texture||g->width!=cw||g->height!=ch){
        pulse_d2d_release_target(&g->vector);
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
        g->width=cw;g->height=ch;pulse_render_inc(&g->texture_allocations);
    }
    return pulse_d2d_gpu_begin(&g->vector,w,h,roundness,alpha,font_height);
}
static inline int shelf_gpu_present(ShelfGpu *g,int w,int h) {
    /* GPU begin clears the entire capacity texture to transparent before
     * drawing the logical masked scene. Copy all padding too, so shrinking
     * does not leave old pixels. HWND/region clip the oversized visual. */
    if(w<=0||h<=0||g->vector.scene_width!=w||g->vector.scene_height!=h||
       !pulse_d2d_end(&g->vector))return 0;
    int replaced=!g->presenter.surface||g->presenter.width!=g->width||g->presenter.height!=g->height;
    if(!pulse_comp_present(&g->presenter,g->device,g->context,g->texture,g->width,g->height))return 0;
    pulse_render_inc(&g->presentations);
    if(replaced)pulse_render_inc(&g->surface_allocations);
    return 1;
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
