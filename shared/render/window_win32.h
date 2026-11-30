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
/* 0=current, 1=primary, 2..257=DISPLAY1..256. Session identifiers,
 * not physical monitor serial numbers. */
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
    if(!key)return MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    PulseMonitorQuery q={.key=key};
    if(key>1&&key<=257)EnumDisplayMonitors(NULL,NULL,pulse_window_find_monitor,(LPARAM)&q);
    return q.monitor?q.monitor:MonitorFromPoint((POINT){0,0},MONITOR_DEFAULTTOPRIMARY);
}
static inline COLORREF pulse_window_rgb(uint32_t c) {return RGB((c>>16)&255u,(c>>8)&255u,c&255u);}
#endif
