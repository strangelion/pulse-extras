/* Synthetic pixels only; no OpenPets dependency or commercial assets. */
#include "../../shared/companion/pet_surface_win32.h"
#include "../../shared/render/sprite.h"
#include "../../shared/companion/pet_menu_strings_win32.h"
#include "../../shared/companion/pet_idle_policy.h"
#include "../../shared/companion/pet_wardrobe_clock.h"
#include "../../shared/companion/pet_gaze_policy.h"
#include "../../shared/companion/pet_frame_deadline.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "pet surface test failed at line %d (win32=%lu)\n", \
        __LINE__, (unsigned long)GetLastError()); goto cleanup; \
} } while (0)

static size_t pixel_offset(unsigned row, unsigned col, unsigned x, unsigned y) {
    return ((size_t)(row * PET_FRAME_HEIGHT + y) * PET_FRAME_WIDTH * 8u +
        col * PET_FRAME_WIDTH + x) * 4u;
}

/* Independent scalar reference using the original exact sampling rule. */
static int matches_reference(const pet_surface *surface, const uint8_t *atlas,
    unsigned row, unsigned col) {
    for (unsigned y = 0; y < surface->height; ++y)
        for (unsigned x = 0; x < surface->width; ++x) {
            double fx = ((double)x + .5) * PET_FRAME_WIDTH / surface->width - .5;
            double fy = ((double)y + .5) * PET_FRAME_HEIGHT / surface->height - .5;
            fx = fmax(0, fmin(fx, PET_FRAME_WIDTH - 1));
            fy = fmax(0, fmin(fy, PET_FRAME_HEIGHT - 1));
            unsigned x0=(unsigned)fx,y0=(unsigned)fy;
            unsigned x1=x0+1<PET_FRAME_WIDTH?x0+1:x0,y1=y0+1<PET_FRAME_HEIGHT?y0+1:y0;
            double u=fx-x0,v=fy-y0;
            double weights[4]={(1-u)*(1-v),u*(1-v),(1-u)*v,u*v};
            const uint8_t *p[4]={atlas+pixel_offset(row,col,x0,y0),atlas+pixel_offset(row,col,x1,y0),
                atlas+pixel_offset(row,col,x0,y1),atlas+pixel_offset(row,col,x1,y1)};
            const uint8_t *dst=surface->pixels+((size_t)y*surface->width+x)*4;
            for(unsigned k=0;k<4;k++){
                double value=0;
                for(unsigned j=0;j<4;j++)value+=weights[j]*p[j][3]*(k==3?1.0:p[j][2-k]/255.0);
                if(fabs(dst[k]-value)>1.6)return 0;
                if(k<3&&dst[k]>dst[3])return 0;
            }
        }
    return 1;
}

static DWORD WINAPI wrong_thread(LPVOID opaque) {
    return pet_surface_close(opaque) == PET_SURFACE_WRONG_THREAD ? 0 : 1;
}

typedef struct {
    size_t live[12], peak[12];
    unsigned denied_kind;
    unsigned cleanup_failures;
} quota_fixture;

static int fixture_reserve(void *userdata, uint32_t kind, size_t amount) {
    quota_fixture *q = userdata;
    if (kind >= 12 || q->denied_kind == kind) return 0;
    const size_t limit = kind == PET_RESOURCE_DIB ? 2u * 384 * 416 * 4 :
        ((kind == PET_RESOURCE_MEMORY_DC || kind == PET_RESOURCE_WINDOW) ? 2u : 1u);
    if (!amount || amount > limit - q->live[kind]) return 0;
    q->live[kind] += amount;
    if (q->live[kind] > q->peak[kind]) q->peak[kind] = q->live[kind];
    return 1;
}

static void fixture_release(void *userdata, uint32_t kind, size_t amount) {
    quota_fixture *q = userdata;
    if (kind >= 12 || !amount || amount > q->live[kind]) {
        ++q->cleanup_failures;
        return;
    }
    q->live[kind] -= amount;
}

static void fixture_failed(void *userdata, uint32_t kind) {
    quota_fixture *q = userdata;
    (void)kind;
    ++q->cleanup_failures;
}

static int fixture_drained(const quota_fixture *q) {
    for (unsigned i = 0; i < 12; ++i) if (q->live[i]) return 0;
    return !q->cleanup_failures;
}

/* Exact alpha parity with the full CPU path, including guard bytes,
 * noninteger scaling, transparent RGB, and rejected source ranges. */
static int alpha_fixture(void){
    uint8_t src[7u*5u*4u],full[13u*11u*4u],alpha[13u*11u*4u];
    const unsigned sizes[][2]={{1,1},{3,3},{4,5},{7,8},{13,11}};
    for(unsigned i=0;i<sizeof(src);i++)src[i]=(uint8_t)(i*37u);
    for(unsigned n=0;n<sizeof(sizes)/sizeof(sizes[0]);n++){
        unsigned w=sizes[n][0],h=sizes[n][1];
        memset(alpha,0xa5,sizeof(alpha));
        if(!pulse_sprite_rgba_to_bgra(src,sizeof(src),7,5,2,1,3,3,full,sizeof(full),w,h)||
           !pulse_sprite_alpha(src,sizeof(src),7,5,2,1,3,3,alpha,sizeof(alpha),w,h))return 0;
        for(unsigned i=0;i<w*h*4u;i++)
            if(alpha[i]!=(i%4u==3u?full[i]:0xa5u))return 0;
        for(size_t i=(size_t)w*h*4u;i<sizeof(alpha);i++)if(alpha[i]!=0xa5u)return 0;
    }
    memset(alpha,0xa5,sizeof(alpha));
    if(pulse_sprite_alpha(src,sizeof(src)-1,7,5,2,1,3,3,alpha,sizeof(alpha),13,11))return 0;
    for(size_t i=0;i<sizeof(alpha);i++)if(alpha[i]!=0xa5u)return 0;
    return 1;
}

int main(void) {
    int rc = 1;
    const size_t bytes = (size_t)1536 * 2288 * 4;
    uint8_t *atlas = calloc(1, bytes);
    uint8_t *out = malloc(PET_FRAME_BYTES);
    pet_surface surface = {0};
    HANDLE thread = NULL;
    HMENU radio = NULL;
    MENUITEMINFOW item = {0};
    quota_fixture q = {{0}, {0}, UINT32_MAX, 0};
    const pet_resources budget = {&q, fixture_reserve, fixture_release, fixture_failed, NULL};
    CHECK(atlas && out);
    CHECK(pet_gaze_latency_bucket(0)==0&&pet_gaze_latency_bucket(15)==0);
    CHECK(pet_gaze_latency_bucket(16)==1&&pet_gaze_latency_bucket(1007)==62);
    CHECK(pet_gaze_latency_bucket(1008)==63&&pet_gaze_latency_bucket(UINT32_MAX)==63);
    uint64_t latency_bins[PET_GAZE_LATENCY_BINS]={0};
    CHECK(!pet_gaze_latency_summary(latency_bins).samples);
    latency_bins[1]=50;latency_bins[4]=45;latency_bins[7]=4;latency_bins[63]=1;
    pet_gaze_latency latency=pet_gaze_latency_summary(latency_bins);
    CHECK(latency.samples==100&&latency.p50_ms==16&&latency.p95_ms==64&&latency.p99_ms==112);
    latency_bins[63]=100;
    CHECK(pet_gaze_latency_summary(latency_bins).p99_ms==1008);
    CHECK(pet_gaze_population_interval(1)==100);
    CHECK(pet_gaze_population_interval(8)==100);
    CHECK(pet_gaze_population_interval(9)==200);
    CHECK(pet_gaze_population_interval(32)==200);
    CHECK(pet_gaze_population_interval(33)==350);
    CHECK(pet_gaze_population_interval(64)==350);
    CHECK(pet_gaze_population_interval(65)==500);
    CHECK(pet_gaze_population_interval(128)==500);
    CHECK(pet_gaze_poll_after(1000,100,1)==1100);
    CHECK(pet_gaze_poll_after(1000,500,1)>1000&&pet_gaze_poll_after(1000,500,1)<=1500);
    CHECK(pet_gaze_poll_after(1000,500,1)!=pet_gaze_poll_after(1000,500,2));
    CHECK(pet_gaze_poll_after(1500,500,1)==pet_gaze_poll_after(1000,500,1)+500);
    CHECK(!pet_surface_position_matches(&surface,0,0));
    surface.position_known=TRUE;surface.position_x=-100;surface.position_y=50;
    CHECK(pet_surface_position_matches(&surface,-100,50));
    CHECK(!pet_surface_position_matches(&surface,-99,50));
    surface.position_known=FALSE;
    CHECK(pet_deadline_wait(1080,pet_frame_deadline(1000,100))==20);
    CHECK(pet_deadline_wait(1100,pet_frame_deadline(1000,100))==0);
    CHECK(pet_deadline_wait(1500,pet_frame_deadline(1000,100))==0);
    CHECK(pet_deadline_wait(0,UINT64_MAX)==UINT32_MAX-1u);
    CHECK(pet_frame_deadline(UINT64_MAX-1u,10)==UINT64_MAX);
    pet_gaze stationary;pet_gaze_reset(&stationary);
    CHECK(!pet_gaze_stationary(&stationary,100,0,0));
    CHECK(pet_gaze_observe(&stationary,100,0,0,0,0)==PET_GAZE_NONE);
    CHECK(pet_gaze_stationary(&stationary,200,0,0)&&stationary.next==300);
    CHECK(!pet_gaze_stationary(&stationary,300,100,0));
    CHECK(pet_gaze_observe(&stationary,300,100,0,0,0)==4);
    CHECK(!pet_gaze_stationary(&stationary,1499,100,0));
    CHECK(pet_gaze_stationary(&stationary,1500,100,0)&&stationary.direction==PET_GAZE_NONE);
    CHECK(!pet_gaze_stationary(&stationary,1600,101,0));
    pet_render_diag pose={.magic=PET_RENDER_DIAG_MAGIC};
    pet_render_gaze_note(&pose,TRUE);
    pet_render_note(&pose,PET_RENDER_CPU,0);
    pet_render_input_note(&pose,FALSE);
    CHECK((pose.status&PET_RENDER_GAZE_STATIC_FLAG)!=0);
    pet_render_gaze_note(&pose,FALSE);
    CHECK((pose.status&PET_RENDER_GAZE_STATIC_FLAG)==0);
    CHECK(alpha_fixture());
    wchar_t scratch_name[16], escaped_name[16];
    CHECK(pulse_menu_escape_utf8("A&B", scratch_name, 16, escaped_name, 16));
    CHECK(!wcscmp(escaped_name, L"A&&B"));
    CHECK(!pulse_menu_escape_utf8("A&B", scratch_name, 16, escaped_name, 4));
    CHECK(!escaped_name[0]);
    CHECK(!pulse_menu_escape_utf8("\xff", scratch_name, 16, escaped_name, 16));
    CHECK(!escaped_name[0]);
    CHECK(!pulse_menu_escape_utf8("too long", scratch_name, 2, escaped_name, 16));
    CHECK(!escaped_name[0]);
    radio = CreatePopupMenu();
    CHECK(radio);
    CHECK(AppendMenuW(radio, MF_STRING | MF_CHECKED, 517, L"Automatic"));
    CHECK(AppendMenuW(radio, MF_SEPARATOR, 0, NULL));
    CHECK(AppendMenuW(radio, MF_STRING, 500, L"Default"));
    CHECK(AppendMenuW(radio, MF_STRING | MF_CHECKED, 100, L"Independent toggle"));
    CHECK(pulse_menu_mark_radio(radio, 517));
    CHECK(!pulse_menu_mark_radio(radio, 500));
    CHECK(!pulse_menu_mark_radio(radio, 999));
    item.cbSize = sizeof(item);
    item.fMask = MIIM_FTYPE | MIIM_STATE;
    CHECK(GetMenuItemInfoW(radio, 517, FALSE, &item));
    CHECK((item.fType & MFT_RADIOCHECK) && (item.fState & MFS_CHECKED));
    CHECK(GetMenuItemInfoW(radio, 500, FALSE, &item));
    CHECK(!(item.fType & MFT_RADIOCHECK) && !(item.fState & MFS_CHECKED));
    CHECK(GetMenuItemInfoW(radio, 100, FALSE, &item));
    CHECK(!(item.fType & MFT_RADIOCHECK) && (item.fState & MFS_CHECKED));
    CHECK(DestroyMenu(radio));
    radio = NULL;
    CHECK(!pet_menu_idle_expired(100, 20099));
    CHECK(pet_menu_idle_expired(100, 20100));
    CHECK(!pet_menu_idle_expired(100, 99));
    /* All sixteen sector centers, clockwise from up. */
    for (unsigned i = 0; i < 16; ++i) {
        double angle = i * 0.39269908169872415481;
        CHECK(pet_gaze_direction(100 * sin(angle), -100 * cos(angle)) == (int)i);
    }
    /* Compare the vector classification against the old angle formula. */
    for(int y=-128;y<=128;y++)for(int x=-128;x<=128;x++){
        int expected=PET_GAZE_NONE;
        if(x*x+y*y>576){
            const double sector_angle=0.39269908169872415481;
            expected=((int)floor((atan2((double)x,-(double)y)+sector_angle/2.0)/sector_angle)+16)%16;
        }
        CHECK(pet_gaze_direction((double)x,(double)y)==expected);
    }
    CHECK(pet_gaze_direction(NAN,1)==PET_GAZE_NONE);
    CHECK(pet_gaze_direction(1,INFINITY)==PET_GAZE_NONE);
    CHECK(pet_gaze_direction(24, 0) == PET_GAZE_NONE);
    CHECK(pet_gaze_direction(25, 0) == 4);
    CHECK(pet_gaze_direction(-100, 0) == 12);
    CHECK(pet_gaze_direction(100, 100) == 6);
    pet_gaze gaze;
    pet_gaze_reset(&gaze);
    CHECK(pet_gaze_observe(&gaze, 100, 0, -100, 0, 0) == PET_GAZE_NONE);
    CHECK(pet_gaze_observe(&gaze, 200, 100, 0, 0, 0) == 4 && gaze.next == 300);
    CHECK(pet_gaze_observe(&gaze, 1399, 100, 0, 0, 0) == 4);
    CHECK(pet_gaze_observe(&gaze, 1400, 100, 0, 0, 0) == PET_GAZE_NONE);
    pet_gaze_suspend(&gaze, 1500);
    CHECK(pet_gaze_observe(&gaze, 1679, 0, 100, 0, 0) == PET_GAZE_NONE);
    CHECK(gaze.next == 1680);
    CHECK(pet_gaze_observe(&gaze, 1680, 0, 100, 0, 0) == PET_GAZE_NONE);
    CHECK(pet_gaze_observe(&gaze, 1780, 0, 101, 0, 0) == 8);
    /* Negative desktop origin, explicit center anchor and resized window. */
    pet_gaze_reset(&gaze);
    CHECK(pet_gaze_observe_bounds(&gaze, 2000, -1200, -400,
        -1300, -500, -1100, -300, 0.5, 0.5) == PET_GAZE_NONE);
    CHECK(pet_gaze_observe_bounds(&gaze, 2100, -1000, -400,
        -1300, -500, -1100, -300, 0.5, 0.5) == 4);
    CHECK(pet_gaze_observe_bounds(&gaze, 2200, -1100, -200,
        -1300, -500, -900, -100, 0.5, 0.5) == 8);
    CHECK(pet_gaze_observe_bounds(&gaze, 2300, -1100, -400,
        -1300, -500, -900, -100, 0.5, 1.0) == 0);
    CHECK(pet_gaze_observe_bounds(&gaze, 2400, 0, 0,
        10, 10, 10, 20, 0.5, 1.0) == PET_GAZE_NONE);
    CHECK(!gaze.seeded && gaze.next == 2500);
    CHECK(pet_gaze_observe_bounds(&gaze, 2500, 100, 0,
        0, 0, 200, 200, 0.5, 0.5) == PET_GAZE_NONE);
    CHECK(pet_gaze_observe_bounds(&gaze, 2600, 100, 100,
        0, 0, 200, 200, 0.5, 0.5) == PET_GAZE_NONE);
    CHECK(pet_gaze_eligible(2, 1, 1, 0, 0, 0, 0));
    CHECK(!pet_gaze_eligible(1, 1, 1, 0, 0, 0, 0));
    CHECK(!pet_gaze_eligible(2, 1, 0, 0, 0, 0, 0));
    CHECK(!pet_gaze_eligible(2, 1, 1, 1, 0, 0, 0));
    CHECK(!pet_gaze_eligible(2, 1, 1, 0, 1, 0, 0));
    CHECK(!pet_gaze_eligible(2, 1, 1, 0, 0, 1, 0));
    CHECK(!pet_gaze_eligible(2, 1, 1, 0, 0, 0, 3));
    CHECK(pet_wardrobe_wait_ms(0, 0) == 15000);
    CHECK(pet_wardrobe_wait_ms(44, 999) == 15000);
    CHECK(pet_wardrobe_wait_ms(45, 1) == 14999);
    CHECK(pet_wardrobe_wait_ms(59, 999) == 1);
    CHECK(pet_wardrobe_wait_ms(60, 0) == 15000);
    CHECK(pet_wardrobe_wait_ms(59, 1000) == 15000);
    CHECK(!pet_wardrobe_switch_due(0, 0, 1, 0));
    CHECK(!pet_wardrobe_switch_due(1, 1, 1, 0));
    CHECK(pet_wardrobe_switch_due(1, 0, 16, 0));
    CHECK(!pet_wardrobe_switch_due(1, 0, 16, UINT32_C(1) << 16));
    CHECK(!pet_wardrobe_switch_due(1, 0, UINT32_MAX, 0));
    CHECK(pet_wardrobe_switch_due(1, 1, 0, 0));
    pet_idle_policy idle = {0};
    CHECK(pet_idle_delay(0) == 120000 && pet_idle_delay(UINT32_MAX) == 240000);
    CHECK(pet_idle_choose(&idle, 2, 1, 0, 0, 0) == PET_IDLE_NONE && !idle.opportunity);
    pet_idle_toggle(&idle, 0);
    pet_idle_toggle(&idle, 1);
    CHECK(pet_idle_choose(&idle, 2, 1, 10, 0, 0) == PET_IDLE_NONE && idle.opportunity == 120010);
    CHECK(pet_idle_choose(&idle, 2, 1, 120009, 0, 0) == PET_IDLE_NONE);
    CHECK(pet_idle_choose(&idle, 2, 1, 120010, 0, 0) == 0);
    CHECK(!idle.played); /* reservation is not presentation */
    pet_idle_started(&idle, 0, 120010);
    CHECK(pet_idle_choose(&idle, 2, 1, 120020, 0, 0) == PET_IDLE_NONE);
    CHECK(pet_idle_choose(&idle, 2, 1, 240020, 0, 0) == 1);
    pet_idle_started(&idle, 1, 240020);
    CHECK(pet_idle_choose(&idle, 2, 1, 240030, 0, 0) == PET_IDLE_NONE);
    CHECK(pet_idle_choose(&idle, 2, 1, 360030, 0, 0) == PET_IDLE_NONE);
    CHECK(idle.opportunity == 480030); /* activity 0 still cooling down */
    CHECK(pet_idle_choose(&idle, 2, 1, 480030, 0, 0) == 0);
    pet_idle_interrupt(&idle); /* ordinary cancellation preserves history */
    CHECK(idle.played == 3 && !idle.failed);
    pet_idle_failed(&idle, 0);
    CHECK(pet_idle_choose(&idle, 2, 1, 500000, 0, 0) == PET_IDLE_NONE);
    CHECK(pet_idle_choose(&idle, 2, 0, 550000, 0, 0) == PET_IDLE_NONE && !idle.opportunity);
    CHECK(pet_idle_choose(&idle, 2, 1, 600000, 0, 0) == PET_IDLE_NONE);
    CHECK(pet_idle_choose(&idle, 2, 1, 720000, 0, UINT32_MAX) == 1);
    pet_idle_failed(&idle, 1);
    CHECK(pet_idle_choose(&idle, 2, 1, 1000000, 0, 0) == PET_IDLE_NONE && !idle.opportunity);
    pet_language lang = PET_LANGUAGE_SYSTEM;
    CHECK(pet_language_parse(L"zh-CN", &lang) && lang == PET_LANGUAGE_ZH_CN);
    CHECK(!pet_language_parse(L"invalid", &lang) && lang == PET_LANGUAGE_ZH_CN);
    CHECK(pet_language_parse(L"zh-TW", &lang) && lang == PET_LANGUAGE_ZH_TW);
    CHECK(pet_language_parse(L"en-US", &lang) && lang == PET_LANGUAGE_EN_US);
    CHECK(pet_language_parse(L"system", &lang) && lang == PET_LANGUAGE_SYSTEM);
    CHECK(pet_language_resolve(lang, 0x0804) == PET_LANGUAGE_ZH_CN);
    CHECK(pet_language_resolve(lang, 0x0404) == PET_LANGUAGE_ZH_TW);
    CHECK(pet_language_resolve(lang, 0x0c04) == PET_LANGUAGE_ZH_TW);
    CHECK(pet_language_resolve(lang, 0x1004) == PET_LANGUAGE_ZH_CN);
    CHECK(pet_language_resolve(lang, 0x0409) == PET_LANGUAGE_EN_US);
    CHECK(wcscmp(pet_menu_labels(PET_LANGUAGE_ZH_CN, 0x0409).exit, L"退出桌宠") == 0);
    CHECK(wcscmp(pet_menu_labels(PET_LANGUAGE_ZH_TW, 0x0804).topmost, L"視窗置頂") == 0);
    CHECK(wcscmp(pet_menu_labels(PET_LANGUAGE_EN_US, 0x0804).size, L"Size") == 0);
    size_t first = pixel_offset(10, 7, 0, 0);
    size_t last = pixel_offset(10, 7, 191, 207);
    atlas[first] = 200; atlas[first + 1] = 100;
    atlas[first + 2] = 50; atlas[first + 3] = 128;
    atlas[last] = 255; atlas[last + 1] = 17;
    atlas[last + 2] = 100; atlas[last + 3] = 255;
    atlas[first + 4] = 255; /* transparent nonzero RGB must be cleared */
    CHECK(pet_frame_bgra(atlas, bytes, 2, 10, 7, out, PET_FRAME_BYTES) == PET_SURFACE_OK);
    CHECK(out[0] == 25 && out[1] == 50 && out[2] == 100 && out[3] == 128);
    CHECK(out[4] == 0 && out[5] == 0 && out[6] == 0 && out[7] == 0);
    CHECK(out[PET_FRAME_BYTES - 4] == 100 && out[PET_FRAME_BYTES - 3] == 17 &&
        out[PET_FRAME_BYTES - 2] == 255 && out[PET_FRAME_BYTES - 1] == 255);
    CHECK(pet_frame_bgra(atlas, bytes, 2, 11, 0, out, PET_FRAME_BYTES) == PET_SURFACE_INVALID);
    CHECK(pet_frame_bgra(atlas, bytes - 1, 2, 10, 7, out, PET_FRAME_BYTES) == PET_SURFACE_INVALID);
    CHECK(pet_frame_bgra(atlas, bytes, 2, 10, 7, atlas, PET_FRAME_BYTES) == PET_SURFACE_INVALID);
    CHECK(pet_frame_bgra(atlas, bytes, 1, 0, 0, out, PET_FRAME_BYTES) == PET_SURFACE_INVALID);

    CHECK(pet_surface_open(&surface, FALSE, TRUE) == PET_SURFACE_OK);
    pet_render_diag render_diag={.magic=PET_RENDER_DIAG_MAGIC};
    surface.render_diag=&render_diag;
    CHECK(!IsWindowVisible(surface.window));
    CHECK(!surface.schedule_dirty);
    SendMessageW(surface.window, WM_TIMECHANGE, 0, 0);
    CHECK(surface.schedule_dirty);
    surface.schedule_dirty = FALSE;
    SendMessageW(surface.window, WM_SETTINGCHANGE, 0, 0);
    CHECK(surface.schedule_dirty);
    HCURSOR arrow = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    CHECK(arrow != NULL);
    CHECK((HCURSOR)GetClassLongPtrW(surface.window, GCLP_HCURSOR) == arrow);
    LONG_PTR styles = GetWindowLongPtrW(surface.window, GWL_EXSTYLE);
    CHECK((styles & (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) ==
        (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT));
    CHECK(pet_surface_show(&surface, TRUE) == PET_SURFACE_INVALID);
    CHECK(render_diag.status==PET_RENDER_UNKNOWN&&render_diag.frames==0);
    CHECK(pet_surface_present(&surface, atlas, bytes, 2, 11, 7, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(render_diag.status==PET_RENDER_UNKNOWN&&render_diag.frames==0);
    CHECK(pet_surface_present(&surface, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK((render_diag.status&0xffff)==PET_RENDER_CPU&&render_diag.frames==1);
    CHECK(pet_surface_policy(&surface,FALSE,TRUE)==PET_SURFACE_OK);
    CHECK((GetWindowLongPtrW(surface.window,GWL_EXSTYLE)&WS_EX_TRANSPARENT)!=0);
    CHECK((render_diag.status&PET_RENDER_INPUT_PASS_FLAG)!=0);
    CHECK(pet_surface_policy(&surface,FALSE,FALSE)==PET_SURFACE_OK);
    CHECK((GetWindowLongPtrW(surface.window,GWL_EXSTYLE)&WS_EX_TRANSPARENT)==0);
    CHECK((render_diag.status&PET_RENDER_INPUT_PASS_FLAG)==0);
    pet_render_failure(&render_diag,PET_GPU_STAGE_IMPORT,0x80070057u);
    CHECK((uint64_t)render_diag.failure==(((uint64_t)PET_GPU_STAGE_IMPORT<<32)|0x80070057u));
    CHECK(memcmp(surface.pixels, out, PET_FRAME_BYTES) == 0);
    CHECK(!IsWindowVisible(surface.window));
    CHECK(pet_surface_policy(&surface, TRUE, FALSE) == PET_SURFACE_OK);
    styles = GetWindowLongPtrW(surface.window, GWL_EXSTYLE);
    CHECK((styles & WS_EX_TOPMOST) && !(styles & WS_EX_TRANSPARENT));
    CHECK(pet_surface_policy(&surface, FALSE, TRUE) == PET_SURFACE_OK);
    thread = CreateThread(NULL, 0, wrong_thread, &surface, 0, NULL);
    CHECK(thread);
    CHECK(WaitForSingleObject(thread, 2000) == WAIT_OBJECT_0);
    DWORD status = 1;
    CHECK(GetExitCodeThread(thread, &status) && status == 0);
    CloseHandle(thread);
    thread = NULL;
    CHECK(pet_surface_show(&surface, FALSE) == PET_SURFACE_OK);
    CHECK(pet_surface_close(&surface) == PET_SURFACE_OK);
    CHECK(pet_surface_close(&surface) == PET_SURFACE_OK);
    RECT work = {-1920, -100, 0, 900};
    LONG x = 100, y = -500;
    CHECK(pet_clamp_position(&work, 192, 208, &x, &y) == PET_SURFACE_OK);
    CHECK(x == -192 && y == -100);
    RECT tiny = {-10, -20, 10, 20};
    CHECK(pet_clamp_position(&tiny, 384, 416, &x, &y) == PET_SURFACE_OK);
    CHECK(x == -10 && y == -20);
    CHECK(pet_surface_open_scaled(&surface, FALSE, FALSE, 49) == PET_SURFACE_INVALID);
    CHECK(pet_surface_open_scaled(&surface, FALSE, FALSE, 201) == PET_SURFACE_INVALID);
    CHECK(pet_surface_open_scaled(&surface, FALSE, FALSE, 200) == PET_SURFACE_OK);
    CHECK(surface.width == 384 && surface.height == 416);
    CHECK(pet_surface_present(&surface, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(surface.pixels[0] == 25 && surface.pixels[3] == 128);
    CHECK(surface.pixels[4] == 19 && surface.pixels[7] == 96);
    HBITMAP old_bitmap = surface.bitmap;
    CHECK(pet_surface_resize(&surface, 75, atlas, bytes, 2, 11, 7, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(surface.bitmap == old_bitmap && surface.width == 384 && surface.height == 416);
    CHECK(pet_surface_resize(&surface, 201, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(surface.bitmap == old_bitmap);
    CHECK(pet_surface_resize(&surface, 75, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(surface.width == 144 && surface.height == 156 && surface.bitmap != old_bitmap);
    CHECK(matches_reference(&surface, atlas, 10, 7));
    CHECK(pet_surface_resize(&surface, 200, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(surface.width == 384 && surface.height == 416);
    old_bitmap = surface.bitmap;
    CHECK(pet_surface_resize(&surface, 200, atlas, bytes - 1, 2, 10, 7, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(surface.bitmap == old_bitmap && surface.pixels[0] == 25);
    CHECK(pet_surface_resize(&surface, 200, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(surface.bitmap != old_bitmap && surface.pixels[0] == 25);
    /* Dense varying pixels, including transparent nonzero RGB, opaque
     * and every intermediate alpha. Compare every output byte at each scale. */
    for (unsigned y = 0; y < PET_FRAME_HEIGHT; ++y)
        for (unsigned x = 0; x < PET_FRAME_WIDTH; ++x) {
            uint8_t *p = atlas + pixel_offset(10, 6, x, y);
            p[0] = (uint8_t)(x + y);
            p[1] = (uint8_t)(3 * x + y);
            p[2] = (uint8_t)(x + 7 * y);
            p[3] = (uint8_t)(x + 3 * y);
        }
    const unsigned scales[] = {50, 67, 100, 133, 200};
    for (unsigned i = 0; i < sizeof(scales) / sizeof(scales[0]); ++i) {
        CHECK(pet_surface_resize(&surface, scales[i], atlas, bytes, 2, 10, 6, 20, 20, 255) == PET_SURFACE_OK);
        CHECK(matches_reference(&surface, atlas, 10, 6));
    }
    CHECK(!IsWindowVisible(surface.window));
    /* Use the existing large allocation as a synthetic four-cell strip.
     * First pixel of the last cell must use strip, not atlas row stride. */
    size_t strip_bytes = (size_t)4 * PET_FRAME_BYTES;
    size_t strip_offset = (size_t)3 * PET_FRAME_WIDTH * 4;
    atlas[strip_offset] = 80; atlas[strip_offset + 1] = 60;
    atlas[strip_offset + 2] = 40; atlas[strip_offset + 3] = 128;
    CHECK(pet_surface_present_activity(&surface, atlas, strip_bytes, 4, 3, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(surface.pixels[0] == 20 && surface.pixels[1] == 30 &&
        surface.pixels[2] == 40 && surface.pixels[3] == 128);
    CHECK(pet_surface_present_activity(&surface, atlas, strip_bytes, 4, 4, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(pet_surface_present_activity(&surface, atlas, strip_bytes - 1, 4, 3, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(pet_surface_present_activity(&surface, atlas, strip_bytes, 33, 0, 20, 20, 255) == PET_SURFACE_INVALID);
    CHECK(pet_surface_present(&surface, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(surface.pixels[0] == 25 && surface.pixels[3] == 128);
    CHECK(pet_surface_move(&surface, 30, 40) == PET_SURFACE_OK);
    RECT actual;
    CHECK(GetWindowRect(surface.window, &actual) && actual.left == 30 && actual.top == 40);
    RECT cached_bounds;
    CHECK(pet_surface_gaze_bounds(&surface,&cached_bounds)&&EqualRect(&actual,&cached_bounds));
    CHECK(surface.gaze_bounds_known);
    CHECK(SetWindowPos(surface.window,NULL,41,52,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE));
    CHECK(!surface.gaze_bounds_known);
    CHECK(pet_surface_gaze_bounds(&surface,&cached_bounds)&&GetWindowRect(surface.window,&actual)&&EqualRect(&actual,&cached_bounds));
    CHECK(SetWindowPos(surface.window,NULL,0,0,120,130,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
    CHECK(!surface.gaze_bounds_known);
    CHECK(pet_surface_gaze_bounds(&surface,&cached_bounds)&&GetWindowRect(surface.window,&actual)&&EqualRect(&actual,&cached_bounds));
    SendMessageW(surface.window,WM_DISPLAYCHANGE,0,0);
    CHECK(!surface.gaze_bounds_known);
    CHECK(pet_surface_gaze_bounds(&surface,&cached_bounds));
    SendMessageW(surface.window,WM_SETTINGCHANGE,0,0);
    CHECK(!surface.gaze_bounds_known);
    CHECK(pet_surface_close(&surface) == PET_SURFACE_OK);
    CHECK(pet_surface_open_scaled(&surface, FALSE, FALSE, 50) == PET_SURFACE_OK);
    {
        const size_t compact_bytes = (size_t)1536 * PET_FRAME_HEIGHT * 2u * 4u;
        CHECK(pet_surface_present(&surface, atlas, compact_bytes, 1, 1, 7, 20, 20, 255) == PET_SURFACE_INVALID);
        surface.compact_atlas_rows = 2;
        CHECK(pet_surface_present(&surface, atlas, compact_bytes, 1, 1, 7, 20, 20, 255) == PET_SURFACE_OK);
        CHECK(matches_reference(&surface, atlas, 1, 7));
        CHECK(pet_surface_present(&surface, atlas, compact_bytes, 1, 2, 0, 20, 20, 255) == PET_SURFACE_INVALID);
        CHECK(pet_surface_present(&surface, atlas, compact_bytes - 1, 1, 1, 7, 20, 20, 255) == PET_SURFACE_INVALID);
        CHECK(pet_surface_present(&surface, atlas, compact_bytes, 2, 1, 7, 20, 20, 255) == PET_SURFACE_INVALID);
        CHECK(pet_surface_resize(&surface, 75, atlas, compact_bytes, 1, 1, 7, 20, 20, 255) == PET_SURFACE_OK);
        CHECK(matches_reference(&surface, atlas, 1, 7));
        surface.compact_atlas_rows = 0;
        CHECK(pet_surface_resize(&surface, 50, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    }
    CHECK(surface.width == 96 && surface.height == 104);
    CHECK(pet_surface_close(&surface) == PET_SURFACE_OK);
    /* Fail at each native admission stage after earlier acquisitions. */
    const unsigned failures[] = {PET_RESOURCE_WINDOW, PET_RESOURCE_MEMORY_DC, PET_RESOURCE_DIB};
    for (unsigned i = 0; i < sizeof(failures) / sizeof(failures[0]); ++i) {
        q.denied_kind = failures[i];
        surface.resources = &budget;
        CHECK(pet_surface_open(&surface, FALSE, FALSE) == PET_SURFACE_OS_ERROR);
        CHECK(fixture_drained(&q));
    }
    q.denied_kind = UINT32_MAX;
    surface.resources = &budget;
    CHECK(pet_surface_open(&surface, FALSE, FALSE) == PET_SURFACE_OK);
    CHECK(pet_surface_present(&surface, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(q.live[PET_RESOURCE_WINDOW] == 1 && q.live[PET_RESOURCE_MEMORY_DC] == 1);
    q.denied_kind = PET_RESOURCE_MENU_TIMER;
    CHECK(pet_surface_menu_begin(&surface, NULL) == PET_SURFACE_OS_ERROR);
    CHECK(!surface.menu_timer && q.live[PET_RESOURCE_MENU_TIMER] == 0);
    q.denied_kind = UINT32_MAX;
    CHECK(pet_surface_menu_begin(&surface, NULL) == PET_SURFACE_OK);
    CHECK(surface.menu_timer && q.live[PET_RESOURCE_MENU_TIMER] == 1);
    CHECK(pet_surface_menu_begin(&surface, NULL) == PET_SURFACE_INVALID);
    CHECK(pet_surface_menu_end(&surface) == PET_SURFACE_OK);
    CHECK(pet_surface_menu_end(&surface) == PET_SURFACE_OK);
    CHECK(!surface.menu_timer && q.live[PET_RESOURCE_MENU_TIMER] == 0 && q.peak[PET_RESOURCE_MENU_TIMER] == 1);
    CHECK(q.live[PET_RESOURCE_DESKTOP_DC] == 0);
    HBITMAP committed = surface.bitmap;
    q.denied_kind = PET_RESOURCE_MEMORY_DC;
    CHECK(pet_surface_resize(&surface, 200, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OS_ERROR);
    CHECK(surface.bitmap == committed && q.live[PET_RESOURCE_MEMORY_DC] == 1);
    q.denied_kind = PET_RESOURCE_DESKTOP_DC;
    CHECK(pet_surface_resize(&surface, 200, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OS_ERROR);
    CHECK(surface.bitmap == committed && q.live[PET_RESOURCE_DIB] == PET_FRAME_BYTES);
    CHECK(q.live[PET_RESOURCE_MEMORY_DC] == 1 && q.live[PET_RESOURCE_DESKTOP_DC] == 0);
    q.denied_kind = UINT32_MAX;
    CHECK(pet_surface_resize(&surface, 200, atlas, bytes, 2, 10, 7, 20, 20, 255) == PET_SURFACE_OK);
    CHECK(q.peak[PET_RESOURCE_MEMORY_DC] == 2 && q.peak[PET_RESOURCE_DESKTOP_DC] == 1);
    CHECK(q.live[PET_RESOURCE_MEMORY_DC] == 1);
    /* Regression: the actual production transition uses creation-time
       styles and must work without any Vulkan driver in this fixture. */
    CHECK(pet_surface_policy(&surface, TRUE, FALSE) == PET_SURFACE_OK);
    RECT before={0},after={0};
    HWND old=surface.window;
    CHECK(GetWindowRect(old,&before));
    CHECK(pet_surface_gaze_bounds(&surface,&after)&&EqualRect(&before,&after));
    q.denied_kind=PET_RESOURCE_WINDOW;
    CHECK(pet_surface_replace_window(&surface,TRUE)==PET_SURFACE_OS_ERROR);
    CHECK(surface.window==old&&IsWindow(old)&&q.live[PET_RESOURCE_WINDOW]==1);
    q.denied_kind=UINT32_MAX;
    CHECK(pet_surface_replace_window(&surface,TRUE)==PET_SURFACE_OK);
    CHECK(surface.window!=old&&!IsWindow(old));
    CHECK(!surface.gaze_bounds_known);
    CHECK(pet_surface_gaze_bounds(&surface,&after)&&EqualRect(&before,&after));
    LONG_PTR backend_style=GetWindowLongPtrW(surface.window,GWL_EXSTYLE);
    CHECK((backend_style&WS_EX_NOREDIRECTIONBITMAP)&&!(backend_style&WS_EX_LAYERED));
    CHECK((backend_style&(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))==
          (WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE));
    CHECK(GetWindowRect(surface.window,&after)&&EqualRect(&before,&after));
    CHECK(!IsWindowVisible(surface.window)&&q.live[PET_RESOURCE_WINDOW]==1&&q.peak[PET_RESOURCE_WINDOW]==2);
    old=surface.window;
    CHECK(pet_surface_replace_window(&surface,TRUE)==PET_SURFACE_OK&&surface.window==old);
    CHECK(pet_surface_replace_window(&surface,FALSE)==PET_SURFACE_OK);
    CHECK(surface.window!=old&&!IsWindow(old));
    backend_style=GetWindowLongPtrW(surface.window,GWL_EXSTYLE);
    CHECK((backend_style&WS_EX_LAYERED)&&!(backend_style&WS_EX_NOREDIRECTIONBITMAP));
    CHECK(GetWindowRect(surface.window,&after)&&EqualRect(&before,&after));
    CHECK(pet_surface_present(&surface,atlas,bytes,2,10,7,before.left,before.top,255)==PET_SURFACE_OK);
    CHECK(q.live[PET_RESOURCE_WINDOW]==1&&!IsWindowVisible(surface.window));
    /* Destruction outside close still releases the published window once. */
    CHECK(pet_surface_menu_begin(&surface, NULL) == PET_SURFACE_OK);
    CHECK(DestroyWindow(surface.window));
    CHECK(!surface.window && q.live[PET_RESOURCE_WINDOW] == 0);
    CHECK(!surface.menu_timer && q.live[PET_RESOURCE_MENU_TIMER] == 0);
    CHECK(pet_surface_close(&surface) == PET_SURFACE_OK);
    CHECK(pet_surface_close(&surface) == PET_SURFACE_OK);
    CHECK(fixture_drained(&q));
    rc = 0;
cleanup:
    if (radio) DestroyMenu(radio);
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    (void)pet_surface_close(&surface);
    free(out);
    free(atlas);
    return rc;
}
