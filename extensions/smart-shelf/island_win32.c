/* Independent opt-in native island. OLE file references only; no file
 * contents, virtual-file extraction, shell execution or move operations. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <commctrl.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include "native_visuals.h"

#define LIMIT 256u
#define BYTES (512u*1024u)
typedef struct { const unsigned char *data; uint32_t length; } View;
typedef void (*Event)(void *,uint32_t);
typedef int (*Drop)(void *,const View *,size_t);
typedef struct {
    HWND window; void *target,*user; Event event; Drop drop;
    uint32_t count,selected,expanded,drop_ready;
    ShelfTrack expansion,opacity;
} Island;
typedef struct {
    IDropTarget iface;
    LONG refs;
    Island *owner;
} Target;
_Static_assert(sizeof(View)==16 && offsetof(View,length)==8,"view ABI");
static const UINT_PTR island_timer=91;
static const UINT_PTR subclass_id=92;

static void retain_module(void) {
    HMODULE module=NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                       (LPCWSTR)(uintptr_t)&retain_module,&module);
}
/* Initial member conversion is defined by C; CONTAINING_RECORD in the
 * platform headers can evaluate a null member expression under sanitizers. */
_Static_assert(offsetof(Target,iface)==0,"IDropTarget must be initial member");
static Target *target(IDropTarget *p) { return (Target *)(void *)p; }
static HRESULT STDMETHODCALLTYPE query(IDropTarget *p,REFIID iid,void **out) {
    if(!out) return E_POINTER;
    *out=NULL;
    if(!IsEqualIID(iid,&IID_IUnknown)&&!IsEqualIID(iid,&IID_IDropTarget)) return E_NOINTERFACE;
    *out=p; IDropTarget_AddRef(p); return S_OK;
}
static ULONG STDMETHODCALLTYPE addref(IDropTarget *p) {
    return (ULONG)InterlockedIncrement(&target(p)->refs);
}
static ULONG STDMETHODCALLTYPE release(IDropTarget *p) {
    Target *t=target(p);
    LONG n=InterlockedDecrement(&t->refs);
    if(!n) HeapFree(GetProcessHeap(),0,t);
    return (ULONG)n;
}
static FORMATETC file_format(void) {
    FORMATETC f={CF_HDROP,NULL,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    return f;
}
static HRESULT STDMETHODCALLTYPE enter(IDropTarget *p,IDataObject *obj,DWORD keys,POINTL pt,DWORD *effect) {
    (void)keys;(void)pt;
    if(!effect) return E_POINTER;
    Island *owner=target(p)->owner;
    FORMATETC f=file_format();
    *effect=owner&&owner->drop_ready&&obj&&(*effect&DROPEFFECT_COPY)&&
        IDataObject_QueryGetData(obj,&f)==S_OK?DROPEFFECT_COPY:DROPEFFECT_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE over(IDropTarget *p,DWORD keys,POINTL pt,DWORD *effect) {
    (void)keys;(void)pt;
    if(!effect) return E_POINTER;
    Island *owner=target(p)->owner;
    *effect=owner&&owner->drop_ready&&(*effect&DROPEFFECT_COPY)?DROPEFFECT_COPY:DROPEFFECT_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE leave(IDropTarget *p) { (void)p;return S_OK; }
static HRESULT STDMETHODCALLTYPE drop_files(IDropTarget *p,IDataObject *obj,DWORD keys,POINTL pt,DWORD *effect) {
    (void)keys;(void)pt;
    if(!effect) return E_POINTER;
    DWORD allowed=*effect;
    *effect=DROPEFFECT_NONE;
    Target *t=target(p);
    if(!t->owner||!t->owner->drop_ready||!obj||!(allowed&DROPEFFECT_COPY)) return S_OK;
    IDropTarget_AddRef(p);
    FORMATETC f=file_format();
    STGMEDIUM st={0};
    if(FAILED(IDataObject_GetData(obj,&f,&st))) { IDropTarget_Release(p); return S_OK; }
    if(st.tymed==TYMED_HGLOBAL&&st.hGlobal) {
        HDROP h=(HDROP)st.hGlobal;
        UINT n=DragQueryFileW(h,0xffffffffu,NULL,0);
        if(n&&n<=LIMIT) {
            View *views=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,n*sizeof(*views));
            WCHAR *wide=HeapAlloc(GetProcessHeap(),0,32769u*sizeof(WCHAR));
            unsigned char *utf8=HeapAlloc(GetProcessHeap(),0,BYTES);
            size_t used=0;
            UINT i=0;
            if(views&&wide&&utf8) for(;i<n;i++) {
                UINT len=DragQueryFileW(h,i,NULL,0);
                if(!len||len>32768u||DragQueryFileW(h,i,wide,len+1)!=len) break;
                int need=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,(int)len,NULL,0,NULL,NULL);
                if(need<=0||(size_t)need>32768u||(size_t)need>BYTES-used) break;
                if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,(int)len,(char *)utf8+used,need,NULL,NULL)!=need) break;
                views[i]=(View){utf8+used,(uint32_t)need};
                used+=(size_t)need;
            }
            /* GetData can pump messages. Re-read the weak owner after COM
               calls; invoke once only with a complete bounded batch. */
            Island *owner=t->owner;
            if(i==n&&owner&&owner->drop_ready&&owner->drop) {
                Drop cb=owner->drop;void *user=owner->user;
                if(cb(user,views,n)) *effect=DROPEFFECT_COPY;
            }
            if(utf8) HeapFree(GetProcessHeap(),0,utf8);
            if(wide) HeapFree(GetProcessHeap(),0,wide);
            if(views) HeapFree(GetProcessHeap(),0,views);
        }
    }
    ReleaseStgMedium(&st);
    IDropTarget_Release(p);
    return S_OK;
}
static IDropTargetVtbl vtable={query,addref,release,enter,over,leave,drop_files};
static int attach(Island *s,HWND w) {
    HRESULT hr=OleInitialize(NULL);
    if(FAILED(hr)) return 0;
    Target *t=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*t));
    if(!t) { OleUninitialize();return 0; }
    t->iface.lpVtbl=&vtable;t->refs=1;t->owner=s;
    if(FAILED(RegisterDragDrop(w,&t->iface))) {
        IDropTarget_Release(&t->iface);OleUninitialize();return 0;
    }
    s->target=t;return 1;
}
static void detach(Island *s,HWND w) {
    Target *t=s->target;
    if(!t) return;
    s->target=NULL;t->owner=NULL;
    HRESULT hr=RevokeDragDrop(w);
    /* External COM clients may keep references even after successful revoke.
       Their vtable must remain mapped, but they cannot reach the instance. */
    if(FAILED(hr)||InterlockedCompareExchange(&t->refs,0,0)>1) retain_module();
    IDropTarget_Release(&t->iface);
    OleUninitialize();
}
static int scaled(HWND w,int dip) {
    return shelf_dpi_scale(w,dip);
}
static void resize(Island *s,HWND w) {
    RECT r;MONITORINFO mi={.cbSize=sizeof(mi)};
    if(!GetWindowRect(w,&r)||!GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&mi)) return;
    float p=shelf_unit(s->expansion.current);
    int width=scaled(w,220+(int)(140.0f*p+0.5f));
    int height=scaled(w,42+(int)(98.0f*p+0.5f));
    int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
    if(width>aw) width=aw;
    if(height>ah) height=ah;
    int x=(int)(mi.rcWork.left+(aw-width)/2);
    int y=mi.rcWork.top;
    if(r.left==x&&r.top==y&&r.right-r.left==width&&r.bottom-r.top==height&&GetWindowRgnBox(w,&r)!=ERROR) return;
    SetWindowPos(w,NULL,x,y,width,height,SWP_NOACTIVATE|SWP_NOZORDER);
    HRGN region=CreateRoundRectRgn(0,0,width+1,height+1,scaled(w,24),scaled(w,24));
    if(region&&!SetWindowRgn(w,region,TRUE)) DeleteObject(region);
}
static void paint(Island *s,HWND w) {
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    if(!dc) return;
    RECT rc;GetClientRect(w,&rc);
    ShelfPaint buffer=shelf_begin_buffer(dc,rc.right,rc.bottom);
    dc=buffer.dc;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    HBRUSH bg=CreateSolidBrush(high?GetSysColor(COLOR_WINDOW):RGB(28,35,45));
    if(bg) { FillRect(dc,&rc,bg);DeleteObject(bg); }
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,high?GetSysColor(COLOR_WINDOWTEXT):RGB(240,244,250));
    HFONT font=shelf_font(w,14);
    HGDIOBJ old=SelectObject(dc,font?(HGDIOBJ)font:GetStockObject(DEFAULT_GUI_FONT));
    WCHAR text[128];
    swprintf(text,128,L"Smart Shelf  |  %u items",s->count);
    RECT top=rc;top.bottom=scaled(w,42);
    DrawTextW(dc,text,-1,&top,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    if(s->expansion.current>0.0f) {
        swprintf(text,128,L"%u selected  |  %ls",s->selected,s->target&&s->drop_ready?L"Drop files to tray":L"Drop unavailable");
        RECT info=rc;info.top=scaled(w,42);info.bottom=scaled(w,84);
        DrawTextW(dc,text,-1,&info,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        if(rc.bottom>=scaled(w,112)) {
            RECT actions=rc;actions.top=scaled(w,84);
            DrawTextW(dc,L"Open wheel  |  Close",-1,&actions,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        }
    }
    SelectObject(dc,old);if(font) DeleteObject(font);
    shelf_end_buffer(&buffer);EndPaint(w,&ps);
}
static void animate(Island *s,HWND w) {
    uint64_t now=GetTickCount64();
    if(!shelf_motion_enabled()) {
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,1.0f);
    }
    (void)shelf_advance(&s->expansion,now,210);
    (void)shelf_advance(&s->opacity,now,150);
    resize(s,w);
    SetLayeredWindowAttributes(w,0,(BYTE)(170.0f+85.0f*shelf_unit(s->opacity.current)),LWA_ALPHA);
    InvalidateRect(w,NULL,FALSE);
    if(!s->expansion.active&&!s->opacity.active) KillTimer(w,island_timer);
}
static void schedule(Island *s,HWND w) {
    if((s->expansion.active||s->opacity.active)&&!SetTimer(w,island_timer,16,NULL)) {
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,1.0f);
    }
    animate(s,w);
}
static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    Island *s=(Island *)data;
    switch(msg) {
        case WM_PAINT:paint(s,w);return 0;
        case WM_ERASEBKGND:return 1;
        case WM_TIMER:
            if(wp==island_timer) {animate(s,w);return 0;}
            break;
        case WM_LBUTTONUP: {
            int y=(short)HIWORD(lp);
            if(!s->expanded||y<scaled(w,42)) {
                s->expanded=!s->expanded;
                shelf_retarget(&s->expansion,s->expanded?1.0f:0.0f,GetTickCount64(),210,shelf_motion_enabled());
                schedule(s,w);
            } else if(y>=scaled(w,84)&&!s->expansion.active) {
                RECT rc;GetClientRect(w,&rc);
                if((short)LOWORD(lp)>=rc.right/2) {DestroyWindow(w);return 0;}
                if(s->event) {Event cb=s->event;void *user=s->user;cb(user,1);}
            }
            return 0;
        }
        case WM_KEYDOWN:
            if(wp==VK_ESCAPE) {DestroyWindow(w);return 0;}break;
        case WM_DPICHANGED:case WM_DISPLAYCHANGE:case WM_SETTINGCHANGE:
            animate(s,w);return 0;
        case WM_CLOSE:DestroyWindow(w);return 0;
        case WM_NCDESTROY:
            KillTimer(w,island_timer);
            s->window=NULL;
            RemoveWindowSubclass(w,proc,id);
            detach(s,w);
            break;
        default:break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}
int shelf_island_close(Island *s) {
    s->event=NULL;s->drop=NULL;s->drop_ready=0;
    if(!s->window) return 1;
    HWND w=s->window;
    KillTimer(w,island_timer);
    detach(s,w);
    if(DestroyWindow(w)||!IsWindow(w)) {s->window=NULL;return 1;}
    retain_module();ShowWindow(w,SW_HIDE);return 0;
}
int shelf_island_open(Island *s) {
    if(s->window) return 1;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,L"STATIC",L"Smart Shelf Island",
        WS_POPUP,0,0,220,42,NULL,NULL,NULL,NULL);
    if(!w) return 0;
    s->window=w;s->expanded=0;
    shelf_snap(&s->expansion,0.0f);shelf_snap(&s->opacity,0.0f);
    if(!SetWindowSubclass(w,proc,subclass_id,(DWORD_PTR)s)) {
        DestroyWindow(w);s->window=NULL;return 0;
    }
    POINT cursor;
    if(GetCursorPos(&cursor)) SetWindowPos(w,NULL,cursor.x,cursor.y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
    resize(s,w);
    if(s->drop_ready) (void)attach(s,w);
    shelf_retarget(&s->opacity,1.0f,GetTickCount64(),150,shelf_motion_enabled());
    schedule(s,w);ShowWindow(w,SW_SHOWNOACTIVATE);UpdateWindow(w);
    return s->window!=NULL;
}
void shelf_island_update(Island *s) {
    if(s->window) InvalidateRect(s->window,NULL,FALSE);
}
