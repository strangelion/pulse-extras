#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
void *shelf_runtime_peer_open(const unsigned char *,size_t);
void shelf_runtime_peer_close(void *);
void shelf_runtime_peer_tick(void *);
unsigned shelf_runtime_peer_pending(void *);
int shelf_runtime_peer_peek(void *,unsigned,uint32_t *);
int shelf_runtime_peer_consume(void *,unsigned);
uint32_t shelf_runtime_peer_send(const unsigned char *,size_t,uint32_t,int (*)(void *),void *);
int shelf_runtime_peer_publish(void *,uint32_t,const uint32_t *);
int shelf_runtime_peer_query(const unsigned char *,size_t,uint32_t,uint32_t *,int (*)(void *),void *);
typedef struct {unsigned char name[32];uint32_t input,result,answer;int query;} Client;
static DWORD WINAPI work(void *p){Client *c=p;c->result=c->query?(uint32_t)shelf_runtime_peer_query(c->name,strlen((const char *)c->name),c->input,&c->answer,NULL,NULL):shelf_runtime_peer_send(c->name,strlen((const char *)c->name),c->input,NULL,NULL);return 0;}
static int exchange(void *server,Client *c,uint32_t expected){
    HANDLE thread=CreateThread(NULL,0,work,c,0,NULL);if(!thread)return 0;
    ULONGLONG end=GetTickCount64()+3000u;DWORD state;
    do{shelf_runtime_peer_tick(server);state=WaitForSingleObject(thread,10);}while(state==WAIT_TIMEOUT&&GetTickCount64()<end);
    if(state!=WAIT_OBJECT_0){WaitForSingleObject(thread,3000);CloseHandle(thread);return 0;}
    CloseHandle(thread);
    /* Retire the finished connection before attempting another. */
    for(unsigned i=0;i<4;i++){shelf_runtime_peer_tick(server);Sleep(5);}
    if(c->result!=expected)fprintf(stderr,"peer exchange failed: query=%d input=%lu expected=%lu actual=%lu\n",c->query,(unsigned long)c->input,(unsigned long)expected,(unsigned long)c->result);
    return c->result==expected;
}
int main(void){
    Client c={0};snprintf((char *)c.name,sizeof(c.name),"fixture_%lu",(unsigned long)GetCurrentProcessId());
    void *server=shelf_runtime_peer_open(c.name,strlen((const char *)c.name));if(!server)return 1;
    void *duplicate=shelf_runtime_peer_open(c.name,strlen((const char *)c.name));
    if(duplicate){shelf_runtime_peer_close(duplicate);shelf_runtime_peer_close(server);return 2;}
    for(unsigned i=0;i<8;i++){c.input=i;if(!exchange(server,&c,1)){shelf_runtime_peer_close(server);return 3;}}
    c.input=42;if(!exchange(server,&c,2)||shelf_runtime_peer_pending(server)!=8){shelf_runtime_peer_close(server);return 4;}
    uint32_t v=0;for(unsigned i=0;i<8;i++){if(!shelf_runtime_peer_peek(server,i,&v)||v!=i){shelf_runtime_peer_close(server);return 5;}}
    if(!shelf_runtime_peer_consume(server,8)||shelf_runtime_peer_pending(server)){shelf_runtime_peer_close(server);return 6;}
    if(!exchange(server,&c,1)||!shelf_runtime_peer_peek(server,0,&v)||v!=42){shelf_runtime_peer_close(server);return 7;}
    uint32_t values[8]={0,42,UINT32_MAX,0,0,0,0,0};
    if(!shelf_runtime_peer_publish(server,7,values)){shelf_runtime_peer_close(server);return 9;}
    c.query=1;c.input=0;if(!exchange(server,&c,1)||c.answer!=0){shelf_runtime_peer_close(server);return 10;}
    c.input=1;if(!exchange(server,&c,1)||c.answer!=42){shelf_runtime_peer_close(server);return 11;}
    c.input=2;if(!exchange(server,&c,1)||c.answer!=UINT32_MAX){shelf_runtime_peer_close(server);return 12;}
    c.input=3;if(!exchange(server,&c,0)||shelf_runtime_peer_pending(server)!=1){shelf_runtime_peer_close(server);return 13;}
    shelf_runtime_peer_close(server);
    if(shelf_runtime_peer_send(c.name,strlen((const char *)c.name),0,NULL,NULL)!=0)return 8;
    puts("native peer V1/V2 exchange, quota and close passed");
    return 0;
}
