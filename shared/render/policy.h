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
/* Vulkan-first sprite policy is independent of the effect-driven shelf
 * policy above. Ready bits must describe actual sprite presentation and
 * input compatibility, not just a loader, device, or interop probe.
 * A zero-initialized policy prefers Vulkan; CPU is always the last resort.
 * Failed backends remain disabled for this renderer generation. Only an
 * explicit recovery/recreation with retired GPU work may reset the latch.
 * VK_NOT_READY and ordinary backpressure are not backend failures. */
typedef struct {uint32_t failed;} PulseSpriteBackendPolicy;
enum {
    PULSE_SPRITE_READY_VULKAN=1u,
    PULSE_SPRITE_READY_DCOMP=2u
};
static inline PulseRenderBackend pulse_sprite_backend_select(PulseSpriteBackendPolicy p,
    uint32_t ready,int remote_session){
    if(remote_session)return PULSE_RENDER_GDI;
    uint32_t available=ready&~p.failed;
    if(available&PULSE_SPRITE_READY_VULKAN)return PULSE_RENDER_VULKAN;
    if(available&PULSE_SPRITE_READY_DCOMP)return PULSE_RENDER_DCOMP;
    return PULSE_RENDER_GDI;
}
static inline void pulse_sprite_backend_fail(PulseSpriteBackendPolicy *p,PulseRenderBackend backend){
    if(!p)return;
    if(backend==PULSE_RENDER_VULKAN)p->failed|=PULSE_SPRITE_READY_VULKAN;
    else if(backend==PULSE_RENDER_DCOMP)p->failed|=PULSE_SPRITE_READY_DCOMP;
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
/* D3D11 feature-level capability checks: FL 9_x adapters cannot compile
 * vs_4_0/ps_4_0 shaders or issue GPU timestamp disjoint queries. */
static inline int pulse_render_d3d_supports_lens(uint32_t feature_level){
    return feature_level>=0xa000u;
}
static inline int pulse_render_d3d_supports_timing(uint32_t feature_level){
    return feature_level>=0xa000u;
}
/* Portable Vulkan memory/queue ranking (bit values match Vulkan 1.0+ spec).
 * Supports discrete VRAM, UMA/ReBAR iGPUs, non-coherent ARM/mobile drivers,
 * and software/virtual Vulkan implementations without DEVICE_LOCAL memory. */
enum {
    PULSE_VK_MEM_DEVICE_LOCAL=0,
    PULSE_VK_MEM_HOST_UPLOAD=1,
    PULSE_VK_MEM_HOST_READBACK=2
};
enum {
    PULSE_VK_PROP_DEVICE_LOCAL=1u,
    PULSE_VK_PROP_HOST_VISIBLE=2u,
    PULSE_VK_PROP_HOST_COHERENT=4u,
    PULSE_VK_PROP_HOST_CACHED=8u
};
static inline uint32_t pulse_render_vk_select_memory(uint32_t type_bits,const uint32_t *props,
    uint32_t count,uint32_t mem_class,int *out_coherent){
    if(out_coherent)*out_coherent=1;
    if(!type_bits||!props||!count||count>32u)return UINT32_MAX;
    uint32_t best=UINT32_MAX,best_score=0;
    for(uint32_t i=0;i<count;i++){
        if(!(type_bits&(1u<<i)))continue;
        uint32_t p=props[i],score=0;
        if(mem_class==PULSE_VK_MEM_DEVICE_LOCAL){
            if((p&PULSE_VK_PROP_DEVICE_LOCAL)&&!(p&PULSE_VK_PROP_HOST_VISIBLE))score=4;
            else if(p&PULSE_VK_PROP_DEVICE_LOCAL)score=3;
            else if(p&PULSE_VK_PROP_HOST_COHERENT)score=2;
            else score=1;
        }else if(mem_class==PULSE_VK_MEM_HOST_UPLOAD){
            if(!(p&PULSE_VK_PROP_HOST_VISIBLE))continue;
            if((p&(PULSE_VK_PROP_DEVICE_LOCAL|PULSE_VK_PROP_HOST_COHERENT))==(PULSE_VK_PROP_DEVICE_LOCAL|PULSE_VK_PROP_HOST_COHERENT))score=4;
            else if(p&PULSE_VK_PROP_HOST_COHERENT)score=3;
            else if(p&PULSE_VK_PROP_DEVICE_LOCAL)score=2;
            else score=1;
        }else if(mem_class==PULSE_VK_MEM_HOST_READBACK){
            if(!(p&PULSE_VK_PROP_HOST_VISIBLE))continue;
            if((p&(PULSE_VK_PROP_HOST_CACHED|PULSE_VK_PROP_HOST_COHERENT))==(PULSE_VK_PROP_HOST_CACHED|PULSE_VK_PROP_HOST_COHERENT))score=4;
            else if(p&PULSE_VK_PROP_HOST_CACHED)score=3;
            else if(p&PULSE_VK_PROP_HOST_COHERENT)score=2;
            else score=1;
        }else return UINT32_MAX;
        if(score>best_score){best_score=score;best=i;}
    }
    if(best!=UINT32_MAX&&out_coherent)*out_coherent=(props[best]&PULSE_VK_PROP_HOST_COHERENT)!=0;
    return best;
}
/* Score Vulkan queue families for compute+transfer workloads.
 * Bit 0 = GRAPHICS, Bit 1 = COMPUTE, Bit 2 = TRANSFER. In Vulkan 1.0+,
 * every COMPUTE queue family implicitly supports TRANSFER operations. */
static inline uint32_t pulse_render_vk_queue_score(uint32_t flags,uint32_t queue_count){
    if(!queue_count||!(flags&2u))return 0;
    if(flags&1u)return 3;
    if(flags&4u)return 2;
    return 1;
}
static inline uint64_t pulse_render_align_up(uint64_t value,uint64_t alignment){
    if(alignment<=1u)return value;
    uint64_t rem=value%alignment;
    if(!rem)return value;
    return value>UINT64_MAX-(alignment-rem)?UINT64_MAX:value+(alignment-rem);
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
/* Timestamp intervals exclude display scanout and DWM composition. */
static inline uint64_t pulse_render_timestamp_us(uint64_t start,uint64_t end,uint64_t frequency,int disjoint){
    if(disjoint||!frequency||end<=start)return 0;
    double us=(double)(end-start)*1000000.0/(double)frequency;
    if(us<1.0)return 1;
    return us>1000000.0?1000000u:(uint64_t)us;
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
/* Adaptive CPU supersampling: avoid redundant 2x software rasterization
 * on HiDPI (>=150%) displays or large surfaces in Auto mode, and step
 * down gracefully under CPU frame-budget pressure on low-power CPUs. */
static inline uint32_t pulse_render_cpu_samples_adaptive(uint32_t w,uint32_t h,uint32_t quality,uint32_t dpi,PulseFrameBudget budget) {
    uint32_t q=pulse_render_cpu_samples(w,h,quality);
    if(!q)return 0;
    if(quality==0&&q>1&&(dpi>=144u||(uint64_t)w*h>512u*512u))q=1;
    q=pulse_render_budget_samples(budget,q);
    while(q>1&&!pulse_render_bitmap_fits(w,h,q))--q;
    return pulse_render_bitmap_fits(w,h,q)?q:0;
}
/* Motion-adaptive CPU supersampling: during active spring/morph transitions
 * under Auto quality, render at 1x for high-refresh responsiveness and snap
 * back to 2x crisp supersampling on the settled frame. */
static inline uint32_t pulse_render_cpu_samples_motion(uint32_t w,uint32_t h,uint32_t quality,uint32_t dpi,PulseFrameBudget budget,int animating) {
    uint32_t q=pulse_render_cpu_samples_adaptive(w,h,quality,dpi,budget);
    if(animating&&quality==0&&q>1)q=1;
    return q;
}
/* Structured diagnostic reasons for Vulkan/D3D11 adapter probe fallback. */
typedef enum {
    PULSE_VK_DX_REASON_OK=0,
    PULSE_VK_DX_REASON_INVALID_ARG=1,
    PULSE_VK_DX_REASON_NO_LUID=2,
    PULSE_VK_DX_REASON_NO_PROCS=3,
    PULSE_VK_DX_REASON_NO_DEVICES=4,
    PULSE_VK_DX_REASON_LUID_MISMATCH=5,
    PULSE_VK_DX_REASON_LIMITS=6,
    PULSE_VK_DX_REASON_MISSING_EXT=7,
    PULSE_VK_DX_REASON_FORMAT=8,
    PULSE_VK_DX_REASON_NO_QUEUE=9
} PulseVkDxReason;
#define PULSE_GPU_IDLE_BUDGET (8u*1024u*1024u)
#define PULSE_GPU_IDLE_SLOTS 4u
#define PULSE_GPU_IDLE_MS 1500u
static inline int pulse_render_idle_fits(uint32_t active,uint32_t idle,uint32_t next){
    return next&&((uint64_t)idle+next<=PULSE_GPU_IDLE_BUDGET)&&
        ((uint64_t)active+idle+next<=PULSE_GPU_POOL_BUDGET);
}
/* Bounded lens parameters in physical source pixels, not DIPs.
 * Zero is a valid explicit setting. Consent is intentionally not part
 * of this portable optical contract. */
typedef struct {uint32_t refraction,blur,dispersion,highlight,refresh;} PulseLensOptions;
static inline PulseLensOptions pulse_render_lens_default(void){
    return (PulseLensOptions){11,3,2,100,0};
}
static inline PulseLensOptions pulse_render_lens_clamp(PulseLensOptions v){
    if(v.refraction>20)v.refraction=20;
    if(v.blur>12)v.blur=12;
    if(v.dispersion>4)v.dispersion=4;
    if(v.highlight>200)v.highlight=200;
    if(v.refresh>3)v.refresh=0;
    return v;
}
/* Desktop duplication can signal only pointer movement. Reuse a covered
 * crop in that case only if the OS did not report masked content. */
static inline int pulse_render_lens_reuse(int covered,int protected_content,int desktop_changed){
    return covered&&!protected_content&&!desktop_changed;
}
/* DXGI returns a desktop image with protected pixels already blacked out.
 * When entering or leaving a masked source, require an actual desktop
 * present before copying. Pointer-only events cannot refresh that source. */
static inline int pulse_render_lens_copy(int was_masked,int masked,int desktop_changed){
    return desktop_changed||!(was_masked||masked);
}
static inline uint32_t pulse_render_lens_margin(PulseLensOptions v){
    v=pulse_render_lens_clamp(v);
    return v.refraction+v.blur+v.dispersion+2u;
}
/* 0 adaptive, 1 economy, 2 normal, 3 fast. Idle backoff is only for
 * adaptive mode; moving geometry still reprojects cached input immediately. */
static inline uint32_t pulse_render_lens_interval(uint32_t refresh,uint32_t quality,uint32_t idle,int pressured){
    uint32_t base=refresh==1?66u:refresh==2?33u:refresh==3?16u:quality==1?66u:33u;
    if(pressured&&base<66u)base*=2u;
    if(!refresh&&idle>=8u&&base<132u)base*=2u;
    if(!refresh&&idle>=32u)base=132u;
    return base>132u?132u:base;
}
/* Low-latency adaptive lens interval: runs at 16ms (~60Hz) while desktop or
 * window motion is active, and caps idle backoff at 66ms so sudden movement
 * near the glass never suffers a 132ms cold-wakeup stall. */
static inline uint32_t pulse_render_lens_interval_active(uint32_t refresh,uint32_t quality,uint32_t idle,int pressured,int active){
    if(refresh==1)return 66u;
    if(refresh==2)return pressured?66u:33u;
    if(refresh==3)return pressured?32u:16u;
    if(quality==1)return 66u;
    uint32_t base=active?16u:24u;
    if(pressured)base=33u;
    if(!active&&idle>=12u&&base<48u)base=48u;
    if(!active&&idle>=32u)base=66u;
    return base;
}
/* Backend-neutral appearance and placement contract. Palette values use
 * 0xRRGGBB, not COLORREF. Coordinates use 0..1000 normalized travel.
 * A material describes appearance, not access to the desktop backdrop. */
typedef enum {
    PULSE_MATERIAL_CLASSIC=0,PULSE_MATERIAL_MINIMAL=1,PULSE_MATERIAL_OUTLINE=2,
    PULSE_MATERIAL_GRADIENT=3,PULSE_MATERIAL_GLASS=4,PULSE_MATERIAL_ACRYLIC=5,
    PULSE_MATERIAL_SYSTEM_ACRYLIC=6,PULSE_MATERIAL_MICA=7,PULSE_MATERIAL_LIQUID=8,PULSE_MATERIAL_MICA_ALT=9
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
/* Continuous material parameters shared by all backends. No pixels or
 * capture consent are retained here. Re-target from the sampled state. */
typedef struct {
    uint32_t base,accent,ink;
    float top,bottom,edge,highlight,opacity,glow;
} PulseMaterialVisual;
typedef struct {
    PulseMaterialVisual from,to;
    uint64_t start;
    uint32_t duration,initialized;
} PulseMaterialTransition;
static inline PulseMaterialVisual pulse_render_material(uint32_t palette,uint32_t inherited,uint32_t style){
    PulsePalette p=pulse_render_palette(palette,inherited);
    PulseMaterialVisual v={p.base,p.accent,p.ink,0,0,0,0,1,style!=PULSE_MATERIAL_MINIMAL?1.0f:0.0f};
    if(style>=PULSE_MATERIAL_GRADIENT&&style<=PULSE_MATERIAL_ACRYLIC){
        v.top=style==PULSE_MATERIAL_GLASS?.32f:style==PULSE_MATERIAL_ACRYLIC?.15f:.10f;
        v.bottom=style==PULSE_MATERIAL_GLASS?.28f:.16f;
    }
    if(style>=PULSE_MATERIAL_OUTLINE&&style<=PULSE_MATERIAL_ACRYLIC)v.edge=style==PULSE_MATERIAL_OUTLINE?.82f:.52f;
    if(style==PULSE_MATERIAL_GLASS){v.highlight=1;v.opacity=218.0f/255.0f;}
    if(style==PULSE_MATERIAL_ACRYLIC)v.opacity=235.0f/255.0f;
    return v;
}
static inline uint32_t pulse_render_rgb_mix(uint32_t a,uint32_t b,float p){
    if(p<=0)return a;
    if(p>=1)return b;
    uint32_t rgb=0;
    for(unsigned i=0;i<24;i+=8){
        float x=(float)((a>>i)&255u),y=(float)((b>>i)&255u);
        rgb|=(uint32_t)(x+(y-x)*p+.5f)<<i;
    }
    return rgb;
}
static inline uint32_t pulse_render_rgb_luma(uint32_t c){
    return (299u*((c>>16)&255u)+587u*((c>>8)&255u)+114u*(c&255u))/1000u;
}
static inline PulseMaterialVisual pulse_render_material_sample(const PulseMaterialTransition *t,uint64_t now){
    float p=pulse_render_transition(now,t->start,t->duration);
    if(p<=0)return t->from;
    if(p>=1)return t->to;
    PulseMaterialVisual a=t->from,b=t->to;
    PulseMaterialVisual v={pulse_render_rgb_mix(a.base,b.base,p),pulse_render_rgb_mix(a.accent,b.accent,p),
        pulse_render_rgb_mix(a.ink,b.ink,p),a.top+(b.top-a.top)*p,a.bottom+(b.bottom-a.bottom)*p,
        a.edge+(b.edge-a.edge)*p,a.highlight+(b.highlight-a.highlight)*p,a.opacity+(b.opacity-a.opacity)*p,a.glow+(b.glow-a.glow)*p};
    /* Avoid interpolating light and dark text into an unreadable gray. */
    if((pulse_render_rgb_luma(a.ink)>128)!=(pulse_render_rgb_luma(b.ink)>128))
        v.ink=pulse_render_rgb_luma(v.base)>140?0x202126:0xf5f5f5;
    return v;
}
static inline int pulse_render_material_active(const PulseMaterialTransition *t,uint64_t now){
    return t->initialized&&t->duration&&pulse_render_transition(now,t->start,t->duration)<1.0f;
}
static inline void pulse_render_material_retarget(PulseMaterialTransition *t,PulseMaterialVisual v,uint64_t now,uint32_t ms){
    if(!t->initialized||!ms){*t=(PulseMaterialTransition){v,v,now,0,1};return;}
    PulseMaterialVisual b=t->to;
    if(b.base==v.base&&b.accent==v.accent&&b.ink==v.ink&&b.top==v.top&&b.bottom==v.bottom&&
       b.edge==v.edge&&b.highlight==v.highlight&&b.opacity==v.opacity&&b.glow==v.glow)return;
    t->from=pulse_render_material_sample(t,now);t->to=v;t->start=now;t->duration=ms;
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
