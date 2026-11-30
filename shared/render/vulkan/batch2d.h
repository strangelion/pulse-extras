/* Ordered tiled BGRA8 renderer. Atlas and output pixels are premultiplied
 * alpha; tint and clear colors are straight 0xAARRGGBB. Coordinates are
 * physical pixels, clip rectangles are half-open. Caller-owned buffers
 * may be device local or coherent upload storage. Only submit data built
 * by the validated builder; keep it immutable until fence retirement. */
#ifndef PULSE_VK_BATCH2D_H
#define PULSE_VK_BATCH2D_H
#include "compute.h"
#include "../policy.h"
#define PULSE_BATCH_TILE 8u
#define PULSE_BATCH_MAX_ITEMS 4096u
#define PULSE_BATCH_MAX_REFS 262144u
#define PULSE_BATCH_TILE_LIMIT 256u
#define PULSE_BATCH_MAX_TILES 16384u
typedef struct {
    int32_t x,y,w,h;
    int32_t clip_left,clip_top,clip_right,clip_bottom;
    uint32_t u,v,uw,vh;
    uint32_t color,radius,kind,reserved;
} PulseBatchItem;
_Static_assert(sizeof(PulseBatchItem)==64,"batch item ABI");
typedef struct {uint32_t w,h,aw,ah,count,tiles_x,tiles_y,clear;} PulseBatchConfig;
_Static_assert(sizeof(PulseBatchConfig)==32,"batch config ABI");
typedef struct {uint32_t width,height,x,y,row;} PulseBatchAtlas;
typedef struct {uint32_t x,y,w,h;} PulseBatchRegion;
/* Simple bounded row allocator; reset/rebuild explicitly. A one-pixel
 * guard separates allocations; shader also clamps filtering to region. */
int pulse_batch_atlas_alloc(PulseBatchAtlas *a,uint32_t w,uint32_t h,PulseBatchRegion *out);
/* words: tiles+1 prefix offsets followed by ordered item indices.
 * scratch: tiles uint32_t counters, caller-provided, no allocations.
 * Returns used word count, 0 on invalid or over-budget scene. */
uint32_t pulse_batch_build(PulseBatchConfig c,const PulseBatchItem *items,
    uint32_t *words,uint32_t capacity,uint32_t *scratch,uint32_t scratch_count);
typedef PulseVkCompute PulseVkBatch;
VkResult pulse_vk_batch_create(PulseVkBatch *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
    uint32_t family,const uint32_t *spirv,size_t bytes);
VkResult pulse_vk_batch_submit(PulseVkBatch *b,PulseBatchConfig c,uint32_t word_count,
    VkBuffer atlas,VkDeviceSize atlas_bytes,VkBuffer items,VkDeviceSize item_bytes,
    VkBuffer bins,VkDeviceSize bin_bytes,VkBuffer output,VkDeviceSize output_bytes);
#endif
