/* Native isolation gate. No ordinary-process fallback or ignored failure. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../../shared/process/appcontainer_win32.h"
#define CHECK(x) do {if(!(x)){fprintf(stderr,"sandbox fixture FAIL line %d result=%d win32=%lu\n",__LINE__,result,(unsigned long)GetLastError());return 1;}}while(0)
static int cancelled(void *user){(void)user;return 1;}
static int run_rpc(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancel,PulseSandboxRpc rpc,void *user) {
    PulseSandboxDiagnostic diagnostic={0};
    int result=pulse_sandbox_run_rpc_diagnostic(source,digest,input,input_len,output,capacity,output_len,
        timeout_ms,cancel,rpc,user,&diagnostic);
    if(result==PULSE_SANDBOX_ISOLATION||result==PULSE_SANDBOX_CLEANUP)
        fprintf(stderr,"sandbox stage=%s win32=%lu native=0x%08lx\n",
            diagnostic.stage?diagnostic.stage:"unknown",(unsigned long)diagnostic.win32_error,(unsigned long)diagnostic.native_status);
    SetLastError(diagnostic.win32_error);
    return result;
}
static int run(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancel,void *user) {
    return run_rpc(source,digest,input,input_len,output,capacity,output_len,timeout_ms,cancel,NULL,user);
}
typedef struct { unsigned calls; int waiting; } RpcFixture;
static int rpc_reply(void *user,const unsigned char *request,size_t len,uint32_t reply[5]) {
    RpcFixture *f=user;
    const char a[]="PULSE-RPC/1 1 tray.count\n",b[]="PULSE-RPC/1 2 sdk.probe.context_v1\n";
    if(f->waiting)return 0;
    if(f->calls==0&&len==sizeof(a)-1&&!memcmp(request,a,len)) {
        reply[0]=1;reply[1]=0;reply[2]=2;reply[3]=0;reply[4]=0;
    } else if(f->calls==1&&len==sizeof(b)-1&&!memcmp(request,b,len)) {
        reply[0]=2;reply[1]=0;reply[2]=1;reply[3]=4;reply[4]=4;
    } else return -1;
    f->calls++;return 1;
}
int main(int argc,char **argv) {
    if(argc==2&&!strcmp(argv[1],"--runtime")) {
        /* This branch is used only when the independently hashed fixture is
         * launched inside the container. Its working directory is RX. */
        char command[16]={0};
        (void)fread(command,1,sizeof(command)-1,stdin);
        if(!strcmp(command,"sleep")){Sleep(2000);return 0;}
        if(strcmp(command,"probe"))return 2;
        WCHAR environment_probe[MAX_PATH];
        if(GetEnvironmentVariableW(L"PULSE_SANDBOX_TEST_SECRET",environment_probe,MAX_PATH)!=0||
           GetLastError()!=ERROR_ENVVAR_NOT_FOUND)return 5;
        if(!GetEnvironmentVariableW(L"SystemRoot",environment_probe,MAX_PATH))return 6;
        HANDLE forbidden=CreateFileW(L"should-not-exist.txt",GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if(forbidden!=INVALID_HANDLE_VALUE){CloseHandle(forbidden);DeleteFileW(L"should-not-exist.txt");return 3;}
        if(GetLastError()!=ERROR_ACCESS_DENIED)return 4;
        puts("sandbox-ok");return 0;
    }
    int result=-1;
    CHECK(argc==2);
    CHECK(SetEnvironmentVariableW(L"PULSE_SANDBOX_TEST_SECRET",L"must-not-be-inherited"));
    WCHAR worker[1024]={0},self[1024]={0};
    CHECK(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,argv[1],-1,worker,1024)>0);
    DWORD own_len=GetModuleFileNameW(NULL,self,1024);
    CHECK(own_len>0&&own_len<1024);
    unsigned char worker_hash[32],self_hash[32],wrong[32],output[256];
    size_t n=0;
    CHECK(pulse_sandbox_hash_file(worker,worker_hash));
    CHECK(pulse_sandbox_hash_file(self,self_hash));
    const unsigned char input[]="PULSE-SHELF-RUNTIME/1\n2\n1\n1\nreturn sdk.plan('copy.name')";
    const unsigned char expected[]="PULSE-SHELF-RUNTIME-RESULT/1\ncopy.name\n";
    result=run(worker,worker_hash,input,sizeof(input)-1,output,sizeof(output),&n,5000,NULL,NULL);
    CHECK(result==PULSE_SANDBOX_OK&&n==sizeof(expected)-1&&!memcmp(output,expected,n));
    const unsigned char rpc_input[]="PULSE-SHELF-RUNTIME/1\n2\n1\n2\nassert(sdk.version==3); local n=sdk.call('tray.count'); local a,b,c=sdk.call('sdk.probe.context_v1'); if n==2 and a==1 and b==4 and c==4 then return sdk.plan('copy.name') end return sdk.plan()";
    RpcFixture rpc={0};
    result=run_rpc(worker,worker_hash,rpc_input,sizeof(rpc_input)-1,output,sizeof(output),&n,10000,NULL,rpc_reply,&rpc);
    CHECK(result==PULSE_SANDBOX_OK&&n==sizeof(expected)-1&&!memcmp(output,expected,n)&&rpc.calls==2);
    const unsigned char bundle_input[]="PULSE-SHELF-RUNTIME/1\n2\n1\n2\nPULSE-SHELF-BUNDLE/1\nm 8\nreturn 1\nentry 151\nlocal m=sdk.require('m'); local x=0; sdk.run(function() x=x+m; sdk.yield(); x=x+1 end,function() x=x+2 end); assert(x==4); return sdk.plan('copy.name')";
    rpc.calls=0;
    result=run_rpc(worker,worker_hash,bundle_input,sizeof(bundle_input)-1,output,sizeof(output),&n,10000,NULL,rpc_reply,&rpc);
    CHECK(result==PULSE_SANDBOX_OK&&n==sizeof(expected)-1&&!memcmp(output,expected,n)&&rpc.calls==0);
    const unsigned char session_input[]="PULSE-SHELF-RUNTIME/1\n3932352\n1\n2\nreturn sdk.plan()";
    const char empty_plan[]="PULSE-SHELF-RUNTIME-RESULT/1\n";
    result=run_rpc(worker,worker_hash,session_input,sizeof(session_input)-1,output,sizeof(output),&n,10000,NULL,rpc_reply,&rpc);
    CHECK(result==PULSE_SANDBOX_OK&&n==sizeof(empty_plan)-1&&!memcmp(output,empty_plan,n)&&rpc.calls==0);
    rpc.calls=0;rpc.waiting=1;
    result=run_rpc(worker,worker_hash,rpc_input,sizeof(rpc_input)-1,output,sizeof(output),&n,250,NULL,rpc_reply,&rpc);
    CHECK(result==PULSE_SANDBOX_TIMEOUT&&n==0);
    memcpy(wrong,worker_hash,32);wrong[0]^=1;
    result=run(worker,wrong,input,sizeof(input)-1,output,sizeof(output),&n,5000,NULL,NULL);
    CHECK(result==PULSE_SANDBOX_DIGEST&&n==0);
    result=run(worker,worker_hash,input,sizeof(input)-1,output,sizeof(output),&n,5000,cancelled,NULL);
    CHECK(result==PULSE_SANDBOX_CANCELLED&&n==0);
    result=run(worker,worker_hash,input,sizeof(input)-1,output,4,&n,5000,NULL,NULL);
    CHECK(result==PULSE_SANDBOX_OUTPUT&&n==0);
    result=run(self,self_hash,(const unsigned char *)"sleep",5,output,sizeof(output),&n,50,NULL,NULL);
    CHECK(result==PULSE_SANDBOX_TIMEOUT&&n==0);
    result=run(self,self_hash,(const unsigned char *)"probe",5,output,sizeof(output),&n,5000,NULL,NULL);
    CHECK(result==PULSE_SANDBOX_OK&&n>=10&&!memcmp(output,"sandbox-ok",10));
    CHECK(SetEnvironmentVariableW(L"PULSE_SANDBOX_TEST_SECRET",NULL));
    puts("AppContainer token, digest, bounded output, timeout, cancellation, minimal environment and staging write denial passed");
    return 0;
}
