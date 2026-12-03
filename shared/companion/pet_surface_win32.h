#ifndef PULSE_PET_SURFACE_WIN32_H
#define PULSE_PET_SURFACE_WIN32_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include "pet_resources.h"
#include "pet_render_status.h"

#define PET_FRAME_WIDTH 192u
#define PET_FRAME_HEIGHT 208u
#define PET_FRAME_BYTES (PET_FRAME_WIDTH * PET_FRAME_HEIGHT * 4u)
#define PET_MIN_SCALE 50u
#define PET_MAX_SCALE 200u

typedef enum {
    PET_SURFACE_OK = 0,
    PET_SURFACE_INVALID,
    PET_SURFACE_WRONG_THREAD,
    PET_SURFACE_OS_ERROR
} pet_surface_result;

/* Raw atlas must be a verified, decoded, tightly packed RGBA8 V1/V2 image.
 * Destination must not overlap atlas. Output is one top-down premultiplied
 * BGRA8 cell, matching the Win32 layered-window contract. No allocations. */
pet_surface_result pet_frame_bgra(const uint8_t *atlas, size_t atlas_bytes,
    unsigned version, unsigned row, unsigned column, uint8_t *out, size_t out_bytes);

/* Experimental standalone UI-thread primitive; initialize with {0}.
 * Do not copy while open. Caller owns its dedicated message loop, animation
 * deadlines and process lifetime. No global hooks or renderer thread.
 * A bounded timer exists only during explicit native menu tracking.
 * Window is initially hidden, nonactivating and absent from the taskbar.
 * Default size is one 192x208 cell; scaled sizes are bounded physical pixels. */
typedef struct {
    HWND window;
    HDC memory_dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    uint8_t *pixels;
    DWORD owner_thread;
    BOOL primed;
    unsigned width, height;
    unsigned compact_atlas_rows; /* validated timed V1 only; zero = full Classic */
    BOOL placement_dirty;
    BOOL position_known;
    BOOL gaze_bounds_known;
    RECT gaze_bounds; /* observed HWND bounds, owner-thread only */
    LONG position_x,position_y; /* actual HWND position, separate from desired frame */
    BOOL schedule_dirty;
    UINT_PTR menu_timer;
    HANDLE menu_stop; /* borrowed until tracking returns */
    uint64_t menu_last_input;
    POINT menu_cursor;
    BOOL menu_cursor_known, menu_cancelled;
    const pet_resources *resources;
    pet_render_diag *render_diag; /* borrowed until close */
    unsigned render_reason;
    BOOL gaze_measure; /* valid only during one requested presentation */
    DWORD gaze_sample_tick;
#ifdef PULSE_PET_VULKAN
    struct pet_vk *gpu;
    void *render_mailbox; /* borrowed private mapped view */
    HANDLE render_wake;
    BOOL gpu_active,gpu_disabled,local_retry,input_resume_gpu;
    uint8_t *rebuild_cell;
    ULONGLONG rebuild_deadline;
    LONG frame_x,frame_y;
    BYTE frame_opacity;
#endif
} pet_surface;

static inline BOOL pet_surface_position_matches(const pet_surface *surface,LONG x,LONG y){
    return surface&&surface->position_known&&surface->position_x==x&&surface->position_y==y;
}

pet_surface_result pet_surface_open(pet_surface *surface, BOOL topmost, BOOL click_through);
pet_surface_result pet_surface_open_scaled(pet_surface *surface, BOOL topmost,
    BOOL click_through, unsigned percent);
pet_surface_result pet_surface_move(pet_surface *surface, LONG x, LONG y);
/* Call on the owner thread with stable per-monitor DPI awareness. */
BOOL pet_surface_gaze_bounds(pet_surface *surface, RECT *bounds);
/* Owner-thread backend HWND transaction. Caller must detach any GPU
 * presenter first and repaint the replacement. No menu may be active.
 * Preserves size, position, visibility and z-order policy. */
pet_surface_result pet_surface_replace_window(pet_surface *surface,BOOL composition);
/* Clamp a top-left point to a work area, including negative monitor
 * coordinates. If the window exceeds the work area, anchor at its origin. */
pet_surface_result pet_clamp_position(const RECT *work, unsigned width,
    unsigned height, LONG *x, LONG *y);
pet_surface_result pet_surface_present(pet_surface *surface, const uint8_t *atlas,
    size_t atlas_bytes, unsigned version, unsigned row, unsigned column,
    LONG x, LONG y, BYTE opacity);
/* Activity strip: one row of 4..32 classic-sized cells. */
pet_surface_result pet_surface_present_activity(pet_surface *surface,
    const uint8_t *strip, size_t strip_bytes, unsigned frames, unsigned column,
    LONG x, LONG y, BYTE opacity);
/* Transactional live resize: create a replacement DIB and present the
 * selected cell before releasing the previous surface. Failure keeps the
 * old bitmap, size and position. UI thread only. */
pet_surface_result pet_surface_resize(pet_surface *surface, unsigned percent,
    const uint8_t *atlas, size_t atlas_bytes, unsigned version, unsigned row,
    unsigned column, LONG x, LONG y, BYTE opacity);
/* Nonblocking GPU poll; busy requests an owner-loop deadline. */
pet_surface_result pet_surface_tick(pet_surface *surface, BOOL *busy);
DWORD pet_surface_gpu_poll_ms(const pet_surface *surface,unsigned population);
void pet_surface_disable_gpu(pet_surface *surface);
pet_surface_result pet_surface_show(pet_surface *surface, BOOL visible);
pet_surface_result pet_surface_policy(pet_surface *surface, BOOL topmost, BOOL click_through);
/* Scoped guard is public for noninteractive native resource tests.
 * Owner thread only. No menu is shown by begin/end themselves. */
#define PET_MENU_IDLE_MS 20000u
#define PET_MENU_CHECK_MS 250u
static inline BOOL pet_menu_idle_expired(uint64_t last, uint64_t now) {
    return now >= last && now - last >= PET_MENU_IDLE_MS;
}
pet_surface_result pet_surface_menu_begin(pet_surface *surface, HANDLE stop);
pet_surface_result pet_surface_menu_end(pet_surface *surface);
/* Temporary foreground ownership only for a user-requested context menu.
 * Returns zero on dismissal, timeout, stop or failed admission. */
unsigned pet_surface_track_menu(pet_surface *surface, HMENU menu, POINT at, HANDLE stop);
pet_surface_result pet_surface_close(pet_surface *surface);

#endif
