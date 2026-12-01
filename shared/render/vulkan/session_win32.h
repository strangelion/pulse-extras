/* Optional reusable Windows Vulkan compute session. No capture or CPU
 * pixel mapping, no global context. Device and sessions are owner-thread
 * objects; callers keep the structs zero-initialized and at stable addresses.
 * One job per session; multiple sessions may share a device/queue.
 * Caller serializes all D3D immediate-context access.
 */
#ifndef PULSE_VK_SESSION_WIN32_H
#define PULSE_VK_SESSION_WIN32_H
#include "interop_win32.h"
#include "lens.h"

#define PULSE_VK_SESSION_LIMIT 64u /* shared compute scene + bounded outputs; byte budget unchanged */
#define PULSE_VK_SESSION_BUDGET (64u*1024u*1024u)
typedef struct {
    HMODULE loader;
    DWORD owner;
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family,clients;
    uint64_t reserved;
    ID3D11Device *d3d;
    ID3D11DeviceContext *context;
    VkPhysicalDeviceMemoryProperties memory;
    VkDeviceSize non_coherent_atom_size;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkDestroyDevice DestroyDevice;
    PFN_vkGetDeviceProcAddr get;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges;
} PulseVkDxDevice;
typedef enum {
    PULSE_VK_SESSION_IDLE=0,PULSE_VK_SESSION_PENDING=1,
    PULSE_VK_SESSION_OUTPUT=2,PULSE_VK_SESSION_FAILED=3
} PulseVkSessionState;
typedef struct {
    PulseVkDxDevice *group;
    PulseVkDxBridge input,output;
    PulseVkLens lens;
    VkBuffer buffers[2];
    VkDeviceMemory memory[2];
    VkDeviceSize bytes[2];
    uint64_t reserved,submitted,completed,dropped;
    PulseVkSessionState state;
    uint32_t source_width,source_height,width,height;
} PulseVkDxSession;

/* Missing loader, adapter or extensions returns an error; no fallback
 * readiness flag is set. Device must be created before any sessions. */
VkResult pulse_vk_session_device_open(PulseVkDxDevice *g,ID3D11Device *d3d);
VkResult pulse_vk_session_device_close(PulseVkDxDevice *g);
VkResult pulse_vk_session_open(PulseVkDxSession *s,PulseVkDxDevice *g,
    uint32_t source_width,uint32_t source_height,uint32_t width,uint32_t height,
    const uint32_t *spirv,size_t size);
/* Source must be a same-device, single-sampled BGRA8 texture, at least
 * source_width x source_height. Only the indicated crop is copied.
 * Configuration refers to that cropped image; source_stride must
 * equal source_width. No unbounded queued frames: busy -> VK_NOT_READY.
 */
VkResult pulse_vk_session_submit(PulseVkDxSession *s,ID3D11Texture2D *source,
    uint32_t left,uint32_t top,PulseVkLensConfig config);
/* One nonblocking poll. VK_SUCCESS means output ready for copy. */
VkResult pulse_vk_session_poll(PulseVkDxSession *s);
/* Copies the finished frame into a same-device BGRA8 destination.
 * Caller owns destination; contents are unchanged on busy/error.
 * VK_NOT_READY: retry. VK_SUCCESS: session can accept another frame. */
VkResult pulse_vk_session_copy(PulseVkDxSession *s,ID3D11Texture2D *dest,
    uint32_t left,uint32_t top);
/* Stop admission and discard any completed output. Never blocks. If
 * work is still in flight returns VK_NOT_READY; caller must keep the
 * group alive and call again. Ambiguous mutex ownership must remain
 * retained rather than destroying live resources. */
VkResult pulse_vk_session_discard(PulseVkDxSession *s);
VkResult pulse_vk_session_close(PulseVkDxSession *s);
#endif
