#define COBJMACROS
#include <stdio.h>
#include "../../shared/render/policy.h"
#include "../../shared/render/sprite.h"
#include "../../shared/render/hit_mask.h"
#include "../../shared/render/style_config.h"
#include <string.h>
#ifdef _WIN32
#include "../../shared/render/probe_win32.h"
#include "../../shared/render/gpu_smoke_win32.h"
#endif
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(void) {
    uint8_t hit_pixels[259u*4u]={0},mask[33],other_mask[33];
    for(unsigned i=0;i<259u;i++)hit_pixels[i*4u+3]=(uint8_t)i;
    CHECK(pulse_hit_mask_bytes(0)==0&&pulse_hit_mask_bytes(259)==33);
    for(unsigned opacity=0;opacity<256u;opacity++){
        memset(mask,0xff,sizeof(mask));
        pulse_hit_mask_build(mask,hit_pixels,259,(uint8_t)opacity);
        for(unsigned i=0;i<259u;i++)CHECK(pulse_hit_mask_test(mask,i)==(((unsigned)hit_pixels[i*4u+3]*opacity+127u)/255u!=0));
        CHECK((mask[32]&0xf8u)==0);
    }
    pulse_hit_mask_build(mask,hit_pixels,259,255);
    hit_pixels[4]=99;hit_pixels[7]=254;
    pulse_hit_mask_build(other_mask,hit_pixels,259,255);
    CHECK(!memcmp(mask,other_mask,sizeof(mask)));
    hit_pixels[7]=0;
    pulse_hit_mask_build(other_mask,hit_pixels,259,255);
    CHECK(memcmp(mask,other_mask,sizeof(mask))!=0);
    /* Odd-width, unaligned region: alpha SIMD must not change RGB or
     * adjacent output, and premultiplication must match the scalar path. */
    uint8_t source[8*3*4],dest[7*2*4+2],reference[sizeof(dest)];
    for(unsigned i=0;i<sizeof(source);i++)source[i]=(uint8_t)(i*37u+11u);
    memset(dest,0x5a,sizeof(dest));memcpy(reference,dest,sizeof(dest));
    for(unsigned y=0;y<2;y++)for(unsigned x=0;x<7;x++)
        reference[1+(y*7+x)*4+3]=source[((y+1)*8+x+1)*4+3];
    CHECK(pulse_sprite_alpha(source,sizeof(source),8,3,1,1,7,2,dest+1,sizeof(dest)-2,7,2));
    CHECK(!memcmp(dest,reference,sizeof(dest)));
    for(unsigned y=0;y<2;y++)for(unsigned x=0;x<7;x++)
        pulse_sprite_pixel(source+((y+1)*8+x+1)*4,reference+1+(y*7+x)*4);
    CHECK(pulse_sprite_rgba_to_bgra(source,sizeof(source),8,3,1,1,7,2,dest+1,sizeof(dest)-2,7,2));
    CHECK(!memcmp(dest,reference,sizeof(dest)));
    CHECK(pulse_render_interval(0)==16&&pulse_render_interval(60)==16);
    CHECK(pulse_render_interval(120)==10&&pulse_render_interval(30)==33);
    PulseRenderRequest r={0};
    CHECK(pulse_render_select(r)==PULSE_RENDER_GDI);
    r.ready=PULSE_RENDER_READY_D2D;
    CHECK(pulse_render_select(r)==PULSE_RENDER_D2D);
    r.transparent=1;
    CHECK(pulse_render_select(r)==PULSE_RENDER_GDI);
    r.ready|=PULSE_RENDER_READY_DCOMP;
    CHECK(pulse_render_select(r)==PULSE_RENDER_DCOMP);
    r.ready|=PULSE_RENDER_READY_VULKAN;r.advanced_effects=1;
    CHECK(pulse_render_select(r)==PULSE_RENDER_DCOMP);
    r.ready|=PULSE_RENDER_READY_VK_INTEROP;
    CHECK(pulse_render_select(r)==PULSE_RENDER_VULKAN);
    r.high_contrast=1;CHECK(pulse_render_select(r)==PULSE_RENDER_GDI);
    r.high_contrast=0;r.remote_session=1;CHECK(pulse_render_select(r)==PULSE_RENDER_GDI);
    r.remote_session=0;r.advanced_effects=0;CHECK(pulse_render_select(r)==PULSE_RENDER_DCOMP);
    /* Sprite rendering defaults to Vulkan even without advanced effects.
       Probing is not readiness. No failed backend retry storm. */
    PulseSpriteBackendPolicy sprite={0};
    const uint32_t both=PULSE_SPRITE_READY_VULKAN|PULSE_SPRITE_READY_DCOMP;
    CHECK(pulse_sprite_backend_select(sprite,0,0)==PULSE_RENDER_GDI);
    CHECK(pulse_sprite_backend_select(sprite,PULSE_SPRITE_READY_DCOMP,0)==PULSE_RENDER_DCOMP);
    CHECK(pulse_sprite_backend_select(sprite,PULSE_SPRITE_READY_VULKAN,0)==PULSE_RENDER_VULKAN);
    CHECK(pulse_sprite_backend_select(sprite,both,0)==PULSE_RENDER_VULKAN);
    CHECK(pulse_sprite_backend_select(sprite,both,1)==PULSE_RENDER_GDI);
    pulse_sprite_backend_fail(&sprite,PULSE_RENDER_VULKAN);
    CHECK(pulse_sprite_backend_select(sprite,both,0)==PULSE_RENDER_DCOMP);
    CHECK(pulse_sprite_backend_select(sprite,PULSE_SPRITE_READY_VULKAN,0)==PULSE_RENDER_GDI);
    pulse_sprite_backend_fail(&sprite,PULSE_RENDER_DCOMP);
    CHECK(pulse_sprite_backend_select(sprite,both,0)==PULSE_RENDER_GDI);
    pulse_sprite_backend_fail(&sprite,PULSE_RENDER_GDI);
    CHECK(sprite.failed==both);
    sprite=(PulseSpriteBackendPolicy){0};
    CHECK(pulse_sprite_backend_select(sprite,both,0)==PULSE_RENDER_VULKAN);
    CHECK(pulse_render_bitmap_fits(1024,1024,2));
    CHECK(!pulse_render_bitmap_fits(1025,1024,2));
    CHECK(!pulse_render_bitmap_fits(4096,4096,1));
    CHECK(!pulse_render_bitmap_fits(UINT32_MAX,UINT32_MAX,2));
    CHECK(!pulse_render_bitmap_fits(1,1,0));
    PulseRenderCapacity cap=pulse_render_gpu_capacity(220,42,0,0);
    CHECK(cap.width==256&&cap.height==64);
    cap=pulse_render_gpu_capacity(221,43,cap.width,cap.height);
    CHECK(cap.width==256&&cap.height==64);
    cap=pulse_render_gpu_capacity(360,140,cap.width,cap.height);
    CHECK(cap.width==384&&cap.height==192);
    cap=pulse_render_gpu_capacity(220,42,cap.width,cap.height);
    CHECK(cap.width==256&&cap.height==64);
    cap=pulse_render_gpu_capacity(2048,511,0,0);
    CHECK(cap.width==2048&&cap.height==512);
    cap=pulse_render_gpu_capacity(2048,513,0,0);CHECK(!cap.width&&!cap.height);
    cap=pulse_render_gpu_capacity(UINT32_MAX,1,0,0);CHECK(!cap.width);
    CHECK(pulse_render_travel(1000,750)==750);
    CHECK(pulse_render_fraction(750,1000)==750);
    CHECK(pulse_render_fraction(100,0)==0);
    CHECK(pulse_render_travel(100,2000)==100);
    CHECK(pulse_render_scale(0)==100&&pulse_render_scale(150)==150);
    CHECK(pulse_render_radius(80,220,42)==21);
    CHECK(pulse_render_palette(7,0).ink==0x252a32);
    PulseRenderRect display={-1920,-100,0,980},window={-1920,0,-1700,42};
    PulseRenderRect crop=pulse_render_crop(display,window,24);
    CHECK(crop.left==-1920&&crop.top==-24&&crop.right==-1676&&crop.bottom==66);
    CHECK(pulse_render_contains(crop,pulse_render_crop(display,(PulseRenderRect){-1915,0,-1695,42},16)));
    CHECK(!pulse_render_contains(crop,pulse_render_crop(display,(PulseRenderRect){-1900,0,-1680,42},16)));
    CHECK(!pulse_render_contains(crop,pulse_render_crop(display,(PulseRenderRect){-2000,0,-1700,42},16)));
    CHECK(pulse_render_transition(100,100,180)==0);
    CHECK(pulse_render_transition(190,100,180)==.5f);
    CHECK(pulse_render_transition(280,100,180)==1);
    CHECK(pulse_render_transition(100,100,0)==1);
    CHECK(pulse_render_cpu_samples(220,42,4)==3);
    CHECK(pulse_render_cpu_samples(1024,1024,4)==2);
    CHECK(pulse_render_cpu_samples(220,42,1)==1);
    CHECK(pulse_render_gpu_samples(220,42,4,1)==4);
    CHECK(pulse_render_gpu_samples(512,512,4,1)==2);
    CHECK(pulse_render_gpu_samples(220,42,4,0)==1);
    CHECK(!pulse_render_gpu_samples(2048,2048,4,1));
    CHECK(pulse_render_gpu_backing(256,128,1,0)==256u*128u*8u);
    CHECK(pulse_render_gpu_backing(256,128,2,1)==256u*128u*10u+PULSE_GPU_LENS_RESERVE);
    CHECK(!pulse_render_gpu_backing(257,128,2,0));
    CHECK(!pulse_render_gpu_backing(2048,2048,1,0));
    CHECK(pulse_render_pool_fits(60u,20u,24u,64u));
    CHECK(!pulse_render_pool_fits(60u,20u,25u,64u));
    CHECK(!pulse_render_pool_fits(10u,20u,1u,64u));
    PulseFrameBudget budget={0};pulse_render_budget_reset(&budget);
    for(unsigned i=0;i<7;i++)pulse_render_budget_note(&budget,15000,16);
    CHECK(budget.cap==4);
    pulse_render_budget_note(&budget,15000,16);CHECK(budget.cap==2);
    for(unsigned i=0;i<8;i++)pulse_render_budget_note(&budget,15000,16);
    CHECK(budget.cap==1&&pulse_render_budget_samples(budget,4)==1);
    for(unsigned i=0;i<300;i++)pulse_render_budget_note(&budget,2000,16);
    CHECK(budget.cap==4&&pulse_render_budget_samples(budget,2)==2);
    pulse_render_budget_reset(&budget);CHECK(budget.cap==4);
    CHECK(pulse_render_idle_fits(PULSE_GPU_POOL_BUDGET-1024u,0,1024));
    CHECK(!pulse_render_idle_fits(PULSE_GPU_POOL_BUDGET-1024u,1024,1));
    CHECK(!pulse_render_idle_fits(0,PULSE_GPU_IDLE_BUDGET,1));
    CHECK(pulse_render_timestamp_us(1000,2000,1000000,0)==1000);
    CHECK(!pulse_render_timestamp_us(1000,2000,1000000,1));
    CHECK(!pulse_render_timestamp_us(2000,1000,1000000,0));
    CHECK(!pulse_render_timestamp_us(1000,2000,0,0));
    CHECK(pulse_render_timestamp_us(0,UINT64_MAX,1,0)==1000000);
    PulseMaterialVisual plain=pulse_render_material(1,0,PULSE_MATERIAL_CLASSIC);
    PulseMaterialVisual glass=pulse_render_material(2,0,PULSE_MATERIAL_GLASS);
    PulseMaterialTransition material={0};
    pulse_render_material_retarget(&material,plain,100,220);
    CHECK(!pulse_render_material_active(&material,100));
    pulse_render_material_retarget(&material,glass,200,220);
    CHECK(pulse_render_material_active(&material,310));
    PulseMaterialVisual mid=pulse_render_material_sample(&material,310);
    CHECK(mid.top>.15f&&mid.top<.17f&&mid.highlight==.5f);
    pulse_render_material_retarget(&material,glass,310,220);
    CHECK(material.start==200);
    pulse_render_material_retarget(&material,plain,310,220);
    CHECK(pulse_render_material_sample(&material,310).base==mid.base);
    CHECK(pulse_render_material_sample(&material,310).highlight==mid.highlight);
    CHECK(pulse_render_material_sample(&material,530).base==plain.base);
    pulse_render_material_retarget(&material,glass,540,0);
    CHECK(!pulse_render_material_active(&material,540)&&pulse_render_material_sample(&material,540).top==glass.top);
    CHECK(pulse_render_lens_reuse(1,0,0));
    CHECK(!pulse_render_lens_reuse(0,0,0));
    CHECK(!pulse_render_lens_reuse(1,1,0));
    CHECK(!pulse_render_lens_reuse(1,0,1));
    CHECK(pulse_render_lens_copy(0,0,0));
    CHECK(!pulse_render_lens_copy(0,1,0));
    CHECK(!pulse_render_lens_copy(1,0,0));
    CHECK(!pulse_render_lens_copy(1,1,0));
    CHECK(pulse_render_lens_copy(0,1,1));
    CHECK(pulse_render_lens_copy(1,0,1));
    CHECK(pulse_render_lens_copy(1,1,1));
    PulseLensOptions lens=pulse_render_lens_default();
    CHECK(pulse_render_lens_margin(lens)==18);
    lens=pulse_render_lens_clamp((PulseLensOptions){UINT32_MAX,UINT32_MAX,UINT32_MAX,UINT32_MAX,99});
    CHECK(lens.refraction==20&&lens.blur==12&&lens.dispersion==4&&lens.highlight==200&&lens.refresh==0);
    CHECK(pulse_render_lens_margin(lens)==38);
    CHECK(pulse_render_lens_interval(0,0,0,0)==33);
    CHECK(pulse_render_lens_interval(0,0,8,0)==66);
    CHECK(pulse_render_lens_interval(0,0,32,0)==132);
    CHECK(pulse_render_lens_interval(3,0,0,1)==32);
    CHECK(pulse_render_lens_interval(1,4,32,0)==66);
    CHECK(pulse_render_lens_interval_active(0,0,0,0,1)==16);
    CHECK(pulse_render_lens_interval_active(0,0,0,0,0)==24);
    CHECK(pulse_render_lens_interval_active(0,0,32,0,0)==66);
    CHECK(pulse_render_lens_interval_active(0,1,0,0,1)==66);
    PulseRenderStats s={0};
    pulse_render_note_time(&s,100);pulse_render_note_time(&s,50);
    CHECK(s.frames==2&&s.total_us==150&&s.max_us==100);
    pulse_render_note_bytes(&s,1000);pulse_render_note_bytes(&s,500);
    CHECK(s.bytes==500&&s.peak_bytes==1000);
    s.total_us=UINT64_MAX-1;pulse_render_note_time(&s,10);
    CHECK(s.total_us==UINT64_MAX);
    /* Shared reusable StyleConfig presets, clamp, and text codec */
    for(uint32_t pid=0;pid<PULSE_STYLE_PRESET_COUNT;pid++){
        PulseStyleConfig cfg=pulse_style_preset(pid);
        CHECK(pulse_style_valid(cfg));
        char buf[128]={0};
        size_t len=pulse_style_format(cfg,buf,sizeof(buf));
        CHECK(len>16);
        PulseStyleConfig decoded={0};
        CHECK(pulse_style_parse(buf,len,&decoded));
        CHECK(decoded.palette==cfg.palette&&decoded.material==cfg.material&&decoded.opacity==cfg.opacity&&
              decoded.radius==cfg.radius&&decoded.lens_refraction==cfg.lens_refraction&&decoded.lens_refresh==cfg.lens_refresh);
    }
    PulseStyleConfig clamped=pulse_style_clamp((PulseStyleConfig){99,4,10,999,9,99,99,99,999,9});
    CHECK(pulse_style_valid(clamped)&&clamped.opacity==180&&clamped.radius==80&&clamped.lens_refraction==20);
    {
        PulseStyleConfig bad={0};
        CHECK(!pulse_style_parse("PULSE-STYLE/1 0,4,255,18,0,11,3,2,100,0",39,&bad));
    }
    /* Adaptive CPU supersampling for HiDPI, large surfaces, and CPU budget pressure */
    PulseFrameBudget cpu_ok={0};pulse_render_budget_reset(&cpu_ok);
    CHECK(pulse_render_cpu_samples_adaptive(220,42,0,96,cpu_ok)==2);
    CHECK(pulse_render_cpu_samples_adaptive(220,42,0,144,cpu_ok)==1);
    CHECK(pulse_render_cpu_samples_adaptive(220,42,3,144,cpu_ok)==2);
    CHECK(pulse_render_cpu_samples_adaptive(600,600,0,96,cpu_ok)==1);
    PulseFrameBudget cpu_slow={.cap=1};
    CHECK(pulse_render_cpu_samples_adaptive(220,42,4,96,cpu_slow)==1);
    CHECK(pulse_render_cpu_samples_motion(220,42,0,96,cpu_ok,0)==2);
    CHECK(pulse_render_cpu_samples_motion(220,42,0,96,cpu_ok,1)==1);
    CHECK(pulse_render_cpu_samples_motion(220,42,4,96,cpu_ok,1)==3);
    /* D3D feature level capability checks */
    CHECK(!pulse_render_d3d_supports_lens(0x9300u)&&pulse_render_d3d_supports_lens(0xa000u)&&pulse_render_d3d_supports_lens(0xb000u));
    CHECK(!pulse_render_d3d_supports_timing(0x9300u)&&pulse_render_d3d_supports_timing(0xa000u));
    /* Vulkan memory selection across discrete, UMA/ReBAR, non-coherent, and software adapters */
    int coherent=0;
    uint32_t discrete_props[3]={
        PULSE_VK_PROP_DEVICE_LOCAL,
        PULSE_VK_PROP_HOST_VISIBLE|PULSE_VK_PROP_HOST_COHERENT,
        PULSE_VK_PROP_HOST_VISIBLE|PULSE_VK_PROP_HOST_COHERENT|PULSE_VK_PROP_HOST_CACHED
    };
    CHECK(pulse_render_vk_select_memory(7u,discrete_props,3,PULSE_VK_MEM_DEVICE_LOCAL,NULL)==0);
    CHECK(pulse_render_vk_select_memory(7u,discrete_props,3,PULSE_VK_MEM_HOST_UPLOAD,&coherent)==1&&coherent==1);
    CHECK(pulse_render_vk_select_memory(7u,discrete_props,3,PULSE_VK_MEM_HOST_READBACK,&coherent)==2&&coherent==1);
    uint32_t uma_props[2]={
        PULSE_VK_PROP_DEVICE_LOCAL|PULSE_VK_PROP_HOST_VISIBLE|PULSE_VK_PROP_HOST_COHERENT,
        PULSE_VK_PROP_HOST_VISIBLE|PULSE_VK_PROP_HOST_COHERENT
    };
    CHECK(pulse_render_vk_select_memory(3u,uma_props,2,PULSE_VK_MEM_DEVICE_LOCAL,NULL)==0);
    CHECK(pulse_render_vk_select_memory(3u,uma_props,2,PULSE_VK_MEM_HOST_UPLOAD,&coherent)==0&&coherent==1);
    uint32_t noncoherent_props[1]={PULSE_VK_PROP_HOST_VISIBLE};
    CHECK(pulse_render_vk_select_memory(1u,noncoherent_props,1,PULSE_VK_MEM_DEVICE_LOCAL,NULL)==0);
    CHECK(pulse_render_vk_select_memory(1u,noncoherent_props,1,PULSE_VK_MEM_HOST_UPLOAD,&coherent)==0&&coherent==0);
    CHECK(pulse_render_vk_select_memory(0u,noncoherent_props,1,PULSE_VK_MEM_HOST_UPLOAD,&coherent)==UINT32_MAX);
    /* Vulkan queue scoring (graphics+compute > compute+transfer > compute-only; requires compute) */
    CHECK(pulse_render_vk_queue_score(1u|2u|4u,1)==3);
    CHECK(pulse_render_vk_queue_score(2u|4u,1)==2);
    CHECK(pulse_render_vk_queue_score(2u,1)==1);
    CHECK(pulse_render_vk_queue_score(1u|4u,1)==0);
    CHECK(pulse_render_vk_queue_score(1u|2u,0)==0);
    /* Alignment helper */
    CHECK(pulse_render_align_up(0,64)==0&&pulse_render_align_up(1,64)==64&&pulse_render_align_up(64,64)==64&&pulse_render_align_up(65,64)==128);
    CHECK(pulse_render_align_up(UINT64_MAX-2u,64)==UINT64_MAX);
#ifdef _WIN32
    PulseRenderProbe p=pulse_render_probe();
    printf("render loaders: d2d=%u dwrite=%u d3d11=%u dcomp=%u vulkan=%u api=%u.%u.%u; device and interop not tested\n",
        p.d2d_loader,p.dwrite_loader,p.d3d11_loader,p.dcomp_loader,p.vulkan_loader,
        (p.vulkan_api_version>>22)&127u,(p.vulkan_api_version>>12)&1023u,p.vulkan_api_version&4095u);
    CHECK(p.vulkan_loader||!p.vulkan_api_version);
    PulseGpuSmoke gpu={0};pulse_dx_smoke(&gpu);pulse_vk_smoke(&gpu);
    printf("GPU smoke: d3d_hw=%u warp=%u texture_clear=%u dcomp_surface=%u vk_instance=%u physical=%u graphics=%u device=%u queue=%u; interop not tested\n",
        gpu.d3d_hardware,gpu.d3d_warp,gpu.d3d_texture,gpu.dcomp_surface,
        gpu.vk_instance,gpu.vk_physical,gpu.vk_graphics_queue,gpu.vk_device,gpu.vk_queue);
    printf("GPU composition: d2d_texture=%u dcomp_draw=%u dcomp_commit=%u\n",
        gpu.d2d_gpu_texture,gpu.dcomp_draw,gpu.dcomp_commit);
    printf("Vulkan results: instance=%u/%d enumerate=%u/%d device=%u/%d (attempted/result)\n",
        gpu.vk_instance_attempted,gpu.vk_instance_result,gpu.vk_enumerate_attempted,gpu.vk_enumerate_result,
        gpu.vk_device_attempted,gpu.vk_device_result);
    printf("DComp HWND fixture: attach=%u update=%u resize=%u reattach=%u (hidden window)\n",
        gpu.dcomp_hwnd,gpu.dcomp_update,gpu.dcomp_resize,gpu.dcomp_reattach);
    printf("Vulkan device extensions: external_memory_win32=%u external_semaphore_win32=%u (advertised, not enabled)\n",
        gpu.vk_external_memory_win32,gpu.vk_external_semaphore_win32);
    printf("Liquid glass synthetic fixture: compiler=%u shader=%u distortion=%u (no desktop capture)\n",gpu.liquid_compiler,gpu.liquid_shader,gpu.liquid_distortion);
    printf("Liquid moving crop: %u (synthetic)\n",gpu.liquid_moving);
    CHECK(!gpu.liquid_compiler||(gpu.liquid_shader&&gpu.liquid_distortion&&gpu.liquid_moving));
    CHECK(!gpu.dcomp_hwnd||gpu.dcomp_commit);
    CHECK(!gpu.dcomp_update||gpu.dcomp_hwnd);
    CHECK(!gpu.dcomp_resize||gpu.dcomp_hwnd);
    CHECK(!gpu.dcomp_reattach||gpu.dcomp_hwnd);
    CHECK(!gpu.vk_external_memory_win32||gpu.vk_queue);
    CHECK(!gpu.vk_external_semaphore_win32||gpu.vk_queue);
    CHECK(!gpu.d2d_gpu_texture||gpu.d3d_texture);
    CHECK(!gpu.dcomp_draw||gpu.dcomp_surface);
    CHECK(!gpu.dcomp_commit||gpu.dcomp_draw);
    CHECK(!(gpu.d3d_hardware&&gpu.d3d_warp));
    CHECK(!gpu.d3d_texture||gpu.d3d_hardware||gpu.d3d_warp);
    CHECK(!gpu.dcomp_surface||gpu.d3d_texture);
    CHECK(!gpu.vk_queue||gpu.vk_device);
    CHECK(!gpu.vk_device||gpu.vk_graphics_queue);
    CHECK(!gpu.vk_graphics_queue||gpu.vk_physical);
    CHECK(!gpu.vk_physical||gpu.vk_instance);
#endif
    return 0;
}
