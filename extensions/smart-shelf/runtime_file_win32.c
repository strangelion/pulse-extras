/* Read a single, explicitly picker-granted ordinary local file. The isolated
 * Lua process receives only bounded scalar values from the copied snapshot. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include "runtime_file_policy.h"
#include "runtime_vfs_state.h"
#define BAD_ATTR (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|0x00040000u|0x00400000u)
/* Retry only transient failures on the already-owned handle. No reopen,
 * path-based removal, recursive deletion or ACL changes. */
static int discard_created(HANDLE object) {
    FILE_DISPOSITION_INFO disposition={TRUE};
    for(unsigned attempt=0;attempt<5;attempt++){
        if(SetFileInformationByHandle(object,FileDispositionInfo,&disposition,sizeof(disposition)))return 1;
        DWORD err=GetLastError();
        if((err!=ERROR_SHARING_VIOLATION&&err!=ERROR_LOCK_VIOLATION&&err!=ERROR_DIR_NOT_EMPTY)||attempt==4){
            OutputDebugStringW(L"Smart Shelf: owned VFS output cleanup failed; host temporary cleanup required.");
            SetLastError(err);return 0;
        }
        Sleep(10);
    }
    return 0;
}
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
        if(!ok&&!discard_created(file)){stage="cleanup";saved=GetLastError();}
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

/* All names are generated from the immutable mount value; the SDK supplies
 * an existing empty output directory. Hold its entire ancestor chain while
 * creating the bounded output. A failed file export removes only the newly
 * created empty directory by its held handle, never a caller-selected path. */
/* Native FILE_CREATE returns the handle of the newly created directory in
 * the same operation, relative to the already verified parent handle.
 * No reopen-by-name interval and no deletion of an existing object. */
typedef NTSTATUS (NTAPI *ShelfNtCreateFile)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,PIO_STATUS_BLOCK,PLARGE_INTEGER,ULONG,ULONG,ULONG,ULONG,PVOID,ULONG);
static HANDLE create_owned_directory(HANDLE parent,const WCHAR *leaf) {
    HMODULE ntdll=GetModuleHandleW(L"ntdll.dll");if(!ntdll)return INVALID_HANDLE_VALUE;
    ShelfNtCreateFile create=(ShelfNtCreateFile)GetProcAddress(ntdll,"NtCreateFile");if(!create)return INVALID_HANDLE_VALUE;
    size_t n=wcslen(leaf);if(!n||n>31)return INVALID_HANDLE_VALUE;
    UNICODE_STRING name;name.Buffer=(PWSTR)leaf;name.Length=(USHORT)(n*sizeof(WCHAR));name.MaximumLength=name.Length;
    OBJECT_ATTRIBUTES attrs;memset(&attrs,0,sizeof(attrs));attrs.Length=sizeof(attrs);
    attrs.RootDirectory=parent;attrs.ObjectName=&name;attrs.Attributes=0x40u; /* OBJ_CASE_INSENSITIVE */
    IO_STATUS_BLOCK io;memset(&io,0,sizeof(io));HANDLE result=NULL;
    NTSTATUS status=create(&result,FILE_READ_ATTRIBUTES|DELETE|SYNCHRONIZE,&attrs,&io,NULL,FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ,2u,0x00200021u,NULL,0); /* FILE_CREATE; directory, synchronous nonalert, open reparse */
    if(status<0||!result)return INVALID_HANDLE_VALUE;
    if(io.Information!=2u){CloseHandle(result);return INVALID_HANDLE_VALUE;} /* FILE_CREATED */
    return result;
}
int shelf_runtime_vfs_extract_items(const unsigned char *path,size_t path_len,
    uint32_t value,uint32_t mask,ShelfVfsCancel cancel,void *user) {
    if(!path||!path_len||path_len>4u*SHELF_FILE_PATH_MAX||memchr(path,0,path_len)||
       !mask||mask>3||!cancel||cancel(user))return 0;
    if(path_len>4&&memcmp(path,"\\\\?\\",4)==0){path+=4;path_len-=4;}
    WCHAR name[SHELF_FILE_PATH_MAX+5]={L'\\',L'\\',L'?',L'\\'};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)path_len,name+4,SHELF_FILE_PATH_MAX);
    if(n<=0||n>220||!shelf_file_path_valid(name+4,(size_t)n))return 0;
    name[n+4]=0;
    WCHAR drive[]={name[4],L':',L'\\',0};
    if(GetDriveTypeW(drive)!=DRIVE_FIXED)return 0;
    HANDLE parents[SHELF_FILE_COMPONENTS+1];size_t count=0;
    HANDLE folder=INVALID_HANDLE_VALUE;int ok=0;BY_HANDLE_FILE_INFORMATION info;
    for(int i=7;i<=n+4;i++) {
        if(i!=n+4&&name[i]!=L'\\')continue;
        if(count>=SHELF_FILE_COMPONENTS+1||cancel(user))goto done;
        WCHAR saved=name[i];name[i]=0;
        HANDLE dir=CreateFileW(name,FILE_READ_ATTRIBUTES,FILE_SHARE_READ,NULL,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
        if(dir==INVALID_HANDLE_VALUE){name[i]=saved;goto done;}
        parents[count++]=dir;
        int valid=GetFileType(dir)==FILE_TYPE_DISK&&GetFileInformationByHandle(dir,&info)&&
            (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&BAD_ATTR)&&verify_path(dir,name);
        name[i]=saved;if(!valid)goto done;
    }
    if(mask&2u) {
        WCHAR child[SHELF_FILE_PATH_MAX+5];
        int used=swprintf(child,sizeof(child)/sizeof(child[0]),L"%ls\\value-%lu",name,(unsigned long)value);
        if(used<=0||used>=(int)(sizeof(child)/sizeof(child[0]))||cancel(user)||!count)goto done;
        const WCHAR *leaf=child+n+5; /* DOS prefix + parent + separator */
        folder=create_owned_directory(parents[count-1],leaf);
        if(folder==INVALID_HANDLE_VALUE)goto done;
        if(GetFileType(folder)!=FILE_TYPE_DISK||!GetFileInformationByHandle(folder,&info)||
           !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&BAD_ATTR)||!verify_path(folder,child)){
            /* The handle was returned by FILE_CREATE: cleanup may safely
             * target that object even if subsequent verification failed. */
            goto done;
        }
    }
    if(cancel(user))goto done;
    if(mask&1u) {
        unsigned char dest[4u*SHELF_FILE_PATH_MAX+16],payload[16];
        if(path_len+10>=sizeof(dest))goto done;
        memcpy(dest,path,path_len);memcpy(dest+path_len,"\\value.txt",10);
        int bytes=snprintf((char *)payload,sizeof(payload),"%lu\n",(unsigned long)value);
        if(bytes<=0||bytes>=(int)sizeof(payload)||!shelf_runtime_vfs_materialize(dest,path_len+10,payload,(size_t)bytes,cancel,user))goto done;
    }
    ok=1;
done:
    if(folder!=INVALID_HANDLE_VALUE) {
        if(!ok&&!discard_created(folder))ok=0;
        CloseHandle(folder);
    }
    while(count)CloseHandle(parents[--count]);
    return ok;
}

/* A DLL-scoped, bounded registry with never-reused mount IDs. Worker
 * callbacks copy state under the lock; no native or host call runs locked.
 * Revocation immediately removes the key, including in-flight CAS writes. */
typedef struct {uint64_t id;int active,writable;ShelfVfsState state;} ShelfWritableMount;
static SRWLOCK writable_lock=SRWLOCK_INIT;
static ShelfWritableMount writable_mounts[4];
static uint64_t writable_next;
static ShelfWritableMount *writable_find(uint64_t id) {
    if(id)for(size_t i=0;i<4;i++)if(writable_mounts[i].id==id)return &writable_mounts[i];
    return NULL;
}
uint64_t shelf_vfs_writable_reserve(uint32_t value,int writable) {
    uint64_t id=0;AcquireSRWLockExclusive(&writable_lock);
    if(writable_next!=UINT64_MAX)for(size_t i=0;i<4;i++)if(!writable_mounts[i].id){
        ShelfWritableMount *m=&writable_mounts[i];id=++writable_next;m->id=id;m->active=0;m->writable=writable!=0;
        shelf_vfs_init(&m->state,value);break;
    }
    ReleaseSRWLockExclusive(&writable_lock);return id;
}
int shelf_vfs_writable_activate(uint64_t id) {
    AcquireSRWLockExclusive(&writable_lock);ShelfWritableMount *m=writable_find(id);
    if(m)m->active=1;int ok=m!=NULL;ReleaseSRWLockExclusive(&writable_lock);return ok;
}
void shelf_vfs_writable_drop(uint64_t id) {
    AcquireSRWLockExclusive(&writable_lock);ShelfWritableMount *m=writable_find(id);
    if(m)SecureZeroMemory(m,sizeof(*m));ReleaseSRWLockExclusive(&writable_lock);
}
int shelf_vfs_writable_load(uint64_t id,ShelfVfsState *out) {
    if(!out)return 0;
    AcquireSRWLockShared(&writable_lock);ShelfWritableMount *m=writable_find(id);
    int ok=m&&m->active&&m->writable;if(ok)*out=m->state;else memset(out,0,sizeof(*out));
    ReleaseSRWLockShared(&writable_lock);return ok;
}
int shelf_vfs_readonly_value(uint64_t id,uint32_t *out) {
    if(!out)return 0;
    AcquireSRWLockShared(&writable_lock);ShelfWritableMount *m=writable_find(id);
    int ok=m&&m->active&&!m->writable;if(ok)*out=m->state.current.value;
    ReleaseSRWLockShared(&writable_lock);return ok;
}
int shelf_vfs_writable_commit(uint64_t id,uint64_t expected,const ShelfVfsFile *next,int restore) {
    AcquireSRWLockExclusive(&writable_lock);ShelfWritableMount *m=writable_find(id);
    int ok=m&&m->active&&m->writable&&shelf_vfs_commit(&m->state,expected,next,restore);
    ReleaseSRWLockExclusive(&writable_lock);return ok;
}
int shelf_vfs_read_scalar(const unsigned char *path,size_t len,uint32_t *out) {
    if(!path||!out)return 0;
    if(len>4&&memcmp(path,"\\\\?\\",4)==0){path+=4;len-=4;}
    unsigned char *buf=HeapAlloc(GetProcessHeap(),0,SHELF_FILE_MAX);
    if(!buf)return 0;
    size_t got=0;int ok=shelf_runtime_file_read(path,len,buf,SHELF_FILE_MAX,&got)&&shelf_vfs_scalar(buf,got,out);
    SecureZeroMemory(buf,SHELF_FILE_MAX);HeapFree(GetProcessHeap(),0,buf);return ok;
}
