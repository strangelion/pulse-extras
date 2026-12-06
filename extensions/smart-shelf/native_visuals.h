/* Shared native presentation helpers. Original implementation: finite,
 * reversible analytic damped spring and cubic motion, bounded GDI buffers. */
#ifndef PULSE_SHELF_NATIVE_VISUALS_H
#define PULSE_SHELF_NATIVE_VISUALS_H
#include <windows.h>
#include <stdint.h>
#include <math.h>
#include <stddef.h>
#include "../../shared/render/policy.h"
#include "../../shared/render/style_config.h"
#include "../../shared/render/d2d_win32.h"
#include "../../shared/render/gpu_win32.h"
#include "../../shared/render/window_win32.h"
#include "../../shared/render/backdrop_win32.h"
#include "../../shared/render/host_backdrop_win32.h"
#include "../../shared/render/motion.h"
#define shelf_motion_enabled pulse_window_motion_enabled
#define shelf_frame_interval pulse_window_frame_interval
#define shelf_start_animation_timer pulse_window_start_animation_timer
#define shelf_stop_animation_timer pulse_window_stop_animation_timer
#define shelf_now_ms pulse_window_now_ms
#define shelf_dpi_scale pulse_window_dpi_scale
#define shelf_font_scaled pulse_window_font_scaled
#define shelf_font pulse_window_font
#define shelf_island_anchor pulse_window_anchor

typedef PulseMotionTrack ShelfTrack;
#define shelf_unit pulse_motion_unit
#define shelf_smooth pulse_motion_smooth
#define shelf_smoother pulse_motion_smoother
#define shelf_pulse pulse_motion_pulse
#define shelf_snap pulse_motion_snap
#define shelf_advance pulse_motion_advance
#define shelf_spring_glow pulse_motion_spring_glow
#define shelf_retarget_mode pulse_motion_retarget_mode
#define shelf_retarget pulse_motion_retarget
typedef struct { uint32_t motion,theme,opacity,trigger,icons,hotkey_key,hotkey_mods,effect,confirm,dwell_ms,gesture_dip,island_position,island_monitor,island_x,island_y,island_palette,island_style,island_width,island_height,island_radius,render_quality,lens_refraction,lens_blur,lens_dispersion,lens_highlight,lens_refresh,widget_clock,widget_media,widget_weather,weather_city,hide_fullscreen,auto_save,hover_expand,widget_timer,auto_hide,render_backend; } ShelfVisual;
_Static_assert(sizeof(ShelfVisual)==144,"visual ABI");
static inline uint32_t shelf_duration(ShelfVisual v,uint32_t base) {
    return v.motion==2?base*65u/100u:v.motion==3?base*3u/2u:base;
}
static inline int shelf_valid_chord(uint32_t key,uint32_t mods) {
    return mods<=7&&(mods&3)!=0&&(key==VK_SPACE||(key>='A'&&key<='Z')||(key>='0'&&key<='9')||(key>=VK_F1&&key<=VK_F24));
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
static inline COLORREF shelf_blend(COLORREF a,COLORREF b,float factor) {
    float p=shelf_unit(factor);
    return RGB((BYTE)(GetRValue(a)+(GetRValue(b)-GetRValue(a))*p),
               (BYTE)(GetGValue(a)+(GetGValue(b)-GetGValue(a))*p),
               (BYTE)(GetBValue(a)+(GetBValue(b)-GetBValue(a))*p));
}
#include "../../shared/render/surface_win32.h"
#define SHELF_CACHE_PROP PULSE_SURFACE_CACHE_PROP
typedef PulseSurfaceBitmap ShelfBitmap;
typedef PulseSurfaceCache ShelfCache;
typedef PulseSurfacePaint ShelfPaint;
#define shelf_bitmap_dispose pulse_surface_bitmap_dispose
#define shelf_cache_reset pulse_surface_cache_reset
#define shelf_cache_free pulse_surface_cache_free
#define shelf_cache_destroy pulse_surface_cache_destroy
#define shelf_bitmap_allocate pulse_surface_bitmap_allocate
#define shelf_cache_fits pulse_surface_cache_fits
#define shelf_cache_get pulse_surface_cache_get
#define shelf_begin_gpu pulse_surface_begin_gpu
#define shelf_end_gpu pulse_surface_end_gpu
#define shelf_create_cpu_replacement pulse_surface_create_cpu_replacement
#define shelf_begin_buffer_motion pulse_surface_begin_buffer_motion
#define shelf_begin_buffer_quality pulse_surface_begin_buffer_quality
#define shelf_begin_buffer pulse_surface_begin_buffer
#define shelf_paint_font pulse_surface_paint_font
#define shelf_edge_left pulse_surface_edge_left
#define shelf_apply_mask_stride pulse_surface_apply_mask_stride
#define shelf_apply_mask pulse_surface_apply_mask
#define shelf_layered_present pulse_surface_layered_present
#define shelf_represent_alpha pulse_surface_represent_alpha
#define shelf_release_buffer pulse_surface_release_buffer
#define shelf_end_buffer pulse_surface_end_buffer
#define shelf_present pulse_surface_present
#endif
