#ifndef PULSE_SHELF_VFS_STATE_H
#define PULSE_SHELF_VFS_STATE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
/* Flat, bounded, in-memory writable mount. One scalar file; independent of
 * user paths. All changes are staged and CAS-committed as a whole. */
#define SHELF_VFS_NAME 32u
typedef struct {uint32_t present,value;unsigned char name[SHELF_VFS_NAME];} ShelfVfsFile;
typedef struct {uint64_t revision;ShelfVfsFile current,undo;uint32_t has_undo;} ShelfVfsState;
static inline int shelf_vfs_name(const unsigned char *s,size_t n) {
    if(!s||n<9||n>=SHELF_VFS_NAME||memcmp(s,"value",5)||memcmp(s+n-4,".txt",4))return 0;
    if(n==9)return 1;
    if(n<11||s[5]!='-')return 0;
    for(size_t i=6;i<n-4;i++)if(!((s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='_'))return 0;
    return 1;
}
static inline int shelf_vfs_file_valid(const ShelfVfsFile *f) {
    if(f->present>1)return 0;
    if(!f->present) {
        if(f->value)return 0;
        for(size_t i=0;i<SHELF_VFS_NAME;i++)if(f->name[i])return 0;
        return 1;
    }
    size_t n=0;while(n<SHELF_VFS_NAME&&f->name[n])n++;
    if(!shelf_vfs_name(f->name,n))return 0;
    for(size_t i=n;i<SHELF_VFS_NAME;i++)if(f->name[i])return 0;
    return 1;
}
static inline int shelf_vfs_scalar(const unsigned char *s,size_t n,uint32_t *out) {
    if(!s||!out||!n||n>12)return 0;
    if(s[n-1]=='\n'){n--;if(n&&s[n-1]=='\r')n--;}
    if(!n||n>10||(n>1&&s[0]=='0'))return 0;
    uint32_t v=0;
    for(size_t i=0;i<n;i++){
        if(s[i]<'0'||s[i]>'9')return 0;
        uint32_t digit=s[i]-'0';if(v>(UINT32_MAX-digit)/10u)return 0;
        v=v*10u+digit;
    }
    *out=v;return 1;
}
static inline void shelf_vfs_init(ShelfVfsState *s,uint32_t value) {
    memset(s,0,sizeof(*s));s->revision=1;s->current.present=1;s->current.value=value;
    memcpy(s->current.name,"value.txt",9);
}
static inline int shelf_vfs_commit(ShelfVfsState *s,uint64_t expected,const ShelfVfsFile *next,int restore) {
    if(!s||!next||s->revision!=expected||s->revision==UINT64_MAX||!shelf_vfs_file_valid(next))return 0;
    if(restore){
        if(!s->has_undo||memcmp(next,&s->undo,sizeof(*next)))return 0;
        memset(&s->undo,0,sizeof(s->undo));s->has_undo=0;
    }else{
        s->undo=s->current;s->has_undo=1;
    }
    s->current=*next;s->revision++;return 1;
}
#endif
