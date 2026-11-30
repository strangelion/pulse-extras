/* Optional live lens consumer. No Vulkan headers in the normal renderer.
 * Compile only with the embedded validated shader and official headers.
 * Called on the D3D device owner thread. Never starts capture.
 */
#ifndef PULSE_VK_LIVE_WIN32_H
#define PULSE_VK_LIVE_WIN32_H
#include <windows.h>
#include <d3d11.h>
#include "../policy.h"
typedef struct PulseVkLive PulseVkLive;
typedef struct {
    uint32_t sw,sh,x,y,w,h,radius;
    int32_t crop_left,crop_top;
    PulseLensOptions optics;
    uint64_t generation,sampled_at;
} PulseVkLiveFrame;
/* 1: copied or retained a compatible Vulkan result, 0: use D3D,
 * -1: unavailable, disable further attempts for this renderer.
 * Retention requires the prior result to still be in dest. Release the
 * consumer before replacing dest or invalidating its capture session. */
int pulse_vk_live_try(PulseVkLive **live,ID3D11Device *device,ID3D11Texture2D *source,
    ID3D11Texture2D *dest,const PulseVkLiveFrame *frame);
void pulse_vk_live_release(PulseVkLive **live);
int pulse_vk_live_requested(void);
#endif
