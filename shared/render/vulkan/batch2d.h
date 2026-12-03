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
/* UV fields describe atlas region for SPRITE/MASK, local endpoints
 * (x0,y0,x1,y1) for SEGMENT, and the bottom color in u for GRADIENT.
 * radius is corner radius, or half stroke width for SEGMENT.
 * aux is the inward stroke width for OUTLINE. */
typedef enum {
    PULSE_BATCH_SOLID=0,PULSE_BATCH_SPRITE=1,PULSE_BATCH_MASK=2,
    PULSE_BATCH_ELLIPSE=3,PULSE_BATCH_OUTLINE=4,
    PULSE_BATCH_SEGMENT=5,PULSE_BATCH_GRADIENT=6
} PulseBatchKind;
typedef struct {
    int32_t x,y,w,h;
    int32_t clip_left,clip_top,clip_right,clip_bottom;
    uint32_t u,v,uw,vh;
    uint32_t color,radius,kind,aux;
} PulseBatchItem;
_Static_assert(sizeof(PulseBatchItem)==64,"batch item ABI");
typedef struct {uint32_t w,h,aw,ah,count,tiles_x,tiles_y,clear;} PulseBatchConfig;
_Static_assert(sizeof(PulseBatchConfig)==32,"batch config ABI");
typedef struct {uint32_t width,height,x,y,row;} PulseBatchAtlas;
typedef struct {uint32_t x,y,w,h;} PulseBatchRegion;
/* Simple bounded row allocator; reset/rebuild explicitly. A one-pixel
 * guard separates allocations; shader also clamps filtering to region. */
int pulse_batch_atlas_alloc(PulseBatchAtlas *a,uint32_t w,uint32_t h,PulseBatchRegion *out);
/* Copy caller-rasterized grayscale coverage (glyphs or vector paths) to
 * a region as premultiplied white. No shaping, font IO or path parsing.
 * Strides/capacities are explicit. Caller must synchronize atlas writes. */
int pulse_batch_atlas_mask(uint32_t *atlas,size_t pixels,uint32_t aw,uint32_t ah,
    PulseBatchRegion region,const uint8_t *mask,size_t bytes,uint32_t stride);
/* Fixed-size grid paging for large sprite sheets and animation strips.
 * Each cell has a one-pixel guard at its right and bottom. The caller
 * owns pages and their lifetime; this helper allocates nothing. */
int pulse_batch_grid_region(uint32_t aw,uint32_t ah,uint32_t w,uint32_t h,
    uint32_t index,uint32_t *page,PulseBatchRegion *out);
/* Copy a straight RGBA8 source rectangle to a premultiplied BGRA8 atlas
 * region. Source stride and height are in pixels (up to 8192 each).
 * Source and destination must not overlap. All bounds are checked before
 * writes; neighboring regions are unchanged. Upload only on cache miss. */
int pulse_batch_atlas_rgba(uint32_t *atlas,size_t pixels,uint32_t aw,uint32_t ah,
    PulseBatchRegion region,const uint8_t *src,size_t bytes,uint32_t stride,
    uint32_t rows,uint32_t sx,uint32_t sy);
/* Copy a premultiplied BGRA8 source rectangle (WIC, Shell thumbnails, D2D)
 * directly into the premultiplied BGRA8 Vulkan atlas. Bounds, overlap, and
 * premultiplied channel invariants are checked before writing. */
int pulse_batch_atlas_pbgra(uint32_t *atlas,size_t pixels,uint32_t aw,uint32_t ah,
    PulseBatchRegion region,const uint8_t *src,size_t bytes,uint32_t stride,
    uint32_t rows,uint32_t sx,uint32_t sy);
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
