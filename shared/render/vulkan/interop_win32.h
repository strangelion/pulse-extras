/* Optional Vulkan 1.1 / D3D11 shared-image bridge.
 * No host capture, no CPU mapping, no global device. The caller must
 * serialize all Vulkan queue and D3D context use on the owner thread.
 * Requires VK_KHR_external_memory_win32 and VK_KHR_win32_keyed_mutex
 * enabled at VkDevice creation. A successful probe is NOT live readiness.
 */
#ifndef PULSE_RENDER_VK_INTEROP_WIN32_H
#define PULSE_RENDER_VK_INTEROP_WIN32_H
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include "../policy.h"

typedef struct {VkPhysicalDevice physical;uint32_t family;} PulseVkDxAdapter;
typedef enum {
    PULSE_VK_DX_READY=0,PULSE_VK_DX_PENDING=1,PULSE_VK_DX_OFFERED=2,
    PULSE_VK_DX_D3D_OWNED=3,PULSE_VK_DX_FAILED=4
} PulseVkDxState;
typedef enum {PULSE_VK_DX_TO_D3D=0,PULSE_VK_DX_FROM_D3D=1} PulseVkDxDirection;

#define PULSE_VK_DX_DEVICE_FUNCTIONS(X) \
    X(DestroyImage) X(CreateImage) X(GetImageMemoryRequirements) X(GetMemoryWin32HandlePropertiesKHR) \
    X(AllocateMemory) X(FreeMemory) X(BindImageMemory) X(CreateCommandPool) X(DestroyCommandPool) \
    X(AllocateCommandBuffers) X(ResetCommandPool) X(BeginCommandBuffer) X(EndCommandBuffer) \
    X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CreateFence) X(DestroyFence) \
    X(ResetFences) X(GetFenceStatus) X(QueueSubmit)

typedef struct {
    DWORD owner;
    VkDevice device;
    VkQueue queue;
    uint32_t family,width,height;
    PulseVkDxState state;
    PulseVkDxDirection direction;
    ID3D11Texture2D *texture;
    IDXGIKeyedMutex *mutex;
    HANDLE export_handle; /* only explicit exported output bridges */
    HANDLE peer_process; /* pinned SYNCHRONIZE handle, one consumer */
    VkImage image;
    VkDeviceMemory memory;
    VkCommandPool pool;
    VkCommandBuffer command;
    VkFence fence;
#define PULSE_VK_DX_DECL(name) PFN_vk##name name;
    PULSE_VK_DX_DEVICE_FUNCTIONS(PULSE_VK_DX_DECL)
#undef PULSE_VK_DX_DECL
} PulseVkDxBridge;

/* Exact adapter LUID, Vulkan >=1.1, single node and importable BGRA8.
 * VK_ERROR_FEATURE_NOT_PRESENT/FORMAT_NOT_SUPPORTED means do not admit. */
VkResult pulse_vk_dx_find(PFN_vkGetInstanceProcAddr get,VkInstance instance,ID3D11Device *d3d,
                          uint32_t w,uint32_t h,PulseVkDxAdapter *out);
VkResult pulse_vk_dx_find_diag(PFN_vkGetInstanceProcAddr get,VkInstance instance,ID3D11Device *d3d,
                               uint32_t w,uint32_t h,PulseVkDxAdapter *out,PulseVkDxReason *out_reason);
/* Caller owns device/queue until destroy; use the adapter returned by find.
 * Buffer submissions require same queue family, TRANSFER_SRC usage,
 * offset zero, tightly packed BGRA8, and prior writes on that queue (or
 * explicit caller synchronization). Buffer lives until poll succeeds. */
VkResult pulse_vk_dx_create(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
                            uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h);
VkResult pulse_vk_dx_create_direction(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
                            uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h,PulseVkDxDirection direction);
/* TO_D3D: source TRANSFER_SRC, submit in READY, poll -> OFFERED.
 * FROM_D3D: target TRANSFER_DST, submit in OFFERED, poll -> READY.
 * Target is available for subsequent compute on the same queue after poll. */
VkResult pulse_vk_dx_submit(PulseVkDxBridge *b,VkBuffer buffer,VkDeviceSize bytes);
/* Copy a rectangular subregion of a larger tightly packed BGRA buffer
 * to an output bridge. Only TO_D3D; checked source extent and row pitch. */
VkResult pulse_vk_dx_submit_crop(PulseVkDxBridge *b,VkBuffer source,VkDeviceSize bytes,
    uint32_t source_width,uint32_t source_height,uint32_t x,uint32_t y);
VkResult pulse_vk_dx_poll(PulseVkDxBridge *b);
/* Zero-timeout acquire. TO_D3D consumes key 1, releases key 0.
 * FROM_D3D produces on key 0, releases key 1. Copy to/from the D3D
 * texture while held. Do not retain/use after release; submit/flush
 * the D3D commands before releasing. */
HRESULT pulse_vk_dx_acquire(PulseVkDxBridge *b,ID3D11Texture2D **texture);
HRESULT pulse_vk_dx_release(PulseVkDxBridge *b);
/* Refuse destruction while Vulkan is pending or D3D holds the mutex. */
VkResult pulse_vk_dx_destroy(PulseVkDxBridge *b);

/* Broker output: create an anonymous shared NT handle once. Duplicate
 * only into an independently authenticated, caller-owned process handle
 * with PROCESS_DUP_HANDLE (never a PID supplied by IPC). The returned
 * handle belongs to that process; the receiver closes it after open.
 * Exactly one trusted consumer; no local acquire on an exported bridge.
 * No handle, pointer or HWND validation substitutes for peer identity. */
VkResult pulse_vk_dx_create_export(PulseVkDxBridge *b,PFN_vkGetDeviceProcAddr get,
    VkDevice device,VkQueue queue,uint32_t family,ID3D11Device *d3d,uint32_t w,uint32_t h);
HRESULT pulse_vk_dx_duplicate_output(PulseVkDxBridge *b,HANDLE authorized_process,HANDLE *remote_handle,LUID *adapter);
/* After the remote reader releases key 0, reclaim without blocking.
 * Before remote consumption, key 0 must remain unavailable. */
VkResult pulse_vk_dx_reclaim_output(PulseVkDxBridge *b);

/* Consumer on its own D3D device/window owner thread. No Vulkan device
 * required. Shared handle is borrowed by open, not closed here. */
typedef struct {
    DWORD owner;
    ID3D11Device *device;
    ID3D11Texture2D *texture;
    IDXGIKeyedMutex *mutex;
    uint32_t width,height,held,failed;
} PulseDxPeerOutput;
HRESULT pulse_dx_peer_open(PulseDxPeerOutput *p,ID3D11Device *device,HANDLE shared,
    LUID adapter,uint32_t w,uint32_t h);
HRESULT pulse_dx_peer_acquire(PulseDxPeerOutput *p,ID3D11Texture2D **texture);
HRESULT pulse_dx_peer_release(PulseDxPeerOutput *p,ID3D11DeviceContext *ctx);
HRESULT pulse_dx_peer_close(PulseDxPeerOutput *p);
#endif
