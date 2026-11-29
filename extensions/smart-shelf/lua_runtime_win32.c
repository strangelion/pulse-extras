/* Locate only the companion executable shipped beside the loaded DLL. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include "../../shared/process/appcontainer_win32.h"

int shelf_lua_run(const unsigned char digest[32],const unsigned char *input,size_t len,
                  unsigned char *output,size_t cap,size_t *out_len,
                  PulseSandboxCancelled cancel,PulseSandboxRpc rpc,void *user) {
    HMODULE module=NULL;WCHAR path[1024]={0};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         (LPCWSTR)(uintptr_t)&shelf_lua_run,&module))return PULSE_SANDBOX_ISOLATION;
    DWORD n=GetModuleFileNameW(module,path,1024);
    if(!n||n>=1024)return PULSE_SANDBOX_ISOLATION;
    WCHAR *last=wcsrchr(path,L'\\');
    if(!last||last-path>=990)return PULSE_SANDBOX_ISOLATION;
    lstrcpyW(last+1,L"pulse-shelf-lua.exe");
    return pulse_sandbox_run_rpc(path,digest,input,len,output,cap,out_len,rpc?10000:5000,cancel,rpc,user);
}
