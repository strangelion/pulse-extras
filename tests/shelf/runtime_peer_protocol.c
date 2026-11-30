#include <assert.h>
#include <stdint.h>
#include "../../shared/process/sdk_peer_protocol.h"
int main(void) {
    unsigned char f[PULSE_PEER_BYTES];uint32_t value=0;
    pulse_peer_frame(f,PULSE_PEER_HELLO,0);assert(pulse_peer_parse(f,sizeof(f),PULSE_PEER_HELLO,&value));
    assert(!pulse_peer_parse(f,sizeof(f)-1,PULSE_PEER_HELLO,&value));
    f[4]=2;assert(!pulse_peer_parse(f,sizeof(f),PULSE_PEER_HELLO,&value));
    pulse_peer_frame(f,PULSE_PEER_HELLO,1);assert(!pulse_peer_parse(f,sizeof(f),PULSE_PEER_HELLO,&value));
    pulse_peer_frame(f,PULSE_PEER_NEGOTIATED,0);f[12]=3;assert(!pulse_peer_parse(f,sizeof(f),PULSE_PEER_NEGOTIATED,&value));
    pulse_peer_frame(f,PULSE_PEER_VALUE,UINT32_MAX);assert(pulse_peer_parse(f,sizeof(f),PULSE_PEER_VALUE,&value)&&value==UINT32_MAX);
    assert(!pulse_peer_parse(f,sizeof(f),PULSE_PEER_HELLO,&value));
    pulse_peer_frame(f,PULSE_PEER_RESULT,3);assert(!pulse_peer_parse(f,sizeof(f),PULSE_PEER_RESULT,&value));
    pulse_peer_frame(f,PULSE_PEER_RESULT,PULSE_PEER_FULL);assert(pulse_peer_parse(f,sizeof(f),PULSE_PEER_RESULT,&value)&&value==PULSE_PEER_FULL);
    pulse_peer_query_frame(f,PULSE_PEER_HELLO,0);assert(pulse_peer_query_parse(f,sizeof(f),PULSE_PEER_HELLO,&value));
    assert(!pulse_peer_parse(f,sizeof(f),PULSE_PEER_HELLO,&value));
    pulse_peer_query_frame(f,PULSE_PEER_QUERY,7);assert(pulse_peer_query_parse(f,sizeof(f),PULSE_PEER_QUERY,&value)&&value==7);
    pulse_peer_query_frame(f,PULSE_PEER_QUERY,8);assert(!pulse_peer_query_parse(f,sizeof(f),PULSE_PEER_QUERY,&value));
    pulse_peer_query_frame(f,PULSE_PEER_ANSWER,UINT32_MAX);assert(pulse_peer_query_parse(f,sizeof(f),PULSE_PEER_ANSWER,&value)&&value==UINT32_MAX);
    f[12]=1;assert(!pulse_peer_query_parse(f,sizeof(f),PULSE_PEER_ANSWER,&value));
    assert(pulse_peer_channel((const unsigned char *)"share_1",7));
    assert(!pulse_peer_channel((const unsigned char *)"../x",4));
    assert(!pulse_peer_channel((const unsigned char *)"A",1));
    PulsePeerQueue q={0};for(unsigned i=0;i<PULSE_PEER_QUEUE;i++)assert(pulse_peer_push(&q,i));
    assert(!pulse_peer_push(&q,9));assert(!pulse_peer_consume(&q,9));
    for(unsigned i=0;i<PULSE_PEER_QUEUE;i++)assert(pulse_peer_peek(&q,i,&value)&&value==i);
    assert(pulse_peer_consume(&q,4));assert(pulse_peer_push(&q,42));assert(pulse_peer_peek(&q,4,&value)&&value==42);
    assert(pulse_peer_consume(&q,5));assert(!pulse_peer_peek(&q,0,&value));
    return 0;
}
