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
    uint32_t media_active,media_playing,media_art_valid,media_art_w,media_art_h,spectrum_phase;
    uint64_t media_art_gen,media_pos_ms,media_dur_ms,media_seek_target_ms,media_updated_ms;
    const uint8_t *media_art_bgra;
    WCHAR media_title[64];
    WCHAR media_artist[64];
    float audio_peak;
    float spectrum[5];
    uint32_t hud_kind,hud_value,hud_aux,prev_ac_line,prev_bat_pct,power_init;
    uint64_t hud_until_ms;
    WCHAR hud_text[48];
    uint32_t active_tab,shelf_slot_count;
    int32_t shelf_slot_selected;
    uint32_t shelf_slot_reserved;
    uint64_t shelf_slot_ids[4];
    uint32_t shelf_thumb_valid[4];
    uint64_t shelf_thumb_gen[4];
    const uint8_t *shelf_thumb_bgra[4];
    WCHAR shelf_slot_names[4][40];
    uint32_t tucked,gpu_backend;
    ShelfTrack tuck_track;
    uint64_t follow_since_ms;
    HMONITOR follow_monitor;
    WCHAR weather_detail[48];
    int32_t lua_progress;
    uint32_t lua_accent;
    uint32_t lua_img_valid,lua_img_w,lua_img_h,lua_img_reserved;
    uint64_t lua_img_gen;
    const uint8_t *lua_img_bgra;
} Island;
typedef struct {
    IDropTarget iface;
    LONG refs;
    Island *owner;
} Target;
_Static_assert(sizeof(View)==16 && offsetof(View,length)==8,"view ABI");
static const UINT_PTR island_timer=91,liquid_timer=92,aux_timer=93,hover_timer=95,spectrum_timer=96;
static void schedule(Island *s,HWND w);
static void sync_tuck(Island *s,HWND w,int animate_now);
#define LIQUID_INTERVAL_PROP L"PulseExtras.Render.LensInterval.v1"
static void stop_liquid_timer(HWND w){RemovePropW(w,LIQUID_INTERVAL_PROP);KillTimer(w,liquid_timer);}
static void arm_liquid_timer(HWND w,uint32_t ms){
    if((uintptr_t)GetPropW(w,LIQUID_INTERVAL_PROP)==ms)return;
    if(SetTimer(w,liquid_timer,ms,NULL))SetPropW(w,LIQUID_INTERVAL_PROP,(HANDLE)(uintptr_t)ms);
}
static int island_cursor_top_edge(HWND w){
    POINT pt={0};MONITORINFO mi={.cbSize=sizeof(mi)};
    if(!GetCursorPos(&pt)||!GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&mi))return 0;
    int cx=(mi.rcWork.left+mi.rcWork.right)/2;
    int half=shelf_dpi_scale(w,150);
    int band=shelf_dpi_scale(w,12);
    return pt.y>=mi.rcMonitor.top&&pt.y<=mi.rcWork.top+band&&pt.x>=cx-half&&pt.x<=cx+half;
}
static int island_should_tuck(const Island *s,HWND w){
    if(!s->visual.auto_hide||s->visual.island_position!=0)return 0;
    if(s->expanded||s->hovered||s->drag_active||s->recording||s->moving||s->dragging||s->menu_window||s->task_active)return 0;
    if(s->hud_kind!=0&&shelf_now_ms()<s->hud_until_ms)return 0;
    if(w&&island_cursor_top_edge(w))return 0;
    return 1;
}
static void sync_tuck(Island *s,HWND w,int animate_now){
    if(!w||!IsWindow(w)||s->closing)return;
    uint32_t want=(uint32_t)island_should_tuck(s,w);
    if(want==s->tucked&&(animate_now||(!s->tuck_track.active&&fabsf(s->tuck_track.current-(float)want)<0.001f)))return;
    s->tucked=want;
    shelf_retarget(&s->tuck_track,want?1.0f:0.0f,shelf_now_ms(),shelf_duration(s->visual,200u),animate_now&&shelf_visual_motion(s->visual));
    schedule(s,w);
}
static void island_show_hud(Island *s,HWND w,uint32_t kind,uint32_t value,uint32_t aux,const WCHAR *label,uint32_t duration_ms){
    if(!s||s->closing)return;
    s->hud_kind=kind;
    s->hud_value=value>100u?100u:value;
    s->hud_aux=aux;
    s->hud_until_ms=shelf_now_ms()+duration_ms;
    if(label)lstrcpynW(s->hud_text,label,48);
    else s->hud_text[0]=0;
    if(w&&IsWindow(w)&&!s->fullscreen_hidden){
        sync_tuck(s,w,1);
        InvalidateRect(w,NULL,FALSE);
    }
}
static const WCHAR audio_cache_prop[]=L"PulseExtras.Shelf.AudioCache.v1";
static ShelfAudioCache *island_audio_cache(HWND w){
    if(!w||!IsWindow(w))return NULL;
    ShelfAudioCache *c=(ShelfAudioCache *)GetPropW(w,audio_cache_prop);
    if(!c){
        c=(ShelfAudioCache *)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*c));
        if(c&&!SetPropW(w,audio_cache_prop,(HANDLE)c)){HeapFree(GetProcessHeap(),0,c);c=NULL;}
    }
    return c;
}
static void island_audio_cache_free(HWND w){
    if(!w)return;
    ShelfAudioCache *c=(ShelfAudioCache *)RemovePropW(w,audio_cache_prop);
    if(c){shelf_audio_cache_release(c);HeapFree(GetProcessHeap(),0,c);}
}
static int island_refresh_audio(Island *s,HWND w,int emit_hud){
    if(!s->visual.widget_media)return 0;
    uint64_t now=shelf_now_ms();
    ShelfAudioCache *c=island_audio_cache(w);
    if(emit_hud&&c&&c->last_poll_ms&&now>=c->last_poll_ms&&now-c->last_poll_ms<2000u)return 0;
    if(c)c->last_poll_ms=now;
    uint32_t pct=0,muted=0;
    uint32_t valid=(uint32_t)shelf_audio_cache_query(c,now,&pct,&muted);
    int had=s->volume_valid!=0;
    int changed=(valid!=s->volume_valid)||(valid&&(pct!=s->volume_percent||muted!=s->volume_muted));
    s->volume_valid=valid;
    if(valid){s->volume_percent=pct;s->volume_muted=muted;}
    if(emit_hud&&had&&valid&&changed){
        WCHAR buf[48]={0};
        if(muted)lstrcpynW(buf,L"静音",48);
        else swprintf(buf,48,L"音量 %u%%",pct);
        island_show_hud(s,w,1u,muted?0u:pct,muted,buf,1800u);
    }
    return changed;
}
static void island_refresh_power(Island *s,HWND w,int emit_hud){
    SYSTEM_POWER_STATUS ps={0};
    if(!GetSystemPowerStatus(&ps))return;
    if(ps.BatteryFlag==128||ps.BatteryFlag==255)return;
    uint32_t ac=(ps.ACLineStatus==1)?1u:0u;
    uint32_t pct=(ps.BatteryLifePercent<=100)?(uint32_t)ps.BatteryLifePercent:100u;
    if(!s->power_init){
        s->prev_ac_line=ac;s->prev_bat_pct=pct;s->power_init=1;
        return;
    }
    if(emit_hud){
        if(ac!=s->prev_ac_line){
            WCHAR buf[48]={0};
            if(ac)swprintf(buf,48,L"已接通电源 %u%%",pct);
            else swprintf(buf,48,L"使用电池 %u%%",pct);
            island_show_hud(s,w,2u,pct,ac,buf,2200u);
        }else if(!ac&&pct<=20u&&s->prev_bat_pct>20u){
            WCHAR buf[48]={0};
            swprintf(buf,48,L"电量偏低 %u%%",pct);
            island_show_hud(s,w,2u,pct,0u,buf,2600u);
        }
    }
    s->prev_ac_line=ac;s->prev_bat_pct=pct;
}
static void sync_spectrum_timer(Island *s,HWND w){
    int want=(!s->closing&&!s->fullscreen_hidden&&!s->tucked&&s->visual.widget_media&&s->media_active&&s->media_playing&&shelf_visual_motion(s->visual));
    if(want)(void)SetTimer(w,spectrum_timer,55u,NULL);
    else {
        KillTimer(w,spectrum_timer);
        for(int i=0;i<5;i++)s->spectrum[i]*=0.2f;
    }
}
static void island_step_spectrum(Island *s,HWND w){
    float peak=0.0f;
    if(shelf_audio_cache_peak(island_audio_cache(w),shelf_now_ms(),&peak))s->audio_peak=peak;
    else s->audio_peak=s->media_playing?0.42f:0.0f;
    float base=s->media_playing?(s->audio_peak>0.03f?s->audio_peak:0.22f):0.0f;
    s->spectrum_phase=(s->spectrum_phase+1u)%360u;
    static const float weights[5]={0.68f,0.95f,1.0f,0.88f,0.62f};
    static const float shifts[5]={0.0f,1.25f,2.45f,3.80f,5.05f};
    float t=(float)s->spectrum_phase*0.24f;
    for(int i=0;i<5;i++){
        float wave=0.58f+0.42f*sinf(t*(1.0f+0.13f*(float)i)+shifts[i]);
        float target=base*weights[i]*wave;
        if(s->media_playing&&target<0.14f)target=0.14f;
        if(target>1.0f)target=1.0f;
        s->spectrum[i]=s->spectrum[i]*0.48f+target*0.52f;
    }
}
static void sync_aux_timer(Island *s,HWND w){
    int follow=(s->visual.island_monitor==PULSE_MONITOR_FOLLOW_CURSOR);
    if(!s->closing&&(s->expanded||s->visual.widget_clock||s->visual.hide_fullscreen||s->visual.widget_timer||s->visual.widget_media||s->visual.auto_hide||follow)){
        uint32_t ms=(!s->fullscreen_hidden&&s->expanded)?150u:(!s->fullscreen_hidden&&(s->visual.auto_hide||follow))?200u:(!s->fullscreen_hidden&&s->visual.widget_media)?350u:1000u;
        (void)SetTimer(w,aux_timer,ms,NULL);
    }else KillTimer(w,aux_timer);
    sync_spectrum_timer(s,w);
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
    if(owner&&owner->dragging){*effect=DROPEFFECT_NONE;return S_OK;}
    FORMATETC f=file_format();
    *effect=owner&&owner->drop_ready&&obj&&(*effect&DROPEFFECT_COPY)&&
        IDataObject_QueryGetData(obj,&f)==S_OK?DROPEFFECT_COPY:DROPEFFECT_NONE;
    owner=target(p)->owner;
    if(owner&&!owner->dragging) {owner->drag_active=*effect==DROPEFFECT_COPY;if(owner->drag_active)owner->active_tab=1;signal_feedback(owner,owner->drag_active?1u:3u);}
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE over(IDropTarget *p,DWORD keys,POINTL pt,DWORD *effect) {
    (void)keys;(void)pt;
    if(!effect) return E_POINTER;
    Island *owner=target(p)->owner;
    if(owner&&owner->dragging){*effect=DROPEFFECT_NONE;return S_OK;}
    *effect=owner&&owner->drop_ready&&(*effect&DROPEFFECT_COPY)?DROPEFFECT_COPY:DROPEFFECT_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE leave(IDropTarget *p) {
    Island *owner=target(p)->owner;
    if(owner&&!owner->dragging) {owner->drag_active=0;signal_feedback(owner,4);}
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE drop_files(IDropTarget *p,IDataObject *obj,DWORD keys,POINTL pt,DWORD *effect) {
    (void)keys;(void)pt;
    if(!effect) return E_POINTER;
    DWORD allowed=*effect;
    *effect=DROPEFFECT_NONE;
    Target *t=target(p);
    if(!t->owner||t->owner->dragging||!t->owner->drop_ready||!obj||!(allowed&DROPEFFECT_COPY)) return S_OK;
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
    RECT tabs[3];
    RECT prev_btn,item_box,next_btn,remove_btn,clear_btn;
    RECT shelf_cards[4];
    RECT media_card,media_art,media_title,media_artist,media_spec;
    RECT media_seek,media_time_l,media_time_r;
    RECT media[4];
    RECT tool_timer_box,tool_timer_btn,tool_presets[4];
    RECT tool_weather_box,tool_lua_box;
    RECT lua_box;
    RECT actions[3];
    int tab,tab_count,has_media,has_media_card,has_weather,has_timer,has_remove,has_lua,tool_count;
} IslandLayout;
static int island_expanded_height_dip(const Island *s){
    (void)s;
    return 226;
}
static int island_compact_width_dip(const Island *s){
    int base=224;
    if(s->visual.widget_media&&s->media_active&&s->media_playing)base=276;
    if(s->visual.widget_clock)base+=46;
    if(s->visual.widget_timer)base+=56;
    if(s->visual.widget_weather&&s->weather_text[0])base+=68;
    if(s->lua_active&&s->lua_badge[0])base+=64;
    if(s->lua_active&&s->lua_img_valid)base+=26;
    return base;
}
static IslandLayout island_compute_layout(Island *s,HWND w,int width,int height,int q){
    IslandLayout l={0};
    int pad=scaled(w,10)*q,gap=scaled(w,6)*q;
    int r0=vertical(s,w,40)*q;
    l.has_weather=(s->visual.widget_weather!=0);
    l.has_timer=(s->visual.widget_timer!=0);
    l.has_lua=(s->lua_active!=0);
    l.tool_count=l.has_timer+l.has_weather+l.has_lua;
    l.tab_count=l.tool_count>0?3:2;
    l.tab=(int)(s->active_tab<(uint32_t)l.tab_count?s->active_tab:0u);
    l.header=(RECT){0,0,width,r0};
    int right_edge=width-pad;
    if(l.has_weather){
        int ww=scaled(w,94)*q;
        if(ww>width/3)ww=width/3;
        l.weather_btn=(RECT){right_edge-ww,scaled(w,6)*q,right_edge,r0-scaled(w,6)*q};
        right_edge=l.weather_btn.left-gap;
    }
    if(l.has_timer){
        int tw=scaled(w,70)*q;
        if(tw>width/4)tw=width/4;
        l.timer_btn=(RECT){right_edge-tw,scaled(w,6)*q,right_edge,r0-scaled(w,6)*q};
    }
    /* Segmented 2- or 3-tab bar (Tools tab hidden when all tools are off) */
    int tab_top=r0+scaled(w,2)*q,tab_bot=tab_top+vertical(s,w,26)*q;
    int tab_avail=width-pad*2-gap*(l.tab_count-1);
    int tw=tab_avail>0?tab_avail/l.tab_count:0;
    for(int i=0;i<l.tab_count;i++){
        int x0=pad+i*(tw+gap);
        int x1=(i==l.tab_count-1)?(width-pad):(x0+tw);
        l.tabs[i]=(RECT){x0,tab_top,x1,tab_bot};
    }
    int body_top=tab_bot+scaled(w,6)*q;
    int act_h=vertical(s,w,30)*q;
    int act_bot=height-scaled(w,10)*q;
    int act_top=act_bot-act_h;
    int body_bot=act_top-scaled(w,6)*q;
    int act_avail=width-pad*2-gap*2;
    int aw=act_avail>0?act_avail/3:0;
    for(int i=0;i<3;i++){
        int x0=pad+i*(aw+gap);
        int x1=(i==2)?(width-pad):(x0+aw);
        l.actions[i]=(RECT){x0,act_top,x1,act_bot};
    }
    l.has_media=(s->visual.widget_media!=0);
    l.has_media_card=(s->visual.widget_media!=0&&s->media_active!=0);
    l.has_remove=(s->shown_count>0);

    if(l.tab==0){
        /* Tab 0: Overview (Now Playing Card + Vector Media Controls, or Quick Shelf when media off) */
        int cur_y=body_top;
        if(l.has_media){
            int card_h=vertical(s,w,64)*q;
            l.media_card=(RECT){pad,cur_y,width-pad,cur_y+card_h};
            int art_s=scaled(w,44)*q;
            if(art_s>card_h-scaled(w,8)*q)art_s=card_h-scaled(w,8)*q;
            int art_y=cur_y+(card_h-art_s)/2;
            l.media_art=(RECT){pad+scaled(w,8)*q,art_y,pad+scaled(w,8)*q+art_s,art_y+art_s};
            int spec_w=scaled(w,28)*q;
            int tx0=l.media_art.right+scaled(w,8)*q;
            int tx1=l.media_card.right-scaled(w,8)*q;
            int top_h=vertical(s,w,20)*q;
            int mid_h=vertical(s,w,16)*q;
            l.media_title=(RECT){tx0,cur_y+scaled(w,5)*q,tx1-spec_w-scaled(w,4)*q,cur_y+scaled(w,5)*q+top_h};
            l.media_spec=(RECT){tx1-spec_w,cur_y+scaled(w,7)*q,tx1,cur_y+scaled(w,5)*q+top_h};
            l.media_artist=(RECT){tx0,l.media_title.bottom,tx1,l.media_title.bottom+mid_h};
            int seek_top=l.media_artist.bottom+scaled(w,2)*q;
            int seek_bot=l.media_card.bottom-scaled(w,4)*q;
            int time_w=scaled(w,36)*q;
            l.media_time_l=(RECT){tx0,seek_top,tx0+time_w,seek_bot};
            l.media_time_r=(RECT){tx1-time_w,seek_top,tx1,seek_bot};
            l.media_seek=(RECT){l.media_time_l.right+scaled(w,4)*q,seek_top,l.media_time_r.left-scaled(w,4)*q,seek_bot};
            cur_y=l.media_card.bottom+scaled(w,6)*q;
            int m_bot=body_bot;
            if(m_bot-cur_y>vertical(s,w,36)*q)m_bot=cur_y+vertical(s,w,36)*q;
            int avail=width-pad*2-gap*3;
            int mw=avail>0?avail/4:0;
            for(int i=0;i<4;i++){
                int x0=pad+i*(mw+gap);
                int x1=(i==3)?(width-pad):(x0+mw);
                l.media[i]=(RECT){x0,cur_y,x1,m_bot};
            }
        }else{
            int nav_w=scaled(w,30)*q;
            int item_bot=cur_y+vertical(s,w,36)*q;
            l.prev_btn=(RECT){pad,cur_y,pad+nav_w,item_bot};
            if(l.has_remove){
                l.remove_btn=(RECT){width-pad-nav_w,cur_y,width-pad,item_bot};
                l.next_btn=(RECT){l.remove_btn.left-gap-nav_w,cur_y,l.remove_btn.left-gap,item_bot};
            }else{
                l.next_btn=(RECT){width-pad-nav_w,cur_y,width-pad,item_bot};
            }
            l.item_box=(RECT){l.prev_btn.right+gap,cur_y,l.next_btn.left-gap,item_bot};
            cur_y=item_bot+scaled(w,8)*q;
            if(l.has_lua){
                l.lua_box=(RECT){pad,cur_y,width-pad,cur_y+vertical(s,w,34)*q};
            }
        }
    }else if(l.tab==1){
        /* Tab 1: Visual 2x2 File Shelf Grid + Shelf Controls */
        int ctrl_h=vertical(s,w,28)*q;
        int grid_bot=body_bot-ctrl_h-scaled(w,6)*q;
        int grid_h=grid_bot-body_top;
        int cell_h=(grid_h-gap)/2;
        int cell_w=(width-pad*2-gap)/2;
        for(int i=0;i<4;i++){
            int col=i&1,row=i>>1;
            int x0=pad+col*(cell_w+gap);
            int x1=(col==1)?(width-pad):(x0+cell_w);
            int y0=body_top+row*(cell_h+gap);
            int y1=(row==1)?grid_bot:(y0+cell_h);
            l.shelf_cards[i]=(RECT){x0,y0,x1,y1};
        }
        l.item_box=(RECT){pad,body_top,width-pad,grid_bot};
        int c_top=grid_bot+scaled(w,6)*q,c_bot=body_bot;
        int c_avail=width-pad*2-gap*3;
        int cw=c_avail>0?c_avail/4:0;
        l.prev_btn=(RECT){pad,c_top,pad+cw,c_bot};
        l.next_btn=(RECT){l.prev_btn.right+gap,c_top,l.prev_btn.right+gap+cw,c_bot};
        l.remove_btn=(RECT){l.next_btn.right+gap,c_top,l.next_btn.right+gap+cw,c_bot};
        l.clear_btn=(RECT){l.remove_btn.right+gap,c_top,width-pad,c_bot};
    }else if(l.tool_count>0){
        /* Tab 2: Tools Hub — pack ONLY enabled tools (disabled tools vanish completely) */
        int avail_h=body_bot-body_top;
        int row_h=(avail_h-gap*(l.tool_count-1))/l.tool_count;
        int max_row=vertical(s,w,44)*q;
        if(row_h>max_row)row_h=max_row;
        int total_h=row_h*l.tool_count+gap*(l.tool_count-1);
        int cur_y=body_top+(avail_h>total_h?(avail_h-total_h)/2:0);
        if(l.has_timer){
            l.tool_timer_box=(RECT){pad,cur_y,width-pad,cur_y+row_h};
            int tbtn_w=scaled(w,86)*q;
            l.tool_timer_btn=(RECT){pad+scaled(w,4)*q,cur_y+scaled(w,3)*q,pad+scaled(w,4)*q+tbtn_w,cur_y+row_h-scaled(w,3)*q};
            int px0=l.tool_timer_btn.right+scaled(w,6)*q;
            int px1=width-pad-scaled(w,4)*q;
            int pg=scaled(w,4)*q;
            int pw=(px1-px0-pg*3)/4;
            for(int i=0;i<4;i++){
                int x0=px0+i*(pw+pg);
                int x1=(i==3)?px1:(x0+pw);
                l.tool_presets[i]=(RECT){x0,cur_y+scaled(w,4)*q,x1,cur_y+row_h-scaled(w,4)*q};
            }
            cur_y+=row_h+gap;
        }
        if(l.has_weather){
            l.tool_weather_box=(RECT){pad,cur_y,width-pad,cur_y+row_h};
            cur_y+=row_h+gap;
        }
        if(l.has_lua){
            l.tool_lua_box=(RECT){pad,cur_y,width-pad,cur_y+row_h};
            l.lua_box=l.tool_lua_box;
        }
    }
    return l;
}
enum {
    IBTN_NONE=0,IBTN_HEADER=1,IBTN_PREV=2,IBTN_NEXT=3,
    IBTN_MEDIA_PREV=4,IBTN_MEDIA_PLAY=5,IBTN_MEDIA_NEXT=6,IBTN_MEDIA_MUTE=7,
    IBTN_WHEEL=8,IBTN_SETTINGS=9,IBTN_CLOSE=10,IBTN_WEATHER=11,
    IBTN_REMOVE=12,IBTN_TIMER=13,IBTN_LUA=14,IBTN_MEDIA_SEEK=15,
    IBTN_TAB_0=16,IBTN_TAB_1=17,IBTN_TAB_2=18,
    IBTN_SHELF_0=19,IBTN_SHELF_1=20,IBTN_SHELF_2=21,IBTN_SHELF_3=22,
    IBTN_CLEAR_TRAY=23,
    IBTN_TIMER_P0=24,IBTN_TIMER_P1=25,IBTN_TIMER_P2=26,IBTN_TIMER_P3=27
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
    for(int i=0;i<l.tab_count;i++)if(pt_in(l.tabs[i],x,y))return (uint32_t)(IBTN_TAB_0+i);
    if(l.tab==0){
        if(l.has_media){
            if(l.has_media_card&&s->media_dur_ms>0&&pt_in(l.media_seek,x,y))return IBTN_MEDIA_SEEK;
            for(int i=0;i<4;i++)if(pt_in(l.media[i],x,y))return (uint32_t)(IBTN_MEDIA_PREV+i);
        }else{
            if(s->shown_count>0&&pt_in(l.prev_btn,x,y))return IBTN_PREV;
            if(s->shown_count>0&&pt_in(l.next_btn,x,y))return IBTN_NEXT;
            if(l.has_remove&&pt_in(l.remove_btn,x,y))return IBTN_REMOVE;
            if(l.has_lua&&pt_in(l.lua_box,x,y))return IBTN_LUA;
        }
    }else if(l.tab==1){
        for(uint32_t i=0;i<s->shelf_slot_count&&i<4u;i++){
            if(pt_in(l.shelf_cards[i],x,y))return (uint32_t)(IBTN_SHELF_0+i);
        }
        if(s->shown_count>0&&pt_in(l.prev_btn,x,y))return IBTN_PREV;
        if(s->shown_count>0&&pt_in(l.next_btn,x,y))return IBTN_NEXT;
        if(l.has_remove&&pt_in(l.remove_btn,x,y))return IBTN_REMOVE;
        if(s->shown_count>0&&pt_in(l.clear_btn,x,y))return IBTN_CLEAR_TRAY;
    }else{
        if(l.has_timer){
            if(pt_in(l.tool_timer_btn,x,y))return IBTN_TIMER;
            for(int i=0;i<4;i++)if(pt_in(l.tool_presets[i],x,y))return (uint32_t)(IBTN_TIMER_P0+i);
        }
        if(l.has_weather&&pt_in(l.tool_weather_box,x,y))return IBTN_WEATHER;
        if(l.has_lua&&pt_in(l.tool_lua_box,x,y))return IBTN_LUA;
    }
    for(int i=0;i<3;i++)if(pt_in(l.actions[i],x,y))return (uint32_t)(IBTN_WHEEL+i);
    return IBTN_NONE;
}
static void resize(Island *s,HWND w) {
    RECT r;MONITORINFO mi={.cbSize=sizeof(mi)};
    if(s->resizing||s->moving||!GetWindowRect(w,&r)||!GetMonitorInfoW(pulse_window_monitor(s->visual.island_monitor,w),&mi)) return;
    // Window geometry follows the bounded spring; controls admit actions only at rest.
    float p=s->expansion.current<0?0:s->expansion.current;
    float drop=shelf_unit(s->drop_track.current),hover=pulse_liquid_enabled(w)?0.0f:shelf_unit(s->hover_track.current);
    float tuck=(s->visual.island_position==0&&p<0.05f)?shelf_unit(s->tuck_track.current)*(1.0f-p*20.0f):0.0f;
    int cw=island_compact_width_dip(s);
    int ew=396;
    if(ew<cw+40)ew=cw+40;
    int eh=island_expanded_height_dip(s);
    int base_w=cw+(int)((float)(ew-cw)*p+20.0f*drop+8.0f*hover+0.5f);
    if(tuck>0.0f)base_w=base_w+(int)((float)(108-base_w)*tuck);
    int base_h=42+(int)((float)(eh-42)*p+6.0f*drop+0.5f);
    if(tuck>0.0f)base_h=base_h+(int)((float)(8-base_h)*tuck);
    int width=scaled(w,MulDiv(base_w,(int)pulse_render_scale(s->visual.island_width),100));
    int height=vertical(s,w,base_h);
    int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
    if(width>aw) width=aw;
    if(height>ah) height=ah;
    if(height<=0||width<=0)return;
    int margin=scaled(w,(int)(6.0f*(1.0f-tuck)+0.5f));
    POINT anchor=s->visual.island_position==9?pulse_window_free_anchor(mi.rcWork,width,height,s->visual.island_x,s->visual.island_y):shelf_island_anchor(mi.rcWork,width,height,margin,s->visual.island_position);
    int x=anchor.x,y=anchor.y;
    int roundness=diameter(s,w,width,height);
    int same_size=r.right-r.left==width&&r.bottom-r.top==height;
    int same_pos=r.left==x&&r.top==y;
    int host_bg=pulse_host_backdrop_active(w);
    int needs_region=s->layer_mode!=1&&!pulse_backdrop_active(w)&&!host_bg;
    int update_region=needs_region&&(!same_size||s->region_diameter!=(uint32_t)roundness+1||
        GetWindowRgnBox(w,&r)==ERROR);
    if(host_bg)pulse_host_backdrop_update(w,width,height,(float)roundness*0.5f);
    if(same_size&&same_pos&&!update_region)return;
    s->resizing=1;
    UINT swp_flags=SWP_NOACTIVATE|SWP_NOZORDER;
    if(s->expansion.active||s->hover_track.active||s->drop_track.active||s->tuck_track.active)swp_flags|=SWP_NOREDRAW;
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
static void island_text_left(PulseD2D *d,HDC dc,const WCHAR *text,RECT box,COLORREF color) {
    if(d){pulse_d2d_text_left(d,text,box,color);return;}
    SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&box,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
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
static uint64_t island_live_pos_ms(const Island *s,uint64_t now){
    uint64_t pos=s->media_pos_ms;
    if(s->media_playing&&s->media_updated_ms&&now>s->media_updated_ms){
        pos+=(now-s->media_updated_ms);
    }
    if(s->media_dur_ms>0&&pos>s->media_dur_ms)pos=s->media_dur_ms;
    return pos;
}
static void island_fmt_mmss(uint64_t ms,WCHAR *buf,size_t cap){
    unsigned total=(unsigned)(ms/1000u);
    unsigned mins=total/60u,secs=total%60u;
    if(mins>99u)mins=99u;
    swprintf(buf,cap,L"%02u:%02u",mins,secs);
}
static void island_draw_spectrum(PulseD2D *d,HDC dc,HWND w,int q,RECT box,const float bars[5],COLORREF color){
    int bw=box.right-box.left,bh=box.bottom-box.top;
    if(bw<10||bh<6)return;
    int gap=scaled(w,2)*q;if(gap<1)gap=1;
    int bar_w=(bw-gap*4)/5;if(bar_w<2)bar_w=2;
    int start_x=box.left+(bw-(bar_w*5+gap*4))/2;
    int mid_y=(box.top+box.bottom)/2;
    for(int i=0;i<5;i++){
        float lvl=bars[i];
        if(lvl<0.12f)lvl=0.12f;
        if(lvl>1.0f)lvl=1.0f;
        int h=(int)((float)bh*lvl);
        if(h<bar_w)h=bar_w;
        int x0=start_x+i*(bar_w+gap);
        RECT br={x0,mid_y-h/2,x0+bar_w,mid_y+(h+1)/2};
        island_round(d,dc,br,bar_w,color,0);
    }
}
static void island_draw_art(PulseD2D *d,HDC dc,HWND w,int q,const Island *s,RECT box,COLORREF bg,COLORREF accent,COLORREF ink,float alpha){
    if(box.right<=box.left||box.bottom<=box.top)return;
    float rad=(float)(scaled(w,8)*q);
    if(d&&s->media_art_valid&&s->media_art_bgra&&s->media_art_w>0&&s->media_art_h>0){
        if(pulse_d2d_draw_bgra(d,0,s->media_art_bgra,(int)s->media_art_w,(int)s->media_art_h,s->media_art_gen,box,rad,alpha)){
            island_round(d,dc,box,(int)(rad*2.0f),shelf_blend(bg,accent,.42f),q);
            return;
        }
    }
    island_round(d,dc,box,(int)(rad*2.0f),shelf_blend(bg,accent,.30f*alpha),0);
    if(d)pulse_d2d_icon(d,PULSE_ICON_MUSIC,box,shelf_blend(bg,ink,alpha),(float)q*1.4f);
    else island_text(NULL,dc,L"♪",box,shelf_blend(bg,ink,alpha));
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
static void island_draw_pill_icon(PulseD2D *d,HDC dc,HWND w,int q,RECT box,int icon,const WCHAR *label,const WCHAR *fallback,COLORREF bg,COLORREF accent,COLORREF ink,float alpha,int active,int pressed,int high){
    if(box.bottom<=box.top||box.right<=box.left)return;
    if(high||!d){
        island_draw_pill(d,dc,w,q,box,fallback?fallback:(label?label:L""),bg,accent,ink,alpha,active,pressed,high);
        return;
    }
    float mix=pressed?.46f:active?.34f:.16f;
    COLORREF fill=shelf_blend(bg,shelf_blend(bg,accent,mix),alpha);
    island_round(d,dc,box,scaled(w,12)*q,fill,0);
    if(active||pressed)island_round(d,dc,box,scaled(w,12)*q,shelf_blend(bg,accent,.65f),q);
    COLORREF fg=shelf_blend(bg,ink,alpha);
    int bh=box.bottom-box.top,bw=box.right-box.left;
    int ic=scaled(w,15)*q;
    if(ic>bh-scaled(w,6)*q)ic=bh-scaled(w,6)*q;
    if(!label||!label[0]){
        RECT ib={(box.left+box.right-ic)/2,(box.top+box.bottom-ic)/2,(box.left+box.right+ic)/2,(box.top+box.bottom+ic)/2};
        pulse_d2d_icon(d,icon,ib,fg,(float)q*1.5f);
    }else{
        int pad=scaled(w,8)*q;
        if(bw<ic+pad*2){
            island_text(d,dc,label,box,fg);
            return;
        }
        RECT ib={box.left+pad,(box.top+box.bottom-ic)/2,box.left+pad+ic,(box.top+box.bottom+ic)/2};
        RECT tb={ib.right+scaled(w,4)*q,box.top,box.right-scaled(w,4)*q,box.bottom};
        pulse_d2d_icon(d,icon,ib,fg,(float)q*1.45f);
        island_text_left(d,dc,label,tb,fg);
    }
}
static void island_draw_lua_card(PulseD2D *d,HDC dc,HWND w,int q,const Island *s,RECT box,COLORREF bg,COLORREF theme_accent,COLORREF ink,float alpha,int active,int pressed,int high){
    if(box.bottom<=box.top||box.right<=box.left)return;
    COLORREF card_accent=(s->lua_accent&0x01000000u)?RGB((s->lua_accent>>16)&0xFFu,(s->lua_accent>>8)&0xFFu,s->lua_accent&0xFFu):theme_accent;
    WCHAR ltxt[112]={0};
    if(s->lua_badge[0]&&s->lua_detail[0])swprintf(ltxt,112,L"%ls · %ls",s->lua_badge,s->lua_detail);
    else if(s->lua_detail[0])lstrcpynW(ltxt,s->lua_detail,112);
    else if(s->lua_badge[0])lstrcpynW(ltxt,s->lua_badge,112);
    else if(s->lua_img_valid)lstrcpynW(ltxt,L"灵动相框 · 点击切换/刷新",112);
    else lstrcpynW(ltxt,L"Lua 拓展挂件 · 点击运行",112);
    if(high||!d){
        island_draw_pill(d,dc,w,q,box,ltxt,bg,card_accent,ink,alpha,active,pressed,high);
        return;
    }
    float mix=pressed?.42f:active?.30f:.15f;
    COLORREF fill=shelf_blend(bg,shelf_blend(bg,card_accent,mix),alpha);
    island_round(d,dc,box,scaled(w,12)*q,fill,0);
    if(active||pressed||(s->lua_accent&0x01000000u))island_round(d,dc,box,scaled(w,12)*q,shelf_blend(bg,card_accent,(active||pressed)?.70f:.42f),q);
    int pad=scaled(w,6)*q;
    int bh=box.bottom-box.top;
    int img_s=bh-pad*2;
    if(img_s>scaled(w,34)*q)img_s=scaled(w,34)*q;
    if(img_s<scaled(w,16)*q)img_s=scaled(w,16)*q;
    RECT ib={box.left+pad,(box.top+box.bottom-img_s)/2,box.left+pad+img_s,(box.top+box.bottom+img_s)/2};
    int drew_photo=0;
    if(s->lua_img_valid&&s->lua_img_bgra&&s->lua_img_w>0&&s->lua_img_h>0){
        drew_photo=pulse_d2d_draw_bgra(d,5u,s->lua_img_bgra,(int)s->lua_img_w,(int)s->lua_img_h,s->lua_img_gen,ib,(float)(scaled(w,6)*q),alpha);
        if(drew_photo)island_round(d,dc,ib,scaled(w,12)*q,shelf_blend(bg,card_accent,.50f),q);
    }
    if(!drew_photo){
        pulse_d2d_icon(d,PULSE_ICON_BOLT,ib,shelf_blend(bg,card_accent,alpha),(float)q*1.45f);
    }
    int tx0=ib.right+scaled(w,7)*q,tx1=box.right-pad;
    if(tx1<=tx0)return;
    int has_prog=(s->lua_progress>=0&&s->lua_progress<=100);
    if(has_prog&&bh>=scaled(w,28)*q){
        int bar_h=scaled(w,4)*q;if(bar_h<2)bar_h=2;
        int bar_y=box.bottom-pad-bar_h;
        RECT tb={tx0,box.top+scaled(w,2)*q,tx1,bar_y-scaled(w,2)*q};
        island_text_left(d,dc,ltxt,tb,shelf_blend(bg,ink,alpha));
        RECT track={tx0,bar_y,tx1,bar_y+bar_h};
        island_round(d,dc,track,bar_h,shelf_blend(bg,ink,.18f*alpha),0);
        int fw=(int)((float)(tx1-tx0)*((float)s->lua_progress/100.0f));
        if(fw>0){
            if(fw<bar_h)fw=bar_h;
            RECT pf={tx0,bar_y,tx0+fw,bar_y+bar_h};
            island_round(d,dc,pf,bar_h,shelf_blend(bg,card_accent,alpha),0);
        }
    }else{
        RECT tb={tx0,box.top,tx1,box.bottom};
        island_text_left(d,dc,ltxt,tb,shelf_blend(bg,ink,alpha));
    }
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
    int host_backdrop=d&&pulse_host_backdrop_active(w);
    int translucent=backdrop||host_backdrop;
    if(!high){
        float glow=.12f*shelf_unit(s->hover_track.current)+.24f*shelf_unit(s->drop_track.current)+.10f*shelf_unit(s->wheel_track.current);
        background=shelf_blend(background,accent,glow);
    }
    COLORREF base=high?GetSysColor(COLOR_WINDOW):background;
    int is_light_glass=(pulse_render_rgb_luma(material.base)>140u);
    if(host_backdrop&&!high){
        /* Luminous frosted glass tint over DWM Gaussian-blurred HostBackdrop:
         * Light palettes stay bright milky frosted glass even over dark apps/same-process fallback;
         * Dark palettes stay sleek smoked glass with crisp white ink legibility. */
        COLORREF glass_body=is_light_glass?shelf_blend(base,RGB(255,255,255),.42f):shelf_blend(base,RGB(44,52,68),.22f);
        float glass_alpha=is_light_glass?.76f:.66f;
        pulse_d2d_fill_alpha(d,rc,glass_body,glass_alpha);
        if(is_light_glass)background=shelf_blend(background,RGB(255,255,255),.32f);
    }else if(backdrop&&!high)pulse_d2d_fill_alpha(d,rc,base,is_light_glass?.68f:.45f);
    else if(d)pulse_d2d_clear(d,base);
    else island_fill(dc,rc,base);
    if(!high&&(material.top>0||material.bottom>0)){
        COLORREF top=shelf_blend(background,RGB(255,255,255),material.top);
        COLORREF bottom=shelf_blend(background,accent,material.bottom);
        float grad_alpha=host_backdrop?.14f:(backdrop?.19f:1.0f);
        if(transitioning||!d||!pulse_d2d_gradient_alpha(d,rc,top,bottom,grad_alpha)){
            /* Bounded native fallback; no desktop capture, no CPU blur. */
            for(int n=0;n<24;n++){
                RECT band={0,rc.bottom*n/24,rc.right,rc.bottom*(n+1)/24};
                COLORREF c=shelf_blend(top,bottom,(float)n/23.0f);
                if(translucent)pulse_d2d_fill_alpha(d,band,c,grad_alpha);
                else if(d)pulse_d2d_fill(d,band,c);else island_fill(dc,band,c);
            }
        }
    }
    int lens_drawn=0;
    if(liquid&&d&&!high&&liquid->ready){
        uint32_t fade_ms=s->moving==2||!shelf_visual_motion(s->visual)?0u:180u;
        float mix=pulse_render_transition(now,liquid->fade_start,fade_ms);
        if(mix>0&&pulse_liquid_draw(liquid,d,rc.right/q,rc.bottom/q,q,mix)){
            pulse_d2d_fill_alpha(d,rc,base,(is_light_glass?.38f:.26f)*mix);
            lens_drawn=1;
        }
    }
    if(!high&&(material.edge>0||host_backdrop)){
        int inset=scaled(w,1)*q;
        RECT edge={inset,inset,rc.right-inset,rc.bottom-inset};
        float rad=(float)(diameter(s,w,rc.right/q,rc.bottom/q)*q)*0.5f;
        if(host_backdrop&&d){
            float hl=(float)(s->visual.lens_highlight<=200u?s->visual.lens_highlight:100u)/100.0f;
            float hl_c=hl>1.5f?1.5f:(hl<0.25f?0.25f:hl);
            /* Crisp Liquid Glass Fresnel specular outer rim + subtle inner caustic bevel */
            if(is_light_glass){
                pulse_d2d_round_alpha(d,edge,rad,shelf_blend(pulse_window_rgb(material.ink),accent,.28f),.24f,(float)q*1.1f);
                int inset2=scaled(w,2)*q;
                if(rc.right-inset2*2>8&&rc.bottom-inset2*2>8){
                    RECT inner={inset2,inset2,rc.right-inset2,rc.bottom-inset2};
                    float r2=rad-(float)q;if(r2<0.0f)r2=0.0f;
                    pulse_d2d_round_alpha(d,inner,r2,RGB(255,255,255),.72f*hl_c,(float)q*1.25f);
                }
            }else{
                float rim_a=.38f*hl_c;
                pulse_d2d_round_alpha(d,edge,rad,RGB(255,255,255),rim_a,(float)q*1.25f);
                int inset2=scaled(w,2)*q;
                if(rc.right-inset2*2>8&&rc.bottom-inset2*2>8){
                    RECT inner={inset2,inset2,rc.right-inset2,rc.bottom-inset2};
                    float r2=rad-(float)q;if(r2<0.0f)r2=0.0f;
                    pulse_d2d_round_alpha(d,inner,r2,shelf_blend(accent,RGB(255,255,255),.62f),rim_a*.55f,(float)q);
                }
            }
            int h_inset=scaled(w,3)*q;
            int end=min(rc.bottom-h_inset,scaled(w,18)*q);
            int span=end-h_inset;
            COLORREF shine=is_light_glass?RGB(255,255,255):shelf_blend(accent,RGB(255,255,255),.85f);
            float sheen_a=is_light_glass?.32f:.22f;
            for(int band=0;band<6&&span>0;++band){
                RECT strip={h_inset,h_inset+span*band/6,rc.right-h_inset,h_inset+span*(band+1)/6};
                float fade=1.0f-(float)band/6.0f;
                pulse_d2d_fill_alpha(d,strip,shine,sheen_a*(hl>1.6f?1.6f:hl)*fade*fade);
            }
        }else{
            int inset_std=scaled(w,2)*q;
            RECT edge_std={inset_std,inset_std,rc.right-inset_std,rc.bottom-inset_std};
            int radius=diameter(s,w,rc.right/q,rc.bottom/q)*q;
            island_round(d,dc,edge_std,radius,shelf_blend(background,accent,material.edge),q);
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
    }
    IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,q);
    float exp=shelf_unit(s->expansion.current);
    int show_exp=(exp>0.15f);
    WCHAR text[160];
    SYSTEMTIME st={0};
    WCHAR clock_buf[32]={0};
    if(s->visual.widget_clock){
        GetLocalTime(&st);
        s->clock_minute=(uint32_t)(st.wHour*60u+st.wMinute);
        static const WCHAR *const wdays[7]={L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};
        if(show_exp)swprintf(clock_buf,32,L"%02u/%02u %ls %02u:%02u",(unsigned)st.wMonth,(unsigned)st.wDay,wdays[st.wDayOfWeek%7],(unsigned)st.wHour,(unsigned)st.wMinute);
        else swprintf(clock_buf,32,L"%02u:%02u",(unsigned)st.wHour,(unsigned)st.wMinute);
    }
    const WCHAR *status=s->recording?L"请按快捷键或侧键":s->task_active?L"任务运行中":s->drag_active?L"松开即可暂存":s->feedback==2?L"已完成":s->feedback==3?L"操作失败":s->feedback==4?L"已取消":(s->feedback==5||s->feedback==6)?L"已提交":L"灵动架";
    RECT top=l.header;
    if(show_exp){
        if(l.has_timer)top.right=l.timer_btn.left-scaled(w,4)*q;
        else if(l.has_weather)top.right=l.weather_btn.left-scaled(w,4)*q;
    }
    WCHAR timer_buf[24]={0};
    if(s->visual.widget_timer){
        unsigned mins=(unsigned)(s->timer_seconds/60u),secs=(unsigned)(s->timer_seconds%60u);
        if(s->timer_seconds==0)swprintf(timer_buf,24,L"✓ 完成");
        else if(show_exp)swprintf(timer_buf,24,L"%02u:%02u",mins,secs);
        else swprintf(timer_buf,24,L"⏱ %02u:%02u",mins,secs);
    }
    COLORREF ink=high?GetSysColor(COLOR_WINDOWTEXT):pulse_window_rgb(material.ink);
    COLORREF muted=high?GetSysColor(COLOR_WINDOWTEXT):shelf_blend(background,ink,.72f);
    int hud_live=(!show_exp&&!s->recording&&!s->drag_active&&s->hud_kind!=0&&now<s->hud_until_ms);
    int compact_media=(!show_exp&&!hud_live&&!s->recording&&!s->drag_active&&!s->task_active&&s->visual.widget_media&&s->media_active&&s->media_playing);
    if(!show_exp&&!hud_live&&s->tuck_track.current>0.55f){
        int bar_w=scaled(w,36)*q,bar_h=scaled(w,3)*q;
        if(bar_h<2)bar_h=2;
        if(bar_w>rc.right-scaled(w,16)*q)bar_w=rc.right/2;
        int bx=(rc.right-bar_w)/2,by=(rc.bottom-bar_h)/2;
        COLORREF handle_col=(s->media_active&&s->media_playing)?accent:(s->shown_count>0?shelf_blend(ink,accent,.45f):shelf_blend(background,ink,.55f));
        island_round(d,dc,(RECT){bx,by,bx+bar_w,by+bar_h},bar_h,high?GetSysColor(COLOR_WINDOWTEXT):handle_col,0);
        return lens_drawn;
    }
    if(hud_live){
        int pad=scaled(w,12)*q;
        int ic=scaled(w,16)*q;
        int cy=(top.top+top.bottom)/2;
        RECT ib={pad,cy-ic/2,pad+ic,cy+ic/2};
        int icon_id=s->hud_kind==1u?(s->hud_aux?PULSE_ICON_MUTE:PULSE_ICON_VOLUME):
                    s->hud_kind==2u?(s->hud_aux?PULSE_ICON_BOLT:PULSE_ICON_BATTERY):PULSE_ICON_TIMER;
        COLORREF hud_col=(s->hud_kind==2u&&!s->hud_aux&&s->hud_value<=20u)?RGB(235,105,105):
                         (s->hud_kind==2u&&s->hud_aux)?RGB(82,205,148):accent;
        if(d)pulse_d2d_icon(d,icon_id,ib,high?ink:hud_col,(float)q*1.6f);
        if(s->hud_kind==1u||s->hud_kind==2u){
            int rw=scaled(w,52)*q;
            RECT rtxt={rc.right-pad-rw,top.top,rc.right-pad,top.bottom};
            WCHAR ptxt[24]={0};
            if(s->hud_kind==1u&&s->hud_aux)lstrcpynW(ptxt,L"静音",24);
            else swprintf(ptxt,24,L"%u%%",s->hud_value);
            island_text(d,dc,ptxt,rtxt,ink);
            int bar_x0=ib.right+scaled(w,10)*q,bar_x1=rtxt.left-scaled(w,8)*q;
            int bar_h=scaled(w,6)*q;
            if(bar_x1>bar_x0+scaled(w,12)*q){
                RECT track={bar_x0,cy-bar_h/2,bar_x1,cy+bar_h/2};
                island_round(d,dc,track,bar_h,high?GetSysColor(COLOR_BTNFACE):shelf_blend(background,ink,.18f),0);
                int fw=(int)((float)(bar_x1-bar_x0)*((float)s->hud_value/100.0f));
                if(fw>0){
                    if(fw<bar_h)fw=bar_h;
                    RECT fill={bar_x0,cy-bar_h/2,bar_x0+fw,cy+bar_h/2};
                    island_round(d,dc,fill,bar_h,high?GetSysColor(COLOR_HIGHLIGHT):hud_col,0);
                }
            }
        }else{
            RECT lbox={ib.right+scaled(w,8)*q,top.top,rc.right-pad,top.bottom};
            island_text_left(d,dc,s->hud_text[0]?s->hud_text:L"已完成",lbox,ink);
        }
    }else if(compact_media){
        int pad=scaled(w,9)*q;
        int art_s=scaled(w,24)*q;
        if(art_s>top.bottom-top.top-scaled(w,8)*q)art_s=top.bottom-top.top-scaled(w,8)*q;
        int ay=(top.top+top.bottom-art_s)/2;
        RECT art={pad,ay,pad+art_s,ay+art_s};
        island_draw_art(d,dc,w,q,s,art,background,accent,ink,1.0f);
        int spec_w=scaled(w,26)*q,spec_h=scaled(w,14)*q;
        int sy=(top.top+top.bottom-spec_h)/2;
        RECT spec={rc.right-pad-spec_w,sy,rc.right-pad,sy+spec_h};
        island_draw_spectrum(d,dc,w,q,spec,s->spectrum,high?ink:accent);
        int text_r=spec.left-scaled(w,6)*q;
        if(s->visual.widget_clock&&clock_buf[0]){
            int cw=scaled(w,42)*q;
            if(text_r-cw>art.right+scaled(w,60)*q){
                RECT cbox={text_r-cw,top.top,text_r,top.bottom};
                island_text(d,dc,clock_buf,cbox,muted);
                text_r=cbox.left-scaled(w,4)*q;
            }
        }
        RECT tbox={art.right+scaled(w,8)*q,top.top,text_r,top.bottom};
        const WCHAR *mt=s->media_title[0]?s->media_title:L"正在播放";
        island_text_left(d,dc,mt,tbox,ink);
    }else{
        if(!show_exp&&!high&&d&&s->lua_active&&s->lua_img_valid&&s->lua_img_bgra&&s->lua_img_w>0&&s->lua_img_h>0){
            int pad=scaled(w,9)*q;
            int ps=scaled(w,22)*q;
            if(ps>top.bottom-top.top-scaled(w,8)*q)ps=top.bottom-top.top-scaled(w,8)*q;
            int py=(top.top+top.bottom-ps)/2;
            RECT pb={pad,py,pad+ps,py+ps};
            if(pulse_d2d_draw_bgra(d,5u,s->lua_img_bgra,(int)s->lua_img_w,(int)s->lua_img_h,s->lua_img_gen,pb,(float)(scaled(w,5)*q),1.0f)){
                top.left=pb.right+scaled(w,4)*q;
            }
        }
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
            if(!show_exp&&s->visual.widget_timer&&pos<132)pos+=swprintf(text+pos,(size_t)(160-pos),L"  %ls",timer_buf);
            if(!show_exp&&s->visual.widget_weather&&s->weather_text[0]&&pos<132)pos+=swprintf(text+pos,(size_t)(160-pos),L"  %ls",s->weather_text);
            if(!show_exp&&s->lua_active&&s->lua_badge[0]&&pos<136)(void)swprintf(text+pos,(size_t)(160-pos),L"  ⚡%ls",s->lua_badge);
        }
        island_text(d,dc,text,top,current_ink);
        if(text_clip){if(d)pulse_d2d_pop_clip(d);else RestoreDC(dc,text_clip);}
    }
    if(show_exp&&l.has_timer){
        float ta=shelf_smoother((exp-.18f)/.55f);
        int active=(s->hover_btn==IBTN_TIMER)||(s->focus_part==8)||s->timer_running;
        int ticon=s->timer_seconds==0?PULSE_ICON_TIMER:(s->timer_running?PULSE_ICON_PAUSE:PULSE_ICON_PLAY);
        island_draw_pill_icon(d,dc,w,q,l.timer_btn,ticon,timer_buf,timer_buf,background,accent,ink,ta,active,s->press_btn==IBTN_TIMER,high);
    }
    if(show_exp&&l.has_weather){
        float wa=shelf_smoother((exp-.18f)/.55f);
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
    if(exp>0.06f) {
        float item_a=shelf_smoother((exp-.10f)/.56f);
        /* Segmented 2- or 3-tab bar: Overview / Shelf [/ Tools] */
        if(rc.bottom>=l.tabs[0].bottom){
            WCHAR t1[32]={0};
            if(s->shown_count>0)swprintf(t1,32,L"暂存架 (%u)",s->shown_count);
            else lstrcpynW(t1,L"暂存架",32);
            const WCHAR *tlabels[3]={L"总览",t1,L"工具"};
            const int ticons[3]={PULSE_ICON_MUSIC,PULSE_ICON_FOLDER,PULSE_ICON_TIMER};
            for(int i=0;i<l.tab_count;i++){
                uint32_t bid=(uint32_t)(IBTN_TAB_0+i);
                int selected=(l.tab==i);
                int hovered=(s->hover_btn==bid);
                island_draw_pill_icon(d,dc,w,q,l.tabs[i],ticons[i],tlabels[i],tlabels[i],background,accent,ink,item_a,selected||hovered,selected||(s->press_btn==bid),high);
            }
        }
        if(l.tab==0){
            if(l.has_media){
                if(rc.bottom>=l.media_card.bottom){
                    float ca=shelf_smoother((s->expansion.current-.24f)/.52f);
                    if(!high){
                        island_round(d,dc,l.media_card,scaled(w,12)*q,shelf_blend(background,shelf_blend(background,ink,.08f),ca),0);
                    }
                    island_draw_art(d,dc,w,q,s,l.media_art,background,accent,ink,ca);
                    const WCHAR *mt=s->media_active?(s->media_title[0]?s->media_title:(s->media_playing?L"正在播放":L"已暂停")):L"暂无媒体播放";
                    const WCHAR *ma_txt=s->media_active?(s->media_artist[0]?s->media_artist:(s->media_playing?L"系统媒体会话":L"点击下方播放继续")):L"打开音乐/视频后将实时显示封面与进度";
                    island_text_left(d,dc,mt,l.media_title,high?ink:shelf_blend(background,ink,ca));
                    island_text_left(d,dc,ma_txt,l.media_artist,high?ink:shelf_blend(background,muted,ca));
                    if(s->media_active){
                        island_draw_spectrum(d,dc,w,q,l.media_spec,s->spectrum,high?ink:shelf_blend(background,s->media_playing?accent:muted,ca));
                        uint64_t live_pos=island_live_pos_ms(s,now);
                        WCHAR tl[16]={0},tr[16]={0};
                        island_fmt_mmss(live_pos,tl,16);
                        island_fmt_mmss(s->media_dur_ms,tr,16);
                        island_text_left(d,dc,tl,l.media_time_l,high?ink:shelf_blend(background,muted,ca));
                        island_text(d,dc,tr,l.media_time_r,high?ink:shelf_blend(background,muted,ca));
                        int sw=l.media_seek.right-l.media_seek.left;
                        if(sw>scaled(w,12)*q){
                            int cy=(l.media_seek.top+l.media_seek.bottom)/2;
                            int th=scaled(w,4)*q;if(th<2)th=2;
                            RECT track={l.media_seek.left,cy-th/2,l.media_seek.right,cy+(th+1)/2};
                            island_round(d,dc,track,th,high?GetSysColor(COLOR_BTNFACE):shelf_blend(background,ink,.18f*ca),0);
                            float frac=s->media_dur_ms>0?(float)live_pos/(float)s->media_dur_ms:0.0f;
                            if(frac<0.0f)frac=0.0f;
                            if(frac>1.0f)frac=1.0f;
                            int fw=(int)((float)sw*frac);
                            if(fw>0){
                                if(fw<th)fw=th;
                                RECT fill={l.media_seek.left,cy-th/2,l.media_seek.left+fw,cy+(th+1)/2};
                                island_round(d,dc,fill,th,high?GetSysColor(COLOR_HIGHLIGHT):shelf_blend(background,accent,ca),0);
                            }
                            if(s->media_dur_ms>0&&(s->hover_btn==IBTN_MEDIA_SEEK||s->press_btn==IBTN_MEDIA_SEEK)){
                                int knob=scaled(w,9)*q;
                                int kx=l.media_seek.left+fw;
                                RECT kb={kx-knob/2,cy-knob/2,kx+(knob+1)/2,cy+(knob+1)/2};
                                island_round(d,dc,kb,knob,high?ink:RGB(255,255,255),0);
                            }
                        }
                    }
                }
                if(rc.bottom>=l.media[0].bottom){
                    float ma=shelf_smoother((s->expansion.current-.34f)/.48f);
                    WCHAR vol_lbl[16]=L"静音";
                    WCHAR vol_fb[24]=L"🔇";
                    if(s->volume_valid){
                        if(s->volume_muted){lstrcpynW(vol_lbl,L"静音",16);lstrcpynW(vol_fb,L"🔇 静音",24);}
                        else {swprintf(vol_lbl,16,L"%u%%",s->volume_percent);swprintf(vol_fb,24,L"🔊 %u%%",s->volume_percent);}
                    }
                    int play_icon=(s->media_active&&s->media_playing)?PULSE_ICON_PAUSE:PULSE_ICON_PLAY;
                    int vol_icon=(!s->volume_valid||s->volume_muted)?PULSE_ICON_MUTE:PULSE_ICON_VOLUME;
                    const int micons[4]={PULSE_ICON_PREV,play_icon,PULSE_ICON_NEXT,vol_icon};
                    const WCHAR *mlabels[4]={NULL,NULL,NULL,vol_lbl};
                    const WCHAR *mfb[4]={L"⏮",s->media_playing?L"⏸":L"▶",L"⏭",vol_fb};
                    for(int i=0;i<4;i++){
                        uint32_t bid=(uint32_t)(IBTN_MEDIA_PREV+i);
                        int active=(s->hover_btn==bid)||(s->focus_part==(uint32_t)(9+i));
                        island_draw_pill_icon(d,dc,w,q,l.media[i],micons[i],mlabels[i],mfb[i],background,accent,ink,ma,active,s->press_btn==bid,high);
                    }
                }
            }else{
                if(s->shown_count>0){
                    island_draw_pill_icon(d,dc,w,q,l.prev_btn,PULSE_ICON_CHEV_L,NULL,L"◀",background,accent,ink,item_a,s->hover_btn==IBTN_PREV||s->focus_part==4,s->press_btn==IBTN_PREV,high);
                    island_draw_pill_icon(d,dc,w,q,l.next_btn,PULSE_ICON_CHEV_R,NULL,L"▶",background,accent,ink,item_a,s->hover_btn==IBTN_NEXT||s->focus_part==5,s->press_btn==IBTN_NEXT,high);
                    if(l.has_remove)island_draw_pill_icon(d,dc,w,q,l.remove_btn,PULSE_ICON_CLOSE,NULL,L"✕",background,accent,ink,item_a,s->hover_btn==IBTN_REMOVE||s->focus_part==6,s->press_btn==IBTN_REMOVE,high);
                }
                if(!high&&l.item_box.right>l.item_box.left&&l.item_box.bottom>l.item_box.top){
                    island_round(d,dc,l.item_box,scaled(w,10)*q,shelf_blend(background,shelf_blend(background,ink,.07f),item_a),0);
                }
                if(s->shown_count==0)swprintf(text,160,L"%ls",s->target&&s->drop_ready?L"托盘为空 · 拖入文件到此暂存":L"托盘为空");
                else if(s->selected_name[0])swprintf(text,160,L"[%u/%u] %ls",s->selected_index?s->selected_index:1u,s->shown_count,s->selected_name);
                else swprintf(text,160,L"已暂存 %u 项",s->shown_count);
                island_text(d,dc,text,l.item_box,high?ink:shelf_blend(background,s->shown_count?ink:muted,item_a));
                if(l.has_lua&&rc.bottom>=l.lua_box.bottom){
                    island_draw_lua_card(d,dc,w,q,s,l.lua_box,background,accent,ink,item_a,s->hover_btn==IBTN_LUA||s->focus_part==13,s->press_btn==IBTN_LUA,high);
                }
            }
        }else if(l.tab==1){
            /* Tab 1: 2x2 Visual File Shelf Grid with Real Windows Shell Icons/Thumbnails */
            float ga=shelf_smoother((s->expansion.current-.22f)/.52f);
            if(s->shown_count==0||s->shelf_slot_count==0){
                if(!high)island_round(d,dc,l.item_box,scaled(w,12)*q,shelf_blend(background,shelf_blend(background,ink,.07f),ga),0);
                island_text(d,dc,s->target&&s->drop_ready?L"拖入文件到此暂存 · 支持多文件卡片拖出":L"暂存托盘为空",l.item_box,high?ink:shelf_blend(background,muted,ga));
            }else{
                for(uint32_t i=0;i<s->shelf_slot_count&&i<4u;i++){
                    RECT card=l.shelf_cards[i];
                    if(rc.bottom<card.bottom)continue;
                    uint32_t bid=(uint32_t)(IBTN_SHELF_0+i);
                    int sel=((int32_t)i==s->shelf_slot_selected);
                    int hov=(s->hover_btn==bid);
                    int prs=(s->press_btn==bid);
                    if(!high){
                        float mix=prs?.42f:sel?.30f:hov?.22f:.09f;
                        island_round(d,dc,card,scaled(w,10)*q,shelf_blend(background,shelf_blend(background,sel||hov?accent:ink,mix),ga),0);
                        if(sel||hov)island_round(d,dc,card,scaled(w,10)*q,shelf_blend(background,accent,sel?.75f:.45f),q);
                    }
                    int ts=scaled(w,24)*q;
                    int ch=card.bottom-card.top;
                    if(ts>ch-scaled(w,6)*q)ts=ch-scaled(w,6)*q;
                    RECT tb={card.left+scaled(w,6)*q,(card.top+card.bottom-ts)/2,card.left+scaled(w,6)*q+ts,(card.top+card.bottom+ts)/2};
                    int drew_thumb=0;
                    if(d&&s->shelf_thumb_valid[i]&&s->shelf_thumb_bgra[i]){
                        drew_thumb=pulse_d2d_draw_bgra(d,1u+i,s->shelf_thumb_bgra[i],32,32,s->shelf_thumb_gen[i],tb,(float)(scaled(w,5)*q),ga);
                    }
                    if(!drew_thumb){
                        if(!high)island_round(d,dc,tb,scaled(w,6)*q,shelf_blend(background,accent,.22f*ga),0);
                        if(d)pulse_d2d_icon(d,PULSE_ICON_FOLDER,tb,high?ink:shelf_blend(background,ink,ga),(float)q*1.3f);
                    }
                    RECT nb={tb.right+scaled(w,6)*q,card.top,card.right-scaled(w,6)*q,card.bottom};
                    const WCHAR *nm=s->shelf_slot_names[i][0]?s->shelf_slot_names[i]:L"文件";
                    island_text_left(d,dc,nm,nb,high?ink:shelf_blend(background,ink,ga));
                }
            }
            if(rc.bottom>=l.prev_btn.bottom){
                float ca=shelf_smoother((s->expansion.current-.36f)/.48f);
                island_draw_pill_icon(d,dc,w,q,l.prev_btn,PULSE_ICON_CHEV_L,L"上项",L"◀",background,accent,ink,s->shown_count?ca:ca*.45f,s->hover_btn==IBTN_PREV,s->press_btn==IBTN_PREV,high);
                island_draw_pill_icon(d,dc,w,q,l.next_btn,PULSE_ICON_CHEV_R,L"下项",L"▶",background,accent,ink,s->shown_count?ca:ca*.45f,s->hover_btn==IBTN_NEXT,s->press_btn==IBTN_NEXT,high);
                island_draw_pill_icon(d,dc,w,q,l.remove_btn,PULSE_ICON_CLOSE,L"移除",L"✕",background,accent,ink,s->shown_count?ca:ca*.45f,s->hover_btn==IBTN_REMOVE,s->press_btn==IBTN_REMOVE,high);
                island_draw_pill_icon(d,dc,w,q,l.clear_btn,PULSE_ICON_TRASH,L"清空",L"清空",background,accent,ink,s->shown_count?ca:ca*.45f,s->hover_btn==IBTN_CLEAR_TRAY,s->press_btn==IBTN_CLEAR_TRAY,high);
            }
        }else if(l.tool_count>0){
            /* Tab 2: Tools Hub — draw ONLY enabled tools */
            float ta=shelf_smoother((exp-.22f)/.50f);
            if(l.has_timer&&rc.bottom>=l.tool_timer_box.bottom){
                if(!high)island_round(d,dc,l.tool_timer_box,scaled(w,10)*q,shelf_blend(background,shelf_blend(background,ink,.08f),ta),0);
                unsigned mins=(unsigned)(s->timer_seconds/60u),secs=(unsigned)(s->timer_seconds%60u);
                WCHAR tdisp[20]={0};
                swprintf(tdisp,20,L"%02u:%02u",mins,secs);
                int ticon=s->timer_running?PULSE_ICON_PAUSE:PULSE_ICON_PLAY;
                island_draw_pill_icon(d,dc,w,q,l.tool_timer_btn,ticon,tdisp,tdisp,background,accent,ink,ta,s->timer_running||s->hover_btn==IBTN_TIMER,s->press_btn==IBTN_TIMER,high);
                static const WCHAR *const plbls[4]={L"5分",L"15分",L"25分",L"45分"};
                static const uint32_t psecs[4]={300u,900u,1500u,2700u};
                for(int i=0;i<4;i++){
                    uint32_t bid=(uint32_t)(IBTN_TIMER_P0+i);
                    int active=(!s->timer_running&&s->timer_seconds==psecs[i])||(s->hover_btn==bid);
                    island_draw_pill(d,dc,w,q,l.tool_presets[i],plbls[i],background,accent,ink,ta,active,s->press_btn==bid,high);
                }
            }
            if(l.has_weather&&rc.bottom>=l.tool_weather_box.bottom){
                const WCHAR *wtxt=s->weather_detail[0]?s->weather_detail:(s->weather_text[0]?s->weather_text:L"点击刷新当前天气");
                island_draw_pill_icon(d,dc,w,q,l.tool_weather_box,PULSE_ICON_CLOUD,wtxt,wtxt,background,accent,ink,ta,s->hover_btn==IBTN_WEATHER,s->press_btn==IBTN_WEATHER,high);
            }
            if(l.has_lua&&rc.bottom>=l.tool_lua_box.bottom){
                island_draw_lua_card(d,dc,w,q,s,l.tool_lua_box,background,accent,ink,ta,s->hover_btn==IBTN_LUA,s->press_btn==IBTN_LUA,high);
            }
        }
        /* Primary Action Bar (Wheel / Settings / Close) */
        if(rc.bottom>=l.actions[0].bottom&&l.actions[0].bottom>l.actions[0].top) {
            float a=shelf_smoother((s->expansion.current-.58f)/.42f);
            if(high){
                RECT actions={l.actions[0].left,l.actions[0].top,l.actions[2].right,l.actions[2].bottom};
                island_text(d,dc,s->focus_part==3?L"轮盘 | 设置 | [关闭]":s->focus_part==2?L"轮盘 | [设置] | 关闭":s->focus_part==1?L"[轮盘] | 设置 | 关闭":L"轮盘 | 设置 | 关闭",actions,ink);
            }else{
                static const int aicons[3]={PULSE_ICON_WHEEL,PULSE_ICON_GEAR,PULSE_ICON_CLOSE};
                static const WCHAR *const alabels[3]={L"轮盘",L"设置",L"关闭"};
                static const WCHAR *const afb[3]={L"◎ 轮盘",L"⚙ 设置",L"✕ 关闭"};
                for(int n=0;n<3;n++){
                    uint32_t bid=(uint32_t)(IBTN_WHEEL+n);
                    int active=(s->hover_btn==bid)||(s->focus_part==(uint32_t)(n+1));
                    island_draw_pill_icon(d,dc,w,q,l.actions[n],aicons[n],alabels[n],afb[n],background,accent,ink,a,active,s->press_btn==bid,high);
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
    const int host_backdrop=pulse_host_backdrop_active(w);
    if(host_backdrop){
        pulse_host_backdrop_update(w,rc.right,rc.bottom,(float)roundness*0.5f);
        pulse_host_backdrop_set_blur(w,6.0f+(float)(s->visual.lens_blur<=12u?s->visual.lens_blur:3u)*2.5f);
    }
    if((GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP)||system_backdrop){
        if(s->visual.render_backend==1u){
            if(!GetPropW(w,PULSE_LIQUID_NO_VK_PROP))(void)SetPropW(w,PULSE_LIQUID_NO_VK_PROP,(HANDLE)(uintptr_t)1);
        }else if(GetPropW(w,PULSE_LIQUID_NO_VK_PROP))RemovePropW(w,PULSE_LIQUID_NO_VK_PROP);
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
            UINT_PTR type=lens?5:(host_backdrop?7:(UINT_PTR)GetPropW(w,PULSE_BACKDROP_PROP));
#ifdef PULSE_ENABLE_VULKAN
            if(lens&&g->liquid.vk_ready)type=6;
#endif
            gpu=shelf_end_gpu(cache,rc.right,rc.bottom);
            if(gpu>0&&IsWindow(w)){
                if(host_backdrop){
                    s->gpu_backend=lens?(type==6u?2u:5u):4u;
                }else{
                    s->gpu_backend=system_backdrop?3u:(type==6u?2u:1u);
                }
                note_material(w,type?type:1);
            }
        }
        if(gpu!=0){if(gpu>0)s->layer_mode=3;EndPaint(w,&ps);if(gpu>0&&IsWindow(w)&&!s->expansion.active&&!s->moving)publish_access(s,w);return;}
        EndPaint(w,&ps);
        if(s->window==w&&IsWindow(w))recover_cpu(s,w);
        return;
    }
    ShelfPaint buffer=shelf_begin_buffer_motion(w,dc,rc.right,rc.bottom,s->visual.render_quality,s->expansion.active||s->hover_track.active||s->moving||s->tuck_track.active);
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
    s->gpu_backend=0;
    if(IsWindow(w)){note_material(w,1);if(!s->expansion.active&&!s->moving)publish_access(s,w);}
}
static uint32_t island_expand_ms(const Island *s){
    return shelf_duration(s->visual,s->expanded?(s->visual.effect?380u:240u):(s->visual.effect?260u:180u));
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
        shelf_snap(&s->tuck_track,s->tucked?1.0f:0.0f);
        shelf_snap(&s->count_track,1.0f);
        shelf_snap(&s->wheel_track,0.0f);
    }
    (void)shelf_advance(&s->expansion,now,island_expand_ms(s));
    (void)shelf_advance(&s->opacity,now,shelf_duration(s->visual,150));
    (void)shelf_advance(&s->feedback_track,now,1800);
    (void)shelf_advance(&s->hover_track,now,160);
    (void)shelf_advance(&s->drop_track,now,220);
    (void)shelf_advance(&s->tuck_track,now,shelf_duration(s->visual,200u));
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
    if((s->expansion.active||s->tuck_track.active||s->drop_track.active)&&IsWindowVisible(w))UpdateWindow(w);
    if(was_expanding&&!s->expansion.active&&IsWindow(w))publish_access(s,w);
    if(!s->expansion.active&&!s->opacity.active&&!s->feedback_track.active&&!s->task_phase.active&&!s->hover_track.active&&!s->drop_track.active&&!s->tuck_track.active&&!s->count_track.active&&!s->wheel_track.active&&!pulse_render_material_active(&s->material,now)) shelf_stop_animation_timer(w,island_timer);
}
static void schedule(Island *s,HWND w) {
    uint64_t now=shelf_now_ms();
    if((s->expansion.active||s->opacity.active||s->feedback_track.active||s->task_phase.active||s->hover_track.active||s->drop_track.active||s->tuck_track.active||s->count_track.active||s->wheel_track.active||pulse_render_material_active(&s->material,now)||(s->task_active&&shelf_visual_motion(s->visual)))&&!shelf_start_animation_timer(w,island_timer)) {
        shelf_snap(&s->expansion,s->expanded?1.0f:0.0f);
        shelf_snap(&s->opacity,s->closing?0.0f:1.0f);
        shelf_snap(&s->feedback_track,0.0f);
        shelf_snap(&s->task_phase,0.0f);
        shelf_snap(&s->hover_track,s->hovered?1.0f:0.0f);
        shelf_snap(&s->drop_track,s->drag_active?1.0f:0.0f);
        shelf_snap(&s->tuck_track,s->tucked?1.0f:0.0f);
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
    sync_tuck(s,s->window,1);
    shelf_retarget_mode(&s->drop_track,(s->drag_active||kind==6)?1.0f:0.0f,now,220,shelf_visual_motion(s->visual),s->visual.effect!=0);
    shelf_snap(&s->feedback_track,1.0f);
    /* A finite status display remains readable even with animation off. */
    shelf_retarget(&s->feedback_track,0.0f,now,1800,1);
    schedule(s,s->window);
}
static void raw_mouse_sync(Island *s,HWND w) {
    int want=(!s->closing&&!s->recording&&(s->visual.trigger==4||s->visual.trigger==1));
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
    if(s->expanded)(void)island_refresh_audio(s,w,0);
    sync_tuck(s,w,1);
    sync_aux_timer(s,w);
    shelf_retarget_mode(&s->expansion,s->expanded?1.0f:0.0f,shelf_now_ms(),island_expand_ms(s),shelf_visual_motion(s->visual),s->expanded&&s->visual.effect!=0);
    schedule(s,w);
    if(s->window==w&&!s->expansion.active) publish_access(s,w);
}
static void toggle_expansion(Island *s,HWND w) {
    s->hover_intent=0;KillTimer(w,hover_timer);
    uint32_t next=!s->expanded;
    s->hover_pinned=(next&&!s->visual.hover_expand)?1u:0u;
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
        WCHAR buf[48]={0};
        if(s->volume_muted)lstrcpynW(buf,L"静音",48);
        else swprintf(buf,48,L"音量 %u%%",s->volume_percent);
        island_show_hud(s,w,1u,s->volume_muted?0u:s->volume_percent,s->volume_muted,buf,1800u);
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
        case 9:
            if(s->media_active)invoke_event(s,15);
            else island_send_media_key(VK_MEDIA_PREV_TRACK);
            signal_feedback(s,2); break;
        case 10:
            if(s->media_active){
                s->media_playing=!s->media_playing;
                s->media_updated_ms=shelf_now_ms();
                sync_spectrum_timer(s,w);
                invoke_event(s,16);
            }else island_send_media_key(VK_MEDIA_PLAY_PAUSE);
            signal_feedback(s,2); break;
        case 11:
            if(s->media_active)invoke_event(s,17);
            else island_send_media_key(VK_MEDIA_NEXT_TRACK);
            signal_feedback(s,2); break;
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
    lstrcpynW(items[n].label,L"打开快捷轮盘",64);items[n].icon=PULSE_ICON_WHEEL;items[n++].action=1;
    lstrcpynW(items[n].label,L"打开偏好设置",64);items[n].icon=PULSE_ICON_GEAR;items[n++].action=2;
    lstrcpynW(items[n].label,s->expanded?L"收起灵动岛":L"展开灵动岛",64);items[n].icon=PULSE_ICON_CHEV_R;items[n++].action=0;
    if(s->visual.widget_timer&&n<SHELF_MENU_MAX-1){
        lstrcpynW(items[n].label,s->timer_mode?L"切换专注 25 分钟":L"切换休息 5 分钟",64);
        items[n].icon=PULSE_ICON_TIMER;items[n++].action=20;
    }
    if(s->visual.widget_weather&&n<SHELF_MENU_MAX-1){
        lstrcpynW(items[n].label,L"刷新当前天气",64);items[n].icon=PULSE_ICON_CLOUD;items[n++].action=7;
    }
    if(s->lua_active&&n<SHELF_MENU_MAX-2){
        lstrcpynW(items[n].label,L"刷新 Lua 挂件",64);items[n].icon=PULSE_ICON_BOLT;items[n++].action=13;
        lstrcpynW(items[n].label,L"清除 Lua 挂件",64);items[n].icon=PULSE_ICON_TRASH;items[n++].action=14;
    }
    lstrcpynW(items[n].label,L"隐藏灵动岛",64);items[n].icon=PULSE_ICON_CLOSE;items[n].action=3;items[n++].danger=1;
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
    s->liquid_allowed=0;revoke_liquid(w);KillTimer(w,aux_timer);KillTimer(w,hover_timer);KillTimer(w,spectrum_timer);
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
        case WM_POWERBROADCAST:
            if(wp==PBT_APMPOWERSTATUSCHANGE&&!s->closing)island_refresh_power(s,w,1);
            return TRUE;
        case WM_SHOWWINDOW:
            if(wp&&pulse_liquid_enabled(w))arm_liquid_timer(w,pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,1));
            else {stop_liquid_timer(w);ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);if(c&&c->gpu&&!c->busy)pulse_liquid_capture_release(&c->gpu->liquid);}
            break;
        case WM_TIMER:
            if(wp==spectrum_timer){
                if(s->closing||s->fullscreen_hidden||!s->visual.widget_media||!s->media_active||!s->media_playing||!shelf_visual_motion(s->visual)){
                    KillTimer(w,spectrum_timer);
                }else{
                    island_step_spectrum(s,w);
                    InvalidateRect(w,NULL,FALSE);
                }
                return 0;
            }
            if(wp==liquid_timer){
                if(!s->closing&&pulse_liquid_admitted(w)){
                    uint64_t now=shelf_now_ms();
                    int active=(s->expansion.active||s->moving||pulse_render_material_active(&s->material,now));
                    ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);
                    uint32_t ms=c&&c->gpu&&c->gpu->liquid.poll_interval?c->gpu->liquid.poll_interval:
                        pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,active);
                    if(active)ms=pulse_render_lens_interval_active(s->visual.lens_refresh,s->visual.render_quality,0,0,1);
                    arm_liquid_timer(w,ms);
                    if(!s->expansion.active&&!s->tuck_track.active)InvalidateRect(w,NULL,FALSE);
                }
                else {stop_liquid_timer(w);ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);if(c&&c->gpu&&!c->busy)pulse_liquid_capture_release(&c->gpu->liquid);}
                return 0;
            }
            if(wp==hover_timer){
                KillTimer(w,hover_timer);
                uint32_t intent=s->hover_intent;s->hover_intent=0;
                if(s->closing||s->recording||s->moving||s->dragging||s->drag_armed||s->menu_window||!s->visual.hover_expand)return 0;
                if(intent==1&&s->hovered&&!s->expanded){
                    s->hover_pinned=0;
                    set_expanded(s,w,1);
                }else if(intent==2&&!s->hovered&&s->expanded){
                    s->hover_pinned=0;
                    set_expanded(s,w,0);
                }
                return 0;
            }
            if(wp==aux_timer){
                if(s->closing)return 0;
                uint64_t now=shelf_now_ms();
                int dirty=0;
                if(s->visual.hide_fullscreen&&!s->recording&&!s->moving&&!s->dragging){
                    int fs=island_fullscreen_active(w);
                    if(fs&&!s->fullscreen_hidden){s->fullscreen_hidden=1;ShowWindow(w,SW_HIDE);sync_spectrum_timer(s,w);}
                    else if(!fs&&s->fullscreen_hidden){s->fullscreen_hidden=0;ShowWindow(w,SW_SHOWNOACTIVATE);sync_spectrum_timer(s,w);}
                }else if(s->fullscreen_hidden){
                    s->fullscreen_hidden=0;ShowWindow(w,SW_SHOWNOACTIVATE);sync_spectrum_timer(s,w);
                }
                static const WCHAR sec_prop[]=L"PulseExtras.Shelf.SecTick.v1";
                uintptr_t prev_sec=(uintptr_t)GetPropW(w,sec_prop);
                uintptr_t cur_sec=(uintptr_t)(now/1000u);
                int one_sec=(prev_sec!=cur_sec);
                if(one_sec)(void)SetPropW(w,sec_prop,(HANDLE)cur_sec);
                if(one_sec&&s->visual.widget_timer&&s->timer_running){
                    if(s->timer_seconds>0){
                        --s->timer_seconds;
                        dirty=1;
                        if(s->timer_seconds==0){
                            s->timer_running=0;
                            MessageBeep(MB_OK);
                            island_show_hud(s,w,3u,100u,0u,L"✓ 专注计时已完成",2600u);
                            signal_feedback(s,2);
                        }
                    }else s->timer_running=0;
                }
                if(s->hud_kind!=0&&now>=s->hud_until_ms){
                    s->hud_kind=0;
                    dirty=1;
                }
                if(!s->fullscreen_hidden){
                    /* Auto-collapse when clicking outside the expanded Island, or when cursor leaves in hover-expand mode */
                    if(s->expanded&&!s->expansion.active&&!s->moving&&!s->dragging&&!s->drag_armed&&!s->recording&&!s->menu_window){
                        POINT pt={0};RECT wr={0};
                        if(GetCursorPos(&pt)&&GetWindowRect(w,&wr)&&!PtInRect(&wr,pt)){
                            SHORT lb=GetAsyncKeyState(VK_LBUTTON),rb=GetAsyncKeyState(VK_RBUTTON);
                            if((lb&0x8000)||(rb&0x8000)){
                                s->hovered=0;s->hover_pinned=0;s->hover_intent=0;KillTimer(w,hover_timer);
                                set_expanded(s,w,0);
                                return 0;
                            }
                            if(s->visual.hover_expand&&s->hover_intent!=2){
                                s->hovered=0;s->hover_intent=2;(void)SetTimer(w,hover_timer,450u,NULL);
                            }
                        }
                    }
                    if(s->visual.island_monitor==PULSE_MONITOR_FOLLOW_CURSOR&&!s->moving&&!s->dragging&&!s->menu_window){
                        POINT pt={0};
                        if(GetCursorPos(&pt)){
                            HMONITOR cur=MonitorFromPoint(pt,MONITOR_DEFAULTTONEAREST);
                            HMONITOR win_mon=MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST);
                            if(cur&&cur!=win_mon){
                                if(s->follow_monitor!=cur){
                                    s->follow_monitor=cur;
                                    s->follow_since_ms=now;
                                }else if(now>=s->follow_since_ms&&now-s->follow_since_ms>=220u){
                                    s->follow_monitor=cur;
                                    s->follow_since_ms=0;
                                    resize(s,w);
                                    dirty=1;
                                }
                            }else{
                                s->follow_monitor=win_mon;
                                s->follow_since_ms=0;
                            }
                        }
                    }
                    sync_tuck(s,w,1);
                    if(one_sec&&s->visual.widget_clock){
                        SYSTEMTIME st={0};GetLocalTime(&st);
                        uint32_t minute=(uint32_t)(st.wHour*60u+st.wMinute);
                        if(minute!=s->clock_minute)dirty=1;
                    }
                    if(s->visual.widget_media&&island_refresh_audio(s,w,1))dirty=1;
                    if(one_sec&&s->expanded&&s->visual.widget_media&&s->media_active&&s->media_playing)dirty=1;
                    if(one_sec)island_refresh_power(s,w,1);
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
            if(s->expanded&&!s->expansion.active&&!s->recording){
                if(btn>=IBTN_SHELF_0&&btn<=IBTN_SHELF_3){
                    s->press_btn=btn;
                    s->drag_armed=1;s->drag_start=(POINT){px,py};
                    SetCapture(w);InvalidateRect(w,NULL,FALSE);return 0;
                }
                if(s->shown_count>0&&btn==IBTN_NONE) {
                    RECT rc={0};GetClientRect(w,&rc);
                    IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,1);
                    if(pt_in(l.item_box,px,py)) {
                        s->drag_armed=1;s->drag_start=(POINT){px,py};SetCapture(w);return 0;
                    }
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
                s->hovered=1;
                sync_tuck(s,w,1);
                if(pulse_liquid_enabled(w)){
                    shelf_snap(&s->hover_track,0.0f);
                }else{
                    shelf_retarget_mode(&s->hover_track,1.0f,shelf_now_ms(),160,shelf_visual_motion(s->visual),s->visual.effect!=0);
                    schedule(s,w);
                }
                if(s->visual.hover_expand&&!s->expanded&&!s->recording&&!s->moving){
                    s->hover_intent=1;(void)SetTimer(w,hover_timer,220u,NULL);
                }
            }
            if(s->hover_intent==2){s->hover_intent=0;KillTimer(w,hover_timer);}
            if(s->drag_armed&&(wp&MK_LBUTTON)) {
                int dx=(short)LOWORD(lp)-s->drag_start.x,dy=(short)HIWORD(lp)-s->drag_start.y;
                if(dx>=GetSystemMetrics(SM_CXDRAG)||dx<=-GetSystemMetrics(SM_CXDRAG)||dy>=GetSystemMetrics(SM_CYDRAG)||dy<=-GetSystemMetrics(SM_CYDRAG)) {
                    uint32_t card_btn=s->press_btn;
                    s->drag_armed=0;s->press_btn=IBTN_NONE;
                    if(GetCapture()==w)ReleaseCapture();
                    if(card_btn>=IBTN_SHELF_0&&card_btn<=IBTN_SHELF_3){
                        invoke_event(s,20u+(card_btn-IBTN_SHELF_0));
                    }
                    if(s->event) {Event cb=s->event;void *user=s->user;cb(user,4);}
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
            if(s->visual.hover_expand&&s->expanded&&!s->dragging&&!s->drag_armed&&!s->recording&&!s->moving&&!s->menu_window){
                s->hover_intent=2;(void)SetTimer(w,hover_timer,450u,NULL);
            }
            sync_tuck(s,w,1);
            if(pulse_liquid_enabled(w)){
                shelf_snap(&s->hover_track,0.0f);
            }else{
                shelf_retarget_mode(&s->hover_track,0.0f,shelf_now_ms(),160,shelf_visual_motion(s->visual),s->visual.effect!=0);
                schedule(s,w);
            }
            return 0;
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
                if(s->expanded&&!s->expansion.active&&s->shown_count>0&&pt_in(l.item_box,pt.x,pt.y)){
                    invoke_event(s,delta>0?8u:9u);
                    return 0;
                }
            }
            if(s->visual.widget_media){
                if(shelf_audio_step(delta>0?4:-4,&s->volume_percent,&s->volume_muted)){
                    s->volume_valid=1;
                    WCHAR buf[48]={0};
                    if(s->volume_muted)lstrcpynW(buf,L"静音",48);
                    else swprintf(buf,48,L"音量 %u%%",s->volume_percent);
                    island_show_hud(s,w,1u,s->volume_muted?0u:s->volume_percent,s->volume_muted,buf,1800u);
                    InvalidateRect(w,NULL,FALSE);
                }else{
                    island_send_media_key(delta>0?VK_VOLUME_UP:VK_VOLUME_DOWN);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if(s->moving){int moved=s->moving==2;s->moving=0;if(GetCapture()==w)ReleaseCapture();if(moved){publish_access(s,w);if(s->event)s->event(s->user,7);return 0;}}
            uint32_t pressed=s->press_btn;
            s->press_btn=IBTN_NONE;
            int was_plain_drag=(s->drag_armed&&(pressed<IBTN_SHELF_0||pressed>IBTN_SHELF_3));
            s->drag_armed=0;
            if(GetCapture()==w)ReleaseCapture();
            if(was_plain_drag)return 0;
            int px=(short)LOWORD(lp),py=(short)HIWORD(lp);
            uint32_t hit=island_hit_btn(s,w,px,py);
            InvalidateRect(w,NULL,FALSE);
            if(pressed!=IBTN_NONE&&pressed!=hit)return 0;
            if(!s->expanded||hit==IBTN_HEADER) {
                toggle_expansion(s,w);
            } else if(!s->expansion.active) {
                switch(hit){
                    case IBTN_TAB_0: case IBTN_TAB_1: case IBTN_TAB_2:
                        s->active_tab=(uint32_t)(hit-IBTN_TAB_0);
                        s->hover_btn=IBTN_NONE;
                        publish_access(s,w);
                        InvalidateRect(w,NULL,FALSE);
                        break;
                    case IBTN_SHELF_0: case IBTN_SHELF_1: case IBTN_SHELF_2: case IBTN_SHELF_3:
                        invoke_event(s,20u+(hit-IBTN_SHELF_0));
                        break;
                    case IBTN_CLEAR_TRAY:
                        if(s->shown_count>0)invoke_event(s,24);
                        break;
                    case IBTN_TIMER_P0: case IBTN_TIMER_P1: case IBTN_TIMER_P2: case IBTN_TIMER_P3: {
                        static const uint32_t psecs[4]={300u,900u,1500u,2700u};
                        s->timer_running=0;
                        s->timer_seconds=psecs[hit-IBTN_TIMER_P0];
                        s->timer_mode=(hit==IBTN_TIMER_P0)?1u:0u;
                        sync_aux_timer(s,w);
                        InvalidateRect(w,NULL,FALSE);
                        break;
                    }
                    case IBTN_WEATHER: island_invoke_action(s,w,7); break;
                    case IBTN_TIMER: island_invoke_action(s,w,8); break;
                    case IBTN_PREV: island_invoke_action(s,w,4); break;
                    case IBTN_NEXT: island_invoke_action(s,w,5); break;
                    case IBTN_REMOVE: island_invoke_action(s,w,6); break;
                    case IBTN_MEDIA_SEEK: {
                        RECT rc={0};
                        if(s->media_active&&s->media_dur_ms>0&&GetClientRect(w,&rc)){
                            IslandLayout l=island_compute_layout(s,w,rc.right,rc.bottom,1);
                            int span=l.media_seek.right-l.media_seek.left;
                            if(span>0){
                                float frac=(float)(px-l.media_seek.left)/(float)span;
                                if(frac<0.0f)frac=0.0f;
                                if(frac>1.0f)frac=1.0f;
                                uint64_t target=(uint64_t)((double)frac*(double)s->media_dur_ms+0.5);
                                s->media_seek_target_ms=target;
                                s->media_pos_ms=target;
                                s->media_updated_ms=shelf_now_ms();
                                invoke_event(s,18);
                                InvalidateRect(w,NULL,FALSE);
                            }
                        }
                        break;
                    }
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
            KillTimer(w,spectrum_timer);
            pulse_host_backdrop_detach(w);
            shelf_cache_destroy(w);
            island_audio_cache_free(w);
            RemovePropW(w,PULSE_LIQUID_PROP);
            RemovePropW(w,PULSE_LIQUID_ERROR_PROP);
            RemovePropW(w,PULSE_LIQUID_MASK_PROP);
            RemovePropW(w,PULSE_LIQUID_NO_VK_PROP);
            RemovePropW(w,PULSE_BACKDROP_PROP);
            RemovePropW(w,presented_material_prop);
            RemovePropW(w,shelf_drag_prop);
            RemovePropW(w,L"PulseExtras.Shelf.SecTick.v1");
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
    /* CPU renderer explicitly selected: stay on layered software path. */
    if(s->visual.render_backend==2u)return 0;
    /* Liquid Glass defaults to zero-latency DWM HostBackdropBrush (5, no screen capture).
       Explicit user consent optionally enables optical refraction (2) on top of HostBackdrop. */
    if(s->visual.island_style==PULSE_MATERIAL_LIQUID)return s->liquid_allowed?2:5;
    if(s->visual.island_style==PULSE_MATERIAL_SYSTEM_ACRYLIC)return 1;
    if(s->visual.island_style==PULSE_MATERIAL_MICA)return 3;
    if(s->visual.island_style==PULSE_MATERIAL_MICA_ALT)return 4;
    return 0;
}
static uint32_t desired_surface_mode(const Island *s) {
    return (uint32_t)wants_backdrop(s)|((s->visual.render_backend&3u)<<8);
}
static DWORD backdrop_type(const Island *s){
    return s->visual.island_style==PULSE_MATERIAL_MICA?2:
           s->visual.island_style==PULSE_MATERIAL_MICA_ALT?4:3;
}
static HWND create_host_backdrop(RECT r) {
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(GetSystemMetrics(SM_REMOTESESSION)||(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)))return NULL;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"Smart Shelf Island",
        WS_POPUP,r.left,r.top,r.right-r.left,r.bottom-r.top,NULL,NULL,NULL,NULL);
    if(!w)return NULL;
    if(pulse_host_backdrop_attach(w))return w;
    DestroyWindow(w);return NULL;
}
static HWND create_liquid(RECT r) {
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(GetSystemMetrics(SM_REMOTESESSION)||(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)))return NULL;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"Smart Shelf Island",
        WS_POPUP,r.left,r.top,r.right-r.left,r.bottom-r.top,NULL,NULL,NULL,NULL);
    if(!w)return NULL;
    if(pulse_liquid_consent(w)){
        /* Attach HostBackdrop underneath if available so resizing/timeouts never flash opaque. */
        (void)pulse_host_backdrop_attach(w);
        return w;
    }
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
    pulse_host_backdrop_detach(old);
    RECT bounds={0};HWND fresh=NULL;
    if(system&&GetWindowRect(old,&bounds)){
        if(system==5)fresh=create_host_backdrop(bounds);
        else if(system==2)fresh=create_liquid(bounds);
        else fresh=create_backdrop(s,bounds);
    }
    if(!fresh&&s->visual.render_backend!=2u&&GetWindowRect(old,&bounds)&&shelf_render_window_style()==WS_EX_NOREDIRECTIONBITMAP&&system==0){
        fresh=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"Smart Shelf Island",
            WS_POPUP,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,NULL,NULL,NULL,NULL);
    }
    if(!fresh)fresh=shelf_create_cpu_replacement(old,L"Smart Shelf Island");
    if(!fresh){DestroyWindow(old);return;}
    int restore_focus=GetFocus()==old;
    s->moving=0;s->region_diameter=0;s->resizing=0;
    s->drag_armed=0;s->drag_active=0;s->hovered=0;s->hover_btn=IBTN_NONE;s->press_btn=IBTN_NONE;
    shelf_snap(&s->drop_track,0);shelf_snap(&s->hover_track,0);
    if(GetCapture()==old)ReleaseCapture();
    if(!DestroyWindow(old)&&IsWindow(old)){
        pulse_host_backdrop_detach(fresh);
        DestroyWindow(fresh);ShowWindow(old,SW_HIDE);retain_module();return;
    }
    s->window=fresh;s->layer_mode=0;
    if(!attach_window(s,fresh)){
        pulse_host_backdrop_detach(fresh);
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
static void recover_cpu(Island *s,HWND old) {
    /* Force layered CPU replacement when GPU presentation fails. */
    uint32_t saved=s->visual.render_backend;
    s->visual.render_backend=2u;
    replace_window(s,old,0);
    s->visual.render_backend=saved;
}
int shelf_island_close(Island *s) {
    shelf_menu_close(&s->menu_window);
    s->event=NULL;s->drop=NULL;s->drop_ready=0;s->drag_ready=0;s->drag_armed=0;s->liquid_allowed=0;
    if(s->dragging)retain_module();
    if(!s->window) return !s->dragging;
    HWND w=s->window;
    revoke_liquid(w);
    pulse_host_backdrop_detach(w);
    KillTimer(w,aux_timer);
    KillTimer(w,hover_timer);
    KillTimer(w,spectrum_timer);
    shelf_stop_animation_timer(w,island_timer);
    RemovePropW(w,shelf_drag_prop);
    RemovePropW(w,PULSE_LIQUID_NO_VK_PROP);
    RemovePropW(w,L"PulseExtras.Shelf.SecTick.v1");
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
    int want=wants_backdrop(s);
    s->backdrop_requested=desired_surface_mode(s);
    RECT initial={0,0,224,42};
    HWND w=NULL;
    if(want==5)w=create_host_backdrop(initial);
    else if(want==2)w=create_liquid(initial);
    else if(want)w=create_backdrop(s,initial);
    if(!w){
        DWORD ex=(s->visual.render_backend==2u)?WS_EX_LAYERED:shelf_render_window_style();
        w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|ex,L"STATIC",L"Smart Shelf Island",
            WS_POPUP,0,0,224,42,NULL,NULL,NULL,NULL);
    }
    if(!w) return 0;
    uint64_t now=shelf_now_ms();
    pulse_render_material_retarget(&s->material,pulse_render_material(s->visual.island_palette,s->visual.theme,s->visual.island_style),now,0);
    s->window=w;s->expanded=0;s->feedback=0;s->drag_active=0;s->focus_part=0;s->closing=0;s->recording=0;
    s->layer_mode=0;s->layer_alpha=0;s->moving=0;s->region_diameter=0;s->resizing=0;
    s->hovered=0;s->hover_btn=IBTN_NONE;s->press_btn=IBTN_NONE;s->fullscreen_hidden=0;s->clock_minute=0xFFFFu;
    s->hover_pinned=0;s->hover_intent=0;s->raw_mouse_registered=0;s->last_move_ms=0;s->last_raw_trigger_ms=0;s->menu_window=NULL;
    s->hud_kind=0;s->hud_until_ms=0;s->power_init=0;
    s->tucked=0;s->gpu_backend=0;s->follow_since_ms=0;s->follow_monitor=NULL;
    if(s->timer_seconds==0&&!s->timer_running)s->timer_seconds=s->timer_mode?300u:1500u;
    (void)island_refresh_audio(s,w,0);
    island_refresh_power(s,w,0);
    s->shown_count=s->count;s->shown_selected=s->selected;s->previous_count=s->count;s->previous_selected=s->selected;
    shelf_snap(&s->hover_track,0.0f);shelf_snap(&s->drop_track,0.0f);shelf_snap(&s->tuck_track,0.0f);shelf_snap(&s->count_track,1.0f);shelf_snap(&s->wheel_track,0.0f);
    shelf_snap(&s->feedback_track,0.0f);
    shelf_snap(&s->expansion,0.0f);shelf_snap(&s->opacity,0.0f);
    if(!attach_window(s,w)) {
        pulse_host_backdrop_detach(w);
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
        int want=wants_backdrop(s);
        uint32_t mode=desired_surface_mode(s);
        if(want!=2&&pulse_liquid_enabled(s->window))revoke_liquid(s->window);
        if(mode!=s->backdrop_requested&&!s->moving&&!s->dragging){
            s->backdrop_requested=mode;
            replace_window(s,s->window,want);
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
        sync_tuck(s,s->window,1);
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
