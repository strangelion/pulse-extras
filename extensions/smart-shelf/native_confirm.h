/* Pure one-shot confirmation policy. No input hook or global polling. */
#ifndef PULSE_SHELF_CONFIRM_H
#define PULSE_SHELF_CONFIRM_H
#include <stdint.h>
#include <stdlib.h>
#define SHELF_CONFIRM_WAIT (-1)
#define SHELF_CONFIRM_CANCEL (-2)
typedef struct {
    uint64_t started,hover_since;
    int32_t origin[2],candidate;
    uint32_t armed,moved,committed;
} ShelfConfirm;
_Static_assert(sizeof(ShelfConfirm)==40,"confirmation ABI");
static inline void shelf_confirm_start(ShelfConfirm *s,uint64_t now,int32_t x,int32_t y){
    *s=(ShelfConfirm){.started=now,.hover_since=now,.origin={x,y},.candidate=-1,.armed=1};
}
static inline int shelf_confirm_tick_ring(ShelfConfirm *s,uint32_t mode,uint64_t now,int32_t x,int32_t y,int slot,int allowed,int held,int distance,uint32_t delay,uint32_t settle_ms){
    if(!s->armed||s->committed)return SHELF_CONFIRM_WAIT;
    if(mode<1||mode>3||now<s->started||now-s->started>=30000u){s->armed=0;return SHELF_CONFIRM_CANCEL;}
    int64_t dx=(int64_t)x-s->origin[0],dy=(int64_t)y-s->origin[1];
    if(llabs(dx)>=4||llabs(dy)>=4)s->moved=1;
    if(!allowed||!s->moved||slot<0||slot>=32)slot=-1;
    if(s->candidate!=slot){s->candidate=slot;s->hover_since=now;}
    if(mode==1&&!held){s->armed=0;return slot>=0?slot:SHELF_CONFIRM_CANCEL;}
    if(slot<0)return SHELF_CONFIRM_WAIT;
    if(mode==2&&delay>=150&&delay<=1000&&now-s->hover_since>=delay){s->armed=0;return slot;}
    if(mode==3&&distance>=1&&(llabs(dx)>=distance||llabs(dy)>=distance||dx*dx+dy*dy>=(int64_t)distance*distance)&&
       now-s->hover_since>=settle_ms){
        s->armed=0;return slot;
    }
    return SHELF_CONFIRM_WAIT;
}
static inline int shelf_confirm_tick(ShelfConfirm *s,uint32_t mode,uint64_t now,int32_t x,int32_t y,int slot,int allowed,int held,int distance,uint32_t delay){
    return shelf_confirm_tick_ring(s,mode,now,x,y,slot,allowed,held,distance,delay,0);
}
#endif
