#include <assert.h>
#include <stdio.h>
#include "../../extensions/smart-shelf/runtime_vfs_state.h"
int main(void){
    ShelfVfsState s; shelf_vfs_init(&s,42);
    assert(s.revision==1&&shelf_vfs_file_valid(&s.current));
    uint32_t value=0;
    assert(shelf_vfs_scalar((const unsigned char *)"4294967295\r\n",12,&value)&&value==UINT32_MAX);
    assert(!shelf_vfs_scalar((const unsigned char *)"4294967296",10,&value));
    assert(!shelf_vfs_scalar((const unsigned char *)"01",2,&value));
    assert(!shelf_vfs_scalar((const unsigned char *)"1\n2",3,&value));
    assert(!shelf_vfs_name((const unsigned char *)"../value.txt",12));
    assert(!shelf_vfs_name((const unsigned char *)"value-.txt",10));
    ShelfVfsFile next={0};next.present=1;next.value=7;memcpy(next.name,"value-new.txt",13);
    assert(shelf_vfs_commit(&s,1,&next,0)&&s.revision==2&&s.has_undo&&s.current.value==7);
    assert(!shelf_vfs_commit(&s,1,&next,0)); /* lost update */
    ShelfVfsFile undo=s.undo;
    assert(shelf_vfs_commit(&s,2,&undo,1)&&s.current.value==42&&!s.has_undo);
    assert(!shelf_vfs_commit(&s,3,&undo,1)); /* undo consumed */
    ShelfVfsFile empty={0};
    assert(shelf_vfs_commit(&s,3,&empty,0)&&!s.current.present);
    next.name[31]=1;assert(!shelf_vfs_commit(&s,4,&next,0));
    assert(s.revision==4&&!s.current.present);
    s.revision=UINT64_MAX;assert(!shelf_vfs_commit(&s,UINT64_MAX,&empty,0));
    /* Deterministic stress: a stale transaction never changes the live state,
     * every successful write is reversible once, and malformed bytes are
     * rejected without changing the current file. */
    shelf_vfs_init(&s,0);
    uint32_t rng=0x12345678u;
    for(unsigned i=0;i<10000;i++){
        rng=rng*1664525u+1013904223u;
        ShelfVfsFile original=s.current,newer=s.current;
        newer.value=rng;uint64_t version=s.revision;
        assert(shelf_vfs_commit(&s,version,&newer,0));
        assert(!shelf_vfs_commit(&s,version,&original,0));
        assert(s.current.value==rng&&s.revision==version+1);
        if(i%3==0){
            assert(shelf_vfs_commit(&s,s.revision,&original,1));
            assert(s.current.value==original.value&&!s.has_undo);
        }
        unsigned char malformed[13];memset(malformed,'9',sizeof(malformed));
        malformed[rng%sizeof(malformed)]=0;
        assert(!shelf_vfs_scalar(malformed,sizeof(malformed),&value));
        assert(shelf_vfs_file_valid(&s.current));
    }
    puts("writable VFS canonical scalar, CAS, undo, fault and stress checks passed");return 0;
}
