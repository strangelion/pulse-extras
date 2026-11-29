/* Direct Win32 server-side UI Automation provider, independent of the MSAA
 * compatibility bridge. Each COM node holds a refcounted snapshot, never an
 * Island/Surface pointer. Child generations reject stale semantic bindings.
 * Windows API IDs/IIDs follow UIAutomationCore.h / Microsoft Learn.
 */
#ifndef PULSE_SHELF_NATIVE_UIA_H
#define PULSE_SHELF_NATIVE_UIA_H
#include "native_accessible.h"
#include <uiautomationcore.h>
#include <wchar.h>
/* Local constants avoid import-library dependencies for GUIDs and UIA core. */
static const IID su_simple_id={0xd6dd68d1,0x86fd,0x4332,{0x86,0x66,0x9a,0xbe,0xde,0xa2,0xd2,0x4c}};
static const IID su_fragment_id={0xf7063da8,0x8359,0x439c,{0x92,0x97,0xbb,0xc5,0x29,0x9a,0x7d,0x87}};
static const IID su_root_id={0x620ce2a5,0xab8f,0x40a9,{0x86,0xcb,0xde,0x3c,0x75,0x59,0x9b,0x58}};
static const IID su_invoke_id={0x54fcb24b,0xe18e,0x47a2,{0xb4,0xd3,0xec,0xcb,0xe7,0x75,0x99,0xa2}};
#define SHELF_UIA_ROOT_OBJECT (-25L)
#define SU_UNAVAILABLE ((HRESULT)0x80040201u)
#define SU_NOTENABLED ((HRESULT)0x80040200u)
enum {
    SU_INVOKE=10000, SU_FOCUS_EVENT=20005,
    SU_TYPE=30003,SU_NAME=30005,SU_FOCUSED=30008,SU_FOCUSABLE=30009,
    SU_ENABLED=30010,SU_AUTOMATION_ID=30011,SU_CONTROL=30016,SU_CONTENT=30017,
    SU_NATIVE_HANDLE=30020,SU_OFFSCREEN=30022,SU_FRAMEWORK=30024,SU_INVOKE_AVAILABLE=30031,
    SU_BUTTON=50000,SU_PANE=50033
};
typedef LRESULT (WINAPI *SuReturn)(HWND,WPARAM,LPARAM,IRawElementProviderSimple *);
typedef HRESULT (WINAPI *SuHost)(HWND,IRawElementProviderSimple **);
typedef HRESULT (WINAPI *SuEvent)(IRawElementProviderSimple *,EVENTID);
typedef HRESULT (WINAPI *SuStructure)(IRawElementProviderSimple *,enum StructureChangeType,int *,int);

typedef struct {
    IRawElementProviderSimple simple;
    IRawElementProviderFragment fragment;
    IRawElementProviderFragmentRoot root;
    IInvokeProvider invoke;
    LONG refs;
    ShelfAccess *access;
    LONG index; /* -1 root; otherwise child slot in captured snapshot */
    UINT_PTR generation;
} ShelfUia;

static IRawElementProviderSimpleVtbl su_simple_vtable;
static IRawElementProviderFragmentVtbl su_fragment_vtable;
static IRawElementProviderFragmentRootVtbl su_root_vtable;
static IInvokeProviderVtbl su_invoke_vtable;
static inline ShelfUia *su_from_simple(IRawElementProviderSimple *p) {return (ShelfUia *)(void *)p;}
static inline ShelfUia *su_from_fragment(IRawElementProviderFragment *p) {return (ShelfUia *)((char *)p - offsetof(ShelfUia,fragment));}
static inline ShelfUia *su_from_root(IRawElementProviderFragmentRoot *p) {return (ShelfUia *)((char *)p - offsetof(ShelfUia,root));}
static inline ShelfUia *su_from_invoke(IInvokeProvider *p) {return (ShelfUia *)((char *)p - offsetof(ShelfUia,invoke));}
_Static_assert(offsetof(ShelfUia,simple)==0,"UIA COM initial member");

static inline ULONG su_add(ShelfUia *p) {return (ULONG)InterlockedIncrement(&p->refs);}
static inline ULONG su_release(ShelfUia *p) {
    LONG n=InterlockedDecrement(&p->refs);
    if(!n) {
        ShelfAccess *a=p->access;
        HeapFree(GetProcessHeap(),0,p);
        InterlockedDecrement(&a->uia_nodes);
        IAccessible_Release(&a->iface);
    }
    return (ULONG)n;
}
static inline HRESULT su_qi(ShelfUia *p,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(IsEqualIID(iid,&IID_IUnknown)||IsEqualIID(iid,&su_simple_id))*out=&p->simple;
    else if(IsEqualIID(iid,&su_fragment_id))*out=&p->fragment;
    else if(p->index<0&&IsEqualIID(iid,&su_root_id))*out=&p->root;
    else if(p->index>=0&&IsEqualIID(iid,&su_invoke_id))*out=&p->invoke;
    else return E_NOINTERFACE;
    su_add(p);return S_OK;
}
#define SU_IUNKNOWN(prefix,iface,convert) \
static HRESULT STDMETHODCALLTYPE prefix##_qi(iface *p,REFIID iid,void **out){return su_qi(convert(p),iid,out);} \
static ULONG STDMETHODCALLTYPE prefix##_add(iface *p){return su_add(convert(p));} \
static ULONG STDMETHODCALLTYPE prefix##_release(iface *p){return su_release(convert(p));}
SU_IUNKNOWN(sus,IRawElementProviderSimple,su_from_simple)
SU_IUNKNOWN(suf,IRawElementProviderFragment,su_from_fragment)
SU_IUNKNOWN(sur,IRawElementProviderFragmentRoot,su_from_root)
SU_IUNKNOWN(sui,IInvokeProvider,su_from_invoke)
#undef SU_IUNKNOWN

/* Caller holds a snapshot read lock. Cap outstanding COM nodes per window. */
static inline ShelfUia *su_new(ShelfAccess *a,LONG index) {
    if(InterlockedIncrement(&a->uia_nodes)>128) {
        InterlockedDecrement(&a->uia_nodes);return NULL;
    }
    ShelfUia *p=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*p));
    if(!p){InterlockedDecrement(&a->uia_nodes);return NULL;}
    p->simple.lpVtbl=&su_simple_vtable;p->fragment.lpVtbl=&su_fragment_vtable;
    p->root.lpVtbl=&su_root_vtable;p->invoke.lpVtbl=&su_invoke_vtable;
    p->refs=1;p->access=a;p->index=index;p->generation=a->token;
    IAccessible_AddRef(&a->iface);return p;
}
static inline BOOL su_live(ShelfUia *p) {
    return p->access->window&&(p->index<0||(p->generation==p->access->token&&p->index<p->access->count));
}
static inline HRESULT su_out_fragment(ShelfAccess *a,LONG index,IRawElementProviderFragment **out) {
    ShelfUia *node=su_new(a,index);
    if(!node)return E_OUTOFMEMORY;
    *out=&node->fragment;return S_OK;
}
static inline void su_bool(VARIANT *v,BOOL b){V_VT(v)=VT_BOOL;V_BOOL(v)=b?VARIANT_TRUE:VARIANT_FALSE;}
static inline HRESULT su_string(VARIANT *v,const WCHAR *s){
    BSTR b=SysAllocString(s);if(!b)return E_OUTOFMEMORY;V_VT(v)=VT_BSTR;V_BSTR(v)=b;return S_OK;
}
static HRESULT STDMETHODCALLTYPE sus_options(IRawElementProviderSimple *p,enum ProviderOptions *out) {
    (void)p;if(!out)return E_POINTER;*out=ProviderOptions_ServerSideProvider;return S_OK;
}
static HRESULT STDMETHODCALLTYPE sus_pattern(IRawElementProviderSimple *self,PATTERNID id,IUnknown **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_simple(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);
    HRESULT hr=su_live(p)?S_OK:SU_UNAVAILABLE;
    if(SUCCEEDED(hr)&&p->index>=0&&id==SU_INVOKE){*out=(IUnknown *)&p->invoke;su_add(p);}
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE sus_property(IRawElementProviderSimple *self,PROPERTYID id,VARIANT *out) {
    if(!out)return E_POINTER;
    VariantInit(out);ShelfUia *p=su_from_simple(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);
    HRESULT hr=SU_UNAVAILABLE;
    if(su_live(p)) {
        ShelfChild *child=p->index<0?NULL:&a->child[p->index];
        hr=S_OK;
        switch(id) {
            case SU_NAME:hr=su_string(out,child?child->name:a->name);break;
            case SU_TYPE:sa_variant(out,child?SU_BUTTON:SU_PANE);break;
            case SU_ENABLED:su_bool(out,!child||child->enabled);break;
            case SU_CONTROL:case SU_CONTENT:su_bool(out,TRUE);break;
            case SU_FOCUSABLE:su_bool(out,!child||child->enabled);break;
            case SU_FOCUSED: {
                BOOL focused=a->focused;
                if(child)focused=focused&&child->focused;
                else for(LONG j=0;j<a->count;j++)if(a->child[j].focused)focused=FALSE;
                su_bool(out,focused);break;
            }
            case SU_OFFSCREEN:su_bool(out,FALSE);break;
            case SU_INVOKE_AVAILABLE:su_bool(out,child!=NULL);break;
            case SU_FRAMEWORK:hr=su_string(out,L"Win32");break;
            case SU_NATIVE_HANDLE:sa_variant(out,child?0:(LONG)(LONG_PTR)a->window);break;
            case SU_AUTOMATION_ID: {
                WCHAR name[32];
                if(child){swprintf(name,32,L"SmartShelf.%ld",child->action);hr=su_string(out,name);}
                else hr=su_string(out,L"SmartShelf.Root");
                break;
            }
            default:break; /* VT_EMPTY delegates unsupported properties */
        }
    }
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE sus_host(IRawElementProviderSimple *self,IRawElementProviderSimple **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_simple(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);
    BOOL live=su_live(p);HWND window=p->index<0?a->window:NULL;
    HMODULE core=a->uia;
    ReleaseSRWLockShared(&a->lock);
    if(!live)return SU_UNAVAILABLE;
    if(!window||!core)return S_OK;
    SuHost fn=(SuHost)(void *)GetProcAddress(core,"UiaHostProviderFromHwnd");
    return fn?fn(window,out):E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE suf_nav(IRawElementProviderFragment *self,enum NavigateDirection dir,IRawElementProviderFragment **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_fragment(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);
    HRESULT hr=SU_UNAVAILABLE;
    if(su_live(p)) {
        LONG next=-2;hr=S_OK;
        if(p->index<0) {
            if(a->count&&dir==NavigateDirection_FirstChild)next=0;
            if(a->count&&dir==NavigateDirection_LastChild)next=a->count-1;
        } else {
            if(dir==NavigateDirection_Parent)next=-1;
            if(dir==NavigateDirection_NextSibling&&p->index+1<a->count)next=p->index+1;
            if(dir==NavigateDirection_PreviousSibling&&p->index>0)next=p->index-1;
        }
        if(next!=-2)hr=su_out_fragment(a,next,out);
    }
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE suf_runtime(IRawElementProviderFragment *self,SAFEARRAY **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_fragment(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);
    BOOL live=su_live(p);LONG idx=p->index;uint64_t generation=(uint64_t)p->generation;
    LONG action=live&&idx>=0?a->child[idx].action:0;
    ReleaseSRWLockShared(&a->lock);
    if(!live)return SU_UNAVAILABLE;
    if(idx<0)return S_OK; /* HWND provider root ID is supplied by UIA */
    LONG ids[4]={3,(LONG)(uint32_t)generation,(LONG)(uint32_t)(generation>>32),action+1};
    SAFEARRAY *array=SafeArrayCreateVector(VT_I4,0,4);
    if(!array)return E_OUTOFMEMORY;
    for(LONG j=0;j<4;j++) {
        HRESULT hr=SafeArrayPutElement(array,&j,&ids[j]);
        if(FAILED(hr)){SafeArrayDestroy(array);return hr;}
    }
    *out=array;return S_OK;
}
static HRESULT STDMETHODCALLTYPE suf_bounds(IRawElementProviderFragment *self,struct UiaRect *out) {
    if(!out)return E_POINTER;
    ZeroMemory(out,sizeof(*out));ShelfUia *p=su_from_fragment(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);
    BOOL live=su_live(p);
    RECT r=live&&p->index>=0?a->child[p->index].rect:a->rect;
    ReleaseSRWLockShared(&a->lock);
    if(!live)return SU_UNAVAILABLE;
    out->left=r.left;out->top=r.top;out->width=r.right-r.left;out->height=r.bottom-r.top;return S_OK;
}
static HRESULT STDMETHODCALLTYPE suf_embedded(IRawElementProviderFragment *self,SAFEARRAY **out) {
    (void)self;if(!out)return E_POINTER;*out=NULL;return S_OK;
}
static HRESULT su_post(ShelfUia *p,UINT msg) {
    ShelfAccess *a=p->access;AcquireSRWLockShared(&a->lock);
    HRESULT hr=SU_UNAVAILABLE;
    if(su_live(p)) {
        if(p->index<0)hr=msg==SHELF_A11Y_FOCUS&&PostMessageW(a->window,msg,a->token,-1)?S_OK:E_ACCESSDENIED;
        else if(!a->child[p->index].enabled)hr=SU_NOTENABLED;
        else hr=PostMessageW(a->window,msg,a->token,a->child[p->index].action)?S_OK:E_FAIL;
    }
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE suf_focus(IRawElementProviderFragment *p){return su_post(su_from_fragment(p),SHELF_A11Y_FOCUS);}
static HRESULT STDMETHODCALLTYPE suf_root(IRawElementProviderFragment *self,IRawElementProviderFragmentRoot **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_fragment(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);HRESULT hr=SU_UNAVAILABLE;
    if(su_live(p)) {
        ShelfUia *root=su_new(a,-1);
        if(root){*out=&root->root;hr=S_OK;}else hr=E_OUTOFMEMORY;
    }
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE sur_point(IRawElementProviderFragmentRoot *self,double x,double y,IRawElementProviderFragment **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_root(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);HRESULT hr=SU_UNAVAILABLE;
    if(su_live(p)) {
        RECT r=a->rect;hr=S_OK;
        if(x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom) {
            LONG index=-1;
            for(LONG j=0;j<a->count;j++) {
                r=a->child[j].rect;
                if(x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom){index=j;break;}
            }
            hr=su_out_fragment(a,index,out);
        }
    }
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE sur_focus(IRawElementProviderFragmentRoot *self,IRawElementProviderFragment **out) {
    if(!out)return E_POINTER;
    *out=NULL;ShelfUia *p=su_from_root(self);ShelfAccess *a=p->access;
    AcquireSRWLockShared(&a->lock);HRESULT hr=SU_UNAVAILABLE;
    if(su_live(p)) {
        hr=S_OK;
        if(a->focused) {
            LONG index=-1;
            for(LONG j=0;j<a->count;j++)if(a->child[j].focused){index=j;break;}
            hr=su_out_fragment(a,index,out);
        }
    }
    ReleaseSRWLockShared(&a->lock);return hr;
}
static HRESULT STDMETHODCALLTYPE sui_action(IInvokeProvider *p){return su_post(su_from_invoke(p),SHELF_A11Y_INVOKE);}
static IRawElementProviderSimpleVtbl su_simple_vtable={sus_qi,sus_add,sus_release,sus_options,sus_pattern,sus_property,sus_host};
static IRawElementProviderFragmentVtbl su_fragment_vtable={suf_qi,suf_add,suf_release,suf_nav,suf_runtime,suf_bounds,suf_embedded,suf_focus,suf_root};
static IRawElementProviderFragmentRootVtbl su_root_vtable={sur_qi,sur_add,sur_release,sur_point,sur_focus};
static IInvokeProviderVtbl su_invoke_vtable={sui_qi,sui_add,sui_release,sui_action};

static inline ShelfUia *shelf_uia_root(ShelfAccess *a) {
    if(!a)return NULL;
    AcquireSRWLockExclusive(&a->lock);
    if(!a->uia&&a->window)a->uia=LoadLibraryExW(L"uiautomationcore.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    ShelfUia *p=a->window&&a->uia?su_new(a,-1):NULL;
    ReleaseSRWLockExclusive(&a->lock);return p;
}
static inline LRESULT shelf_uia_result(ShelfAccess *a,HWND w,WPARAM wp,LPARAM lp) {
    ShelfUia *p=shelf_uia_root(a);if(!p)return 0;
    SuReturn fn=(SuReturn)(void *)GetProcAddress(p->access->uia,"UiaReturnRawElementProvider");
    LRESULT result=fn?fn(w,wp,lp,&p->simple):0;
    su_release(p);return result;
}
static inline void shelf_uia_notify(ShelfAccess *a) {
    if(!a)return;
    AcquireSRWLockExclusive(&a->lock);
    uint32_t events=a->pending_events;a->pending_events=0;
    ShelfUia *root=events&&a->window&&a->uia?su_new(a,-1):NULL,*focused=NULL;
    if(root&&(events&2u)&&a->focused) {
        LONG idx=-1;
        for(LONG j=0;j<a->count;j++)if(a->child[j].focused){idx=j;break;}
        focused=su_new(a,idx);
    }
    ReleaseSRWLockExclusive(&a->lock);
    if(root) {
        HMODULE core=root->access->uia;
        if(events&1u) {
            SuStructure fn=(SuStructure)(void *)GetProcAddress(core,"UiaRaiseStructureChangedEvent");
            if(fn)(void)fn(&root->simple,StructureChangeType_ChildrenInvalidated,NULL,0);
        }
        if(focused) {
            SuEvent fn=(SuEvent)(void *)GetProcAddress(core,"UiaRaiseAutomationEvent");
            if(fn)(void)fn(&focused->simple,SU_FOCUS_EVENT);
            su_release(focused);
        }
        su_release(root);
    }
}
#endif
