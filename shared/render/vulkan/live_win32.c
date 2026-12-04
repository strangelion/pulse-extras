#include "live_win32.h"
#include "session_win32.h"
#include "pulse_lens_spv.h"
#include <stdio.h>

/* Only delayed results from a still-valid capture of the same geometry
 * may bridge a newer desktop frame. Exact-generation static frames do
 * not expire. No result can cross a capture session boundary. */
#define LIVE_MAX_DELAY_MS 300u
/* Globally bounded per module: includes pending retirements. Slot owner
 * is acquired atomically; only that owner touches its object pointer.
 * A failed driver cannot cause unbounded allocation or timer growth. */
#define LIVE_LIMIT 4u
typedef struct {volatile LONG owner;struct PulseVkLive *object;} LiveSlot;
static LiveSlot slots[LIVE_LIMIT];
struct PulseVkLive {
    PulseVkDxDevice group;
    PulseVkDxSession session;
    PulseVkLiveFrame submitted,presented;
    unsigned slot,resizing;
    UINT_PTR timer;
    ULONGLONG retired_at;
};
int pulse_vk_live_requested(void){
    WCHAR value[2]={0};
    if(GetEnvironmentVariableW(L"PULSE_SHELF_VULKAN",value,2)==1&&value[0]==L'0')return 0;
    return 1;
}
static int same_view(const PulseVkLiveFrame *a,const PulseVkLiveFrame *b){
    return a->sw==b->sw&&a->sh==b->sh&&a->x==b->x&&a->y==b->y&&a->w==b->w&&a->h==b->h&&
        a->radius==b->radius&&a->crop_left==b->crop_left&&a->crop_top==b->crop_top&&
        a->optics.refraction==b->optics.refraction&&a->optics.blur==b->optics.blur&&
        a->optics.dispersion==b->optics.dispersion&&a->optics.highlight==b->optics.highlight;
}
static int usable(const PulseVkLiveFrame *a,const PulseVkLiveFrame *b,ULONGLONG now){
    return a->generation&&same_view(a,b)&&(a->generation==b->generation||
        (a->generation<b->generation&&now>=b->sampled_at&&now-b->sampled_at<=LIVE_MAX_DELAY_MS));
}
static void note_failure(const char *stage,VkResult result){
    char message[160];
    (void)snprintf(message,sizeof(message),"Pulse Vulkan lens %s (VkResult %d); D3D11 fallback\n",
        stage,(int)result);
    OutputDebugStringA(message);
}
static int dimensions_same(const PulseVkLive *l,const PulseVkLiveFrame *f){
    return l->session.source_width==f->sw&&l->session.source_height==f->sh&&
        l->session.width==f->w&&l->session.height==f->h;
}
static int close_now(PulseVkLive *l){
    if(pulse_vk_session_close(&l->session)!=VK_SUCCESS)return 0;
    if(pulse_vk_session_device_close(&l->group)!=VK_SUCCESS)return 0;
    if(l->timer)KillTimer(NULL,l->timer);
    unsigned i=l->slot;slots[i].object=NULL;
    HeapFree(GetProcessHeap(),0,l);InterlockedExchange(&slots[i].owner,0);
    return 1;
}
static VOID CALLBACK retire_timer(HWND window,UINT msg,UINT_PTR timer,DWORD tick){
    (void)window;(void)msg;(void)tick;
    LONG owner=(LONG)GetCurrentThreadId();
    for(unsigned i=0;i<LIVE_LIMIT;i++){
        if(InterlockedCompareExchange(&slots[i].owner,0,0)!=owner)continue;
        PulseVkLive *l=slots[i].object;
        if(!l||l->timer!=timer)continue;
        if(close_now(l))return;
        if(GetTickCount64()-l->retired_at>=5000u){
            KillTimer(NULL,l->timer);l->timer=0;
            OutputDebugStringW(L"Pulse Vulkan retirement stalled; bounded slot retained\n");
        }
        return;
    }
}
void pulse_vk_live_release(PulseVkLive **live){
    if(!live||!*live)return;
    PulseVkLive *l=*live;*live=NULL;
    if(close_now(l))return;
    /* This is a revoked/closed session: no new input, no result display.
     * Keep the DLL mapped until any deferred callback can no longer run.
     * If a driver never retires, retain only the bounded slot, not the UI.
     * No CPU readback, disk writes, or worker thread. */
    HMODULE module=NULL;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
        (LPCWSTR)(uintptr_t)&retire_timer,&module))return;
    l->retired_at=GetTickCount64();
    l->timer=SetTimer(NULL,0,25,retire_timer);
    if(!l->timer)OutputDebugStringW(L"Pulse Vulkan retirement timer unavailable; bounded slot retained\n");
}
static PulseVkLive *open_live(ID3D11Device *device,const PulseVkLiveFrame *f,int *unsupported){
    LONG owner=(LONG)GetCurrentThreadId();
    unsigned i=0;
    for(;i<LIVE_LIMIT;i++)if(!InterlockedCompareExchange(&slots[i].owner,owner,0))break;
    if(i==LIVE_LIMIT)return NULL;
    PulseVkLive *l=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*l));
    if(!l){InterlockedExchange(&slots[i].owner,0);return NULL;}
    slots[i].object=l;l->slot=i;
    VkResult r=pulse_vk_session_device_open(&l->group,device);
    const char *stage="device open";
    if(r==VK_SUCCESS){
        stage="interop session open";
        r=pulse_vk_session_open(&l->session,&l->group,f->sw,f->sh,f->w,f->h,
            pulse_lens_spv,sizeof(pulse_lens_spv));
    }
    if(r!=VK_SUCCESS){
        note_failure(stage,r);(void)close_now(l);*unsupported=1;return NULL;
    }
    return l;
}
int pulse_vk_live_try(PulseVkLive **live,ID3D11Device *device,ID3D11Texture2D *source,
    ID3D11Texture2D *dest,const PulseVkLiveFrame *f){
    if(!live||!device||!source||!dest||!f)return -1;
    PulseVkLensConfig c={.source_width=f->sw,.source_height=f->sh,.source_stride=f->sw,
        .x=f->x,.y=f->y,.width=f->w,.height=f->h,.radius=f->radius,.optics=f->optics};
    if(!pulse_vk_lens_config_valid(c)){
        if(*live)(*live)->presented.generation=0;
        return 0;
    }
    PulseVkLive *l=*live;
    if(l&&(l->resizing||!dimensions_same(l,f))){
        /* Recycle only the interop session; keep the Vulkan instance/device open
         * so window expand/collapse never stalls the host UI thread. */
        l->resizing=1;
        VkResult cr=pulse_vk_session_close(&l->session);
        if(cr==VK_NOT_READY)return 0;
        if(cr!=VK_SUCCESS){note_failure("session resize close",cr);pulse_vk_live_release(live);return -1;}
        l->submitted=(PulseVkLiveFrame){0};
        l->presented=(PulseVkLiveFrame){0};
        VkResult or=pulse_vk_session_open(&l->session,&l->group,f->sw,f->sh,f->w,f->h,
            pulse_lens_spv,sizeof(pulse_lens_spv));
        if(or!=VK_SUCCESS){note_failure("session resize open",or);pulse_vk_live_release(live);return -1;}
        l->resizing=0;
    }
    if(!l){
        int unsupported=0;
        l=open_live(device,f,&unsupported);*live=l;
        if(!l)return unsupported?-1:0;
    }
    ULONGLONG now=GetTickCount64();
    VkResult r;
    const char *stage="poll";
    if(l->session.state==PULSE_VK_SESSION_PENDING||l->session.state==PULSE_VK_SESSION_OUTPUT){
        if(!same_view(&l->submitted,f))l->submitted.generation=0;
        r=pulse_vk_session_poll(&l->session);
        if(r==VK_NOT_READY)goto present;
        if(r!=VK_SUCCESS)goto failed;
        if(usable(&l->submitted,f,now)){
            stage="copy";
            r=pulse_vk_session_copy(&l->session,dest,0,0);
            if(r==VK_SUCCESS)l->presented=l->submitted;
        }else{
            stage="discard";
            r=pulse_vk_session_discard(&l->session);
        }
        if(r==VK_NOT_READY)goto present;
        if(r!=VK_SUCCESS)goto failed;
    }
    if(l->presented.generation!=f->generation||!same_view(&l->presented,f)){
        stage="submit";
        r=pulse_vk_session_submit(&l->session,source,0,0,c);
        if(r==VK_SUCCESS)l->submitted=*f;
        else if(r!=VK_NOT_READY)goto failed;
    }
present:
    if(usable(&l->presented,f,now))return 1;
    /* A D3D fallback is about to overwrite the caller's output. */
    l->presented.generation=0;
    return 0;
failed:
    note_failure(stage,r);
    pulse_vk_live_release(live);
    return -1;
}
