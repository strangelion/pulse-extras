#ifndef PULSE_SHELF_RUNTIME_PERSIST_WIN32_H
#define PULSE_SHELF_RUNTIME_PERSIST_WIN32_H
#include <sddl.h>
#include "runtime_store.h"
#define STORE_VALUE L"RuntimeStorageV1"
#ifndef SHELF_OWNER_PREFIX
#define SHELF_OWNER_PREFIX L"Global\\PulseExtras.SmartShelf.CatalogOwnerV1."
#endif
/* Lifetime lease, not a thread-owned mutex. It survives reentrant owner
 * callbacks and vanishes when the last handle/process exits. A second
 * instance must not read stale grants or prune this owner's store. */
HANDLE shelf_catalog_owner_acquire(void) {
    HANDLE token=NULL,lease=NULL;LPWSTR sid=NULL;
    union {TOKEN_USER user;unsigned char bytes[512];} info;DWORD needed=0;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return NULL;
    if(GetTokenInformation(token,TokenUser,&info,sizeof(info),&needed)&&ConvertSidToStringSidW(info.user.User.Sid,&sid)){
        WCHAR name[256]=SHELF_OWNER_PREFIX;
        if(wcslen(name)+wcslen(sid)<sizeof(name)/sizeof(name[0])){
            lstrcatW(name,sid);
            lease=CreateEventW(NULL,TRUE,FALSE,name);
            DWORD error=GetLastError();
            if(lease&&error==ERROR_ALREADY_EXISTS){CloseHandle(lease);lease=NULL;}
        }
        LocalFree(sid);
    }
    CloseHandle(token);return lease;
}
void shelf_catalog_owner_release(HANDLE lease){if(lease)CloseHandle(lease);}
/* Serialize read-modify-write across processes and sessions of this user.
 * Never wait on the owner thread. Corrupt data is refused, not overwritten. */
static HANDLE runtime_store_mutex(void) {
    HANDLE token=NULL,mutex=NULL;LPWSTR sid=NULL;
    union { TOKEN_USER user; unsigned char bytes[512]; } info;
    DWORD needed=0;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return NULL;
    if(GetTokenInformation(token,TokenUser,&info,sizeof(info),&needed)&&ConvertSidToStringSidW(info.user.User.Sid,&sid)) {
        WCHAR name[256]=L"Global\\PulseExtras.SmartShelf.RuntimeStoreV1.";
        if(wcslen(name)+wcslen(sid)<sizeof(name)/sizeof(name[0])) {
            lstrcatW(name,sid);mutex=CreateMutexW(NULL,FALSE,name);
        }
        LocalFree(sid);
    }
    CloseHandle(token);
    if(mutex){DWORD result=WaitForSingleObject(mutex,0);if(result!=WAIT_OBJECT_0&&result!=WAIT_ABANDONED){CloseHandle(mutex);mutex=NULL;}}
    return mutex;
}
/* op 0 read, 1 compare-and-set, 2 remove, 3 prune. No path or key is supplied
 * by Lua. Only the owner broker calls this with validated grants. */
int shelf_runtime_store(unsigned op,const unsigned char *digests,size_t count,uint64_t *version,uint32_t *present,uint32_t *values) {
    if(op>3||count>STORE_MAX||(count&&!digests)||(op!=3&&count!=1)||(op<2&&(!version||!present||!values)))return 0;
    HANDLE mutex=runtime_store_mutex();if(!mutex)return 0;
    ShelfStore store={0};unsigned char bytes[STORE_BYTES];DWORD n=sizeof(bytes);
    LSTATUS status=RegGetValueW(HKEY_CURRENT_USER,PREF_KEY,STORE_VALUE,RRF_RT_REG_BINARY|RRF_ZEROONFAILURE,NULL,bytes,&n);
    int ok=0,changed=0;
    if(status==ERROR_SUCCESS){if(!store_decode(&store,bytes,n))goto done;}
    else if(status!=ERROR_FILE_NOT_FOUND&&status!=ERROR_PATH_NOT_FOUND)goto done;
    if(op==0){store_get(&store,digests,version,present,values);ok=1;goto done;}
    if(op==1){if(!store_set(&store,digests,*version,*present,values))goto done;changed=1;}
    else if(op==2)changed=store_remove(&store,digests);
    else changed=store_prune(&store,digests,count);
    if(changed<0)goto done;
    if(!changed){ok=1;goto done;}
    n=(DWORD)store_encode(&store,bytes);HKEY key=NULL;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,PREF_KEY,0,NULL,REG_OPTION_NON_VOLATILE,KEY_SET_VALUE,NULL,&key,NULL)==ERROR_SUCCESS){
        ok=RegSetValueExW(key,STORE_VALUE,0,REG_BINARY,bytes,n)==ERROR_SUCCESS;RegCloseKey(key);
    }
 done:
    SecureZeroMemory(bytes,sizeof(bytes));SecureZeroMemory(&store,sizeof(store));
    ReleaseMutex(mutex);CloseHandle(mutex);return ok;
}
#endif
