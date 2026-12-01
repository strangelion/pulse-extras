/* Owner-thread Vulkan sprite adapter. One pending frame and one
 * replaceable queued cell. No GPU readback. */
#ifndef PULSE_PET_VULKAN_WIN32_H
#define PULSE_PET_VULKAN_WIN32_H
#include "pet_surface_win32.h"
typedef struct pet_vk pet_vk;
pet_vk *pet_vk_open(HWND window,unsigned width,unsigned height);
int pet_vk_queue(pet_vk *v,const uint8_t *atlas,unsigned stride,unsigned sx,unsigned sy,
    const uint8_t *bgra,BYTE opacity);
int pet_vk_tick(pet_vk *v); /* -1 failed, 0 pending/idle, 1 presented */
int pet_vk_busy(const pet_vk *v);
void pet_vk_retire(pet_vk *v);
int pet_vk_close(pet_vk **v); /* 0: retry after GPU retirement */
#endif
