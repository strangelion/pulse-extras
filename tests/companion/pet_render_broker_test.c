/* Actual production broker executable mode and private supervisor
 * registration. Missing Vulkan/D3D is a documented fallback, not PASS
 * for hardware rendering. Run under the Windows Vulkan workflow. */
#include "../../shared/companion/pet_render_host_win32.h"
#include "../../shared/render/vulkan/interop_win32.h"
#include "../../shared/render/composition_shared_win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);exit(1);}}while(0)
typedef HRESULT (WINAPI *D3DCreate)(IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,UINT,UINT,
    ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
static HANDLE arg_handle(const char *s){
    char *end=NULL;unsigned long long n=strtoull(s,&end,10);
    CHECK(n&&end&&!*end);return (HANDLE)(uintptr_t)n;
}
/* A live registration must signal its own event; the mailbox remains
 * authoritative when auto-reset signals coalesce. */
static void wait_notification(HANDLE notify,ULONGLONG start){
    ULONGLONG elapsed=GetTickCount64()-start;
    CHECK(elapsed<10000u);
    CHECK(WaitForSingleObject(notify,(DWORD)(10000u-elapsed))==WAIT_OBJECT_0);
}
static int light_peer(pet_render_mailbox *m,HANDLE mapping,HANDLE wake,HANDLE notify,unsigned index){
    HMODULE dcomp=LoadLibraryExW(L"dcomp.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(dcomp);
    PulseCompDevice *comp=NULL;CHECK(pulse_comp_create_light(dcomp,&comp)==S_OK);
    HWND window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
        L"STATIC",L"Shared presentation fixture",WS_POPUP,0,0,PET_FRAME_WIDTH,PET_FRAME_HEIGHT,
        NULL,NULL,GetModuleHandleW(NULL),NULL);
    CHECK(window);
    for(unsigned generation=0;generation<2;generation++){
    PulseCompPresenter p={0};CHECK(pulse_comp_attach_result(&p,comp,window)==S_OK);
    HANDLE shared=(HANDLE)(uintptr_t)InterlockedExchange64(&m->texture,0);CHECK(shared);
    CHECK(pulse_comp_bind_shared(&p,shared)==S_OK);CloseHandle(shared);
    for(unsigned pass=0;pass<2;pass++){
        ULONGLONG start=GetTickCount64();
        while(pet_render_read(&m->state)!=PET_RENDER_IDLE&&GetTickCount64()-start<10000u)wait_notification(notify,start);
        CHECK(pet_render_read(&m->state)==PET_RENDER_IDLE);
        for(size_t i=0;i<sizeof(m->rgba);i+=4u){
            m->rgba[i]=(uint8_t)(30u+index*50u);m->rgba[i+1]=(uint8_t)(40u+pass*60u);
            m->rgba[i+2]=20;m->rgba[i+3]=(i%8u)?255:128;
        }
        m->opacity=255;
        CHECK(InterlockedCompareExchange(&m->state,PET_RENDER_REQUEST,PET_RENDER_IDLE)==PET_RENDER_IDLE);
        CHECK(SetEvent(wake));start=GetTickCount64();
        while(pet_render_read(&m->state)!=PET_RENDER_FRAME&&GetTickCount64()-start<10000u)wait_notification(notify,start);
        CHECK(pet_render_read(&m->state)==PET_RENDER_FRAME);
        CHECK(InterlockedCompareExchange(&m->state,PET_RENDER_ACK,PET_RENDER_FRAME)==PET_RENDER_FRAME);
        CHECK(SetEvent(wake));
    }
    pulse_comp_detach(&p);
    if(generation==0){
        InterlockedExchange(&m->cancel,PET_RENDER_RECYCLE);CHECK(SetEvent(wake));
        ULONGLONG start=GetTickCount64();
        while(pet_render_read(&m->state)!=PET_RENDER_PAUSED&&GetTickCount64()-start<10000u)wait_notification(notify,start);
        CHECK(pet_render_read(&m->state)==PET_RENDER_PAUSED);
        CHECK(!pet_render_resume(m,0,PET_FRAME_HEIGHT));
        CHECK(pet_render_resume(m,PET_FRAME_WIDTH*3u/2u,PET_FRAME_HEIGHT*3u/2u));
        CHECK(SetWindowPos(window,NULL,0,0,(int)m->width,(int)m->height,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
        CHECK(SetEvent(wake));start=GetTickCount64();
        while(pet_render_read(&m->state)==PET_RENDER_WAIT&&GetTickCount64()-start<10000u)wait_notification(notify,start);
        CHECK(pet_render_read(&m->state)==PET_RENDER_IDLE);
        CHECK(m->present_mode==PET_RENDER_COMPOSITION);
    }
    }
    comp->lpVtbl->Release(comp);DestroyWindow(window);FreeLibrary(dcomp);
    InterlockedExchange(&m->cancel,1);SetEvent(wake);
    UnmapViewOfFile(m);CloseHandle(mapping);CloseHandle(wake);CloseHandle(notify);
    puts("PASS: broker-owned composition chain, client without rendering device, paused slot and resized rejoin");
    return 0;
}
static int peer(HANDLE mapping,HANDLE wake,HANDLE notify,unsigned index){
    pet_render_mailbox *m=MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(*m));CHECK(m);
    CHECK(m->magic==PET_RENDER_MAGIC&&m->width==PET_FRAME_WIDTH&&m->height==PET_FRAME_HEIGHT);
    ULONGLONG start=GetTickCount64();LONG state;
    while((state=pet_render_read(&m->state))==PET_RENDER_WAIT&&GetTickCount64()-start<10000u)wait_notification(notify,start);
    if(state==PET_RENDER_FAILED){
        uint64_t failure=(uint64_t)InterlockedCompareExchange64(&m->failure,0,0);
        fprintf(stderr,"Broker admission failed: stage=%u code=0x%08x\n",(unsigned)(failure>>32),(unsigned)failure);
        CHECK((unsigned)(failure>>32)==PET_GPU_STAGE_ADMISSION&&(unsigned)failure==ERROR_NOT_SUPPORTED);
        UnmapViewOfFile(m);CloseHandle(mapping);CloseHandle(wake);CloseHandle(notify);return 77;
    }
    CHECK(state==PET_RENDER_IDLE);
    CHECK(pet_render_read(&m->notify_ready)==1);
    if(m->present_mode==PET_RENDER_COMPOSITION)return light_peer(m,mapping,wake,notify,index);
    CHECK(m->present_mode==PET_RENDER_TEXTURE);
    if(index==1)puts("NOTE: composition chain unsupported; legacy texture fallback selected");
    HMODULE dx=LoadLibraryExW(L"d3d11.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(dx);
    D3DCreate create=(D3DCreate)(void *)GetProcAddress(dx,"D3D11CreateDevice");CHECK(create);
    ID3D11Device *device=NULL;ID3D11DeviceContext *ctx=NULL;
    CHECK(SUCCEEDED(create(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        NULL,0,D3D11_SDK_VERSION,&device,NULL,&ctx))&&device&&ctx);
    HANDLE texture=(HANDLE)(uintptr_t)InterlockedExchange64(&m->texture,0);CHECK(texture);
    PulseDxPeerOutput output={0};
    CHECK(pulse_dx_peer_open(&output,device,texture,m->adapter,PET_FRAME_WIDTH,PET_FRAME_HEIGHT)==S_OK);
    CloseHandle(texture);
    D3D11_TEXTURE2D_DESC td={0};
    td.Width=PET_FRAME_WIDTH;td.Height=PET_FRAME_HEIGHT;td.MipLevels=1;td.ArraySize=1;
    td.Format=DXGI_FORMAT_B8G8R8A8_UNORM;td.SampleDesc.Count=1;
    td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *read=NULL;CHECK(SUCCEEDED(device->lpVtbl->CreateTexture2D(device,&td,NULL,&read)));
    for(unsigned pass=0;pass<2;pass++){
        start=GetTickCount64();
        while(pet_render_read(&m->state)!=PET_RENDER_IDLE&&GetTickCount64()-start<10000u)wait_notification(notify,start);
        CHECK(pet_render_read(&m->state)==PET_RENDER_IDLE);
        uint8_t red=(uint8_t)(30u+index*50u),green=(uint8_t)(40u+pass*60u);
        for(size_t i=0;i<sizeof(m->rgba);i+=4u){
            m->rgba[i]=red;m->rgba[i+1]=green;m->rgba[i+2]=20;m->rgba[i+3]=255;
        }
        m->opacity=255;
        CHECK(InterlockedCompareExchange(&m->state,PET_RENDER_REQUEST,PET_RENDER_IDLE)==PET_RENDER_IDLE);
        CHECK(SetEvent(wake));
        start=GetTickCount64();
        while(pet_render_read(&m->state)!=PET_RENDER_FRAME&&GetTickCount64()-start<10000u)wait_notification(notify,start);
        CHECK(pet_render_read(&m->state)==PET_RENDER_FRAME);
        ID3D11Texture2D *image=NULL;HRESULT hr;
        start=GetTickCount64();
        while((hr=pulse_dx_peer_acquire(&output,&image))==WAIT_TIMEOUT&&GetTickCount64()-start<10000u)Sleep(2);
        CHECK(hr==S_OK&&image);
        ctx->lpVtbl->CopyResource(ctx,(ID3D11Resource *)read,(ID3D11Resource *)image);
        CHECK(pulse_dx_peer_release(&output,ctx)==S_OK);
        CHECK(InterlockedCompareExchange(&m->state,PET_RENDER_ACK,PET_RENDER_FRAME)==PET_RENDER_FRAME);
        CHECK(SetEvent(wake));
        D3D11_MAPPED_SUBRESOURCE result={0};
        CHECK(SUCCEEDED(ctx->lpVtbl->Map(ctx,(ID3D11Resource *)read,0,D3D11_MAP_READ,0,&result)));
        uint32_t expected=0xff000000u|((uint32_t)red<<16)|((uint32_t)green<<8)|20u;
        for(unsigned y=0;y<PET_FRAME_HEIGHT;y++){
            const uint32_t *row=(const uint32_t *)((const uint8_t *)result.pData+y*result.RowPitch);
            for(unsigned x=0;x<PET_FRAME_WIDTH;x++)CHECK(row[x]==expected);
        }
        ctx->lpVtbl->Unmap(ctx,(ID3D11Resource *)read,0);
    }
    CHECK(pulse_dx_peer_close(&output)==S_OK);
    InterlockedExchange(&m->cancel,1);SetEvent(wake);
    read->lpVtbl->Release(read);ctx->lpVtbl->Release(ctx);device->lpVtbl->Release(device);
    FreeLibrary(dx);UnmapViewOfFile(m);CloseHandle(mapping);CloseHandle(wake);CloseHandle(notify);
    return 0;
}
int main(int argc,char **argv){
    if(argc==4&&!strcmp(argv[1],"--render-broker"))
        return pet_render_broker_run(arg_handle(argv[2]),arg_handle(argv[3]));
    if(argc==6&&!strcmp(argv[1],"--peer"))
        return peer(arg_handle(argv[2]),arg_handle(argv[3]),arg_handle(argv[4]),(unsigned)strtoul(argv[5],NULL,10));
    CHECK(argc==1);
    CHECK(pet_render_peer_poll_ms(FALSE,100)==8);
    CHECK(pet_render_peer_poll_ms(TRUE,32)==8);
    CHECK(pet_render_peer_poll_ms(TRUE,33)==16);
    CHECK(pet_render_peer_poll_ms(TRUE,64)==16);
    CHECK(pet_render_peer_poll_ms(TRUE,65)==24);
    CHECK(pet_render_peer_poll_ms(TRUE,100)==24);
    CHECK(pet_render_completion_poll_ms(TRUE,TRUE,42)==64);
    CHECK(pet_render_completion_poll_ms(TRUE,FALSE,42)==16);
    CHECK(pet_render_completion_poll_ms(FALSE,TRUE,42)==8);
    CHECK(pet_render_metrics_due(0,0,FALSE,8));
    CHECK(!pet_render_metrics_due(99,0,TRUE,8));
    CHECK(pet_render_metrics_due(100,0,TRUE,8));
    CHECK(pet_render_metrics_due(5,0,TRUE,INFINITE));
    CHECK(pet_render_metrics_due(0,100,TRUE,8));
    CHECK(pet_render_slot_bit(0)==UINT64_C(1));
    CHECK(pet_render_slot_bit(62)==(UINT64_C(1)<<62));
    CHECK(!pet_render_slot_bit(63)&&!pet_render_slot_bit(64));
    volatile LONG mailbox_state=PET_RENDER_IDLE;
    CHECK(pet_render_read(&mailbox_state)==PET_RENDER_IDLE);
    InterlockedExchange(&mailbox_state,PET_RENDER_REQUEST);
    CHECK(pet_render_read(&mailbox_state)==PET_RENDER_REQUEST);
    pet_render_control *registrations=calloc(1,sizeof(*registrations));CHECK(registrations);
    CHECK(pet_render_free_slot(registrations)==0);
    CHECK(pet_render_registrations_empty(registrations));
    for(unsigned i=0;i<PET_RENDER_SLOTS;i++){
        CHECK(pet_render_free_slot(registrations)==i);
        registrations->slots[i].state=PET_RENDER_REGISTERED;
    }
    CHECK(pet_render_free_slot(registrations)==PET_RENDER_SLOTS);
    CHECK(!pet_render_registrations_empty(registrations));
    registrations->slots[32].state=PET_RENDER_FREE;
    CHECK(pet_render_free_slot(registrations)==32);
    CHECK(!pet_render_registrations_empty(registrations));
    for(unsigned i=0;i<PET_RENDER_SLOTS;i++)registrations->slots[i].state=PET_RENDER_FREE;
    CHECK(pet_render_registrations_empty(registrations));
    free(registrations);
    _Static_assert(PET_RENDER_SLOTS==63u,"broker registration capacity");
    _Static_assert(PET_RENDER_SLOTS+1u==MAXIMUM_WAIT_OBJECTS,"wake plus all client handles");
    _Static_assert(PET_RENDER_CONTROL_VERSION==3u,"private registration layout revision");
    /* Exercise the full Windows wait-set size without requiring a GPU. */
    HANDLE full_wait[PET_RENDER_SLOTS+1u]={0};
    for(unsigned i=0;i<PET_RENDER_SLOTS+1u;i++){full_wait[i]=CreateEventW(NULL,TRUE,FALSE,NULL);CHECK(full_wait[i]);}
    CHECK(WaitForMultipleObjects(PET_RENDER_SLOTS+1u,full_wait,FALSE,0)==WAIT_TIMEOUT);
    CHECK(SetEvent(full_wait[PET_RENDER_SLOTS]));
    CHECK(WaitForMultipleObjects(PET_RENDER_SLOTS+1u,full_wait,FALSE,0)==WAIT_OBJECT_0+PET_RENDER_SLOTS);
    for(unsigned i=0;i<PET_RENDER_SLOTS+1u;i++)CHECK(CloseHandle(full_wait[i]));
    CHECK(pet_render_next_cursor(0)==1);
    CHECK(pet_render_next_cursor(PET_RENDER_SLOTS-1)==0);
    /* Under a continuously full queue, each slot receives one turn per
     * round even when batches contain four adjacent requests. */
    unsigned cursor=0,visited[PET_RENDER_SLOTS]={0};
    for(unsigned i=0;i<PET_RENDER_SLOTS;i++){
        ++visited[cursor];
        cursor=pet_render_next_cursor(cursor);
    }
    CHECK(cursor==0);
    for(unsigned i=0;i<PET_RENDER_SLOTS;i++)CHECK(visited[i]==1);
    const pet_render_tile_key keys[2]={{1,2,192,208,255},{3,4,192,208,255}};
    CHECK(pet_render_tile_find(keys,2,keys[0])==0);
    CHECK(pet_render_tile_find(keys,2,keys[1])==1);
    CHECK(pet_render_tile_find(keys,0,keys[0])==0);
    CHECK(pet_render_tile_find(keys,2,(pet_render_tile_key){1,2,96,104,255})==2);
    CHECK(pet_render_tile_find(keys,2,(pet_render_tile_key){1,2,192,208,128})==2);
    CHECK(pet_render_tile_find(keys,2,(pet_render_tile_key){1,4,192,208,255})==2);
    CHECK(pet_render_retry_wait(100,108)==8&&pet_render_retry_wait(107,108)==1);
    CHECK(pet_render_retry_wait(108,108)==0&&pet_render_retry_wait(109,108)==0);
    CHECK(pet_render_retry_wait(0,UINT64_MAX)==8);
    CHECK(pet_render_batch_factor(2,PET_FRAME_WIDTH,PET_FRAME_HEIGHT)==2);
    CHECK(pet_render_batch_factor(2,PET_FRAME_WIDTH/2,PET_FRAME_HEIGHT/2)==2);
    CHECK(pet_render_batch_factor(2,PET_FRAME_WIDTH+1,PET_FRAME_HEIGHT)==4);
    CHECK(pet_render_batch_factor(2,PET_FRAME_WIDTH,PET_FRAME_HEIGHT+1)==4);
    CHECK(pet_render_batch_factor(4,PET_FRAME_WIDTH,PET_FRAME_HEIGHT)==4);
    /* Driver-independent IPC transition checks, even when GPU is absent. */
    pet_render_mailbox *transition=calloc(1,sizeof(*transition));CHECK(transition);
    transition->magic=PET_RENDER_MAGIC;transition->state=PET_RENDER_IDLE;
    HANDLE notification=CreateEventW(NULL,FALSE,FALSE,NULL);CHECK(notification);
    transition->notify_ready=1;
    pet_render_publish_state(transition,notification,PET_RENDER_FRAME);
    CHECK(WaitForSingleObject(notification,0)==WAIT_OBJECT_0);
    CHECK(pet_render_read(&transition->state)==PET_RENDER_FRAME);
    CHECK(WaitForSingleObject(notification,0)==WAIT_TIMEOUT);
    pet_render_publish_state(transition,notification,PET_RENDER_IDLE);
    CHECK(WaitForSingleObject(notification,0)==WAIT_OBJECT_0);
    CHECK(CloseHandle(notification));
    CHECK(!pet_render_resume(transition,PET_FRAME_WIDTH,PET_FRAME_HEIGHT));
    transition->state=PET_RENDER_PAUSED;transition->cancel=PET_RENDER_RECYCLE;
    CHECK(!pet_render_resume(transition,1,1));
    CHECK(pet_render_resume(transition,PET_FRAME_WIDTH,PET_FRAME_HEIGHT));
    CHECK(transition->state==PET_RENDER_WAIT&&transition->cancel==PET_RENDER_ACTIVE);
    CHECK(!pet_render_resume(transition,PET_FRAME_WIDTH,PET_FRAME_HEIGHT));
    transition->state=PET_RENDER_PAUSED;transition->cancel=PET_RENDER_DOWNGRADE;
    CHECK(pet_render_resume(transition,PET_FRAME_WIDTH,PET_FRAME_HEIGHT));
    CHECK(transition->state==PET_RENDER_WAIT&&transition->cancel==PET_RENDER_ACTIVE);free(transition);
    wchar_t exe[1024],cwd[1024],env[1040]=L"SystemRoot=";
    DWORD n=GetModuleFileNameW(NULL,exe,1024);CHECK(n&&n<1024);
    UINT root=GetWindowsDirectoryW(env+11,1024);CHECK(root&&root<1024);
    CHECK(GetSystemDirectoryW(cwd,1024)<1024);env[11+root+1]=0;
    pet_render_host *host=pet_render_host_open(exe,env,cwd);CHECK(host);
    PROCESS_INFORMATION children[2]={{0},{0}};HANDLE jobs[2]={0};
    unsigned launched=0,skipped=0;
    for(unsigned i=0;i<2;i++){
        pet_render_offer offer={0};
        if(!pet_render_host_offer_mode(host,&offer,100,i==0?PET_RENDER_TEXTURE:PET_RENDER_COMPOSITION)){
            CHECK(pet_render_host_availability(host)==PET_RENDER_FAILED);
            ++skipped;continue;
        }
        SIZE_T bytes=0;InitializeProcThreadAttributeList(NULL,2,0,&bytes);CHECK(bytes&&bytes<=65536u);
        LPPROC_THREAD_ATTRIBUTE_LIST attrs=malloc(bytes);CHECK(attrs);
        CHECK(InitializeProcThreadAttributeList(attrs,2,0,&bytes));
        HANDLE notify=CreateEventW(NULL,FALSE,FALSE,NULL),child_notify=NULL;
        CHECK(notify);
        CHECK(DuplicateHandle(GetCurrentProcess(),notify,GetCurrentProcess(),&child_notify,SYNCHRONIZE,TRUE,0));
        HANDLE inherited[3]={offer.inherit[0],offer.inherit[1],child_notify};
        CHECK(UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,sizeof(inherited),NULL,NULL));
        offer.notify=notify;
        jobs[i]=CreateJobObjectW(NULL,NULL);CHECK(jobs[i]);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit={0};
        limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        limit.BasicLimitInformation.ActiveProcessLimit=1;
        CHECK(SetInformationJobObject(jobs[i],JobObjectExtendedLimitInformation,&limit,sizeof(limit)));
        CHECK(UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,&jobs[i],sizeof(jobs[i]),NULL,NULL));
        wchar_t cmd[1200];
        int count=swprintf(cmd,1200,L"\"%ls\" --peer %llu %llu %llu %u",exe,
            (unsigned long long)(uintptr_t)offer.inherit[0],(unsigned long long)(uintptr_t)offer.inherit[1],
            (unsigned long long)(uintptr_t)child_notify,i);
        CHECK(count>0&&count<1200);
        STARTUPINFOEXW si={0};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=attrs;
        CHECK(CreateProcessW(exe,cmd,NULL,NULL,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED|
            CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,env,cwd,&si.StartupInfo,&children[i]));
        CHECK(pet_render_host_register(&offer,children[i].hProcess));
        CHECK(CloseHandle(child_notify));CHECK(CloseHandle(notify));
        pet_render_offer_close(&offer);DeleteProcThreadAttributeList(attrs);free(attrs);
        CHECK(ResumeThread(children[i].hThread)==1);CloseHandle(children[i].hThread);++launched;
    }
    unsigned completed=0;
    for(unsigned i=0;i<2;i++)if(children[i].hProcess){
        DWORD exit_code=1;
        CHECK(WaitForSingleObject(children[i].hProcess,30000)==WAIT_OBJECT_0);
        CHECK(GetExitCodeProcess(children[i].hProcess,&exit_code)&&(exit_code==0||exit_code==77));
        if(exit_code==0)++completed;else ++skipped;
        CloseHandle(children[i].hProcess);CloseHandle(jobs[i]);
    }
    if(completed==2){
        /* Exercise the actual overflow retirement API after both peers exit.
         * Zero grace here only; production keeps a 15-second linger. */
        uint64_t start=GetTickCount64();
        pet_render_reap retired=PET_RENDER_REAP_NONE;
        while(retired==PET_RENDER_REAP_NONE&&GetTickCount64()-start<10000u){
            retired=pet_render_host_reap_idle(&host,GetTickCount64(),0);
            if(retired==PET_RENDER_REAP_NONE)Sleep(10);
        }
        CHECK(retired==PET_RENDER_REAP_CLEAN&&!host);
        puts("PASS: drained broker retired and process exit confirmed");
    }else{
        pet_render_host_close(&host);CHECK(!host);
    }
    CHECK(completed+skipped==2u&&launched<=2u);
    if(completed==2)puts("PASS: production broker, two real clients, texture pixel check and negotiated presentation");
    else printf("SKIP: broker GPU unavailable (completed=%u, skipped=%u)\n",completed,skipped);
    return 0;
}
