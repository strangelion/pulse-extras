/* Separate child-to-supervisor telemetry. Never writable through the
 * existing read-only host reaction channel. No command authority. */
#ifndef PULSE_PET_RENDER_STATUS_H
#define PULSE_PET_RENDER_STATUS_H
#include <windows.h>
#include <stdint.h>
enum { PET_RENDER_UNKNOWN=0,PET_RENDER_CPU=1,PET_RENDER_LOCAL=2,PET_RENDER_SHARED=3,PET_RENDER_SHARED_LIGHT=4 };
enum { PET_RENDER_REASON_NONE=0,PET_RENDER_REASON_FORCED=1,PET_RENDER_REASON_INIT=2,
    PET_RENDER_REASON_RUNTIME=3,PET_RENDER_REASON_REBUILD=4,PET_RENDER_REASON_INPUT=5 };
/* Stable error stages; code is the original HRESULT, VkResult or
 * Win32 error (according to the stage), not an inferred driver failure. */
enum {
    PET_GPU_STAGE_WINDOW_STYLE=1,PET_GPU_STAGE_REMOTE=2,PET_GPU_STAGE_ALLOC=3,
    PET_GPU_STAGE_LOAD=4,PET_GPU_STAGE_D3D=5,PET_GPU_STAGE_DXGI=6,
    PET_GPU_STAGE_DCOMP=7,PET_GPU_STAGE_ATTACH=8,PET_GPU_STAGE_REGISTER=9,
    PET_GPU_STAGE_EXPORT=10,PET_GPU_STAGE_DUPLICATE=11,PET_GPU_STAGE_ADMISSION=12,
    PET_GPU_STAGE_WAIT=13,PET_GPU_STAGE_HANDLE=14,PET_GPU_STAGE_IMPORT=15,
    PET_GPU_STAGE_QUEUE=16,PET_GPU_STAGE_FRAME_WAIT=17,PET_GPU_STAGE_ACQUIRE=18,
    PET_GPU_STAGE_PRESENT=19,PET_GPU_STAGE_RELEASE=20,PET_GPU_STAGE_REGION=21,
    PET_GPU_STAGE_LOCAL_DEVICE=22,PET_GPU_STAGE_LOCAL_SCENE=23,PET_GPU_STAGE_LOCAL_FRAME=24,
    PET_GPU_STAGE_LIGHT_DEVICE=25,PET_GPU_STAGE_LIGHT_TARGET=26,PET_GPU_STAGE_LIGHT_BIND=27
};
static inline LONG64 pet_gpu_error(unsigned stage,uint32_t code){
    return (LONG64)(((uint64_t)stage<<32)|code);
}
#define PET_RENDER_INPUT_PASS_FLAG UINT32_C(0x10000)
#define PET_RENDER_INPUT_KNOWN_FLAG UINT32_C(0x20000)
#define PET_RENDER_BUILTIN_SHARED_FLAG UINT32_C(0x40000)
#define PET_RENDER_GAZE_STATIC_FLAG UINT32_C(0x80000)
static inline BOOL pet_render_shared_builtin_light(unsigned status){
    return (status&PET_RENDER_BUILTIN_SHARED_FLAG)&&(status&255u)==PET_RENDER_SHARED_LIGHT;
}
#define PET_RENDER_DIAG_MAGIC UINT32_C(0x31445250)
#define PET_GAZE_LATENCY_BINS 64u
#define PET_GAZE_LATENCY_STEP 16u
/* The last bucket includes all samples >=1008 ms. */
typedef struct {
    uint64_t samples;
    uint32_t p50_ms,p95_ms,p99_ms,reserved;
} pet_gaze_latency;
_Static_assert(sizeof(pet_gaze_latency)==24,"gaze latency report ABI");
static inline unsigned pet_gaze_latency_bucket(DWORD elapsed){
    unsigned bin=elapsed/PET_GAZE_LATENCY_STEP;
    return bin<PET_GAZE_LATENCY_BINS?bin:PET_GAZE_LATENCY_BINS-1u;
}
/* Nearest-rank percentile; return the bucket lower bound, not a
 * fabricated precise measurement. Input counts are bounded by the caller. */
static inline pet_gaze_latency pet_gaze_latency_summary(const uint64_t bins[PET_GAZE_LATENCY_BINS]){
    pet_gaze_latency out={0};
    for(unsigned i=0;i<PET_GAZE_LATENCY_BINS;i++)out.samples+=bins[i];
    if(!out.samples)return out;
    const uint64_t r50=(out.samples*50u+99u)/100u,r95=(out.samples*95u+99u)/100u,r99=(out.samples*99u+99u)/100u;
    uint64_t seen=0;
    for(unsigned i=0;i<PET_GAZE_LATENCY_BINS;i++){
        uint64_t next=seen+bins[i];
        if(seen<r50&&next>=r50)out.p50_ms=i*PET_GAZE_LATENCY_STEP;
        if(seen<r95&&next>=r95)out.p95_ms=i*PET_GAZE_LATENCY_STEP;
        if(seen<r99&&next>=r99)out.p99_ms=i*PET_GAZE_LATENCY_STEP;
        seen=next;
    }
    return out;
}
typedef struct {
    uint32_t magic;
    volatile LONG status; /* mode low 8, reason next 8 */
    volatile LONG64 frames,failure;
    volatile LONG gaze_bins[PET_GAZE_LATENCY_BINS]; /* single child writer */
} pet_render_diag;
typedef struct {
    uint32_t unknown,cpu,local,shared;
    uint32_t forced,init_failed,runtime_failed,rebuild,input;
    uint32_t broker_active,broker_available,rate_samples,rate_x10,reserved;
    uint64_t frames,dispatches,sprites,hits,uploads;
} pet_render_summary;
_Static_assert(sizeof(pet_render_diag)==280,"private diagnostic map ABI");
_Static_assert(sizeof(pet_render_summary)==96,"diagnostic summary ABI");
typedef struct {
    uint64_t native_id,frames;
    uint32_t status,rate_x10; /* UINT32_MAX rate = unsampled */
    uint64_t failure;
} pet_render_row;
_Static_assert(sizeof(pet_render_row)==32,"render row v2 ABI");
#define PET_RENDER_ROW_V1_BYTES 24u
/* Optional service measurements, separate from the established summary ABI. */
typedef struct {
    uint64_t private_bytes,working_set_bytes,gpu_reserved_bytes;
    uint32_t flags,active_slots,paused_slots,light_slots;
} pet_render_metrics;
_Static_assert(sizeof(pet_render_metrics)==40,"render metrics ABI");
#define PET_RENDER_METRICS_MEMORY 1u
#define PET_RENDER_METRICS_GPU 2u
static inline void pet_render_gaze_latency_note(pet_render_diag *d,BOOL valid,DWORD stamp){
    if(!valid||!d||d->magic!=PET_RENDER_DIAG_MAGIC)return;
    unsigned bin=pet_gaze_latency_bucket((DWORD)GetTickCount64()-stamp);
    /* Only the owner thread writes. Saturate rather than wrap. */
    if(d->gaze_bins[bin]<INT32_MAX)InterlockedIncrement(&d->gaze_bins[bin]);
}
static inline void pet_render_failure(pet_render_diag *d,unsigned stage,uint32_t code){
    if(d&&d->magic==PET_RENDER_DIAG_MAGIC)
        InterlockedExchange64(&d->failure,pet_gpu_error(stage,code));
}
static inline void pet_render_note(pet_render_diag *d,unsigned mode,unsigned reason){
    if(!d||d->magic!=PET_RENDER_DIAG_MAGIC)return;
    InterlockedIncrement64(&d->frames);
    LONG flags=InterlockedCompareExchange(&d->status,0,0)&(PET_RENDER_INPUT_PASS_FLAG|PET_RENDER_BUILTIN_SHARED_FLAG|PET_RENDER_GAZE_STATIC_FLAG);
    InterlockedExchange(&d->status,(LONG)(mode|(reason<<8)|flags|PET_RENDER_INPUT_KNOWN_FLAG));
}
static inline void pet_render_gaze_note(pet_render_diag *d,BOOL active){
    if(!d||d->magic!=PET_RENDER_DIAG_MAGIC)return;
    LONG status=InterlockedCompareExchange(&d->status,0,0);
    if(active&&!(status&PET_RENDER_GAZE_STATIC_FLAG))InterlockedOr(&d->status,PET_RENDER_GAZE_STATIC_FLAG);
    else if(!active&&(status&PET_RENDER_GAZE_STATIC_FLAG))InterlockedAnd(&d->status,~(LONG)PET_RENDER_GAZE_STATIC_FLAG);
}
static inline void pet_render_input_note(pet_render_diag *d,BOOL pass){
    if(!d||d->magic!=PET_RENDER_DIAG_MAGIC)return;
    LONG status=InterlockedCompareExchange(&d->status,0,0);
    InterlockedExchange(&d->status,(status&(0xffff|PET_RENDER_BUILTIN_SHARED_FLAG|PET_RENDER_GAZE_STATIC_FLAG))|PET_RENDER_INPUT_KNOWN_FLAG|
        (pass?PET_RENDER_INPUT_PASS_FLAG:0));
}
#endif
