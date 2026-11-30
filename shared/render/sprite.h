/* Portable region-clamped RGBA8 -> premultiplied BGRA8 sampling.
 * No allocation, global state, or source mutation. Source and destination
 * must be nonoverlapping. Integer pixel-center bilinear filtering avoids
 * transparent RGB halos and adjacent atlas cells bleeding into a sprite. */
#ifndef PULSE_RENDER_SPRITE_H
#define PULSE_RENDER_SPRITE_H
#include <stdint.h>
#include <stddef.h>
typedef struct {uint32_t first,second,weight;} PulseSpriteAxis;
static inline PulseSpriteAxis pulse_sprite_axis(uint32_t p,uint32_t src,uint32_t dst){
    /* Exact rational pixel center, quantized to 1/256 of a source pixel.
     * All dimensions admitted below are <= 8192. */
    int64_t n=(int64_t)(2u*p+1u)*src-dst;
    if(n<=0)return (PulseSpriteAxis){0,0,0};
    uint32_t den=2u*dst;
    uint32_t first=(uint32_t)(n/den);
    if(first>=src-1u)return (PulseSpriteAxis){src-1u,src-1u,0};
    uint32_t weight=(uint32_t)(((n%den)*256+den/2u)/den);
    return (PulseSpriteAxis){first,first+1u,weight};
}
static inline void pulse_sprite_pixel(const uint8_t *src,uint8_t *dst){
    unsigned a=src[3];
    dst[0]=(uint8_t)((src[2]*a+127u)/255u);
    dst[1]=(uint8_t)((src[1]*a+127u)/255u);
    dst[2]=(uint8_t)((src[0]*a+127u)/255u);
    dst[3]=(uint8_t)a;
}
/* Logical dimensions <=8192; destination <=1 MiPixel. Source stride
 * measured in pixels. Validate all byte ranges before writing anything. */
static inline int pulse_sprite_rgba_to_bgra(const uint8_t *src,size_t bytes,
    uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy,uint32_t sw,uint32_t sh,
    uint8_t *dst,size_t dst_bytes,uint32_t dw,uint32_t dh){
    if(!src||!dst||!stride||!rows||stride>8192||rows>8192||!sw||!sh||
       sw>stride||sh>rows||sx>stride-sw||sy>rows-sh||
       !dw||!dh||dw>2048||dh>2048||(uint64_t)dw*dh>1048576u||
       (uint64_t)stride*rows*4u>bytes||(uint64_t)dw*dh*4u>dst_bytes)return 0;
    uintptr_t a=(uintptr_t)src,b=(uintptr_t)dst;
    size_t output_bytes=(size_t)dw*dh*4u,source_bytes=(size_t)stride*rows*4u;
    if((a<=b&&b-a<source_bytes)||(b<a&&a-b<output_bytes))return 0;
    const uint8_t *base=src+((size_t)sy*stride+sx)*4u;
    if(sw==dw&&sh==dh){
        for(uint32_t y=0;y<dh;y++){
            const uint8_t *line=base+(size_t)y*stride*4u;
            uint8_t *out=dst+(size_t)y*dw*4u;
            for(uint32_t x=0;x<dw;x++)pulse_sprite_pixel(line+x*4u,out+x*4u);
        }
        return 1;
    }
    /* Quantized weights use a fixed denominator; no
     * temporary image, per-frame heap allocation or full atlas conversion. */
    for(uint32_t y=0;y<dh;y++){
        PulseSpriteAxis ay=pulse_sprite_axis(y,sh,dh);
        const uint8_t *top=base+(size_t)ay.first*stride*4u;
        const uint8_t *bottom=base+(size_t)ay.second*stride*4u;
        uint8_t *out=dst+(size_t)y*dw*4u;
        for(uint32_t x=0;x<dw;x++,out+=4){
            PulseSpriteAxis ax=pulse_sprite_axis(x,sw,dw);
            const uint8_t *p[4]={top+ax.first*4u,top+ax.second*4u,bottom+ax.first*4u,bottom+ax.second*4u};
            uint32_t wx=ax.weight,wy=ay.weight;
            uint32_t weights[4]={(256u-wx)*(256u-wy),wx*(256u-wy),(256u-wx)*wy,wx*wy};
            uint32_t alpha=0,r=0,g=0,bv=0;
            for(unsigned i=0;i<4;i++){
                uint32_t w=weights[i]*p[i][3];
                alpha+=w;r+=w*p[i][0];g+=w*p[i][1];bv+=w*p[i][2];
            }
            /* Maximum channel sum is 255*255*65536; rounding still fits
             * uint32_t. Interpolate premultiplied channels before rounding. */
            const uint32_t den=255u*65536u;
            out[0]=(uint8_t)((bv+den/2u)/den);
            out[1]=(uint8_t)((g+den/2u)/den);
            out[2]=(uint8_t)((r+den/2u)/den);
            out[3]=(uint8_t)((alpha+32768u)/65536u);
        }
    }
    return 1;
}
#endif
