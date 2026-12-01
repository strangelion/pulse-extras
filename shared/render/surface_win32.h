/* Reusable owner-thread Win32 CPU/GPU surface presenter. One cache per
 * HWND, owned by caller; call pulse_surface_cache_destroy at NCDESTROY.
 * No dependency on Smart Shelf profile, layout, action or input types. */
#ifndef PULSE_RENDER_SURFACE_WIN32_H
#define PULSE_RENDER_SURFACE_WIN32_H
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include "policy.h"
#include "motion.h"
#include "window_win32.h"
#include "backdrop_win32.h"
#include "gpu_win32.h"
/* Owner-thread HWND-local cache. No C/Zig ABI changes or process-wide
 * state. CPU surfaces use 32-bit DIBs for a deterministic byte budget.
 * Capacity grows in small buckets; a failed allocation leaves direct
 * painting available. The cache is removed at WM_NCDESTROY. */
#define PULSE_SURFACE_CACHE_PROP L"PulseExtras.Render.PaintCache.v1"
typedef struct {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    uint32_t *pixels;
    int width,height;
} PulseSurfaceBitmap;
typedef struct {
    PulseSurfaceBitmap color,alpha;
    HFONT font;
    int font_height;
    uint32_t busy,retired;
    int alpha_width,alpha_height,alpha_valid;
    int gpu_disabled;
    PulseRenderStats stats;
    PulseFrameBudget cpu_budget;
    uint32_t cpu_quality_seen;
    PulseD2D d2d;
    ShelfGpu *gpu;
    PulseGpuPool *peer_pool; /* retained until first GPU creation or destruction */
    LARGE_INTEGER gpu_started;
    uint64_t gpu_alloc_before,gpu_reuse_before,gpu_surface_before;
} PulseSurfaceCache;
typedef struct {
    HDC target,dc;
    int width,height,scale;
    PulseSurfaceCache *cache;
    int saved,skip,allocated;
    LARGE_INTEGER started;
} PulseSurfacePaint;
static inline void pulse_surface_bitmap_dispose(PulseSurfaceBitmap *b) {
    if(b->dc&&b->old)SelectObject(b->dc,b->old);
    if(b->dc)DeleteDC(b->dc);
    if(b->bitmap)DeleteObject(b->bitmap);
    *b=(PulseSurfaceBitmap){0};
}
static inline void pulse_surface_cache_reset(PulseSurfaceCache *c) {
    GdiFlush();
    /* Release any DC target referencing the old bitmap before resize. */
    pulse_d2d_release_target(&c->d2d);
    c->alpha_valid=0;
    pulse_surface_bitmap_dispose(&c->color);pulse_surface_bitmap_dispose(&c->alpha);
    if(c->font)DeleteObject(c->font);
    c->font=NULL;c->font_height=0;
    pulse_render_note_bytes(&c->stats,0);
}
static inline void pulse_surface_cache_free(PulseSurfaceCache *c) {
    if(c->gpu)shelf_gpu_release(c->gpu);
    pulse_gpu_pool_release(c->peer_pool);
    pulse_surface_cache_reset(c);pulse_d2d_dispose(&c->d2d);HeapFree(GetProcessHeap(),0,c);
}
static inline void pulse_surface_cache_destroy(HWND w) {
    PulseSurfaceCache *c=(PulseSurfaceCache *)RemovePropW(w,PULSE_SURFACE_CACHE_PROP);
    if(c){
        /* UpdateLayeredWindow can synchronously deliver window messages.
         * A nested destroy must not free the active paint's selected DIB. */
        if(c->busy)c->retired=1;
        else pulse_surface_cache_free(c);
    }
}
static inline int pulse_surface_bitmap_allocate(PulseSurfaceBitmap *b,HDC target,int width,int height) {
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
    *b=(PulseSurfaceBitmap){dc,bitmap,old,pixels,width,height};
    return 1;
}
static inline int pulse_surface_cache_fits(int w,int h,int scale) {
    return w>0&&h>0&&pulse_render_bitmap_fits((uint32_t)w,(uint32_t)h,(uint32_t)scale);
}
static inline PulseSurfaceCache *pulse_surface_cache_get(HWND w) {
    PulseSurfaceCache *c=(PulseSurfaceCache *)GetPropW(w,PULSE_SURFACE_CACHE_PROP);
    if(c)return c;
    c=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*c));
    if(!c)return NULL;
    if(!SetPropW(w,PULSE_SURFACE_CACHE_PROP,c)){HeapFree(GetProcessHeap(),0,c);return NULL;}
    return c;
}
/* Link two owner-thread HWNDs before the new window's first paint.
 * Both caches independently own their references; closing the peer
 * cannot invalidate a live renderer. No raw HWND lookup after binding. */
static inline int pulse_surface_share_device(HWND w,HWND peer){
    if(w==peer||!IsWindow(w)||!IsWindow(peer)||
       GetWindowThreadProcessId(w,NULL)!=GetCurrentThreadId()||
       GetWindowThreadProcessId(peer,NULL)!=GetCurrentThreadId())return 0;
    PulseSurfaceCache *source=(PulseSurfaceCache *)GetPropW(peer,PULSE_SURFACE_CACHE_PROP);
    if(!source||source->retired||!source->gpu||source->gpu->presenter.failed)return 0;
    PulseSurfaceCache *dest=pulse_surface_cache_get(w);
    if(!dest||dest->busy||dest->retired||dest->gpu||dest->peer_pool)return 0;
    dest->peer_pool=pulse_gpu_pool_retain(source->gpu->pool);
    return dest->peer_pool!=NULL;
}
/* Returns 1 with a borrowed cache on success, 0 for ordinary CPU paint,
 * -1 for reentrant/retired paint. No style switch while GPU is attached. */
static inline int pulse_surface_begin_gpu_optics(HWND w,int width,int height,int roundness,BYTE alpha,
                                  int font_height,uint32_t quality,PulseLensOptions optics,PulseSurfaceCache **out) {
    *out=NULL;
    LONG_PTR style=GetWindowLongPtrW(w,GWL_EXSTYLE);
    if((!(style&WS_EX_NOREDIRECTIONBITMAP)&&!pulse_backdrop_active(w))||(style&WS_EX_LAYERED))return 0;
    PulseSurfaceCache *c=pulse_surface_cache_get(w);
    if(!c)return 0;
    if(c->busy)return -1;
    if(c->gpu_disabled)return 0;
    PulseGpuPool *pool=c->gpu?c->gpu->pool:c->peer_pool;
    if(pool&&pool->active){
        pulse_render_inc(&c->stats.skipped);InvalidateRect(w,NULL,FALSE);return -1;
    }
    c->busy=1;
    c->gpu_started.QuadPart=0;QueryPerformanceCounter(&c->gpu_started);
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    if(!high&&!GetSystemMetrics(SM_REMOTESESSION)&&width>0&&height>0&&
       width<=2048&&height<=2048&&(uint64_t)width*height<=1048576u){
        if(!c->gpu){
            c->gpu=pulse_gpu_create(w,c->peer_pool);
            pulse_gpu_pool_release(c->peer_pool);c->peer_pool=NULL;
        }
        if(c->gpu&&!c->gpu->interval_ms)c->gpu->interval_ms=pulse_window_frame_interval(w);
        if(c->gpu){c->gpu_alloc_before=c->gpu->texture_allocations;c->gpu_reuse_before=c->gpu->texture_reuses;c->gpu_surface_before=c->gpu->surface_allocations;}
        if(c->gpu&&!c->retired&&pulse_gpu_begin_optics(c->gpu,width,height,roundness,alpha,font_height,quality,optics)){
            *out=c;return 1;
        }
    }
    c->gpu_disabled=1;
    pulse_gpu_pool_release(c->peer_pool);c->peer_pool=NULL;
    if(c->gpu){shelf_gpu_release(c->gpu);c->gpu=NULL;}
    c->busy=0;
    if(c->retired){pulse_surface_cache_free(c);return -1;}
    return 0;
}
static inline int pulse_surface_begin_gpu(HWND w,int width,int height,int roundness,BYTE alpha,
                                  int font_height,uint32_t quality,PulseSurfaceCache **out){
    return pulse_surface_begin_gpu_optics(w,width,height,roundness,alpha,font_height,quality,pulse_render_lens_default(),out);
}
static inline int pulse_surface_end_gpu(PulseSurfaceCache *c,int width,int height) {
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
        pulse_gpu_note_frame(c->gpu,us,c->gpu_alloc_before==c->gpu->texture_allocations&&
            c->gpu_reuse_before==c->gpu->texture_reuses&&c->gpu_surface_before==c->gpu->surface_allocations);
    }
    if(!ok||c->retired){c->gpu_disabled=1;shelf_gpu_release(c->gpu);c->gpu=NULL;pulse_render_note_bytes(&c->stats,0);}
    c->busy=0;
    if(c->retired){pulse_surface_cache_free(c);return -1;}
    return ok;
}
/* A hidden layered replacement is created before retiring the old
 * DirectComposition HWND; never change its redirection mode in place. */
static inline HWND pulse_surface_create_cpu_replacement(HWND old,const WCHAR *title) {
    RECT bounds={0};
    if(!IsWindow(old)||!GetWindowRect(old,&bounds)||
       bounds.right<=bounds.left||bounds.bottom<=bounds.top)return NULL;
    return CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,L"STATIC",title,
        WS_POPUP,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
        NULL,NULL,NULL,NULL);
}
static inline PulseSurfacePaint pulse_surface_begin_buffer_motion(HWND w,HDC target,int width,int height,uint32_t quality,int animating) {
    PulseSurfacePaint b={.target=target,.dc=target,.width=width,.height=height,.scale=1};
    if(width<=0||height<=0||width>4096||height>4096||!pulse_surface_cache_fits(width,height,1))return b;
    PulseSurfaceCache *c=pulse_surface_cache_get(w);
    if(!c)return b;
    if(c->busy){pulse_render_inc(&c->stats.skipped);b.skip=1;return b;}
    if(c->cpu_quality_seen!=quality+1u){
        c->cpu_quality_seen=quality+1u;
        pulse_render_budget_reset(&c->cpu_budget);
    }
    int scale=(int)pulse_render_cpu_samples_motion((uint32_t)width,(uint32_t)height,quality,GetDpiForWindow(w),c->cpu_budget,animating);
    if(!scale)return b;
    int cw=(width+63)&~63,ch=(height+63)&~63;
    if(!pulse_surface_cache_fits(cw,ch,scale)){cw=width;ch=height;}
    if(c->color.width<cw*scale||c->color.height<ch*scale||
       c->alpha.width<cw||c->alpha.height<ch||
       c->color.width!=c->alpha.width*scale||
       c->color.height!=c->alpha.height*scale||
       (uint64_t)c->alpha.width*(uint64_t)c->alpha.height>(uint64_t)cw*(uint64_t)ch*4u){
        pulse_surface_cache_reset(c);
        if(!pulse_surface_bitmap_allocate(&c->color,target,cw*scale,ch*scale)||
           !pulse_surface_bitmap_allocate(&c->alpha,target,cw,ch)){
            pulse_render_inc(&c->stats.allocation_failures);
            pulse_surface_cache_reset(c);return b;
        }
        b.allocated=1;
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
static inline PulseSurfacePaint pulse_surface_begin_buffer_quality(HWND w,HDC target,int width,int height,uint32_t quality) {
    return pulse_surface_begin_buffer_motion(w,target,width,height,quality,0);
}
static inline PulseSurfacePaint pulse_surface_begin_buffer(HWND w,HDC target,int width,int height) {
    return pulse_surface_begin_buffer_motion(w,target,width,height,0,0);
}
static inline HFONT pulse_surface_paint_font(PulseSurfacePaint *b,HWND w,int dip) {
    if(!b->cache)return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    PulseSurfaceCache *c=b->cache;int height=pulse_window_dpi_scale(w,dip)*b->scale;
    if(!c->font||c->font_height!=height){
        HFONT fresh=pulse_window_font_scaled(w,dip,b->scale);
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
static inline float pulse_surface_edge_left(int width,int height,float radius,float y) {
    float cy=y<radius?radius:y>height-radius?(float)height-radius:y;
    float dy=y-cy;
    return radius-sqrtf(fmaxf(0.0f,radius*radius-dy*dy))+(width<2*radius?((float)width-2*radius)*.5f:0.0f);
}
static inline void pulse_surface_apply_mask_stride(uint32_t *pixels,int width,int height,int stride,float radius) {
    if(!pixels||width<=0||height<=0||stride<width||!isfinite(radius))return;
    radius=fminf(fmaxf(radius,0.0f),(float)(width<height?width:height)*.5f);
    for(int y=0;y<height;y++){
        uint32_t *row=pixels+(size_t)y*(size_t)stride;
        /* Entire scanline is opaque outside the rounded corners. */
        if((float)y>=radius&&(float)(y+1)<=(float)height-radius){
            for(int x=0;x<width;x++)row[x]|=0xff000000u;
            continue;
        }
        float edge[4],small=(float)width,large=0;
        for(int j=0;j<4;j++){
            edge[j]=pulse_surface_edge_left(width,height,radius,(float)y+((float)j+.5f)*.25f);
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
            for(int j=0;j<4;j++)coverage+=pulse_motion_unit((float)d+1.0f-edge[j]);
            uint32_t a=(uint32_t)(coverage*63.75f+.5f);
            if(!a){row[x]=0;continue;}
            if(a>=255u){row[x]|=0xff000000u;continue;}
            uint32_t v=row[x];
            uint32_t rt=((v>>16)&255u)*a+128u,gt=((v>>8)&255u)*a+128u,bt=(v&255u)*a+128u;
            uint32_t red=(rt+(rt>>8))>>8,green=(gt+(gt>>8))>>8,blue=(bt+(bt>>8))>>8;
            row[x]=(a<<24)|(red<<16)|(green<<8)|blue;
        }
    }
}
static inline void pulse_surface_apply_mask(uint32_t *pixels,int width,int height,float radius) {
    pulse_surface_apply_mask_stride(pixels,width,height,width,radius);
}
static inline int pulse_surface_layered_present(PulseSurfacePaint *b,HWND w,int roundness,BYTE alpha) {
    if(!b->cache||b->cache->retired)return 0;
    b->cache->alpha_valid=0;
    PulseSurfaceBitmap *out=&b->cache->alpha;
    HDC dc=out->dc;
    if(b->scale==1){
        if(!BitBlt(dc,0,0,b->width,b->height,b->dc,0,0,SRCCOPY))return 0;
    }else{
        SetStretchBltMode(dc,HALFTONE);SetBrushOrgEx(dc,0,0,NULL);
        if(!StretchBlt(dc,0,0,b->width,b->height,b->dc,0,0,b->width*b->scale,b->height*b->scale,SRCCOPY))return 0;
    }
    if(!GdiFlush())return 0;
    float radius=fminf((float)roundness*.5f,(float)(b->height<b->width?b->height:b->width)*.5f);
    pulse_surface_apply_mask_stride(out->pixels,b->width,b->height,out->width,radius);
    SIZE size={b->width,b->height};POINT origin={0,0};
    BLENDFUNCTION blend={AC_SRC_OVER,0,alpha,AC_SRC_ALPHA};
    int ok=UpdateLayeredWindow(w,NULL,NULL,&size,dc,&origin,0,&blend,ULW_ALPHA)!=0;
    if(ok&&!b->cache->retired){
        b->cache->alpha_width=b->width;b->cache->alpha_height=b->height;b->cache->alpha_valid=1;
    }
    return ok;
}
/* For frozen scene opacity-only presentation. If paint is pending, the
 * cached image may be stale; use the ordinary WM_PAINT path instead. */
static inline int pulse_surface_represent_alpha(HWND w,int width,int height,BYTE alpha) {
    PulseSurfaceCache *c=(PulseSurfaceCache *)GetPropW(w,PULSE_SURFACE_CACHE_PROP);
    if(!c||c->busy||c->retired||!c->alpha_valid||
       c->alpha_width!=width||c->alpha_height!=height||GetUpdateRect(w,NULL,FALSE))return 0;
    c->busy=1;
    SIZE size={width,height};POINT origin={0,0};BLENDFUNCTION blend={AC_SRC_OVER,0,alpha,AC_SRC_ALPHA};
    int ok=UpdateLayeredWindow(w,NULL,NULL,&size,c->alpha.dc,&origin,0,&blend,ULW_ALPHA)!=0;
    if(ok)pulse_render_inc(&c->stats.alpha_reused);
    c->busy=0;
    if(c->retired){pulse_surface_cache_free(c);return 1;}
    if(!ok)c->alpha_valid=0;
    return ok;
}
static inline void pulse_surface_release_buffer(PulseSurfacePaint *b) {
    if(!b->cache)return;
    PulseSurfaceCache *c=b->cache;
    LARGE_INTEGER end={0},freq={0};
    uint64_t us=0;
    if(b->started.QuadPart>0&&QueryPerformanceCounter(&end)&&QueryPerformanceFrequency(&freq)&&freq.QuadPart>0&&end.QuadPart>=b->started.QuadPart){
        double elapsed=(double)(end.QuadPart-b->started.QuadPart)*1000000.0/(double)freq.QuadPart;
        if(elapsed<1000000000000.0)us=(uint64_t)elapsed;
    }
    pulse_render_note_time(&c->stats,us);
    if(!b->allocated&&us)pulse_render_budget_note(&c->cpu_budget,us,16u);
    RestoreDC(b->dc,b->saved);c->busy=0;b->cache=NULL;b->dc=b->target;
    if(c->retired)pulse_surface_cache_free(c);
}
static inline void pulse_surface_end_buffer(PulseSurfacePaint *b) {
    if(b->dc==b->target) return;
    if(b->scale>1){
        int old_mode=SetStretchBltMode(b->target,HALFTONE);POINT previous={0};
        SetBrushOrgEx(b->target,0,0,&previous);
        StretchBlt(b->target,0,0,b->width,b->height,b->dc,0,0,b->width*b->scale,b->height*b->scale,SRCCOPY);
        SetBrushOrgEx(b->target,previous.x,previous.y,NULL);
        if(old_mode)SetStretchBltMode(b->target,old_mode);
    }else BitBlt(b->target,0,0,b->width,b->height,b->dc,0,0,SRCCOPY);
    pulse_surface_release_buffer(b);
}
/* Do not mix ULW and SetLayeredWindowAttributes. On presentation failure,
 * remain in legacy mode for this HWND; retry only when a new HWND opens. */
static inline void pulse_surface_present(PulseSurfacePaint *b,HWND w,int roundness,int circle,BYTE alpha,uint32_t *mode) {
    if(b->skip)return;
    int presented=*mode!=2&&pulse_surface_layered_present(b,w,roundness,alpha);
    if((b->cache&&b->cache->retired)||!IsWindow(w)){pulse_surface_release_buffer(b);return;}
    if(presented){
        if(b->cache)pulse_render_inc(&b->cache->stats.presented);
        if(*mode!=1)SetWindowRgn(w,NULL,FALSE);
        if(!b->cache||!b->cache->retired)*mode=1;
        pulse_surface_release_buffer(b);return;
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
    pulse_surface_end_buffer(b);
}
#endif
