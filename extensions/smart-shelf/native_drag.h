/* Original bounded, copy-only OLE file reference source. No filesystem
 * enumeration, mutation, shell command or host pointer in the COM objects. */
#ifndef PULSE_SHELF_NATIVE_DRAG_H
#define PULSE_SHELF_NATIVE_DRAG_H
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stddef.h>
#include <string.h>
typedef struct { IDataObject iface; LONG refs; HGLOBAL payload; } ShelfData;
typedef struct { IDropSource iface; LONG refs; HWND window; } ShelfSource;
_Static_assert(offsetof(ShelfData,iface)==0&&offsetof(ShelfSource,iface)==0,"COM initial member");
static const WCHAR shelf_drag_prop[]=L"PulseExtras.SmartShelf.Drag";
static inline void shelf_pin_callback(const void *address) {
    HMODULE h=NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,(LPCWSTR)address,&h);
}
static HRESULT STDMETHODCALLTYPE sd_query(IDataObject *p,REFIID iid,void **out) {
    if(!out) return E_POINTER;
    *out=NULL;
    if(!IsEqualIID(iid,&IID_IUnknown)&&!IsEqualIID(iid,&IID_IDataObject)) return E_NOINTERFACE;
    *out=p;IDataObject_AddRef(p);return S_OK;
}
static ULONG STDMETHODCALLTYPE sd_add(IDataObject *p) {return (ULONG)InterlockedIncrement(&((ShelfData *)(void *)p)->refs);}
static ULONG STDMETHODCALLTYPE sd_release(IDataObject *p) {
    ShelfData *s=(ShelfData *)(void *)p;
    LONG n=InterlockedDecrement(&s->refs);
    if(!n) {GlobalFree(s->payload);HeapFree(GetProcessHeap(),0,s);}
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE sd_query_data(IDataObject *p,FORMATETC *f) {
    (void)p;
    if(!f) return E_POINTER;
    if(f->cfFormat!=CF_HDROP) return DV_E_FORMATETC;
    if(f->dwAspect!=DVASPECT_CONTENT) return DV_E_DVASPECT;
    if(f->lindex!=-1) return DV_E_LINDEX;
    return (f->tymed&TYMED_HGLOBAL)?S_OK:DV_E_TYMED;
}
static HRESULT STDMETHODCALLTYPE sd_get(IDataObject *p,FORMATETC *f,STGMEDIUM *out) {
    if(!out) return E_POINTER;
    ZeroMemory(out,sizeof(*out));
    HRESULT hr=sd_query_data(p,f);
    if(FAILED(hr)) return hr;
    ShelfData *s=(ShelfData *)(void *)p;
    SIZE_T n=GlobalSize(s->payload);
    HGLOBAL copy=GlobalAlloc(GMEM_MOVEABLE,n);
    if(!copy) return E_OUTOFMEMORY;
    void *src=GlobalLock(s->payload),*dst=GlobalLock(copy);
    if(!src||!dst) {
        if(src) GlobalUnlock(s->payload);
        if(dst) GlobalUnlock(copy);
        GlobalFree(copy);return E_OUTOFMEMORY;
    }
    memcpy(dst,src,n);GlobalUnlock(copy);GlobalUnlock(s->payload);
    out->tymed=TYMED_HGLOBAL;out->hGlobal=copy;return S_OK;
}
static HRESULT STDMETHODCALLTYPE sd_here(IDataObject *p,FORMATETC *f,STGMEDIUM *s) {(void)p;(void)f;(void)s;return DATA_E_FORMATETC;}
static HRESULT STDMETHODCALLTYPE sd_canonical(IDataObject *p,FORMATETC *f,FORMATETC *out) {(void)p;(void)f;if(!out)return E_POINTER;out->ptd=NULL;return DATA_S_SAMEFORMATETC;}
static HRESULT STDMETHODCALLTYPE sd_set(IDataObject *p,FORMATETC *f,STGMEDIUM *s,BOOL release) {(void)p;(void)f;(void)s;(void)release;return E_NOTIMPL;}
static HRESULT STDMETHODCALLTYPE sd_enum(IDataObject *p,DWORD direction,IEnumFORMATETC **out) {
    (void)p;
    if(!out) return E_POINTER;
    *out=NULL;
    if(direction!=DATADIR_GET) return E_NOTIMPL;
    FORMATETC f={CF_HDROP,NULL,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    return SHCreateStdEnumFmtEtc(1,&f,out);
}
static HRESULT STDMETHODCALLTYPE sd_advise(IDataObject *p,FORMATETC *f,DWORD flags,IAdviseSink *sink,DWORD *id) {(void)p;(void)f;(void)flags;(void)sink;if(id)*id=0;return OLE_E_ADVISENOTSUPPORTED;}
static HRESULT STDMETHODCALLTYPE sd_unadvise(IDataObject *p,DWORD id) {(void)p;(void)id;return OLE_E_ADVISENOTSUPPORTED;}
static HRESULT STDMETHODCALLTYPE sd_enum_advise(IDataObject *p,IEnumSTATDATA **out) {(void)p;if(out)*out=NULL;return OLE_E_ADVISENOTSUPPORTED;}
static IDataObjectVtbl sd_vtable={sd_query,sd_add,sd_release,sd_get,sd_here,sd_query_data,sd_canonical,sd_set,sd_enum,sd_advise,sd_unadvise,sd_enum_advise};

static HRESULT STDMETHODCALLTYPE ss_query(IDropSource *p,REFIID iid,void **out) {
    if(!out) return E_POINTER;
    *out=NULL;
    if(!IsEqualIID(iid,&IID_IUnknown)&&!IsEqualIID(iid,&IID_IDropSource)) return E_NOINTERFACE;
    *out=p;IDropSource_AddRef(p);return S_OK;
}
static ULONG STDMETHODCALLTYPE ss_add(IDropSource *p) {return (ULONG)InterlockedIncrement(&((ShelfSource *)(void *)p)->refs);}
static ULONG STDMETHODCALLTYPE ss_release(IDropSource *p) {
    ShelfSource *s=(ShelfSource *)(void *)p;
    LONG n=InterlockedDecrement(&s->refs);
    if(!n) HeapFree(GetProcessHeap(),0,s);
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE ss_continue(IDropSource *p,BOOL escape,DWORD keys) {
    ShelfSource *s=(ShelfSource *)(void *)p;
    if(escape||!s->window||GetPropW(s->window,shelf_drag_prop)!=(HANDLE)s||(keys&MK_RBUTTON)) return DRAGDROP_S_CANCEL;
    return (keys&MK_LBUTTON)?S_OK:DRAGDROP_S_DROP;
}
static HRESULT STDMETHODCALLTYPE ss_feedback(IDropSource *p,DWORD effect) {(void)p;(void)effect;return DRAGDROP_S_USEDEFAULTCURSORS;}
static IDropSourceVtbl ss_vtable={ss_query,ss_add,ss_release,ss_continue,ss_feedback};

static inline ShelfData *shelf_drag_data(const unsigned char *path,size_t n) {
    if(!path||n<3||n>32768u) return NULL;
    int units=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)n,NULL,0);
    if(units<3||units>32768) return NULL;
    SIZE_T size=sizeof(DROPFILES)+(SIZE_T)(units+2)*sizeof(WCHAR);
    HGLOBAL payload=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,size);
    if(!payload) return NULL;
    DROPFILES *df=GlobalLock(payload);
    if(!df) {GlobalFree(payload);return NULL;}
    df->pFiles=sizeof(*df);df->fWide=TRUE;
    WCHAR *wide=(WCHAR *)((unsigned char *)df+sizeof(*df));
    int got=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)n,wide,units);
    int valid=got==units&&wide[1]==L':'&&wide[2]==L'\\';
    for(int k=0;k<units&&valid;k++) if(!wide[k]) valid=0;
    GlobalUnlock(payload);
    if(!valid) {GlobalFree(payload);return NULL;}
    ShelfData *s=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*s));
    if(!s) {GlobalFree(payload);return NULL;}
    s->iface.lpVtbl=&sd_vtable;s->refs=1;s->payload=payload;return s;
}
static inline int shelf_drag_run(HWND window,const unsigned char *path,size_t len) {
    if(FAILED(OleInitialize(NULL))) return 0;
    ShelfData *data=shelf_drag_data(path,len);
    ShelfSource *source=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*source));
    int result=0;
    if(data&&source) {
        source->iface.lpVtbl=&ss_vtable;source->refs=1;source->window=window;
        if(SetPropW(window,shelf_drag_prop,(HANDLE)source)) {
            DWORD effect=0;
            HRESULT hr=DoDragDrop(&data->iface,&source->iface,DROPEFFECT_COPY,&effect);
            if(GetPropW(window,shelf_drag_prop)==(HANDLE)source) RemovePropW(window,shelf_drag_prop);
            source->window=NULL;
            result=hr==DRAGDROP_S_DROP&&(effect&DROPEFFECT_COPY)?1:hr==DRAGDROP_S_CANCEL?2:0;
        }
        if(InterlockedCompareExchange(&source->refs,0,0)>1) shelf_pin_callback((const void *)(uintptr_t)&ss_release);
        IDropSource_Release(&source->iface);
    } else if(source) HeapFree(GetProcessHeap(),0,source);
    if(data) {
        if(InterlockedCompareExchange(&data->refs,0,0)>1) shelf_pin_callback((const void *)(uintptr_t)&sd_release);
        IDataObject_Release(&data->iface);
    }
    OleUninitialize();
    return result;
}
#endif
