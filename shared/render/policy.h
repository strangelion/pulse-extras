/* Portable, renderer-independent admission and budget policy.
 * Loader presence is diagnostic only; selection requires a tested ready backend. */
#ifndef PULSE_RENDER_POLICY_H
#define PULSE_RENDER_POLICY_H
#include <stdint.h>
#define PULSE_RENDER_BITMAP_BUDGET (20u*1024u*1024u)
#define PULSE_RENDER_MAX_DIMENSION 4096u
/* Cap CPU-rendered animations at 100 Hz; WM_TIMER cannot promise vsync. */
static inline uint32_t pulse_render_interval(uint32_t hz) {
    if(hz<30||hz>1000)return 16;
    uint32_t ms=1000u/hz;
    return ms<10?10:ms>33?33:ms;
}
typedef enum {
    PULSE_RENDER_GDI=0,PULSE_RENDER_D2D=1,PULSE_RENDER_DCOMP=2,PULSE_RENDER_VULKAN=3
} PulseRenderBackend;
enum {
    PULSE_RENDER_READY_D2D=1u,
    PULSE_RENDER_READY_DCOMP=2u,
    PULSE_RENDER_READY_VULKAN=4u,
    PULSE_RENDER_READY_VK_INTEROP=8u
};
typedef struct {
    uint32_t ready;
    uint32_t advanced_effects;
    uint32_t high_contrast;
    uint32_t remote_session;
    uint32_t transparent;
} PulseRenderRequest;
static inline PulseRenderBackend pulse_render_select(PulseRenderRequest r) {
    if(r.high_contrast||r.remote_session)return PULSE_RENDER_GDI;
    if(r.advanced_effects&&(r.ready&PULSE_RENDER_READY_VULKAN)&&
       (!r.transparent||(r.ready&PULSE_RENDER_READY_VK_INTEROP)))return PULSE_RENDER_VULKAN;
    if(r.transparent&&(r.ready&PULSE_RENDER_READY_DCOMP))return PULSE_RENDER_DCOMP;
    if(!r.transparent&&(r.ready&PULSE_RENDER_READY_D2D))return PULSE_RENDER_D2D;
    return PULSE_RENDER_GDI;
}
static inline int pulse_render_bitmap_fits(uint32_t w,uint32_t h,uint32_t scale) {
    if(!w||!h||w>PULSE_RENDER_MAX_DIMENSION||h>PULSE_RENDER_MAX_DIMENSION||
       (scale<1||scale>3))return 0;
    return (uint64_t)w*h*4u*(scale*scale+1u)<=PULSE_RENDER_BITMAP_BUDGET;
}
/* Bound both GPU texture and composition surface to one capacity bucket.
 * Keep moderately oversized capacity during animation; shrink at >4x.
 * The logical pixel count is at most 1 Mi pixels, including padding. */
#define PULSE_RENDER_GPU_PIXELS 1048576u
typedef struct {uint32_t width,height;} PulseRenderCapacity;
static inline PulseRenderCapacity pulse_render_gpu_capacity(uint32_t w,uint32_t h,uint32_t previous_w,uint32_t previous_h) {
    PulseRenderCapacity none={0,0};
    if(!w||!h||w>2048||h>2048||(uint64_t)w*h>PULSE_RENDER_GPU_PIXELS)return none;
    uint32_t cw=(w+63u)&~63u,ch=(h+63u)&~63u;
    if((uint64_t)cw*ch>PULSE_RENDER_GPU_PIXELS){cw=w;ch=h;}
    if(previous_w>=cw&&previous_h>=ch&&previous_w<=2048&&previous_h<=2048&&
       (uint64_t)previous_w*previous_h<=PULSE_RENDER_GPU_PIXELS&&
       (uint64_t)previous_w*previous_h<=(uint64_t)cw*ch*4u)
        return (PulseRenderCapacity){previous_w,previous_h};
    return (PulseRenderCapacity){cw,ch};
}
/* Quality IDs: auto, economy, standard, high, ultra. CPU and GPU use
 * different sample counts; choose the largest admitted sample count. */
static inline uint32_t pulse_render_cpu_samples(uint32_t w,uint32_t h,uint32_t quality) {
    uint32_t q=quality==4?3:quality==1||quality==2?1:2;
    while(q>1&&!pulse_render_bitmap_fits(w,h,q))--q;
    return pulse_render_bitmap_fits(w,h,q)?q:0;
}
static inline uint32_t pulse_render_gpu_samples(uint32_t w,uint32_t h,uint32_t quality,int mip_supported) {
    if(!w||!h||w>2048||h>2048)return 0;
    uint32_t q=mip_supported?(quality==4?4:quality==3?2:1):1;
    while(q>1&&(w*q>2048||h*q>2048||(uint64_t)w*h*q*q>PULSE_RENDER_GPU_PIXELS))q/=2;
    return (uint64_t)w*h<=PULSE_RENDER_GPU_PIXELS?q:0;
}
/* Desktop-space integer rectangles; negative monitor origins are valid.
 * The optical margin is clipped to the actual display, not padded with
 * invented desktop pixels. Use int64 intermediate bounds. */
typedef struct {int32_t left,top,right,bottom;} PulseRenderRect;
static inline int pulse_render_contains(PulseRenderRect a,PulseRenderRect b) {
    return a.left<=b.left&&a.top<=b.top&&a.right>=b.right&&a.bottom>=b.bottom&&
        b.right>b.left&&b.bottom>b.top;
}
static inline PulseRenderRect pulse_render_crop(PulseRenderRect display,PulseRenderRect window,uint32_t margin) {
    if(!pulse_render_contains(display,window))return (PulseRenderRect){0};
    int64_t l=(int64_t)window.left-margin,t=(int64_t)window.top-margin;
    int64_t r=(int64_t)window.right+margin,b=(int64_t)window.bottom+margin;
    return (PulseRenderRect){l<display.left?display.left:(int32_t)l,t<display.top?display.top:(int32_t)t,
        r>display.right?display.right:(int32_t)r,b>display.bottom?display.bottom:(int32_t)b};
}
/* Reversible smoothstep with monotonic time; no frame-dependent lerp. */
static inline float pulse_render_transition(uint64_t now,uint64_t start,uint32_t ms) {
    if(!ms)return 1.0f;
    if(now<=start)return 0.0f;
    if(now-start>=ms)return 1.0f;
    float p=(float)(now-start)/(float)ms;
    return p*p*(3.0f-2.0f*p);
}
/* Shared device logical budget, not driver allocation accounting.
 * Reserve two bounded lens textures when desktop sampling is admitted. */
#define PULSE_GPU_POOL_BUDGET (64u*1024u*1024u)
#define PULSE_GPU_LENS_RESERVE (8u*1024u*1024u)
static inline uint32_t pulse_render_gpu_backing(uint32_t w,uint32_t h,uint32_t q,int lens) {
    if(!w||!h||w>2048||h>2048||(uint64_t)w*h>PULSE_RENDER_GPU_PIXELS||
       (q!=1&&q!=2&&q!=4)||w%q||h%q)return 0;
    uint32_t source=w*h*4u;
    return source+source/(q*q)+(q>1?source+source/4u+(q==4?source/16u:0):0)+(lens?PULSE_GPU_LENS_RESERVE:0);
}
static inline int pulse_render_pool_fits(uint32_t used,uint32_t old,uint32_t next,uint32_t limit) {
    return next&&old<=used&&(uint64_t)used-old+next<=limit;
}
/* CPU submission time is a pressure proxy, not GPU completion or vsync.
 * A user quality setting is a ceiling. Sustained overload reduces it;
 * sustained headroom restores it. Ignore cold allocations in callers. */
typedef struct {
    uint32_t cap,over,under,average_us;
} PulseFrameBudget;
static inline void pulse_render_budget_reset(PulseFrameBudget *b){
    *b=(PulseFrameBudget){.cap=4};
}
static inline void pulse_render_budget_note(PulseFrameBudget *b,uint64_t us,uint32_t interval_ms){
    if(!b->cap)pulse_render_budget_reset(b);
    if(!us||interval_ms<10||interval_ms>33)return;
    if(us>1000000u)us=1000000u;
    uint32_t sample=(uint32_t)us;
    b->average_us=b->average_us?(b->average_us*7u+sample+4u)/8u:sample;
    uint32_t budget=interval_ms*1000u;
    if(b->average_us>budget*8u/10u){
        b->under=0;
        if(b->over<8)++b->over;
        if(b->over==8&&b->cap>1){b->cap/=2;b->over=0;}
    }else if(b->average_us<budget/2u){
        b->over=0;
        if(b->under<120)++b->under;
        if(b->under==120&&b->cap<4){b->cap*=2;b->under=0;}
    }else b->over=b->under=0;
}
static inline uint32_t pulse_render_budget_samples(PulseFrameBudget b,uint32_t requested){
    return b.cap&&b.cap<requested?b.cap:requested;
}
#define PULSE_GPU_IDLE_BUDGET (8u*1024u*1024u)
#define PULSE_GPU_IDLE_SLOTS 4u
#define PULSE_GPU_IDLE_MS 1500u
static inline int pulse_render_idle_fits(uint32_t active,uint32_t idle,uint32_t next){
    return next&&((uint64_t)idle+next<=PULSE_GPU_IDLE_BUDGET)&&
        ((uint64_t)active+idle+next<=PULSE_GPU_POOL_BUDGET);
}
/* Backend-neutral appearance and placement contract. Palette values use
 * 0xRRGGBB, not COLORREF. Coordinates use 0..1000 normalized travel.
 * A material describes appearance, not access to the desktop backdrop. */
typedef enum {
    PULSE_MATERIAL_CLASSIC=0,PULSE_MATERIAL_MINIMAL=1,PULSE_MATERIAL_OUTLINE=2,
    PULSE_MATERIAL_GRADIENT=3,PULSE_MATERIAL_GLASS=4,PULSE_MATERIAL_ACRYLIC=5,
    PULSE_MATERIAL_SYSTEM_ACRYLIC=6,PULSE_MATERIAL_SYSTEM_GLASS=7,PULSE_MATERIAL_LIQUID=8
} PulseMaterial;
typedef struct {uint32_t base,accent,ink;} PulsePalette;
static inline PulsePalette pulse_render_palette(uint32_t palette,uint32_t inherited) {
    static const PulsePalette colors[]={
        {0x1c232d,0x5c8cba,0xf0f4fa},{0x202126,0x9199a8,0xf5f5f5},
        {0x172d49,0x5dbeff,0xeef7ff},{0x231d36,0x8471d2,0xf0f4fa},
        {0x182d2b,0x33a689,0xeafcf6},{0x402333,0xf18eb2,0xffeff6},
        {0x3d2b1b,0xe8ae58,0xfff4df},{0xf2eee6,0x416eaa,0x252a32}};
    if(!palette)palette=inherited==1?3:inherited==2?4:0;
    return colors[palette<=7?palette:0];
}
static inline uint32_t pulse_render_travel(uint32_t available,uint32_t fraction) {
    if(fraction>1000)fraction=1000;
    return (uint32_t)(((uint64_t)available*fraction+500u)/1000u);
}
static inline uint32_t pulse_render_fraction(uint32_t offset,uint32_t available) {
    if(!available)return 0;
    if(offset>=available)return 1000;
    return (uint32_t)(((uint64_t)offset*1000u+available/2u)/available);
}
static inline uint32_t pulse_render_scale(uint32_t percent) {
    return percent>=75&&percent<=150?percent:100;
}
static inline uint32_t pulse_render_radius(uint32_t radius,uint32_t w,uint32_t h) {
    uint32_t limit=(w<h?w:h)/2u;
    return radius<limit?radius:limit;
}
/* Monotonic, bounded per-surface telemetry. No logging or frame allocation. */
typedef struct {
    uint64_t frames,presented,fallback,skipped,allocations,allocation_failures;
    uint64_t total_us,max_us,alpha_reused;
    uint32_t bytes,peak_bytes;
} PulseRenderStats;
static inline void pulse_render_inc(uint64_t *v) {if(*v<UINT64_MAX)++*v;}
static inline void pulse_render_note_time(PulseRenderStats *s,uint64_t us) {
    pulse_render_inc(&s->frames);
    s->total_us=us>UINT64_MAX-s->total_us?UINT64_MAX:s->total_us+us;
    if(us>s->max_us)s->max_us=us;
}
static inline void pulse_render_note_bytes(PulseRenderStats *s,uint32_t bytes) {
    s->bytes=bytes;if(bytes>s->peak_bytes)s->peak_bytes=bytes;
}
#endif
