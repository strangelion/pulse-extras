#include "live_win32.h"
#include "session_win32.h"
#include "pulse_lens_spv.h"
#include <string.h>
/* Globally bounded per module: includes pending retirements. Slot owner
 * is acquired atomically; only that owner touches its object pointer.
 * A failed driver cannot cause unbounded allocation or timer growth. */
#define LIVE_LIMIT 4u
typedef struct {volatile LONG owner;struct PulseVkLive *object;} LiveSlot;
static LiveSlot slots[LIVE_LIMIT];
struct PulseVkLive {
    PulseVkDxDevice group;
    PulseVkDxSession session;
    PulseVkLiveFrame submitted;
    unsigned slot;
    UINT_PTR timer;
    ULONGLONG retired_at;
};
int pulse_vk_live_requested(void){
    WCHAR value[2]={0};
    return GetEnvironmentVariableW(L"PULSE_SHELF_VULKAN",value,2)==1&&value[0]==L'1';
}
static int same(const PulseVkLiveFrame *a,const PulseVkLiveFrame *b){
    return a->sw==b->sw&&a->sh==b->sh&&a->x==b->x&&a->y==b->y&&a->w==b->w&&a->h==b->h&&
        a->radius==b->radius&&a->generation==b->generation&&
        a->optics.refraction==b->optics.refraction&&a->optics.blur==b->optics.blur&&
        a->optics.dispersion==b->optics.dispersion&&a->optics.highlight==b->optics.highlight;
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
    if(r==VK_SUCCESS)r=pulse_vk_session_open(&l->session,&l->group,f->sw,f->sh,f->w,f->h,
        pulse_lens_spv,sizeof(pulse_lens_spv));
    if(r!=VK_SUCCESS){
        (void)close_now(l);*unsupported=1;
        OutputDebugStringW(L"Pulse Vulkan lens unavailable; D3D11 fallback\n");return NULL;
    }
    return l;
}
int pulse_vk_live_try(PulseVkLive **live,ID3D11Device *device,ID3D11Texture2D *source,
    ID3D11Texture2D *dest,const PulseVkLiveFrame *f){
    if(!live||!device||!source||!dest||!f)return -1;
    PulseVkLensConfig c={.source_width=f->sw,.source_height=f->sh,.source_stride=f->sw,
        .x=f->x,.y=f->y,.width=f->w,.height=f->h,.radius=f->radius,.optics=f->optics};
    if(!pulse_vk_lens_config_valid(c))return 0;
    PulseVkLive *l=*live;
    if(l&&!dimensions_same(l,f)){pulse_vk_live_release(live);return 0;}
    if(!l){
        int unsupported=0;
        l=open_live(device,f,&unsupported);*live=l;
        if(!l)return unsupported?-1:0;
    }
    VkResult r;
    if(l->session.state==PULSE_VK_SESSION_PENDING||l->session.state==PULSE_VK_SESSION_OUTPUT){
        r=pulse_vk_session_poll(&l->session);
        if(r==VK_NOT_READY)return 0;
        if(r!=VK_SUCCESS)goto failed;
        if(same(&l->submitted,f)){
            r=pulse_vk_session_copy(&l->session,dest,0,0);
            if(r==VK_SUCCESS)return 1;
            if(r==VK_NOT_READY)return 0;
            goto failed;
        }
        r=pulse_vk_session_discard(&l->session);
        if(r==VK_NOT_READY)return 0;
        if(r!=VK_SUCCESS)goto failed;
    }
    r=pulse_vk_session_submit(&l->session,source,0,0,c);
    if(r==VK_SUCCESS){l->submitted=*f;return 0;}
    if(r==VK_NOT_READY)return 0;
failed:
    pulse_vk_live_release(live);
    OutputDebugStringW(L"Pulse Vulkan lens failed; D3D11 fallback\n");
    return -1;
}
