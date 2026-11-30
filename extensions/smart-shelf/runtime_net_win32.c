/* Consent-bound HTTPS read-only egress: one fixed GET to / of the exact
 * approved hostname. No redirects, credentials, cookies, proxy or caller data.
 * Host worker only; never called on the owner UI thread or by isolated Lua. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdint.h>
#include <stddef.h>
#include "runtime_net_policy.h"
typedef int (*ShelfNetCancel)(void *);
static int stopped(ShelfNetCancel cancel,void *user,ULONGLONG end) {
    return (cancel&&cancel(user))||GetTickCount64()>=end;
}
static int remaining_timeouts(HINTERNET handle,ShelfNetCancel cancel,void *user,ULONGLONG end) {
    if(stopped(cancel,user,end))return 0;
    ULONGLONG now=GetTickCount64();if(now>=end)return 0;
    int budget=(int)((end-now)<1000u?(end-now):1000u);
    return budget>0&&WinHttpSetTimeouts(handle,budget,budget,budget,budget);
}
int shelf_runtime_https(const unsigned char *host,size_t host_len,unsigned char *out,size_t cap,size_t *out_len,uint32_t *status,ShelfNetCancel cancel,void *user) {
    if(!status||!out_len)return 0;
    *out_len=0;*status=0;
    if(!out||cap!=SHELF_NET_BODY_MAX||!shelf_net_host_valid(host,host_len))return 0;
    WCHAR domain[SHELF_NET_HOST_MAX+1];
    for(size_t i=0;i<host_len;i++)domain[i]=(WCHAR)host[i];
    domain[host_len]=0;
    ULONGLONG deadline=GetTickCount64()+5000u;
    HINTERNET session=NULL,connect=NULL,request=NULL;int ok=0;
    if(stopped(cancel,user,deadline))goto done;
    session=WinHttpOpen(L"PulseExtras-SmartShelf/1",WINHTTP_ACCESS_TYPE_NO_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session||!remaining_timeouts(session,cancel,user,deadline)||stopped(cancel,user,deadline))goto done;
    connect=WinHttpConnect(session,domain,INTERNET_DEFAULT_HTTPS_PORT,0);
    if(!connect||stopped(cancel,user,deadline))goto done;
    request=WinHttpOpenRequest(connect,L"GET",L"/",NULL,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE);
    if(!request)goto done;
    DWORD disabled=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_AUTHENTICATION;
    DWORD autologon=WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH,redirect=WINHTTP_OPTION_REDIRECT_POLICY_NEVER,headers=65536u;
    if(!WinHttpSetOption(request,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled))||
       !WinHttpSetOption(request,WINHTTP_OPTION_AUTOLOGON_POLICY,&autologon,sizeof(autologon))||
       !WinHttpSetOption(request,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect))||
       !WinHttpSetOption(request,WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE,&headers,sizeof(headers))||stopped(cancel,user,deadline))goto done;
    /* Default platform TLS certificate validation remains in force. */
    if(!remaining_timeouts(request,cancel,user,deadline)||!WinHttpSendRequest(request,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||
       !remaining_timeouts(request,cancel,user,deadline)||!WinHttpReceiveResponse(request,NULL)||stopped(cancel,user,deadline))goto done;
    DWORD code=0,code_size=sizeof(code);
    if(!WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&code,&code_size,WINHTTP_NO_HEADER_INDEX)||code<100||code>599)goto done;
    *status=code;
    /* Never follow redirects or return a body from an error response. */
    if(code<200||code>=300){ok=1;goto done;}
    size_t pos=0;
    for(;;) {
        if(!remaining_timeouts(request,cancel,user,deadline))goto done;
        DWORD got=0;unsigned char excess=0;
        void *target=pos==cap?(void *)&excess:(void *)(out+pos);
        DWORD want=pos==cap?1u:(DWORD)(cap-pos);
        if(!WinHttpReadData(request,target,want,&got)||got>want)goto done;
        if(!got){*out_len=pos;ok=1;break;}
        if(pos==cap)goto done;
        pos+=got;
    }
done:
    if(request)WinHttpCloseHandle(request);
    if(connect)WinHttpCloseHandle(connect);
    if(session)WinHttpCloseHandle(session);
    if(!ok||stopped(cancel,user,deadline)){SecureZeroMemory(out,cap);*status=0;*out_len=0;return 0;}
    return 1;
}
