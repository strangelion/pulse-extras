/* Isolated native catalog fixture: no user data, registry, or Pulse host. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
size_t shelf_catalog_scan(const unsigned char *,size_t,unsigned char *,size_t,HANDLE *);
int shelf_catalog_dirty(HANDLE);
void shelf_catalog_close(HANDLE);
#define CAP (1u+24u*4097u)
#define CHECK(x) do {if(!(x)){fprintf(stderr,"catalog fixture FAIL line %d\n",__LINE__);goto done;}}while(0)
int main(void) {
    WCHAR temp[MAX_PATH]={0},dir[MAX_PATH]={0},file[MAX_PATH+80]={0};
    unsigned char path[2048],*out=NULL;
    HANDLE watch=NULL,writer=INVALID_HANDLE_VALUE;
    int result=1,dir_created=0,file_created=0;
    DWORD temp_len=GetTempPathW(MAX_PATH,temp);
    CHECK(temp_len>0&&temp_len<MAX_PATH);
    CHECK(GetTempFileNameW(temp,L"psa",0,dir));
    CHECK(DeleteFileW(dir));
    CHECK(CreateDirectoryW(dir,NULL));
    dir_created=1;
    int path_len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,dir,-1,(char *)path,sizeof(path),NULL,NULL);
    CHECK(path_len>1);
    out=HeapAlloc(GetProcessHeap(),0,CAP);
    CHECK(out!=NULL);
    CHECK(shelf_catalog_scan(path,(size_t)path_len-1,out,CAP,&watch)==1&&out[0]==1);
    CHECK(watch!=NULL);
    CHECK(swprintf(file,MAX_PATH+80,L"%ls\\sample.shelf-action",dir)>0);
    writer=CreateFileW(file,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    CHECK(writer!=INVALID_HANDLE_VALUE);
    file_created=1;
    const char body[]="PULSE-SHELF-CUSTOM/1\nuser.sample\n1\nSample\nDescription\nTray\ncopy\ncopy\npath\nclipboard_write\n";
    DWORD wrote=0;
    CHECK(WriteFile(writer,body,(DWORD)(sizeof(body)-1),&wrote,NULL)&&wrote==sizeof(body)-1);
    CloseHandle(writer);writer=INVALID_HANDLE_VALUE;
    CHECK(WaitForSingleObject(watch,3000)==WAIT_OBJECT_0&&shelf_catalog_dirty(watch));
    shelf_catalog_close(watch);watch=NULL;
    CHECK(shelf_catalog_scan(path,(size_t)path_len-1,out,CAP,&watch)==sizeof(body)+1&&memcmp(out+1,body,sizeof(body))==0);
    shelf_catalog_close(watch);watch=NULL;
    writer=CreateFileW(file,GENERIC_WRITE,0,NULL,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    CHECK(writer!=INVALID_HANDLE_VALUE);
    unsigned char too_big[4097]={0};
    CHECK(WriteFile(writer,too_big,sizeof(too_big),&wrote,NULL)&&wrote==sizeof(too_big));
    CloseHandle(writer);writer=INVALID_HANDLE_VALUE;
    CHECK(shelf_catalog_scan(path,(size_t)path_len-1,out,CAP,&watch)==0);
    shelf_catalog_close(watch);watch=NULL;
    CHECK(DeleteFileW(file));file_created=0;
    CHECK(shelf_catalog_scan(path,(size_t)path_len-1,out,CAP,&watch)==1);
    CHECK(shelf_catalog_scan(path,(size_t)path_len-1,out,CAP-1,NULL)==0);
    result=0;
done:
    if(writer!=INVALID_HANDLE_VALUE)CloseHandle(writer);
    shelf_catalog_close(watch);
    if(out)HeapFree(GetProcessHeap(),0,out);
    if(file_created)DeleteFileW(file);
    if(dir_created)RemoveDirectoryW(dir);
    if(!result)puts("catalog fixture: bounded scan, watcher, oversized reject and deletion passed");
    return result;
}
