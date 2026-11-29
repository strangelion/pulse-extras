#ifndef PET_THUMBNAIL_H
#define PET_THUMBNAIL_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

/* The SDK caps each UTF-8 string at 4096 bytes. Encode one idle-frame
 * thumbnail as a bounded indexed PNG, preserving transparency. No arbitrary
 * source bytes, paths or metadata leave the isolated verified helper. */
#define PET_THUMB_WIDTH 48u
#define PET_THUMB_HEIGHT 52u
#define PET_THUMB_RAW ((PET_THUMB_WIDTH + 1u) * PET_THUMB_HEIGHT)

static void pet_thumb_be32(uint8_t *p, uint32_t n) {
    p[0]=(uint8_t)(n>>24); p[1]=(uint8_t)(n>>16);
    p[2]=(uint8_t)(n>>8); p[3]=(uint8_t)n;
}
static uint32_t pet_thumb_crc(const uint8_t *p, size_t n) {
    uint32_t crc=UINT32_MAX;
    for(size_t i=0;i<n;++i){
        crc^=p[i];
        for(unsigned b=0;b<8;++b) crc=(crc>>1)^((crc&1u)?0xedb88320u:0u);
    }
    return ~crc;
}
static size_t pet_thumb_chunk(uint8_t *out,const char name[4],const uint8_t *data,size_t n) {
    pet_thumb_be32(out,(uint32_t)n);
    memcpy(out+4,name,4);
    if(n) memcpy(out+8,data,n);
    pet_thumb_be32(out+8+n,pet_thumb_crc(out+4,n+4));
    return n+12;
}

static int pet_thumb_emit(const uint8_t *atlas,size_t bytes,unsigned atlas_width,unsigned x,unsigned y) {
    if(!atlas||atlas_width!=1536u||bytes%((size_t)atlas_width*4u)!=0||
       x>atlas_width-192u||bytes/((size_t)atlas_width*4u)<208u||
       y>bytes/((size_t)atlas_width*4u)-208u) return 0;
    uint8_t raw[PET_THUMB_RAW];
    int visible=0;
    for(unsigned row=0;row<PET_THUMB_HEIGHT;++row){
        raw[row*(PET_THUMB_WIDTH+1u)]=0;
        for(unsigned col=0;col<PET_THUMB_WIDTH;++col){
            unsigned a=0,r=0,g=0,b=0;
            for(unsigned dy=0;dy<4;++dy) for(unsigned dx=0;dx<4;++dx){
                const uint8_t *p=atlas+((size_t)(y+row*4u+dy)*atlas_width+x+col*4u+dx)*4u;
                a+=p[3]; r+=p[0]*p[3]; g+=p[1]*p[3]; b+=p[2]*p[3];
            }
            unsigned index=0;
            if(a>=16u*64u){
                unsigned qr=(r/a+42u)/85u, qg=(g/a+42u)/85u, qb=(b/a+42u)/85u;
                index=1u+qr*16u+qg*4u+qb;
                visible=1;
            }
            raw[row*(PET_THUMB_WIDTH+1u)+col+1u]=(uint8_t)index;
        }
    }
    if(!visible) return 0;
    uint8_t palette[65u*3u]={0};
    for(unsigned i=0;i<64;++i){
        palette[(i+1)*3]=(uint8_t)((i/16u)*85u);
        palette[(i+1)*3+1]=(uint8_t)(((i/4u)%4u)*85u);
        palette[(i+1)*3+2]=(uint8_t)((i%4u)*85u);
    }
    uint8_t z[PET_THUMB_RAW+11u];
    z[0]=0x78; z[1]=1; z[2]=1;
    const unsigned len=PET_THUMB_RAW, inv=len^0xffffu;
    z[3]=(uint8_t)len; z[4]=(uint8_t)(len>>8);
    z[5]=(uint8_t)inv; z[6]=(uint8_t)(inv>>8);
    memcpy(z+7,raw,len);
    uint32_t s1=1,s2=0;
    for(unsigned i=0;i<len;++i){s1=(s1+raw[i])%65521u; s2=(s2+s1)%65521u;}
    pet_thumb_be32(z+7+len,(s2<<16)|s1);
    uint8_t png[3000],ihdr[13]={0},alpha=0;
    static const uint8_t signature[8]={137,80,78,71,13,10,26,10};
    memcpy(png,signature,8);size_t n=8;
    pet_thumb_be32(ihdr,PET_THUMB_WIDTH);pet_thumb_be32(ihdr+4,PET_THUMB_HEIGHT);
    ihdr[8]=8;ihdr[9]=3;
    n+=pet_thumb_chunk(png+n,"IHDR",ihdr,sizeof(ihdr));
    n+=pet_thumb_chunk(png+n,"PLTE",palette,sizeof(palette));
    n+=pet_thumb_chunk(png+n,"tRNS",&alpha,1);
    n+=pet_thumb_chunk(png+n,"IDAT",z,sizeof(z));
    n+=pet_thumb_chunk(png+n,"IEND",NULL,0);
    if(22u+4u*((n+2u)/3u)>4096u) return 0;
    static const char base64[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    fputs("data:image/png;base64,",stdout);
    for(size_t i=0;i<n;i+=3){
        uint32_t v=(uint32_t)png[i]<<16;
        if(i+1<n)v|=(uint32_t)png[i+1]<<8;
        if(i+2<n)v|=png[i+2];
        putchar(base64[(v>>18)&63]);putchar(base64[(v>>12)&63]);
        putchar(i+1<n?base64[(v>>6)&63]:'=');
        putchar(i+2<n?base64[v&63]:'=');
    }
    return 1;
}
#endif
