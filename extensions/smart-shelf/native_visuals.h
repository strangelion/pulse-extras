/* Shared native presentation helpers. Original implementation: finite,
 * reversible cubic motion, bounded temporary GDI buffers, no idle loop. */
#ifndef PULSE_SHELF_NATIVE_VISUALS_H
#define PULSE_SHELF_NATIVE_VISUALS_H
#include <windows.h>
#include <stdint.h>

typedef struct {
    uint64_t start_ms;
    float from,current,target;
    uint32_t active;
} ShelfTrack;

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
}
static inline int shelf_advance(ShelfTrack *t,uint64_t now,uint32_t duration) {
    if(!t->active) return 0;
    uint64_t elapsed=now>=t->start_ms?now-t->start_ms:0;
    if(!duration||elapsed>=duration) {shelf_snap(t,t->target);return 1;}
    float p=(float)elapsed/(float)duration, inv=1.0f-p;
    float eased=1.0f-inv*inv*inv;
    t->current=t->from+(t->target-t->from)*eased;
    return 1;
}
/* Bounded visual-only spring: no overshoot in the authoritative geometry.
 * A damped bump affects decorative glow/corner radius, not hit targets. */
static inline float shelf_spring_glow(float p) {
    p=shelf_unit(p);
    return 4.0f*p*(1.0f-p);
}
static inline void shelf_retarget(ShelfTrack *t,float target,uint64_t now,uint32_t duration,int enabled) {
    (void)shelf_advance(t,now,duration);
    if(!enabled||t->current==target) {shelf_snap(t,target);return;}
    t->from=t->current;t->target=target;t->start_ms=now;t->active=1;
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
