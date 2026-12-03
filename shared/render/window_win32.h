/* Common Win32 placement adapter, independent of any extension. */
#ifndef PULSE_RENDER_WINDOW_WIN32_H
#define PULSE_RENDER_WINDOW_WIN32_H
#include <windows.h>
#include "policy.h"
static inline POINT pulse_window_free_anchor(RECT work,int w,int h,uint32_t x,uint32_t y) {
    LONG dx=work.right-work.left-w,dy=work.bottom-work.top-h;
    return (POINT){work.left+(LONG)pulse_render_travel(dx>0?(uint32_t)dx:0,x),
                   work.top+(LONG)pulse_render_travel(dy>0?(uint32_t)dy:0,y)};
}
static inline POINT pulse_window_clamp_origin(RECT work,int w,int h,POINT desired) {
    LONG right=work.right-w,bottom=work.bottom-h;
    if(right<work.left)right=work.left;
    if(bottom<work.top)bottom=work.top;
    return (POINT){desired.x<work.left?work.left:desired.x>right?right:desired.x,
                   desired.y<work.top?work.top:desired.y>bottom?bottom:desired.y};
}
static inline uint32_t pulse_window_fraction(LONG position,LONG start,LONG travel) {
    if(travel<=0||position<=start)return 0;
    int64_t offset=(int64_t)position-start;
    return pulse_render_fraction(offset>=travel?(uint32_t)travel:(uint32_t)offset,(uint32_t)travel);
}
/* 0=current, 1=primary, 2..257=DISPLAY1..256, 258=follow cursor monitor.
 * Session identifiers, not physical monitor serial numbers. */
#define PULSE_MONITOR_FOLLOW_CURSOR 258u
static inline uint32_t pulse_window_monitor_key(const WCHAR *p) {
    while(*p&&(*p<L'0'||*p>L'9'))++p;
    uint32_t n=0;
    while(*p>=L'0'&&*p<=L'9'){n=n*10u+(uint32_t)(*p-L'0');++p;if(n>256)return 0;}
    return !*p&&n?n+1:0;
}
typedef struct {uint32_t key;HMONITOR monitor;} PulseMonitorQuery;
static inline BOOL CALLBACK pulse_window_find_monitor(HMONITOR monitor,HDC dc,LPRECT rect,LPARAM data) {
    (void)dc;(void)rect;
    PulseMonitorQuery *q=(PulseMonitorQuery *)data;
    MONITORINFOEXW info={0};info.cbSize=sizeof(info);
    if(GetMonitorInfoW(monitor,(MONITORINFO *)&info)&&pulse_window_monitor_key(info.szDevice)==q->key){
        q->monitor=monitor;return FALSE;
    }
    return TRUE;
}
static inline HMONITOR pulse_window_monitor(uint32_t key,HWND window) {
    if(key==PULSE_MONITOR_FOLLOW_CURSOR){
        POINT pt={0};
        if(GetCursorPos(&pt))return MonitorFromPoint(pt,MONITOR_DEFAULTTONEAREST);
        return MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    }
    if(!key)return MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    PulseMonitorQuery q={.key=key};
    if(key>1&&key<=257)EnumDisplayMonitors(NULL,NULL,pulse_window_find_monitor,(LPARAM)&q);
    return q.monitor?q.monitor:MonitorFromPoint((POINT){0,0},MONITOR_DEFAULTTOPRIMARY);
}
static inline COLORREF pulse_window_rgb(uint32_t c) {return RGB((c>>16)&255u,(c>>8)&255u,c&255u);}
/* Anchors refer to the monitor work area, not the full monitor. Preserve
 * the chosen anchor during morphs and keep the entire window in bounds. */
static inline POINT pulse_window_anchor(RECT work,int width,int height,int margin,uint32_t anchor) {
    int aw=work.right-work.left,ah=work.bottom-work.top;
    int mx=(aw-width)/2,my=(ah-height)/2;
    if(mx<0)mx=0;if(my<0)my=0;
    int px=margin<mx?margin:mx,py=margin<my?margin:my;
    if(px<0)px=0;if(py<0)py=0;
    LONG x=work.left+mx,y=work.top+py;
    switch(anchor){
        case 1:x=work.left+px;break;
        case 2:x=work.right-width-px;break;
        case 3:x=work.left+px;y=work.top+my;break;
        case 4:y=work.top+my;break;
        case 5:x=work.right-width-px;y=work.top+my;break;
        case 6:x=work.left+px;y=work.bottom-height-py;break;
        case 7:y=work.bottom-height-py;break;
        case 8:x=work.right-width-px;y=work.bottom-height-py;break;
        default:break;
    }
    return (POINT){x,y};
}
static inline int pulse_window_motion_enabled(void) {
    BOOL enabled=FALSE;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)) return 0;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0)&&enabled;
}
static inline UINT pulse_window_frame_interval(HWND w) {
    MONITORINFOEXW info={0};info.cbSize=sizeof(info);
    DEVMODEW mode={0};mode.dmSize=sizeof(mode);
    if(GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),(MONITORINFO *)&info)&&
       EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&mode))return pulse_render_interval(mode.dmDisplayFrequency);
    return 16;
}
/* One animation timer per owner HWND. Do not re-enumerate monitor modes
 * or reset the countdown on repeated hover/drag/status notifications.
 * Properties contain small integer tokens, never borrowed pointers. */
#define PULSE_WINDOW_TIMER_PROP L"PulseExtras.Render.AnimationTimer.v1"
static inline UINT_PTR pulse_window_start_animation_timer(HWND w,UINT_PTR id) {
    if((UINT_PTR)GetPropW(w,PULSE_WINDOW_TIMER_PROP)==id)return id;
    UINT_PTR timer=SetTimer(w,id,pulse_window_frame_interval(w),NULL);
    if(timer)(void)SetPropW(w,PULSE_WINDOW_TIMER_PROP,(HANDLE)id);
    return timer;
}
static inline void pulse_window_stop_animation_timer(HWND w,UINT_PTR id) {
    RemovePropW(w,PULSE_WINDOW_TIMER_PROP);
    KillTimer(w,id);
}
static inline uint64_t pulse_window_now_ms(void) {
    LARGE_INTEGER freq={0},now={0};
    if(QueryPerformanceFrequency(&freq)&&freq.QuadPart>0&&QueryPerformanceCounter(&now)&&now.QuadPart>=0){
        uint64_t c=(uint64_t)now.QuadPart,f=(uint64_t)freq.QuadPart;
        return (c/f)*1000u+((c%f)*1000u)/f;
    }
    return (uint64_t)GetTickCount64();
}
static inline int pulse_window_dpi_scale(HWND w,int dip) {
    UINT dpi=GetDpiForWindow(w);
    return MulDiv(dip,(int)(dpi?dpi:96),96);
}
static inline HFONT pulse_window_font_scaled(HWND w,int dip,int scale) {
    return CreateFontW(-pulse_window_dpi_scale(w,dip)*scale,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                       DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
}
static inline HFONT pulse_window_font(HWND w,int dip) {return pulse_window_font_scaled(w,dip,1);}
#endif
