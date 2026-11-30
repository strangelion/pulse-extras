#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "../../extensions/smart-shelf/runtime_vfs_state.h"
uint64_t shelf_vfs_writable_reserve(uint32_t,int);
int shelf_vfs_readonly_value(uint64_t,uint32_t *);
int shelf_vfs_writable_activate(uint64_t);
void shelf_vfs_writable_drop(uint64_t);
int shelf_vfs_writable_load(uint64_t,ShelfVfsState *);
int shelf_vfs_writable_commit(uint64_t,uint64_t,const ShelfVfsFile *,int);
int shelf_vfs_read_scalar(const unsigned char *,size_t,uint32_t *);
int shelf_runtime_vfs_materialize(const unsigned char *,size_t,const unsigned char *,size_t,uint32_t (*)(void *),void *);
int shelf_runtime_vfs_materialize_diagnostic(const unsigned char *,size_t,const unsigned char *,size_t,uint32_t (*)(void *),void *,const char **);
int shelf_runtime_vfs_extract_items(const unsigned char *,size_t,uint32_t,uint32_t,uint32_t (*)(void *),void *);
static uint32_t cancelled(void *p){return *(uint32_t *)p;}
static int registry_fixture(void) {
    uint64_t id[4]={0},replacement=0;ShelfVfsState state;int ok=0;
    for(size_t i=0;i<4;i++){id[i]=shelf_vfs_writable_reserve((uint32_t)i,1);if(!id[i])goto done;}
    if(shelf_vfs_writable_reserve(0,1)||shelf_vfs_writable_load(id[0],&state))goto done;
    if(!shelf_vfs_writable_activate(id[0])||!shelf_vfs_writable_load(id[0],&state)||state.current.value!=0)goto done;
    ShelfVfsFile next=state.current;next.value=42;
    if(!shelf_vfs_writable_commit(id[0],state.revision,&next,0)||shelf_vfs_writable_commit(id[0],state.revision,&next,0))goto done;
    if(!shelf_vfs_writable_load(id[0],&state)||state.current.value!=42||!state.has_undo)goto done;
    if(!shelf_vfs_writable_commit(id[0],state.revision,&state.undo,1))goto done;
    shelf_vfs_writable_drop(id[0]);
    replacement=shelf_vfs_writable_reserve(99,0);
    if(!replacement||replacement<=id[0]||!shelf_vfs_writable_activate(replacement))goto done;
    if(shelf_vfs_writable_load(id[0],&state)||shelf_vfs_writable_commit(id[0],1,&next,0))goto done;
    uint32_t scalar=0;
    if(!shelf_vfs_readonly_value(replacement,&scalar)||scalar!=99||shelf_vfs_writable_load(replacement,&state)||shelf_vfs_writable_commit(replacement,1,&next,0))goto done;
    shelf_vfs_writable_drop(replacement);
    if(shelf_vfs_readonly_value(replacement,&scalar))goto done;
    ok=1;
done:
    for(size_t i=0;i<4;i++)shelf_vfs_writable_drop(id[i]);
    shelf_vfs_writable_drop(replacement);
    return ok;
}
int main(void) {
    if(!registry_fixture()){fputs("writable VFS registry fixture failed\n",stderr);return 19;}
    WCHAR dir[MAX_PATH],file[MAX_PATH];unsigned char utf8[4*MAX_PATH],data[16];
    DWORD n=GetTempPathW(MAX_PATH,dir);
    if(!n||n>=MAX_PATH||!GetTempFileNameW(dir,L"svf",0,file))return 1;
    if(!DeleteFileW(file))return 2;
    int len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,file,-1,(char *)utf8,sizeof(utf8),NULL,NULL);
    if(len<=1)return 3;
    const unsigned char payload[]="42\n",other[]="99\n";uint32_t stop=0;int result=0;
    const char *stage="unknown";
    if(!shelf_runtime_vfs_materialize_diagnostic(utf8,(size_t)len-1,payload,3,cancelled,&stop,&stage)){
        fprintf(stderr,"VFS materialize failed: stage=%s win32=%lu\n",stage,(unsigned long)GetLastError());result=4;goto done;
    }
    uint32_t scalar=0;
    if(!shelf_vfs_read_scalar(utf8,(size_t)len-1,&scalar)||scalar!=42){result=20;goto done;}
    if(shelf_runtime_vfs_materialize(utf8,(size_t)len-1,other,3,cancelled,&stop)){result=5;goto done;}
    HANDLE h=CreateFileW(file,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    if(h==INVALID_HANDLE_VALUE){result=6;goto done;}
    DWORD got=0;
    if(!ReadFile(h,data,sizeof(data),&got,NULL)||got!=3||memcmp(data,payload,3))result=7;
    CloseHandle(h);
    if(result)goto done;
    if(!DeleteFileW(file)){result=8;goto done;}
    stop=1;
    if(shelf_runtime_vfs_materialize(utf8,(size_t)len-1,payload,3,cancelled,&stop)||GetFileAttributesW(file)!=INVALID_FILE_ATTRIBUTES){result=9;goto done;}
    if(!CreateDirectoryW(file,NULL)){result=10;goto done;}
    stop=0;
    if(!shelf_runtime_vfs_extract_items(utf8,(size_t)len-1,42,3,cancelled,&stop))result=11;
    WCHAR child[MAX_PATH],leaf[MAX_PATH];
    int child_len=swprintf(child,MAX_PATH,L"%ls\\value-42",file);
    int leaf_len=swprintf(leaf,MAX_PATH,L"%ls\\value.txt",file);
    if(child_len<=0||child_len>=MAX_PATH||leaf_len<=0||leaf_len>=MAX_PATH){result=12;goto done;}
    if(!result) {
        DWORD attr=GetFileAttributesW(child);
        if(attr==INVALID_FILE_ATTRIBUTES||!(attr&FILE_ATTRIBUTE_DIRECTORY))result=13;
        h=CreateFileW(leaf,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
        got=0;
        if(h==INVALID_HANDLE_VALUE)result=14;
        else {if(!ReadFile(h,data,sizeof(data),&got,NULL)||got!=3||memcmp(data,payload,3))result=15;CloseHandle(h);}
        if(shelf_runtime_vfs_extract_items(utf8,(size_t)len-1,42,3,cancelled,&stop))result=16;
        if(shelf_runtime_vfs_extract_items(utf8,(size_t)len-1,99,3,cancelled,&stop))result=17;
        WCHAR rollback[MAX_PATH];int rollback_len=swprintf(rollback,MAX_PATH,L"%ls\\value-99",file);
        if(rollback_len<=0||rollback_len>=MAX_PATH||GetFileAttributesW(rollback)!=INVALID_FILE_ATTRIBUTES)result=18;
    }
    (void)DeleteFileW(leaf);(void)RemoveDirectoryW(child);(void)RemoveDirectoryW(file);
done:
    (void)DeleteFileW(file);
    if(result)fprintf(stderr,"VFS fixture failed: case=%d\n",result);
    else puts("VFS materialization, overwrite refusal and cancellation passed");
    return result;
}
