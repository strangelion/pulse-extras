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
#include "native_drag.h"
#include "native_accessible.h"
#include "native_uia.h"

#define LIMIT 256u
#define BYTES (512u*1024u)
typedef struct { const unsigned char *data; uint32_t length; } View;
typedef void (*Event)(void *,uint32_t);
typedef int (*Drop)(void *,const View *,size_t);
typedef struct {
    HWND window; void *target,*user; Event event; Drop drop;
    uint32_t count,selected,expanded,drop_ready;
    ShelfTrack expansion,opacity;
    ShelfVisual visual;uint32_t feedback;ShelfTrack feedback_track;
    uint32_t hotkey_registered,drag_active,focus_part;
    uint32_t recording,registered_key,registered_mods,closing,task_active;
    ShelfTrack task_phase;
    uint32_t drag_ready,drag_armed,dragging;
    POINT drag_start;
    ShelfAccess *access;
} Island;
typedef struct {
    IDropTarget iface;
    LONG refs;
    Island *owner;
} Target;
_Static_assert(sizeof(View)==16 && offsetof(View,length)==8,"view ABI");
static const UINT_PTR island_timer=91;
static const UINT_PTR subclass_id=92;
static const int hotkey_id=94;
static void signal_feedback(Island *,uint32_t);
static void hotkey(Island *,HWND);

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
    owner=target(p)->owner;
    if(owner) {owner->drag_active=*effect==DROPEFFECT_COPY;signal_feedback(owner,owner->drag_active?1u:3u);}
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE over(IDropTarget *p,DWORD keys,POINTL pt,DWORD *effect) {
    (void)keys;(void)pt;
    if(!effect) return E_POINTER;
    Island *owner=target(p)->owner;
    *effect=owner&&owner->drop_ready&&(*effect&DROPEFFECT_COPY)?DROPEFFECT_COPY:DROPEFFECT_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE leave(IDropTarget *p) {
    Island *owner=target(p)->owner;
    if(owner) {owner->drag_active=0;signal_feedback(owner,4);}
    return S_OK;
}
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
    Island *current=t->owner;
    if(current) {current->drag_active=0;signal_feedback(current,*effect==DROPEFFECT_COPY?5u:3u);}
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
    // Window geometry follows the bounded spring; controls admit actions only at rest.
    float p=s->expansion.current<0?0:s->expansion.current;
    int width=scaled(w,220+(int)(140.0f*p+0.5f));
    int height=scaled(w,42+(int)(98.0f*p+0.5f));
    int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
    if(width>aw) width=aw;
    if(height>ah) height=ah;
    int x=(int)(mi.rcWork.left+(aw-width)/2);
    int y=mi.rcWork.top;
    if(r.left==x&&r.top==y&&r.right-r.left==width&&r.bottom-r.top==height&&GetWindowRgnBox(w,&r)!=ERROR) return;
    SetWindowPos(w,NULL,x,y,width,height,SWP_NOACTIVATE|SWP_NOZORDER);
    int roundness=24+(s->visual.effect?(int)(8.0f*shelf_spring_glow(s->expansion.current)):0);
    HRGN region=CreateRoundRectRgn(0,0,width+1,height+1,scaled(w,roundness),scaled(w,roundness));
    if(region&&!SetWindowRgn(w,region,TRUE)) DeleteObject(region);
}
static void publish_access(Island *s,HWND w) {
    if(!s->access)return;
    ShelfChild children[3]={0};
    RECT r;GetWindowRect(w,&r);
    children[0].rect=(RECT){r.left,r.top,r.right,r.top+scaled(w,42)};
    lstrcpynW(children[0].name,s->expanded?L"Collapse Smart Shelf":L"Expand Smart Shelf",64);
    children[0].enabled=!s->closing&&!s->recording;children[0].focused=s->focus_part==0;
    LONG count=1;
    if(s->expanded&&!s->expansion.active) {
        LONG middle=r.left+(r.right-r.left)/2;
        children[1].rect=(RECT){r.left,r.top+scaled(w,84),middle,r.bottom};
        children[2].rect=(RECT){middle,r.top+scaled(w,84),r.right,r.bottom};
        lstrcpynW(children[1].name,L"Open wheel",64);lstrcpynW(children[2].name,L"Close island",64);
        for(LONG j=1;j<=2;j++){children[j].action=j;children[j].enabled=!s->closing&&!s->recording;children[j].focused=s->focus_part==(uint32_t)j;}
        count=3;
    }
    shelf_access_publish(s->access,w,s->task_active?L"Smart Shelf, profile task running":L"Smart Shelf",children,count);
}
static void paint(Island *s,HWND w) {
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    if(!dc) return;
    RECT rc;GetClientRect(w,&rc);
    ShelfPaint buffer=shelf_begin_buffer(dc,rc.right,rc.bottom);
    dc=buffer.dc;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    COLORREF accent=shelf_accent(s->visual);
    COLORREF background=s->visual.theme==1?RGB(35,29,54):s->visual.theme==2?RGB(24,45,43):RGB(28,35,45);
    HBRUSH bg=CreateSolidBrush(high?GetSysColor(COLOR_WINDOW):background);
    if(bg) { FillRect(dc,&rc,bg);DeleteObject(bg); }
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,high?GetSysColor(COLOR_WINDOWTEXT):RGB(240,244,250));
    HFONT font=shelf_font(w,14);
    HGDIOBJ old=SelectObject(dc,font?(HGDIOBJ)font:GetStockObject(DEFAULT_GUI_FONT));
    WCHAR text[128];
    const WCHAR *status=s->recording?L"Press Ctrl/Alt + key":s->task_active?L"Working":s->drag_active?L"Drop files":s->feedback==2?L"Done":s->feedback==3?L"Failed":s->feedback==4?L"Cancelled":s->feedback==5?L"Submitted":L"Smart Shelf";
    swprintf(text,128,L"%ls  |  %u items",status,s->count);
    RECT top=rc;top.bottom=scaled(w,42);
    DrawTextW(dc,text,-1,&top,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    if(!high&&s->visual.effect&&s->expansion.active) {
        HPEN glow=CreatePen(PS_SOLID,scaled(w,2),shelf_blend(background,accent,.25f+.75f*shelf_spring_glow(s->expansion.current)));
        if(glow) {
            HGDIOBJ pen=SelectObject(dc,glow),brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
            int inset=scaled(w,3),roundness=scaled(w,24);
            RoundRect(dc,inset,inset,rc.right-inset,rc.bottom-inset,roundness,roundness);
            SelectObject(dc,brush);SelectObject(dc,pen);DeleteObject(glow);
        }
    }
    if(!high&&(s->drag_active||s->feedback||s->task_active)) {
        COLORREF color=s->feedback==3?RGB(230,111,110):s->feedback==2?RGB(82,201,145):accent;
        RECT line={scaled(w,18),scaled(w,37),rc.right-scaled(w,18),scaled(w,40)};
        if(s->task_active) {
            int span=line.right-line.left, segment=span/4;
            int start=(int)((float)(span-segment)*shelf_unit(s->task_phase.current));
            line.left+=start;line.right=line.left+segment;
        }
        HBRUSH bar=CreateSolidBrush(shelf_blend(background,color,s->drag_active||s->task_active?1.0f:0.3f+0.7f*s->feedback_track.current));
        if(bar) {FillRect(dc,&line,bar);DeleteObject(bar);}
    }
    if(s->expansion.current>0.0f) {
        swprintf(text,128,L"%u selected  |  %ls",s->selected,s->drag_ready?L"Drag selection out":s->target&&s->drop_ready?L"Drop files to tray":L"Drop unavailable");
        RECT info=rc;info.top=scaled(w,42);info.bottom=scaled(w,84);
        DrawTextW(dc,text,-1,&info,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        if(rc.bottom>=scaled(w,112)) {
            RECT actions=rc;actions.top=scaled(w,84);
            DrawTextW(dc,s->focus_part==2?L"Open wheel  |  [Close]":s->focus_part==1?L"[Open wheel]  |  Close":L"Open wheel  |  Close",-1,&actions,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        }
    }
    SelectObject(dc,old);if(font) DeleteObject(font);
    shelf_end_buffer(&buffer);EndPaint(w,&ps);publish_access(s,w);
}
static void animate(Island *s,HWND w) {
    uint64_t now=GetTickCount64();
    if(!shelf_visual_motion(s->visual)) {
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,s->closing?0.0f:1.0f);
    }
    (void)shelf_advance(&s->expansion,now,shelf_duration(s->visual,s->visual.effect?320:210));
    (void)shelf_advance(&s->opacity,now,shelf_duration(s->visual,150));
    (void)shelf_advance(&s->feedback_track,now,700);
    if(s->task_active&&shelf_visual_motion(s->visual)) {
        (void)shelf_advance(&s->task_phase,now,800);
        if(!s->task_phase.active) {shelf_snap(&s->task_phase,0.0f);shelf_retarget(&s->task_phase,1.0f,now,800,1);}
    } else shelf_snap(&s->task_phase,0.0f);
    if(s->closing&&!s->opacity.active) {DestroyWindow(w);return;}
    if(!s->feedback_track.active&&!s->drag_active) s->feedback=0;
    resize(s,w);
    SetLayeredWindowAttributes(w,0,shelf_alpha(s->visual,s->closing?shelf_unit(s->opacity.current):0.67f+0.33f*shelf_unit(s->opacity.current)),LWA_ALPHA);
    InvalidateRect(w,NULL,FALSE);
    if(!s->expansion.active&&!s->opacity.active&&!s->feedback_track.active&&!s->task_phase.active) KillTimer(w,island_timer);
}
static void schedule(Island *s,HWND w) {
    if((s->expansion.active||s->opacity.active||s->feedback_track.active||s->task_phase.active||(s->task_active&&shelf_visual_motion(s->visual)))&&!SetTimer(w,island_timer,16,NULL)) {
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,s->closing?0.0f:1.0f);
        shelf_snap(&s->feedback_track,0.0f);
        shelf_snap(&s->task_phase,0.0f);
    }
    animate(s,w);
}
static void signal_feedback(Island *s,uint32_t kind) {
    if(!s->window) return;
    s->feedback=kind;
    shelf_snap(&s->feedback_track,1.0f);
    /* A finite status display remains readable even with animation off. */
    shelf_retarget(&s->feedback_track,0.0f,GetTickCount64(),700,1);
    schedule(s,s->window);
}
static void hotkey(Island *s,HWND w) {
    if(s->hotkey_registered&&(s->visual.trigger!=2||s->recording||s->closing||
       s->registered_key!=s->visual.hotkey_key||s->registered_mods!=s->visual.hotkey_mods)) {
        UnregisterHotKey(w,hotkey_id);s->hotkey_registered=0;
    }
    if(s->visual.trigger==2&&!s->hotkey_registered&&!s->recording&&!s->closing&&
       shelf_valid_chord(s->visual.hotkey_key,s->visual.hotkey_mods)) {
        s->hotkey_registered=RegisterHotKey(w,hotkey_id,s->visual.hotkey_mods|MOD_NOREPEAT,s->visual.hotkey_key)!=0;
        if(s->hotkey_registered) {s->registered_key=s->visual.hotkey_key;s->registered_mods=s->visual.hotkey_mods;}
    }
}
static void invoke_wheel(Island *s) {
    if(s->closing||s->recording) return;
    if(s->event) {Event cb=s->event;void *user=s->user;cb(user,1);}
}
static void toggle_expansion(Island *s,HWND w) {
    s->expanded=!s->expanded;s->focus_part=0;
    shelf_retarget_mode(&s->expansion,s->expanded?1.0f:0.0f,GetTickCount64(),shelf_duration(s->visual,s->visual.effect?320:210),shelf_visual_motion(s->visual),s->visual.effect!=0);
    schedule(s,w);
    if(s->window==w) publish_access(s,w);
}
static void begin_close(Island *s,HWND w) {
    if(s->closing) return;
    /* Revoke input and OLE before a decorative exit; hard close stays immediate. */
    s->closing=1;s->recording=0;s->drop_ready=0;s->task_active=0;s->drag_armed=0;
    if(GetCapture()==w)ReleaseCapture();
    RemovePropW(w,shelf_drag_prop);
    shelf_access_close(&s->access);
    hotkey(s,w);detach(s,w);
    shelf_snap(&s->opacity,1.0f);
    shelf_retarget(&s->opacity,0.0f,GetTickCount64(),110,shelf_visual_motion(s->visual));
    schedule(s,w);
}
int shelf_island_record(Island *s) {
    if(!s->window||s->closing) return 0;
    s->recording=1;hotkey(s,s->window);
    SetForegroundWindow(s->window);SetFocus(s->window);
    if(GetFocus()!=s->window) {s->recording=0;hotkey(s,s->window);return 0;}
    SetWindowTextW(s->window,L"Smart Shelf: record shortcut, Escape cancels");
    InvalidateRect(s->window,NULL,FALSE);return 1;
}
static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    Island *s=(Island *)data;
    if(s->closing&&(msg==WM_LBUTTONUP||msg==WM_LBUTTONDOWN||msg==WM_MOUSEMOVE||msg==WM_MBUTTONUP||msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN||msg==WM_HOTKEY||msg==SHELF_A11Y_INVOKE||msg==SHELF_A11Y_FOCUS)) return 0;
    switch(msg) {
        case WM_PAINT:paint(s,w);return 0;
        case WM_ERASEBKGND:return 1;
        case WM_TIMER:
            if(wp==island_timer) {animate(s,w);return 0;}
            break;
        case WM_GETOBJECT:
            if(((LONG)lp==OBJID_CLIENT||(LONG)lp==SHELF_UIA_ROOT_OBJECT)&&!s->closing) {
                if(!s->access)s->access=shelf_access_create(w);
                publish_access(s,w);
                if((LONG)lp==SHELF_UIA_ROOT_OBJECT) return shelf_uia_result(s->access,w,wp,lp);
                return shelf_access_result(s->access,wp);
            }
            break;
        case SHELF_A11Y_NOTIFY:shelf_uia_notify(s->access);return 0;
        case SHELF_A11Y_FOCUS:
            publish_access(s,w);
            if(!s->closing&&lp==-1&&shelf_access_valid(s->access,wp)) {SetFocus(w);publish_access(s,w);return 0;}
            if(shelf_access_valid(s->access,wp)&&lp>=0&&lp<=2&&!s->recording&&(!lp||(s->expanded&&!s->expansion.active))) {
                s->focus_part=(uint32_t)lp;SetFocus(w);InvalidateRect(w,NULL,FALSE);
            }
            return 0;
        case SHELF_A11Y_INVOKE:
            publish_access(s,w);
            if(shelf_access_valid(s->access,wp)&&!s->recording) {
                if(lp==0)toggle_expansion(s,w);
                else if(s->expanded&&!s->expansion.active&&lp==1)invoke_wheel(s);
                else if(s->expanded&&!s->expansion.active&&lp==2)begin_close(s,w);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if(s->expanded&&!s->expansion.active&&s->drag_ready&&!s->recording) {
                int y=(short)HIWORD(lp);
                if(y>=scaled(w,42)&&y<scaled(w,84)) {
                    s->drag_armed=1;s->drag_start=(POINT){(short)LOWORD(lp),y};SetCapture(w);return 0;
                }
            }
            break;
        case WM_MOUSEMOVE:
            if(s->drag_armed&&(wp&MK_LBUTTON)) {
                int dx=(short)LOWORD(lp)-s->drag_start.x,dy=(short)HIWORD(lp)-s->drag_start.y;
                if(dx>=GetSystemMetrics(SM_CXDRAG)||dx<=-GetSystemMetrics(SM_CXDRAG)||dy>=GetSystemMetrics(SM_CYDRAG)||dy<=-GetSystemMetrics(SM_CYDRAG)) {
                    s->drag_armed=0;if(GetCapture()==w)ReleaseCapture();
                    if(s->event&&s->drag_ready) {Event cb=s->event;void *user=s->user;cb(user,4);}
                }
            }
            return 0;
        case WM_CAPTURECHANGED:s->drag_armed=0;return 0;
        case WM_LBUTTONUP: {
            if(s->drag_armed) {s->drag_armed=0;if(GetCapture()==w)ReleaseCapture();return 0;}
            int y=(short)HIWORD(lp);
            if(!s->expanded||y<scaled(w,42)) {
                toggle_expansion(s,w);
            } else if(y>=scaled(w,84)&&!s->expansion.active) {
                RECT rc;GetClientRect(w,&rc);
                if((short)LOWORD(lp)>=rc.right/2) {begin_close(s,w);return 0;}
                invoke_wheel(s);
            }
            return 0;
        }
        case WM_MBUTTONUP:
            if(s->visual.trigger!=0) invoke_wheel(s);
            return 0;
        case WM_HOTKEY:
            if(wp==(WPARAM)hotkey_id&&s->hotkey_registered) invoke_wheel(s);
            return 0;
        case WM_SYSKEYDOWN:case WM_KEYDOWN:
            if(s->recording) {
                if(wp==VK_ESCAPE) {s->recording=0;hotkey(s,w);InvalidateRect(w,NULL,FALSE);return 0;}
                if(lp&(1L<<30)) return 0;
                uint32_t mods=(GetKeyState(VK_MENU)<0?1u:0u)|(GetKeyState(VK_CONTROL)<0?2u:0u)|(GetKeyState(VK_SHIFT)<0?4u:0u);
                if(!shelf_valid_chord((uint32_t)wp,mods)) return 0;
                uint32_t oldkey=s->visual.hotkey_key,oldmods=s->visual.hotkey_mods;
                s->visual.hotkey_key=(uint32_t)wp;s->visual.hotkey_mods=mods;s->recording=0;
                hotkey(s,w);
                if(s->visual.trigger==2&&!s->hotkey_registered) {
                    s->visual.hotkey_key=oldkey;s->visual.hotkey_mods=oldmods;hotkey(s,w);
                    signal_feedback(s,3);return 0;
                }
                if(s->event) {Event cb=s->event;void *user=s->user;cb(user,3);}
                return 0;
            }
            if(msg==WM_SYSKEYDOWN) break;
            if(wp==VK_ESCAPE) {begin_close(s,w);return 0;}
            if(wp==VK_TAB||wp==VK_LEFT||wp==VK_RIGHT) {
                s->focus_part=s->expanded?(s->focus_part+1)%3:0;
                InvalidateRect(w,NULL,FALSE);return 0;
            }
            if((wp==VK_RETURN||wp==VK_SPACE)&&!(lp&(1L<<30))) {
                if(!s->expanded||s->focus_part==0) toggle_expansion(s,w);
                else if(!s->expansion.active&&s->focus_part==1) invoke_wheel(s);
                else if(!s->expansion.active&&s->focus_part==2) begin_close(s,w);
                return 0;
            }
            break;
        case WM_DPICHANGED:case WM_DISPLAYCHANGE:case WM_SETTINGCHANGE:
            animate(s,w);return 0;
        case WM_SETFOCUS:InvalidateRect(w,NULL,FALSE);break;
        case WM_KILLFOCUS:
            InvalidateRect(w,NULL,FALSE);
            if(s->recording) {s->recording=0;hotkey(s,w);InvalidateRect(w,NULL,FALSE);}break;
        case WM_CLOSE:begin_close(s,w);return 0;
        case WM_NCDESTROY:
            KillTimer(w,island_timer);
            RemovePropW(w,shelf_drag_prop);
            if(s->dragging)retain_module();
            shelf_access_close(&s->access);
            if(s->hotkey_registered) {UnregisterHotKey(w,hotkey_id);s->hotkey_registered=0;}
            s->window=NULL;
            RemoveWindowSubclass(w,proc,id);
            detach(s,w);
            break;
        default:break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}
int shelf_island_close(Island *s) {
    s->event=NULL;s->drop=NULL;s->drop_ready=0;s->drag_ready=0;s->drag_armed=0;
    if(s->dragging)retain_module();
    if(!s->window) return !s->dragging;
    HWND w=s->window;
    KillTimer(w,island_timer);
    RemovePropW(w,shelf_drag_prop);
    shelf_access_close(&s->access);
    if(s->hotkey_registered) {UnregisterHotKey(w,hotkey_id);s->hotkey_registered=0;}
    detach(s,w);
    if(DestroyWindow(w)||!IsWindow(w)) {s->window=NULL;return !s->dragging;}
    retain_module();ShowWindow(w,SW_HIDE);return 0;
}
int shelf_island_open(Island *s) {
    if(s->dragging)return 0;
    if(s->window) return 1;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,L"STATIC",L"Smart Shelf Island",
        WS_POPUP,0,0,220,42,NULL,NULL,NULL,NULL);
    if(!w) return 0;
    s->window=w;s->expanded=0;s->feedback=0;s->drag_active=0;s->focus_part=0;s->closing=0;s->recording=0;
    shelf_snap(&s->feedback_track,0.0f);
    shelf_snap(&s->expansion,0.0f);shelf_snap(&s->opacity,0.0f);
    if(!SetWindowSubclass(w,proc,subclass_id,(DWORD_PTR)s)) {
        DestroyWindow(w);s->window=NULL;return 0;
    }
    POINT cursor;
    if(GetCursorPos(&cursor)) SetWindowPos(w,NULL,cursor.x,cursor.y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
    resize(s,w);
    if(s->drop_ready) (void)attach(s,w);
    hotkey(s,w);
    shelf_retarget(&s->opacity,1.0f,GetTickCount64(),shelf_duration(s->visual,150),shelf_visual_motion(s->visual));
    schedule(s,w);ShowWindow(w,SW_SHOWNOACTIVATE);UpdateWindow(w);
    return s->window!=NULL;
}
void shelf_island_update(Island *s) {
    if(s->window&&!s->closing) {hotkey(s,s->window);schedule(s,s->window);}
}
void shelf_island_signal(Island *s,uint32_t kind) { signal_feedback(s,kind); }

uint32_t shelf_island_drag(Island *s,const unsigned char *path,size_t len) {
    if(!s->window||s->closing||s->recording||s->dragging||!s->drag_ready) return 0;
    HWND w=s->window;s->dragging=1;
    int result=shelf_drag_run(w,path,len);
    s->dragging=0;
    if(s->window==w&&!s->closing)signal_feedback(s,result==1?5u:result==2?4u:3u);
    return (uint32_t)result;
}
