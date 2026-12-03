/* Owner-thread Vulkan sprite adapter. One pending frame and one
 * replaceable queued cell. No GPU readback. */
#ifndef PULSE_PET_VULKAN_WIN32_H
#define PULSE_PET_VULKAN_WIN32_H
#include "pet_surface_win32.h"
#include "pet_render_ipc.h"
typedef struct pet_vk pet_vk;
pet_vk *pet_vk_open(HWND window,unsigned width,unsigned height,pet_render_mailbox *mailbox,HANDLE wake,pet_render_diag *diag);
int pet_vk_queue(pet_vk *v,const uint8_t *atlas,unsigned stride,unsigned sx,unsigned sy,
    const uint8_t *bgra,BYTE opacity,BOOL gaze_measure,DWORD gaze_sample_tick);
/* Rebuild the latest requested CPU fallback from an owned source cell.
 * No source atlas pointer survives queueing. */
int pet_vk_restore_cpu(const pet_vk *v,uint8_t *bgra,size_t bytes);
int pet_vk_tick(pet_vk *v); /* -1 failed, 0 pending/idle, 1 presented */
int pet_vk_busy(const pet_vk *v);
DWORD pet_vk_poll_ms(const pet_vk *v,unsigned population);
int pet_vk_is_shared(const pet_vk *v);
unsigned pet_vk_render_mode(const pet_vk *v);
int pet_vk_copy_cell(const pet_vk *v,uint8_t *cell,size_t bytes);
void pet_vk_retire(pet_vk *v);
/* Release light presenter and request reusable broker registration. */
void pet_vk_retire_recycle(pet_vk *v);
int pet_vk_close(pet_vk **v); /* 0: retry after GPU retirement */
#endif
