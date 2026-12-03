#include "batch2d.h"
#include "../sprite.h"
#include <string.h>
static int dimensions(uint32_t w,uint32_t h){
    return w&&h&&w<=2048&&h<=2048&&(uint64_t)w*h<=PULSE_RENDER_GPU_PIXELS;
}
int pulse_batch_atlas_alloc(PulseBatchAtlas *a,uint32_t w,uint32_t h,PulseBatchRegion *out){
    if(!a||!out||!dimensions(a->width,a->height)||!w||!h||w>=a->width||h>=a->height||
       a->x>a->width||a->y>a->height||a->row>a->height-a->y)return 0;
    PulseBatchAtlas b=*a;
    if(w+1>b.width-b.x){b.x=0;b.y+=b.row;b.row=0;}
    if(h+1>b.height-b.y)return 0;
    *out=(PulseBatchRegion){b.x,b.y,w,h};
    b.x+=w+1;if(h+1>b.row)b.row=h+1;
    *a=b;return 1;
}
int pulse_batch_atlas_mask(uint32_t *atlas,size_t pixels,uint32_t aw,uint32_t ah,
    PulseBatchRegion r,const uint8_t *mask,size_t bytes,uint32_t stride){
    if(!atlas||!mask||!dimensions(aw,ah)||pixels<(size_t)aw*ah||
       !r.w||!r.h||r.w>aw||r.h>ah||r.x>aw-r.w||r.y>ah-r.h||
       stride<r.w||stride>65536u||(uint64_t)(r.h-1u)*stride+r.w>bytes)return 0;
    for(uint32_t y=0;y<r.h;y++)for(uint32_t x=0;x<r.w;x++){
        uint32_t v=mask[(size_t)y*stride+x];
        atlas[(size_t)(r.y+y)*aw+r.x+x]=v*0x01010101u;
    }
    return 1;
}
int pulse_batch_grid_region(uint32_t aw,uint32_t ah,uint32_t w,uint32_t h,
    uint32_t index,uint32_t *page,PulseBatchRegion *out){
    if(!page||!out||!dimensions(aw,ah)||!w||!h||w>=aw||h>=ah)return 0;
    uint32_t cols=aw/(w+1u),rows=ah/(h+1u),capacity=cols*rows;
    if(!capacity)return 0;
    uint32_t slot=index%capacity;
    *page=index/capacity;
    *out=(PulseBatchRegion){(slot%cols)*(w+1u),(slot/cols)*(h+1u),w,h};
    return 1;
}
int pulse_batch_atlas_rgba(uint32_t *atlas,size_t pixels,uint32_t aw,uint32_t ah,
    PulseBatchRegion r,const uint8_t *src,size_t bytes,uint32_t stride,
    uint32_t rows,uint32_t sx,uint32_t sy){
    if(!atlas||!src||!dimensions(aw,ah)||pixels<(size_t)aw*ah||
       !r.w||!r.h||r.w>aw||r.h>ah||r.x>aw-r.w||r.y>ah-r.h||
       !stride||!rows||stride>8192u||rows>8192u||
       r.w>stride||r.h>rows||sx>stride-r.w||sy>rows-r.h||
       (uint64_t)stride*rows*4u>bytes)return 0;
    size_t source_bytes=(size_t)stride*rows*4u,atlas_bytes=(size_t)aw*ah*4u;
    uintptr_t a=(uintptr_t)src,b=(uintptr_t)atlas;
    if((a<=b&&b-a<source_bytes)||(b<a&&a-b<atlas_bytes))return 0;
    for(uint32_t y=0;y<r.h;y++){
        const uint8_t *line=src+((size_t)(sy+y)*stride+sx)*4u;
        uint32_t *dst=atlas+(size_t)(r.y+y)*aw+r.x;
        uint32_t x=0;
#ifdef PULSE_RENDER_SPRITE_HAS_SSE2
        /* SSE2 is little-endian: packed BGRA bytes equal the uint32_t
         * encoding below. The scalar path remains endian-independent. */
        for(;x+4u<=r.w;x+=4u)pulse_sprite_pixels4(line+x*4u,(uint8_t *)(dst+x));
#endif
        for(;x<r.w;x++){
            uint8_t p[4];pulse_sprite_pixel(line+x*4u,p);
            dst[x]=(uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
        }
    }
    return 1;
}
int pulse_batch_atlas_pbgra(uint32_t *atlas,size_t pixels,uint32_t aw,uint32_t ah,
    PulseBatchRegion r,const uint8_t *src,size_t bytes,uint32_t stride,
    uint32_t rows,uint32_t sx,uint32_t sy){
    if(!atlas||!src||!dimensions(aw,ah)||pixels<(size_t)aw*ah||
       !r.w||!r.h||r.w>aw||r.h>ah||r.x>aw-r.w||r.y>ah-r.h||
       !stride||!rows||stride>8192u||rows>8192u||
       r.w>stride||r.h>rows||sx>stride-r.w||sy>rows-r.h||
       (uint64_t)stride*rows*4u>bytes)return 0;
    size_t source_bytes=(size_t)stride*rows*4u,atlas_bytes=(size_t)aw*ah*4u;
    uintptr_t a=(uintptr_t)src,b=(uintptr_t)atlas;
    if((a<=b&&b-a<source_bytes)||(b<a&&a-b<atlas_bytes))return 0;
    for(uint32_t y=0;y<r.h;y++){
        const uint8_t *line=src+((size_t)(sy+y)*stride+sx)*4u;
        uint32_t *dst=atlas+(size_t)(r.y+y)*aw+r.x;
        for(uint32_t x=0;x<r.w;x++){
            const uint8_t *p=line+x*4u;
            uint32_t alpha=p[3];
            uint32_t blue=p[0]>alpha?alpha:p[0];
            uint32_t green=p[1]>alpha?alpha:p[1];
            uint32_t red=p[2]>alpha?alpha:p[2];
            dst[x]=blue|(green<<8)|(red<<16)|(alpha<<24);
        }
    }
    return 1;
}
static int config_valid(PulseBatchConfig c){
    return dimensions(c.w,c.h)&&dimensions(c.aw,c.ah)&&c.count<=PULSE_BATCH_MAX_ITEMS&&
        c.tiles_x==(c.w+7u)/8u&&c.tiles_y==(c.h+7u)/8u&&c.tiles_x*c.tiles_y<=PULSE_BATCH_MAX_TILES;
}
typedef struct {uint32_t x0,y0,x1,y1;} Tiles;
static int item_tiles(PulseBatchConfig c,const PulseBatchItem *p,Tiles *t){
    if(p->kind>PULSE_BATCH_GRADIENT||(p->kind!=PULSE_BATCH_OUTLINE&&p->aux)||p->x<-32768||p->x>32768||p->y<-32768||p->y>32768||
       p->w<=0||p->w>2048||p->h<=0||p->h>2048||p->radius>1024||
       p->clip_left>p->clip_right||p->clip_top>p->clip_bottom)return 0;
    if((p->kind==PULSE_BATCH_SPRITE||p->kind==PULSE_BATCH_MASK)&&(!p->uw||!p->vh||p->uw>c.aw||p->vh>c.ah||p->u>c.aw-p->uw||p->v>c.ah-p->vh))return 0;
    if(p->kind==PULSE_BATCH_OUTLINE&&(!p->aux||p->aux>1024))return 0;
    if(p->kind==PULSE_BATCH_SEGMENT&&(!p->radius||p->u>(uint32_t)p->w||p->uw>(uint32_t)p->w||
        p->v>(uint32_t)p->h||p->vh>(uint32_t)p->h))return 0;
    int32_t l=p->x>p->clip_left?p->x:p->clip_left,top=p->y>p->clip_top?p->y:p->clip_top;
    int32_t r=p->x+p->w<p->clip_right?p->x+p->w:p->clip_right,b=p->y+p->h<p->clip_bottom?p->y+p->h:p->clip_bottom;
    if(l<0)l=0;
    if(top<0)top=0;
    if(r>(int32_t)c.w)r=(int32_t)c.w;
    if(b>(int32_t)c.h)b=(int32_t)c.h;
    *t=(Tiles){0};
    if(r<=l||b<=top)return 1;
    *t=(Tiles){(uint32_t)l/8u,(uint32_t)top/8u,((uint32_t)r+7u)/8u,((uint32_t)b+7u)/8u};
    return 1;
}
uint32_t pulse_batch_build(PulseBatchConfig c,const PulseBatchItem *items,uint32_t *words,uint32_t cap,uint32_t *scratch,uint32_t scratch_count){
    if(!config_valid(c)||(!items&&c.count)||!words||!scratch)return 0;
    uint32_t tiles=c.tiles_x*c.tiles_y,head=tiles+1,total=0;
    if(cap<head||scratch_count<tiles)return 0;
    memset(scratch,0,tiles*sizeof(*scratch));
    for(uint32_t i=0;i<c.count;i++){
        Tiles t;
        if(!item_tiles(c,&items[i],&t))return 0;
        for(uint32_t y=t.y0;y<t.y1;y++)for(uint32_t x=t.x0;x<t.x1;x++){
            uint32_t index=y*c.tiles_x+x;
            if(scratch[index]>=PULSE_BATCH_TILE_LIMIT||total>=PULSE_BATCH_MAX_REFS||total>=cap-head)return 0;
            ++scratch[index];++total;
        }
    }
    uint32_t prefix=0;
    for(uint32_t i=0;i<tiles;i++){
        words[i]=prefix;prefix+=scratch[i];scratch[i]=words[i];
    }
    words[tiles]=prefix;
    for(uint32_t i=0;i<c.count;i++){
        Tiles t;
        if(!item_tiles(c,&items[i],&t))return 0;
        for(uint32_t y=t.y0;y<t.y1;y++)for(uint32_t x=t.x0;x<t.x1;x++)
            words[head+scratch[y*c.tiles_x+x]++]=i;
    }
    return head+total;
}
VkResult pulse_vk_batch_create(PulseVkBatch *b,PFN_vkGetDeviceProcAddr get,VkDevice device,VkQueue queue,
    uint32_t family,const uint32_t *spirv,size_t bytes){
    return pulse_vk_compute_create(b,get,device,queue,family,spirv,bytes,4,sizeof(PulseBatchConfig));
}
VkResult pulse_vk_batch_submit(PulseVkBatch *b,PulseBatchConfig c,uint32_t words,
    VkBuffer atlas,VkDeviceSize ab,VkBuffer items,VkDeviceSize ib,
    VkBuffer bins,VkDeviceSize bb,VkBuffer output,VkDeviceSize ob){
    if(!config_valid(c)||words<c.tiles_x*c.tiles_y+1||words>c.tiles_x*c.tiles_y+1+PULSE_BATCH_MAX_REFS)
        return VK_ERROR_INITIALIZATION_FAILED;
    VkDeviceSize a=(VkDeviceSize)c.aw*c.ah*4u,i=(VkDeviceSize)(c.count?c.count:1)*sizeof(PulseBatchItem),
        n=(VkDeviceSize)words*4u,o=(VkDeviceSize)c.w*c.h*4u;
    if(ab<a||ib<i||bb<n||ob<o)return VK_ERROR_INITIALIZATION_FAILED;
    VkDescriptorBufferInfo buffers[4]={{atlas,0,a},{items,0,i},{bins,0,n},{output,0,o}};
    return pulse_vk_compute_submit(b,buffers,4,&c,sizeof(c),c.tiles_x,c.tiles_y);
}
