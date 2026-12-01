/* Exact alpha coverage, independent of color. Caller supplies validated
 * pixel dimensions and distinct source/destination ranges. One bit per pixel. */
#ifndef PULSE_RENDER_HIT_MASK_H
#define PULSE_RENDER_HIT_MASK_H
#include <stdint.h>
#include <stddef.h>
static inline size_t pulse_hit_mask_bytes(size_t pixels){
    return pixels/8u+(pixels%8u!=0);
}
static inline void pulse_hit_mask_build(uint8_t *mask,const uint8_t *bgra,size_t pixels,uint8_t opacity){
    /* floor((alpha*opacity+127)/255)>0 iff alpha*opacity>=128.
     * Compute the threshold once, including the fully transparent case. */
    unsigned threshold=opacity?(128u+opacity-1u)/opacity:256u;
    size_t i=0;
    for(size_t j=0;j<pulse_hit_mask_bytes(pixels);j++){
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
