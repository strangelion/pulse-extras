/* Vulkan-to-HWND presentation adapter, independent of extension logic.
 * Caller owns the group, source buffer and HWND. Same owner thread;
 * source must be TRANSFER_SRC and written on group's queue.
 * A pending source stays alive until poll/close retires the transfer.
 * Use an existing DComp device; no new compositor per frame.
 */
#ifndef PULSE_VK_PRESENT_WIN32_H
#define PULSE_VK_PRESENT_WIN32_H
#include "session_win32.h"
#include "../composition_win32.h"
typedef struct {
    PulseVkDxDevice *group;
    PulseVkDxBridge bridge;
    PulseCompPresenter presenter;
    uint64_t reserved,frames,dropped;
    uint32_t failed,closing;
} PulseVkPresent;
VkResult pulse_vk_present_open(PulseVkPresent *p,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t width,uint32_t height);
VkResult pulse_vk_present_submit(PulseVkPresent *p,VkBuffer source,VkDeviceSize bytes);
/* Poll then present a finished frame. VK_NOT_READY is normal.
 * Failure means caller must use existing D3D/CPU path. */
VkResult pulse_vk_present_poll(PulseVkPresent *p);
VkResult pulse_vk_present_close(PulseVkPresent *p);
#endif
