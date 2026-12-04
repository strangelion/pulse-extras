#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <stdint.h>
#include <stdio.h>
#include <psapi.h>
#include "../../extensions/smart-shelf/native_visuals.h"
#include "../../extensions/smart-shelf/native_drag.h"
#include "../../extensions/smart-shelf/native_accessible.h"
#include "../../extensions/smart-shelf/native_uia.h"

typedef void (*Event)(void *,uint32_t);
typedef int (*Drop)(void *,const void *,size_t);
typedef struct {
    HWND window; void *target,*user; Event event; Drop drop;
    uint32_t count,selected,expanded,drop_ready;
    ShelfTrack expansion,opacity;
    ShelfVisual visual;uint32_t feedback;ShelfTrack feedback_track;
    uint32_t hotkey_registered,drag_active,focus_part;
    uint32_t recording,registered_key,registered_mods,closing,task_active;
    ShelfTrack task_phase;
    uint32_t drag_ready,drag_armed,dragging;
    POINT drag_start;
    ShelfAccess *access;
    ShelfTrack hover_track,drop_track,count_track,wheel_track;
    uint32_t hovered,shown_count,shown_selected,previous_count,previous_selected;
    uint32_t layer_mode,layer_alpha;
    uint32_t moving,region_diameter,resizing,backdrop_requested,liquid_allowed;
    POINT move_start;
    HWND gpu_peer;
    PulseMaterialTransition material;
    uint32_t selected_index,hover_btn,press_btn,fullscreen_hidden,clock_minute;
    uint32_t volume_valid,volume_percent,volume_muted;
    uint32_t timer_running,timer_mode,timer_seconds;
    uint32_t hover_pinned,hover_intent,lua_active,raw_mouse_registered;
    uint64_t last_move_ms,last_raw_trigger_ms;
    HWND menu_window;
    WCHAR selected_name[64];
    WCHAR weather_text[32];
    WCHAR lua_badge[32];
    WCHAR lua_detail[64];
    uint32_t media_active,media_playing,media_art_valid,media_art_w,media_art_h,spectrum_phase;
    uint64_t media_art_gen,media_pos_ms,media_dur_ms,media_seek_target_ms,media_updated_ms;
    const uint8_t *media_art_bgra;
    WCHAR media_title[64];
    WCHAR media_artist[64];
    float audio_peak;
    float spectrum[5];
    uint32_t hud_kind,hud_value,hud_aux,prev_ac_line,prev_bat_pct,power_init;
    uint64_t hud_until_ms;
    WCHAR hud_text[48];
    uint32_t active_tab,shelf_slot_count;
    int32_t shelf_slot_selected;
    uint32_t shelf_slot_reserved;
    uint64_t shelf_slot_ids[4];
    uint32_t shelf_thumb_valid[4];
    uint64_t shelf_thumb_gen[4];
    const uint8_t *shelf_thumb_bgra[4];
    WCHAR shelf_slot_names[4][40];
    uint32_t tucked,gpu_backend;
    ShelfTrack tuck_track;
    uint64_t follow_since_ms;
    HMONITOR follow_monitor;
    WCHAR weather_detail[48];
    int32_t lua_progress;
    uint32_t lua_accent;
    uint32_t lua_img_valid,lua_img_w,lua_img_h,lua_img_reserved;
    uint64_t lua_img_gen;
    const uint8_t *lua_img_bgra;
} Island;
int shelf_island_open(Island *);
int shelf_island_close(Island *);
void shelf_island_update(Island *);
static int accept_one(void *ctx,const void *paths,size_t n) {
    (void)ctx;return paths&&n==1;
}
static void capture_event(void *ctx,uint32_t event) {
    *(uint32_t *)ctx=event;
}
static int reject(void *ctx,const void *paths,size_t n) {
    (void)ctx;(void)paths;(void)n;return 0;
}
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1; } } while(0)
int main(void) {
    uint32_t mask[16*16];
    for(unsigned n=0;n<16*16;n++)mask[n]=0x00abcdefu;
    shelf_apply_mask(mask,16,16,8.0f);
    CHECK(mask[0]==0&&mask[8*16+8]==0xffabcdefu);
    CHECK((mask[1*16+3]>>24)>0&&(mask[1*16+3]>>24)<255);
    /* The center must not be premultiplied twice or marked fully opaque
     * merely because a narrow mask has odd dimensions. */
    uint32_t tiny=0x00ffffffu;
    shelf_apply_mask(&tiny,1,1,.5f);
    CHECK((tiny>>24)>0&&(tiny>>24)<255);
    CHECK(((tiny>>16)&255u)==(tiny>>24));
    CHECK(shelf_reveal_offset(0,5)==5&&shelf_reveal_offset(1,5)==0);
    ShelfTrack track={0};
    shelf_retarget(&track,1.0f,100,210,1);
    CHECK(track.active&&track.current==0.0f);
    CHECK(shelf_advance(&track,160,210)&&track.current>0.0f&&track.current<1.0f);
    float before_reverse=track.current;
    shelf_retarget(&track,0.0f,160,210,1);
    CHECK(track.current==before_reverse&&track.active);
    CHECK(shelf_advance(&track,370,210)&&!track.active&&track.current==0.0f);
    shelf_retarget(&track,1.0f,400,210,0);
    CHECK(!track.active&&track.current==1.0f);
    ShelfTrack stable={0};
    shelf_retarget(&stable,1.0f,100,200,1);
    shelf_retarget(&stable,1.0f,180,200,1);
    CHECK(stable.start_ms==100&&stable.active);
    CHECK(shelf_advance(&stable,300,200)&&!stable.active&&stable.current==1.0f);
    CHECK(shelf_smooth(0)==0&&shelf_smooth(1)==1&&shelf_smooth(.5f)==.5f);
    CHECK(shelf_pulse(0)==0&&shelf_pulse(1)<.00001f&&shelf_pulse(.5f)>.999f);
    ShelfTrack spring={0};
    shelf_retarget_mode(&spring,1.0f,1000,320,1,1);
    CHECK(spring.active&&spring.spring);
    float peak=0;
    for(uint64_t ms=1000;ms<1320;ms+=4) {
        shelf_advance(&spring,ms,320);
        CHECK(spring.current>=-.08f&&spring.current<=1.08f);
        if(spring.current>peak)peak=spring.current;
    }
    CHECK(peak>1.02f&&peak<=1.08f);
    shelf_advance(&spring,1320,320);
    CHECK(!spring.active&&spring.current==1.0f&&spring.velocity==0);
    shelf_retarget_mode(&spring,0.0f,1400,320,1,1);
    shelf_advance(&spring,1440,320);
    float position=spring.current,velocity=spring.velocity;
    shelf_retarget_mode(&spring,1.0f,1440,320,1,1);
    shelf_advance(&spring,1440,320);
    CHECK(fabsf(spring.current-position)<.00001f&&fabsf(spring.velocity-velocity)<.00001f);
    shelf_retarget_mode(&spring,0.0f,1450,320,0,1);
    CHECK(!spring.active&&spring.current==0.0f);
    HDESK desktop=CreateDesktopW(L"PulseShelfNativeFixture",NULL,NULL,0,DESKTOP_CREATEWINDOW|DESKTOP_READOBJECTS|DESKTOP_WRITEOBJECTS|DESKTOP_SWITCHDESKTOP,NULL);
    CHECK(desktop!=NULL);
    CHECK(SetThreadDesktop(desktop));
    CHECK(SUCCEEDED(OleInitialize(NULL)));
    const unsigned char source_path[]="C:\\fixture\\sample.txt";
    ShelfData *data=shelf_drag_data(source_path,sizeof(source_path)-1);
    CHECK(data!=NULL);
    FORMATETC format={CF_HDROP,NULL,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM payload={0};
    CHECK(IDataObject_GetData(&data->iface,&format,&payload)==S_OK);
    CHECK(DragQueryFileW((HDROP)payload.hGlobal,0xffffffffu,NULL,0)==1);
    WCHAR copied[128];
    CHECK(DragQueryFileW((HDROP)payload.hGlobal,0,copied,128)>0&&lstrcmpW(copied,L"C:\\fixture\\sample.txt")==0);
    ReleaseStgMedium(&payload);
    IDataObject_Release(&data->iface);
    OleUninitialize();
    /* Exercise capacity reuse, stride padding and teardown independently
     * of composition availability on the isolated desktop. */
    HWND cache_window=CreateWindowExW(0,L"STATIC",L"cache fixture",WS_POPUP,0,0,120,100,NULL,NULL,NULL,NULL);
    CHECK(cache_window!=NULL);
    HDC target=GetDC(cache_window);CHECK(target!=NULL);
    ShelfPaint p=shelf_begin_buffer(cache_window,target,65,65);
    CHECK(p.cache&&p.scale==2);
    ShelfCache *cached=p.cache;HBITMAP color=cached->color.bitmap,alpha=cached->alpha.bitmap;
    CHECK(color&&alpha&&cached->alpha.width==128);
    /* Exercise actual DC drawing when system renderer initialization works.
     * Software rendering is allowed; absent DLL/target remains a fallback. */
    PulseD2D *d=&cached->d2d;
    if(pulse_d2d_begin(d,p.dc,130,130,28)){
        pulse_d2d_clear(d,RGB(12,34,56));
        RECT box={4,4,32,32};
        pulse_d2d_round(d,box,4,RGB(240,20,20),0);
        pulse_d2d_text(d,L"Test",(RECT){40,40,120,90},RGB(255,255,255));
        CHECK(d->text_misses==1&&d->text_hits==0);
        pulse_d2d_text(d,L"Test",(RECT){41,41,121,91},RGB(240,240,240));
        CHECK(d->text_misses==1&&d->text_hits==1);
        pulse_d2d_text(d,L"Test",(RECT){40,40,121,90},RGB(255,255,255));
        CHECK(d->text_misses==2&&d->text_hits==1);
        pulse_d2d_sector(d,65,30,50,0,90,RGB(20,230,40));
        unsigned next=d->sector_next;
        pulse_d2d_sector(d,65,30,50,0,90,RGB(20,230,40));
        CHECK(d->sector_next==next&&next==1);
        CHECK(pulse_d2d_end(d));
        GdiFlush();
        CHECK((cached->color.pixels[0]&0xffffffu)==0x0c2238u);
        CHECK((cached->color.pixels[16u*(unsigned)cached->color.width+16u]&0xffffffu)==0xf01414u);
        CHECK((cached->color.pixels[90u*(unsigned)cached->color.width+95u]&0xffffffu)==0x14e628u);
        CHECK(pulse_d2d_format(d,29));
        CHECK(d->text_next==0);
        for(unsigned i=0;i<PULSE_D2D_TEXT_SLOTS;i++)CHECK(!d->text_cache[i].layout);
        puts("Direct2D DC + DirectWrite fixture rendered; layout cache hit/size/font invalidation verified");
    }else puts("Direct2D DC unavailable; exercising GDI fallback");
    HFONT cached_font=shelf_paint_font(&p,cache_window,14);CHECK(cached_font!=NULL);
    shelf_release_buffer(&p);
    p=shelf_begin_buffer(cache_window,target,90,72);
    CHECK(p.cache==cached&&cached->color.bitmap==color&&cached->alpha.bitmap==alpha);
    CHECK(cached->stats.allocations==1&&cached->stats.frames==1);
    CHECK(cached->stats.bytes==128u*128u*20u);
    CHECK(shelf_paint_font(&p,cache_window,14)==cached_font);
    ShelfPaint nested=shelf_begin_buffer(cache_window,target,90,72);
    CHECK(nested.skip&&!nested.cache&&cached->busy&&cached->stats.skipped==1);
    shelf_release_buffer(&p);
    p=shelf_begin_buffer(cache_window,target,4096,4096);
    CHECK(!p.cache&&p.dc==target);
    ID2D1Factory *saved_factory=cached->d2d.factory;
    IDWriteFactory *saved_writer=cached->d2d.writer;
    p=shelf_begin_buffer(cache_window,target,512,512);
    CHECK(p.cache&&p.cache->alpha.width==512);
    CHECK(p.cache->d2d.factory==saved_factory&&p.cache->d2d.writer==saved_writer);
    CHECK(!p.cache->d2d.target&&!p.cache->alpha_valid);
    CHECK(!shelf_represent_alpha(cache_window,512,512,127));
    shelf_release_buffer(&p);
    p=shelf_begin_buffer(cache_window,target,65,65);
    CHECK(p.cache&&p.cache->alpha.width==128);
    /* Simulate teardown while a paint holds its borrowed native objects. */
    shelf_cache_destroy(cache_window);
    CHECK(GetPropW(cache_window,SHELF_CACHE_PROP)==NULL);
    CHECK(p.cache->retired&&p.cache->busy&&p.cache->color.bitmap);
    shelf_release_buffer(&p);
    CHECK(!p.cache);
    ReleaseDC(cache_window,target);
    CHECK(DestroyWindow(cache_window));
    uint32_t padded[8]={0x00ffffffu,0x00ffffffu,0xdeadbeefu,0xdeadbeefu,
                        0x00ffffffu,0x00ffffffu,0xdeadbeefu,0xdeadbeefu};
    shelf_apply_mask_stride(padded,2,2,4,1.0f);
    CHECK(padded[2]==0xdeadbeefu&&padded[3]==0xdeadbeefu&&padded[6]==0xdeadbeefu&&padded[7]==0xdeadbeefu);
    uint32_t solid[4*8];
    for(unsigned i=0;i<4*8;i++)solid[i]=0x00abcdefu;
    shelf_apply_mask_stride(solid,4,8,4,2.0f);
    for(unsigned y=2;y<6;y++)for(unsigned x=0;x<4;x++)CHECK(solid[y*4+x]==0xffabcdefu);
    RECT work={-1920,-100,0,940};
    POINT p0=shelf_island_anchor(work,300,100,6,0);
    POINT p8=shelf_island_anchor(work,300,100,6,8);
    CHECK(p0.x==-1110&&p0.y==-94&&p8.x==-306&&p8.y==834);
    for(uint32_t anchor=0;anchor<9;anchor++){
        POINT pos=shelf_island_anchor(work,300,100,6,anchor);
        CHECK(pos.x>=work.left&&pos.y>=work.top&&pos.x+300<=work.right&&pos.y+100<=work.bottom);
    }
    POINT clamped=pulse_window_clamp_origin(work,300,100,(POINT){50,1000});
    CHECK(clamped.x==-300&&clamped.y==840);
    clamped=pulse_window_clamp_origin(work,300,100,(POINT){-3000,-300});
    CHECK(clamped.x==-1920&&clamped.y==-100);
    clamped=pulse_window_clamp_origin(work,300,100,(POINT){-1234,345});
    CHECK(clamped.x==-1234&&clamped.y==345);
    POINT tight=shelf_island_anchor((RECT){0,0,32,20},32,20,6,8);
    CHECK(tight.x==0&&tight.y==0);
    Island positioned={0};positioned.visual=(ShelfVisual){.opacity=255};
    CHECK(shelf_island_open(&positioned));
    for(uint32_t anchor=0;anchor<9;anchor++){
        positioned.visual.island_position=anchor;shelf_island_update(&positioned);
        RECT window={0};MONITORINFO monitor={.cbSize=sizeof(monitor)};
        CHECK(GetWindowRect(positioned.window,&window)&&GetMonitorInfoW(MonitorFromWindow(positioned.window,MONITOR_DEFAULTTONEAREST),&monitor));
        POINT expected=shelf_island_anchor(monitor.rcWork,window.right-window.left,window.bottom-window.top,shelf_dpi_scale(positioned.window,6),anchor);
        CHECK(window.left==expected.x&&window.top==expected.y);
    }
    positioned.visual.island_position=9;positioned.visual.island_monitor=1;
    positioned.visual.island_x=1000;positioned.visual.island_y=500;
    positioned.visual.island_width=125;positioned.visual.island_height=125;
    positioned.visual.island_radius=0;positioned.visual.island_palette=7;
    for(uint32_t style=0;style<=5;style++){
        positioned.visual.island_style=style;shelf_island_update(&positioned);
        InvalidateRect(positioned.window,NULL,FALSE);UpdateWindow(positioned.window);
        CHECK(positioned.window&&IsWindow(positioned.window));
    }
    RECT free_window={0};MONITORINFO primary={.cbSize=sizeof(primary)};
    CHECK(GetWindowRect(positioned.window,&free_window)&&GetMonitorInfoW(pulse_window_monitor(1,positioned.window),&primary));
    POINT expected_free=pulse_window_free_anchor(primary.rcWork,free_window.right-free_window.left,free_window.bottom-free_window.top,1000,500);
    CHECK(free_window.left==expected_free.x&&free_window.top==expected_free.y);
    CHECK(shelf_island_close(&positioned));
    /* Explicit opt-in exercises the real island paint and fallback on the
     * isolated desktop; default fixture below still tests the CPU path. */
    WCHAR old_gpu[8]={0};
    DWORD old_gpu_len=GetEnvironmentVariableW(L"PULSE_SHELF_GPU",old_gpu,8);
    CHECK(SetEnvironmentVariableW(L"PULSE_SHELF_GPU",L"1"));
    Island gpu_island={0};gpu_island.count=3;gpu_island.visual=(ShelfVisual){.opacity=255};
    CHECK(shelf_island_open(&gpu_island));
    for(int i=0;i<3;i++){InvalidateRect(gpu_island.window,NULL,FALSE);UpdateWindow(gpu_island.window);}
    if(gpu_island.layer_mode==3){
        ShelfCache *gpu_cache=(ShelfCache *)GetPropW(gpu_island.window,SHELF_CACHE_PROP);
        CHECK(gpu_cache&&gpu_cache->gpu&&gpu_cache->gpu->presenter.rooted);
        ShelfGpu *gpu=gpu_cache->gpu;
        CHECK(gpu->presenter.width==gpu->width&&gpu->presenter.height==gpu->height);
        RECT client={0};CHECK(GetClientRect(gpu_island.window,&client));
        CHECK(client.right>2&&client.bottom>2);
        PulseCompSurface *same_surface=gpu->presenter.surface;
        uint64_t allocations=gpu->surface_allocations,frames=gpu->presentations;
        /* Simulate native morph frames within the same capacity bucket. */
        CHECK(SetWindowPos(gpu_island.window,NULL,0,0,client.right-1,client.bottom-1,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
        InvalidateRect(gpu_island.window,NULL,FALSE);UpdateWindow(gpu_island.window);
        CHECK(gpu_island.layer_mode==3&&gpu_cache->gpu==gpu);
        CHECK(gpu->presenter.surface==same_surface&&gpu->surface_allocations==allocations&&gpu->presentations>frames);
        CHECK(gpu_cache->stats.presented==gpu->presentations&&gpu_cache->stats.frames==gpu->presentations);
        CHECK(gpu_cache->stats.bytes==shelf_gpu_logical_bytes(gpu));
        CHECK(SetWindowPos(gpu_island.window,NULL,0,0,client.right,client.bottom,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
        InvalidateRect(gpu_island.window,NULL,FALSE);UpdateWindow(gpu_island.window);
        CHECK(gpu->presenter.surface==same_surface&&gpu->surface_allocations==allocations);
        printf("live GPU capacity reuse: frames=%llu texture_alloc=%llu surface_alloc=%llu logical_bytes=%u submit_max_us=%llu\n",
            (unsigned long long)gpu->presentations,(unsigned long long)gpu->texture_allocations,
            (unsigned long long)gpu->surface_allocations,gpu_cache->stats.bytes,(unsigned long long)gpu_cache->stats.max_us);
        SendMessageW(gpu_island.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        UpdateWindow(gpu_island.window);
        CHECK(gpu_island.expanded==1);
        gpu_island.visual.render_quality=3;shelf_island_update(&gpu_island);
        InvalidateRect(gpu_island.window,NULL,FALSE);UpdateWindow(gpu_island.window);
        CHECK(gpu_island.layer_mode==3&&gpu_cache->gpu==gpu);
        CHECK(gpu->scale==pulse_render_gpu_samples((uint32_t)gpu->vector.scene_width/gpu->scale,(uint32_t)gpu->vector.scene_height/gpu->scale,3,gpu->mip_supported));
        CHECK(gpu->scale==1||(gpu->mips&&gpu->mip_view));
        CHECK(gpu->presenter.width==gpu->width/gpu->scale&&gpu->presenter.height==gpu->height/gpu->scale);
        printf("GPU quality scale=%u mip_supported=%u logical_bytes=%u\n",gpu->scale,gpu->mip_supported,shelf_gpu_logical_bytes(gpu));
        CHECK(!gpu->timing.active);
        printf("GPU timing: samples=%llu discarded=%llu last_us=%llu disabled=%u (nonblocking)\n",(unsigned long long)gpu->timing.samples,(unsigned long long)gpu->timing.discarded,(unsigned long long)gpu->timing.last_us,gpu->timing.disabled);
        /* A second HWND uses exactly the same D3D device/context but a
         * distinct composition target and surface; close order is arbitrary. */
        HWND peer=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"GPU peer",WS_POPUP,0,0,64,64,NULL,NULL,NULL,NULL);
        CHECK(peer&&pulse_surface_share_device(peer,gpu_island.window));
        PulseSurfaceCache *pc=NULL;
        CHECK(pulse_surface_begin_gpu(peer,64,64,16,255,14,2,&pc)==1&&pc&&pc->gpu);
        PulseGpuPool *pool=gpu->pool;
        CHECK(pc->gpu->pool==pool&&pc->gpu->device==gpu->device&&pc->gpu->context==gpu->context);
        CHECK(pc->gpu->composition!=gpu->composition&&pool->refs==2&&pool->active==pc->gpu);
        PulseSurfaceCache *blocked=NULL;
        CHECK(pulse_surface_begin_gpu(gpu_island.window,64,64,16,255,14,2,&blocked)==-1&&!blocked);
        pulse_d2d_clear(&pc->gpu->vector,RGB(22,44,66));
        CHECK(pulse_surface_end_gpu(pc,64,64)==1&&pool->active==NULL);
        CHECK(pool->used==pc->gpu->reserved+gpu->reserved&&pool->used<=PULSE_GPU_POOL_BUDGET);
        ID3D11Texture2D *retired_texture=pc->gpu->texture;
        pulse_surface_cache_destroy(peer);CHECK(DestroyWindow(peer));
        CHECK(pool->refs==1&&pool->idle_bytes==64u*64u*4u);
        peer=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"GPU peer reuse",WS_POPUP,0,0,64,64,NULL,NULL,NULL,NULL);
        CHECK(peer&&pulse_surface_share_device(peer,gpu_island.window));
        CHECK(pulse_surface_begin_gpu(peer,64,64,16,255,14,2,&pc)==1);
        CHECK(pc->gpu->texture==retired_texture&&pc->gpu->texture_reuses==1&&pc->gpu->texture_allocations==0);
        CHECK(pool->idle_hits==1&&pool->idle_bytes==0);
        pulse_d2d_clear(&pc->gpu->vector,RGB(22,44,66));
        CHECK(pulse_surface_end_gpu(pc,64,64)==1);
        printf("GPU idle source reuse: hits=%llu; active=%u idle=%u\n",(unsigned long long)pool->idle_hits,pool->used,pool->idle_bytes);
        /* A renderer marked private is never retired into the idle pool. */
        pc->gpu->private_texture=1;
        pulse_surface_cache_destroy(peer);CHECK(DestroyWindow(peer));
        CHECK(pool->refs==1&&pool->idle_bytes==0);
        peer=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"GPU peer recovery",WS_POPUP,0,0,64,64,NULL,NULL,NULL,NULL);
        CHECK(peer&&pulse_surface_share_device(peer,gpu_island.window));
        CHECK(pulse_surface_begin_gpu(peer,64,64,16,255,14,2,&pc)==1);
        pulse_d2d_clear(&pc->gpu->vector,RGB(22,44,66));CHECK(pulse_surface_end_gpu(pc,64,64)==1);
        HWND original=gpu_island.window;
        gpu_cache->gpu->presenter.failed=1;
        for(unsigned attempt=0;attempt<4&&gpu_island.window;attempt++){
            InvalidateRect(gpu_island.window,NULL,FALSE);
            UpdateWindow(gpu_island.window);
            printf("forced GPU fallback attempt=%u hwnd=%p style=%llx mode=%u\n",attempt+1,(void *)gpu_island.window,
                (unsigned long long)GetWindowLongPtrW(gpu_island.window,GWL_EXSTYLE),gpu_island.layer_mode);
        }
        CHECK(gpu_island.window&&IsWindow(gpu_island.window));
        CHECK(GetWindowLongPtrW(gpu_island.window,GWL_EXSTYLE)&WS_EX_LAYERED);
        CHECK(!(GetWindowLongPtrW(gpu_island.window,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP));
        CHECK(gpu_island.window!=original&&!IsWindow(original));
        CHECK(gpu_island.expanded==1&&gpu_island.count==3);
        ShelfCache *recovered=(ShelfCache *)GetPropW(gpu_island.window,SHELF_CACHE_PROP);
        CHECK(recovered&&!recovered->gpu&&gpu_island.layer_mode!=3);
        SendMessageW(gpu_island.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(gpu_island.expanded==0);
        CHECK(pool->refs==1&&pool->used==pc->gpu->reserved);
        CHECK(pulse_surface_begin_gpu(peer,64,64,16,255,14,2,&pc)==1);
        pulse_d2d_clear(&pc->gpu->vector,RGB(66,44,22));
        CHECK(pulse_surface_end_gpu(pc,64,64)==1);
        printf("GPU shared device: 2 HWNDs; peer survived first renderer recovery; logical reserve=%u\n",pool->used);
        pulse_surface_cache_destroy(peer);CHECK(DestroyWindow(peer));
        puts("live island GPU draw and forced CPU fallback passed");
    }else puts("live island GPU unavailable; CPU fallback retained");
    CHECK(shelf_island_close(&gpu_island));
    CHECK(SetEnvironmentVariableW(L"PULSE_SHELF_GPU",old_gpu_len>0&&old_gpu_len<8?old_gpu:NULL));
    Island system={0};system.visual=(ShelfVisual){.opacity=255,.island_width=100,.island_height=100,.island_radius=18,.island_style=6};
    CHECK(shelf_island_open(&system));
    InvalidateRect(system.window,NULL,FALSE);UpdateWindow(system.window);
    CHECK(system.window&&IsWindow(system.window));
    if(pulse_backdrop_active(system.window)){
        CHECK(system.layer_mode==3&&!(GetWindowLongPtrW(system.window,GWL_EXSTYLE)&WS_EX_LAYERED));
        RECT bounds={0};CHECK(GetWindowRgnBox(system.window,&bounds)==ERROR);
        RECT client={0},outer={0};
        LONG_PTR style=GetWindowLongPtrW(system.window,GWL_STYLE);
        CHECK((style&(WS_CAPTION|WS_THICKFRAME))==(WS_CAPTION|WS_THICKFRAME));
        CHECK((style&(WS_SYSMENU|WS_MINIMIZEBOX|WS_MAXIMIZEBOX))==0);
        CHECK(GetClientRect(system.window,&client)&&GetWindowRect(system.window,&outer));
        CHECK(client.right==outer.right-outer.left&&client.bottom==outer.bottom-outer.top);
        puts("DWM Acrylic uses a clean overlapped frame (no phantom close box), full client area and native corners");
    }else puts("DWM system backdrop unavailable; ordinary renderer retained");
    system.visual.island_style=0;shelf_island_update(&system);
    CHECK(system.window&&IsWindow(system.window)&&!pulse_backdrop_active(system.window));
    CHECK(shelf_island_close(&system));
    Island unconsented={0};unconsented.visual=(ShelfVisual){.opacity=255,.island_style=8,.island_position=9};
    CHECK(shelf_island_open(&unconsented));
    CHECK(!pulse_liquid_enabled(unconsented.window)&&!unconsented.liquid_allowed);
    RECT hit={0};CHECK(GetWindowRect(unconsented.window,&hit));
    LPARAM center=MAKELPARAM((hit.left+hit.right)/2,(hit.top+hit.bottom)/2);
    CHECK(SendMessageW(unconsented.window,WM_NCHITTEST,0,center)==HTCLIENT);
    const int grip_x=(hit.right-hit.left)/2,grip_y=(hit.bottom-hit.top)/2;
    SendMessageW(unconsented.window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(grip_x,grip_y));
    CHECK(GetCapture()==unconsented.window);
    SendMessageW(unconsented.window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(grip_x+40,grip_y+24));
    RECT moved={0};CHECK(GetWindowRect(unconsented.window,&moved));
    CHECK(moved.left==hit.left+40&&moved.top==hit.top+24);
    SendMessageW(unconsented.window,WM_LBUTTONUP,0,MAKELPARAM(grip_x,grip_y));
    CHECK(GetCapture()!=unconsented.window);
    CHECK(shelf_island_close(&unconsented));
    uint32_t input_event=0;
    Island input={0};input.user=&input_event;input.event=capture_event;
    input.drop=accept_one;input.drop_ready=1;input.visual.opacity=255;
    CHECK(shelf_island_open(&input)&&input.target);
    input.recording=1;
    SendMessageW(input.window,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON2),0);
    CHECK(input_event==3&&!input.recording&&input.visual.trigger==4&&
          input.visual.hotkey_key==VK_XBUTTON2&&!input.visual.hotkey_mods&&!input.hotkey_registered);
    input_event=0;
    SendMessageW(input.window,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON1),0);
    CHECK(!input_event);
    SendMessageW(input.window,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON2),0);
    CHECK(input_event==1);
    /* Custom unified right-click menu: must be HTCLIENT (never click-through) and dispatch click */
    input_event=0;
    SendMessageW(input.window,WM_RBUTTONUP,0,MAKELPARAM(16,16));
    CHECK(input.menu_window&&IsWindow(input.menu_window));
    RECT mrc={0};CHECK(GetWindowRect(input.menu_window,&mrc));
    CHECK(SendMessageW(input.menu_window,WM_NCHITTEST,0,MAKELPARAM((mrc.left+mrc.right)/2,mrc.top+20))==HTCLIENT);
    SendMessageW(input.menu_window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(24,20));
    SendMessageW(input.menu_window,WM_LBUTTONUP,0,MAKELPARAM(24,20));
    CHECK(input.menu_window==NULL&&input_event==1);
    /* GSMTC Now Playing card & Live HUD rendering */
    input.visual.widget_media=1;
    input.media_active=1;input.media_playing=1;input.media_pos_ms=45000;input.media_dur_ms=180000;
    lstrcpynW(input.media_title,L"Test Track",64);
    lstrcpynW(input.media_artist,L"Test Artist",64);
    shelf_island_update(&input);
    InvalidateRect(input.window,NULL,FALSE);UpdateWindow(input.window);
    input.hud_kind=1;input.hud_value=64;input.hud_until_ms=shelf_now_ms()+1500;
    InvalidateRect(input.window,NULL,FALSE);UpdateWindow(input.window);
    /* Stage 2: multi-tab expanded view + 2x2 visual file shelf cards + D2D vector icons */
    input.expanded=1;
    input.count=2;input.shelf_slot_count=2;input.shelf_slot_selected=0;
    input.shelf_slot_ids[0]=101;input.shelf_slot_ids[1]=102;
    lstrcpynW(input.shelf_slot_names[0],L"design.png",40);
    lstrcpynW(input.shelf_slot_names[1],L"notes.md",40);
    for(uint32_t tab=0;tab<3;tab++){
        input.active_tab=tab;
        shelf_island_update(&input);
        InvalidateRect(input.window,NULL,FALSE);UpdateWindow(input.window);
        CHECK(input.window&&IsWindow(input.window));
    }
    input.active_tab=0;input.expanded=0;input.shelf_slot_count=0;input.shelf_slot_selected=-1;
    /* Stage 3: top-edge auto-hide anti-overlap tucking + weather detail + follow-cursor monitor */
    lstrcpynW(input.weather_detail,L"香港 ⛅ 24°C · 体感 22°C · 湿度 58%",48);
    input.visual.auto_hide=1;input.visual.motion=0;input.visual.island_position=0;
    input.visual.island_monitor=PULSE_MONITOR_FOLLOW_CURSOR;
    shelf_island_update(&input);
    InvalidateRect(input.window,NULL,FALSE);UpdateWindow(input.window);
    RECT tucked_rc={0};CHECK(GetWindowRect(input.window,&tucked_rc));
    CHECK(!input.tucked||(tucked_rc.bottom-tucked_rc.top)<shelf_dpi_scale(input.window,20));
    input.visual.auto_hide=0;input.visual.island_monitor=0;
    shelf_island_update(&input);
    CHECK(!input.tucked);
    input.hud_kind=0;input.media_active=0;input.media_playing=0;
    data=shelf_drag_data(source_path,sizeof(source_path)-1);CHECK(data);
    POINTL drop_point={0};DWORD effect=DROPEFFECT_COPY;
    CHECK(IDropTarget_Drop((IDropTarget *)input.target,&data->iface,0,drop_point,&effect)==S_OK);
    CHECK(effect==DROPEFFECT_COPY&&input.feedback==6);
    input.drop=reject;effect=DROPEFFECT_COPY;
    CHECK(IDropTarget_Drop((IDropTarget *)input.target,&data->iface,0,drop_point,&effect)==S_OK);
    CHECK(effect==DROPEFFECT_NONE&&input.feedback==3);
    IDataObject_Release(&data->iface);
    SendMessageW(input.window,WM_CLOSE,0,0);
    CHECK(!input.window);
    DWORD before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(int i=0;i<24;i++) {
        Island s={0};s.count=4;s.selected=1;s.drop=reject;s.drop_ready=1;s.visual=(ShelfVisual){.motion=1,.opacity=255,.icons=1,.hotkey_key=VK_SPACE,.hotkey_mods=3,.effect=1};
        CHECK(shelf_island_open(&s)&&IsWindow(s.window));
        CHECK(s.target!=NULL);
        IAccessible *accessible=NULL;
        CHECK(AccessibleObjectFromWindow(s.window,OBJID_CLIENT,&IID_IAccessible,(void **)&accessible)==S_OK&&accessible!=NULL);
        LONG child_count=0;
        CHECK(IAccessible_get_accChildCount(accessible,&child_count)==S_OK&&child_count==1);
        VARIANT child;sa_variant(&child,1);
        BSTR name=NULL;
        CHECK(IAccessible_get_accName(accessible,child,&name)==S_OK&&name!=NULL);
        SysFreeString(name);IAccessible_Release(accessible);
        CHECK(s.access!=NULL);
        ShelfUia *root=shelf_uia_root(s.access);
        CHECK(root!=NULL);
        IRawElementProviderFragmentRoot *fragment_root=NULL;
        CHECK(root->simple.lpVtbl->QueryInterface(&root->simple,&su_root_id,(void **)&fragment_root)==S_OK);
        IRawElementProviderFragment *first=NULL;
        CHECK(root->fragment.lpVtbl->Navigate(&root->fragment,NavigateDirection_FirstChild,&first)==S_OK&&first!=NULL);
        IRawElementProviderSimple *simple=NULL;
        CHECK(first->lpVtbl->QueryInterface(first,&su_simple_id,(void **)&simple)==S_OK);
        VARIANT property;
        CHECK(simple->lpVtbl->GetPropertyValue(simple,SU_NAME,&property)==S_OK&&V_VT(&property)==VT_BSTR&&V_BSTR(&property)!=NULL);
        VariantClear(&property);
        CHECK(simple->lpVtbl->GetPropertyValue(simple,SU_TYPE,&property)==S_OK&&V_I4(&property)==SU_BUTTON);
        VariantClear(&property);
        struct UiaRect bounds;
        CHECK(first->lpVtbl->get_BoundingRectangle(first,&bounds)==S_OK&&bounds.width>0&&bounds.height>0);
        SAFEARRAY *rid=NULL;
        CHECK(first->lpVtbl->GetRuntimeId(first,&rid)==S_OK&&rid!=NULL);
        SafeArrayDestroy(rid);
        IUnknown *pattern=NULL;
        CHECK(simple->lpVtbl->GetPatternProvider(simple,SU_INVOKE,&pattern)==S_OK&&pattern!=NULL);
        IInvokeProvider *invoker=NULL;
        CHECK(pattern->lpVtbl->QueryInterface(pattern,&su_invoke_id,(void **)&invoker)==S_OK);
        pattern->lpVtbl->Release(pattern);
        CHECK(invoker->lpVtbl->Invoke(invoker)==S_OK);
        MSG posted;
        CHECK(PeekMessageW(&posted,s.window,SHELF_A11Y_INVOKE,SHELF_A11Y_INVOKE,PM_REMOVE));
        DispatchMessageW(&posted);
        CHECK(s.expanded==1);
        /* The old action binding must not invoke a different target after morph. */
        CHECK(invoker->lpVtbl->Invoke(invoker)==SU_UNAVAILABLE);
        SendMessageW(s.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(s.expanded==0);
        invoker->lpVtbl->Release(invoker);
        simple->lpVtbl->Release(simple);
        first->lpVtbl->Release(first);
        fragment_root->lpVtbl->Release(fragment_root);
        IDropTarget *drop=(IDropTarget *)s.target;
        void *queried=NULL;
        CHECK(IDropTarget_QueryInterface(drop,&IID_IDropTarget,&queried)==S_OK&&queried==drop);
        IDropTarget_Release((IDropTarget *)queried);
        s.count=5;shelf_island_update(&s);
        CHECK(s.shown_count==5&&s.previous_count==4);
        SendMessageW(s.window,WM_MOUSEMOVE,0,MAKELPARAM(10,10));
        CHECK(s.hovered==1&&s.hover_track.target==1.0f);
        SendMessageW(s.window,WM_MOUSELEAVE,0,0);
        CHECK(s.hovered==0&&s.hover_track.target==0.0f);
        SendMessageW(s.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(s.expanded==1);
        /* Verify dynamic Tools tab hiding when all tools are disabled */
        s.visual.widget_timer=0;s.visual.widget_weather=0;s.lua_active=0;s.active_tab=2;
        shelf_island_update(&s);
        InvalidateRect(s.window,NULL,FALSE);UpdateWindow(s.window);
        SendMessageW(s.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(s.expanded==0);
        CHECK(shelf_island_close(&s));
        CHECK(!s.window&&!s.target);
        CHECK(root->simple.lpVtbl->GetPropertyValue(&root->simple,SU_NAME,&property)==SU_UNAVAILABLE);
        su_release(root);
    }
    DWORD after=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    printf("island repeated open/expand/close: GDI before=%lu after=%lu\n",(unsigned long)before,(unsigned long)after);
    CHECK(after<=before+8);
    PROCESS_MEMORY_COUNTERS pm={.cb=sizeof(pm)};
    CHECK(GetProcessMemoryInfo(GetCurrentProcess(),&pm,sizeof(pm)));
    printf("working_set=%llu peak=%llu bytes\n",(unsigned long long)pm.WorkingSetSize,(unsigned long long)pm.PeakWorkingSetSize);
    return 0;
}
