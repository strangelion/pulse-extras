#include "pet_render_host_win32.h"
#include "../process/job_win32.h"
#include "../process/metrics_win32.h"
#include <stdlib.h>
#include <wchar.h>
struct pet_render_host {
    HANDLE job,process,mapping,wake;
    pet_render_control *control;
    uint64_t idle_since,shutdown_since;
    BOOL idle_armed,closing,forced;
};
void pet_render_host_close(pet_render_host **ptr){
    if(!ptr||!*ptr)return;
    pet_render_host *h=*ptr;
    if(h->control&&h->process&&h->wake){
        InterlockedExchange(&h->control->shutdown,1);SetEvent(h->wake);
        (void)WaitForSingleObject(h->process,200);
    }
    if(h->job)CloseHandle(h->job); /* forced containment if normal exit did not drain */
    if(h->process)CloseHandle(h->process);
    if(h->control)UnmapViewOfFile(h->control);
    if(h->mapping)CloseHandle(h->mapping);
    if(h->wake)CloseHandle(h->wake);
    free(h);*ptr=NULL;
}
pet_render_host *pet_render_host_open(const wchar_t *image,wchar_t *env,const wchar_t *cwd){
    pet_render_host *h=calloc(1,sizeof(*h));if(!h)return NULL;
    HANDLE inherited[2]={0};PROCESS_INFORMATION child={0};
    LPPROC_THREAD_ATTRIBUTE_LIST attrs=NULL;BOOL initialized=FALSE,ok=FALSE;
    h->job=CreateJobObjectW(NULL,NULL);
    h->mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,sizeof(pet_render_control),NULL);
    h->wake=CreateEventW(NULL,FALSE,FALSE,NULL);
    if(!h->job||!h->mapping||!h->wake||
       !pulse_job_configure(h->job,1,128u*1024u*1024u,128u*1024u*1024u))goto done;
    h->control=MapViewOfFile(h->mapping,FILE_MAP_WRITE,0,0,sizeof(*h->control));
    if(!h->control)goto done;
    h->control->magic=PET_RENDER_MAGIC;h->control->version=PET_RENDER_CONTROL_VERSION;
    if(!DuplicateHandle(GetCurrentProcess(),h->mapping,GetCurrentProcess(),&inherited[0],SECTION_MAP_READ|SECTION_MAP_WRITE,TRUE,0)||
       !DuplicateHandle(GetCurrentProcess(),h->wake,GetCurrentProcess(),&inherited[1],SYNCHRONIZE,TRUE,0))goto done;
    SIZE_T size=0;InitializeProcThreadAttributeList(NULL,2,0,&size);
    if(!size||size>65536u)goto done;
    attrs=malloc(size);
    if(!attrs||!InitializeProcThreadAttributeList(attrs,2,0,&size))goto done;
    initialized=TRUE;
    if(!UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,sizeof(inherited),NULL,NULL)||
       !UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,&h->job,sizeof(h->job),NULL,NULL))goto done;
    wchar_t command[1200];
    int n=swprintf(command,1200,L"\"%ls\" --render-broker %llu %llu",image,
        (unsigned long long)(uintptr_t)inherited[0],(unsigned long long)(uintptr_t)inherited[1]);
    if(n<=0||n>=1200)goto done;
    STARTUPINFOEXW si={0};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=attrs;
    if(!CreateProcessW(image,command,NULL,NULL,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED|
        CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,env,cwd,&si.StartupInfo,&child))goto done;
    h->process=child.hProcess;
    BOOL contained=FALSE;
    if(!IsProcessInJob(h->process,h->job,&contained)||!contained||ResumeThread(child.hThread)!=1)goto done;
    ok=TRUE;
done:
    if(child.hThread)CloseHandle(child.hThread);
    if(initialized)DeleteProcThreadAttributeList(attrs);
    free(attrs);
    for(unsigned i=0;i<2;i++)if(inherited[i])CloseHandle(inherited[i]);
    if(!ok){
        if(h->process)(void)TerminateProcess(h->process,2);
        pet_render_host_close(&h);
    }
    return h;
}
void pet_render_offer_close(pet_render_offer *o){
    if(!o)return;
    for(unsigned i=0;i<2;i++)if(o->inherit[i])CloseHandle(o->inherit[i]);
    if(o->mapping)CloseHandle(o->mapping);
    *o=(pet_render_offer){0};
}
int pet_render_host_offer_mode(pet_render_host *h,pet_render_offer *o,unsigned scale,unsigned preference){
    if(!h||h->closing||!o||o->mapping||preference>PET_RENDER_COMPOSITION||scale<PET_MIN_SCALE||scale>PET_MAX_SCALE||
       WaitForSingleObject(h->process,0)!=WAIT_TIMEOUT||
       pet_render_read(&h->control->availability)==PET_RENDER_FAILED)return 0;
    unsigned slot=pet_render_free_slot(h->control);
    if(slot==PET_RENDER_SLOTS)return 0;
    o->mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,sizeof(pet_render_mailbox),NULL);
    if(!o->mapping)return 0;
    pet_render_mailbox *box=MapViewOfFile(o->mapping,FILE_MAP_WRITE,0,0,sizeof(*box));
    if(!box)goto fail;
    box->magic=PET_RENDER_MAGIC;box->width=PET_FRAME_WIDTH*scale/100u;box->height=PET_FRAME_HEIGHT*scale/100u;
    UnmapViewOfFile(box);
    if(!DuplicateHandle(GetCurrentProcess(),o->mapping,GetCurrentProcess(),&o->inherit[0],SECTION_MAP_READ|SECTION_MAP_WRITE,TRUE,0)||
       !DuplicateHandle(GetCurrentProcess(),h->wake,GetCurrentProcess(),&o->inherit[1],EVENT_MODIFY_STATE,TRUE,0))goto fail;
    o->host=h;o->slot=slot;o->present_preference=preference;return 1;
fail:
    pet_render_offer_close(o);return 0;
}
int pet_render_host_offer(pet_render_host *h,pet_render_offer *o,unsigned scale){
    return pet_render_host_offer_mode(h,o,scale,PET_RENDER_TEXTURE);
}
static void close_remote(HANDLE process,HANDLE remote){
    HANDLE local=NULL;
    if(remote&&DuplicateHandle(process,remote,GetCurrentProcess(),&local,0,FALSE,DUPLICATE_SAME_ACCESS|DUPLICATE_CLOSE_SOURCE))
        CloseHandle(local);
}
int pet_render_host_register(pet_render_offer *o,HANDLE child){
    if(!o||!o->host||!o->mapping||!child)return 0;
    pet_render_host *h=o->host;
    pet_render_registration *slot=&h->control->slots[o->slot];
    HANDLE remote_map=NULL,remote_child=NULL,remote_notify=NULL;
    if(h->closing||pet_render_read(&slot->state)!=PET_RENDER_FREE||
       WaitForSingleObject(h->process,0)!=WAIT_TIMEOUT||
       !DuplicateHandle(GetCurrentProcess(),o->mapping,h->process,&remote_map,SECTION_MAP_READ|SECTION_MAP_WRITE,FALSE,0)||
       !DuplicateHandle(GetCurrentProcess(),child,h->process,&remote_child,PROCESS_DUP_HANDLE|SYNCHRONIZE,FALSE,0)){
        close_remote(h->process,remote_map);close_remote(h->process,remote_child);
        pet_render_mailbox *box=MapViewOfFile(o->mapping,FILE_MAP_WRITE,0,0,sizeof(*box));
        if(box){
            InterlockedExchange64(&box->failure,pet_gpu_error(PET_GPU_STAGE_REGISTER,ERROR_GEN_FAILURE));
            InterlockedExchange(&box->state,PET_RENDER_FAILED);UnmapViewOfFile(box);
        }
        if(o->notify)SetEvent(o->notify);
        return 0;
    }
    /* An unavailable optional event leaves the original polling path intact.
     * Never duplicate the stop event or pass a child-supplied handle. */
    if(o->notify&&!DuplicateHandle(GetCurrentProcess(),o->notify,h->process,&remote_notify,
        EVENT_MODIFY_STATE,FALSE,0))remote_notify=NULL;
    slot->notify=(uint64_t)(uintptr_t)remote_notify;
    slot->mapping=(uint64_t)(uintptr_t)remote_map;slot->process=(uint64_t)(uintptr_t)remote_child;
    slot->present_preference=o->present_preference;
    h->idle_armed=FALSE; /* even if a short-lived client retires before next sample */
    InterlockedExchange(&slot->state,PET_RENDER_REGISTERED);
    SetEvent(h->wake);return 1;
}

void pet_render_host_summary(pet_render_host *h,pet_render_summary *out){
    if(!h||!out)return;
    /* Reservation persists while supervisor owns the service job,
       including a failed broker that has not yet been reaped. */
    out->reserved=PET_RENDER_BROKER_COMMIT_MIB;
    if(!h->control||WaitForSingleObject(h->process,0)!=WAIT_TIMEOUT)return;
    out->broker_active=1;
    out->broker_available=pet_render_read(&h->control->availability)==PET_RENDER_IDLE;
    out->dispatches=(uint64_t)InterlockedCompareExchange64(&h->control->dispatches,0,0);
    out->sprites=(uint64_t)InterlockedCompareExchange64(&h->control->sprites,0,0);
    out->hits=(uint64_t)InterlockedCompareExchange64(&h->control->hits,0,0);
    out->uploads=(uint64_t)InterlockedCompareExchange64(&h->control->uploads,0,0);
}

int pet_render_host_availability(pet_render_host *h){
    if(!h||!h->control||WaitForSingleObject(h->process,0)!=WAIT_TIMEOUT)return -1;
    return (int)pet_render_read(&h->control->availability);
}

BOOL pet_render_host_full(pet_render_host *h){
    return h&&!h->closing&&pet_render_host_availability(h)==PET_RENDER_IDLE&&
        pet_render_free_slot(h->control)==PET_RENDER_SLOTS;
}

pet_render_reap pet_render_host_reap_idle(pet_render_host **ptr,uint64_t now,uint64_t idle_ms){
    if(!ptr||!*ptr)return PET_RENDER_REAP_NONE;
    pet_render_host *h=*ptr;
    DWORD state=WaitForSingleObject(h->process,0);
    if(state==WAIT_OBJECT_0){
        DWORD code=1;
        BOOL clean=h->closing&&!h->forced&&GetExitCodeProcess(h->process,&code)&&code==0;
        pet_render_host_close(ptr); /* already signaled; no blocking wait */
        return clean?PET_RENDER_REAP_CLEAN:PET_RENDER_REAP_FAILED;
    }
    if(state!=WAIT_TIMEOUT)return PET_RENDER_REAP_NONE;
    if(h->closing){
        /* Keep the reservation until a later poll confirms actual exit.
         * Retry a failed termination request, never recreate prematurely. */
        if(!h->forced&&now>=h->shutdown_since&&now-h->shutdown_since>=5000u){
            if(TerminateJobObject(h->job,2))h->forced=TRUE;
        }
        return PET_RENDER_REAP_NONE;
    }
    if(pet_render_host_availability(h)!=PET_RENDER_IDLE||
       !pet_render_registrations_empty(h->control)){
        h->idle_armed=FALSE;
        return PET_RENDER_REAP_NONE;
    }
    if(!h->idle_armed||now<h->idle_since){
        h->idle_since=now;h->idle_armed=TRUE;
    }
    if(now-h->idle_since<idle_ms)return PET_RENDER_REAP_NONE;
    /* No concurrent producer: the supervisor owns all offers and polls.
     * Once closing, reject all new offers and registrations. */
    h->closing=TRUE;h->shutdown_since=now;
    InterlockedExchange(&h->control->shutdown,1);SetEvent(h->wake);
    return PET_RENDER_REAP_NONE;
}

void pet_render_host_metrics(pet_render_host *h,pet_render_metrics *out){
    if(!h||!out||!h->control||WaitForSingleObject(h->process,0)!=WAIT_TIMEOUT)return;
    pulse_process_metrics sample={0};
    if(pulse_process_sample(h->process,&sample)){
        out->private_bytes=sample.private_bytes;out->working_set_bytes=sample.working_set_bytes;
        out->flags|=PET_RENDER_METRICS_MEMORY;
    }
    if(pet_render_read(&h->control->metrics_ready)){
        out->gpu_reserved_bytes=(uint64_t)InterlockedCompareExchange64(&h->control->gpu_reserved_bytes,0,0);
        out->active_slots=(uint32_t)pet_render_read(&h->control->active_slots);
        out->paused_slots=(uint32_t)pet_render_read(&h->control->paused_slots);
        out->light_slots=(uint32_t)pet_render_read(&h->control->light_slots);
        out->flags|=PET_RENDER_METRICS_GPU;
    }
}
