/* Locate only the companion executable shipped beside the loaded DLL. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include "../../shared/process/appcontainer_win32.h"

static int locate_worker_path(WCHAR path[1024]) {
    HMODULE module=NULL;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         (LPCWSTR)(uintptr_t)&locate_worker_path,&module))return 0;
    DWORD n=GetModuleFileNameW(module,path,1024);
    if(!n||n>=1024)return 0;
    WCHAR *last=wcsrchr(path,L'\\');
    if(!last||last-path>=990)return 0;
    lstrcpyW(last+1,L"pulse-shelf-lua.exe");
    return 1;
}

int shelf_lua_worker_digest(unsigned char out[32]) {
    if(!out)return 0;
    WCHAR path[1024]={0};
    if(!locate_worker_path(path))return 0;
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(f==INVALID_HANDLE_VALUE)return 0;
    BY_HANDLE_FILE_INFORMATION info;
    int ok=0;
    if(GetFileType(f)==FILE_TYPE_DISK&&GetFileInformationByHandle(f,&info)&&
       !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&
       info.nNumberOfLinks==1&&info.nFileSizeHigh==0&&info.nFileSizeLow>0&&info.nFileSizeLow<=8u*1024u*1024u) {
        BCRYPT_ALG_HANDLE alg=NULL;
        BCRYPT_HASH_HANDLE hash=NULL;
        if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0)==0) {
            if(BCryptCreateHash(alg,&hash,NULL,0,NULL,0,0)==0) {
                unsigned char buf[4096];
                DWORD got=0;
                int read_ok=1;
                while(ReadFile(f,buf,sizeof(buf),&got,NULL)&&got>0) {
                    if(BCryptHashData(hash,buf,got,0)!=0){read_ok=0;break;}
                }
                if(read_ok&&BCryptFinishHash(hash,out,32,0)==0)ok=1;
                BCryptDestroyHash(hash);
            }
            BCryptCloseAlgorithmProvider(alg,0);
        }
    }
    CloseHandle(f);
    return ok;
}

int shelf_lua_run(const unsigned char digest[32],const unsigned char *input,size_t len,
                  unsigned char *output,size_t cap,size_t *out_len,
                  PulseSandboxCancelled cancel,PulseSandboxRpc rpc,void *user) {
    WCHAR path[1024]={0};
    if(!locate_worker_path(path))return PULSE_SANDBOX_ISOLATION;
    return pulse_sandbox_run_rpc(path,digest,input,len,output,cap,out_len,rpc?10000:5000,cancel,rpc,user);
}
