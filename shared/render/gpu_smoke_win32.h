/* Explicit isolated capability smoke tests only; never called by the
 * Pulse activation or paint paths. No GPU readiness bits are returned:
 * a device/queue is not proof of transparent presentation interop. */
#ifndef PULSE_RENDER_GPU_SMOKE_WIN32_H
#define PULSE_RENDER_GPU_SMOKE_WIN32_H
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>

typedef struct {
    uint32_t d3d_hardware,d3d_warp,d3d_texture,dcomp_surface;
    uint32_t vk_instance,vk_physical,vk_graphics_queue,vk_device,vk_queue;
} PulseGpuSmoke;
typedef HRESULT (WINAPI *PulseD3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,
    const D3D_FEATURE_LEVEL *,UINT,UINT,ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef HRESULT (WINAPI *PulseCompCreate)(IDXGIDevice *,REFIID,void **);
/* IDCompositionDevice's C declaration in some MinGW headers omits the
 * inherited IUnknown slots. Describe only the documented COM ABI prefix
 * used by this fixture, with explicit base slots and no C++ dependency. */
typedef struct PulseCompDevice PulseCompDevice;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseCompDevice *,REFIID,void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseCompDevice *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseCompDevice *);
    HRESULT (STDMETHODCALLTYPE *Commit)(PulseCompDevice *);
    HRESULT (STDMETHODCALLTYPE *WaitForCommitCompletion)(PulseCompDevice *);
    HRESULT (STDMETHODCALLTYPE *GetFrameStatistics)(PulseCompDevice *,void *);
    HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(PulseCompDevice *,HWND,BOOL,void **);
    HRESULT (STDMETHODCALLTYPE *CreateVisual)(PulseCompDevice *,void **);
    HRESULT (STDMETHODCALLTYPE *CreateSurface)(PulseCompDevice *,UINT,UINT,DXGI_FORMAT,DXGI_ALPHA_MODE,IUnknown **);
} PulseCompDeviceVtbl;
struct PulseCompDevice {const PulseCompDeviceVtbl *lpVtbl;};
_Static_assert(offsetof(PulseCompDeviceVtbl,CreateSurface)==8*sizeof(void *),"DirectComposition ABI prefix");
static inline void pulse_dx_smoke(PulseGpuSmoke *out) {
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    HMODULE d3d=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!d3d)return;
    HMODULE composition=NULL;
    ID3D11Device *device=NULL;ID3D11DeviceContext *ctx=NULL;
    ID3D11Texture2D *texture=NULL,*readback=NULL;
    ID3D11RenderTargetView *view=NULL;
    IDXGIDevice *dxgi=NULL;PulseCompDevice *comp=NULL;IUnknown *surface=NULL;
    PulseD3DCreate create=(PulseD3DCreate)(void *)GetProcAddress(d3d,"D3D11CreateDevice");
    if(!create)goto done;
    HRESULT hr=create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,NULL,0,
        D3D11_SDK_VERSION,&device,NULL,&ctx);
    if(SUCCEEDED(hr))out->d3d_hardware=1;
    else{
        if(ctx){ctx->lpVtbl->Release(ctx);ctx=NULL;}
        if(device){device->lpVtbl->Release(device);device=NULL;}
        hr=create(NULL,D3D_DRIVER_TYPE_WARP,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,NULL,0,
            D3D11_SDK_VERSION,&device,NULL,&ctx);
        if(FAILED(hr))goto done;
        out->d3d_warp=1;
    }
    D3D11_TEXTURE2D_DESC desc={0};
    desc.Width=4;desc.Height=4;desc.MipLevels=1;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    if(FAILED(device->lpVtbl->CreateTexture2D(device,&desc,NULL,&texture)))goto done;
    if(FAILED(device->lpVtbl->CreateRenderTargetView(device,(ID3D11Resource *)texture,NULL,&view)))goto done;
    const FLOAT color[]={1,0,0,1};
    ctx->lpVtbl->ClearRenderTargetView(ctx,view,color);
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if(FAILED(device->lpVtbl->CreateTexture2D(device,&desc,NULL,&readback)))goto done;
    ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)readback,(ID3D11Resource *)texture);
    D3D11_MAPPED_SUBRESOURCE mapped={0};
    if(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)readback,0,D3D11_MAP_READ,0,&mapped))){
        const unsigned char *p=mapped.pData;
        if(p&&mapped.RowPitch>=16&&p[0]==0&&p[1]==0&&p[2]==255&&p[3]==255)out->d3d_texture=1;
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)readback,0);
    }
    if(!out->d3d_texture)goto done;
    composition=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!composition)goto done;
    PulseCompCreate comp_create=(PulseCompCreate)(void *)GetProcAddress(composition,"DCompositionCreateDevice");
    if(!comp_create||FAILED(device->lpVtbl->QueryInterface(device,&dxgi_iid,(void **)&dxgi)))goto done;
    if(FAILED(comp_create(dxgi,&comp_iid,(void **)&comp)))goto done;
    if(SUCCEEDED(comp->lpVtbl->CreateSurface(comp,4,4,DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_ALPHA_MODE_PREMULTIPLIED,&surface)))out->dcomp_surface=1;
done:
    if(surface)surface->lpVtbl->Release(surface);
    if(comp)comp->lpVtbl->Release(comp);
    if(dxgi)dxgi->lpVtbl->Release(dxgi);
    if(view)view->lpVtbl->Release(view);
    if(readback)readback->lpVtbl->Release(readback);
    if(texture)texture->lpVtbl->Release(texture);
    if(ctx){ctx->lpVtbl->ClearState(ctx);ctx->lpVtbl->Flush(ctx);ctx->lpVtbl->Release(ctx);}
    if(device)device->lpVtbl->Release(device);
    if(composition)FreeLibrary(composition);
    FreeLibrary(d3d);
}

/* Minimal Vulkan 1.0 ABI for this isolated Windows x64 smoke test only.
 * No proprietary SDK dependency. Structure values/layout follow the Vulkan
 * registry; no device properties, extensions or arbitrary pointer exposure. */
#if defined(_WIN64)
typedef void *PulseVkInstance;
typedef void *PulseVkPhysical;
typedef void *PulseVkDevice;
typedef void *PulseVkQueue;
typedef void (WINAPI *PulseVkProc)(void);
typedef PulseVkProc (WINAPI *PulseVkGetProc)(PulseVkInstance,const char *);
typedef struct {
    uint32_t type;const void *next;const char *app;uint32_t app_version;
    const char *engine;uint32_t engine_version,api_version;
} PulseVkAppInfo;
typedef struct {
    uint32_t type;const void *next;uint32_t flags;const PulseVkAppInfo *app;
    uint32_t layers;const char *const *layer_names;
    uint32_t extensions;const char *const *extension_names;
} PulseVkInstanceInfo;
typedef struct {uint32_t flags,count,timestamp_bits,width,height,depth;} PulseVkFamily;
typedef struct {
    uint32_t type;const void *next;uint32_t flags,family,count;const float *priorities;
} PulseVkQueueInfo;
typedef struct {
    uint32_t type;const void *next;uint32_t flags,count;const PulseVkQueueInfo *queues;
    uint32_t layers;const char *const *layer_names;
    uint32_t extensions;const char *const *extension_names;const void *features;
} PulseVkDeviceInfo;
_Static_assert(sizeof(PulseVkAppInfo)==48&&sizeof(PulseVkInstanceInfo)==64,"Vulkan instance ABI");
_Static_assert(sizeof(PulseVkQueueInfo)==40&&sizeof(PulseVkDeviceInfo)==72&&sizeof(PulseVkFamily)==24,"Vulkan device ABI");
typedef int32_t (WINAPI *PulseVkCreateInstance)(const PulseVkInstanceInfo *,const void *,PulseVkInstance *);
typedef void (WINAPI *PulseVkDestroyInstance)(PulseVkInstance,const void *);
typedef int32_t (WINAPI *PulseVkEnumerate)(PulseVkInstance,uint32_t *,PulseVkPhysical *);
typedef void (WINAPI *PulseVkFamilies)(PulseVkPhysical,uint32_t *,PulseVkFamily *);
typedef int32_t (WINAPI *PulseVkCreateDevice)(PulseVkPhysical,const PulseVkDeviceInfo *,const void *,PulseVkDevice *);
typedef void (WINAPI *PulseVkDestroyDevice)(PulseVkDevice,const void *);
typedef void (WINAPI *PulseVkGetQueue)(PulseVkDevice,uint32_t,uint32_t,PulseVkQueue *);
typedef PulseVkProc (WINAPI *PulseVkGetDeviceProc)(PulseVkDevice,const char *);
static inline void pulse_vk_smoke(PulseGpuSmoke *out) {
    HMODULE lib=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return;
    PulseVkInstance instance=NULL;
    PulseVkPhysical *physical=NULL;
    PulseVkFamily *families=NULL;
    PulseVkGetProc get=(PulseVkGetProc)(void *)GetProcAddress(lib,"vkGetInstanceProcAddr");
    PulseVkDestroyInstance destroy=NULL;
    if(!get)goto done;
    PulseVkCreateInstance create=(PulseVkCreateInstance)get(NULL,"vkCreateInstance");
    /* Loader exports the core destructor even before an instance exists. */
    destroy=(PulseVkDestroyInstance)(void *)GetProcAddress(lib,"vkDestroyInstance");
    if(!create||!destroy)goto done;
    PulseVkAppInfo app={.type=0,.app="PulseExtras render fixture",.api_version=1u<<22};
    PulseVkInstanceInfo info={.type=1,.app=&app};
    if(create(&info,NULL,&instance)!=0||!instance)goto done;
    out->vk_instance=1;
    PulseVkEnumerate enumerate=(PulseVkEnumerate)get(instance,"vkEnumeratePhysicalDevices");
    PulseVkFamilies family_query=(PulseVkFamilies)get(instance,"vkGetPhysicalDeviceQueueFamilyProperties");
    PulseVkCreateDevice create_device=(PulseVkCreateDevice)get(instance,"vkCreateDevice");
    PulseVkDestroyDevice destroy_device=(PulseVkDestroyDevice)(void *)GetProcAddress(lib,"vkDestroyDevice");
    PulseVkGetDeviceProc device_proc=(PulseVkGetDeviceProc)get(instance,"vkGetDeviceProcAddr");
    if(!enumerate||!family_query||!create_device||!destroy_device||!device_proc)goto done;
    uint32_t count=0;
    if(enumerate(instance,&count,NULL)!=0||!count||count>64)goto done;
    physical=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,(SIZE_T)count*sizeof(*physical));
    if(!physical||enumerate(instance,&count,physical)!=0)goto done;
    out->vk_physical=count;
    for(uint32_t i=0;i<count;i++){
        uint32_t n=0;family_query(physical[i],&n,NULL);
        if(!n||n>256)continue;
        families=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,(SIZE_T)n*sizeof(*families));
        if(!families)break;
        family_query(physical[i],&n,families);
        for(uint32_t j=0;j<n;j++){
            if(!(families[j].flags&1u)||!families[j].count)continue;
            out->vk_graphics_queue=1;
            float priority=1.0f;
            PulseVkQueueInfo q={.type=2,.family=j,.count=1,.priorities=&priority};
            PulseVkDeviceInfo d={.type=3,.count=1,.queues=&q};
            PulseVkDevice device=NULL;
            if(create_device(physical[i],&d,NULL,&device)!=0||!device)continue;
            out->vk_device=1;
            PulseVkGetQueue get_queue=(PulseVkGetQueue)device_proc(device,"vkGetDeviceQueue");
            PulseVkQueue queue=NULL;
            if(get_queue)get_queue(device,j,0,&queue);
            out->vk_queue=queue!=NULL;
            destroy_device(device,NULL);
            if(out->vk_queue)break;
        }
        HeapFree(GetProcessHeap(),0,families);families=NULL;
        if(out->vk_queue)break;
    }
done:
    if(families)HeapFree(GetProcessHeap(),0,families);
    if(physical)HeapFree(GetProcessHeap(),0,physical);
    if(instance&&destroy)destroy(instance,NULL);
    FreeLibrary(lib);
}
#else
static inline void pulse_vk_smoke(PulseGpuSmoke *out) {(void)out;}
#endif
#endif
