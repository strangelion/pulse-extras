/* Shared bounded AppContainer process launcher. Windows 8+; no fallback.
 * Input is a read-only inherited file handle; only stdin and output handles
 * are inherited. No script text or user paths on the command line. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include "appcontainer_win32.h"
#include "job_win32.h"
#include <bcrypt.h>
#include <sddl.h>
#include <userenv.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>
#define MAX_WORKER (64u*1024u*1024u)
#define MAX_INPUT 8192u
#define MAX_OUTPUT 1024u
#define MEMORY_LIMIT (128u*1024u*1024u)

static int regular(HANDLE file) {
    BY_HANDLE_FILE_INFORMATION info;
    return file!=INVALID_HANDLE_VALUE&&GetFileType(file)==FILE_TYPE_DISK&&GetFileInformationByHandle(file,&info)&&
        !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&
        info.nNumberOfLinks==1&&!info.nFileSizeHigh&&info.nFileSizeLow>0&&info.nFileSizeLow<=MAX_WORKER;
}
static int same_digest(const unsigned char *a,const unsigned char *b) {
    unsigned char diff=0;for(size_t j=0;j<32;j++)diff|=a[j]^b[j];return diff==0;
}
static int hash_handle(HANDLE file,unsigned char digest[32],PulseSandboxCancelled cancel,void *user) {
    BCRYPT_ALG_HANDLE alg=NULL;BCRYPT_HASH_HANDLE hash=NULL;
    unsigned char bytes[4096];DWORD n=0;size_t total=0;
    int ok=0;
    if(!regular(file)||SetFilePointer(file,0,NULL,FILE_BEGIN)==INVALID_SET_FILE_POINTER)goto done;
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0)<0||
       BCryptCreateHash(alg,&hash,NULL,0,NULL,0,0)<0)goto done;
    for(;;) {
        if(cancel&&cancel(user))goto done;
        if(!ReadFile(file,bytes,sizeof(bytes),&n,NULL))goto done;
        if(!n)break;
        total+=n;if(total>MAX_WORKER||BCryptHashData(hash,bytes,n,0)<0)goto done;
    }
    ok=total>0&&BCryptFinishHash(hash,digest,32,0)>=0;
done:
    if(hash)BCryptDestroyHash(hash);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
    return ok;
}
BOOL pulse_sandbox_hash_file(const WCHAR *path,unsigned char digest[32]) {
    if(!path||!digest)return FALSE;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    int ok=hash_handle(file,digest,NULL,NULL);
    if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);
    return ok;
}
static int copy_worker(const WCHAR *source,const WCHAR *dest,PulseSandboxCancelled cancel,void *user) {
    HANDLE from=CreateFileW(source,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    HANDLE to=INVALID_HANDLE_VALUE;
    int ok=0;unsigned char buffer[4096];size_t total=0;
    if(!regular(from))goto done;
    to=CreateFileW(dest,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(to==INVALID_HANDLE_VALUE)goto done;
    for(;;) {
        DWORD n=0,written=0;
        if(cancel&&cancel(user))goto done;
        if(!ReadFile(from,buffer,sizeof(buffer),&n,NULL))goto done;
        if(!n)break;
        total+=n;
        if(total>MAX_WORKER||!WriteFile(to,buffer,n,&written,NULL)||written!=n)goto done;
    }
    ok=total>0&&FlushFileBuffers(to);
done:
    if(to!=INVALID_HANDLE_VALUE)CloseHandle(to);
    if(from!=INVALID_HANDLE_VALUE)CloseHandle(from);
    if(!ok&&to!=INVALID_HANDLE_VALUE)DeleteFileW(dest);
    return ok;
}
static BOOL private_acl(PSID container,PSECURITY_DESCRIPTOR *out) {
    HANDLE token=NULL;DWORD size=0;TOKEN_USER *user=NULL;
    LPWSTR account=NULL,app=NULL;WCHAR acl[512];
    BOOL ok=FALSE;*out=NULL;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))goto done;
    (void)GetTokenInformation(token,TokenUser,NULL,0,&size);
    if(!size||size>65536)goto done;
    user=HeapAlloc(GetProcessHeap(),0,size);
    if(!user||!GetTokenInformation(token,TokenUser,user,size,&size))goto done;
    if(!ConvertSidToStringSidW(user->User.Sid,&account)||!ConvertSidToStringSidW(container,&app))goto done;
    if(swprintf(acl,512,L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;%ls)(A;OICI;GRGX;;;%ls)",account,app)<0)goto done;
    ok=ConvertStringSecurityDescriptorToSecurityDescriptorW(acl,SDDL_REVISION_1,out,NULL);
done:
    if(account)LocalFree(account);
    if(app)LocalFree(app);
    if(user)HeapFree(GetProcessHeap(),0,user);
    if(token)CloseHandle(token);
    return ok;
}
static BOOL expected_token(HANDLE process,PSID expected) {
    HANDLE token=NULL;DWORD is_app=0,n=0;
    void *data=NULL;BOOL ok=FALSE;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token))goto done;
    if(!GetTokenInformation(token,TokenIsAppContainer,&is_app,sizeof(is_app),&n)||!is_app)goto done;
    n=0;(void)GetTokenInformation(token,TokenAppContainerSid,NULL,0,&n);
    if(!n||n>65536)goto done;
    data=HeapAlloc(GetProcessHeap(),0,n);
    if(!data||!GetTokenInformation(token,TokenAppContainerSid,data,n,&n))goto done;
    if(!((TOKEN_APPCONTAINER_INFORMATION *)data)->TokenAppContainer||
       !EqualSid(expected,((TOKEN_APPCONTAINER_INFORMATION *)data)->TokenAppContainer))goto done;
    HeapFree(GetProcessHeap(),0,data);data=NULL;n=0;
    (void)GetTokenInformation(token,TokenCapabilities,NULL,0,&n);
    if(!n||n>65536)goto done;
    data=HeapAlloc(GetProcessHeap(),0,n);
    if(!data||!GetTokenInformation(token,TokenCapabilities,data,n,&n))goto done;
    ok=((TOKEN_GROUPS *)data)->GroupCount==0;
done:
    if(data)HeapFree(GetProcessHeap(),0,data);
    if(token)CloseHandle(token);
    return ok;
}
static int read_output(HANDLE pipe,unsigned char *output,size_t capacity,size_t *len) {
    DWORD available=0;
    if(!PeekNamedPipe(pipe,NULL,0,NULL,&available,NULL))
        return GetLastError()==ERROR_BROKEN_PIPE?1:0;
    if(available>capacity-*len)return 0;
    if(available) {
        DWORD read=0;
        if(!ReadFile(pipe,output+*len,available,&read,NULL)||read!=available)return 0;
        *len+=read;
    }
    return 1;
}

/* Separate read-only reply pipe. At most 16 replies * 20 bytes per invocation;
 * each request is bounded, and stdout final plan is separately bounded. */
typedef struct {
    unsigned char line[128];
    size_t used;
    unsigned calls;
    int final;
    HANDLE reply;
    PulseSandboxRpc rpc;
    PulseSandboxCancelled cancel;
    void *user;
    ULONGLONG deadline;
} RpcReader;

static int rpc_line(RpcReader *r,unsigned char *output,size_t capacity,size_t *len) {
    const char request[]="PULSE-RPC/1 ";
    const char final[]="PULSE-SHELF-RUNTIME-RESULT/1\n";
    if(!r->final&&r->used>sizeof(request)-1&&
       !memcmp(r->line,request,sizeof(request)-1)) {
        if(++r->calls>16)return PULSE_SANDBOX_OUTPUT;
        uint32_t response[5]={0};
        int state;
        for(;;) {
            if(r->cancel&&r->cancel(r->user))return PULSE_SANDBOX_CANCELLED;
            if(GetTickCount64()>=r->deadline)return PULSE_SANDBOX_TIMEOUT;
            state=r->rpc(r->user,r->line,r->used,response);
            if(state<0)return PULSE_SANDBOX_OUTPUT;
            if(state==1)break;
            if(state!=0)return PULSE_SANDBOX_OUTPUT;
            Sleep(5);
        }
        unsigned char bytes[20];DWORD wrote=0;
        for(size_t i=0;i<5;i++)for(size_t j=0;j<4;j++)bytes[i*4+j]=(unsigned char)(response[i]>>(8*j));
        if(!WriteFile(r->reply,bytes,sizeof(bytes),&wrote,NULL)||wrote!=sizeof(bytes))return PULSE_SANDBOX_OUTPUT;
    } else {
        if(r->final&&r->used>=sizeof(request)-1&&!memcmp(r->line,request,sizeof(request)-1))return PULSE_SANDBOX_OUTPUT;
        if(!r->final) {
            if(r->used!=sizeof(final)-1||memcmp(r->line,final,sizeof(final)-1))return PULSE_SANDBOX_OUTPUT;
            r->final=1;
        }
        if(r->used>capacity-*len)return PULSE_SANDBOX_OUTPUT;
        memcpy(output+*len,r->line,r->used);*len+=r->used;
    }
    r->used=0;return PULSE_SANDBOX_OK;
}
static int read_rpc_output(HANDLE pipe,RpcReader *r,unsigned char *output,size_t capacity,size_t *len) {
    DWORD available=0;
    if(!PeekNamedPipe(pipe,NULL,0,NULL,&available,NULL))
        return GetLastError()==ERROR_BROKEN_PIPE?PULSE_SANDBOX_OK:PULSE_SANDBOX_OUTPUT;
    /* Bounded per poll, not a potentially infinite drain. */
    if(available>4096)return PULSE_SANDBOX_OUTPUT;
    unsigned char bytes[256];
    DWORD n=0;
    if(available) {
        DWORD want=available>sizeof(bytes)?(DWORD)sizeof(bytes):available;
        if(!ReadFile(pipe,bytes,want,&n,NULL)||n!=want)return PULSE_SANDBOX_OUTPUT;
    }
    for(DWORD j=0;j<n;j++) {
        if(r->used>=sizeof(r->line))return PULSE_SANDBOX_OUTPUT;
        r->line[r->used++]=bytes[j];
        if(bytes[j]=='\n') {
            int code=rpc_line(r,output,capacity,len);
            if(code!=PULSE_SANDBOX_OK)return code;
        }
    }
    return PULSE_SANDBOX_OK;
}

int pulse_sandbox_run_rpc(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancel,PulseSandboxRpc rpc,void *user) {
    if(!output_len)return PULSE_SANDBOX_ARGUMENT;
    *output_len=0;
    if(!source||!digest||!input||!input_len||input_len>MAX_INPUT||!output||
       !capacity||capacity>MAX_OUTPUT||!timeout_ms||timeout_ms>10000)return PULSE_SANDBOX_ARGUMENT;
    if(cancel&&cancel(user))return PULSE_SANDBOX_CANCELLED;
    int result=PULSE_SANDBOX_ISOLATION,profile_created=0,dir_created=0,exe_created=0,input_created=0,assigned=0,attrs_initialized=0;
    WCHAR profile[64]={0},temp[MAX_PATH]={0},dir[MAX_PATH]={0},exe[MAX_PATH]={0},infile[MAX_PATH]={0},command[MAX_PATH+80]={0};
    WCHAR environment[2]={0,0};
    PSID sid=NULL;PSECURITY_DESCRIPTOR descriptor=NULL;
    HANDLE lock=INVALID_HANDLE_VALUE,writer=INVALID_HANDLE_VALUE,reader=INVALID_HANDLE_VALUE,pipe_read=NULL,pipe_write=NULL,reply_read=NULL,reply_write=NULL,job=NULL;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs=NULL;
    PROCESS_INFORMATION pi={0};STARTUPINFOEXW si={0};
    SECURITY_ATTRIBUTES inherit={sizeof(inherit),NULL,TRUE};
    SECURITY_ATTRIBUTES private_dir={sizeof(private_dir),NULL,FALSE};
    unsigned char random[16],actual[32];SIZE_T attr_size=0;DWORD written=0;
    if(BCryptGenRandom(NULL,random,sizeof(random),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)goto done;
    lstrcpyW(profile,L"PulseShelfLua.");
    for(size_t j=0;j<sizeof(random);j++) {
        const WCHAR hex[]=L"0123456789abcdef";
        profile[14+j*2]=hex[random[j]>>4];profile[15+j*2]=hex[random[j]&15];
    }
    if(FAILED(CreateAppContainerProfile(profile,L"Pulse Smart Shelf Lua",L"One isolated action invocation",NULL,0,&sid))||!sid)goto done;
    profile_created=1;
    DWORD temp_len=GetTempPathW(MAX_PATH,temp);
    if(!temp_len||temp_len>=MAX_PATH||temp_len+64>=MAX_PATH||temp[1]!=L':'||temp[2]!=L'\\')goto done;
    WCHAR volume[4]={temp[0],L':',L'\\',0};
    if(GetDriveTypeW(volume)!=DRIVE_FIXED||!private_acl(sid,&descriptor))goto done;
    private_dir.lpSecurityDescriptor=descriptor;
    if(swprintf(dir,MAX_PATH,L"%ls%ls",temp,profile)<0||!CreateDirectoryW(dir,&private_dir))goto done;
    dir_created=1;
    if(swprintf(exe,MAX_PATH,L"%ls\\worker.exe",dir)<0||swprintf(infile,MAX_PATH,L"%ls\\input.bin",dir)<0)goto done;
    if(!copy_worker(source,exe,cancel,user)) {result=(cancel&&cancel(user))?PULSE_SANDBOX_CANCELLED:PULSE_SANDBOX_DIGEST;goto done;}
    exe_created=1;
    lock=CreateFileW(exe,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(!hash_handle(lock,actual,cancel,user)||!same_digest(digest,actual)) {
        result=(cancel&&cancel(user))?PULSE_SANDBOX_CANCELLED:PULSE_SANDBOX_DIGEST;goto done;
    }
    writer=CreateFileW(infile,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_TEMPORARY,NULL);
    if(writer==INVALID_HANDLE_VALUE)goto done;
    input_created=1;
    if(!WriteFile(writer,input,(DWORD)input_len,&written,NULL)||written!=input_len)goto done;
    CloseHandle(writer);writer=INVALID_HANDLE_VALUE;
    reader=CreateFileW(infile,GENERIC_READ,FILE_SHARE_READ,&inherit,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(reader==INVALID_HANDLE_VALUE||!CreatePipe(&pipe_read,&pipe_write,&inherit,4096)||
       !SetHandleInformation(pipe_read,HANDLE_FLAG_INHERIT,0))goto done;
    if(rpc&&(!CreatePipe(&reply_read,&reply_write,&inherit,4096)||!SetHandleInformation(reply_write,HANDLE_FLAG_INHERIT,0)))goto done;
    job=CreateJobObjectW(NULL,NULL);
    if(!job||!pulse_job_configure(job,1,MEMORY_LIMIT,MEMORY_LIMIT))goto done;
    (void)InitializeProcThreadAttributeList(NULL,2,0,&attr_size);
    if(!attr_size||attr_size>65536)goto done;
    attrs=HeapAlloc(GetProcessHeap(),0,attr_size);
    if(!attrs||!InitializeProcThreadAttributeList(attrs,2,0,&attr_size))goto done;
    attrs_initialized=1;
    SECURITY_CAPABILITIES caps={sid,NULL,0,0};
    HANDLE handles[3]={reader,pipe_write,reply_read};
    if(!UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,&caps,sizeof(caps),NULL,NULL)||
       !UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,(rpc?3u:2u)*sizeof(HANDLE),NULL,NULL))goto done;
    if(rpc) {
        if(swprintf(command,MAX_PATH+80,L"\"%ls\" --runtime-rpc %llu",exe,(unsigned long long)(uintptr_t)reply_read)<0)goto done;
    } else if(swprintf(command,MAX_PATH+80,L"\"%ls\" --runtime",exe)<0)goto done;
    si.StartupInfo.cb=sizeof(si);si.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput=reader;si.StartupInfo.hStdOutput=pipe_write;si.StartupInfo.hStdError=pipe_write;
    si.lpAttributeList=attrs;
    if(cancel&&cancel(user)){result=PULSE_SANDBOX_CANCELLED;goto done;}
    if(!CreateProcessW(exe,command,NULL,NULL,TRUE,CREATE_SUSPENDED|CREATE_NO_WINDOW|
        CREATE_UNICODE_ENVIRONMENT|EXTENDED_STARTUPINFO_PRESENT,environment,dir,&si.StartupInfo,&pi))goto done;
    CloseHandle(reader);reader=INVALID_HANDLE_VALUE;CloseHandle(pipe_write);pipe_write=NULL;
    if(reply_read){CloseHandle(reply_read);reply_read=NULL;}
    if(!AssignProcessToJobObject(job,pi.hProcess))goto done;
    assigned=1;
    if(!expected_token(pi.hProcess,sid))goto done;
    if(cancel&&cancel(user)){result=PULSE_SANDBOX_CANCELLED;goto done;}
    if(ResumeThread(pi.hThread)!=1)goto done;
    ULONGLONG start=GetTickCount64();
    RpcReader rpc_reader={.reply=reply_write,.rpc=rpc,.cancel=cancel,.user=user,.deadline=start+timeout_ms};
    for(;;) {
        if(cancel&&cancel(user)){result=PULSE_SANDBOX_CANCELLED;break;}
        if(GetTickCount64()-start>=timeout_ms){result=PULSE_SANDBOX_TIMEOUT;break;}
        int read_result=rpc?read_rpc_output(pipe_read,&rpc_reader,output,capacity,output_len):
            (read_output(pipe_read,output,capacity,output_len)?PULSE_SANDBOX_OK:PULSE_SANDBOX_OUTPUT);
        if(read_result!=PULSE_SANDBOX_OK){result=read_result;break;}
        DWORD wait=WaitForSingleObject(pi.hProcess,10);
        if(wait==WAIT_OBJECT_0) {
            DWORD exit_code=0;
            int read_result=PULSE_SANDBOX_OK;
            if(rpc) {
                /* Child is dead: consume only the bounded final output, never
                 * service a new request after process exit. */
                DWORD available=0;
                if(PeekNamedPipe(pipe_read,NULL,0,NULL,&available,NULL)&&available>capacity-*output_len)read_result=PULSE_SANDBOX_OUTPUT;
                else if(available) {
                    rpc_reader.calls=16;
                    read_result=read_rpc_output(pipe_read,&rpc_reader,output,capacity,output_len);
                }
                if(rpc_reader.used||!rpc_reader.final)read_result=PULSE_SANDBOX_OUTPUT;
            } else if(!read_output(pipe_read,output,capacity,output_len))read_result=PULSE_SANDBOX_OUTPUT;
            if(read_result!=PULSE_SANDBOX_OK)result=read_result;
            else if(!GetExitCodeProcess(pi.hProcess,&exit_code)||exit_code!=0||!*output_len)result=PULSE_SANDBOX_WORKER;
            else result=PULSE_SANDBOX_OK;
            break;
        }
        if(wait!=WAIT_TIMEOUT)break;
    }
done:
    if(pi.hProcess) {
        if(assigned) {
            if(!pulse_job_terminate_and_drain(job,1,5000))result=PULSE_SANDBOX_CLEANUP;
        } else {
            /* Never resume a child when assignment/token validation failed. */
            (void)TerminateProcess(pi.hProcess,1);
            if(WaitForSingleObject(pi.hProcess,5000)!=WAIT_OBJECT_0)result=PULSE_SANDBOX_CLEANUP;
        }
        if(pi.hThread)CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if(job)CloseHandle(job);
    if(attrs_initialized)DeleteProcThreadAttributeList(attrs);
    if(attrs)HeapFree(GetProcessHeap(),0,attrs);
    if(reader!=INVALID_HANDLE_VALUE)CloseHandle(reader);
    if(writer!=INVALID_HANDLE_VALUE)CloseHandle(writer);
    if(lock!=INVALID_HANDLE_VALUE)CloseHandle(lock);
    if(pipe_read)CloseHandle(pipe_read);
    if(pipe_write)CloseHandle(pipe_write);
    if(reply_read)CloseHandle(reply_read);
    if(reply_write)CloseHandle(reply_write);
    if(input_created&&!DeleteFileW(infile))result=PULSE_SANDBOX_CLEANUP;
    if(exe_created&&!DeleteFileW(exe))result=PULSE_SANDBOX_CLEANUP;
    if(dir_created&&!RemoveDirectoryW(dir))result=PULSE_SANDBOX_CLEANUP;
    if(profile_created&&FAILED(DeleteAppContainerProfile(profile)))result=PULSE_SANDBOX_CLEANUP;
    if(sid)FreeSid(sid);
    if(descriptor)LocalFree(descriptor);
    if(result!=PULSE_SANDBOX_OK)*output_len=0;
    return result;
}

int pulse_sandbox_run(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancel,void *user) {
    return pulse_sandbox_run_rpc(source,digest,input,input_len,output,capacity,output_len,timeout_ms,cancel,NULL,user);
}
