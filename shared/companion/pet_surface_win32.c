#include "pet_surface_win32.h"
#include "../pulse/menu_win32.h"
#include "../render/sprite.h"
#ifdef PULSE_PET_VULKAN
#include "pet_vulkan_win32.h"
#include <stdio.h>
#endif

static pet_surface_result frame_sample(const uint8_t *atlas, size_t atlas_bytes,
    unsigned columns, unsigned rows, unsigned row, unsigned column, uint8_t *out,
    size_t out_bytes, unsigned width, unsigned height, int alpha_only) {
    if (!atlas || !out ||
        !((columns == 8 && ((rows >= 1 && rows <= 9) || rows == 11)) ||
          (rows == 1 && columns >= 4 && columns <= 32)) ||
        row >= rows || column >= columns ||
        atlas_bytes != (size_t)columns * PET_FRAME_WIDTH * PET_FRAME_HEIGHT * rows * 4u ||
        width < PET_FRAME_WIDTH / 2 || width > PET_FRAME_WIDTH * 2 ||
        height < PET_FRAME_HEIGHT / 2 || height > PET_FRAME_HEIGHT * 2 ||
        out_bytes != (size_t)width * height * 4u) return PET_SURFACE_INVALID;
    if(alpha_only)return pulse_sprite_alpha(atlas,atlas_bytes,columns*PET_FRAME_WIDTH,rows*PET_FRAME_HEIGHT,
        column*PET_FRAME_WIDTH,row*PET_FRAME_HEIGHT,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,
        out,out_bytes,width,height) ? PET_SURFACE_OK : PET_SURFACE_INVALID;
    return pulse_sprite_rgba_to_bgra(atlas,atlas_bytes,columns*PET_FRAME_WIDTH,rows*PET_FRAME_HEIGHT,
        column*PET_FRAME_WIDTH,row*PET_FRAME_HEIGHT,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,
        out,out_bytes,width,height) ? PET_SURFACE_OK : PET_SURFACE_INVALID;
}

static pet_surface_result frame_scaled(const uint8_t *atlas,size_t atlas_bytes,
    unsigned columns,unsigned rows,unsigned row,unsigned column,uint8_t *out,
    size_t out_bytes,unsigned width,unsigned height){
    return frame_sample(atlas,atlas_bytes,columns,rows,row,column,out,out_bytes,width,height,0);
}

pet_surface_result pet_frame_bgra(const uint8_t *atlas, size_t atlas_bytes,
    unsigned version, unsigned row, unsigned column, uint8_t *out, size_t out_bytes) {
    return frame_scaled(atlas, atlas_bytes, 8, version == 1 ? 9u : (version == 2 ? 11u : 0u),
        row, column, out, out_bytes,
        PET_FRAME_WIDTH, PET_FRAME_HEIGHT);
}

pet_surface_result pet_clamp_position(const RECT *work, unsigned width,
    unsigned height, LONG *x, LONG *y) {
    if (!work || !x || !y || !width || !height ||
        width > PET_FRAME_WIDTH * 2 || height > PET_FRAME_HEIGHT * 2 ||
        work->right <= work->left || work->bottom <= work->top) return PET_SURFACE_INVALID;
    int64_t max_x = (int64_t)work->right - width;
    int64_t max_y = (int64_t)work->bottom - height;
    if (max_x < work->left) max_x = work->left;
    if (max_y < work->top) max_y = work->top;
    if (*x < work->left) *x = work->left;
    else if (*x > max_x) *x = (LONG)max_x;
    if (*y < work->top) *y = work->top;
    else if (*y > max_y) *y = (LONG)max_y;
    return PET_SURFACE_OK;
}

static const wchar_t class_name[] = L"PulseExtras.Companion.Layered.Experimental.V1";

static void cancel_menu(pet_surface *surface, BOOL timeout) {
    if (!surface->menu_timer || surface->menu_cancelled) return;
    surface->menu_cancelled = TRUE;
    if (timeout) pet_note(surface->resources, PET_NOTE_TIMEOUT);
    /* Owner thread, including while TrackPopupMenuEx runs its modal loop. */
    if (!EndMenu()) DefWindowProcW(surface->window, WM_CANCELMODE, 0, 0);
}

static LRESULT CALLBACK pet_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        SetLastError(0);
        if (!SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams) && GetLastError())
            return FALSE;
    }
    pet_surface *surface = (pet_surface *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (surface && (message == WM_DISPLAYCHANGE || message == WM_SETTINGCHANGE ||
        message == WM_DPICHANGED)) {
        surface->placement_dirty = TRUE;
        surface->position_known = FALSE;
        surface->gaze_bounds_known=FALSE;
    }
    if(surface&&surface->window==window&&message==WM_WINDOWPOSCHANGED&&lparam){
        const WINDOWPOS *position=(const WINDOWPOS *)lparam;
        if(!(position->flags&SWP_NOMOVE)||!(position->flags&SWP_NOSIZE)||
           (position->flags&SWP_FRAMECHANGED))surface->gaze_bounds_known=FALSE;
        if(!(position->flags&SWP_NOMOVE)){
            surface->position_x=position->x;surface->position_y=position->y;
            surface->position_known=TRUE;
        }
    }
    /* These broadcasts can be sent directly to the window procedure,
     * not only retrieved by PeekMessage. Re-evaluate civil-time rules. */
    if (surface && (message == WM_TIMECHANGE || message == WM_SETTINGCHANGE ||
        message == WM_POWERBROADCAST)) surface->schedule_dirty = TRUE;
    if (surface && surface->menu_timer) {
        if (message == WM_MENUSELECT && !(HIWORD(wparam) == 0xffff && !lparam))
            surface->menu_last_input = GetTickCount64();
        if (message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)
            cancel_menu(surface, FALSE);
        if (message == WM_CANCELMODE || message == WM_CLOSE ||
            pulse_menu_theme_invalidated(message))
            cancel_menu(surface, FALSE);
        if (message == WM_TIMER && wparam == surface->menu_timer) {
            uint64_t now = GetTickCount64();
            if (surface->menu_stop && WaitForSingleObject(surface->menu_stop, 0) != WAIT_TIMEOUT)
                cancel_menu(surface, FALSE);
            else if (GetForegroundWindow() != window)
                cancel_menu(surface, FALSE);
            else {
                POINT cursor;
                if (GetCursorPos(&cursor)) {
                    if (surface->menu_cursor_known &&
                        (cursor.x != surface->menu_cursor.x || cursor.y != surface->menu_cursor.y))
                        surface->menu_last_input = now;
                    surface->menu_cursor = cursor;
                    surface->menu_cursor_known = TRUE;
                }
                if (pet_menu_idle_expired(surface->menu_last_input, now))
                    cancel_menu(surface, TRUE);
            }
            return 0;
        }
    }
    if (message == WM_NCDESTROY) {
        if (surface && surface->window == window && surface->menu_timer)
            (void)pet_surface_menu_end(surface);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        /* CreateWindowExW can fail before its return value is published.
         * Only a published window transfers its reservation here. */
        if (surface && surface->window == window) {
            surface->window = NULL;
            surface->position_known=FALSE;
            surface->gaze_bounds_known=FALSE;
            pet_release(surface->resources, PET_RESOURCE_WINDOW, 1);
        }
    }
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    /* No system-menu close may accidentally terminate the owning process.
     * Hide the pet; the owner decides when to release the surface. */
    if (message == WM_CLOSE) {
        ShowWindow(window, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static BOOL ensure_class(HINSTANCE module) {
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = pet_window_proc;
    wc.hInstance = module;
    // A null class cursor leaves the previous cursor (including the
    // application-starting spinner) unchanged over this layered window.
    // The shared system arrow is OS-owned; do not destroy it.
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    if (!wc.hCursor) return FALSE;
    wc.lpszClassName = class_name;
    if (RegisterClassW(&wc)) return TRUE;
    if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    WNDCLASSW existing = {0};
    return GetClassInfoW(module, class_name, &existing) &&
        existing.lpfnWndProc == pet_window_proc && existing.hCursor == wc.hCursor;
}

static pet_surface_result check(const pet_surface *surface) {
    if (!surface || !surface->owner_thread) return PET_SURFACE_INVALID;
    if (GetCurrentThreadId() != surface->owner_thread) return PET_SURFACE_WRONG_THREAD;
    if (!surface->window || !IsWindow(surface->window) ||
        !surface->memory_dc || !surface->bitmap || !surface->pixels)
        return PET_SURFACE_INVALID;
    return PET_SURFACE_OK;
}

static HDC create_memory_dc(const pet_resources *resources) {
    if (!pet_reserve(resources, PET_RESOURCE_MEMORY_DC, 1)) return NULL;
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) pet_release(resources, PET_RESOURCE_MEMORY_DC, 1);
    return dc;
}

static BOOL delete_memory_dc(const pet_resources *resources, HDC dc) {
    if (!dc) return TRUE;
    if (DeleteDC(dc)) {
        pet_release(resources, PET_RESOURCE_MEMORY_DC, 1);
        return TRUE;
    }
    pet_cleanup_failed(resources, PET_RESOURCE_MEMORY_DC);
    return FALSE;
}

static HDC borrow_desktop_dc(const pet_resources *resources) {
    if (!pet_reserve(resources, PET_RESOURCE_DESKTOP_DC, 1)) return NULL;
    HDC dc = GetDC(NULL);
    if (!dc) pet_release(resources, PET_RESOURCE_DESKTOP_DC, 1);
    return dc;
}

static BOOL return_desktop_dc(const pet_resources *resources, HDC dc) {
    if (ReleaseDC(NULL, dc)) {
        pet_release(resources, PET_RESOURCE_DESKTOP_DC, 1);
        return TRUE;
    }
    pet_cleanup_failed(resources, PET_RESOURCE_DESKTOP_DC);
    return FALSE;
}

pet_surface_result pet_surface_menu_begin(pet_surface *surface, HANDLE stop) {
    if (!surface || !surface->window || surface->menu_timer) return PET_SURFACE_INVALID;
    if (GetCurrentThreadId() != surface->owner_thread) return PET_SURFACE_WRONG_THREAD;
    if (!pet_reserve(surface->resources, PET_RESOURCE_MENU_TIMER, 1)) return PET_SURFACE_OS_ERROR;
    UINT_PTR timer = SetTimer(surface->window, 1, PET_MENU_CHECK_MS, NULL);
    if (!timer) {
        pet_release(surface->resources, PET_RESOURCE_MENU_TIMER, 1);
        return PET_SURFACE_OS_ERROR;
    }
    surface->menu_timer = timer;
    surface->menu_stop = stop;
    surface->menu_cancelled = FALSE;
    surface->menu_last_input = GetTickCount64();
    surface->menu_cursor_known = GetCursorPos(&surface->menu_cursor);
    return PET_SURFACE_OK;
}

pet_surface_result pet_surface_menu_end(pet_surface *surface) {
    if (!surface) return PET_SURFACE_INVALID;
    if (surface->owner_thread && GetCurrentThreadId() != surface->owner_thread) return PET_SURFACE_WRONG_THREAD;
    if (!surface->menu_timer) return PET_SURFACE_OK;
    UINT_PTR timer = surface->menu_timer;
    surface->menu_timer = 0;
    surface->menu_stop = NULL;
    surface->menu_cursor_known = FALSE;
    if (!KillTimer(surface->window, timer)) {
        pet_cleanup_failed(surface->resources, PET_RESOURCE_MENU_TIMER);
        return PET_SURFACE_OS_ERROR;
    }
    pet_release(surface->resources, PET_RESOURCE_MENU_TIMER, 1);
    return PET_SURFACE_OK;
}

unsigned pet_surface_track_menu(pet_surface *surface, HMENU menu, POINT at, HANDLE stop) {
    if (!surface || !surface->window || !menu || !IsWindowVisible(surface->window) ||
        GetCurrentThreadId() != surface->owner_thread || surface->menu_timer ||
        (stop && WaitForSingleObject(stop, 0) != WAIT_TIMEOUT)) return 0;
    HWND window = surface->window;
    HWND previous = GetForegroundWindow();
    DWORD previous_pid = 0;
    DWORD previous_thread = previous ? GetWindowThreadProcessId(previous, &previous_pid) : 0;
    unsigned command = 0;
    /* Explicit right-click only. Retain WS_EX_NOACTIVATE for normal use.
     * Never bypass the OS foreground policy with input injection. */
    if (previous != window) (void)SetForegroundWindow(window);
    if (GetForegroundWindow() == window &&
        pet_surface_menu_begin(surface, stop) == PET_SURFACE_OK) {
        command = (unsigned)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
            at.x, at.y, window, NULL);
        if (surface->menu_cancelled) command = 0;
        if (pet_surface_menu_end(surface) != PET_SURFACE_OK) command = 0;
        /* Required foreground-menu dismissal/reopen workaround. */
        if (!PostMessageW(window, WM_NULL, 0, 0))
            pet_note(surface->resources, PET_NOTE_IO_FAILURE);
    } else {
        pet_note(surface->resources, PET_NOTE_BACKPRESSURE);
    }
    /* If an outside click selected a different application, do not steal
     * focus back. Revalidate the saved HWND's process/thread identity. */
    if (previous && previous != window && previous_thread && IsWindow(previous) &&
        GetForegroundWindow() == window) {
        DWORD pid = 0;
        if (GetWindowThreadProcessId(previous, &pid) == previous_thread && pid == previous_pid)
            (void)SetForegroundWindow(previous);
    }
    return command;
}

/* NOREDIRECTIONBITMAP is a creation-time choice on Windows. Never
 * mutate it via SetWindowLongPtr: a layered -> composition transition
 * can fail with ERROR_INVALID_PARAMETER before Vulkan is even opened.
 * Keep the old HWND until a correctly styled replacement exists. Two
 * reservations are allowed only during this bounded transaction.
 * The caller has already detached any old DirectComposition target. */
pet_surface_result pet_surface_replace_window(pet_surface *surface,BOOL composition){
    pet_surface_result result=check(surface);
    if(result!=PET_SURFACE_OK)return result;
    if(surface->menu_timer){SetLastError(ERROR_BUSY);return PET_SURFACE_OS_ERROR;}
    HWND old=surface->window;
    SetLastError(0);
    LONG_PTR style=GetWindowLongPtrW(old,GWL_EXSTYLE);
    if(!style&&GetLastError())return PET_SURFACE_OS_ERROR;
    DWORD next=(DWORD)style&~(DWORD)(WS_EX_LAYERED|WS_EX_NOREDIRECTIONBITMAP);
    next|=composition?WS_EX_NOREDIRECTIONBITMAP:WS_EX_LAYERED;
    if(composition)next&=~(DWORD)WS_EX_TRANSPARENT;
    if(next==(DWORD)style)return PET_SURFACE_OK;
    RECT bounds={0};
    if(!GetWindowRect(old,&bounds))return PET_SURFACE_OS_ERROR;
    BOOL visible=IsWindowVisible(old);
    HINSTANCE module=GetModuleHandleW(NULL);
    if(!module)return PET_SURFACE_OS_ERROR;
    if(!pet_reserve(surface->resources,PET_RESOURCE_WINDOW,1)){
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);return PET_SURFACE_OS_ERROR;
    }
    HWND replacement=CreateWindowExW(next,class_name,L"Pulse companion",WS_POPUP,
        bounds.left,bounds.top,(int)surface->width,(int)surface->height,
        NULL,NULL,module,surface);
    if(!replacement){
        DWORD error=GetLastError();
        pet_release(surface->resources,PET_RESOURCE_WINDOW,1);
        SetLastError(error);return PET_SURFACE_OS_ERROR;
    }
    /* A replacement is unpublished until the old NCDESTROY releases
       its reservation; do not transfer the old HWND's reservation. */
    if(!DestroyWindow(old)){
        DWORD error=GetLastError();
        if(DestroyWindow(replacement))pet_release(surface->resources,PET_RESOURCE_WINDOW,1);
        else {SetWindowLongPtrW(replacement,GWLP_USERDATA,0);pet_cleanup_failed(surface->resources,PET_RESOURCE_WINDOW);}
        SetLastError(error);return PET_SURFACE_OS_ERROR;
    }
    surface->window=replacement;
    surface->position_known=FALSE;
    surface->gaze_bounds_known=FALSE;
    if(visible)ShowWindow(replacement,SW_SHOWNOACTIVATE);
    return PET_SURFACE_OK;
}
BOOL pet_surface_gaze_bounds(pet_surface *surface,RECT *bounds){
    if(!surface||!bounds||!surface->window||GetCurrentThreadId()!=surface->owner_thread)return FALSE;
    if(!surface->gaze_bounds_known){
        RECT observed;
        if(!GetWindowRect(surface->window,&observed))return FALSE;
        if(observed.right<=observed.left||observed.bottom<=observed.top)return FALSE;
        surface->gaze_bounds=observed;
        surface->gaze_bounds_known=TRUE;
    }
    *bounds=surface->gaze_bounds;
    return TRUE;
}
static pet_surface_result present_cpu(pet_surface *surface,LONG x,LONG y,BYTE opacity){
    POINT position={x,y},origin={0,0};
    SIZE size={(LONG)surface->width,(LONG)surface->height};
    BLENDFUNCTION blend={AC_SRC_OVER,0,opacity,AC_SRC_ALPHA};
    HDC desktop=borrow_desktop_dc(surface->resources);
    if(!desktop)return PET_SURFACE_OS_ERROR;
    BOOL ok=UpdateLayeredWindow(surface->window,desktop,&position,&size,
        surface->memory_dc,&origin,0,&blend,ULW_ALPHA);
    (void)return_desktop_dc(surface->resources,desktop);
    if(!ok)return PET_SURFACE_OS_ERROR;
    surface->primed=TRUE;
    pet_render_note(surface->render_diag,PET_RENDER_CPU,surface->render_reason);
    pet_render_gaze_latency_note(surface->render_diag,surface->gaze_measure,surface->gaze_sample_tick);
    return PET_SURFACE_OK;
}
#ifdef PULSE_PET_VULKAN
/* Frame submission must not generate Win32 placement traffic. External
 * moves invalidate/update the observed coordinates through WINDOWPOS. */
static BOOL gpu_place(pet_surface *surface,LONG x,LONG y){
    if(pet_surface_position_matches(surface,x,y))return TRUE;
    if(!SetWindowPos(surface->window,NULL,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE))return FALSE;
    if(!surface->position_known){
        RECT bounds;
        if(GetWindowRect(surface->window,&bounds)){
            surface->position_x=bounds.left;surface->position_y=bounds.top;
            surface->position_known=TRUE;
        }
    }
    return TRUE;
}
static void gpu_cancel_rebuild(pet_surface *surface){
    if(surface->rebuild_cell)HeapFree(GetProcessHeap(),0,surface->rebuild_cell);
    surface->rebuild_cell=NULL;
}
static pet_surface_result gpu_fallback(pet_surface *surface,BOOL hard){
    /* A restored latest cell is not necessarily the pending gaze request. */
    surface->gaze_measure=FALSE;
    gpu_cancel_rebuild(surface);
    /* A failed shared peer must not permanently disable an otherwise
       usable independent Vulkan device. Preserve exactly one latest cell. */
    BOOL retry=FALSE;
    if(hard&&!surface->local_retry&&pet_vk_is_shared(surface->gpu)){
        surface->local_retry=TRUE;
        surface->render_mailbox=NULL;surface->render_wake=NULL;
        surface->rebuild_cell=HeapAlloc(GetProcessHeap(),0,PET_FRAME_BYTES);
        if(surface->rebuild_cell&&pet_vk_copy_cell(surface->gpu,surface->rebuild_cell,PET_FRAME_BYTES)){
            surface->rebuild_deadline=GetTickCount64()+3000u;retry=TRUE;
        }else gpu_cancel_rebuild(surface);
    }
    if(hard&&!surface->gpu_disabled&&!retry){
        if(surface->render_reason!=PET_RENDER_REASON_INIT)surface->render_reason=PET_RENDER_REASON_RUNTIME;
        fputs("Companion render: Vulkan unavailable/failed; CPU fallback.\n",stderr);
        surface->gpu_disabled=TRUE;
    }
    if(surface->gpu_active&&surface->gpu&&
       !pet_vk_restore_cpu(surface->gpu,surface->pixels,(size_t)surface->width*surface->height*4u))
        return PET_SURFACE_OS_ERROR;
    if(surface->gpu){
        if(hard)pet_vk_retire(surface->gpu);
        else pet_vk_retire_recycle(surface->gpu);
    }
    if(surface->gpu_active){
        if(pet_surface_replace_window(surface,FALSE)!=PET_SURFACE_OK){
            pet_render_failure(surface->render_diag,PET_GPU_STAGE_WINDOW_STYLE,GetLastError());
            return PET_SURFACE_OS_ERROR;
        }
        surface->gpu_active=FALSE;
        if(present_cpu(surface,surface->frame_x,surface->frame_y,surface->frame_opacity)!=PET_SURFACE_OK)
            return PET_SURFACE_OS_ERROR;
    }
    (void)pet_vk_close(&surface->gpu);
    return PET_SURFACE_OK;
}
static pet_surface_result gpu_start(pet_surface *surface,const uint8_t *atlas,
    unsigned stride,unsigned sx,unsigned sy){
    LONG_PTR style=GetWindowLongPtrW(surface->window,GWL_EXSTYLE);
    if(surface->gpu_disabled||surface->gpu||(style&WS_EX_TRANSPARENT))return PET_SURFACE_OK;
    surface->render_reason=PET_RENDER_REASON_INIT;
    if(pet_surface_replace_window(surface,TRUE)!=PET_SURFACE_OK){
        pet_render_failure(surface->render_diag,PET_GPU_STAGE_WINDOW_STYLE,GetLastError());
        return gpu_fallback(surface,TRUE);
    }
    surface->gpu_active=TRUE;
    surface->gpu=pet_vk_open(surface->window,surface->width,surface->height,surface->render_mailbox,surface->render_wake,surface->render_diag);
    if(!surface->gpu)return gpu_fallback(surface,TRUE);
    if(!gpu_place(surface,surface->frame_x,surface->frame_y)||
       !pet_vk_queue(surface->gpu,atlas,stride,sx,sy,surface->pixels,surface->frame_opacity,
           surface->gaze_measure,surface->gaze_sample_tick))
        return gpu_fallback(surface,TRUE);
    return PET_SURFACE_OK;
}
/* Preserve one validated cell while the old generation drains. */
static void gpu_stage_rebuild(pet_surface *surface,const uint8_t *atlas,
    unsigned stride,unsigned sx,unsigned sy){
    if(surface->gpu_disabled||(GetWindowLongPtrW(surface->window,GWL_EXSTYLE)&WS_EX_TRANSPARENT))return;
    if(!surface->rebuild_cell){
        surface->rebuild_cell=HeapAlloc(GetProcessHeap(),0,PET_FRAME_BYTES);
        if(!surface->rebuild_cell){surface->gpu_disabled=TRUE;return;}
        surface->rebuild_deadline=GetTickCount64()+500u;
    }
    for(unsigned y=0;y<PET_FRAME_HEIGHT;y++)
        CopyMemory(surface->rebuild_cell+(size_t)y*PET_FRAME_WIDTH*4u,
            atlas+((size_t)(sy+y)*stride+sx)*4u,PET_FRAME_WIDTH*4u);
}
#endif
void pet_surface_disable_gpu(pet_surface *surface){
#ifdef PULSE_PET_VULKAN
    if(surface&&!surface->primed&&!surface->gpu){surface->gpu_disabled=TRUE;surface->render_reason=PET_RENDER_REASON_FORCED;}
#else
    (void)surface;
#endif
}
pet_surface_result pet_surface_tick(pet_surface *surface,BOOL *busy){
    if(!busy)return PET_SURFACE_INVALID;
    *busy=FALSE;
    pet_surface_result r=check(surface);
    if(r!=PET_SURFACE_OK)return r;
#ifdef PULSE_PET_VULKAN
    if(surface->gpu_active){
        int completed=pet_vk_tick(surface->gpu);
        if(completed<0){
            r=gpu_fallback(surface,TRUE);
            *busy=surface->rebuild_cell!=NULL;
            return r;
        }
        if(completed){
            if(!surface->primed)fputs("Companion render: Vulkan frame presented.\n",stderr);
            surface->primed=TRUE;
            surface->render_reason=PET_RENDER_REASON_NONE;
            pet_render_note(surface->render_diag,pet_vk_render_mode(surface->gpu),
                PET_RENDER_REASON_NONE);
        }
        *busy=pet_vk_busy(surface->gpu);
    }else{
        if(surface->gpu)(void)pet_vk_close(&surface->gpu);
        if(surface->rebuild_cell){
            /* Do not recreate presentation resources for a hidden pet.
               Resume the bounded rebuild deadline only once visible. */
            if(surface->primed&&!IsWindowVisible(surface->window)){
                surface->rebuild_deadline=0;return PET_SURFACE_OK;
            }
            if(!surface->rebuild_deadline)surface->rebuild_deadline=GetTickCount64()+500u;
            if(surface->gpu_disabled||GetTickCount64()>=surface->rebuild_deadline){
                gpu_cancel_rebuild(surface);
                surface->gpu_disabled=TRUE;
                surface->render_reason=PET_RENDER_REASON_REBUILD;
                if(surface->render_diag&&surface->render_diag->magic==PET_RENDER_DIAG_MAGIC)
                    InterlockedExchange(&surface->render_diag->status,PET_RENDER_CPU|(PET_RENDER_REASON_REBUILD<<8)|PET_RENDER_INPUT_KNOWN_FLAG);
                fputs("Companion render: GPU recreation cancelled; CPU retained.\n",stderr);
            }else if(surface->gpu)*busy=TRUE;
            else{
                uint8_t *cell=surface->rebuild_cell;
                surface->rebuild_cell=NULL;
                r=gpu_start(surface,cell,PET_FRAME_WIDTH,0,0);
                HeapFree(GetProcessHeap(),0,cell);
                if(r!=PET_SURFACE_OK)return r;
                *busy=surface->gpu_active;
            }
        }
    }
#endif
    return PET_SURFACE_OK;
}
DWORD pet_surface_gpu_poll_ms(const pet_surface *surface,unsigned population){
#ifdef PULSE_PET_VULKAN
    if(surface&&surface->gpu_active&&surface->gpu)return pet_vk_poll_ms(surface->gpu,population);
#else
    (void)surface;(void)population;
#endif
    return 8u;
}
pet_surface_result pet_surface_close(pet_surface *surface) {
    if (!surface) return PET_SURFACE_INVALID;
    if (!surface->owner_thread) return PET_SURFACE_OK;
    if (GetCurrentThreadId() != surface->owner_thread) return PET_SURFACE_WRONG_THREAD;
    BOOL timer_ok = pet_surface_menu_end(surface) == PET_SURFACE_OK;
#ifdef PULSE_PET_VULKAN
    gpu_cancel_rebuild(surface);
    if(surface->gpu){
        pet_vk_retire(surface->gpu);
        ULONGLONG deadline=GetTickCount64()+100u;
        while(!pet_vk_close(&surface->gpu)&&GetTickCount64()<deadline)Sleep(1);
        if(surface->gpu){
            /* Isolated helper exits; retain resources still in use. */
            fputs("Companion render: GPU retirement incomplete at process exit.\n",stderr);
            timer_ok=FALSE;
        }
    }
#endif
    if (surface->window) {
        if (!IsWindow(surface->window) || !DestroyWindow(surface->window)) {
            pet_cleanup_failed(surface->resources, PET_RESOURCE_WINDOW);
            return PET_SURFACE_OS_ERROR;
        }
        if (surface->window) {
            /* A successful destroy must have synchronously delivered NCDESTROY. */
            pet_cleanup_failed(surface->resources, PET_RESOURCE_WINDOW);
            surface->window = NULL;
            return PET_SURFACE_OS_ERROR;
        }
    }
    if (surface->memory_dc && surface->previous)
        SelectObject(surface->memory_dc, surface->previous);
    /* Deleting the DC first also releases a selected bitmap if restoration
     * failed. Never delete the previous stock bitmap. */
    BOOL ok = delete_memory_dc(surface->resources, surface->memory_dc);
    if (surface->bitmap) {
        if (DeleteObject(surface->bitmap))
            pet_release(surface->resources, PET_RESOURCE_DIB, (size_t)surface->width * surface->height * 4u);
        else {
            pet_cleanup_failed(surface->resources, PET_RESOURCE_DIB);
            ok = FALSE;
        }
    }
    *surface = (pet_surface){0};
    return ok && timer_ok ? PET_SURFACE_OK : PET_SURFACE_OS_ERROR;
}

pet_surface_result pet_surface_open(pet_surface *surface, BOOL topmost, BOOL click_through) {
    return pet_surface_open_scaled(surface, topmost, click_through, 100);
}

pet_surface_result pet_surface_open_scaled(pet_surface *surface, BOOL topmost,
    BOOL click_through, unsigned percent) {
    if (!surface || surface->owner_thread || surface->window ||
        surface->memory_dc || surface->bitmap || surface->pixels ||
        percent < PET_MIN_SCALE || percent > PET_MAX_SCALE)
        return PET_SURFACE_INVALID;
    surface->owner_thread = GetCurrentThreadId();
    surface->width = PET_FRAME_WIDTH * percent / 100;
    surface->height = PET_FRAME_HEIGHT * percent / 100;
    HINSTANCE module = GetModuleHandleW(NULL);
    if (!module || !ensure_class(module)) goto fail;
    DWORD ex = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (topmost) ex |= WS_EX_TOPMOST;
    if (click_through) ex |= WS_EX_TRANSPARENT;
    if (!pet_reserve(surface->resources, PET_RESOURCE_WINDOW, 1)) goto fail;
    surface->window = CreateWindowExW(ex, class_name, L"Pulse companion",
        WS_POPUP, 0, 0, (int)surface->width, (int)surface->height,
        NULL, NULL, module, surface);
    if (!surface->window) {
        pet_release(surface->resources, PET_RESOURCE_WINDOW, 1);
        goto fail;
    }
    surface->memory_dc = create_memory_dc(surface->resources);
    if (!surface->memory_dc) goto fail;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = (LONG)surface->width;
    info.bmiHeader.biHeight = -(LONG)surface->height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *pixels = NULL;
    size_t dib_bytes = (size_t)surface->width * surface->height * 4u;
    if (!pet_reserve(surface->resources, PET_RESOURCE_DIB, dib_bytes)) goto fail;
    surface->bitmap = CreateDIBSection(surface->memory_dc, &info, DIB_RGB_COLORS,
        &pixels, NULL, 0);
    if (!surface->bitmap) {
        pet_release(surface->resources, PET_RESOURCE_DIB, dib_bytes);
        goto fail;
    }
    if (!pixels) goto fail;
    surface->pixels = pixels;
    surface->previous = SelectObject(surface->memory_dc, surface->bitmap);
    if (!surface->previous || surface->previous == HGDI_ERROR) {
        surface->previous = NULL;
        goto fail;
    }
    ZeroMemory(surface->pixels, (size_t)surface->width * surface->height * 4u);
    return PET_SURFACE_OK;
fail:
    (void)pet_surface_close(surface);
    return PET_SURFACE_OS_ERROR;
}

static pet_surface_result present_grid(pet_surface *surface, const uint8_t *atlas,
    size_t atlas_bytes, unsigned columns, unsigned rows, unsigned row,
    unsigned column, LONG x, LONG y, BYTE opacity) {
    pet_surface_result result = check(surface);
    if (result != PET_SURFACE_OK) return result;
    int alpha_only=0;
#ifdef PULSE_PET_VULKAN
    alpha_only=surface->gpu_active;
#endif
    result = frame_sample(atlas, atlas_bytes, columns, rows, row, column,
        surface->pixels, (size_t)surface->width * surface->height * 4u,
        surface->width, surface->height,alpha_only);
    if (result != PET_SURFACE_OK) return result;
#ifdef PULSE_PET_VULKAN
    surface->frame_x=x;surface->frame_y=y;surface->frame_opacity=opacity;
    if(surface->rebuild_cell)
        gpu_stage_rebuild(surface,atlas,columns*PET_FRAME_WIDTH,column*PET_FRAME_WIDTH,row*PET_FRAME_HEIGHT);
    if(!surface->gpu_disabled&&!surface->gpu&&(!surface->primed||surface->input_resume_gpu)&&
       !(GetWindowLongPtrW(surface->window,GWL_EXSTYLE)&WS_EX_TRANSPARENT)){
        surface->input_resume_gpu=FALSE;
        result=gpu_start(surface,atlas,columns*PET_FRAME_WIDTH,column*PET_FRAME_WIDTH,row*PET_FRAME_HEIGHT);
        if(result!=PET_SURFACE_OK)return result;
        if(surface->gpu_active){BOOL busy;return pet_surface_tick(surface,&busy);}
    }
    if(surface->gpu_active){
        if(!pet_vk_queue(surface->gpu,atlas,columns*PET_FRAME_WIDTH,column*PET_FRAME_WIDTH,
               row*PET_FRAME_HEIGHT,surface->pixels,opacity,surface->gaze_measure,surface->gaze_sample_tick)||
           !gpu_place(surface,x,y))
            return gpu_fallback(surface,TRUE);
        BOOL busy;
        return pet_surface_tick(surface,&busy);
    }
#endif
    return present_cpu(surface,x,y,opacity);
}

/* Only the validated timed V1 caller may opt into compact row storage.
 * Full Classic and activity APIs retain their exact geometry checks. */
static unsigned classic_rows(const pet_surface *surface,unsigned version){
    if(!surface)return 0;
    if(surface->compact_atlas_rows){
        if(version!=1||surface->compact_atlas_rows>8)return 0;
        return surface->compact_atlas_rows;
    }
    return version==1?9u:(version==2?11u:0u);
}

pet_surface_result pet_surface_present(pet_surface *surface, const uint8_t *atlas,
    size_t atlas_bytes, unsigned version, unsigned row, unsigned column,
    LONG x, LONG y, BYTE opacity) {
    return present_grid(surface, atlas, atlas_bytes, 8,
        classic_rows(surface,version), row, column, x, y, opacity);
}

pet_surface_result pet_surface_present_activity(pet_surface *surface,
    const uint8_t *strip, size_t strip_bytes, unsigned frames, unsigned column,
    LONG x, LONG y, BYTE opacity) {
    return present_grid(surface, strip, strip_bytes, frames, 1, 0, column, x, y, opacity);
}

pet_surface_result pet_surface_move(pet_surface *surface, LONG x, LONG y) {
    pet_surface_result result = check(surface);
    if (result != PET_SURFACE_OK) return result;
    if (!surface->primed) return PET_SURFACE_INVALID;
#ifdef PULSE_PET_VULKAN
    surface->frame_x=x;surface->frame_y=y;
    if(surface->gpu_active)return gpu_place(surface,x,y)?PET_SURFACE_OK:PET_SURFACE_OS_ERROR;
#endif
    POINT position = {x, y};
    /* Position-only update: no conversion, upload, resize or activation. */
    return UpdateLayeredWindow(surface->window, NULL, &position, NULL, NULL,
        NULL, 0, NULL, 0) ? PET_SURFACE_OK : PET_SURFACE_OS_ERROR;
}

pet_surface_result pet_surface_resize(pet_surface *surface, unsigned percent,
    const uint8_t *atlas, size_t atlas_bytes, unsigned version, unsigned row,
    unsigned column, LONG x, LONG y, BYTE opacity) {
    pet_surface_result result = check(surface);
    if (result != PET_SURFACE_OK) return result;
    if (!surface->primed || percent < PET_MIN_SCALE || percent > PET_MAX_SCALE)
        return PET_SURFACE_INVALID;
#ifdef PULSE_PET_VULKAN
    /* Validate the replacement before retiring the old generation. */
    BOOL restore_gpu=surface->gpu_active||surface->rebuild_cell!=NULL;
#endif
    unsigned width = PET_FRAME_WIDTH * percent / 100;
    unsigned height = PET_FRAME_HEIGHT * percent / 100;
    HDC dc = create_memory_dc(surface->resources);
    if (!dc) return PET_SURFACE_OS_ERROR;
    HBITMAP bitmap = NULL;
    HGDIOBJ previous = NULL;
    void *pixels = NULL;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = (LONG)width;
    info.bmiHeader.biHeight = -(LONG)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    result = PET_SURFACE_OS_ERROR;
    size_t dib_bytes = (size_t)width * height * 4u;
    if (!pet_reserve(surface->resources, PET_RESOURCE_DIB, dib_bytes)) goto cleanup;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    if (!bitmap) {
        pet_release(surface->resources, PET_RESOURCE_DIB, dib_bytes);
        goto cleanup;
    }
    if (!pixels) goto cleanup;
    previous = SelectObject(dc, bitmap);
    if (!previous || previous == HGDI_ERROR) { previous = NULL; goto cleanup; }
    result = frame_scaled(atlas, atlas_bytes, 8,
        classic_rows(surface,version), row, column, pixels,
        (size_t)width * height * 4u, width, height);
    if (result != PET_SURFACE_OK) goto cleanup;
#ifdef PULSE_PET_VULKAN
    if(restore_gpu)surface->render_reason=PET_RENDER_REASON_REBUILD;
    if(surface->gpu_active&&gpu_fallback(surface,FALSE)!=PET_SURFACE_OK){
        result=PET_SURFACE_OS_ERROR;goto cleanup;
    }
#endif
    POINT position = {x, y}, origin = {0, 0};
    SIZE size = {(LONG)width, (LONG)height};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    HDC desktop = borrow_desktop_dc(surface->resources);
    result = PET_SURFACE_OS_ERROR;
    if (!desktop) goto cleanup;
    BOOL ok = UpdateLayeredWindow(surface->window, desktop, &position, &size,
        dc, &origin, 0, &blend, ULW_ALPHA);
    (void)return_desktop_dc(surface->resources, desktop);
    if (!ok) goto cleanup;

    SelectObject(surface->memory_dc, surface->previous);
    (void)delete_memory_dc(surface->resources, surface->memory_dc);
    if (DeleteObject(surface->bitmap))
        pet_release(surface->resources, PET_RESOURCE_DIB, (size_t)surface->width * surface->height * 4u);
    else pet_cleanup_failed(surface->resources, PET_RESOURCE_DIB);
    surface->memory_dc = dc;
    surface->bitmap = bitmap;
    surface->previous = previous;
    surface->pixels = pixels;
    surface->width = width;
    surface->height = height;
    pet_render_note(surface->render_diag,PET_RENDER_CPU,surface->render_reason);
#ifdef PULSE_PET_VULKAN
    surface->frame_x=x;surface->frame_y=y;surface->frame_opacity=opacity;
    if(restore_gpu)gpu_stage_rebuild(surface,atlas,8u*PET_FRAME_WIDTH,
        column*PET_FRAME_WIDTH,row*PET_FRAME_HEIGHT);
#endif
    return PET_SURFACE_OK;
cleanup:
    if (previous) SelectObject(dc, previous);
    (void)delete_memory_dc(surface->resources, dc);
    if (bitmap) {
        if (DeleteObject(bitmap)) pet_release(surface->resources, PET_RESOURCE_DIB, dib_bytes);
        else pet_cleanup_failed(surface->resources, PET_RESOURCE_DIB);
    }
    return result;
}

pet_surface_result pet_surface_show(pet_surface *surface, BOOL visible) {
    pet_surface_result result = check(surface);
    if (result != PET_SURFACE_OK) return result;
    if (visible && !surface->primed) return PET_SURFACE_INVALID;
    ShowWindow(surface->window, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    return PET_SURFACE_OK;
}

pet_surface_result pet_surface_policy(pet_surface *surface, BOOL topmost, BOOL click_through) {
    pet_surface_result result = check(surface);
    if (result != PET_SURFACE_OK) return result;
    SetLastError(0);
    LONG_PTR old = GetWindowLongPtrW(surface->window, GWL_EXSTYLE);
    if (!old && GetLastError()) return PET_SURFACE_OS_ERROR;
#ifdef PULSE_PET_VULKAN
    if(click_through&&(surface->gpu_active||surface->rebuild_cell))surface->input_resume_gpu=TRUE;
    if(click_through)gpu_cancel_rebuild(surface);
    if(click_through&&surface->gpu_active){
        surface->render_reason=PET_RENDER_REASON_INPUT;
        if(gpu_fallback(surface,FALSE)!=PET_SURFACE_OK)return PET_SURFACE_OS_ERROR;
        old=GetWindowLongPtrW(surface->window,GWL_EXSTYLE);
    }
#endif
    LONG_PTR next = click_through ? old | WS_EX_TRANSPARENT : old & ~(LONG_PTR)WS_EX_TRANSPARENT;
    if (next != old) {
        SetLastError(0);
        if (!SetWindowLongPtrW(surface->window, GWL_EXSTYLE, next) && GetLastError())
            return PET_SURFACE_OS_ERROR;
    }
    if (!SetWindowPos(surface->window, topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED)) {
        if (next != old) SetWindowLongPtrW(surface->window, GWL_EXSTYLE, old);
        return PET_SURFACE_OS_ERROR;
    }
    pet_render_input_note(surface->render_diag,click_through);
    return PET_SURFACE_OK;
}
