/* Shared native presentation helpers. Original implementation: finite,
 * reversible analytic damped spring and cubic motion, bounded GDI buffers. */
#ifndef PULSE_SHELF_NATIVE_VISUALS_H
#define PULSE_SHELF_NATIVE_VISUALS_H
#include <windows.h>
#include <stdint.h>
#include <math.h>
#include <stddef.h>

typedef struct {
    uint64_t start_ms;
    float from,current,target;
    uint32_t active;
    float velocity,initial_velocity; /* progress per millisecond */
    uint32_t spring,duration_ms;
} ShelfTrack;
_Static_assert(sizeof(ShelfTrack)==40 && offsetof(ShelfTrack,velocity)==24,"motion ABI");

typedef struct { uint32_t motion,theme,opacity,trigger,icons,hotkey_key,hotkey_mods,effect; } ShelfVisual;
static inline uint32_t shelf_duration(ShelfVisual v,uint32_t base) {
    return v.motion==2?base*65u/100u:v.motion==3?base*3u/2u:base;
}
static inline int shelf_valid_chord(uint32_t key,uint32_t mods) {
    return mods<=7&&(mods&3)!=0&&(key==VK_SPACE||(key>='A'&&key<='Z')||(key>='0'&&key<='9')||(key>=VK_F1&&key<=VK_F24));
}
static inline float shelf_unit(float x) { return x<0?0:x>1?1:x; }
static inline void shelf_snap(ShelfTrack *t,float value) {
    t->from=value;t->current=value;t->target=value;t->active=0;
    t->velocity=0;t->initial_velocity=0;t->spring=0;t->duration_ms=0;
}
/* Solve x'' + 2*zeta*omega*x' + omega^2*(x-target)=0.
 * Closed form uses monotonic wall time, not accumulated frame integration.
 * zeta=.66, omega*duration=10: underdamped, ~6.3% nominal overshoot.
 * Clamp visual travel to [-.08,1.08], with a hard deadline and exact settle.
 * The derivative is retained on interruption, including rapid reversal. */
static inline int shelf_advance(ShelfTrack *t,uint64_t now,uint32_t duration) {
    if(!t->active) return 0;
    uint32_t ms=t->duration_ms?t->duration_ms:duration;
    uint64_t elapsed=now>=t->start_ms?now-t->start_ms:0;
    if(!ms||elapsed>=ms) {shelf_snap(t,t->target);return 1;}
    float dt=(float)elapsed;
    if(t->spring) {
        const float omega=10.0f/(float)ms, damping=.66f*omega;
        const float wd=.7512656f*omega;
        float a=t->from-t->target;
        float b=(t->initial_velocity+damping*a)/wd;
        float sinv=sinf(wd*dt),cosv=cosf(wd*dt),decay=expf(-damping*dt);
        float x=a*cosv+b*sinv;
        float value=t->target+decay*x;
        t->velocity=decay*(-damping*x+wd*(-a*sinv+b*cosv));
        if(value>1.08f||value<-.08f) {
            value=value>1.08f?1.08f:-.08f;
            t->velocity=0;
        }
        t->current=value;
    } else {
        float p=dt/(float)ms, inv=1.0f-p;
        t->current=t->from+(t->target-t->from)*(1.0f-inv*inv*inv);
        t->velocity=(t->target-t->from)*3.0f*inv*inv/(float)ms;
    }
    return 1;
}
static inline float shelf_spring_glow(float p) {
    return shelf_unit(fabsf(p-shelf_unit(p))*12.5f);
}
static inline void shelf_retarget_mode(ShelfTrack *t,float target,uint64_t now,uint32_t duration,int enabled,int spring) {
    (void)shelf_advance(t,now,duration);
    if(!enabled||!duration||(t->current==target&&fabsf(t->velocity)<.00001f)) {shelf_snap(t,target);return;}
    float v=t->velocity;
    if(v>.02f)v=.02f;
    if(v<-.02f)v=-.02f;
    t->from=t->current;t->target=target;t->start_ms=now;t->active=1;
    t->initial_velocity=v;t->spring=spring!=0;t->duration_ms=duration;
}
static inline void shelf_retarget(ShelfTrack *t,float target,uint64_t now,uint32_t duration,int enabled) {
    shelf_retarget_mode(t,target,now,duration,enabled,0);
}
static inline int shelf_motion_enabled(void) {
    BOOL enabled=FALSE;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)) return 0;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0)&&enabled;
}
static inline int shelf_visual_motion(ShelfVisual v) { return v.motion!=0&&shelf_motion_enabled(); }
static inline BYTE shelf_alpha(ShelfVisual v,float opacity) {
    uint32_t limit=v.opacity>=180&&v.opacity<=255?v.opacity:255;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)) return 255;
    return (BYTE)((float)limit*shelf_unit(opacity));
}
static inline COLORREF shelf_accent(ShelfVisual v) {
    return v.theme==1?RGB(132,113,210):v.theme==2?RGB(51,166,137):RGB(92,140,186);
}
static inline int shelf_dpi_scale(HWND w,int dip) {
    UINT dpi=GetDpiForWindow(w);
    return MulDiv(dip,(int)(dpi?dpi:96),96);
}
static inline HFONT shelf_font(HWND w,int dip) {
    return CreateFontW(-shelf_dpi_scale(w,dip),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                       DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
}
static inline COLORREF shelf_blend(COLORREF a,COLORREF b,float factor) {
    float p=shelf_unit(factor);
    return RGB((BYTE)(GetRValue(a)+(GetRValue(b)-GetRValue(a))*p),
               (BYTE)(GetGValue(a)+(GetGValue(b)-GetGValue(a))*p),
               (BYTE)(GetBValue(a)+(GetBValue(b)-GetBValue(a))*p));
}
typedef struct { HDC target,dc; HBITMAP bitmap; HGDIOBJ old; int width,height; } ShelfPaint;
static inline ShelfPaint shelf_begin_buffer(HDC target,int width,int height) {
    ShelfPaint b={.target=target,.dc=target,.width=width,.height=height};
    /* <= 16 MiB at 32bpp. If unavailable, paint directly rather than fail. */
    if(width<=0||height<=0||(uint64_t)width*(uint64_t)height>4194304u) return b;
    HDC mem=CreateCompatibleDC(target);
    if(!mem) return b;
    HBITMAP bitmap=CreateCompatibleBitmap(target,width,height);
    if(!bitmap) {DeleteDC(mem);return b;}
    HGDIOBJ old=SelectObject(mem,bitmap);
    if(!old||old==HGDI_ERROR) {DeleteObject(bitmap);DeleteDC(mem);return b;}
    b.dc=mem;b.bitmap=bitmap;b.old=old;
    return b;
}
static inline void shelf_end_buffer(ShelfPaint *b) {
    if(b->dc==b->target) return;
    BitBlt(b->target,0,0,b->width,b->height,b->dc,0,0,SRCCOPY);
    SelectObject(b->dc,b->old);DeleteObject(b->bitmap);DeleteDC(b->dc);
}
#endif
