/* Read a single, explicitly picker-granted ordinary local file. The isolated
 * Lua process receives only bounded scalar values from the copied snapshot. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "runtime_file_policy.h"
#define BAD_ATTR (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|0x00040000u|0x00400000u)
static int verify_path(HANDLE h,const WCHAR *expected) {
    WCHAR resolved[512];
    DWORD n=GetFinalPathNameByHandleW(h,resolved,512,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    return n>0&&n<512&&CompareStringOrdinal(resolved,(int)n,expected,(int)wcslen(expected),TRUE)==CSTR_EQUAL;
}
int shelf_runtime_file_read(const unsigned char *path,size_t path_len,unsigned char *out,size_t cap,size_t *out_len) {
    if(!out_len)return 0;
    *out_len=0;
    if(!path||!path_len||path_len>4u*SHELF_FILE_PATH_MAX||!out||cap!=SHELF_FILE_MAX||memchr(path,0,path_len))return 0;
    WCHAR name[SHELF_FILE_PATH_MAX+5]={L'\\',L'\\',L'?',L'\\'};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)path_len,name+4,SHELF_FILE_PATH_MAX);
    if(n<=0||!shelf_file_path_valid(name+4,(size_t)n))return 0;
    name[n+4]=0;
    WCHAR drive[]={name[4],L':',L'\\',0};
    if(GetDriveTypeW(drive)!=DRIVE_FIXED)return 0;
    HANDLE parents[SHELF_FILE_COMPONENTS];size_t count=0;
    HANDLE file=INVALID_HANDLE_VALUE;int ok=0;
    BY_HANDLE_FILE_INFORMATION info,after;
    /* Keep all opened ancestors locked against delete/rename and new write
     * handles until file verification/read is complete. Do not follow reparse
     * points. Reject path normalization to a different object name. */
    for(int i=7;i<n+4;i++) {
        if(name[i]!=L'\\')continue;
        if(count>=SHELF_FILE_COMPONENTS)goto done;
        name[i]=0;
        HANDLE dir=CreateFileW(name,FILE_READ_ATTRIBUTES,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
        if(dir==INVALID_HANDLE_VALUE){name[i]=L'\\';goto done;}
        parents[count++]=dir;
        int valid=GetFileType(dir)==FILE_TYPE_DISK&&GetFileInformationByHandle(dir,&info)&&
            (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&BAD_ATTR)&&verify_path(dir,name);
        name[i]=L'\\';
        if(!valid)goto done;
    }
    file=CreateFileW(name,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                     FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(file==INVALID_HANDLE_VALUE||GetFileType(file)!=FILE_TYPE_DISK||!GetFileInformationByHandle(file,&info)||
       (info.dwFileAttributes&(BAD_ATTR|FILE_ATTRIBUTE_DIRECTORY))||info.nNumberOfLinks!=1||
       info.nFileSizeHigh||info.nFileSizeLow>cap||!verify_path(file,name))goto done;
    DWORD got=0;
    if(info.nFileSizeLow&&(!ReadFile(file,out,info.nFileSizeLow,&got,NULL)||got!=info.nFileSizeLow))goto done;
    if(!GetFileInformationByHandle(file,&after)||after.nFileSizeHigh||after.nFileSizeLow!=info.nFileSizeLow||
       after.nFileIndexHigh!=info.nFileIndexHigh||after.nFileIndexLow!=info.nFileIndexLow||
       after.dwVolumeSerialNumber!=info.dwVolumeSerialNumber||after.nNumberOfLinks!=1||
       (after.dwFileAttributes&(BAD_ATTR|FILE_ATTRIBUTE_DIRECTORY))||CompareFileTime(&after.ftLastWriteTime,&info.ftLastWriteTime))goto done;
    *out_len=got;ok=1;
done:
    if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);
    while(count)CloseHandle(parents[--count]);
    if(!ok)SecureZeroMemory(out,cap);
    return ok;
}
