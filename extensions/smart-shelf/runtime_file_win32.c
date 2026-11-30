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
    if(!n||n>=512)return 0;
    if(CompareStringOrdinal(resolved,(int)n,expected,(int)wcslen(expected),TRUE)==CSTR_EQUAL)return 1;
    /* The held, non-reparse handle may have been opened using an ordinary
     * DOS short name. Expand its spelling and require exact canonical match.
     * This does not allow junctions, symlinks, network paths or device paths. */
    WCHAR expanded[512];
    DWORD m=GetLongPathNameW(expected,expanded,512);
    if(m&&m<512&&CompareStringOrdinal(resolved,(int)n,expanded,(int)m,TRUE)==CSTR_EQUAL)return 1;
    SetLastError(ERROR_INVALID_NAME);
    return 0;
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

/* The SDK supplies the materialization destination, never Lua. Only a new
 * ordinary file can be created; existing files are not truncated. All
 * parents remain held and the new handle is deleted on failure/cancel. */
typedef uint32_t (*ShelfVfsCancel)(void *);
int shelf_runtime_vfs_materialize_diagnostic(const unsigned char *path,size_t path_len,
    const unsigned char *content,size_t len,ShelfVfsCancel cancel,void *user,const char **failure_stage) {
    const char *stage="argument";
    if(failure_stage)*failure_stage=stage;
    SetLastError(ERROR_INVALID_PARAMETER);
    if(!path||!path_len||path_len>4u*SHELF_FILE_PATH_MAX||memchr(path,0,path_len)||
       !content||len<2||len>11||content[len-1]!='\n'||!cancel||cancel(user))return 0;
    for(size_t i=0;i+1<len;i++)if(content[i]<'0'||content[i]>'9')return 0;
    /* Strip only the canonical DOS prefix, then apply the same strict
     * drive-rooted path policy. UNC/device namespaces still fail. */
    if(path_len>4&&memcmp(path,"\\\\?\\",4)==0){path+=4;path_len-=4;}
    WCHAR name[SHELF_FILE_PATH_MAX+5]={L'\\',L'\\',L'?',L'\\'};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)path_len,name+4,SHELF_FILE_PATH_MAX);
    if(n<=0||!shelf_file_path_valid(name+4,(size_t)n)){SetLastError(ERROR_INVALID_NAME);return 0;}
    name[n+4]=0;
    WCHAR drive[]={name[4],L':',L'\\',0};
    if(GetDriveTypeW(drive)!=DRIVE_FIXED){SetLastError(ERROR_INVALID_DRIVE);return 0;}
    HANDLE parents[SHELF_FILE_COMPONENTS];size_t count=0;
    HANDLE file=INVALID_HANDLE_VALUE;int ok=0;DWORD saved=ERROR_SUCCESS;
    BY_HANDLE_FILE_INFORMATION info;
    for(int i=7;i<n+4;i++) {
        if(name[i]!=L'\\')continue;
        stage="parent_admission";SetLastError(ERROR_CANCELLED);
        if(count>=SHELF_FILE_COMPONENTS||cancel(user))goto done;
        name[i]=0;
        stage="parent_open";SetLastError(ERROR_SUCCESS);
        HANDLE dir=CreateFileW(name,FILE_READ_ATTRIBUTES,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
        if(dir==INVALID_HANDLE_VALUE){name[i]=L'\\';goto done;}
        parents[count++]=dir;
        stage="parent_verify";SetLastError(ERROR_INVALID_NAME);
        int valid=GetFileType(dir)==FILE_TYPE_DISK&&GetFileInformationByHandle(dir,&info)&&
            (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&BAD_ATTR)&&verify_path(dir,name);
        name[i]=L'\\';
        if(!valid)goto done;
    }
    stage="before_create";SetLastError(ERROR_CANCELLED);
    if(cancel(user))goto done;
    stage="create_new";SetLastError(ERROR_SUCCESS);
    file=CreateFileW(name,GENERIC_WRITE|FILE_READ_ATTRIBUTES|DELETE,0,NULL,CREATE_NEW,
                     FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(file==INVALID_HANDLE_VALUE)goto done;
    stage="file_verify";SetLastError(ERROR_INVALID_NAME);
    if(GetFileType(file)!=FILE_TYPE_DISK||!GetFileInformationByHandle(file,&info)||
       (info.dwFileAttributes&(BAD_ATTR|FILE_ATTRIBUTE_DIRECTORY))||info.nNumberOfLinks!=1||!verify_path(file,name))goto done;
    DWORD written=0;
    stage="write";SetLastError(ERROR_CANCELLED);
    if(cancel(user)||!WriteFile(file,content,(DWORD)len,&written,NULL)||written!=(DWORD)len)goto done;
    stage="flush";SetLastError(ERROR_SUCCESS);
    if(!FlushFileBuffers(file))goto done;
    stage="after_write";SetLastError(ERROR_CANCELLED);
    if(cancel(user))goto done;
    ok=1;
done:
    saved=ok?ERROR_SUCCESS:GetLastError();
    if(file!=INVALID_HANDLE_VALUE) {
        if(!ok){FILE_DISPOSITION_INFO disposition={TRUE};if(!SetFileInformationByHandle(file,FileDispositionInfo,&disposition,sizeof(disposition))){stage="cleanup";saved=GetLastError();}}
        CloseHandle(file);
    }
    while(count)CloseHandle(parents[--count]);
    if(failure_stage)*failure_stage=ok?"ok":stage;
    SetLastError(saved);
    return ok;
}
int shelf_runtime_vfs_materialize(const unsigned char *path,size_t path_len,
    const unsigned char *content,size_t len,ShelfVfsCancel cancel,void *user) {
    return shelf_runtime_vfs_materialize_diagnostic(path,path_len,content,len,cancel,user,NULL);
}
