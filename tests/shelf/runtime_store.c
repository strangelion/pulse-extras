#include <assert.h>
#include <stdio.h>
#include "../../extensions/smart-shelf/runtime_store.h"
int main(void) {
    ShelfStore s={0}, round={0};unsigned char encoded[STORE_BYTES], digest[32]={0};
    uint32_t values[STORE_SLOTS]={0},got[STORE_SLOTS],present;uint64_t version;
    store_get(&s,digest,&version,&present,got);assert(!version&&!present&&!got[15]);
    values[15]=UINT32_MAX;assert(!store_set(&s,digest,0,0,values));
    assert(store_set(&s,digest,0,1u<<15,values));assert(!store_set(&s,digest,0,1u<<15,values));
    store_get(&s,digest,&version,&present,got);assert(version==1&&present==(1u<<15)&&got[15]==UINT32_MAX);
    assert(store_set(&s,digest,version,1u<<15,values));
    for(unsigned i=1;i<STORE_MAX;i++){digest[0]=(unsigned char)i;assert(store_set(&s,digest,s.clock,1u<<15,values));}
    digest[0]=STORE_MAX;assert(!store_set(&s,digest,s.clock,1u<<15,values));
    size_t n=store_encode(&s,encoded);assert(n==STORE_BYTES&&store_decode(&round,encoded,n));
    assert(round.count==STORE_MAX&&round.clock==s.clock);
    assert(!store_decode(&round,encoded,n-1));assert(!store_decode(&round,encoded,n+1));
    memcpy(encoded+STORE_HEADER+STORE_ROW,encoded+STORE_HEADER,32);assert(!store_decode(&round,encoded,n));
    n=store_encode(&s,encoded);encoded[STORE_HEADER+40+3]=0x80;assert(!store_decode(&round,encoded,n));
    n=store_encode(&s,encoded);assert(store_decode(&round,encoded,n));
    digest[0]=0;assert(store_remove(&round,digest)==1);
    store_get(&round,digest,&version,&present,got);assert(!present&&version==round.clock);
    assert(store_remove(&round,digest)==1); /* absent revoke invalidates draft */
    assert(!store_set(&round,digest,version,1u<<15,values));
    uint64_t absent=round.clock;assert(store_set(&round,digest,absent,1u<<15,values));
    assert(store_remove(&round,digest)==1);assert(!store_set(&round,digest,absent,1u<<15,values)); /* ABA */
    assert(store_set(&round,digest,round.clock,1u<<15,values));assert(!store_set(&round,digest,2,1u<<15,values));
    assert(store_prune(&round,digest,1)==1);assert(round.count==1);
    assert(store_prune(&round,digest,1)==1&&round.count==1);
    assert(store_prune(&round,NULL,0));assert(round.count==0&&round.clock>s.clock);
    n=store_encode(&round,encoded);assert(n==STORE_HEADER&&store_decode(&s,encoded,n));
    s.clock=UINT64_MAX;assert(!store_set(&s,digest,s.clock,1u<<15,values));assert(store_remove(&s,digest)==-1&&store_prune(&s,NULL,0)==-1);
    puts("runtime store canonical codec, CAS, quota, deletion and corruption checks passed");return 0;
}
