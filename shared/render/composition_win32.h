/* Smart Shelf experimental GPU presenter. Owner-thread only. The caller
 * owns the device and its context; this object owns its visual, HWND target
 * and surface. No CPU readback or driver loading in presentation. A failed
 * present must be detached before a caller switches to a layered HWND.
 * The native shelf can opt into this path; it is not the default backend. */
#ifndef PULSE_SHELF_COMPOSITION_WIN32_H
#define PULSE_SHELF_COMPOSITION_WIN32_H
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <d3d11.h>
#include <dxgi1_2.h>
/* IDCompositionDevice's C declaration in some MinGW headers omits the
 * inherited IUnknown slots. Describe only the documented COM ABI prefix
 * used by this fixture, with explicit base slots and no C++ dependency. */
typedef struct PulseCompSurface PulseCompSurface;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseCompSurface *,REFIID,void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseCompSurface *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseCompSurface *);
    HRESULT (STDMETHODCALLTYPE *BeginDraw)(PulseCompSurface *,const RECT *,REFIID,void **,POINT *);
    HRESULT (STDMETHODCALLTYPE *EndDraw)(PulseCompSurface *);
} PulseCompSurfaceVtbl;
struct PulseCompSurface {const PulseCompSurfaceVtbl *lpVtbl;};
_Static_assert(offsetof(PulseCompSurfaceVtbl,BeginDraw)==3*sizeof(void *),"DComp surface ABI");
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
    HRESULT (STDMETHODCALLTYPE *CreateSurface)(PulseCompDevice *,UINT,UINT,DXGI_FORMAT,DXGI_ALPHA_MODE,PulseCompSurface **);
    void (STDMETHODCALLTYPE *reserved_virtual_surface)(void);
    HRESULT (STDMETHODCALLTYPE *CreateSurfaceFromHandle)(PulseCompDevice *,HANDLE,IUnknown **);
} PulseCompDeviceVtbl;
struct PulseCompDevice {const PulseCompDeviceVtbl *lpVtbl;};
_Static_assert(offsetof(PulseCompDeviceVtbl,CreateSurface)==8*sizeof(void *),"DirectComposition ABI prefix");
_Static_assert(offsetof(PulseCompDeviceVtbl,CreateSurfaceFromHandle)==10*sizeof(void *),"DComp shared surface ABI");

typedef struct PulseCompVisual PulseCompVisual;
typedef struct PulseCompTarget PulseCompTarget;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseCompVisual *,REFIID,void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseCompVisual *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseCompVisual *);
    /* OffsetX/Y, Transform (two overloads each), TransformParent, Effect,
     * interpolation, border and Clip (two overloads). Never call these slots. */
    void (STDMETHODCALLTYPE *reserved[12])(void);
    HRESULT (STDMETHODCALLTYPE *SetContent)(PulseCompVisual *,IUnknown *);
} PulseCompVisualVtbl;
struct PulseCompVisual {const PulseCompVisualVtbl *lpVtbl;};
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseCompTarget *,REFIID,void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseCompTarget *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseCompTarget *);
    HRESULT (STDMETHODCALLTYPE *SetRoot)(PulseCompTarget *,PulseCompVisual *);
} PulseCompTargetVtbl;
struct PulseCompTarget {const PulseCompTargetVtbl *lpVtbl;};
_Static_assert(offsetof(PulseCompVisualVtbl,SetContent)==15*sizeof(void *),"DComp visual ABI");
_Static_assert(offsetof(PulseCompTargetVtbl,SetRoot)==3*sizeof(void *),"DComp target ABI");
typedef struct {
    HWND window;
    PulseCompDevice *comp; /* borrowed, lives longer than the presenter */
    PulseCompTarget *target;
    PulseCompVisual *visual;
    PulseCompSurface *surface;
    UINT width,height;
    int rooted,failed;
} PulseCompPresenter;
static inline void pulse_comp_detach(PulseCompPresenter *p) {
    if(p->target&&p->rooted){
        (void)p->target->lpVtbl->SetRoot(p->target,NULL);
        if(p->comp)(void)p->comp->lpVtbl->Commit(p->comp);
    }
    if(p->visual)p->visual->lpVtbl->Release(p->visual);
    if(p->surface)p->surface->lpVtbl->Release(p->surface);
    if(p->target)p->target->lpVtbl->Release(p->target);
    *p=(PulseCompPresenter){0};
}
static inline HRESULT pulse_comp_attach_result(PulseCompPresenter *p,PulseCompDevice *comp,HWND w) {
    if(!p||p->target||!comp||!IsWindow(w)||GetWindowThreadProcessId(w,NULL)!=GetCurrentThreadId())return E_INVALIDARG;
    LONG_PTR style=GetWindowLongPtrW(w,GWL_EXSTYLE);
    if(style&WS_EX_LAYERED)return E_INVALIDARG;
    p->window=w;p->comp=comp;
    HRESULT hr=comp->lpVtbl->CreateTargetForHwnd(comp,w,TRUE,(void **)&p->target);
    if(SUCCEEDED(hr)&&p->target)hr=comp->lpVtbl->CreateVisual(comp,(void **)&p->visual);
    if(FAILED(hr)||!p->target||!p->visual){
        pulse_comp_detach(p);return FAILED(hr)?hr:E_FAIL;
    }
    return S_OK;
}
static inline int pulse_comp_attach(PulseCompPresenter *p,PulseCompDevice *comp,HWND w) {
    return pulse_comp_attach_result(p,comp,w)==S_OK;
}
static inline int pulse_comp_copy(PulseCompSurface *surface,ID3D11DeviceContext *ctx,
                                  ID3D11Texture2D *source,UINT width,UINT height,UINT mip) {
    static const GUID texture_iid={0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
    POINT offset={0};ID3D11Texture2D *atlas_texture=NULL;
    if(FAILED(surface->lpVtbl->BeginDraw(surface,NULL,&texture_iid,(void **)&atlas_texture,&offset)))return 0;
    int copied=0;
    if(atlas_texture&&offset.x>=0&&offset.y>=0){
        D3D11_TEXTURE2D_DESC atlas={0};atlas_texture->lpVtbl->GetDesc(atlas_texture,&atlas);
        ID3D11Device *atlas_owner=NULL,*context_owner=NULL;
        atlas_texture->lpVtbl->GetDevice(atlas_texture,&atlas_owner);ctx->lpVtbl->GetDevice(ctx,&context_owner);
        int same=atlas_owner&&atlas_owner==context_owner;
        if(atlas_owner)atlas_owner->lpVtbl->Release(atlas_owner);
        if(context_owner)context_owner->lpVtbl->Release(context_owner);
        if(same&&atlas.SampleDesc.Count==1&&atlas.Format==DXGI_FORMAT_B8G8R8A8_UNORM&&
           (uint64_t)offset.x+width<=atlas.Width&&(uint64_t)offset.y+height<=atlas.Height){
            D3D11_BOX box={0,0,0,width,height,1};
            ctx->lpVtbl->CopySubresourceRegion(ctx,(ID3D11Resource *)atlas_texture,0,(UINT)offset.x,(UINT)offset.y,0,
                (ID3D11Resource *)source,mip,&box);
            copied=1;
        }
    }
    if(atlas_texture)atlas_texture->lpVtbl->Release(atlas_texture);
    HRESULT hr=surface->lpVtbl->EndDraw(surface);
    return SUCCEEDED(hr)&&copied;
}
static inline int pulse_comp_present_mip(PulseCompPresenter *p,ID3D11Device *device,ID3D11DeviceContext *ctx,
                                     ID3D11Texture2D *source,UINT width,UINT height,UINT mip) {
    if(!p->target||p->failed||!device||!ctx||!source||!IsWindow(p->window)||
       GetWindowThreadProcessId(p->window,NULL)!=GetCurrentThreadId()||
       !width||!height||width>4096||height>4096||(uint64_t)width*height*4u>16u*1024u*1024u)return 0;
    D3D11_TEXTURE2D_DESC desc={0};source->lpVtbl->GetDesc(source,&desc);
    if(desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM||desc.SampleDesc.Count!=1||
       mip>=desc.MipLevels||mip>12||(desc.Width>>mip)<width||(desc.Height>>mip)<height||desc.ArraySize!=1)return 0;
    ID3D11Device *owner=NULL,*context_owner=NULL;
    source->lpVtbl->GetDevice(source,&owner);ctx->lpVtbl->GetDevice(ctx,&context_owner);
    int same=owner==device&&context_owner==device;
    if(owner)owner->lpVtbl->Release(owner);
    if(context_owner)context_owner->lpVtbl->Release(context_owner);
    if(!same)return 0;
    if(FAILED(device->lpVtbl->GetDeviceRemovedReason(device))){p->failed=1;return 0;}
    PulseCompSurface *fresh=NULL,*draw=p->surface;
    if(!draw||p->width!=width||p->height!=height){
        if(FAILED(p->comp->lpVtbl->CreateSurface(p->comp,width,height,DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED,&fresh)))goto failed;
        draw=fresh;
    }
    if(!pulse_comp_copy(draw,ctx,source,width,height,mip))goto failed;
    if(fresh&&FAILED(p->visual->lpVtbl->SetContent(p->visual,(IUnknown *)fresh)))goto failed;
    if(!p->rooted){
        if(FAILED(p->target->lpVtbl->SetRoot(p->target,p->visual)))goto failed;
        p->rooted=1;
    }
    if(FAILED(p->comp->lpVtbl->Commit(p->comp))||FAILED(device->lpVtbl->GetDeviceRemovedReason(device)))goto failed;
    if(fresh){
        if(p->surface)p->surface->lpVtbl->Release(p->surface);
        p->surface=fresh;p->width=width;p->height=height;
    }
    return 1;
failed:
    if(fresh)fresh->lpVtbl->Release(fresh);
    /* Caller detaches the visual tree before retrying with a new device. */
    p->failed=1;return 0;
}
static inline int pulse_comp_present(PulseCompPresenter *p,ID3D11Device *device,ID3D11DeviceContext *ctx,
                                     ID3D11Texture2D *source,UINT width,UINT height) {
    return pulse_comp_present_mip(p,device,ctx,source,width,height,0);
}
#endif
