/* Vulkan-to-HWND presentation adapter, independent of extension logic.
 * Caller owns the group, source buffer and HWND. Same owner thread;
 * source must be TRANSFER_SRC and written on group's queue.
 * A pending source stays alive until poll/close retires the transfer.
 * Use an existing DComp device; no new compositor per frame.
 */
#ifndef PULSE_VK_PRESENT_WIN32_H
#define PULSE_VK_PRESENT_WIN32_H
#include "session_win32.h"
#include "batch2d.h"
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
/* Exported output mode has no HWND/DirectComposition on the producer.
 * The authenticated receiver owns its local presentation. */
VkResult pulse_vk_present_open_export(PulseVkPresent *p,PulseVkDxDevice *g,uint32_t width,uint32_t height);
/* Local texture without a window: caller owns subsequent D3D presentation. */
VkResult pulse_vk_present_open_buffer(PulseVkPresent *p,PulseVkDxDevice *g,uint32_t width,uint32_t height);
VkResult pulse_vk_present_submit(PulseVkPresent *p,VkBuffer source,VkDeviceSize bytes);
/* Poll then present a finished frame. VK_NOT_READY is normal.
 * Failure means caller must use existing D3D/CPU path. */
VkResult pulse_vk_present_poll(PulseVkPresent *p);
VkResult pulse_vk_present_close(PulseVkPresent *p);

/* Bounded one-page batch-to-HWND session. Uploads are host-coherent;
 * output is device-local and is never mapped. The device and comp are
 * borrowed; keep them alive and serialize queue/context on owner thread.
 * One frame in flight; callers upload only changed regions while idle.
 * Independent of Companion policy, input, window ownership and IPC. */
typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkDeviceSize bytes,alloc_size;
    void *mapped;
    uint32_t coherent;
} PulseVkSceneBuffer;
typedef struct {
    PulseVkDxDevice *group;
    PulseVkPresent present;
    PulseVkBatch batch;
    PulseVkSceneBuffer buffers[4];
    PFN_vkUnmapMemory unmap;
    uint32_t *scratch;
    uint64_t reserved;
    uint32_t width,height,aw,ah,max_items,bin_words,tiles;
    uint32_t phase,closing,failed;
} PulseVkScene;
VkResult pulse_vk_scene_open(PulseVkScene *s,PulseVkDxDevice *g,PulseCompDevice *comp,
    HWND window,uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,
    const uint32_t *spirv,size_t bytes);
/* Compute-only scene owns one shared atlas and output. Consumers must
 * retire every GPU copy before next upload/submit/close. */
VkResult pulse_vk_scene_open_compute(PulseVkScene *s,PulseVkDxDevice *g,
    uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,const uint32_t *spirv,size_t bytes);
VkResult pulse_vk_scene_submit_extent(PulseVkScene *s,uint32_t w,uint32_t h,
    const PulseBatchItem *items,uint32_t count,uint32_t clear);
VkResult pulse_vk_scene_open_export(PulseVkScene *s,PulseVkDxDevice *g,
    uint32_t w,uint32_t h,uint32_t aw,uint32_t ah,uint32_t max_items,const uint32_t *spirv,size_t bytes);
HRESULT pulse_vk_scene_duplicate_output(PulseVkScene *s,HANDLE authorized_process,HANDLE *remote_handle,LUID *adapter);
VkResult pulse_vk_scene_upload(PulseVkScene *s,PulseBatchRegion region,
    const uint8_t *rgba,size_t bytes,uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy);
VkResult pulse_vk_scene_upload_pbgra(PulseVkScene *s,PulseBatchRegion region,
    const uint8_t *pbgra,size_t bytes,uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy);
VkResult pulse_vk_scene_submit(PulseVkScene *s,const PulseBatchItem *items,uint32_t count,uint32_t clear);
/* VK_SUCCESS after local presentation or exported output reclamation;
 * idle -> NOT_READY. A remote acknowledgment alone is not GPU retirement. */
VkResult pulse_vk_scene_poll(PulseVkScene *s);
/* Nonblocking retirement. Repeat until SUCCESS before releasing group. */
VkResult pulse_vk_scene_close(PulseVkScene *s);
#endif
