/* Shared native presentation helpers. Original implementation: finite,
 * reversible analytic damped spring and cubic motion, bounded GDI buffers. */
#ifndef PULSE_SHELF_NATIVE_VISUALS_H
#define PULSE_SHELF_NATIVE_VISUALS_H
#include <windows.h>
#include <stdint.h>
#include <math.h>
#include <stddef.h>
#include "../../shared/render/policy.h"
#include "../../shared/render/d2d_win32.h"
#include "../../shared/render/gpu_win32.h"
#include "../../shared/render/window_win32.h"
#include "../../shared/render/backdrop_win32.h"

typedef struct {
    uint64_t start_ms;
    float from,current,target;
    uint32_t active;
    float velocity,initial_velocity; /* progress per millisecond */
    uint32_t spring,duration_ms;
} ShelfTrack;
_Static_assert(sizeof(ShelfTrack)==40 && offsetof(ShelfTrack,velocity)==24,"motion ABI");

typedef struct { uint32_t motion,theme,opacity,trigger,icons,hotkey_key,hotkey_mods,effect,confirm,dwell_ms,gesture_dip,island_position,island_monitor,island_x,island_y,island_palette,island_style,island_width,island_height,island_radius,render_quality; } ShelfVisual;
_Static_assert(sizeof(ShelfVisual)==84,"visual ABI");
/* Anchors refer to the monitor work area, not the full monitor. Preserve
 * the chosen anchor during morphs and keep the entire window in bounds. */
static inline POINT shelf_island_anchor(RECT work,int width,int height,int margin,uint32_t anchor) {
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
static inline uint32_t shelf_duration(ShelfVisual v,uint32_t base) {
    return v.motion==2?base*65u/100u:v.motion==3?base*3u/2u:base;
}
static inline int shelf_valid_chord(uint32_t key,uint32_t mods) {
    return mods<=7&&(mods&3)!=0&&(key==VK_SPACE||(key>='A'&&key<='Z')||(key>='0'&&key<='9')||(key>=VK_F1&&key<=VK_F24));
}
static inline float shelf_unit(float x) { return x<0?0:x>1?1:x; }
static inline float shelf_smooth(float p) {
    p=shelf_unit(p);return p*p*(3.0f-2.0f*p);
}
/* A periodic indicator must return to its initial position before restarting,
 * rather than jumping across the island at the end of every cycle. */
static inline float shelf_pulse(float p) {
    float wave=sinf(3.14159265358979323846f*shelf_unit(p));
    return wave*wave;
}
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
    /* Repeated input notifications must not keep resetting the deadline. */
    if(t->active&&t->target==target&&t->spring==(uint32_t)(spring!=0)&&t->duration_ms==duration)return;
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
static inline float shelf_opacity_progress(ShelfVisual v,uint32_t alpha) {
    BYTE full=shelf_alpha(v,1.0f);
    return full?shelf_unit((float)alpha/(float)full):0.0f;
}
static inline float shelf_reveal_offset(float p,float distance) {
    return (1.0f-shelf_smooth(p))*distance;
}
static inline COLORREF shelf_accent(ShelfVisual v) {
    return v.theme==1?RGB(132,113,210):v.theme==2?RGB(51,166,137):RGB(92,140,186);
}
static inline UINT shelf_frame_interval(HWND w) {
    MONITORINFOEXW info={0};info.cbSize=sizeof(info);
    DEVMODEW mode={0};mode.dmSize=sizeof(mode);
    if(GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),(MONITORINFO *)&info)&&
       EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&mode))return pulse_render_interval(mode.dmDisplayFrequency);
    return 16;
}
/* One animation timer per shelf HWND. Do not re-enumerate monitor modes
 * or reset the countdown on repeated hover/drag/status notifications.
 * Properties contain small integer tokens, never borrowed pointers. */
#define SHELF_TIMER_PROP L"PulseExtras.SmartShelf.AnimationTimer.v1"
static inline UINT_PTR shelf_start_animation_timer(HWND w,UINT_PTR id) {
    if((UINT_PTR)GetPropW(w,SHELF_TIMER_PROP)==id)return id;
    UINT_PTR timer=SetTimer(w,id,shelf_frame_interval(w),NULL);
    if(timer)(void)SetPropW(w,SHELF_TIMER_PROP,(HANDLE)id);
    return timer;
}
static inline void shelf_stop_animation_timer(HWND w,UINT_PTR id) {
    RemovePropW(w,SHELF_TIMER_PROP);
    KillTimer(w,id);
}
static inline int shelf_dpi_scale(HWND w,int dip) {
    UINT dpi=GetDpiForWindow(w);
    return MulDiv(dip,(int)(dpi?dpi:96),96);
}
static inline HFONT shelf_font_scaled(HWND w,int dip,int scale) {
    return CreateFontW(-shelf_dpi_scale(w,dip)*scale,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                       DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
}
static inline HFONT shelf_font(HWND w,int dip) {return shelf_font_scaled(w,dip,1);}
static inline COLORREF shelf_blend(COLORREF a,COLORREF b,float factor) {
    float p=shelf_unit(factor);
    return RGB((BYTE)(GetRValue(a)+(GetRValue(b)-GetRValue(a))*p),
               (BYTE)(GetGValue(a)+(GetGValue(b)-GetGValue(a))*p),
               (BYTE)(GetBValue(a)+(GetBValue(b)-GetBValue(a))*p));
}
/* Owner-thread HWND-local cache. No C/Zig ABI changes or process-wide
 * state. Both surfaces use 32-bit DIBs for a deterministic byte budget.
 * Capacity grows in small buckets; a failed allocation leaves direct
 * painting available. The cache is removed at WM_NCDESTROY. */
#define SHELF_CACHE_PROP L"PulseExtras.SmartShelf.PaintCache.v1"
typedef struct {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    uint32_t *pixels;
    int width,height;
} ShelfBitmap;
typedef struct {
    ShelfBitmap color,alpha;
    HFONT font;
    int font_height;
    uint32_t busy,retired;
    int alpha_width,alpha_height,alpha_valid;
    int gpu_disabled;
    PulseRenderStats stats;
    PulseD2D d2d;
    ShelfGpu *gpu;
    LARGE_INTEGER gpu_started;
} ShelfCache;
typedef struct {
    HDC target,dc;
    int width,height,scale;
    ShelfCache *cache;
    int saved,skip;
    LARGE_INTEGER started;
} ShelfPaint;
static inline void shelf_bitmap_dispose(ShelfBitmap *b) {
    if(b->dc&&b->old)SelectObject(b->dc,b->old);
    if(b->dc)DeleteDC(b->dc);
    if(b->bitmap)DeleteObject(b->bitmap);
    *b=(ShelfBitmap){0};
}
static inline void shelf_cache_reset(ShelfCache *c) {
    GdiFlush();
    /* Release any DC target referencing the old bitmap before resize. */
    pulse_d2d_release_target(&c->d2d);
    c->alpha_valid=0;
    shelf_bitmap_dispose(&c->color);shelf_bitmap_dispose(&c->alpha);
    if(c->font)DeleteObject(c->font);
    c->font=NULL;c->font_height=0;
    pulse_render_note_bytes(&c->stats,0);
}
static inline void shelf_cache_free(ShelfCache *c) {
    if(c->gpu)shelf_gpu_release(c->gpu);
    shelf_cache_reset(c);pulse_d2d_dispose(&c->d2d);HeapFree(GetProcessHeap(),0,c);
}
static inline void shelf_cache_destroy(HWND w) {
    ShelfCache *c=(ShelfCache *)RemovePropW(w,SHELF_CACHE_PROP);
    if(c){
        /* UpdateLayeredWindow can synchronously deliver window messages.
         * A nested destroy must not free the active paint's selected DIB. */
        if(c->busy)c->retired=1;
        else shelf_cache_free(c);
    }
}
static inline int shelf_bitmap_allocate(ShelfBitmap *b,HDC target,int width,int height) {
    HDC dc=CreateCompatibleDC(target);if(!dc)return 0;
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof(info.bmiHeader);
    info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    uint32_t *pixels=NULL;
    HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,(void **)&pixels,NULL,0);
    if(!bitmap||!pixels){if(bitmap)DeleteObject(bitmap);DeleteDC(dc);return 0;}
    HGDIOBJ old=SelectObject(dc,bitmap);
    if(!old||old==HGDI_ERROR){DeleteDC(dc);DeleteObject(bitmap);return 0;}
    *b=(ShelfBitmap){dc,bitmap,old,pixels,width,height};
    return 1;
}
static inline int shelf_cache_fits(int w,int h,int scale) {
    return w>0&&h>0&&pulse_render_bitmap_fits((uint32_t)w,(uint32_t)h,(uint32_t)scale);
}
static inline ShelfCache *shelf_cache_get(HWND w) {
    ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);
    if(c)return c;
    c=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*c));
    if(!c)return NULL;
    if(!SetPropW(w,SHELF_CACHE_PROP,c)){HeapFree(GetProcessHeap(),0,c);return NULL;}
    return c;
}
/* Returns 1 with a borrowed cache on success, 0 for ordinary CPU paint,
 * -1 for reentrant/retired paint. No style switch while GPU is attached. */
static inline int shelf_begin_gpu(HWND w,int width,int height,int roundness,BYTE alpha,
                                  int font_height,uint32_t quality,ShelfCache **out) {
    *out=NULL;
    LONG_PTR style=GetWindowLongPtrW(w,GWL_EXSTYLE);
    if((!(style&WS_EX_NOREDIRECTIONBITMAP)&&!pulse_backdrop_active(w))||(style&WS_EX_LAYERED))return 0;
    ShelfCache *c=shelf_cache_get(w);
    if(!c)return 0;
    if(c->busy)return -1;
    if(c->gpu_disabled)return 0;
    c->busy=1;
    c->gpu_started.QuadPart=0;QueryPerformanceCounter(&c->gpu_started);
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    if(!high&&!GetSystemMetrics(SM_REMOTESESSION)&&width>0&&height>0&&
       width<=2048&&height<=2048&&(uint64_t)width*height<=1048576u){
        if(!c->gpu)c->gpu=shelf_gpu_create(w);
        if(c->gpu&&!c->retired&&shelf_gpu_begin(c->gpu,width,height,roundness,alpha,font_height,quality)){
            *out=c;return 1;
        }
    }
    c->gpu_disabled=1;
    if(c->gpu){shelf_gpu_release(c->gpu);c->gpu=NULL;}
    c->busy=0;
    if(c->retired){shelf_cache_free(c);return -1;}
    return 0;
}
static inline int shelf_end_gpu(ShelfCache *c,int width,int height) {
    int ok=!c->retired&&shelf_gpu_present(c->gpu,width,height);
    if(ok){
        pulse_render_inc(&c->stats.presented);
        /* Logical texture + composition backing; excludes driver, mask,
         * layer and atlas allocator overhead. Not total GPU memory. */
        pulse_render_note_bytes(&c->stats,shelf_gpu_logical_bytes(c->gpu));
        LARGE_INTEGER end={0},freq={0};uint64_t us=0;
        if(c->gpu_started.QuadPart>0&&QueryPerformanceCounter(&end)&&QueryPerformanceFrequency(&freq)&&
           freq.QuadPart>0&&end.QuadPart>=c->gpu_started.QuadPart){
            double elapsed=(double)(end.QuadPart-c->gpu_started.QuadPart)*1000000.0/(double)freq.QuadPart;
            if(elapsed<1000000000000.0)us=(uint64_t)elapsed;
        }
        pulse_render_note_time(&c->stats,us);
    }
    if(!ok||c->retired){c->gpu_disabled=1;shelf_gpu_release(c->gpu);c->gpu=NULL;pulse_render_note_bytes(&c->stats,0);}
    c->busy=0;
    if(c->retired){shelf_cache_free(c);return -1;}
    return ok;
}
/* A hidden layered replacement is created before retiring the old
 * DirectComposition HWND; never change its redirection mode in place. */
static inline HWND shelf_create_cpu_replacement(HWND old,const WCHAR *title) {
    RECT bounds={0};
    if(!IsWindow(old)||!GetWindowRect(old,&bounds)||
       bounds.right<=bounds.left||bounds.bottom<=bounds.top)return NULL;
    return CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,L"STATIC",title,
        WS_POPUP,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
        NULL,NULL,NULL,NULL);
}
static inline ShelfPaint shelf_begin_buffer_quality(HWND w,HDC target,int width,int height,uint32_t quality) {
    ShelfPaint b={.target=target,.dc=target,.width=width,.height=height,.scale=1};
    if(width<=0||height<=0||width>4096||height>4096||!shelf_cache_fits(width,height,1))return b;
    int scale=(int)pulse_render_cpu_samples((uint32_t)width,(uint32_t)height,quality);
    int cw=(width+63)&~63,ch=(height+63)&~63;
    if(!shelf_cache_fits(cw,ch,scale)){cw=width;ch=height;}
    ShelfCache *c=shelf_cache_get(w);
    if(!c)return b;
    if(c->busy){pulse_render_inc(&c->stats.skipped);b.skip=1;return b;}
    if(c->color.width<cw*scale||c->color.height<ch*scale||
       c->alpha.width<cw||c->alpha.height<ch||
       c->color.width!=c->alpha.width*scale||
       c->color.height!=c->alpha.height*scale||
       (uint64_t)c->alpha.width*(uint64_t)c->alpha.height>(uint64_t)cw*(uint64_t)ch*4u){
        shelf_cache_reset(c);
        if(!shelf_bitmap_allocate(&c->color,target,cw*scale,ch*scale)||
           !shelf_bitmap_allocate(&c->alpha,target,cw,ch)){
            pulse_render_inc(&c->stats.allocation_failures);
            shelf_cache_reset(c);return b;
        }
        pulse_render_inc(&c->stats.allocations);
        pulse_render_note_bytes(&c->stats,(uint32_t)((uint64_t)cw*ch*4u*(scale*scale+1u)));
    }
    int saved=SaveDC(c->color.dc);
    if(!saved)return b;
    c->busy=1;b.dc=c->color.dc;b.cache=c;b.scale=scale;b.saved=saved;
    QueryPerformanceCounter(&b.started);
    IntersectClipRect(b.dc,0,0,width*scale,height*scale);
    return b;
}
static inline ShelfPaint shelf_begin_buffer(HWND w,HDC target,int width,int height) {
    return shelf_begin_buffer_quality(w,target,width,height,0);
}
static inline HFONT shelf_paint_font(ShelfPaint *b,HWND w,int dip) {
    if(!b->cache)return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    ShelfCache *c=b->cache;int height=shelf_dpi_scale(w,dip)*b->scale;
    if(!c->font||c->font_height!=height){
        HFONT fresh=shelf_font_scaled(w,dip,b->scale);
        if(fresh){
            if(c->font){GdiFlush();DeleteObject(c->font);}
            c->font=fresh;c->font_height=height;
        }
    }
    return c->font?c->font:(HFONT)GetStockObject(DEFAULT_GUI_FONT);
}
/* Per-pixel edge coverage: sample four horizontal subscanlines; premultiply
 * the native-resolution DIB before ULW_ALPHA. The supersampled color buffer
 * and output DIB together stay under 20 MiB, even on high DPI displays. */
static inline float shelf_edge_left(int width,int height,float radius,float y) {
    float cy=y<radius?radius:y>height-radius?(float)height-radius:y;
    float dy=y-cy;
    return radius-sqrtf(fmaxf(0.0f,radius*radius-dy*dy))+(width<2*radius?((float)width-2*radius)*.5f:0.0f);
}
static inline void shelf_apply_mask_stride(uint32_t *pixels,int width,int height,int stride,float radius) {
    for(int y=0;y<height;y++){
        uint32_t *row=pixels+(size_t)y*(size_t)stride;
        /* Entire scanline is opaque outside the rounded corners. */
        if((float)y>=radius&&(float)(y+1)<=(float)height-radius){
            for(int x=0;x<width;x++)row[x]|=0xff000000u;
            continue;
        }
        float edge[4],small=(float)width,large=0;
        for(int j=0;j<4;j++){
            edge[j]=shelf_edge_left(width,height,radius,(float)y+((float)j+.5f)*.25f);
            if(edge[j]<small)small=edge[j];
            if(edge[j]>large)large=edge[j];
        }
        int first=(int)floorf(small),last=(int)ceilf(large);
        /* Most pixels lie in the fully opaque interior. Avoid per-pixel
         * coverage work and branch decisions there. */
        int half=width/2+width%2;
        int left=last<0?0:last>half?half:last;
        int right=width-left;
        for(int x=left;x<right;x++)row[x]|=0xff000000u;
        /* Odd-width narrow masks may have a partially covered center.
         * Visit it once, including the 1 px case. */
        int edge_pixels=left+(right<left?right:left);
        for(int n=0;n<edge_pixels;n++){
            int x=n<left?n:width-1-(n-left);
            int d=x<width-1-x?x:width-1-x;
            if(d<first){row[x]=0;continue;}
            if(d>=last){row[x]|=0xff000000u;continue;}
            float coverage=0;
            for(int j=0;j<4;j++)coverage+=shelf_unit((float)d+1.0f-edge[j]);
            uint32_t a=(uint32_t)(coverage*63.75f+.5f),v=row[x];
            uint32_t red=((v>>16)&255u)*a/255u,green=((v>>8)&255u)*a/255u,blue=(v&255u)*a/255u;
            row[x]=(a<<24)|(red<<16)|(green<<8)|blue;
        }
    }
}
static inline void shelf_apply_mask(uint32_t *pixels,int width,int height,float radius) {
    shelf_apply_mask_stride(pixels,width,height,width,radius);
}
static inline int shelf_layered_present(ShelfPaint *b,HWND w,int roundness,BYTE alpha) {
    if(!b->cache||b->cache->retired)return 0;
    b->cache->alpha_valid=0;
    ShelfBitmap *out=&b->cache->alpha;
    HDC dc=out->dc;
    if(b->scale==1){
        if(!BitBlt(dc,0,0,b->width,b->height,b->dc,0,0,SRCCOPY))return 0;
    }else{
        SetStretchBltMode(dc,HALFTONE);SetBrushOrgEx(dc,0,0,NULL);
        if(!StretchBlt(dc,0,0,b->width,b->height,b->dc,0,0,b->width*b->scale,b->height*b->scale,SRCCOPY))return 0;
    }
    if(!GdiFlush())return 0;
    float radius=fminf((float)roundness*.5f,(float)(b->height<b->width?b->height:b->width)*.5f);
    shelf_apply_mask_stride(out->pixels,b->width,b->height,out->width,radius);
    SIZE size={b->width,b->height};POINT origin={0,0};
    BLENDFUNCTION blend={AC_SRC_OVER,0,alpha,AC_SRC_ALPHA};
    int ok=UpdateLayeredWindow(w,NULL,NULL,&size,dc,&origin,0,&blend,ULW_ALPHA)!=0;
    if(ok&&!b->cache->retired){
        b->cache->alpha_width=b->width;b->cache->alpha_height=b->height;b->cache->alpha_valid=1;
    }
    return ok;
}
/* Only called for a frozen wheel exit scene. If paint is pending, the
 * cached image may be stale; use the ordinary WM_PAINT path instead. */
static inline int shelf_represent_alpha(HWND w,int width,int height,BYTE alpha) {
    ShelfCache *c=(ShelfCache *)GetPropW(w,SHELF_CACHE_PROP);
    if(!c||c->busy||c->retired||!c->alpha_valid||
       c->alpha_width!=width||c->alpha_height!=height||GetUpdateRect(w,NULL,FALSE))return 0;
    c->busy=1;
    SIZE size={width,height};POINT origin={0,0};BLENDFUNCTION blend={AC_SRC_OVER,0,alpha,AC_SRC_ALPHA};
    int ok=UpdateLayeredWindow(w,NULL,NULL,&size,c->alpha.dc,&origin,0,&blend,ULW_ALPHA)!=0;
    if(ok)pulse_render_inc(&c->stats.alpha_reused);
    c->busy=0;
    if(c->retired){shelf_cache_free(c);return 1;}
    if(!ok)c->alpha_valid=0;
    return ok;
}
static inline void shelf_release_buffer(ShelfPaint *b) {
    if(!b->cache)return;
    ShelfCache *c=b->cache;
    LARGE_INTEGER end={0},freq={0};
    uint64_t us=0;
    if(b->started.QuadPart>0&&QueryPerformanceCounter(&end)&&QueryPerformanceFrequency(&freq)&&freq.QuadPart>0&&end.QuadPart>=b->started.QuadPart){
        double elapsed=(double)(end.QuadPart-b->started.QuadPart)*1000000.0/(double)freq.QuadPart;
        if(elapsed<1000000000000.0)us=(uint64_t)elapsed;
    }
    pulse_render_note_time(&c->stats,us);
    RestoreDC(b->dc,b->saved);c->busy=0;b->cache=NULL;b->dc=b->target;
    if(c->retired)shelf_cache_free(c);
}
static inline void shelf_end_buffer(ShelfPaint *b) {
    if(b->dc==b->target) return;
    if(b->scale>1){
        int old_mode=SetStretchBltMode(b->target,HALFTONE);POINT previous={0};
        SetBrushOrgEx(b->target,0,0,&previous);
        StretchBlt(b->target,0,0,b->width,b->height,b->dc,0,0,b->width*b->scale,b->height*b->scale,SRCCOPY);
        SetBrushOrgEx(b->target,previous.x,previous.y,NULL);
        if(old_mode)SetStretchBltMode(b->target,old_mode);
    }else BitBlt(b->target,0,0,b->width,b->height,b->dc,0,0,SRCCOPY);
    shelf_release_buffer(b);
}
/* Do not mix ULW and SetLayeredWindowAttributes. On presentation failure,
 * remain in legacy mode for this HWND; retry only when a new HWND opens. */
static inline void shelf_present(ShelfPaint *b,HWND w,int roundness,int circle,BYTE alpha,uint32_t *mode) {
    if(b->skip)return;
    int presented=*mode!=2&&shelf_layered_present(b,w,roundness,alpha);
    if((b->cache&&b->cache->retired)||!IsWindow(w)){shelf_release_buffer(b);return;}
    if(presented){
        if(b->cache)pulse_render_inc(&b->cache->stats.presented);
        if(*mode!=1)SetWindowRgn(w,NULL,FALSE);
        if(!b->cache||!b->cache->retired)*mode=1;
        shelf_release_buffer(b);return;
    }
    if(b->cache)pulse_render_inc(&b->cache->stats.fallback);
    if(*mode!=2){
        if(*mode==1){
            LONG_PTR style=GetWindowLongPtrW(w,GWL_EXSTYLE);
            SetWindowLongPtrW(w,GWL_EXSTYLE,style&~(LONG_PTR)WS_EX_LAYERED);
            SetWindowLongPtrW(w,GWL_EXSTYLE,style|WS_EX_LAYERED);
        }
        HRGN region=circle?CreateEllipticRgn(0,0,b->width+1,b->height+1):CreateRoundRectRgn(0,0,b->width+1,b->height+1,roundness,roundness);
        if(region&&!SetWindowRgn(w,region,FALSE))DeleteObject(region);
        *mode=2;
    }
    SetLayeredWindowAttributes(w,0,alpha,LWA_ALPHA);
    shelf_end_buffer(b);
}
#endif
