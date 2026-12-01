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
#include <stdlib.h>
#include "native_visuals.h"
#include "native_drag.h"
#include "native_accessible.h"
#include "native_uia.h"
#include "native_audio.h"
#include "island_menu.h"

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
    ShelfTrack hover_track,drop_track,count_track,wheel_track;
    uint32_t hovered,shown_count,shown_selected,previous_count,previous_selected;
    uint32_t layer_mode,layer_alpha;
    uint32_t moving,region_diameter,resizing,backdrop_requested,liquid_allowed;
    POINT move_start;
    HWND gpu_peer;
    PulseMaterialTransition material;
    uint32_t selected_index,hover_btn,press_btn,fullscreen_hidden,clock_minute;
    uint32_t volume_valid,volume_percent,volume_muted;
    uint32_t timer_running,timer_mode,timer_seconds;
    uint32_t hover_pinned,hover_intent,lua_active,raw_mouse_registered;
    uint64_t last_move_ms,last_raw_trigger_ms;
    HWND menu_window;
    WCHAR selected_name[64];
    WCHAR weather_text[32];
    WCHAR lua_badge[32];
    WCHAR lua_detail[64];
} Island;
typedef struct {
    IDropTarget iface;
    LONG refs;
    Island *owner;
} Target;
_Static_assert(sizeof(View)==16 && offsetof(View,length)==8,"view ABI");
static const UINT_PTR island_timer=91,liquid_timer=92,aux_timer=93,hover_timer=95;
#define LIQUID_INTERVAL_PROP L"PulseExtras.Render.LensInterval.v1"
static void stop_liquid_timer(HWND w){RemovePropW(w,LIQUID_INTERVAL_PROP);KillTimer(w,liquid_timer);}
static void arm_liquid_timer(HWND w,uint32_t ms){
    if((uintptr_t)GetPropW(w,LIQUID_INTERVAL_PROP)==ms)return;
    if(SetTimer(w,liquid_timer,ms,NULL))SetPropW(w,LIQUID_INTERVAL_PROP,(HANDLE)(uintptr_t)ms);
}
static int island_refresh_audio(Island *s){
    if(!s->visual.widget_media)return 0;
    uint32_t pct=0,muted=0;
    uint32_t valid=(uint32_t)shelf_audio_query(&pct,&muted);
    int changed=(valid!=s->volume_valid)||(valid&&(pct!=s->volume_percent||muted!=s->volume_muted));
    s->volume_valid=valid;
    if(valid){s->volume_percent=pct;s->volume_muted=muted;}
    return changed;
}
static void sync_aux_timer(Island *s,HWND w){
    if(!s->closing&&(s->visual.widget_clock||s->visual.hide_fullscreen||s->visual.widget_timer||(s->expanded&&s->visual.widget_media)))
        (void)SetTimer(w,aux_timer,1000u,NULL);
    else KillTimer(w,aux_timer);
}
static void island_send_media_key(WORD vk){
    INPUT inputs[2]={0};
    inputs[0].type=INPUT_KEYBOARD;inputs[0].ki.wVk=vk;
    inputs[1].type=INPUT_KEYBOARD;inputs[1].ki.wVk=vk;inputs[1].ki.dwFlags=KEYEVENTF_KEYUP;
    (void)SendInput(2,inputs,sizeof(INPUT));
}
static int island_fullscreen_active(HWND self){
    HWND fg=GetForegroundWindow();
    if(!fg||fg==self||!IsWindowVisible(fg)||IsIconic(fg))return 0;
    WCHAR cls[32]={0};
    if(GetClassNameW(fg,cls,32)>0){
        if(lstrcmpW(cls,L"Progman")==0||lstrcmpW(cls,L"WorkerW")==0||lstrcmpW(cls,L"Shell_TrayWnd")==0)return 0;
    }
    RECT wr={0};
    if(!GetWindowRect(fg,&wr))return 0;
    HMONITOR mon=MonitorFromWindow(self,MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi={.cbSize=sizeof(mi)};
    if(!GetMonitorInfoW(mon,&mi))return 0;
    if(wr.left<=mi.rcMonitor.left&&wr.top<=mi.rcMonitor.top&&
       wr.right>=mi.rcMonitor.right&&wr.bottom>=mi.rcMonitor.bottom)return 1;
    return 0;
}
static const UINT_PTR subclass_id=92;
static const int hotkey_id=94;
static void signal_feedback(Island *,uint32_t);
static void begin_close(Island *,HWND);
static void hotkey(Island *,HWND);
static void recover_cpu(Island *,HWND);
static DWORD backdrop_type(const Island *);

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
    if(current) {current->drag_active=0;signal_feedback(current,*effect==DROPEFFECT_COPY?6u:3u);}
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
static int vertical(Island *s,HWND w,int dip) {
    return scaled(w,MulDiv(dip,(int)pulse_render_scale(s->visual.island_height),100));
}
static int diameter(Island *s,HWND w,int width,int height) {
    return 2*(int)pulse_render_radius((uint32_t)scaled(w,(int)s->visual.island_radius),(uint32_t)width,(uint32_t)height);
}
typedef struct {
    RECT header,weather_btn,timer_btn;
    RECT prev_btn,item_box,next_btn,remove_btn;
    RECT media[4];
    RECT lua_box;
    RECT actions[3];
    int has_media,has_weather,has_timer,has_remove,has_lua;
} IslandLayout;
static int island_expanded_height_dip(const Island *s){
    int h=s->visual.widget_media?176:142;
    if(s->lua_active)h+=36;
    return h;
}
static int island_compact_width_dip(const Island *s){
    int base=224;
    if(s->visual.widget_clock)base+=46;
    if(s->visual.widget_timer)base+=56;
    if(s->visual.widget_weather&&s->weather_text[0])base+=68;
    if(s->lua_active&&s->lua_badge[0])base+=64;
    return base;
}
static IslandLayout island_compute_layout(Island *s,HWND w,int width,int height,int q){
    IslandLayout l={0};
    int pad=scaled(w,10)*q,gap=scaled(w,6)*q;
    int r0=vertical(s,w,42)*q;
    int r1=vertical(s,w,86)*q;
    l.header=(RECT){0,0,width,r0};
    int right_edge=width-pad;
    l.has_weather=(s->visual.widget_weather!=0);
    if(l.has_weather){
        int ww=scaled(w,98)*q;
        if(ww>width/3)ww=width/3;
        l.weather_btn=(RECT){right_edge-ww,scaled(w,6)*q,right_edge,r0-scaled(w,6)*q};
        right_edge=l.weather_btn.left-gap;
    }
    l.has_timer=(s->visual.widget_timer!=0);
    if(l.has_timer){
        int tw=scaled(w,74)*q;
        if(tw>width/4)tw=width/4;
        l.timer_btn=(RECT){right_edge-tw,scaled(w,6)*q,right_edge,r0-scaled(w,6)*q};
    }
    int nav_w=scaled(w,30)*q;
    int item_top=r0+scaled(w,4)*q,item_bot=r1-scaled(w,4)*q;
    l.prev_btn=(RECT){pad,item_top,pad+nav_w,item_bot};
    l.has_remove=(s->shown_count>0);
    if(l.has_remove){
        l.remove_btn=(RECT){width-pad-nav_w,item_top,width-pad,item_bot};
        l.next_btn=(RECT){l.remove_btn.left-gap-nav_w,item_top,l.remove_btn.left-gap,item_bot};
    }else{
        l.next_btn=(RECT){width-pad-nav_w,item_top,width-pad,item_bot};
    }
    l.item_box=(RECT){l.prev_btn.right+gap,item_top,l.next_btn.left-gap,item_bot};
    int cur_y=r1+scaled(w,2)*q;
    l.has_media=(s->visual.widget_media!=0);
    if(l.has_media){
        int m_top=cur_y,m_bot=m_top+vertical(s,w,36)*q;
        int avail=width-pad*2-gap*3;
        int mw=avail>0?avail/4:0;
        for(int i=0;i<4;i++){
            int x0=pad+i*(mw+gap);
            int x1=(i==3)?(width-pad):(x0+mw);
            l.media[i]=(RECT){x0,m_top,x1,m_bot};
        }
        cur_y=m_bot+scaled(w,6)*q;
    }
    l.has_lua=(s->lua_active!=0);
    if(l.has_lua){
        int lua_bot=cur_y+vertical(s,w,30)*q;
        l.lua_box=(RECT){pad,cur_y,width-pad,lua_bot};
        cur_y=lua_bot+scaled(w,6)*q;
    }
    int act_bot=height-scaled(w,10)*q;
    int act_avail=width-pad*2-gap*2;
    int aw=act_avail>0?act_avail/3:0;
    for(int i=0;i<3;i++){
        int x0=pad+i*(aw+gap);
        int x1=(i==2)?(width-pad):(x0+aw);
        l.actions[i]=(RECT){x0,cur_y,x1,act_bot};
    }
    return l;
}
enum {
    IBTN_NONE=0,IBTN_HEADER=1,IBTN_PREV=2,IBTN_NEXT=3,
    IBTN_MEDIA_PREV=4,IBTN_MEDIA_PLAY=5,IBTN_MEDIA_NEXT=6,IBTN_MEDIA_MUTE=7,
    IBTN_WHEEL=8,IBTN_SETTINGS=9,IBTN_CLOSE=10,IBTN_WEATHER=11,
    IBTN_REMOVE=12,IBTN_TIMER=13,IBTN_LUA=14
};
static int pt_in(RECT r,int x,int y){return r.right>r.left&&r.bottom>r.top&&x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
static uint32_t island_hit_btn(Island *s,HWND w,int x,int y){
    RECT rc={0};if(!GetClientRect(w,&rc))return IBTN_NONE;
    IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,1);
    if(!s->expanded||s->expansion.active){
        return pt_in(rc,x,y)?IBTN_HEADER:IBTN_NONE;
    }
    if(l.has_weather&&pt_in(l.weather_btn,x,y))return IBTN_WEATHER;
    if(l.has_timer&&pt_in(l.timer_btn,x,y))return IBTN_TIMER;
    if(pt_in(l.header,x,y))return IBTN_HEADER;
    if(s->shown_count>0&&pt_in(l.prev_btn,x,y))return IBTN_PREV;
    if(s->shown_count>0&&pt_in(l.next_btn,x,y))return IBTN_NEXT;
    if(l.has_remove&&pt_in(l.remove_btn,x,y))return IBTN_REMOVE;
    if(l.has_media){
        for(int i=0;i<4;i++)if(pt_in(l.media[i],x,y))return (uint32_t)(IBTN_MEDIA_PREV+i);
    }
    if(l.has_lua&&pt_in(l.lua_box,x,y))return IBTN_LUA;
    for(int i=0;i<3;i++)if(pt_in(l.actions[i],x,y))return (uint32_t)(IBTN_WHEEL+i);
    return IBTN_NONE;
}
static void resize(Island *s,HWND w) {
    RECT r;MONITORINFO mi={.cbSize=sizeof(mi)};
    if(s->resizing||s->moving||!GetWindowRect(w,&r)||!GetMonitorInfoW(pulse_window_monitor(s->visual.island_monitor,w),&mi)) return;
    // Window geometry follows the bounded spring; controls admit actions only at rest.
    float p=s->expansion.current<0?0:s->expansion.current;
    float drop=shelf_unit(s->drop_track.current),hover=pulse_liquid_enabled(w)?0.0f:shelf_unit(s->hover_track.current);
    int cw=island_compact_width_dip(s);
    int ew=396;
    if(ew<cw+40)ew=cw+40;
    int eh=island_expanded_height_dip(s);
    int width=scaled(w,MulDiv(cw+(int)((float)(ew-cw)*p+20.0f*drop+8.0f*hover+0.5f),(int)pulse_render_scale(s->visual.island_width),100));
    int height=vertical(s,w,42+(int)((float)(eh-42)*p+6.0f*drop+0.5f));
    int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
    if(width>aw) width=aw;
    if(height>ah) height=ah;
    if(height<=0||width<=0)return;
    POINT anchor=s->visual.island_position==9?pulse_window_free_anchor(mi.rcWork,width,height,s->visual.island_x,s->visual.island_y):shelf_island_anchor(mi.rcWork,width,height,scaled(w,6),s->visual.island_position);
    int x=anchor.x,y=anchor.y;
    int roundness=diameter(s,w,width,height);
    int same_size=r.right-r.left==width&&r.bottom-r.top==height;
    int same_pos=r.left==x&&r.top==y;
    int needs_region=s->layer_mode!=1&&!pulse_backdrop_active(w);
    int update_region=needs_region&&(!same_size||s->region_diameter!=(uint32_t)roundness+1||
        GetWindowRgnBox(w,&r)==ERROR);
    if(same_size&&same_pos&&!update_region)return;
    s->resizing=1;
    UINT swp_flags=SWP_NOACTIVATE|SWP_NOZORDER;
    if(s->expansion.active||s->hover_track.active||s->drop_track.active)swp_flags|=SWP_NOREDRAW;
    if(!same_size||!same_pos)SetWindowPos(w,NULL,x,y,width,height,swp_flags);
    if(s->window==w&&update_region){
        HRGN region=roundness?CreateRoundRectRgn(0,0,width,height,roundness,roundness):CreateRectRgn(0,0,width,height);
        if(region){if(SetWindowRgn(w,region,FALSE))s->region_diameter=(uint32_t)roundness+1;else DeleteObject(region);}
    }
    s->resizing=0;
}
static void add_access_child(ShelfChild *children,LONG *count,RECT base,RECT local,const WCHAR *name,LONG action,BOOL enabled,uint32_t focus_part){
    if(*count>=SHELF_A11Y_MAX)return;
    ShelfChild *c=&children[(*count)++];
    c->rect=(RECT){base.left+local.left,base.top+local.top,base.left+local.right,base.top+local.bottom};
    lstrcpynW(c->name,name,64);
    c->action=action;c->enabled=enabled;c->focused=(focus_part==(uint32_t)action);
}
static void publish_access(Island *s,HWND w) {
    if(!s->access)return;
    ShelfChild children[16]={0};
    RECT r;GetWindowRect(w,&r);
    IslandLayout l=island_compute_layout(s,w,r.right-r.left,r.bottom-r.top,1);
    BOOL enabled=!s->closing&&!s->recording;
    LONG count=0;
    add_access_child(children,&count,r,l.header,s->expanded?L"Collapse Smart Shelf":L"Expand Smart Shelf",0,enabled,s->focus_part);
    if(s->expanded&&!s->expansion.active) {
        static const WCHAR *const names[3]={L"Open wheel",L"Open settings",L"Close island"};
        for(LONG j=0;j<3;j++)add_access_child(children,&count,r,l.actions[j],names[j],j+1,enabled,s->focus_part);
        if(s->shown_count>0){
            add_access_child(children,&count,r,l.prev_btn,L"Previous tray item",4,enabled,s->focus_part);
            add_access_child(children,&count,r,l.next_btn,L"Next tray item",5,enabled,s->focus_part);
            add_access_child(children,&count,r,l.remove_btn,L"Remove selected tray item",6,enabled,s->focus_part);
        }
        if(l.has_weather)add_access_child(children,&count,r,l.weather_btn,L"Refresh weather",7,enabled,s->focus_part);
        if(l.has_timer)add_access_child(children,&count,r,l.timer_btn,s->timer_running?L"Pause focus timer":L"Start focus timer",8,enabled,s->focus_part);
        if(l.has_media){
            static const WCHAR *const mnames[4]={L"Previous track",L"Play or pause media",L"Next track",L"Toggle mute"};
            for(LONG i=0;i<4;i++)add_access_child(children,&count,r,l.media[i],mnames[i],9+i,enabled,s->focus_part);
        }
        if(l.has_lua)add_access_child(children,&count,r,l.lua_box,L"Run Lua widget",13,enabled,s->focus_part);
    }
    shelf_access_publish(s->access,w,s->task_active?L"Smart Shelf, profile task running":L"Smart Shelf",children,count);
}
static void island_fill(HDC dc,RECT box,COLORREF color) {
    HBRUSH brush=CreateSolidBrush(color);
    if(brush){FillRect(dc,&box,brush);DeleteObject(brush);}
}
static void island_text(PulseD2D *d,HDC dc,const WCHAR *text,RECT box,COLORREF color) {
    if(d){pulse_d2d_text(d,text,box,color);return;}
    SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
}
static void island_round(PulseD2D *d,HDC dc,RECT box,int diameter,COLORREF color,int stroke) {
    if(d){pulse_d2d_round(d,box,(float)diameter*.5f,color,(float)stroke);return;}
    HGDIOBJ shape=stroke?(HGDIOBJ)CreatePen(PS_SOLID,stroke,color):(HGDIOBJ)CreateSolidBrush(color);
    if(!shape)return;
    HGDIOBJ pen=SelectObject(dc,stroke?shape:GetStockObject(NULL_PEN));
    HGDIOBJ brush=SelectObject(dc,stroke?GetStockObject(NULL_BRUSH):shape);
    RoundRect(dc,box.left,box.top,box.right,box.bottom,diameter,diameter);
    SelectObject(dc,brush);SelectObject(dc,pen);DeleteObject(shape);
}
static void island_draw_pill(PulseD2D *d,HDC dc,HWND w,int q,RECT box,const WCHAR *label,COLORREF bg,COLORREF accent,COLORREF ink,float alpha,int active,int pressed,int high){
    if(box.bottom<=box.top||box.right<=box.left)return;
    if(high){
        island_text(d,dc,label,box,ink);
        return;
    }
    float mix=pressed?.46f:active?.34f:.16f;
    COLORREF fill=shelf_blend(bg,shelf_blend(bg,accent,mix),alpha);
    island_round(d,dc,box,scaled(w,12)*q,fill,0);
    if(active||pressed)island_round(d,dc,box,scaled(w,12)*q,shelf_blend(bg,accent,.65f),q);
    island_text(d,dc,label,box,shelf_blend(bg,ink,alpha));
}
static int island_scene(Island *s,HWND w,HDC dc,RECT rc,int q,PulseD2D *d,PulseLiquid *liquid) {
    rc.right*=q;rc.bottom*=q;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    uint64_t now=shelf_now_ms();
    PulseMaterialVisual material=s->material.initialized?pulse_render_material_sample(&s->material,now):
        pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style);
    int transitioning=pulse_render_material_active(&s->material,now);
    COLORREF accent=pulse_window_rgb(material.accent),background=pulse_window_rgb(material.base);
    int backdrop=d&&pulse_backdrop_active(w);
    if(!high){
        float glow=.12f*shelf_unit(s->hover_track.current)+.24f*shelf_unit(s->drop_track.current)+.10f*shelf_unit(s->wheel_track.current);
        background=shelf_blend(background,accent,glow);
    }
    COLORREF base=high?GetSysColor(COLOR_WINDOW):background;
    if(backdrop&&!high)pulse_d2d_fill_alpha(d,rc,base,.35f);
    else if(d)pulse_d2d_clear(d,base);
    else island_fill(dc,rc,base);
    if(!high&&(material.top>0||material.bottom>0)){
        COLORREF top=shelf_blend(background,RGB(255,255,255),material.top);
        COLORREF bottom=shelf_blend(background,accent,material.bottom);
        if(transitioning||!d||!pulse_d2d_gradient_alpha(d,rc,top,bottom,backdrop?.19f:1.0f)){
            /* Bounded native fallback; no desktop capture, no CPU blur. */
            for(int n=0;n<24;n++){
                RECT band={0,rc.bottom*n/24,rc.right,rc.bottom*(n+1)/24};
                COLORREF c=shelf_blend(top,bottom,(float)n/23.0f);
                if(backdrop)pulse_d2d_fill_alpha(d,band,c,.19f);
                else if(d)pulse_d2d_fill(d,band,c);else island_fill(dc,band,c);
            }
        }
    }
    int lens_drawn=0;
    if(liquid&&d&&!high&&liquid->ready){
        uint32_t fade_ms=s->moving==2||!shelf_visual_motion(s->visual)?0u:180u;
        float mix=pulse_render_transition(now,liquid->fade_start,fade_ms);
        if(mix>0&&pulse_liquid_draw(liquid,d,rc.right/q,rc.bottom/q,q,mix)){
            pulse_d2d_fill_alpha(d,rc,base,.22f*mix);
            lens_drawn=1;
        }
    }
    if(!high&&material.edge>0){
        int inset=scaled(w,2)*q;
        RECT edge={inset,inset,rc.right-inset,rc.bottom-inset};
        int radius=diameter(s,w,rc.right/q,rc.bottom/q)*q;
        island_round(d,dc,edge,radius,shelf_blend(background,accent,material.edge),q);
        if(d&&material.highlight>0){
            int h_inset=scaled(w,3)*q;
            int end=min(rc.bottom-h_inset,scaled(w,18)*q);
            int span=end-h_inset;
            COLORREF shine=shelf_blend(accent,RGB(255,255,255),.78f);
            for(int band=0;band<6&&span>0;++band){
                RECT strip={h_inset,h_inset+span*band/6,rc.right-h_inset,h_inset+span*(band+1)/6};
                float fade=1.0f-(float)band/6.0f;
                pulse_d2d_fill_alpha(d,strip,shine,.16f*material.highlight*fade*fade);
            }
        }
    }
    IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,q);
    WCHAR text[160];
    SYSTEMTIME st={0};
    WCHAR clock_buf[32]={0};
    if(s->visual.widget_clock){
        GetLocalTime(&st);
        s->clock_minute=(uint32_t)(st.wHour*60u+st.wMinute);
        static const WCHAR *const wdays[7]={L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};
        if(s->expanded)swprintf(clock_buf,32,L"%02u/%02u %ls %02u:%02u",(unsigned)st.wMonth,(unsigned)st.wDay,wdays[st.wDayOfWeek%7],(unsigned)st.wHour,(unsigned)st.wMinute);
        else swprintf(clock_buf,32,L"%02u:%02u",(unsigned)st.wHour,(unsigned)st.wMinute);
    }
    const WCHAR *status=s->recording?L"请按快捷键或侧键":s->task_active?L"任务运行中":s->drag_active?L"松开即可暂存":s->feedback==2?L"已完成":s->feedback==3?L"操作失败":s->feedback==4?L"已取消":(s->feedback==5||s->feedback==6)?L"已提交":L"灵动架";
    RECT top=l.header;
    if(s->expanded){
        if(l.has_timer)top.right=l.timer_btn.left-scaled(w,4)*q;
        else if(l.has_weather)top.right=l.weather_btn.left-scaled(w,4)*q;
    }
    WCHAR timer_buf[24]={0};
    if(s->visual.widget_timer){
        unsigned mins=(unsigned)(s->timer_seconds/60u),secs=(unsigned)(s->timer_seconds%60u);
        if(s->timer_seconds==0)swprintf(timer_buf,24,L"✓ 完成");
        else if(s->expanded)swprintf(timer_buf,24,L"%ls %02u:%02u",s->timer_running?L"⏸":L"▶",mins,secs);
        else swprintf(timer_buf,24,L"⏱ %02u:%02u",mins,secs);
    }
    COLORREF ink=high?GetSysColor(COLOR_WINDOWTEXT):pulse_window_rgb(material.ink);
    COLORREF muted=high?GetSysColor(COLOR_WINDOWTEXT):shelf_blend(background,ink,.72f);
    int text_clip=0;
    COLORREF current_ink=ink;
    if(!high&&s->count_track.active){
        if(d){pulse_d2d_push_clip(d,top);text_clip=1;}
        else {text_clip=SaveDC(dc);if(text_clip)IntersectClipRect(dc,top.left,top.top,top.right,top.bottom);}
    }
    if(text_clip){
        float p=shelf_smoother(s->count_track.current);
        RECT previous=top;previous.top-=(int)((scaled(w,8)*q)*p);previous.bottom=previous.top+l.header.bottom;
        swprintf(text,160,L"%ls · %u 项",status,s->previous_count);
        island_text(d,dc,text,previous,shelf_blend(background,ink,1.0f-p));
        top.top+=(int)((scaled(w,8)*q)*(1.0f-p));top.bottom+=top.top;
        current_ink=shelf_blend(background,ink,p);
    }
    if(s->recording){
        swprintf(text,160,L"%ls",status);
    }else{
        int pos=swprintf(text,160,L"%ls · %u 项",status,s->shown_count);
        if(pos<0)pos=0;
        if(s->visual.widget_clock&&pos<126)pos+=swprintf(text+pos,(size_t)(160-pos),L"  %ls",clock_buf);
        if(!s->expanded&&s->visual.widget_timer&&pos<132)pos+=swprintf(text+pos,(size_t)(160-pos),L"  %ls",timer_buf);
        if(!s->expanded&&s->visual.widget_weather&&s->weather_text[0]&&pos<132)pos+=swprintf(text+pos,(size_t)(160-pos),L"  %ls",s->weather_text);
        if(!s->expanded&&s->lua_active&&s->lua_badge[0]&&pos<136)(void)swprintf(text+pos,(size_t)(160-pos),L"  ⚡%ls",s->lua_badge);
    }
    island_text(d,dc,text,top,current_ink);
    if(text_clip){if(d)pulse_d2d_pop_clip(d);else RestoreDC(dc,text_clip);}
    if(s->expanded&&l.has_timer){
        float ta=shelf_smoother((s->expansion.current-.25f)/.55f);
        int active=(s->hover_btn==IBTN_TIMER)||(s->focus_part==8)||s->timer_running;
        island_draw_pill(d,dc,w,q,l.timer_btn,timer_buf,background,accent,ink,ta,active,s->press_btn==IBTN_TIMER,high);
    }
    if(s->expanded&&l.has_weather){
        float wa=shelf_smoother((s->expansion.current-.25f)/.55f);
        const WCHAR *wtxt=s->weather_text[0]?s->weather_text:L"点击查天气";
        int active=(s->hover_btn==IBTN_WEATHER)||(s->focus_part==7);
        island_draw_pill(d,dc,w,q,l.weather_btn,wtxt,background,accent,ink,wa,active,s->press_btn==IBTN_WEATHER,high);
    }
    if(!high&&material.glow>0&&s->visual.effect&&(s->expansion.active||s->hover_track.current>0.0f||s->drop_track.current>0.0f||s->wheel_track.current>0.0f)) {
        COLORREF glow=shelf_blend(background,accent,material.glow*(.20f+.35f*shelf_unit(s->hover_track.current)+.45f*shelf_unit(s->drop_track.current)+.35f*shelf_unit(s->wheel_track.current)+.25f*shelf_spring_glow(s->expansion.current)));
        int inset=scaled(w,3)*q,roundness=scaled(w,24)*q;
        RECT box={inset,inset,rc.right-inset,rc.bottom-inset};
        island_round(d,dc,box,roundness,glow,scaled(w,2)*q);
    }
    if(!high&&s->feedback==6&&shelf_visual_motion(s->visual)) {
        float progress=shelf_smoother(1.0f-shelf_unit(s->feedback_track.current));
        int width=scaled(w,10)*q,height=scaled(w,12)*q;
        int mid=rc.right/2,y=rc.bottom-height-scaled(w,5)*q;
        int travel=(int)((1.0f-progress)*(float)(mid-width*2));
        int shift=(int)(progress*(float)(height/2));
        if(travel>width&&y>=0){
            COLORREF token=shelf_blend(accent,background,progress);
            RECT left={mid-travel-width/2,y+shift,mid-travel+width/2,y+height};
            RECT right={mid+travel-width/2,y+shift,mid+travel+width/2,y+height};
            island_round(d,dc,left,4*q,token,0);
            island_round(d,dc,right,4*q,token,0);
        }
    }
    if(!high&&(s->drag_active||s->feedback||s->task_active)) {
        COLORREF color=s->feedback==3?RGB(230,111,110):s->feedback==2?RGB(82,201,145):accent;
        RECT line={(scaled(w,18)*q),(vertical(s,w,37)*q),rc.right-(scaled(w,18)*q),(vertical(s,w,40)*q)};
        if(s->task_active) {
            int span=line.right-line.left, segment=span/4;
            int start=(int)((float)(span-segment)*shelf_pulse(s->task_phase.current));
            line.left+=start;line.right=line.left+segment;
        }
        COLORREF bar=shelf_blend(background,color,s->drag_active||s->task_active?1.0f:0.3f+0.7f*s->feedback_track.current);
        if(d)pulse_d2d_fill(d,line,bar);else island_fill(dc,line,bar);
    }
    if(s->expansion.current>0.05f) {
        float item_a=shelf_smoother((s->expansion.current-.12f)/.62f);
        /* Row 1: Tray item switcher + drag-out preview card + inline remove */
        if(s->shown_count>0){
            island_draw_pill(d,dc,w,q,l.prev_btn,L"◀",background,accent,ink,item_a,s->hover_btn==IBTN_PREV||s->focus_part==4,s->press_btn==IBTN_PREV,high);
            island_draw_pill(d,dc,w,q,l.next_btn,L"▶",background,accent,ink,item_a,s->hover_btn==IBTN_NEXT||s->focus_part==5,s->press_btn==IBTN_NEXT,high);
            if(l.has_remove)island_draw_pill(d,dc,w,q,l.remove_btn,L"✕",background,accent,ink,item_a,s->hover_btn==IBTN_REMOVE||s->focus_part==6,s->press_btn==IBTN_REMOVE,high);
        }
        if(!high&&l.item_box.right>l.item_box.left&&l.item_box.bottom>l.item_box.top){
            island_round(d,dc,l.item_box,scaled(w,10)*q,shelf_blend(background,shelf_blend(background,ink,.07f),item_a),0);
        }
        if(s->shown_count==0){
            swprintf(text,160,L"%ls",s->target&&s->drop_ready?L"托盘为空 · 拖入文件到此暂存":L"托盘为空");
        }else if(s->drag_ready&&s->selected_name[0]){
            if(s->selected_index>0)swprintf(text,160,L"[%u/%u] %ls · 拖出",s->selected_index,s->shown_count,s->selected_name);
            else swprintf(text,160,L"%ls · 可拖出",s->selected_name);
        }else if(s->selected_name[0]){
            swprintf(text,160,L"%ls",s->selected_name);
        }else{
            uint32_t selected=s->count_track.active&&s->count_track.current<.5f?s->previous_selected:s->shown_selected;
            swprintf(text,160,L"已选 %u 项 · 滚轮或 ◀ ▶ 切换",selected);
        }
        island_text(d,dc,text,l.item_box,high?ink:shelf_blend(background,s->shown_count?ink:muted,item_a));
        /* Row 2: Opt-in Media Player & Real Volume Controls */
        if(l.has_media&&rc.bottom>=l.media[0].bottom){
            float ma=shelf_smoother((s->expansion.current-.38f)/.48f);
            WCHAR vol_buf[24]=L"🔇";
            if(s->volume_valid){
                if(s->volume_muted)swprintf(vol_buf,24,L"🔇 静音");
                else swprintf(vol_buf,24,L"🔊 %u%%",s->volume_percent);
            }
            const WCHAR *mlabels[4]={L"⏮",L"⏯",L"⏭",vol_buf};
            for(int i=0;i<4;i++){
                uint32_t bid=(uint32_t)(IBTN_MEDIA_PREV+i);
                int active=(s->hover_btn==bid)||(s->focus_part==(uint32_t)(9+i));
                island_draw_pill(d,dc,w,q,l.media[i],mlabels[i],background,accent,ink,ma,active,s->press_btn==bid,high);
            }
        }
        /* Optional Row: Lua Extension Widget Pill */
        if(l.has_lua&&rc.bottom>=l.lua_box.bottom){
            float la=shelf_smoother((s->expansion.current-.48f)/.44f);
            WCHAR ltxt[96]={0};
            if(s->lua_detail[0])swprintf(ltxt,96,L"⚡ %ls",s->lua_detail);
            else if(s->lua_badge[0])swprintf(ltxt,96,L"⚡ %ls",s->lua_badge);
            else lstrcpynW(ltxt,L"⚡ Lua 拓展挂件",96);
            int active=(s->hover_btn==IBTN_LUA)||(s->focus_part==13);
            island_draw_pill(d,dc,w,q,l.lua_box,ltxt,background,accent,ink,la,active,s->press_btn==IBTN_LUA,high);
        }
        /* Primary Action Bar (Wheel / Settings / Close) */
        if(rc.bottom>=l.actions[0].bottom&&l.actions[0].bottom>l.actions[0].top) {
            float a=shelf_smoother((s->expansion.current-.58f)/.42f);
            if(high){
                RECT actions={l.actions[0].left,l.actions[0].top,l.actions[2].right,l.actions[2].bottom};
                island_text(d,dc,s->focus_part==3?L"轮盘 | 设置 | [关闭]":s->focus_part==2?L"轮盘 | [设置] | 关闭":s->focus_part==1?L"[轮盘] | 设置 | 关闭":L"轮盘 | 设置 | 关闭",actions,ink);
            }else{
                static const WCHAR *const alabels[3]={L"◎ 轮盘",L"⚙ 设置",L"✕ 关闭"};
                for(int n=0;n<3;n++){
                    uint32_t bid=(uint32_t)(IBTN_WHEEL+n);
                    int active=(s->hover_btn==bid)||(s->focus_part==(uint32_t)(n+1));
                    island_draw_pill(d,dc,w,q,l.actions[n],alabels[n],background,accent,ink,a,active,s->press_btn==bid,high);
                }
            }
        }
    }
    return lens_drawn;
}

static const WCHAR presented_material_prop[]=L"PulseExtras.Shelf.PresentedMaterial.v1";
static int acrylic_frame(HWND w){
    return (UINT_PTR)GetPropW(w,PULSE_BACKDROP_PROP)==3;
}
static void note_material(HWND w,UINT_PTR type) {
    if((UINT_PTR)GetPropW(w,presented_material_prop)!=type)(void)SetPropW(w,presented_material_prop,(HANDLE)type);
}

static void paint(Island *s,HWND w) {
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    if(!dc)return;
    RECT rc={0};GetClientRect(w,&rc);
    int roundness=diameter(s,w,rc.right,rc.bottom);
    const int system_backdrop=pulse_backdrop_active(w);
    if((GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP)||system_backdrop){
        if(system_backdrop){
            /* Zero the full redirected surface. DWM clips the system
             * backdrop and its DComp foreground to the same native frame. */
            PatBlt(dc,0,0,rc.right,rc.bottom,BLACKNESS);
        }
        ShelfCache *cache=NULL;
        PulseLensOptions optics={s->visual.lens_refraction,s->visual.lens_blur,s->visual.lens_dispersion,s->visual.lens_highlight,s->visual.lens_refresh};
        int gpu=pulse_surface_begin_gpu_optics(w,rc.right,rc.bottom,system_backdrop?0:roundness,
            (BYTE)s->layer_alpha,scaled(w,14),s->visual.render_quality,optics,&cache);
        if(gpu>0){
            ShelfGpu *g=cache->gpu;
            int lens=island_scene(s,w,dc,rc,(int)g->scale,&g->vector,pulse_liquid_enabled(w)?&g->liquid:NULL);
            UINT_PTR type=lens?5:(UINT_PTR)GetPropW(w,PULSE_BACKDROP_PROP);
#ifdef PULSE_ENABLE_VULKAN
            if(lens&&g->liquid.vk_ready)type=6;
#endif
            gpu=shelf_end_gpu(cache,rc.right,rc.bottom);
            if(gpu>0&&IsWindow(w))note_material(w,type?type:1);
        }
        if(gpu!=0){if(gpu>0)s->layer_mode=3;EndPaint(w,&ps);if(gpu>0&&IsWindow(w)&&!s->expansion.active&&!s->moving)publish_access(s,w);return;}
        EndPaint(w,&ps);
        if(s->window==w&&IsWindow(w))recover_cpu(s,w);
        return;
    }
    ShelfPaint buffer=shelf_begin_buffer_motion(w,dc,rc.right,rc.bottom,s->visual.render_quality,s->expansion.active||s->hover_track.active||s->moving);
    if(buffer.skip){EndPaint(w,&ps);return;}
    dc=buffer.dc;int q=buffer.scale;
    int drawn=0;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    if(buffer.cache&&!high&&!GetSystemMetrics(SM_REMOTESESSION)&&s->layer_mode!=2){
        PulseD2D *d=&buffer.cache->d2d;
        if(pulse_d2d_begin(d,dc,rc.right*q,rc.bottom*q,scaled(w,14)*q)){
            island_scene(s,w,dc,rc,q,d,0);
            drawn=pulse_d2d_end(d);
        }
    }
    if(!drawn){
        SetBkMode(dc,TRANSPARENT);
        HFONT font=shelf_paint_font(&buffer,w,14);
        HGDIOBJ old=SelectObject(dc,font?(HGDIOBJ)font:GetStockObject(DEFAULT_GUI_FONT));
        island_scene(s,w,dc,rc,q,NULL,0);
        SelectObject(dc,old);
    }
    shelf_present(&buffer,w,roundness,0,(BYTE)s->layer_alpha,&s->layer_mode);EndPaint(w,&ps);
    if(IsWindow(w)){note_material(w,1);if(!s->expansion.active&&!s->moving)publish_access(s,w);}
}
static void animate(Island *s,HWND w) {
    uint64_t now=shelf_now_ms();
    uint32_t was_expanding=s->expansion.active;
    if(!shelf_visual_motion(s->visual)) {
        pulse_render_material_retarget(&s->material,pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style),now,0);
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,s->closing?0.0f:1.0f);
        shelf_snap(&s->hover_track,s->hovered?1.0f:0.0f);
        shelf_snap(&s->drop_track,s->drag_active?1.0f:0.0f);
        shelf_snap(&s->count_track,1.0f);
        shelf_snap(&s->wheel_track,0.0f);
    }
    (void)shelf_advance(&s->expansion,now,shelf_duration(s->visual,s->visual.effect?320:210));
    (void)shelf_advance(&s->opacity,now,shelf_duration(s->visual,150));
    (void)shelf_advance(&s->feedback_track,now,1800);
    (void)shelf_advance(&s->hover_track,now,160);
    (void)shelf_advance(&s->drop_track,now,220);
    (void)shelf_advance(&s->count_track,now,180);
    (void)shelf_advance(&s->wheel_track,now,240);
    if(s->task_active&&shelf_visual_motion(s->visual)) {
        (void)shelf_advance(&s->task_phase,now,800);
        if(!s->task_phase.active) {shelf_snap(&s->task_phase,0.0f);shelf_retarget(&s->task_phase,1.0f,now,800,1);}
    } else shelf_snap(&s->task_phase,0.0f);
    if(s->closing&&!s->opacity.active) {DestroyWindow(w);return;}
    if(!s->feedback_track.active&&!s->drag_active) {
        if(s->feedback==6)shelf_retarget(&s->drop_track,0.0f,now,160,shelf_visual_motion(s->visual));
        s->feedback=0;
    }
    resize(s,w);
    s->layer_alpha=shelf_alpha(s->visual,shelf_unit(s->opacity.current));
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    if(!high&&!GetSystemMetrics(SM_REMOTESESSION)&&!pulse_backdrop_active(w)&&!pulse_liquid_enabled(w)){
        PulseMaterialVisual m=pulse_render_material_sample(&s->material,now);
        s->layer_alpha=(uint32_t)((float)s->layer_alpha*m.opacity+.5f);
    }
    InvalidateRect(w,NULL,FALSE);
    if(was_expanding&&!s->expansion.active&&IsWindow(w))publish_access(s,w);
    if(!s->expansion.active&&!s->opacity.active&&!s->feedback_track.active&&!s->task_phase.active&&!s->hover_track.active&&!s->drop_track.active&&!s->count_track.active&&!s->wheel_track.active&&!pulse_render_material_active(&s->material,now)) shelf_stop_animation_timer(w,island_timer);
}
static void schedule(Island *s,HWND w) {
    uint64_t now=shelf_now_ms();
    if((s->expansion.active||s->opacity.active||s->feedback_track.active||s->task_phase.active||s->hover_track.active||s->drop_track.active||s->count_track.active||s->wheel_track.active||pulse_render_material_active(&s->material,now)||(s->task_active&&shelf_visual_motion(s->visual)))&&!shelf_start_animation_timer(w,island_timer)) {
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,s->closing?0.0f:1.0f);
        shelf_snap(&s->feedback_track,0.0f);
        shelf_snap(&s->task_phase,0.0f);
        shelf_snap(&s->hover_track,s->hovered?1.0f:0.0f);
        shelf_snap(&s->drop_track,s->drag_active?1.0f:0.0f);
        shelf_snap(&s->count_track,1.0f);
        shelf_snap(&s->wheel_track,0.0f);
        pulse_render_material_retarget(&s->material,pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style),now,0);
    }
    animate(s,w);
}
static void signal_feedback(Island *s,uint32_t kind) {
    if(!s->window) return;
    uint64_t now=shelf_now_ms();
    s->feedback=kind;
    shelf_retarget_mode(&s->drop_track,(s->drag_active||kind==6)?1.0f:0.0f,now,220,shelf_visual_motion(s->visual),s->visual.effect!=0);
    shelf_snap(&s->feedback_track,1.0f);
    /* A finite status display remains readable even with animation off. */
    shelf_retarget(&s->feedback_track,0.0f,now,1800,1);
    schedule(s,s->window);
}
static void raw_mouse_sync(Island *s,HWND w) {
    int want=(!s->closing&&!s->recording&&(s->visual.trigger==4||s->visual.trigger==1||s->visual.trigger==2));
    if(s->raw_mouse_registered&&!want){
        RAWINPUTDEVICE rid={0x01,0x02,RIDEV_REMOVE,NULL};
        (void)RegisterRawInputDevices(&rid,1,sizeof(rid));
        s->raw_mouse_registered=0;
    }
    if(want&&!s->raw_mouse_registered){
        RAWINPUTDEVICE rid={0x01,0x02,RIDEV_INPUTSINK,w};
        s->raw_mouse_registered=RegisterRawInputDevices(&rid,1,sizeof(rid))!=0;
    }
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
    raw_mouse_sync(s,w);
}
static void invoke_wheel_from(Island *s,uint32_t reason) {
    if(s->closing||s->recording) return;
    shelf_snap(&s->wheel_track,1.0f);
    shelf_retarget(&s->wheel_track,0.0f,shelf_now_ms(),240,shelf_visual_motion(s->visual));
    if(s->window)schedule(s,s->window);
    if(s->event) {Event cb=s->event;void *user=s->user;cb(user,reason);}
}
static void invoke_wheel(Island *s){invoke_wheel_from(s,1);}
static void invoke_event(Island *s,uint32_t code){
    if(!s->closing&&!s->recording&&s->event){Event cb=s->event;void *user=s->user;cb(user,code);}
}
static void set_expanded(Island *s,HWND w,uint32_t expanded) {
    s->expanded=expanded?1u:0u;s->focus_part=0;s->hover_btn=IBTN_NONE;s->press_btn=IBTN_NONE;
    if(s->expanded)(void)island_refresh_audio(s);
    sync_aux_timer(s,w);
    shelf_retarget_mode(&s->expansion,s->expanded?1.0f:0.0f,shelf_now_ms(),shelf_duration(s->visual,s->visual.effect?320:210),shelf_visual_motion(s->visual),s->visual.effect!=0);
    schedule(s,w);
    if(s->window==w&&!s->expansion.active) publish_access(s,w);
}
static void toggle_expansion(Island *s,HWND w) {
    s->hover_intent=0;KillTimer(w,hover_timer);
    uint32_t next=!s->expanded;
    s->hover_pinned=next;
    set_expanded(s,w,next);
}
static void island_toggle_timer(Island *s,HWND w){
    if(s->timer_seconds==0)s->timer_seconds=s->timer_mode?300u:1500u;
    s->timer_running=!s->timer_running;
    sync_aux_timer(s,w);
    InvalidateRect(w,NULL,FALSE);
    publish_access(s,w);
}
static void island_switch_timer_mode(Island *s,HWND w){
    s->timer_mode=1u-s->timer_mode;
    s->timer_running=0;
    s->timer_seconds=s->timer_mode?300u:1500u;
    sync_aux_timer(s,w);
    InvalidateRect(w,NULL,FALSE);
    publish_access(s,w);
}
static void island_toggle_mute(Island *s,HWND w){
    if(shelf_audio_toggle_mute(&s->volume_percent,&s->volume_muted)){
        s->volume_valid=1;
        InvalidateRect(w,NULL,FALSE);
    }else{
        island_send_media_key(VK_VOLUME_MUTE);
    }
    signal_feedback(s,2);
}
static int island_focus_valid(const Island *s,uint32_t part){
    if(part==0)return 1;
    if(!s->expanded)return 0;
    if(part<=3)return 1;
    if(part>=4&&part<=6)return s->shown_count>0;
    if(part==7)return s->visual.widget_weather!=0;
    if(part==8)return s->visual.widget_timer!=0;
    if(part>=9&&part<=12)return s->visual.widget_media!=0;
    if(part==13)return s->lua_active!=0;
    return 0;
}
static void island_step_focus(Island *s,int dir){
    if(!s->expanded){s->focus_part=0;return;}
    static const uint32_t order[]={0,8,7,4,5,6,9,10,11,12,13,1,2,3};
    const int n=(int)(sizeof(order)/sizeof(order[0]));
    int cur=0;
    for(int i=0;i<n;i++)if(order[i]==s->focus_part){cur=i;break;}
    for(int step=1;step<=n;step++){
        int idx=(cur+dir*step+n*2)%n;
        if(island_focus_valid(s,order[idx])){s->focus_part=order[idx];return;}
    }
    s->focus_part=0;
}
static void island_invoke_action(Island *s,HWND w,LONG action){
    if(action==0){toggle_expansion(s,w);return;}
    if(!s->expanded||s->expansion.active)return;
    switch(action){
        case 1: invoke_wheel(s); break;
        case 2: invoke_event(s,10); break;
        case 3: begin_close(s,w); break;
        case 4: if(s->shown_count>0)invoke_event(s,8); break;
        case 5: if(s->shown_count>0)invoke_event(s,9); break;
        case 6: if(s->shown_count>0)invoke_event(s,12); break;
        case 7: if(s->visual.widget_weather)invoke_event(s,11); break;
        case 8: if(s->visual.widget_timer)island_toggle_timer(s,w); break;
        case 9: island_send_media_key(VK_MEDIA_PREV_TRACK);signal_feedback(s,2); break;
        case 10: island_send_media_key(VK_MEDIA_PLAY_PAUSE);signal_feedback(s,2); break;
        case 11: island_send_media_key(VK_MEDIA_NEXT_TRACK);signal_feedback(s,2); break;
        case 12: island_toggle_mute(s,w); break;
        case 13: if(s->lua_active)invoke_event(s,13); break;
        default: break;
    }
}
static void island_menu_action(void *ctx,LONG action){
    Island *s=(Island *)ctx;
    if(!s||!s->window||s->closing||s->recording)return;
    HWND w=s->window;
    switch(action){
        case 0: toggle_expansion(s,w); break;
        case 1: invoke_wheel(s); break;
        case 2: invoke_event(s,10); break;
        case 3: begin_close(s,w); break;
        case 7: if(s->visual.widget_weather)invoke_event(s,11); break;
        case 13: if(s->lua_active)invoke_event(s,13); break;
        case 14: if(s->lua_active)invoke_event(s,14); break;
        case 20: if(s->visual.widget_timer)island_switch_timer_mode(s,w); break;
        default: break;
    }
}
static void island_open_context_menu(Island *s,HWND w,POINT screen_pt){
    ShelfMenuItem items[SHELF_MENU_MAX]={0};
    int n=0;
    lstrcpynW(items[n].label,L"◎ 打开快捷轮盘",64);items[n++].action=1;
    lstrcpynW(items[n].label,L"⚙ 打开偏好设置",64);items[n++].action=2;
    lstrcpynW(items[n].label,s->expanded?L"↕ 收起灵动岛":L"↕ 展开灵动岛",64);items[n++].action=0;
    if(s->visual.widget_timer&&n<SHELF_MENU_MAX-1){
        lstrcpynW(items[n].label,s->timer_mode?L"⏱ 切换专注 25 分钟":L"⏱ 切换休息 5 分钟",64);
        items[n++].action=20;
    }
    if(s->visual.widget_weather&&n<SHELF_MENU_MAX-1){
        lstrcpynW(items[n].label,L"☁ 刷新当前天气",64);items[n++].action=7;
    }
    if(s->lua_active&&n<SHELF_MENU_MAX-2){
        lstrcpynW(items[n].label,L"⚡ 刷新 Lua 挂件",64);items[n++].action=13;
        lstrcpynW(items[n].label,L"✕ 清除 Lua 挂件",64);items[n++].action=14;
    }
    lstrcpynW(items[n].label,L"✕ 隐藏灵动岛",64);items[n].action=3;items[n++].danger=1;
    PulseMaterialVisual mat=s->material.initialized?pulse_render_material_sample(&s->material,shelf_now_ms()):
        pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style);
    (void)shelf_menu_open(&s->menu_window,w,screen_pt,mat,items,n,s,island_menu_action);
}
static void revoke_liquid(HWND w) {
    stop_liquid_timer(w);
    RemovePropW(w,PULSE_LIQUID_PROP);
    pulse_liquid_note(w,S_OK);
    pulse_liquid_note_mask(w,0);
    ShelfCache *cache=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);
    if(cache&&cache->gpu&&!cache->busy)pulse_liquid_capture_release(&cache->gpu->liquid);
}
static void begin_close(Island *s,HWND w) {
    if(s->closing) return;
    /* Revoke input and OLE before a decorative exit; hard close stays immediate. */
    shelf_menu_close(&s->menu_window);
    s->closing=1;s->recording=0;s->drop_ready=0;s->task_active=0;s->drag_armed=0;s->hover_intent=0;
    s->liquid_allowed=0;revoke_liquid(w);KillTimer(w,aux_timer);KillTimer(w,hover_timer);
    if(GetCapture()==w)ReleaseCapture();
    RemovePropW(w,shelf_drag_prop);
    shelf_access_close(&s->access);
    hotkey(s,w);detach(s,w);
    uint64_t now=shelf_now_ms();
    (void)shelf_advance(&s->opacity,now,shelf_duration(s->visual,150));
    shelf_retarget(&s->opacity,0.0f,now,110,shelf_visual_motion(s->visual));
    schedule(s,w);
}
int shelf_island_record(Island *s) {
    if(!s->window||s->closing) return 0;
    if(s->fullscreen_hidden){s->fullscreen_hidden=0;ShowWindow(s->window,SW_SHOWNOACTIVATE);}
    s->hover_intent=0;KillTimer(s->window,hover_timer);
    s->recording=1;hotkey(s,s->window);
    SetForegroundWindow(s->window);SetFocus(s->window);
    if(GetFocus()!=s->window) {s->recording=0;hotkey(s,s->window);return 0;}
    SetWindowTextW(s->window,L"Smart Shelf: record key or side button, Escape cancels");
    InvalidateRect(s->window,NULL,FALSE);return 1;
}
static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    Island *s=(Island *)data;
    if(s->closing&&(msg==WM_LBUTTONUP||msg==WM_LBUTTONDOWN||msg==WM_RBUTTONUP||msg==WM_MOUSEMOVE||msg==WM_MOUSEWHEEL||msg==WM_MBUTTONUP||msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN||msg==WM_HOTKEY||msg==SHELF_A11Y_INVOKE||msg==SHELF_A11Y_FOCUS)) return 0;
    switch(msg) {
        case WM_NCCALCSIZE:
            if(acrylic_frame(w))return 0;
            break;
        case WM_NCHITTEST:
            return HTCLIENT;
        case WM_PAINT:paint(s,w);return 0;
        case WM_ERASEBKGND:return 1;
        case WM_SHOWWINDOW:
            if(wp&&pulse_liquid_enabled(w))arm_liquid_timer(w,pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,1));
            else {stop_liquid_timer(w);ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);if(c&&c->gpu&&!c->busy)pulse_liquid_capture_release(&c->gpu->liquid);}
            break;
        case WM_TIMER:
            if(wp==liquid_timer){
                if(!s->closing&&pulse_liquid_admitted(w)){
                    uint64_t now=shelf_now_ms();
                    int active=(s->hover_track.active||s->expansion.active||s->moving||pulse_render_material_active(&s->material,now));
                    ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);
                    uint32_t ms=c&&c->gpu&&c->gpu->liquid.poll_interval?c->gpu->liquid.poll_interval:
                        pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,active);
                    if(active)ms=pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,1);
                    arm_liquid_timer(w,ms);InvalidateRect(w,NULL,FALSE);
                }
                else {stop_liquid_timer(w);ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);if(c&&c->gpu&&!c->busy)pulse_liquid_capture_release(&c->gpu->liquid);}
                return 0;
            }
            if(wp==hover_timer){
                KillTimer(w,hover_timer);
                uint32_t intent=s->hover_intent;s->hover_intent=0;
                if(s->closing||s->recording||s->moving||s->dragging||s->drag_armed||!s->visual.hover_expand)return 0;
                if(intent==1&&s->hovered&&!s->expanded){
                    s->hover_pinned=0;
                    set_expanded(s,w,1);
                }else if(intent==2&&!s->hovered&&s->expanded&&!s->hover_pinned){
                    set_expanded(s,w,0);
                }
                return 0;
            }
            if(wp==aux_timer){
                if(s->closing)return 0;
                int dirty=0;
                if(s->visual.hide_fullscreen&&!s->recording&&!s->moving&&!s->dragging){
                    int fs=island_fullscreen_active(w);
                    if(fs&&!s->fullscreen_hidden){s->fullscreen_hidden=1;ShowWindow(w,SW_HIDE);}
                    else if(!fs&&s->fullscreen_hidden){s->fullscreen_hidden=0;ShowWindow(w,SW_SHOWNOACTIVATE);}
                }else if(s->fullscreen_hidden){
                    s->fullscreen_hidden=0;ShowWindow(w,SW_SHOWNOACTIVATE);
                }
                if(s->visual.widget_timer&&s->timer_running){
                    if(s->timer_seconds>0){
                        --s->timer_seconds;
                        dirty=1;
                        if(s->timer_seconds==0){
                            s->timer_running=0;
                            signal_feedback(s,2);
                        }
                    }else s->timer_running=0;
                }
                if(!s->fullscreen_hidden){
                    if(s->visual.widget_clock){
                        SYSTEMTIME st={0};GetLocalTime(&st);
                        uint32_t minute=(uint32_t)(st.wHour*60u+st.wMinute);
                        if(minute!=s->clock_minute)dirty=1;
                    }
                    if(s->expanded&&s->visual.widget_media&&island_refresh_audio(s))dirty=1;
                    if(dirty)InvalidateRect(w,NULL,FALSE);
                }
                return 0;
            }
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
            if(shelf_access_valid(s->access,wp)&&lp>=0&&lp<=13&&!s->recording&&island_focus_valid(s,(uint32_t)lp)&&(!lp||(s->expanded&&!s->expansion.active))) {
                s->focus_part=(uint32_t)lp;SetFocus(w);InvalidateRect(w,NULL,FALSE);
            }
            return 0;
        case SHELF_A11Y_INVOKE:
            publish_access(s,w);
            if(shelf_access_valid(s->access,wp)&&!s->recording&&lp>=0&&lp<=13) {
                island_invoke_action(s,w,(LONG)lp);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            shelf_menu_close(&s->menu_window);
            int px=(short)LOWORD(lp),py=(short)HIWORD(lp);
            uint32_t btn=island_hit_btn(s,w,px,py);
            if(s->visual.island_position==9&&!s->recording&&!s->dragging&&btn==IBTN_HEADER){
                s->moving=1;s->last_move_ms=0;s->move_start=(POINT){px,py};SetCapture(w);return 0;
            }
            if(s->expanded&&!s->expansion.active&&s->drag_ready&&!s->recording&&btn==IBTN_NONE) {
                RECT rc={0};GetClientRect(w,&rc);
                IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,1);
                if(pt_in(l.item_box,px,py)) {
                    s->drag_armed=1;s->drag_start=(POINT){px,py};SetCapture(w);return 0;
                }
            }
            if(btn!=IBTN_NONE&&!s->recording){
                s->press_btn=btn;SetCapture(w);InvalidateRect(w,NULL,FALSE);return 0;
            }
            break;
        }
        case WM_MOUSEMOVE:
            if(s->moving&&(wp&MK_LBUTTON)){
                POINT cursor={(short)LOWORD(lp),(short)HIWORD(lp)};
                if(s->moving==1&&abs(cursor.x-s->move_start.x)<GetSystemMetrics(SM_CXDRAG)&&abs(cursor.y-s->move_start.y)<GetSystemMetrics(SM_CYDRAG))return 0;
                uint64_t now=shelf_now_ms();
                uint32_t min_dt=shelf_frame_interval(w);
                if(s->moving==2&&s->last_move_ms&&now-s->last_move_ms<min_dt)return 0;
                if(!ClientToScreen(w,&cursor))return 0;
                RECT r;MONITORINFO mi={.cbSize=sizeof(mi)};
                if(!GetWindowRect(w,&r)||!GetMonitorInfoW(s->visual.island_monitor?pulse_window_monitor(s->visual.island_monitor,w):MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST),&mi))return 0;
                int width=r.right-r.left,height=r.bottom-r.top;
                POINT p=pulse_window_clamp_origin(mi.rcWork,width,height,(POINT){cursor.x-s->move_start.x,cursor.y-s->move_start.y});
                s->visual.island_x=pulse_window_fraction(p.x,mi.rcWork.left,mi.rcWork.right-mi.rcWork.left-width);
                s->visual.island_y=pulse_window_fraction(p.y,mi.rcWork.top,mi.rcWork.bottom-mi.rcWork.top-height);
                s->moving=2;s->last_move_ms=now;
                if(r.left!=p.x||r.top!=p.y){
                    SetWindowPos(w,NULL,p.x,p.y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOREDRAW);
                    InvalidateRect(w,NULL,FALSE);
                }
                return 0;
            }
            if(!s->hovered){
                TRACKMOUSEEVENT tracking={sizeof(tracking),TME_LEAVE,w,0};TrackMouseEvent(&tracking);
                s->hovered=1;shelf_retarget_mode(&s->hover_track,1.0f,shelf_now_ms(),160,shelf_visual_motion(s->visual),s->visual.effect!=0);schedule(s,w);
                if(s->visual.hover_expand&&!s->expanded&&!s->recording&&!s->moving){
                    s->hover_intent=1;(void)SetTimer(w,hover_timer,220u,NULL);
                }
            }
            if(s->hover_intent==2){s->hover_intent=0;KillTimer(w,hover_timer);}
            if(s->drag_armed&&(wp&MK_LBUTTON)) {
                int dx=(short)LOWORD(lp)-s->drag_start.x,dy=(short)HIWORD(lp)-s->drag_start.y;
                if(dx>=GetSystemMetrics(SM_CXDRAG)||dx<=-GetSystemMetrics(SM_CXDRAG)||dy>=GetSystemMetrics(SM_CYDRAG)||dy<=-GetSystemMetrics(SM_CYDRAG)) {
                    s->drag_armed=0;if(GetCapture()==w)ReleaseCapture();
                    if(s->event&&s->drag_ready) {Event cb=s->event;void *user=s->user;cb(user,4);}
                }
            }
            {
                uint32_t next_hover=island_hit_btn(s,w,(short)LOWORD(lp),(short)HIWORD(lp));
                if(next_hover!=s->hover_btn){s->hover_btn=next_hover;InvalidateRect(w,NULL,FALSE);}
            }
            return 0;
        case WM_MOUSELEAVE:
            s->hovered=0;s->hover_btn=IBTN_NONE;
            if(s->hover_intent==1){s->hover_intent=0;KillTimer(w,hover_timer);}
            if(s->visual.hover_expand&&s->expanded&&!s->hover_pinned&&!s->dragging&&!s->drag_armed&&!s->recording&&!s->moving){
                s->hover_intent=2;(void)SetTimer(w,hover_timer,450u,NULL);
            }
            shelf_retarget_mode(&s->hover_track,0.0f,shelf_now_ms(),160,shelf_visual_motion(s->visual),s->visual.effect!=0);
            schedule(s,w);return 0;
        case WM_CANCELMODE:case WM_CAPTURECHANGED:
            if(s->moving){int moved=s->moving==2;s->moving=0;if(moved){publish_access(s,w);if(s->event)s->event(s->user,7);}}
            s->drag_armed=0;
            if(s->press_btn){s->press_btn=IBTN_NONE;InvalidateRect(w,NULL,FALSE);}
            return 0;
        case WM_RBUTTONUP: {
            if(s->recording||s->moving||s->dragging)return 0;
            int px=(short)LOWORD(lp),py=(short)HIWORD(lp);
            if(s->expanded&&!s->expansion.active&&island_hit_btn(s,w,px,py)==IBTN_TIMER&&s->visual.widget_timer){
                island_switch_timer_mode(s,w);
                return 0;
            }
            POINT pt={px,py};
            if(ClientToScreen(w,&pt))island_open_context_menu(s,w,pt);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if(s->recording||s->moving||s->dragging)return 0;
            int delta=(short)HIWORD(wp);
            if(!delta)return 0;
            POINT pt={(short)LOWORD(lp),(short)HIWORD(lp)};
            RECT rc={0};
            if(ScreenToClient(w,&pt)&&GetClientRect(w,&rc)){
                IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,1);
                if(s->expanded&&!s->expansion.active&&s->shown_count>0&&pt.y>=l.prev_btn.top&&pt.y<=l.prev_btn.bottom){
                    invoke_event(s,delta>0?8u:9u);
                    return 0;
                }
            }
            if(s->visual.widget_media){
                if(shelf_audio_step(delta>0?4:-4,&s->volume_percent,&s->volume_muted)){
                    s->volume_valid=1;
                    InvalidateRect(w,NULL,FALSE);
                }else{
                    island_send_media_key(delta>0?VK_VOLUME_UP:VK_VOLUME_DOWN);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if(s->moving){int moved=s->moving==2;s->moving=0;if(GetCapture()==w)ReleaseCapture();if(moved){publish_access(s,w);if(s->event)s->event(s->user,7);return 0;}}
            if(s->drag_armed) {s->drag_armed=0;if(GetCapture()==w)ReleaseCapture();return 0;}
            uint32_t pressed=s->press_btn;
            s->press_btn=IBTN_NONE;
            if(GetCapture()==w)ReleaseCapture();
            int px=(short)LOWORD(lp),py=(short)HIWORD(lp);
            uint32_t hit=island_hit_btn(s,w,px,py);
            InvalidateRect(w,NULL,FALSE);
            if(pressed!=IBTN_NONE&&pressed!=hit)return 0;
            if(!s->expanded||hit==IBTN_HEADER) {
                toggle_expansion(s,w);
            } else if(!s->expansion.active) {
                switch(hit){
                    case IBTN_WEATHER: island_invoke_action(s,w,7); break;
                    case IBTN_TIMER: island_invoke_action(s,w,8); break;
                    case IBTN_PREV: island_invoke_action(s,w,4); break;
                    case IBTN_NEXT: island_invoke_action(s,w,5); break;
                    case IBTN_REMOVE: island_invoke_action(s,w,6); break;
                    case IBTN_MEDIA_PREV: island_invoke_action(s,w,9); break;
                    case IBTN_MEDIA_PLAY: island_invoke_action(s,w,10); break;
                    case IBTN_MEDIA_NEXT: island_invoke_action(s,w,11); break;
                    case IBTN_MEDIA_MUTE: island_invoke_action(s,w,12); break;
                    case IBTN_LUA: island_invoke_action(s,w,13); break;
                    case IBTN_WHEEL: island_invoke_action(s,w,1); break;
                    case IBTN_SETTINGS: island_invoke_action(s,w,2); break;
                    case IBTN_CLOSE: island_invoke_action(s,w,3); break;
                    default: break;
                }
            }
            return 0;
        }
        case WM_INPUT: {
            if(!s->raw_mouse_registered||s->closing||s->recording||s->moving||s->dragging||s->fullscreen_hidden)break;
            RAWINPUT ri={0};
            UINT sz=sizeof(ri);
            UINT got=GetRawInputData((HRAWINPUT)lp,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER));
            if(got!=(UINT)-1&&got>=sizeof(RAWINPUTHEADER)+sizeof(RAWMOUSE)&&ri.header.dwType==RIM_TYPEMOUSE){
                USHORT flags=ri.data.mouse.usButtonFlags;
                uint64_t now=shelf_now_ms();
                if(s->visual.trigger==4){
                    int down=(s->visual.hotkey_key==VK_XBUTTON1)?((flags&RI_MOUSE_BUTTON_4_DOWN)!=0):((flags&RI_MOUSE_BUTTON_5_DOWN)!=0);
                    int up=(s->visual.hotkey_key==VK_XBUTTON1)?((flags&RI_MOUSE_BUTTON_4_UP)!=0):((flags&RI_MOUSE_BUTTON_5_UP)!=0);
                    if(down&&s->visual.confirm==1){s->last_raw_trigger_ms=now;invoke_wheel_from(s,6);}
                    else if(up&&s->visual.confirm!=1){s->last_raw_trigger_ms=now;invoke_wheel(s);}
                }else if(s->visual.trigger==1||s->visual.trigger==2){
                    if((flags&RI_MOUSE_MIDDLE_BUTTON_DOWN)&&s->visual.confirm==1){s->last_raw_trigger_ms=now;invoke_wheel_from(s,6);}
                    else if((flags&RI_MOUSE_MIDDLE_BUTTON_UP)&&s->visual.confirm!=1){s->last_raw_trigger_ms=now;invoke_wheel(s);}
                }
            }
            break;
        }
        case WM_XBUTTONDOWN:case WM_XBUTTONUP: {
            UINT button=HIWORD(wp);if(button!=XBUTTON1&&button!=XBUTTON2)return 0;
            uint32_t key=button==XBUTTON1?VK_XBUTTON1:VK_XBUTTON2;
            if(s->closing)return TRUE;
            if(s->recording){
                if(msg==WM_XBUTTONUP){
                    s->visual.trigger=4;s->visual.hotkey_key=key;s->visual.hotkey_mods=0;
                    s->recording=0;
                    SetWindowTextW(w,L"Smart Shelf Island");
                    hotkey(s,w);
                    if(s->event)s->event(s->user,3);
                }
                return TRUE;
            }
            if(s->visual.trigger!=4||s->visual.hotkey_key!=key)return 0;
            if(s->last_raw_trigger_ms&&shelf_now_ms()-s->last_raw_trigger_ms<80u)return TRUE;
            if(msg==WM_XBUTTONDOWN&&s->visual.confirm==1)invoke_wheel_from(s,6);
            if(msg==WM_XBUTTONUP&&s->visual.confirm!=1)invoke_wheel(s);
            return TRUE;
        }
        case WM_MBUTTONDOWN:
            if(s->last_raw_trigger_ms&&shelf_now_ms()-s->last_raw_trigger_ms<80u)return 0;
            if(s->visual.trigger!=0&&s->visual.trigger!=4&&s->visual.confirm==1)invoke_wheel_from(s,6);
            return 0;
        case WM_MBUTTONUP:
            if(s->last_raw_trigger_ms&&shelf_now_ms()-s->last_raw_trigger_ms<80u)return 0;
            if(s->visual.trigger!=0&&s->visual.trigger!=4&&s->visual.confirm!=1)invoke_wheel(s);
            return 0;
        case WM_HOTKEY:
            if(wp==(WPARAM)hotkey_id&&s->hotkey_registered) invoke_wheel_from(s,5);
            return 0;
        case WM_SYSKEYDOWN:case WM_KEYDOWN:
            if(s->recording) {
                if(wp==VK_ESCAPE) {s->recording=0;SetWindowTextW(w,L"Smart Shelf Island");hotkey(s,w);InvalidateRect(w,NULL,FALSE);return 0;}
                if(lp&(1L<<30)) return 0;
                uint32_t mods=(GetKeyState(VK_MENU)<0?1u:0u)|(GetKeyState(VK_CONTROL)<0?2u:0u)|(GetKeyState(VK_SHIFT)<0?4u:0u);
                if(!shelf_valid_chord((uint32_t)wp,mods)) return 0;
                uint32_t oldkey=s->visual.hotkey_key,oldmods=s->visual.hotkey_mods;
                if(s->visual.trigger==4)s->visual.trigger=0;
                s->visual.hotkey_key=(uint32_t)wp;s->visual.hotkey_mods=mods;s->recording=0;
                SetWindowTextW(w,L"Smart Shelf Island");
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
            if(wp==VK_LEFT||wp==VK_UP) {
                island_step_focus(s,-1);
                InvalidateRect(w,NULL,FALSE);publish_access(s,w);return 0;
            }
            if(wp==VK_TAB||wp==VK_RIGHT||wp==VK_DOWN) {
                island_step_focus(s,wp==VK_TAB&&GetKeyState(VK_SHIFT)<0?-1:1);
                InvalidateRect(w,NULL,FALSE);publish_access(s,w);return 0;
            }
            if((wp==VK_RETURN||wp==VK_SPACE)&&!(lp&(1L<<30))) {
                island_invoke_action(s,w,(LONG)s->focus_part);
                return 0;
            }
            break;
        case WM_DWMCOMPOSITIONCHANGED:
            if(pulse_backdrop_active(w)){
                if(!pulse_backdrop_request(w,s->visual.island_palette==7,backdrop_type(s))){recover_cpu(s,w);return 0;}
                InvalidateRect(w,NULL,FALSE);
            }
            return 0;
        case WM_DPICHANGED:case WM_DISPLAYCHANGE:case WM_SETTINGCHANGE:
            {ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);if(c&&c->gpu&&!c->busy)c->gpu->interval_ms=0;}
            if(pulse_liquid_enabled(w)){ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);if(c&&c->gpu&&!c->busy)pulse_liquid_capture_release(&c->gpu->liquid);if(pulse_liquid_admitted(w))arm_liquid_timer(w,pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,1));}
            if(!s->resizing&&!s->moving){shelf_stop_animation_timer(w,island_timer);schedule(s,w);}return 0;
        case WM_SETFOCUS:InvalidateRect(w,NULL,FALSE);break;
        case WM_KILLFOCUS:
            InvalidateRect(w,NULL,FALSE);
            if(s->recording) {s->recording=0;SetWindowTextW(w,L"Smart Shelf Island");hotkey(s,w);InvalidateRect(w,NULL,FALSE);}break;
        case WM_CLOSE:begin_close(s,w);return 0;
        case WM_NCDESTROY:
            shelf_menu_close(&s->menu_window);
            shelf_stop_animation_timer(w,island_timer);
            stop_liquid_timer(w);
            KillTimer(w,aux_timer);
            KillTimer(w,hover_timer);
            shelf_cache_destroy(w);
            RemovePropW(w,PULSE_LIQUID_PROP);
            RemovePropW(w,PULSE_LIQUID_ERROR_PROP);
            RemovePropW(w,PULSE_LIQUID_MASK_PROP);
            RemovePropW(w,PULSE_BACKDROP_PROP);
            RemovePropW(w,presented_material_prop);
            RemovePropW(w,shelf_drag_prop);
            if(s->dragging)retain_module();
            shelf_access_close(&s->access);
            if(s->hotkey_registered) {UnregisterHotKey(w,hotkey_id);s->hotkey_registered=0;}
            if(s->raw_mouse_registered) {RAWINPUTDEVICE rid={0x01,0x02,RIDEV_REMOVE,NULL};(void)RegisterRawInputDevices(&rid,1,sizeof(rid));s->raw_mouse_registered=0;}
            s->window=NULL;
            RemoveWindowSubclass(w,proc,id);
            detach(s,w);
            break;
        default:break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}
/* Retire old HWND-specific resources before binding the replacement.
 * Preserve logical content and tracks; discard transient input state. */
static int wants_backdrop(const Island *s) {
    /* Without permission, use the per-pixel rounded glass material. The
       DWM blur styles remain separate, explicit visual choices. */
    if(s->visual.island_style==PULSE_MATERIAL_LIQUID)return s->liquid_allowed?2:0;
    if(s->visual.island_style==PULSE_MATERIAL_SYSTEM_ACRYLIC)return 1;
    if(s->visual.island_style==PULSE_MATERIAL_MICA)return 3;
    if(s->visual.island_style==PULSE_MATERIAL_MICA_ALT)return 4;
    return 0;
}
static DWORD backdrop_type(const Island *s){
    return s->visual.island_style==PULSE_MATERIAL_MICA?2:
           s->visual.island_style==PULSE_MATERIAL_MICA_ALT?4:3;
}
static HWND create_liquid(RECT r) {
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(GetSystemMetrics(SM_REMOTESESSION)||(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)))return NULL;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"Smart Shelf Island",
        WS_POPUP,r.left,r.top,r.right-r.left,r.bottom-r.top,NULL,NULL,NULL,NULL);
    if(!w)return NULL;
    if(pulse_liquid_consent(w))return w;
    DestroyWindow(w);return NULL;
}
static HWND create_backdrop(Island *s,RECT r) {
    DWORD type=backdrop_type(s);
    /* DWM paints Desktop Acrylic as solid on a bare popup. Keep overlapped
     * frame + caption + thickframe without WS_SYSMENU/WS_MINIMIZEBOX/WS_MAXIMIZEBOX
     * so Windows 11 never paints a phantom top-right close button. */
    DWORD style=type==3?(WS_OVERLAPPED|WS_CAPTION|WS_THICKFRAME):WS_POPUP;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,L"STATIC",L"Smart Shelf Island",
        style,r.left,r.top,r.right-r.left,r.bottom-r.top,NULL,NULL,NULL,NULL);
    if(!w)return NULL;
    if(pulse_backdrop_request(w,s->visual.island_palette==7,type))return w;
    DestroyWindow(w);return NULL;
}
static int attach_window(Island *s,HWND w) {
    if(!SetWindowSubclass(w,proc,subclass_id,(DWORD_PTR)s))return 0;
    return !acrylic_frame(w)||SetWindowPos(w,NULL,0,0,0,0,
        SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
}
static void replace_window(Island *s,HWND old,int system) {
    if(s->window!=old)return;
    shelf_menu_close(&s->menu_window);
    if(s->closing||s->dragging){DestroyWindow(old);return;}
    if(pulse_liquid_enabled(old))revoke_liquid(old);
    RECT bounds={0};HWND fresh=NULL;
    if(system&&GetWindowRect(old,&bounds)){
        if(system==2)fresh=create_liquid(bounds);
        if(!fresh&&system!=2)fresh=create_backdrop(s,bounds);
    }
    if(!fresh)fresh=shelf_create_cpu_replacement(old,L"Smart Shelf Island");
    if(!fresh){DestroyWindow(old);return;}
    int restore_focus=GetFocus()==old;
    s->moving=0;s->region_diameter=0;s->resizing=0;
    s->drag_armed=0;s->drag_active=0;s->hovered=0;s->hover_btn=IBTN_NONE;s->press_btn=IBTN_NONE;
    shelf_snap(&s->drop_track,0);shelf_snap(&s->hover_track,0);
    if(GetCapture()==old)ReleaseCapture();
    if(!DestroyWindow(old)&&IsWindow(old)){
        DestroyWindow(fresh);ShowWindow(old,SW_HIDE);retain_module();return;
    }
    s->window=fresh;s->layer_mode=0;
    if(!attach_window(s,fresh)){
        DestroyWindow(fresh);s->window=NULL;return;
    }
    if(s->drop_ready)(void)attach(s,fresh);
    hotkey(s,fresh);
    sync_aux_timer(s,fresh);
    resize(s,fresh);schedule(s,fresh);
    if(s->window!=fresh)return;
    ShowWindow(fresh,s->fullscreen_hidden?SW_HIDE:SW_SHOWNOACTIVATE);
    if(restore_focus&&!s->fullscreen_hidden){SetForegroundWindow(fresh);SetFocus(fresh);}
    InvalidateRect(fresh,NULL,FALSE);UpdateWindow(fresh);
}
static void recover_cpu(Island *s,HWND old) {replace_window(s,old,0);}
int shelf_island_close(Island *s) {
    shelf_menu_close(&s->menu_window);
    s->event=NULL;s->drop=NULL;s->drop_ready=0;s->drag_ready=0;s->drag_armed=0;s->liquid_allowed=0;
    if(s->dragging)retain_module();
    if(!s->window) return !s->dragging;
    HWND w=s->window;
    revoke_liquid(w);
    KillTimer(w,aux_timer);
    KillTimer(w,hover_timer);
    shelf_stop_animation_timer(w,island_timer);
    RemovePropW(w,shelf_drag_prop);
    shelf_access_close(&s->access);
    if(s->hotkey_registered) {UnregisterHotKey(w,hotkey_id);s->hotkey_registered=0;}
    if(s->raw_mouse_registered) {RAWINPUTDEVICE rid={0x01,0x02,RIDEV_REMOVE,NULL};(void)RegisterRawInputDevices(&rid,1,sizeof(rid));s->raw_mouse_registered=0;}
    detach(s,w);
    if(DestroyWindow(w)||!IsWindow(w)) {s->window=NULL;return !s->dragging;}
    retain_module();ShowWindow(w,SW_HIDE);return 0;
}
int shelf_island_open(Island *s) {
    if(s->dragging)return 0;
    if(s->window) return 1;
    s->backdrop_requested=(uint32_t)wants_backdrop(s);
    RECT initial={0,0,224,42};
    HWND w=s->backdrop_requested==2?create_liquid(initial):NULL;
    if(!w&&s->backdrop_requested&&s->backdrop_requested!=2)w=create_backdrop(s,initial);
    if(!w)w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|shelf_render_window_style(),L"STATIC",L"Smart Shelf Island",
        WS_POPUP,0,0,224,42,NULL,NULL,NULL,NULL);
    if(!w) return 0;
    uint64_t now=shelf_now_ms();
    pulse_render_material_retarget(&s->material,pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style),now,0);
    s->window=w;s->expanded=0;s->feedback=0;s->drag_active=0;s->focus_part=0;s->closing=0;s->recording=0;
    s->layer_mode=0;s->layer_alpha=0;s->moving=0;s->region_diameter=0;s->resizing=0;
    s->hovered=0;s->hover_btn=IBTN_NONE;s->press_btn=IBTN_NONE;s->fullscreen_hidden=0;s->clock_minute=0xFFFFu;
    s->hover_pinned=0;s->hover_intent=0;s->raw_mouse_registered=0;s->last_move_ms=0;s->last_raw_trigger_ms=0;s->menu_window=NULL;
    if(s->timer_seconds==0&&!s->timer_running)s->timer_seconds=s->timer_mode?300u:1500u;
    (void)island_refresh_audio(s);
    s->shown_count=s->count;s->shown_selected=s->selected;s->previous_count=s->count;s->previous_selected=s->selected;
    shelf_snap(&s->hover_track,0.0f);shelf_snap(&s->drop_track,0.0f);shelf_snap(&s->count_track,1.0f);shelf_snap(&s->wheel_track,0.0f);
    shelf_snap(&s->feedback_track,0.0f);
    shelf_snap(&s->expansion,0.0f);shelf_snap(&s->opacity,0.0f);
    if(!attach_window(s,w)) {
        DestroyWindow(w);s->window=NULL;return 0;
    }
    if(s->gpu_peer)(void)pulse_surface_share_device(w,s->gpu_peer);
    POINT cursor;
    if(GetCursorPos(&cursor)) SetWindowPos(w,NULL,cursor.x,cursor.y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
    resize(s,w);
    if(s->drop_ready) (void)attach(s,w);
    hotkey(s,w);
    sync_aux_timer(s,w);
    shelf_retarget(&s->opacity,1.0f,now,shelf_duration(s->visual,150),shelf_visual_motion(s->visual));
    schedule(s,w);
    if(s->window==w){ShowWindow(w,SW_SHOWNOACTIVATE);UpdateWindow(w);}
    return s->window!=NULL;
}
void shelf_island_update(Island *s) {
    if(s->window&&!s->closing) {
        uint64_t now=shelf_now_ms();
        pulse_render_material_retarget(&s->material,pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style),
            now,shelf_visual_motion(s->visual)?shelf_duration(s->visual,220):0);
        if(s->visual.island_style!=PULSE_MATERIAL_LIQUID)s->liquid_allowed=0;
        uint32_t requested=(uint32_t)wants_backdrop(s);
        if(requested!=2&&pulse_liquid_enabled(s->window))revoke_liquid(s->window);
        if(requested!=s->backdrop_requested&&!s->moving&&!s->dragging){
            s->backdrop_requested=requested;
            replace_window(s,s->window,(int)requested);
            if(!s->window)return;
        }
        if(s->shown_count!=s->count||s->shown_selected!=s->selected){
            s->previous_count=s->shown_count;s->previous_selected=s->shown_selected;
            s->shown_count=s->count;s->shown_selected=s->selected;
            shelf_snap(&s->count_track,0.0f);shelf_retarget(&s->count_track,1.0f,now,180,shelf_visual_motion(s->visual));
        }
        if(pulse_liquid_enabled(s->window)&&pulse_liquid_admitted(s->window))arm_liquid_timer(s->window,pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,1));
        hotkey(s,s->window);
        sync_aux_timer(s,s->window);
        if(!s->visual.hide_fullscreen&&s->fullscreen_hidden){s->fullscreen_hidden=0;ShowWindow(s->window,SW_SHOWNOACTIVATE);}
        schedule(s,s->window);
    }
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
