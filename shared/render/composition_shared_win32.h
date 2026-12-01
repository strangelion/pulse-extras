/* Shared composition surface: GPU producer owns the swap chain, while
 * the HWND owner wraps its anonymous handle using a device without a
 * rendering device. No cross-process COM pointers or foreign HWND calls.
 * Both sides are owner-thread only. Failure is an optional capability
 * miss; callers retain their existing per-client D3D path. */
#ifndef PULSE_RENDER_COMPOSITION_SHARED_WIN32_H
#define PULSE_RENDER_COMPOSITION_SHARED_WIN32_H
#include "composition_win32.h"
#include <dxgi1_3.h>

typedef HRESULT (WINAPI *PulseCompCreate2)(IUnknown *,REFIID,void **);
typedef HRESULT (WINAPI *PulseCompCreateHandle)(DWORD,SECURITY_ATTRIBUTES *,HANDLE *);
static inline HRESULT pulse_comp_create_light(HMODULE module,PulseCompDevice **out){
    if(!module||!out||*out)return E_INVALIDARG;
    static const GUID iid={0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
    PulseCompCreate2 create=(PulseCompCreate2)(void *)GetProcAddress(module,"DCompositionCreateDevice2");
    if(!create)return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    HRESULT hr=create(NULL,&iid,(void **)out);
    return hr==S_OK&&!*out?E_FAIL:hr;
}
static inline HRESULT pulse_comp_bind_shared(PulseCompPresenter *p,HANDLE handle){
    if(!p||!p->comp||!p->target||!p->visual||p->rooted||!handle||
       GetWindowThreadProcessId(p->window,NULL)!=GetCurrentThreadId())return E_INVALIDARG;
    IUnknown *surface=NULL;
    HRESULT hr=p->comp->lpVtbl->CreateSurfaceFromHandle(p->comp,handle,&surface);
    if(SUCCEEDED(hr)&&surface){
        hr=p->visual->lpVtbl->SetContent(p->visual,surface);
        if(SUCCEEDED(hr)){
            hr=p->target->lpVtbl->SetRoot(p->target,p->visual);
            if(SUCCEEDED(hr)){p->rooted=1;hr=p->comp->lpVtbl->Commit(p->comp);}
        }
    }else if(SUCCEEDED(hr))hr=E_FAIL;
    if(surface)surface->lpVtbl->Release(surface);
    if(hr!=S_OK)pulse_comp_detach(p);
    return hr;
}
typedef struct {
    DWORD owner;
    HMODULE module;
    HANDLE handle;
    IDXGISwapChain1 *chain;
    uint32_t width,height;
} PulseCompChain;
static inline void pulse_comp_chain_close(PulseCompChain *s){
    if(!s)return;
    if(s->chain)s->chain->lpVtbl->Release(s->chain);
    if(s->handle)CloseHandle(s->handle);
    if(s->module)FreeLibrary(s->module);
    *s=(PulseCompChain){0};
}
static inline HRESULT pulse_comp_chain_open(PulseCompChain *s,ID3D11Device *device,uint32_t w,uint32_t h){
    if(!s||s->owner||!device||!w||!h||w>2048u||h>2048u||(uint64_t)w*h>1048576u)return E_INVALIDARG;
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID factory_iid={0x50c83a1c,0xe072,0x4c48,{0x87,0xb0,0x36,0x30,0xfa,0x36,0xa6,0xd0}};
    static const GUID media_iid={0x41e7d1f2,0xa591,0x4f7b,{0xa2,0xe5,0xfa,0x9c,0x84,0x3e,0x1c,0x12}};
    IDXGIDevice *dxgi=NULL;IDXGIAdapter *adapter=NULL;IDXGIFactory2 *factory=NULL;IDXGIFactoryMedia *media=NULL;
    HRESULT hr=E_FAIL;
    s->module=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!s->module){hr=HRESULT_FROM_WIN32(GetLastError());goto done;}
    PulseCompCreateHandle create=(PulseCompCreateHandle)(void *)GetProcAddress(s->module,"DCompositionCreateSurfaceHandle");
    if(!create){hr=HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);goto done;}
    hr=create(3u,NULL,&s->handle); /* COMPOSITIONOBJECT_ALL_ACCESS locally */
    if(hr!=S_OK||!s->handle)goto done;
    hr=device->lpVtbl->QueryInterface(device,&dxgi_iid,(void **)&dxgi);if(hr!=S_OK||!dxgi)goto done;
    hr=dxgi->lpVtbl->GetAdapter(dxgi,&adapter);if(hr!=S_OK||!adapter)goto done;
    hr=adapter->lpVtbl->GetParent(adapter,&factory_iid,(void **)&factory);if(hr!=S_OK||!factory)goto done;
    hr=factory->lpVtbl->QueryInterface(factory,&media_iid,(void **)&media);if(hr!=S_OK||!media)goto done;
    DXGI_SWAP_CHAIN_DESC1 desc={0};
    desc.Width=w;desc.Height=h;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;
    desc.Scaling=DXGI_SCALING_STRETCH;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
    hr=media->lpVtbl->CreateSwapChainForCompositionSurfaceHandle(media,(IUnknown *)device,s->handle,&desc,NULL,&s->chain);
    if(hr==S_OK&&s->chain){s->owner=GetCurrentThreadId();s->width=w;s->height=h;}
done:
    if(media)media->lpVtbl->Release(media);
    if(factory)factory->lpVtbl->Release(factory);
    if(adapter)adapter->lpVtbl->Release(adapter);
    if(dxgi)dxgi->lpVtbl->Release(dxgi);
    if(!s->owner){pulse_comp_chain_close(s);return hr==S_OK?E_FAIL:hr;}
    return S_OK;
}
static inline HRESULT pulse_comp_chain_duplicate(PulseCompChain *s,HANDLE process,HANDLE *remote){
    if(!remote)return E_INVALIDARG;
    *remote=NULL;
    if(!s||s->owner!=GetCurrentThreadId()||!s->handle||!process)return E_INVALIDARG;
    /* Give the authenticated HWND owner a usable read/execute reference,
       not a zero-access handle and never surface write access. If the
       platform rejects this access mask, admission uses the texture path. */
    return DuplicateHandle(GetCurrentProcess(),s->handle,process,remote,GENERIC_READ|GENERIC_EXECUTE,FALSE,0)?
        S_OK:HRESULT_FROM_WIN32(GetLastError());
}
static inline HRESULT pulse_comp_chain_copy(PulseCompChain *s,ID3D11Device *device,ID3D11DeviceContext *ctx,ID3D11Texture2D *source){
    if(!s||s->owner!=GetCurrentThreadId()||!s->chain||!device||!ctx||!source)return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC desc={0};source->lpVtbl->GetDesc(source,&desc);
    if(desc.Width!=s->width||desc.Height!=s->height||desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM||
       desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1)return E_INVALIDARG;
    static const GUID iid={0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
    ID3D11Texture2D *back=NULL;
    HRESULT hr=s->chain->lpVtbl->GetBuffer(s->chain,0,&iid,(void **)&back);
    if(hr!=S_OK||!back)return hr==S_OK?E_FAIL:hr;
    ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)back,(ID3D11Resource *)source);
    back->lpVtbl->Release(back);
    ctx->lpVtbl->Flush(ctx);
    return device->lpVtbl->GetDeviceRemovedReason(device);
}
static inline HRESULT pulse_comp_chain_present(PulseCompChain *s){
    if(!s||s->owner!=GetCurrentThreadId()||!s->chain)return E_INVALIDARG;
    /* Do not wait for a slow/occluded consumer on the common broker thread. */
    return s->chain->lpVtbl->Present(s->chain,0,DXGI_PRESENT_DO_NOT_WAIT);
}
#endif
