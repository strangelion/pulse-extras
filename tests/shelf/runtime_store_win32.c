/* Real registry integration gate. A unique volatile key is never the user store. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include <stdio.h>
#include <string.h>
static WCHAR test_key[128];
#define PREF_KEY test_key
#define SHELF_OWNER_PREFIX L"Global\\PulseShelfFixture.CatalogOwnerV1."
#include "../../extensions/smart-shelf/runtime_persist_win32.h"
#define CHECK(x) do{if(!(x)){fprintf(stderr,"registry runtime store fixture failed at %d\n",__LINE__);goto done;}}while(0)
int main(void) {
    HKEY key=NULL;HANDLE lease=NULL,other=NULL;DWORD disposition=0;int created=0,ok=0;
    CHECK((lease=shelf_catalog_owner_acquire())!=NULL);
    other=shelf_catalog_owner_acquire();CHECK(other==NULL);
    shelf_catalog_owner_release(lease);lease=NULL;
    CHECK((lease=shelf_catalog_owner_acquire())!=NULL);
    int len=swprintf(test_key,sizeof(test_key)/sizeof(test_key[0]),L"Software\\PulseShelfFixture-%lu-%llu",(unsigned long)GetCurrentProcessId(),(unsigned long long)GetTickCount64());
    CHECK(len>0&&len<(int)(sizeof(test_key)/sizeof(test_key[0])));
    CHECK(RegCreateKeyExW(HKEY_CURRENT_USER,test_key,0,NULL,REG_OPTION_VOLATILE,KEY_ALL_ACCESS,NULL,&key,&disposition)==ERROR_SUCCESS);
    CHECK(disposition==REG_CREATED_NEW_KEY);created=1;
    CHECK(shelf_catalog_session_begin()==1);
    CHECK(shelf_catalog_session_begin()==2); /* abandoned dirty session */
    CHECK(shelf_catalog_session_end());
    CHECK(shelf_catalog_session_begin()==1);
    CHECK(shelf_catalog_session_end());
    unsigned char a[32]={1},b[32]={2};uint64_t v=0;uint32_t present=0,values[16]={0};
    CHECK(shelf_runtime_store(0,a,1,&v,&present,values)&&v==0&&present==0);
    present=1u<<15;values[15]=UINT32_MAX;
    CHECK(shelf_runtime_store(1,a,1,&v,&present,values));
    CHECK(!shelf_runtime_store(1,a,1,&v,&present,values)); /* stale CAS */
    CHECK(shelf_runtime_store(0,a,1,&v,&present,values)&&v!=0&&present==(1u<<15)&&values[15]==UINT32_MAX);
    CHECK(shelf_runtime_store(0,b,1,&v,&present,values)&&v!=0&&present==0&&values[15]==0);
    present=1;values[0]=8;CHECK(shelf_runtime_store(1,b,1,&v,&present,values));
    CHECK(shelf_runtime_store(3,b,1,NULL,NULL,NULL));
    CHECK(shelf_runtime_store(0,a,1,&v,&present,values)&&v!=0&&present==0);
    CHECK(shelf_runtime_store(0,b,1,&v,&present,values)&&v!=0&&present==1&&values[0]==8);
    CHECK(shelf_runtime_store(2,b,1,NULL,NULL,NULL));
    CHECK(shelf_runtime_store(0,b,1,&v,&present,values)&&v!=0&&present==0);
    uint64_t absent=v;
    CHECK(shelf_runtime_store(2,b,1,NULL,NULL,NULL));
    CHECK(!shelf_runtime_store(1,b,1,&absent,&present,values));
    CHECK(shelf_runtime_store(0,b,1,&v,&present,values));
    absent=v;present=1;values[0]=8;
    CHECK(shelf_runtime_store(1,b,1,&v,&present,values));
    CHECK(shelf_runtime_store(2,b,1,NULL,NULL,NULL));
    CHECK(!shelf_runtime_store(1,b,1,&absent,&present,values));
    const unsigned char corrupt[]={1,2,3};
    CHECK(RegSetValueExW(key,STORE_VALUE,0,REG_BINARY,corrupt,sizeof(corrupt))==ERROR_SUCCESS);
    CHECK(!shelf_runtime_store(0,b,1,&v,&present,values));
    CHECK(!shelf_runtime_store(3,NULL,0,NULL,NULL,NULL));
    unsigned char actual[3]={0};DWORD bytes=sizeof(actual);
    CHECK(RegGetValueW(key,NULL,STORE_VALUE,RRF_RT_REG_BINARY,NULL,actual,&bytes)==ERROR_SUCCESS&&bytes==sizeof(actual)&&!memcmp(actual,corrupt,sizeof(actual)));
    ok=1;
 done:
    shelf_catalog_owner_release(other);shelf_catalog_owner_release(lease);
    if(key)RegCloseKey(key);
    if(created&&RegDeleteKeyW(HKEY_CURRENT_USER,test_key)!=ERROR_SUCCESS)ok=0;
    if(ok)puts("isolated Windows registry CAS, isolation, prune and corruption gate passed");
    return ok?0:1;
}
