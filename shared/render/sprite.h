/* Portable region-clamped RGBA8 -> premultiplied BGRA8 sampling.
 * No allocation, global state, or source mutation. Source and destination
 * must be nonoverlapping. Integer pixel-center bilinear filtering avoids
 * transparent RGB halos and adjacent atlas cells bleeding into a sprite. */
#ifndef PULSE_RENDER_SPRITE_H
#define PULSE_RENDER_SPRITE_H
#include <stdint.h>
#include <stddef.h>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define PULSE_RENDER_SPRITE_HAS_SSE2 1
#endif
typedef struct {uint32_t first,second,weight;} PulseSpriteAxis;
/* Compute one pixel-center mapping in 16.16 fixed point. Callers advance
 * by step instead of performing a 64-bit divide for every output pixel. */
static inline int64_t pulse_sprite_axis_start(uint32_t src,uint32_t dst){
    return ((int64_t)src*32768u+dst/2u)/dst-32768;
}
static inline int64_t pulse_sprite_axis_step(uint32_t src,uint32_t dst){
    return ((int64_t)src*65536u+dst/2u)/dst;
}
static inline PulseSpriteAxis pulse_sprite_axis_fixed(int64_t coordinate,uint32_t src){
    if(coordinate<=0)return (PulseSpriteAxis){0,0,0};
    int64_t last=(int64_t)(src-1u)*65536;
    if(coordinate>=last)return (PulseSpriteAxis){src-1u,src-1u,0};
    uint32_t first=(uint32_t)(coordinate>>16);
    uint32_t weight=(uint32_t)(((coordinate&65535)+128)>>8);
    if(weight==256u){
        ++first;weight=0;
        if(first>=src-1u)return (PulseSpriteAxis){src-1u,src-1u,0};
    }
    return (PulseSpriteAxis){first,first+1u,weight};
}
static inline void pulse_sprite_pixel(const uint8_t *src,uint8_t *dst){
    unsigned a=src[3];
    if(!a){dst[0]=dst[1]=dst[2]=dst[3]=0;return;}
    if(a==255u){dst[0]=src[2];dst[1]=src[1];dst[2]=src[0];dst[3]=255;return;}
    dst[0]=(uint8_t)((src[2]*a+127u)/255u);
    dst[1]=(uint8_t)((src[1]*a+127u)/255u);
    dst[2]=(uint8_t)((src[0]*a+127u)/255u);
    dst[3]=(uint8_t)a;
}
#ifdef PULSE_RENDER_SPRITE_HAS_SSE2
static inline __m128i pulse_sprite_premul4_sse2(__m128i v){
    const __m128i low_mask=_mm_setr_epi16(-1,-1,-1,-1,0,0,0,0);
    const __m128i high_mask=_mm_setr_epi16(0,0,0,0,-1,-1,-1,-1);
    const __m128i alpha_mask=_mm_setr_epi16(0,0,0,-1,0,0,0,-1);
    const __m128i alpha=_mm_or_si128(
        _mm_and_si128(_mm_shufflelo_epi16(v,_MM_SHUFFLE(3,3,3,3)),low_mask),
        _mm_and_si128(_mm_shufflehi_epi16(v,_MM_SHUFFLE(3,3,3,3)),high_mask));
    const __m128i bgra=_mm_shufflehi_epi16(
        _mm_shufflelo_epi16(v,_MM_SHUFFLE(3,0,1,2)),_MM_SHUFFLE(3,0,1,2));
    const __m128i product=_mm_add_epi16(_mm_mullo_epi16(bgra,alpha),_mm_set1_epi16(127));
    const __m128i divided=_mm_srli_epi16(_mm_add_epi16(product,
        _mm_add_epi16(_mm_set1_epi16(1),_mm_srli_epi16(product,8))),8);
    return _mm_or_si128(_mm_andnot_si128(alpha_mask,divided),_mm_and_si128(alpha_mask,v));
}
#endif
static inline void pulse_sprite_pixels4(const uint8_t *src,uint8_t *dst){
#ifdef PULSE_RENDER_SPRITE_HAS_SSE2
    const __m128i zero=_mm_setzero_si128();
    const __m128i raw=_mm_loadu_si128((const __m128i *)(const void *)src);
    const __m128i lo=_mm_unpacklo_epi8(raw,zero),hi=_mm_unpackhi_epi8(raw,zero);
    const __m128i out=_mm_packus_epi16(pulse_sprite_premul4_sse2(lo),pulse_sprite_premul4_sse2(hi));
    _mm_storeu_si128((__m128i *)(void *)dst,out);
#else
    for(unsigned i=0;i<4;i++)pulse_sprite_pixel(src+i*4u,dst+i*4u);
#endif
}
/* Copy alpha lanes of four pixels without altering the hit-test DIB's
 * RGB lanes. Unaligned rows and scalar tails are supported. */
static inline void pulse_sprite_alpha4(const uint8_t *src,uint8_t *dst){
#ifdef PULSE_RENDER_SPRITE_HAS_SSE2
    const __m128i mask=_mm_set1_epi32((int32_t)UINT32_C(0xff000000));
    const __m128i a=_mm_loadu_si128((const __m128i *)(const void *)src);
    const __m128i b=_mm_loadu_si128((const __m128i *)(const void *)dst);
    _mm_storeu_si128((__m128i *)(void *)dst,_mm_or_si128(_mm_and_si128(a,mask),_mm_andnot_si128(mask,b)));
#else
    for(unsigned i=0;i<4;i++)dst[i*4u+3]=src[i*4u+3];
#endif
}
/* Logical dimensions <=8192; destination <=1 MiPixel. Source stride
 * measured in pixels. Validate all byte ranges before writing anything. */
static inline int pulse_sprite_buffers_valid(const uint8_t *src,size_t bytes,
    uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy,uint32_t sw,uint32_t sh,
    uint8_t *dst,size_t dst_bytes,uint32_t dw,uint32_t dh){
    if(!src||!dst||!stride||!rows||stride>8192||rows>8192||!sw||!sh||
       sw>stride||sh>rows||sx>stride-sw||sy>rows-sh||
       !dw||!dh||dw>2048||dh>2048||(uint64_t)dw*dh>1048576u||
       (uint64_t)stride*rows*4u>bytes||(uint64_t)dw*dh*4u>dst_bytes)return 0;
    uintptr_t a=(uintptr_t)src,b=(uintptr_t)dst;
    size_t output_bytes=(size_t)dw*dh*4u,source_bytes=(size_t)stride*rows*4u;
    if((a<=b&&b-a<source_bytes)||(b<a&&a-b<output_bytes))return 0;
    return 1;
}
/* Produce only the alpha bytes of a BGRA-sized destination. GPU sprite
 * presenters can reuse the CPU fallback DIB as hit-test scratch without
 * evaluating three redundant color channels. RGB is deliberately untouched. */
static inline int pulse_sprite_alpha(const uint8_t *src,size_t bytes,
    uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy,uint32_t sw,uint32_t sh,
    uint8_t *dst,size_t dst_bytes,uint32_t dw,uint32_t dh){
    if(!pulse_sprite_buffers_valid(src,bytes,stride,rows,sx,sy,sw,sh,dst,dst_bytes,dw,dh))return 0;
    const uint8_t *base=src+((size_t)sy*stride+sx)*4u;
    if(sw==dw&&sh==dh){
        for(uint32_t y=0;y<dh;y++){
            const uint8_t *line=base+(size_t)y*stride*4u;
            uint8_t *out=dst+(size_t)y*dw*4u;
            uint32_t x=0;
            for(;x+4u<=dw;x+=4u)pulse_sprite_alpha4(line+x*4u,out+x*4u);
            for(;x<dw;x++)out[x*4u+3]=line[x*4u+3];
        }
        return 1;
    }
    int64_t yc=pulse_sprite_axis_start(sh,dh),ys=pulse_sprite_axis_step(sh,dh);
    int64_t xs=pulse_sprite_axis_step(sw,dw);
    for(uint32_t y=0;y<dh;y++,yc+=ys){
        PulseSpriteAxis ay=pulse_sprite_axis_fixed(yc,sh);
        const uint8_t *top=base+(size_t)ay.first*stride*4u;
        const uint8_t *bottom=base+(size_t)ay.second*stride*4u;
        int64_t xc=pulse_sprite_axis_start(sw,dw);
        for(uint32_t x=0;x<dw;x++,xc+=xs){
            PulseSpriteAxis ax=pulse_sprite_axis_fixed(xc,sw);
            uint32_t wx=ax.weight,wy=ay.weight,ix=256u-wx,iy=256u-wy;
            uint32_t alpha=ix*iy*top[ax.first*4u+3]+wx*iy*top[ax.second*4u+3]+
                ix*wy*bottom[ax.first*4u+3]+wx*wy*bottom[ax.second*4u+3];
            dst[((size_t)y*dw+x)*4u+3]=(uint8_t)((alpha+32768u)/65536u);
        }
    }
    return 1;
}
static inline int pulse_sprite_rgba_to_bgra(const uint8_t *src,size_t bytes,
    uint32_t stride,uint32_t rows,uint32_t sx,uint32_t sy,uint32_t sw,uint32_t sh,
    uint8_t *dst,size_t dst_bytes,uint32_t dw,uint32_t dh){
    if(!pulse_sprite_buffers_valid(src,bytes,stride,rows,sx,sy,sw,sh,dst,dst_bytes,dw,dh))return 0;
    const uint8_t *base=src+((size_t)sy*stride+sx)*4u;
    if(sw==dw&&sh==dh){
        for(uint32_t y=0;y<dh;y++){
            const uint8_t *line=base+(size_t)y*stride*4u;
            uint8_t *out=dst+(size_t)y*dw*4u;
            uint32_t x=0;
            for(;x+4u<=dw;x+=4u)pulse_sprite_pixels4(line+x*4u,out+x*4u);
            for(;x<dw;x++)pulse_sprite_pixel(line+x*4u,out+x*4u);
        }
        return 1;
    }
    /* 16.16 incremental coordinates avoid per-pixel integer division.
     * Four samples are unrolled; interpolation remains premultiplied-alpha
     * and bounded to the selected atlas cell. No temporary frame allocation. */
    int64_t ycoord=pulse_sprite_axis_start(sh,dh),ystep=pulse_sprite_axis_step(sh,dh);
    const uint32_t den=255u*65536u;
    for(uint32_t y=0;y<dh;y++,ycoord+=ystep){
        PulseSpriteAxis ay=pulse_sprite_axis_fixed(ycoord,sh);
        const uint8_t *top=base+(size_t)ay.first*stride*4u;
        const uint8_t *bottom=base+(size_t)ay.second*stride*4u;
        uint8_t *out=dst+(size_t)y*dw*4u;
        int64_t xcoord=pulse_sprite_axis_start(sw,dw),xstep=pulse_sprite_axis_step(sw,dw);
        for(uint32_t x=0;x<dw;x++,xcoord+=xstep,out+=4){
            PulseSpriteAxis ax=pulse_sprite_axis_fixed(xcoord,sw);
            const uint8_t *p00=top+ax.first*4u,*p10=top+ax.second*4u;
            const uint8_t *p01=bottom+ax.first*4u,*p11=bottom+ax.second*4u;
            uint32_t wx=ax.weight,wy=ay.weight,ix=256u-wx,iy=256u-wy;
            uint32_t w00=ix*iy,w10=wx*iy,w01=ix*wy,w11=wx*wy;
            uint32_t a00=w00*p00[3],a10=w10*p10[3],a01=w01*p01[3],a11=w11*p11[3];
            uint32_t alpha=a00+a10+a01+a11;
            uint32_t blue=a00*p00[2]+a10*p10[2]+a01*p01[2]+a11*p11[2];
            uint32_t green=a00*p00[1]+a10*p10[1]+a01*p01[1]+a11*p11[1];
            uint32_t red=a00*p00[0]+a10*p10[0]+a01*p01[0]+a11*p11[0];
            out[0]=(uint8_t)((blue+den/2u)/den);
            out[1]=(uint8_t)((green+den/2u)/den);
            out[2]=(uint8_t)((red+den/2u)/den);
            out[3]=(uint8_t)((alpha+32768u)/65536u);
        }
    }
    return 1;
}
#endif
