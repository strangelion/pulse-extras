/* MSAA compatibility and shared snapshot backing the direct UIA provider.
 * COM retains snapshots, never native instance pointers. Owner validates tokens. */
#ifndef PULSE_SHELF_ACCESSIBLE_H
#define PULSE_SHELF_ACCESSIBLE_H
#include <oleacc.h>
#include <oleauto.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define SHELF_A11Y_INVOKE (WM_APP+0x312)
#define SHELF_A11Y_FOCUS (WM_APP+0x313)
#define SHELF_A11Y_NOTIFY (WM_APP+0x314)
#define SHELF_A11Y_MAX 33
typedef struct { WCHAR name[64]; RECT rect; LONG action; BOOL enabled,focused; } ShelfChild;
typedef struct {
    IAccessible iface;
    LONG refs;
    SRWLOCK lock;
    HWND window;
    UINT_PTR token;
    RECT rect;
    WCHAR name[64];
    LONG count;
    BOOL focused;
    HMODULE uia;
    LONG uia_nodes;
    uint32_t pending_events;
    ShelfChild child[SHELF_A11Y_MAX];
} ShelfAccess;
_Static_assert(offsetof(ShelfAccess,iface)==0,"accessible initial member");
static volatile LONG64 sa_serial=0;
static inline ShelfAccess *sa_self(IAccessible *p) {return (ShelfAccess *)(void *)p;}
static inline int sa_id(VARIANT v,LONG count) {return V_VT(&v)==VT_I4&&V_I4(&v)>=0&&V_I4(&v)<=count?(int)V_I4(&v):-1;}
static inline void sa_variant(VARIANT *v,LONG value) {VariantInit(v);V_VT(v)=VT_I4;V_I4(v)=value;}
static HRESULT STDMETHODCALLTYPE sa_qi(IAccessible *p,REFIID iid,void **out) {
    if(!out)return E_POINTER;*out=NULL;
    if(!IsEqualIID(iid,&IID_IUnknown)&&!IsEqualIID(iid,&IID_IDispatch)&&!IsEqualIID(iid,&IID_IAccessible)) return E_NOINTERFACE;
    *out=p;IAccessible_AddRef(p);return S_OK;
}
static ULONG STDMETHODCALLTYPE sa_add(IAccessible *p) {return (ULONG)InterlockedIncrement(&sa_self(p)->refs);}
static ULONG STDMETHODCALLTYPE sa_release(IAccessible *p) {ShelfAccess *a=sa_self(p);LONG n=InterlockedDecrement(&a->refs);if(!n){if(a->uia)FreeLibrary(a->uia);HeapFree(GetProcessHeap(),0,a);}return (ULONG)n;}
static HRESULT STDMETHODCALLTYPE sa_tic(IAccessible *p,UINT *out) {(void)p;if(!out)return E_POINTER;*out=0;return S_OK;}
static HRESULT STDMETHODCALLTYPE sa_ti(IAccessible *p,UINT i,LCID l,ITypeInfo **out) {(void)p;(void)i;(void)l;if(out)*out=NULL;return E_NOTIMPL;}
static HRESULT STDMETHODCALLTYPE sa_names(IAccessible *p,REFIID r,LPOLESTR *n,UINT c,LCID l,DISPID *out) {(void)p;(void)r;(void)n;(void)c;(void)l;(void)out;return DISP_E_UNKNOWNNAME;}
static HRESULT STDMETHODCALLTYPE sa_invoke(IAccessible *p,DISPID d,REFIID r,LCID l,WORD f,DISPPARAMS *a,VARIANT *v,EXCEPINFO *e,UINT *u) {(void)p;(void)d;(void)r;(void)l;(void)f;(void)a;(void)v;(void)e;(void)u;return DISP_E_MEMBERNOTFOUND;}
static HRESULT STDMETHODCALLTYPE sa_parent(IAccessible *p,IDispatch **out) {(void)p;if(!out)return E_POINTER;*out=NULL;return S_FALSE;}
static HRESULT STDMETHODCALLTYPE sa_count(IAccessible *p,LONG *out) {if(!out)return E_POINTER;ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);*out=a->count;ReleaseSRWLockShared(&a->lock);return S_OK;}
static HRESULT STDMETHODCALLTYPE sa_child(IAccessible *p,VARIANT v,IDispatch **out) {(void)p;(void)v;if(!out)return E_POINTER;*out=NULL;return S_FALSE;}
static HRESULT STDMETHODCALLTYPE sa_name(IAccessible *p,VARIANT v,BSTR *out) {
    if(!out)return E_POINTER;*out=NULL;ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);
    int id=sa_id(v,a->count);if(id>=0&&a->window)*out=SysAllocString(id?a->child[id-1].name:a->name);
    ReleaseSRWLockShared(&a->lock);return id<0?E_INVALIDARG:*out?S_OK:S_FALSE;
}
static HRESULT STDMETHODCALLTYPE sa_no_text(IAccessible *p,VARIANT v,BSTR *out) {(void)p;(void)v;if(!out)return E_POINTER;*out=NULL;return S_FALSE;}
static HRESULT STDMETHODCALLTYPE sa_role(IAccessible *p,VARIANT v,VARIANT *out) {
    if(!out)return E_POINTER;ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);int id=sa_id(v,a->count);ReleaseSRWLockShared(&a->lock);
    if(id<0)return E_INVALIDARG;sa_variant(out,id?ROLE_SYSTEM_PUSHBUTTON:ROLE_SYSTEM_PANE);return S_OK;
}
static HRESULT STDMETHODCALLTYPE sa_state(IAccessible *p,VARIANT v,VARIANT *out) {
    if(!out)return E_POINTER;ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);int id=sa_id(v,a->count);
    LONG state=!a->window?STATE_SYSTEM_UNAVAILABLE|STATE_SYSTEM_INVISIBLE:STATE_SYSTEM_FOCUSABLE;
    if(id>0) {ShelfChild *c=&a->child[id-1];if(!c->enabled)state|=STATE_SYSTEM_UNAVAILABLE;if(c->focused)state|=STATE_SYSTEM_FOCUSED;}
    ReleaseSRWLockShared(&a->lock);if(id<0)return E_INVALIDARG;sa_variant(out,state);return S_OK;
}
static HRESULT STDMETHODCALLTYPE sa_topic(IAccessible *p,BSTR *out,VARIANT v,LONG *id) {(void)p;(void)v;if(out)*out=NULL;if(id)*id=-1;return S_FALSE;}
static HRESULT STDMETHODCALLTYPE sa_focus(IAccessible *p,VARIANT *out) {
    if(!out)return E_POINTER;ShelfAccess *a=sa_self(p);LONG id=0;AcquireSRWLockShared(&a->lock);
    for(LONG j=0;j<a->count;j++)if(a->child[j].focused){id=j+1;break;}
    ReleaseSRWLockShared(&a->lock);sa_variant(out,id);return S_OK;
}
static HRESULT STDMETHODCALLTYPE sa_default(IAccessible *p,VARIANT v,BSTR *out) {
    if(!out)return E_POINTER;*out=NULL;ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);
    int id=sa_id(v,a->count);if(id>0&&a->window&&a->child[id-1].enabled)*out=SysAllocString(L"Activate");
    ReleaseSRWLockShared(&a->lock);return *out?S_OK:S_FALSE;
}
static HRESULT sa_post(IAccessible *p,VARIANT v,UINT msg) {
    ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);int id=sa_id(v,a->count);
    BOOL ok=id>0&&a->window&&a->child[id-1].enabled&&PostMessageW(a->window,msg,a->token,a->child[id-1].action);
    ReleaseSRWLockShared(&a->lock);return ok?S_OK:E_ACCESSDENIED;
}
static HRESULT STDMETHODCALLTYPE sa_select(IAccessible *p,LONG flags,VARIANT v) {
    if(!(flags&(SELFLAG_TAKEFOCUS|SELFLAG_TAKESELECTION)))return E_INVALIDARG;
    return sa_post(p,v,SHELF_A11Y_FOCUS);
}
static HRESULT STDMETHODCALLTYPE sa_location(IAccessible *p,LONG *x,LONG *y,LONG *w,LONG *h,VARIANT v) {
    if(!x||!y||!w||!h)return E_POINTER;
    ShelfAccess *a=sa_self(p);AcquireSRWLockShared(&a->lock);int id=sa_id(v,a->count);
    RECT r=id>0?a->child[id-1].rect:a->rect;BOOL valid=a->window!=NULL;
    ReleaseSRWLockShared(&a->lock);if(id<0||!valid)return E_INVALIDARG;
    *x=r.left;*y=r.top;*w=r.right-r.left;*h=r.bottom-r.top;return S_OK;
}
static HRESULT STDMETHODCALLTYPE sa_nav(IAccessible *p,LONG dir,VARIANT start,VARIANT *out) {
    if(!out)return E_POINTER;VariantInit(out);ShelfAccess *a=sa_self(p);
    AcquireSRWLockShared(&a->lock);int id=sa_id(start,a->count);LONG next=0;
    if(id>=0) {
        if(dir==NAVDIR_FIRSTCHILD&&id==0)next=1;
        else if(dir==NAVDIR_LASTCHILD&&id==0)next=a->count;
        else if(dir==NAVDIR_NEXT&&id>0)next=id+1;
        else if(dir==NAVDIR_PREVIOUS&&id>1)next=id-1;
    }
    if(next>a->count)next=0;
    ReleaseSRWLockShared(&a->lock);if(!next)return S_FALSE;sa_variant(out,next);return S_OK;
}
static HRESULT STDMETHODCALLTYPE sa_hit(IAccessible *p,LONG x,LONG y,VARIANT *out) {
    if(!out)return E_POINTER;VariantInit(out);ShelfAccess *a=sa_self(p);POINT point={x,y};LONG id=0;
    AcquireSRWLockShared(&a->lock);BOOL inside=a->window&&PtInRect(&a->rect,point);
    if(inside)for(LONG j=0;j<a->count;j++)if(PtInRect(&a->child[j].rect,point)){id=j+1;break;}
    ReleaseSRWLockShared(&a->lock);if(!inside)return S_FALSE;sa_variant(out,id);return S_OK;
}
static HRESULT STDMETHODCALLTYPE sa_action(IAccessible *p,VARIANT v) {return sa_post(p,v,SHELF_A11Y_INVOKE);}
static HRESULT STDMETHODCALLTYPE sa_put(IAccessible *p,VARIANT v,BSTR s) {(void)p;(void)v;(void)s;return E_NOTIMPL;}
static IAccessibleVtbl sa_vtable={sa_qi,sa_add,sa_release,sa_tic,sa_ti,sa_names,sa_invoke,
    sa_parent,sa_count,sa_child,sa_name,sa_no_text,sa_no_text,sa_role,sa_state,sa_no_text,sa_topic,sa_no_text,
    sa_focus,sa_focus,sa_default,sa_select,sa_location,sa_nav,sa_hit,sa_action,sa_put,sa_put};
static inline ShelfAccess *shelf_access_create(HWND window) {
    ShelfAccess *a=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*a));if(!a)return NULL;
    a->iface.lpVtbl=&sa_vtable;a->refs=1;InitializeSRWLock(&a->lock);a->window=window;
    a->token=(UINT_PTR)InterlockedIncrement64(&sa_serial);return a;
}
static inline void shelf_access_publish(ShelfAccess *a,HWND window,const WCHAR *name,const ShelfChild *children,LONG count) {
    if(!a||count<0||count>SHELF_A11Y_MAX)return;
    RECT rect={0};GetWindowRect(window,&rect);
    AcquireSRWLockExclusive(&a->lock);
    BOOL focused=GetFocus()==window;
    BOOL structure=a->count!=count||lstrcmpW(a->name,name)!=0;
    BOOL focus_changed=a->focused!=focused;
    for(LONG j=0;j<count;j++) {
        if(j>=a->count||a->child[j].action!=children[j].action||
           a->child[j].enabled!=children[j].enabled||lstrcmpW(a->child[j].name,children[j].name)!=0) structure=TRUE;
        if(j>=a->count||a->child[j].focused!=children[j].focused) focus_changed=TRUE;
    }
    if(structure)a->token=(UINT_PTR)InterlockedIncrement64(&sa_serial);
    a->rect=rect;a->count=count;a->focused=focused;lstrcpynW(a->name,name,64);
    if(count)memcpy(a->child,children,(size_t)count*sizeof(*children));
    uint32_t previous=a->pending_events;
    if(a->uia) a->pending_events|=(structure?1u:0u)|(focus_changed?2u:0u);
    if(!previous&&a->pending_events&&!PostMessageW(window,SHELF_A11Y_NOTIFY,0,0))a->pending_events=0;
    ReleaseSRWLockExclusive(&a->lock);
}
static inline LRESULT shelf_access_result(ShelfAccess *a,WPARAM wp) {
    return a?LresultFromObject(&IID_IAccessible,wp,(IUnknown *)&a->iface):0;
}
static inline int shelf_access_valid(ShelfAccess *a,WPARAM wp) {
    if(!a)return 0;
    AcquireSRWLockShared(&a->lock);int valid=a->window&&wp==a->token;ReleaseSRWLockShared(&a->lock);return valid;
}
static inline void shelf_access_close(ShelfAccess **slot) {
    ShelfAccess *a=*slot;if(!a)return;*slot=NULL;
    AcquireSRWLockExclusive(&a->lock);a->window=NULL;a->count=0;a->pending_events=0;ReleaseSRWLockExclusive(&a->lock);
    if(InterlockedCompareExchange(&a->refs,0,0)>1) {
        HMODULE h=NULL;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,(LPCWSTR)(uintptr_t)&sa_release,&h);
    }
    IAccessible_Release(&a->iface);
}
#endif
