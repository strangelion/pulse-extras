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
#include "d2d_win32.h"
#include "liquid_win32.h"

typedef struct {
    uint32_t d3d_hardware,d3d_warp,d3d_texture,dcomp_surface,d2d_gpu_texture,dcomp_draw,dcomp_commit;
    int32_t vk_instance_result,vk_enumerate_result,vk_device_result;
    uint32_t vk_instance_attempted,vk_enumerate_attempted,vk_device_attempted;
    uint32_t vk_instance,vk_physical,vk_graphics_queue,vk_device,vk_queue;
    uint32_t dcomp_hwnd,dcomp_update,dcomp_resize,dcomp_reattach;
    uint32_t liquid_compiler,liquid_shader,liquid_distortion,liquid_moving;
    uint32_t vk_external_memory_win32,vk_external_semaphore_win32;
} PulseGpuSmoke;
typedef HRESULT (WINAPI *PulseD3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,
    const D3D_FEATURE_LEVEL *,UINT,UINT,ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
typedef HRESULT (WINAPI *PulseCompCreate)(IDXGIDevice *,REFIID,void **);
#include "../shelf/composition_win32.h"
/* Synthetic checker/ramp only; CI never captures a user desktop. */
static inline void pulse_liquid_smoke(PulseGpuSmoke *out,ID3D11Device *device,ID3D11DeviceContext *ctx) {
    HMODULE dll=LoadLibraryExW(L"d3dcompiler_47.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!dll)return;
    out->liquid_compiler=GetProcAddress(dll,"D3DCompile")!=NULL;FreeLibrary(dll);
    if(!out->liquid_compiler)return;
    PulseLiquid l={0};ID3D11Texture2D *read=NULL;
    uint32_t pixels[64*64];
    for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++)pixels[y*64+x]=0xff000000u|(x*4u<<16)|(x*4u<<8)|x*4u;
    if(!pulse_liquid_shaders(&l,device)||!pulse_liquid_allocate(&l,device,64,64,32,32))goto done;
    ctx->lpVtbl->UpdateSubresource(ctx,(ID3D11Resource *)l.input,0,NULL,pixels,64*4,0);
    PulseLiquidParams p={{32,32,12,0},{16,16,64,64},{64,64,0,0},{0,0,0,0}};
    D3D11_TEXTURE2D_DESC desc={0};l.output->lpVtbl->GetDesc(l.output,&desc);
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if(FAILED(device->lpVtbl->CreateTexture2D(device,&desc,NULL,&read)))goto done;
    unsigned baseline=0,warped=0;
    for(int pass=0;pass<2;pass++){
        p.shape[3]=pass?11.0f:0.0f;
        if(!pulse_liquid_render(&l,device,ctx,&p))goto done;
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)l.output);
        D3D11_MAPPED_SUBRESOURCE map={0};
        if(FAILED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&map)))goto done;
        const unsigned char *edge=(const unsigned char *)map.pData+16*map.RowPitch+2*4;
        const unsigned char *center=(const unsigned char *)map.pData+16*map.RowPitch+16*4;
        int ok=edge[3]==255&&center[3]==255&&center[0]>=120&&center[0]<=136;
        if(pass)warped=edge[0];else baseline=edge[0];
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
        if(!ok)goto done;
    }
    out->liquid_shader=1;out->liquid_distortion=warped>baseline+4;
    /* Shift the lens over the same cached desktop crop. Output center
     * must move in desktop coordinates, not stretch the old lens image. */
    p.shape[3]=0;p.crop[0]=20;
    if(pulse_liquid_render(&l,device,ctx,&p)){
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)l.output);
        D3D11_MAPPED_SUBRESOURCE map={0};
        if(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&map))){
            const unsigned char *center=(const unsigned char *)map.pData+16*map.RowPitch+16*4;
            out->liquid_moving=center[0]>=140&&center[0]<=152&&center[3]==255;
            ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
        }
    }
done:
    if(read)read->lpVtbl->Release(read);
    pulse_liquid_dispose(&l);
}
static inline void pulse_dx_smoke(PulseGpuSmoke *out) {
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID comp_iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    HMODULE d3d=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!d3d)return;
    HMODULE composition=NULL;
    ID3D11Device *device=NULL;ID3D11DeviceContext *ctx=NULL;
    ID3D11Texture2D *texture=NULL,*readback=NULL;
    ID3D11RenderTargetView *view=NULL;
    IDXGIDevice *dxgi=NULL;PulseCompDevice *comp=NULL;PulseCompSurface *surface=NULL;
    IDXGISurface *dx_surface=NULL;ID3D11Texture2D *comp_texture=NULL;
    ID2D1RenderTarget *gpu_target=NULL;PulseD2D vector={0};
    HWND fixture=NULL;PulseCompPresenter presenter={0};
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
    pulse_liquid_smoke(out,device,ctx);
    /* Reusable factory creates a DXGI-backed render target. Render directly
     * into the D3D texture and verify premultiplied BGRA by a fixture-only
     * staging readback. No GPU readback in the real shelf paint path. */
    static const GUID surface_iid={0xcafcb56c,0x6ac3,0x4889,{0xbf,0x47,0x9e,0x23,0xbb,0xd2,0x60,0xec}};
    if(pulse_d2d_init(&vector)&&SUCCEEDED(texture->lpVtbl->QueryInterface(texture,&surface_iid,(void **)&dx_surface))){
        D2D1_RENDER_TARGET_PROPERTIES props={0};
        props.type=D2D1_RENDER_TARGET_TYPE_DEFAULT;
        props.pixelFormat.format=DXGI_FORMAT_B8G8R8A8_UNORM;
        props.pixelFormat.alphaMode=D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX=96;props.dpiY=96;
        if(SUCCEEDED(ID2D1Factory_CreateDxgiSurfaceRenderTarget(vector.factory,dx_surface,&props,&gpu_target))){
            D2D1_COLOR_F tint={0,1,0,.5f};
            ID2D1RenderTarget_BeginDraw(gpu_target);
            ID2D1RenderTarget_Clear(gpu_target,&tint);
            if(SUCCEEDED(ID2D1RenderTarget_EndDraw(gpu_target,NULL,NULL))){
                ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)readback,(ID3D11Resource *)texture);
                if(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)readback,0,D3D11_MAP_READ,0,&mapped))){
                    const unsigned char *p=mapped.pData;
                    if(p&&mapped.RowPitch>=16&&p[0]==0&&p[1]>=127&&p[1]<=128&&p[2]==0&&p[3]>=127&&p[3]<=128)
                        out->d2d_gpu_texture=1;
                    ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)readback,0);
                }
            }
        }
    }
    composition=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!composition)goto done;
    PulseCompCreate comp_create=(PulseCompCreate)(void *)GetProcAddress(composition,"DCompositionCreateDevice");
    if(!comp_create||FAILED(device->lpVtbl->QueryInterface(device,&dxgi_iid,(void **)&dxgi)))goto done;
    if(FAILED(comp_create(dxgi,&comp_iid,(void **)&comp)))goto done;
    if(SUCCEEDED(comp->lpVtbl->CreateSurface(comp,4,4,DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_ALPHA_MODE_PREMULTIPLIED,&surface))){
        out->dcomp_surface=1;
        /* BeginDraw returns an atlas texture and an offset, not necessarily
         * a standalone 4x4 texture. Respect the reported destination. */
        static const GUID texture_iid={0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
        POINT offset={0};
        if(SUCCEEDED(surface->lpVtbl->BeginDraw(surface,NULL,&texture_iid,(void **)&comp_texture,&offset))){
            int copied=0;
            if(comp_texture&&offset.x>=0&&offset.y>=0){
                D3D11_TEXTURE2D_DESC atlas={0};comp_texture->lpVtbl->GetDesc(comp_texture,&atlas);
                if((uint64_t)offset.x+4u<=atlas.Width&&(uint64_t)offset.y+4u<=atlas.Height){
                    D3D11_BOX box={0,0,0,4,4,1};
                    ctx->lpVtbl->CopySubresourceRegion(ctx,(ID3D11Resource *)comp_texture,0,(UINT)offset.x,(UINT)offset.y,0,
                        (ID3D11Resource *)texture,0,&box);
                    copied=1;
                }
            }
            if(comp_texture){comp_texture->lpVtbl->Release(comp_texture);comp_texture=NULL;}
            if(SUCCEEDED(surface->lpVtbl->EndDraw(surface))&&copied)out->dcomp_draw=1;
            if(out->dcomp_draw&&SUCCEEDED(comp->lpVtbl->Commit(comp)))out->dcomp_commit=1;
        }
    }
    if(out->dcomp_commit&&out->d2d_gpu_texture){
        fixture=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,
            L"STATIC",L"Pulse composition fixture",WS_POPUP,0,0,4,4,NULL,NULL,NULL,NULL);
        if(fixture&&pulse_comp_attach(&presenter,comp,fixture)&&
           pulse_comp_present(&presenter,device,ctx,texture,4,4)){
            out->dcomp_hwnd=1;
            PulseCompSurface *original=presenter.surface;
            if(pulse_comp_present(&presenter,device,ctx,texture,4,4)&&presenter.surface==original&&
               !pulse_comp_present(&presenter,device,ctx,texture,5,4)&&!presenter.failed)
                out->dcomp_update=1;
            if(SetWindowPos(fixture,NULL,0,0,2,3,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)&&
               pulse_comp_present(&presenter,device,ctx,texture,2,3)&&presenter.width==2&&presenter.height==3)
                out->dcomp_resize=1;
            pulse_comp_detach(&presenter);
            if(pulse_comp_attach(&presenter,comp,fixture)&&
               pulse_comp_present(&presenter,device,ctx,texture,2,3))out->dcomp_reattach=1;
        }
    }
done:
    pulse_comp_detach(&presenter);
    if(fixture)DestroyWindow(fixture);
    if(gpu_target)ID2D1RenderTarget_Release(gpu_target);
    if(dx_surface)dx_surface->lpVtbl->Release(dx_surface);
    pulse_d2d_dispose(&vector);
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
typedef struct {char name[256];uint32_t spec_version;} PulseVkExtension;
_Static_assert(sizeof(PulseVkExtension)==260,"Vulkan extension ABI");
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
typedef int32_t (WINAPI *PulseVkExtensions)(PulseVkPhysical,const char *,uint32_t *,PulseVkExtension *);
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
    out->vk_instance_attempted=1;out->vk_instance_result=create(&info,NULL,&instance);
    if(out->vk_instance_result!=0||!instance)goto done;
    out->vk_instance=1;
    PulseVkEnumerate enumerate=(PulseVkEnumerate)get(instance,"vkEnumeratePhysicalDevices");
    PulseVkFamilies family_query=(PulseVkFamilies)get(instance,"vkGetPhysicalDeviceQueueFamilyProperties");
    PulseVkExtensions extensions=(PulseVkExtensions)get(instance,"vkEnumerateDeviceExtensionProperties");
    PulseVkCreateDevice create_device=(PulseVkCreateDevice)get(instance,"vkCreateDevice");
    PulseVkDestroyDevice destroy_device=(PulseVkDestroyDevice)(void *)GetProcAddress(lib,"vkDestroyDevice");
    PulseVkGetDeviceProc device_proc=(PulseVkGetDeviceProc)get(instance,"vkGetDeviceProcAddr");
    if(!enumerate||!family_query||!create_device||!destroy_device||!device_proc)goto done;
    uint32_t count=0;
    out->vk_enumerate_attempted=1;out->vk_enumerate_result=enumerate(instance,&count,NULL);
    if(out->vk_enumerate_result!=0||!count||count>64)goto done;
    physical=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,(SIZE_T)count*sizeof(*physical));
    if(!physical)goto done;
    out->vk_enumerate_result=enumerate(instance,&count,physical);
    if(out->vk_enumerate_result!=0)goto done;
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
            out->vk_device_attempted=1;out->vk_device_result=create_device(physical[i],&d,NULL,&device);
            if(out->vk_device_result!=0||!device)continue;
            out->vk_device=1;
            PulseVkGetQueue get_queue=(PulseVkGetQueue)device_proc(device,"vkGetDeviceQueue");
            PulseVkQueue queue=NULL;
            if(get_queue)get_queue(device,j,0,&queue);
            out->vk_queue=queue!=NULL;
            if(queue&&extensions){
                uint32_t ne=0;
                if(extensions(physical[i],NULL,&ne,NULL)==0&&ne&&ne<=4096){
                    PulseVkExtension *list=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,(SIZE_T)ne*sizeof(*list));
                    if(list){
                        if(extensions(physical[i],NULL,&ne,list)==0){
                            for(uint32_t k=0;k<ne;k++){
                                if(lstrcmpA(list[k].name,"VK_KHR_external_memory_win32")==0)out->vk_external_memory_win32=1;
                                if(lstrcmpA(list[k].name,"VK_KHR_external_semaphore_win32")==0)out->vk_external_semaphore_win32=1;
                            }
                        }
                        HeapFree(GetProcessHeap(),0,list);
                    }
                }
            }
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
