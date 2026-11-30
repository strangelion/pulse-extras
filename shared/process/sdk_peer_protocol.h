#ifndef PULSE_SDK_PEER_PROTOCOL_H
#define PULSE_SDK_PEER_PROTOCOL_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* PulseExtras peer protocol 1, one negotiated scalar message per connection.
 * Transport must authenticate the expected peer before parsing; the Windows
 * broker accepts ONLY clients/servers in the same native host process. */
#define PULSE_PEER_BYTES 20u
#define PULSE_PEER_VERSION 1u
#define PULSE_PEER_CAP_SCALAR 1u
#define PULSE_PEER_HELLO 1u
#define PULSE_PEER_NEGOTIATED 2u
#define PULSE_PEER_VALUE 3u
#define PULSE_PEER_RESULT 4u
#define PULSE_PEER_ACCEPTED 1u
#define PULSE_PEER_FULL 2u
/* V2 is a separately negotiated read-only scalar query, never a V1 command. */
#define PULSE_PEER_QUERY_VERSION 2u
#define PULSE_PEER_CAP_QUERY 2u
#define PULSE_PEER_QUERY 5u
#define PULSE_PEER_ANSWER 6u
#define PULSE_PEER_QUERY_COUNT 8u
#define PULSE_PEER_QUEUE 8u
#define PULSE_PEER_CHANNEL_MAX 32u
static inline int pulse_peer_channel(const unsigned char *s,size_t n) {
    if(!s||!n||n>PULSE_PEER_CHANNEL_MAX||s[0]<'a'||s[0]>'z')return 0;
    for(size_t i=1;i<n;i++)if(!((s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='_'))return 0;
    return 1;
}
static inline void pulse_peer_u32(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(8*i));}
static inline uint32_t pulse_peer_get(const unsigned char *p){uint32_t v=0;for(unsigned i=0;i<4;i++)v|=(uint32_t)p[i]<<(8*i);return v;}
static inline void pulse_peer_frame(unsigned char out[PULSE_PEER_BYTES],uint32_t type,uint32_t value) {
    memcpy(out,"PSP1",4);pulse_peer_u32(out+4,PULSE_PEER_VERSION);pulse_peer_u32(out+8,type);
    pulse_peer_u32(out+12,PULSE_PEER_CAP_SCALAR);pulse_peer_u32(out+16,value);
}
static inline int pulse_peer_parse(const unsigned char *p,size_t n,uint32_t type,uint32_t *value) {
    if(!p||!value||n!=PULSE_PEER_BYTES||memcmp(p,"PSP1",4)||pulse_peer_get(p+4)!=PULSE_PEER_VERSION||
       pulse_peer_get(p+8)!=type||pulse_peer_get(p+12)!=PULSE_PEER_CAP_SCALAR)return 0;
    *value=pulse_peer_get(p+16);
    if((type==PULSE_PEER_HELLO||type==PULSE_PEER_NEGOTIATED)&&*value!=0)return 0;
    if(type==PULSE_PEER_RESULT&&*value!=PULSE_PEER_ACCEPTED&&*value!=PULSE_PEER_FULL)return 0;
    return type>=PULSE_PEER_HELLO&&type<=PULSE_PEER_RESULT;
}
static inline void pulse_peer_query_frame(unsigned char out[PULSE_PEER_BYTES],uint32_t type,uint32_t value) {
    pulse_peer_frame(out,type,value);pulse_peer_u32(out+4,PULSE_PEER_QUERY_VERSION);pulse_peer_u32(out+12,PULSE_PEER_CAP_QUERY);
}
static inline int pulse_peer_query_parse(const unsigned char *p,size_t n,uint32_t type,uint32_t *value) {
    if(!p||!value||n!=PULSE_PEER_BYTES||memcmp(p,"PSP1",4)||pulse_peer_get(p+4)!=PULSE_PEER_QUERY_VERSION||
       pulse_peer_get(p+8)!=type||pulse_peer_get(p+12)!=PULSE_PEER_CAP_QUERY)return 0;
    *value=pulse_peer_get(p+16);
    if(type==PULSE_PEER_HELLO||type==PULSE_PEER_NEGOTIATED)return *value==0;
    if(type==PULSE_PEER_QUERY)return *value<PULSE_PEER_QUERY_COUNT;
    return type==PULSE_PEER_ANSWER;
}
typedef struct {uint32_t values[PULSE_PEER_QUEUE];unsigned head,len;} PulsePeerQueue;
static inline int pulse_peer_push(PulsePeerQueue *q,uint32_t value){
    if(q->len>=PULSE_PEER_QUEUE)return 0;
    q->values[(q->head+q->len)%PULSE_PEER_QUEUE]=value;q->len++;return 1;
}
static inline int pulse_peer_peek(const PulsePeerQueue *q,unsigned i,uint32_t *value){
    if(i>=q->len)return 0;
    *value=q->values[(q->head+i)%PULSE_PEER_QUEUE];return 1;
}
static inline int pulse_peer_consume(PulsePeerQueue *q,unsigned n){
    if(n>q->len)return 0;
    for(unsigned i=0;i<n;i++)q->values[(q->head+i)%PULSE_PEER_QUEUE]=0;
    q->head=(q->head+n)%PULSE_PEER_QUEUE;q->len-=n;return 1;
}
#endif
