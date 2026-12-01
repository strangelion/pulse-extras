/* Original owner-thread GDI wheel; no global hooks, polling, or worker.
 * Frame geometry is supplied by Zig; native callbacks use the same hit model. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <math.h>
#include "native_visuals.h"
#include "native_confirm.h"
#include "native_accessible.h"
#include "native_uia.h"

#define N 16
#define CENTER 32
#define WHEEL_TIMER 93u
typedef struct { int32_t x,y,left,top,right,bottom; uint32_t dpi; } Metrics;
typedef struct { float start_deg,sweep_deg,center_deg; uint32_t enabled; WCHAR label[32]; } Slot;
typedef struct {
    int32_t width,height;
    float center_radius,split_radius,outer_radius;
    uint32_t inner_count,outer_count,separators;
    Slot slots[33];
} Frame;
typedef int32_t (*Callback)(void *,uint32_t,int32_t,int32_t);
typedef struct {
    HWND window; void *user; Callback callback; Frame frame; int32_t hover,pressed;
    ShelfTrack hover_track;
    float hover_from[33],hover_weights[33];
    ShelfVisual visual;uint32_t edit_mode,closing;ShelfTrack exit_track;
    ShelfAccess *access;
    uint32_t invocation;
    ShelfConfirm auto_state;
    uint32_t layer_mode,layer_alpha;
    HWND gpu_peer;
} Surface;

int shelf_native_metrics(Metrics *out) {
    POINT p;
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    if (!GetCursorPos(&p) || !GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) return 0;
    UINT dpi = 96, y = 96;
    HMODULE sh = LoadLibraryExW(L"shcore.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (sh) {
        typedef HRESULT (WINAPI *GetDpi)(HMONITOR,int,UINT *,UINT *);
        GetDpi query = (GetDpi)(void *)GetProcAddress(sh,"GetDpiForMonitor");
        if (query && FAILED(query(MonitorFromPoint(p,MONITOR_DEFAULTTONEAREST),0,&dpi,&y))) dpi = 96;
        FreeLibrary(sh);
    }
    *out=(Metrics){p.x,p.y,mi.rcWork.left,mi.rcWork.top,mi.rcWork.right,mi.rcWork.bottom,dpi};
    return 1;
}

static POINT point_at(float c,float r,float deg) {
    const double rad=(double)deg*0.017453292519943295;
    return (POINT){(LONG)lround(c+r*cos(rad)),(LONG)lround(c+r*sin(rad))};
}
static void disk(PulseD2D *d,HDC dc,float c,float r,COLORREF color) {
    if(d){pulse_d2d_disk(d,c,r,color,0);return;}
    HBRUSH brush=CreateSolidBrush(color);
    if (!brush) return;
    HGDIOBJ old=SelectObject(dc,brush);
    HGDIOBJ pen=SelectObject(dc,GetStockObject(NULL_PEN));
    Ellipse(dc,(int)(c-r),(int)(c-r),(int)ceilf(c+r),(int)ceilf(c+r));
    SelectObject(dc,pen); SelectObject(dc,old); DeleteObject(brush);
}
static void sector(PulseD2D *d,HDC dc,float c,float r0,float r1,const Slot *s,COLORREF color) {
    if(d){pulse_d2d_sector(d,c,r0,r1,s->start_deg,s->sweep_deg,color);return;}
    POINT pts[258];
    unsigned n=(unsigned)ceilf(s->sweep_deg/1.5f);
    if (n<1 || n>128) return;
    for(unsigned i=0;i<=n;i++) pts[i]=point_at(c,r1,s->start_deg+s->sweep_deg*(float)i/(float)n);
    for(unsigned i=0;i<=n;i++) pts[n+1+i]=point_at(c,r0,s->start_deg+s->sweep_deg*(float)(n-i)/(float)n);
    HBRUSH brush=CreateSolidBrush(color);
    if(!brush) return;
    HGDIOBJ old=SelectObject(dc,brush), pen=SelectObject(dc,GetStockObject(NULL_PEN));
    Polygon(dc,pts,(int)(2*n+2));
    SelectObject(dc,pen); SelectObject(dc,old); DeleteObject(brush);
}
static int valid_slot(const Frame *f,int i) {
    return i==CENTER || (i>=0 && (uint32_t)i<f->inner_count) ||
        (i>=N && (uint32_t)(i-N)<f->outer_count);
}
static void label(PulseD2D *d,HDC dc,float c,float radius,const Slot *s,int active,int half_width,int half_height,COLORREF color) {
    POINT p=point_at(c,radius,s->center_deg);
    RECT box={p.x-half_width,p.y-half_height,p.x+half_width,p.y+half_height};
    if(d){pulse_d2d_text(d,s->label,box,active?color:RGB(155,161,171));return;}
    SetTextColor(dc,active?color:RGB(155,161,171));
    DrawTextW(dc,s->label,-1,&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
}
static void publish_access(Surface *s,HWND w) {
    if(!s->access)return;
    ShelfChild children[33]={0};
    RECT window;GetWindowRect(w,&window);
    LONG count=0;
    const Frame *f=&s->frame;
    float center=f->width*0.5f;
    for(int j=0;j<=CENTER;j++)if(valid_slot(f,j)) {
        ShelfChild *child=&children[count++];
        float radius=j==CENTER?0:j<N?(f->center_radius+f->split_radius)*0.5f:(f->split_radius+f->outer_radius)*0.5f;
        POINT point=point_at(center,radius,f->slots[j].center_deg);
        int hw=j==CENTER?(int)(f->center_radius*0.75f):shelf_dpi_scale(w,42);
        int hh=shelf_dpi_scale(w,12);
        child->rect=(RECT){window.left+point.x-hw,window.top+point.y-hh,window.left+point.x+hw,window.top+point.y+hh};
        lstrcpynW(child->name,f->slots[j].label,64);
        child->action=j;child->enabled=f->slots[j].enabled&&!s->closing;child->focused=s->hover==j;
    }
    shelf_access_publish(s->access,w,s->edit_mode?L"Smart Shelf wheel editor":L"Smart Shelf wheel",children,count);
}
static void wheel_scene(Surface *s,HWND w,HDC dc,int q,PulseD2D *d) {
    const Frame *f=&s->frame;
    float c=f->width*0.5f*q;
    BOOL high=FALSE; HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)) high=(hc.dwFlags&HCF_HIGHCONTRASTON)!=0;
    PulseMaterialVisual pal=pulse_render_material(s->visual.island_palette,s->visual.theme,0);
    COLORREF pal_base=pulse_window_rgb(pal.base);
    COLORREF pal_accent=pulse_window_rgb(pal.accent);
    COLORREF pal_ink=pulse_window_rgb(pal.ink);
    int light_theme=(!high&&s->visual.island_palette==7);
    COLORREF outer=high?GetSysColor(COLOR_WINDOW):shelf_blend(pal_base,pal_accent,light_theme?.06f:.12f);
    COLORREF inner=high?GetSysColor(COLOR_WINDOW):shelf_blend(pal_base,pal_accent,light_theme?.16f:.28f);
    COLORREF selected=high?GetSysColor(COLOR_HIGHLIGHT):pal_accent;
    COLORREF inactive=high?GetSysColor(COLOR_BTNFACE):shelf_blend(pal_base,pal_ink,light_theme?.08f:.06f);
    COLORREF text_normal=high?GetSysColor(COLOR_WINDOWTEXT):pal_ink;
    COLORREF text_disabled=high?GetSysColor(COLOR_GRAYTEXT):shelf_blend(pal_base,pal_ink,.46f);
    RECT bounds={0,0,f->width*q,f->height*q};
    if(d)pulse_d2d_clear(d,outer);
    else {HBRUSH base_brush=CreateSolidBrush(outer);
        if(base_brush){FillRect(dc,&bounds,base_brush);DeleteObject(base_brush);}
    }
    disk(d,dc,c,(f->outer_radius*q),outer); disk(d,dc,c,(f->split_radius*q),inner);
    uint64_t now=shelf_now_ms();
    for(int i=0;i<CENTER;i++) {
        if(!valid_slot(f,i)) continue;
        const Slot *slot=&f->slots[i];
        float r0=i<N?(f->center_radius*q):(f->split_radius*q);
        float r1=i<N?(f->split_radius*q):(f->outer_radius*q);
        COLORREF normal=i<N?inner:outer;
        COLORREF col=!slot->enabled?inactive:high?(s->hover==i?selected:normal):shelf_blend(normal,selected,s->hover_weights[i]);
        if(!high&&s->pressed==i&&slot->enabled) col=shelf_blend(col,light_theme?RGB(200,215,232):RGB(24,43,64),0.22f);
        /* The base disks already cover unchanged enabled sectors. */
        if(col!=normal)sector(d,dc,c,r0,r1,slot,col);
        // Visual dwell/gesture progress fill on the candidate sector so confirmation is predictable.
        if(!high&&!s->edit_mode&&s->auto_state.armed&&s->visual.confirm>=2&&s->auto_state.candidate==i&&slot->enabled){
            uint32_t target_ms=s->visual.confirm==2?s->visual.dwell_ms:(i<N?110u:55u);
            float progress=target_ms?shelf_unit((float)(now>=s->auto_state.hover_since?now-s->auto_state.hover_since:0)/(float)target_ms):1.0f;
            float fill_r1=r0+(r1-r0)*progress;
            if(fill_r1>r0+1.0f)sector(d,dc,c,r0,fill_r1,slot,shelf_blend(col,RGB(255,255,255),light_theme?.25f:.22f));
        }
        // Decorative highlight breathes with the spring; sector hit geometry is unchanged.
        if(!high&&s->visual.effect&&s->hover==i&&slot->enabled&&s->hover_track.active) {
            float inset=fminf((r1-r0)*0.22f,(float)(shelf_dpi_scale(w,5)*q));
            sector(d,dc,c,r0+inset,r1-inset,slot,shelf_blend(col,RGB(210,230,255),shelf_spring_glow(s->hover_track.current)*.38f));
        }
    }
    COLORREF center=high?GetSysColor(COLOR_BTNFACE):shelf_blend(pal_base,light_theme?RGB(255,255,255):RGB(0,0,0),light_theme?.35f:.25f);
    disk(d,dc,c,(f->center_radius*q),high?(s->hover==CENTER?selected:center):shelf_blend(center,selected,s->hover_weights[CENTER]));
    COLORREF sep_ink=high?GetSysColor(COLOR_WINDOWTEXT):shelf_blend(pal_base,pal_ink,.34f);
    if(f->separators&&d){
        for(int i=0;i<CENTER;i++)if(valid_slot(f,i)){
            float r0=i<N?f->center_radius*q:f->split_radius*q;
            float r1=i<N?f->split_radius*q:f->outer_radius*q;
            pulse_d2d_line(d,pulse_d2d_polar(c,r0,f->slots[i].start_deg),
                pulse_d2d_polar(c,r1,f->slots[i].start_deg),sep_ink,(float)q);
        }
        pulse_d2d_disk(d,c,f->split_radius*q,sep_ink,(float)q);
        pulse_d2d_disk(d,c,f->center_radius*q,sep_ink,(float)q);
    }else if(f->separators) {
        HPEN pen=CreatePen(PS_SOLID,q,sep_ink);
        if(pen) {
            HGDIOBJ old=SelectObject(dc,pen),brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
            for(int i=0;i<CENTER;i++) {
                if(!valid_slot(f,i)) continue;
                float r0=i<N?(f->center_radius*q):(f->split_radius*q),r1=i<N?(f->split_radius*q):(f->outer_radius*q);
                POINT a=point_at(c,r0,f->slots[i].start_deg),b=point_at(c,r1,f->slots[i].start_deg);
                MoveToEx(dc,a.x,a.y,NULL); LineTo(dc,b.x,b.y);
            }
            Ellipse(dc,(int)(c-(f->split_radius*q)),(int)(c-(f->split_radius*q)),(int)ceilf(c+(f->split_radius*q)),(int)ceilf(c+(f->split_radius*q)));
            Ellipse(dc,(int)(c-(f->center_radius*q)),(int)(c-(f->center_radius*q)),(int)ceilf(c+(f->center_radius*q)),(int)ceilf(c+(f->center_radius*q)));
            SelectObject(dc,brush); SelectObject(dc,old); DeleteObject(pen);
        }
    }
    for(int i=0;i<CENTER;i++) if(valid_slot(f,i)) {
        float r=i<N?((f->center_radius*q)+(f->split_radius*q))*0.5f:((f->split_radius*q)+(f->outer_radius*q))*0.5f;
        float chord=r*sinf(f->slots[i].sweep_deg*0.00872664626f);
        /* Only decorative labels move; the hit and accessibility geometry stays fixed. */
        if(!high&&s->visual.effect){
            float reveal=s->closing?s->exit_track.from:shelf_opacity_progress(s->visual,s->layer_alpha);
            r-=shelf_reveal_offset(reveal,(float)(shelf_dpi_scale(w,i<N?3:5)*q));
        }
        int hw=(int)fminf((float)(shelf_dpi_scale(w,54)*q),chord*0.85f);
        int hh=(shelf_dpi_scale(w,11)*q);
        if(hw<4) hw=4;
        COLORREF color=high?GetSysColor(s->hover==i?COLOR_HIGHLIGHTTEXT:COLOR_WINDOWTEXT):
            (f->slots[i].enabled?(light_theme&&s->hover==i?RGB(255,255,255):text_normal):text_disabled);
        if(!s->edit_mode&&lstrcmpW(f->slots[i].label,L"空槽")==0)continue;
        label(d,dc,c,r,&f->slots[i],1,hw,hh,color);
    }
    if(high) {
        RECT box={(LONG)(c-(f->center_radius*q)),(LONG)(c-(f->center_radius*q)),(LONG)(c+(f->center_radius*q)),(LONG)(c+(f->center_radius*q))};
        SetTextColor(dc,GetSysColor(s->hover==CENTER?COLOR_HIGHLIGHTTEXT:COLOR_BTNTEXT));
        DrawTextW(dc,f->slots[CENTER].label,-1,&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    } else label(d,dc,c,0,&f->slots[CENTER],1,(int)((f->center_radius*q)*0.85f),(shelf_dpi_scale(w,13)*q),light_theme&&s->hover==CENTER?RGB(255,255,255):text_normal);
}

static void recover_cpu(Surface *,HWND);
static void paint(Surface *s,HWND w) {
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    if(!dc)return;
    const Frame *f=&s->frame;
    if(GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP){
        ShelfCache *cache=NULL;
        int gpu=shelf_begin_gpu(w,f->width,f->height,f->width,(BYTE)s->layer_alpha,shelf_dpi_scale(w,14),s->visual.render_quality,&cache);
        if(gpu>0){
            wheel_scene(s,w,dc,(int)cache->gpu->scale,&cache->gpu->vector);
            gpu=shelf_end_gpu(cache,f->width,f->height);
        }
        if(gpu!=0){if(gpu>0)s->layer_mode=3;EndPaint(w,&ps);if(gpu>0&&IsWindow(w))publish_access(s,w);return;}
        EndPaint(w,&ps);
        if(s->window==w&&IsWindow(w))recover_cpu(s,w);
        return;
    }
    ShelfPaint buffer=shelf_begin_buffer_motion(w,dc,f->width,f->height,s->visual.render_quality,s->hover_track.active||s->exit_track.active);
    if(buffer.skip){EndPaint(w,&ps);return;}
    dc=buffer.dc;int q=buffer.scale,drawn=0;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    if(buffer.cache&&!high&&!GetSystemMetrics(SM_REMOTESESSION)&&s->layer_mode!=2){
        PulseD2D *d=&buffer.cache->d2d;
        if(pulse_d2d_begin(d,dc,f->width*q,f->height*q,shelf_dpi_scale(w,14)*q)){
            wheel_scene(s,w,dc,q,d);drawn=pulse_d2d_end(d);
        }
    }
    if(!drawn){
        SetBkMode(dc,TRANSPARENT);
        HFONT font=shelf_paint_font(&buffer,w,14);
        HGDIOBJ old=SelectObject(dc,font?(HGDIOBJ)font:GetStockObject(DEFAULT_GUI_FONT));
        wheel_scene(s,w,dc,q,NULL);SelectObject(dc,old);
    }
    shelf_present(&buffer,w,f->width,1,(BYTE)s->layer_alpha,&s->layer_mode);EndPaint(w,&ps);publish_access(s,w);
}

static int hit(Surface *s,LPARAM lp) {
    if(!s->callback) return -1;
    int i=s->callback(s->user,0,(int)(short)LOWORD(lp),(int)(short)HIWORD(lp));
    return valid_slot(&s->frame,i) && s->frame.slots[i].enabled?i:-1;
}
static void sample_hover(Surface *s,uint64_t now) {
    (void)shelf_advance(&s->hover_track,now,shelf_duration(s->visual,90));
    float p=s->hover_track.current;
    for(int j=0;j<=CENTER;j++) {
        float target=j==s->hover?1.0f:0.0f;
        s->hover_weights[j]=s->hover_from[j]+(target-s->hover_from[j])*p;
    }
}
static void hover(Surface *s,HWND w,int i) {
    if(s->hover==i) return;
    if(i>=0&&i<=CENTER) SetWindowTextW(w,s->frame.slots[i].label);
    uint64_t now=shelf_now_ms();
    sample_hover(s,now);
    for(int j=0;j<=CENTER;j++) s->hover_from[j]=s->hover_weights[j];
    s->hover=i;
    shelf_snap(&s->hover_track,0.0f);
    shelf_retarget_mode(&s->hover_track,1.0f,now,shelf_duration(s->visual,s->visual.effect?200:90),shelf_visual_motion(s->visual),s->visual.effect!=0);
    if(s->hover_track.active&&!shelf_start_animation_timer(w,WHEEL_TIMER)) shelf_snap(&s->hover_track,1.0f);
    sample_hover(s,now);InvalidateRect(w,NULL,FALSE);
}
static void cycle(Surface *s,HWND w,int delta) {
    int i=s->hover;
    if(i<0) i=delta>0?CENTER:0;
    for(int n=0;n<=CENTER;n++) {
        i=(i+delta+CENTER+1)%(CENTER+1);
        if(valid_slot(&s->frame,i)&&s->frame.slots[i].enabled) { hover(s,w,i); return; }
    }
}
static void commit(Surface *s,int i) {
    Callback cb=s->callback; void *user=s->user;
    if(s->closing||s->auto_state.committed||!cb||!valid_slot(&s->frame,i)||!s->frame.slots[i].enabled)return;
    if(!s->edit_mode)s->auto_state.committed=1;
    (void)cb(user,1,i,0);
}
static int trigger_down(const Surface *s) {
    if(s->invocation==2){
        int key=s->visual.trigger==4?(int)s->visual.hotkey_key:VK_MBUTTON;
        return GetAsyncKeyState(key)<0;
    }
    if(s->invocation!=1||!shelf_valid_chord(s->visual.hotkey_key,s->visual.hotkey_mods))return 0;
    uint32_t mods=s->visual.hotkey_mods;
    return GetAsyncKeyState((int)s->visual.hotkey_key)<0&&
        (!(mods&1)||GetAsyncKeyState(VK_MENU)<0)&&(!(mods&2)||GetAsyncKeyState(VK_CONTROL)<0)&&
        (!(mods&4)||GetAsyncKeyState(VK_SHIFT)<0);
}
static void dismiss(Surface *,HWND);
static int automatic_tick(Surface *s,HWND w) {
    if(s->edit_mode||!s->auto_state.armed)return 0;
    if(GetForegroundWindow()!=w||GetAsyncKeyState(VK_ESCAPE)<0){dismiss(s,w);return 1;}
    POINT p;
    if(!GetCursorPos(&p)||!ScreenToClient(w,&p)){dismiss(s,w);return 1;}
    int inside=p.x>=0&&p.y>=0&&p.x<s->frame.width&&p.y<s->frame.height;
    int i=inside?hit(s,MAKELPARAM(p.x,p.y)):-1;
    hover(s,w,i);
    int allowed=i>=0&&i<CENTER;
    if(allowed&&s->visual.confirm>=2)
        allowed=s->callback&&s->callback(s->user,3,i,0)==1;
    uint32_t settle=(i>=0&&i<N)?110u:55u;
    int result=shelf_confirm_tick_ring(&s->auto_state,s->visual.confirm,shelf_now_ms(),p.x,p.y,
        i,allowed,trigger_down(s),shelf_dpi_scale(w,(int)s->visual.gesture_dip),s->visual.dwell_ms,settle);
    if(result==SHELF_CONFIRM_CANCEL){dismiss(s,w);return 1;}
    if(result>=0){
        Callback cb=s->callback;void *user=s->user;
        s->auto_state.committed=1;
        if(cb)(void)cb(user,1,result,1);
        return 1;
    }
    if(s->visual.confirm>=2&&s->auto_state.candidate>=0)InvalidateRect(w,NULL,FALSE);
    return 0;
}
uint64_t shelf_native_now(void) { return shelf_now_ms(); }
int shelf_native_animations(void) {
    return shelf_motion_enabled();
}
static void animate(Surface *s,HWND w) {
    if(s->closing) {
        (void)shelf_advance(&s->exit_track,shelf_now_ms(),110);
        if(!s->exit_track.active||!shelf_visual_motion(s->visual)) {DestroyWindow(w);return;}
        uint32_t next=shelf_alpha(s->visual,s->exit_track.current);
        if(next!=s->layer_alpha){
            s->layer_alpha=next;
            if(s->layer_mode!=1||!shelf_represent_alpha(w,s->frame.width,s->frame.height,(BYTE)next))
                if(IsWindow(w))InvalidateRect(w,NULL,FALSE);
        }
        return;
    }
    if(automatic_tick(s,w))return;
    int alpha=s->callback?s->callback(s->user,2,0,0):-1;
    int enabled=shelf_visual_motion(s->visual);
    int was_active=s->hover_track.active;
    if(!enabled&&was_active) shelf_snap(&s->hover_track,1.0f);
    if(was_active) {
        sample_hover(s,shelf_now_ms());InvalidateRect(w,NULL,FALSE);
    }
    uint32_t next_alpha=shelf_alpha(s->visual,(alpha<0||alpha>=255||!enabled)?1.0f:(float)(alpha<64?64:alpha)/255.0f);
    if(next_alpha!=s->layer_alpha){s->layer_alpha=next_alpha;InvalidateRect(w,NULL,FALSE);}
    if((alpha<0||alpha>=255||!enabled)&&!s->hover_track.active&&!s->auto_state.armed) shelf_stop_animation_timer(w,WHEEL_TIMER);
}
static void dismiss(Surface *s,HWND w) {
    if(s->closing)return;
    s->closing=1;s->pressed=-1;s->callback=NULL;s->auto_state.armed=0;
    InvalidateRect(w,NULL,FALSE); /* first exit frame freezes current scene */
    shelf_access_close(&s->access);
    if(GetCapture()==w) ReleaseCapture();
    shelf_snap(&s->exit_track,shelf_opacity_progress(s->visual,s->layer_alpha));
    shelf_retarget(&s->exit_track,0.0f,shelf_now_ms(),110,shelf_visual_motion(s->visual));
    if(!s->exit_track.active||!shelf_start_animation_timer(w,WHEEL_TIMER)) {DestroyWindow(w);return;}
    animate(s,w);
}
static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    Surface *s=(Surface *)data;
    if(s->closing&&(msg==WM_MOUSEMOVE||msg==WM_LBUTTONDOWN||msg==WM_LBUTTONUP||msg==WM_MOUSEWHEEL||msg==WM_KEYDOWN)) return 0;
    switch(msg) {
        case WM_PAINT: paint(s,w); return 0;
        case WM_TIMER: if(wp==WHEEL_TIMER) { animate(s,w);return 0; } break;
        case WM_ERASEBKGND: return 1;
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
            if(!s->closing&&shelf_access_valid(s->access,wp)&&lp>=0&&lp<=CENTER&&valid_slot(&s->frame,(int)lp)&&s->frame.slots[lp].enabled) {
                SetFocus(w);hover(s,w,(int)lp);
            }
            return 0;
        case SHELF_A11Y_INVOKE:
            publish_access(s,w);
            if(!s->closing&&shelf_access_valid(s->access,wp)&&lp>=0&&lp<=CENTER) commit(s,(int)lp);
            return 0;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT t={sizeof(t),TME_LEAVE,w,0};
            TrackMouseEvent(&t); hover(s,w,hit(s,lp)); return 0;
        }
        case WM_MOUSELEAVE: hover(s,w,-1); return 0;
        case WM_LBUTTONDOWN: s->pressed=hit(s,lp); if(s->pressed>=0) SetCapture(w); InvalidateRect(w,NULL,FALSE); return 0;
        case WM_LBUTTONUP: {
            int i=hit(s,lp),p=s->pressed; s->pressed=-1;
            if(GetCapture()==w) ReleaseCapture();
            InvalidateRect(w,NULL,FALSE);
            if(i>=0&&i==p) commit(s,i);
            return 0;
        }
        case WM_RBUTTONUP: {
            if(s->edit_mode&&!s->closing&&s->callback){
                int i=hit(s,lp);
                if(i>=0&&i<CENTER)(void)s->callback(s->user,4,i,0);
            }
            return 0;
        }
        case WM_CAPTURECHANGED: s->pressed=-1; InvalidateRect(w,NULL,FALSE); return 0;
        case WM_MOUSEWHEEL: cycle(s,w,(short)HIWORD(wp)>0?-1:1); return 0;
        case WM_KEYDOWN:
            if(wp==VK_ESCAPE) { dismiss(s,w); return 0; }
            if(wp==VK_LEFT||wp==VK_UP) { cycle(s,w,-1); return 0; }
            if(wp==VK_RIGHT||wp==VK_DOWN||wp==VK_TAB) { cycle(s,w,1); return 0; }
            if((wp==VK_RETURN||wp==VK_SPACE)&&!(lp&(1L<<30))) { commit(s,s->hover); return 0; }
            break;
        case WM_SETFOCUS:case WM_KILLFOCUS:InvalidateRect(w,NULL,FALSE);break;
        case WM_CANCELMODE: s->pressed=-1; DestroyWindow(w); return 0;
        case WM_ACTIVATE: if(LOWORD(wp)==WA_INACTIVE&&!s->closing) { DestroyWindow(w); return 0; } break;
        case WM_SETTINGCHANGE: InvalidateRect(w,NULL,FALSE); animate(s,w); return 0;
        case WM_DPICHANGED: case WM_DISPLAYCHANGE: DestroyWindow(w); return 0;
        case WM_CLOSE: DestroyWindow(w); return 0;
        case WM_NCDESTROY:
            shelf_stop_animation_timer(w,WHEEL_TIMER);
            shelf_cache_destroy(w);
            shelf_access_close(&s->access);
            s->window=NULL; s->hover=-1; s->pressed=-1;
            RemoveWindowSubclass(w,proc,id); break;
        default: break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}

/* Disarm confirmation on HWND replacement: no stale action dispatch. */
static void recover_cpu(Surface *s,HWND old) {
    if(s->window!=old)return;
    if(s->closing||!s->callback){DestroyWindow(old);return;}
    HWND fresh=shelf_create_cpu_replacement(old,s->edit_mode?L"Smart Shelf wheel editor":L"Smart Shelf");
    if(!fresh){DestroyWindow(old);return;}
    HRGN region=CreateEllipticRgn(0,0,s->frame.width+1,s->frame.height+1);
    if(!region||!SetWindowRgn(fresh,region,FALSE)){
        if(region)DeleteObject(region);
        DestroyWindow(fresh);DestroyWindow(old);return;
    }
    int32_t old_hover=s->hover;
    s->closing=1;s->pressed=-1;s->auto_state=(ShelfConfirm){.candidate=-1};
    if(GetCapture()==old)ReleaseCapture();
    if(!DestroyWindow(old)&&IsWindow(old)){
        DestroyWindow(fresh);ShowWindow(old,SW_HIDE);
        HMODULE retained=NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                          (LPCWSTR)(uintptr_t)&proc,&retained);
        return;
    }
    s->window=fresh;s->closing=0;s->layer_mode=0;s->hover=old_hover;
    if(!SetWindowSubclass(fresh,proc,1,(DWORD_PTR)s)){
        DestroyWindow(fresh);s->window=NULL;return;
    }
    ShowWindow(fresh,SW_SHOW);SetForegroundWindow(fresh);SetFocus(fresh);
    if(s->window!=fresh)return;
    if((s->hover_track.active||s->layer_alpha<255)&&shelf_visual_motion(s->visual)){
        if(!shelf_start_animation_timer(fresh,WHEEL_TIMER)){
            shelf_snap(&s->hover_track,1.0f);sample_hover(s,shelf_now_ms());
            s->layer_alpha=shelf_alpha(s->visual,1.0f);
        }
    }
    InvalidateRect(fresh,NULL,FALSE);UpdateWindow(fresh);
}
int shelf_native_close(Surface *s) {
    if(!s->window) return 1;
    s->pressed=-1; s->callback=NULL;
    shelf_access_close(&s->access);
    shelf_stop_animation_timer(s->window,WHEEL_TIMER);
    if(DestroyWindow(s->window)) return 1;
    if(!IsWindow(s->window)) { s->window=NULL; return 1; }
    /* A live callback must never execute unmapped DLL code. Retain both the
       instance and this module only on failed native teardown. */
    HMODULE retained=NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                       (LPCWSTR)(uintptr_t)&proc,&retained);
    ShowWindow(s->window,SW_HIDE);
    return 0;
}
int shelf_native_open(Surface *s,int32_t x,int32_t y) {
    if(s->window || !s->callback || s->frame.width<1 || s->frame.width>4096 ||
       s->frame.width!=s->frame.height || s->frame.inner_count<2 || s->frame.inner_count>N ||
       s->frame.outer_count<2 || s->frame.outer_count>N) return 0;
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|shelf_render_window_style(),L"STATIC",s->edit_mode?L"Smart Shelf wheel editor":L"Smart Shelf",WS_POPUP,
        x,y,s->frame.width,s->frame.height,NULL,NULL,NULL,NULL);
    if(!w) return 0;
    s->window=w; s->hover=-1; s->pressed=-1;s->closing=0;
    s->auto_state=(ShelfConfirm){.candidate=-1};
    s->layer_mode=0;s->layer_alpha=shelf_alpha(s->visual,shelf_visual_motion(s->visual)?64.0f/255.0f:1.0f);
    shelf_snap(&s->hover_track,1.0f);
    for(int j=0;j<=CENTER;j++) {s->hover_from[j]=0;s->hover_weights[j]=0;}
    HRGN region=CreateEllipticRgn(0,0,s->frame.width+1,s->frame.height+1);
    if(!region || !SetWindowRgn(w,region,FALSE)) {
        if(region) DeleteObject(region);
        DestroyWindow(w); s->window=NULL; return 0;
    }
    if(!SetWindowSubclass(w,proc,1,(DWORD_PTR)s)) {
        DestroyWindow(w); s->window=NULL; return 0;
    }
    if(s->gpu_peer)(void)pulse_surface_share_device(w,s->gpu_peer);
    ShowWindow(w,SW_SHOW);
    if(s->window!=w)return s->window!=NULL;
    SetForegroundWindow(w);
    SetFocus(w);
    if(!s->edit_mode&&s->visual.confirm>0&&s->visual.confirm<=3&&GetForegroundWindow()==w){
        POINT p;
        if(GetCursorPos(&p)&&ScreenToClient(w,&p)){
            int held=trigger_down(s);
            if(s->visual.confirm>=2||held)shelf_confirm_start(&s->auto_state,shelf_now_ms(),p.x,p.y);
        }
    }
    if((shelf_visual_motion(s->visual)||s->auto_state.armed)&&shelf_start_animation_timer(w,WHEEL_TIMER))animate(s,w);
    else {s->auto_state.armed=0;s->layer_alpha=shelf_alpha(s->visual,1.0f);InvalidateRect(w,NULL,FALSE);}
    if(s->window==w)UpdateWindow(w);
    return s->window!=NULL;
}

/* Fixed private per-user preference value. No paths, executables, or other
 * registry locations can be supplied by imported content. Single-value
 * replacement; never delete the old value before writing the new one. */
#define PROFILE_MAX 4096
#define PROFILE_KEY L"Software\\PulseExtras\\SmartShelf"
#define PROFILE_VALUE L"WheelProfileV1"
int shelf_profile_save(const unsigned char *bytes,size_t n) {
    if(!bytes||!n||n>PROFILE_MAX) return 0;
    HKEY key=NULL;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,PROFILE_KEY,0,NULL,REG_OPTION_NON_VOLATILE,
                      KEY_SET_VALUE,NULL,&key,NULL)!=ERROR_SUCCESS) return 0;
    LSTATUS status=RegSetValueExW(key,PROFILE_VALUE,0,REG_BINARY,bytes,(DWORD)n);
    RegCloseKey(key);
    return status==ERROR_SUCCESS;
}
size_t shelf_profile_load(unsigned char *out,size_t cap,int clipboard) {
    if(!out||!cap||cap>PROFILE_MAX) return 0;
    if(!clipboard) {
        DWORD n=(DWORD)cap;
        LSTATUS status=RegGetValueW(HKEY_CURRENT_USER,PROFILE_KEY,PROFILE_VALUE,
                                   RRF_RT_REG_BINARY|RRF_ZEROONFAILURE,NULL,out,&n);
        return status==ERROR_SUCCESS&&n<=cap?n:0;
    }
    if(!OpenClipboard(NULL)) return 0;
    HANDLE h=GetClipboardData(CF_UNICODETEXT);
    size_t result=0;
    if(h) {
        SIZE_T bytes=GlobalSize(h);
        if(bytes>=sizeof(WCHAR)&&bytes<=(cap+1)*sizeof(WCHAR)) {
            const WCHAR *text=(const WCHAR *)GlobalLock(h);
            if(text) {
                size_t units=bytes/sizeof(WCHAR),len=0;
                while(len<units&&text[len]!=0)++len;
                if(len>0&&len<units){
                    int need=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,(int)len,NULL,0,NULL,NULL);
                    if(need>0&&(size_t)need<=cap&&
                       WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,(int)len,(char *)out,need,NULL,NULL)==need)
                        result=(size_t)need;
                }
                GlobalUnlock(h);
            }
        }
    }
    CloseClipboard();
    return result;
}


void shelf_native_repaint(Surface *s) {
    if(s->window) {publish_access(s,s->window);InvalidateRect(s->window,NULL,FALSE);}
}

/* Explicit picker result only. Refuse remote/device/reparse final targets,
 * bound reads to 4 KiB, create a fresh export; never truncate existing files. */
size_t shelf_profile_file(const unsigned char *path,size_t path_len,unsigned char *bytes,size_t n,int write_file) {
    if(!path||!path_len||path_len>32768u||!bytes||!n||n>PROFILE_MAX) return 0;
    WCHAR *wide=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,32768u*sizeof(WCHAR));
    if(!wide) return 0;
    int len=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)path_len,wide,32700);
    size_t result=0;
    if(len<3||wide[1]!=L':'||wide[2]!=L'\\') goto done;
    WCHAR root[4]={wide[0],L':',L'\\',0};
    if(GetDriveTypeW(root)!=DRIVE_FIXED&&GetDriveTypeW(root)!=DRIVE_REMOVABLE) goto done;
    /* Reject reparse components in the selected lexical path. This is not
       a race-free directory sandbox; operate only on user-selected files. */
    for(int j=3;j<=len;j++) if(wide[j]==L'\\'||j==len) {
        WCHAR saved=wide[j];wide[j]=0;
        DWORD attrs=GetFileAttributesW(wide);
        wide[j]=saved;
        if(attrs==INVALID_FILE_ATTRIBUTES||(attrs&FILE_ATTRIBUTE_REPARSE_POINT)) goto done;
        if((j<len||write_file)&&!(attrs&FILE_ATTRIBUTE_DIRECTORY)) goto done;
    }
    HANDLE file=INVALID_HANDLE_VALUE;
    if(write_file) {
        for(unsigned attempt=0;attempt<100u;attempt++) {
            WCHAR suffix[40];
            if(attempt==0) lstrcpynW(suffix,L"\\SmartShelf.shelf-profile",40);
            else {
                /* Manual decimal suffix avoids dragging in stdio formatting. */
                WCHAR *p=suffix;
                static const WCHAR pre[]=L"\\SmartShelf-";
                static const WCHAR ext[]=L".shelf-profile";
                for(size_t k=0;pre[k];k++) *p++=pre[k];
                if(attempt>=10u) *p++=(WCHAR)(L'0'+(attempt/10u));
                *p++=(WCHAR)(L'0'+(attempt%10u));
                for(size_t k=0;ext[k];k++) *p++=ext[k];
                *p=0;
            }
            for(size_t j=0;;j++){wide[len+(int)j]=suffix[j];if(!suffix[j])break;}
            file=CreateFileW(wide,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
            if(file!=INVALID_HANDLE_VALUE||GetLastError()!=ERROR_FILE_EXISTS) break;
        }
    } else {
        file=CreateFileW(wide,GENERIC_READ,0,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    }
    if(file==INVALID_HANDLE_VALUE) goto done;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD transferred=0;
    if(GetFileType(file)==FILE_TYPE_DISK&&GetFileInformationByHandle(file,&info)&&
       !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&info.nNumberOfLinks==1) {
        if(write_file) {
            if(WriteFile(file,bytes,(DWORD)n,&transferred,NULL)&&transferred==n&&FlushFileBuffers(file)) result=n;
        } else if(info.nFileSizeHigh==0&&info.nFileSizeLow>0&&info.nFileSizeLow<=n&&
                  ReadFile(file,bytes,info.nFileSizeLow,&transferred,NULL)&&transferred==info.nFileSizeLow) result=transferred;
    }
    CloseHandle(file);
done:
    HeapFree(GetProcessHeap(),0,wide);
    return result;
}
