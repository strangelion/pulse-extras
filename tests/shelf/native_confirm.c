#include "../../extensions/smart-shelf/native_confirm.h"
#include <stdio.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL line %d\n",__LINE__);return 1;}}while(0)
int main(void){
    ShelfConfirm s;
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick(&s,1,120,0,0,4,1,1,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,1,130,0,0,4,1,0,24,300)==SHELF_CONFIRM_CANCEL);
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick(&s,1,120,15,0,4,1,1,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,1,130,15,0,4,1,0,24,300)==4);
    CHECK(shelf_confirm_tick(&s,1,140,15,0,4,1,0,24,300)==SHELF_CONFIRM_WAIT);
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick(&s,2,110,8,0,1,1,0,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,2,400,8,0,2,1,0,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,2,699,8,0,2,1,0,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,2,700,8,0,2,1,0,24,300)==2);
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick(&s,3,110,50,0,1,0,0,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,3,120,10,0,2,1,0,24,300)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick(&s,3,130,24,0,2,1,0,24,300)==2);
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick(&s,2,30100,30,0,1,1,0,24,300)==SHELF_CONFIRM_CANCEL);
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick(&s,1,110,15,0,32,1,0,24,300)==SHELF_CONFIRM_CANCEL);
    /* Ring-aware gesture mode: fast outward flick through inner ring reaches outer ring */
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick_ring(&s,3,130,45,0,1,1,0,24,300,110)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick_ring(&s,3,170,95,0,16,1,0,24,300,55)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick_ring(&s,3,230,105,0,16,1,0,24,300,55)==16);
    /* Settling on inner ring still commits inner slot after settle_ms */
    shelf_confirm_start(&s,100,0,0);
    CHECK(shelf_confirm_tick_ring(&s,3,120,45,0,2,1,0,24,300,110)==SHELF_CONFIRM_WAIT);
    CHECK(shelf_confirm_tick_ring(&s,3,235,48,0,2,1,0,24,300,110)==2);
    return 0;
}
