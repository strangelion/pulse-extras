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
int shelf_runtime_vfs_materialize(const unsigned char *,size_t,const unsigned char *,size_t,uint32_t (*)(void *),void *);
int shelf_runtime_vfs_materialize_diagnostic(const unsigned char *,size_t,const unsigned char *,size_t,uint32_t (*)(void *),void *,const char **);
static uint32_t cancelled(void *p){return *(uint32_t *)p;}
int main(void) {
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
    if(shelf_runtime_vfs_materialize(utf8,(size_t)len-1,other,3,cancelled,&stop)){result=5;goto done;}
    HANDLE h=CreateFileW(file,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    if(h==INVALID_HANDLE_VALUE){result=6;goto done;}
    DWORD got=0;
    if(!ReadFile(h,data,sizeof(data),&got,NULL)||got!=3||memcmp(data,payload,3))result=7;
    CloseHandle(h);
    if(result)goto done;
    if(!DeleteFileW(file)){result=8;goto done;}
    stop=1;
    if(shelf_runtime_vfs_materialize(utf8,(size_t)len-1,payload,3,cancelled,&stop)||GetFileAttributesW(file)!=INVALID_FILE_ATTRIBUTES)result=9;
done:
    (void)DeleteFileW(file);
    if(result)fprintf(stderr,"VFS fixture failed: case=%d\n",result);
    else puts("VFS materialization, overwrite refusal and cancellation passed");
    return result;
}
