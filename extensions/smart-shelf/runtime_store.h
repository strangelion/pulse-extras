#ifndef PULSE_SHELF_RUNTIME_STORE_H
#define PULSE_SHELF_RUNTIME_STORE_H
/* Fixed-size, canonical, versioned storage. Host only; no Lua file APIs. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define STORE_MAX 24u
#define STORE_SLOTS 16u
#define STORE_HEADER 16u
#define STORE_ROW 108u
#define STORE_BYTES (STORE_HEADER + STORE_MAX * STORE_ROW)
typedef struct { unsigned char digest[32]; uint64_t version; uint32_t present, values[STORE_SLOTS]; } ShelfStoreRow;
typedef struct { uint64_t clock; uint32_t count; ShelfStoreRow rows[STORE_MAX]; } ShelfStore;
static uint32_t store_u32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static uint64_t store_u64(const unsigned char *p) {return (uint64_t)store_u32(p) | (uint64_t)store_u32(p+4)<<32;}
static void store_put32(unsigned char *p,uint32_t v) {for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(8*i));}
static void store_put64(unsigned char *p,uint64_t v) {store_put32(p,(uint32_t)v);store_put32(p+4,(uint32_t)(v>>32));}
static int store_index(const ShelfStore *s,const unsigned char digest[32]) {
    for(uint32_t i=0;i<s->count;i++)if(!memcmp(s->rows[i].digest,digest,32))return (int)i;
    return -1;
}
static int store_valid_values(uint32_t present,const uint32_t values[STORE_SLOTS]) {
    if(present>0xffffu)return 0;
    for(unsigned i=0;i<STORE_SLOTS;i++)if(!(present&(1u<<i))&&values[i])return 0;
    return 1;
}
static int store_decode(ShelfStore *s,const unsigned char *b,size_t n) {
    memset(s,0,sizeof(*s));
    if(n<STORE_HEADER||n>STORE_BYTES||memcmp(b,"SPS1",4))return 0;
    uint32_t count=store_u32(b+4);
    if(count>STORE_MAX||n!=STORE_HEADER+(size_t)count*STORE_ROW)return 0;
    s->clock=store_u64(b+8);
    for(uint32_t i=0;i<count;i++) {
        const unsigned char *p=b+STORE_HEADER+(size_t)i*STORE_ROW;
        ShelfStoreRow *r=&s->rows[i];
        if(store_index(s,p)>=0)return 0;
        memcpy(r->digest,p,32);r->version=store_u64(p+32);r->present=store_u32(p+40);
        for(unsigned j=0;j<STORE_SLOTS;j++)r->values[j]=store_u32(p+44+4*j);
        if(!r->version||r->version>s->clock||!store_valid_values(r->present,r->values))return 0;
        s->count++;
    }
    return 1;
}
static size_t store_encode(const ShelfStore *s,unsigned char b[STORE_BYTES]) {
    memcpy(b,"SPS1",4);store_put32(b+4,s->count);store_put64(b+8,s->clock);
    for(uint32_t i=0;i<s->count;i++) {
        const ShelfStoreRow *r=&s->rows[i];unsigned char *p=b+STORE_HEADER+(size_t)i*STORE_ROW;
        memcpy(p,r->digest,32);store_put64(p+32,r->version);store_put32(p+40,r->present);
        for(unsigned j=0;j<STORE_SLOTS;j++)store_put32(p+44+4*j,r->values[j]);
    }
    return STORE_HEADER+(size_t)s->count*STORE_ROW;
}
static void store_get(const ShelfStore *s,const unsigned char digest[32],uint64_t *version,uint32_t *present,uint32_t values[STORE_SLOTS]) {
    int i=store_index(s,digest);*version=s->clock;*present=0;memset(values,0,STORE_SLOTS*sizeof(*values));
    if(i>=0){const ShelfStoreRow *r=&s->rows[i];*version=r->version;*present=r->present;memcpy(values,r->values,sizeof(r->values));}
}
/* Compare-and-set against the version loaded at invocation. No eviction. */
static int store_set(ShelfStore *s,const unsigned char digest[32],uint64_t expected,uint32_t present,const uint32_t values[STORE_SLOTS]) {
    int i=store_index(s,digest);
    if(!store_valid_values(present,values)||s->clock==UINT64_MAX)return 0;
    if((i<0?s->clock:s->rows[i].version)!=expected)return 0;
    if(i<0){if(s->count==STORE_MAX)return 0;i=(int)s->count++;}
    ShelfStoreRow *r=&s->rows[i];memcpy(r->digest,digest,32);r->version=++s->clock;r->present=present;memcpy(r->values,values,sizeof(r->values));return 1;
}
static void store_remove_index(ShelfStore *s,uint32_t i) {
    if(i+1<s->count)memmove(&s->rows[i],&s->rows[i+1],(s->count-i-1)*sizeof(s->rows[0]));
    memset(&s->rows[--s->count],0,sizeof(s->rows[0]));
}
static int store_remove(ShelfStore *s,const unsigned char digest[32]) {
    /* Even an absent revoke fences previously loaded absent drafts. */
    if(s->clock==UINT64_MAX)return -1;
    int i=store_index(s,digest);if(i>=0)store_remove_index(s,(uint32_t)i);
    s->clock++;return 1;
}
static int store_prune(ShelfStore *s,const unsigned char *digests,size_t count) {
    if(s->clock==UINT64_MAX)return -1;
    for(uint32_t i=0;i<s->count;){int keep=0;
        for(size_t j=0;j<count;j++)if(!memcmp(s->rows[i].digest,digests+j*32,32)){keep=1;break;}
        if(keep)i++;else store_remove_index(s,i);
    }
    /* Fence absent snapshots on every catalog grant reconciliation. */
    s->clock++;return 1;
}
#endif
