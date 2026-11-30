/* Optional same-host native peer pipe. No service starts on activation;
 * a digest-authorized Lua plan must explicitly register a listener. All
 * server operations are nonblocking owner-timer polls, no background thread. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include "../../shared/process/sdk_peer_protocol.h"
#define PIPE_PREFIX L"\\\\.\\pipe\\PulseExtras.SdkPeer."
#define PEER_DEADLINE 1500u
typedef int (*ShelfPeerCancel)(void *);
typedef struct {HANDLE pipe;unsigned phase;ULONGLONG deadline;PulsePeerQueue queue;} ShelfPeer;
static int pipe_name(const unsigned char *s,size_t n,WCHAR out[96]) {
    if(!pulse_peer_channel(s,n))return 0;
    size_t offset=wcslen(PIPE_PREFIX);memcpy(out,PIPE_PREFIX,offset*sizeof(WCHAR));
    for(size_t i=0;i<n;i++)out[offset+i]=(WCHAR)s[i];
    out[offset+n]=0;return 1;
}
static void reset(ShelfPeer *peer){(void)DisconnectNamedPipe(peer->pipe);peer->phase=0;peer->deadline=0;}
void *shelf_runtime_peer_open(const unsigned char *channel,size_t len) {
    WCHAR name[96];if(!pipe_name(channel,len,name))return NULL;
    HANDLE pipe=CreateNamedPipeW(name,PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE|PIPE_NOWAIT|PIPE_REJECT_REMOTE_CLIENTS,1,256,256,0,NULL);
    if(pipe==INVALID_HANDLE_VALUE)return NULL;
    ShelfPeer *peer=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*peer));
    if(!peer){CloseHandle(pipe);return NULL;}
    peer->pipe=pipe;return peer;
}
void shelf_runtime_peer_close(void *p) {
    ShelfPeer *peer=p;if(!peer)return;
    reset(peer);CloseHandle(peer->pipe);SecureZeroMemory(peer,sizeof(*peer));HeapFree(GetProcessHeap(),0,peer);
}
static int read_frame(HANDLE pipe,unsigned char out[PULSE_PEER_BYTES]) {
    DWORD got=0;
    if(ReadFile(pipe,out,PULSE_PEER_BYTES,&got,NULL))return got==PULSE_PEER_BYTES?1:-1;
    return GetLastError()==ERROR_NO_DATA?0:-1;
}
static int write_frame(HANDLE pipe,uint32_t type,uint32_t value) {
    unsigned char frame[PULSE_PEER_BYTES];DWORD got=0;pulse_peer_frame(frame,type,value);
    return WriteFile(pipe,frame,sizeof(frame),&got,NULL)&&got==sizeof(frame);
}
/* Exactly one nonblocking transition per owner timer tick. Verify peer PID
 * before even accepting its hello. Other same-user processes may cause local
 * denial of service but cannot receive or submit a valid value. */
void shelf_runtime_peer_tick(void *p) {
    ShelfPeer *peer=p;if(!peer)return;
    if(peer->phase&&GetTickCount64()>=peer->deadline){reset(peer);return;}
    if(!peer->phase) {
        if(!ConnectNamedPipe(peer->pipe,NULL)) {
            DWORD error=GetLastError();
            if(error==ERROR_PIPE_LISTENING)return;
            if(error!=ERROR_PIPE_CONNECTED){reset(peer);return;}
        }
        ULONG pid=0;
        if(!GetNamedPipeClientProcessId(peer->pipe,&pid)||pid!=GetCurrentProcessId()){reset(peer);return;}
        peer->phase=1;peer->deadline=GetTickCount64()+PEER_DEADLINE;return;
    }
    if(peer->phase==3){DWORD available=0;if(!PeekNamedPipe(peer->pipe,NULL,0,NULL,&available,NULL))reset(peer);return;}
    unsigned char frame[PULSE_PEER_BYTES];int n=read_frame(peer->pipe,frame);uint32_t value=0;
    if(!n)return;
    if(n<0){reset(peer);return;}
    if(peer->phase==1) {
        if(!pulse_peer_parse(frame,sizeof(frame),PULSE_PEER_HELLO,&value)||!write_frame(peer->pipe,PULSE_PEER_NEGOTIATED,0)){reset(peer);return;}
        peer->phase=2;return;
    }
    if(peer->phase!=2||!pulse_peer_parse(frame,sizeof(frame),PULSE_PEER_VALUE,&value)){reset(peer);return;}
    uint32_t status=pulse_peer_push(&peer->queue,value)?PULSE_PEER_ACCEPTED:PULSE_PEER_FULL;
    if(!write_frame(peer->pipe,PULSE_PEER_RESULT,status)){reset(peer);return;}
    peer->phase=3;
    /* No FlushFileBuffers: it can block the UI thread. Client closes after ACK.
     * The next tick sees disconnect, or the fixed deadline retires it. */
}
unsigned shelf_runtime_peer_pending(void *p){ShelfPeer *peer=p;return peer?peer->queue.len:0;}
int shelf_runtime_peer_peek(void *p,unsigned index,uint32_t *value){ShelfPeer *peer=p;return peer&&value&&pulse_peer_peek(&peer->queue,index,value);}
int shelf_runtime_peer_consume(void *p,unsigned count){ShelfPeer *peer=p;return peer&&pulse_peer_consume(&peer->queue,count);}
static int wait_frame(HANDLE pipe,uint32_t type,uint32_t *value,ULONGLONG deadline,ShelfPeerCancel cancel,void *user) {
    while(GetTickCount64()<deadline&&(!cancel||!cancel(user))) {
        unsigned char frame[PULSE_PEER_BYTES];int n=read_frame(pipe,frame);
        if(n<0)return 0;
        if(n>0)return pulse_peer_parse(frame,sizeof(frame),type,value);
        Sleep(5);
    }
    return 0;
}
/* One client message, only after exact version/capability negotiation. The
 * task worker may wait; the UI thread never waits for the pipe. */
uint32_t shelf_runtime_peer_send(const unsigned char *channel,size_t len,uint32_t value,ShelfPeerCancel cancel,void *user) {
    WCHAR name[96];if(!pipe_name(channel,len,name)||(cancel&&cancel(user)))return 0;
    HANDLE pipe=CreateFileW(name,GENERIC_READ|GENERIC_WRITE,0,NULL,OPEN_EXISTING,0,NULL);
    if(pipe==INVALID_HANDLE_VALUE)return 0;
    ULONG pid=0;DWORD mode=PIPE_READMODE_MESSAGE|PIPE_NOWAIT;uint32_t result=0,hello=0;
    ULONGLONG deadline=GetTickCount64()+PEER_DEADLINE;
    if(!GetNamedPipeServerProcessId(pipe,&pid)||pid!=GetCurrentProcessId()||!SetNamedPipeHandleState(pipe,&mode,NULL,NULL)||
       (cancel&&cancel(user))||!write_frame(pipe,PULSE_PEER_HELLO,0)||
       !wait_frame(pipe,PULSE_PEER_NEGOTIATED,&hello,deadline,cancel,user)||
       (cancel&&cancel(user))||!write_frame(pipe,PULSE_PEER_VALUE,value)||
       !wait_frame(pipe,PULSE_PEER_RESULT,&result,deadline,cancel,user))result=0;
    CloseHandle(pipe);return result;
}
