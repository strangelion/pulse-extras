/* Exact alpha coverage, independent of color. Caller supplies validated
 * pixel dimensions and distinct source/destination ranges. One bit per pixel. */
#ifndef PULSE_RENDER_HIT_MASK_H
#define PULSE_RENDER_HIT_MASK_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define PULSE_RENDER_HIT_MASK_HAS_SSE2 1
#endif
static inline size_t pulse_hit_mask_bytes(size_t pixels){
    return pixels/8u+(pixels%8u!=0);
}
static inline void pulse_hit_mask_build(uint8_t *mask,const uint8_t *bgra,size_t pixels,uint8_t opacity){
    if(!pixels)return;
    if(!opacity){memset(mask,0,pulse_hit_mask_bytes(pixels));return;}
    /* floor((alpha*opacity+127)/255)>0 iff alpha*opacity>=128. */
    unsigned threshold=(128u+opacity-1u)/opacity;
    size_t i=0,j=0;
#ifdef PULSE_RENDER_HIT_MASK_HAS_SSE2
    const __m128i limit=_mm_set1_epi32((int)threshold-1);
    /* Extract four unsigned alpha lanes from each unaligned load.
     * Two comparisons and movemasks pack exactly eight pixels per byte. */
    for(;pixels-i>=8u;i+=8u,j++){
        const __m128i a=_mm_srli_epi32(_mm_loadu_si128((const __m128i *)(const void *)(bgra+i*4u)),24);
        const __m128i b=_mm_srli_epi32(_mm_loadu_si128((const __m128i *)(const void *)(bgra+i*4u+16u)),24);
        unsigned lo=(unsigned)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(a,limit)));
        unsigned hi=(unsigned)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(b,limit)));
        mask[j]=(uint8_t)(lo|(hi<<4));
    }
#endif
    for(;i<pixels;j++){
        unsigned bits=0;
        for(unsigned k=0;k<8u&&i<pixels;k++,i++)
            bits|=(unsigned)(bgra[i*4u+3]>=threshold)<<k;
        mask[j]=(uint8_t)bits;
    }
}
static inline int pulse_hit_mask_test(const uint8_t *mask,size_t index){
    return (mask[index/8u]>>(index%8u))&1u;
}
#endif
