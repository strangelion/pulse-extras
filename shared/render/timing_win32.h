/* Owner-thread, nonblocking D3D11 timestamp queries. No Flush, waits or
 * CPU/GPU synchronization in a host paint. All query objects are bounded. */
#ifndef PULSE_RENDER_TIMING_WIN32_H
#define PULSE_RENDER_TIMING_WIN32_H
#include <d3d11.h>
#include "policy.h"
#define PULSE_GPU_TIMING_SLOTS 4u
typedef struct {
    ID3D11Query *disjoint,*start,*end;
    uint32_t pending,quality,warm;
    uint64_t sequence;
} PulseGpuTimingSlot;
typedef struct {
    PulseGpuTimingSlot slots[PULSE_GPU_TIMING_SLOTS];
    uint32_t active,disabled;
    uint64_t sequence,samples,discarded,last_us,max_us,last_sample_ms;
} PulseGpuTiming;
static inline void pulse_gpu_timing_dispose(PulseGpuTiming *t){
    for(unsigned i=0;i<PULSE_GPU_TIMING_SLOTS;i++){
        PulseGpuTimingSlot *s=&t->slots[i];
        if(s->disjoint)s->disjoint->lpVtbl->Release(s->disjoint);
        if(s->start)s->start->lpVtbl->Release(s->start);
        if(s->end)s->end->lpVtbl->Release(s->end);
    }
    *t=(PulseGpuTiming){0};
}
static inline int pulse_gpu_timing_start(PulseGpuTiming *t,ID3D11Device *device,ID3D11DeviceContext *ctx,uint32_t quality){
    if(t->disabled||t->active)return 0;
    for(unsigned i=0;i<PULSE_GPU_TIMING_SLOTS;i++){
        PulseGpuTimingSlot *s=&t->slots[i];if(s->pending)continue;
        if(!s->disjoint){
            D3D11_QUERY_DESC desc={D3D11_QUERY_TIMESTAMP_DISJOINT,0};
            if(FAILED(device->lpVtbl->CreateQuery(device,&desc,&s->disjoint)))goto failed;
            desc.Query=D3D11_QUERY_TIMESTAMP;
            if(FAILED(device->lpVtbl->CreateQuery(device,&desc,&s->start))||
               FAILED(device->lpVtbl->CreateQuery(device,&desc,&s->end)))goto failed;
        }
        s->quality=quality;t->active=i+1;
        ctx->lpVtbl->Begin(ctx,(ID3D11Asynchronous *)s->disjoint);
        ctx->lpVtbl->End(ctx,(ID3D11Asynchronous *)s->start);
        return 1;
    }
    return 0; /* GPU busy: skip telemetry instead of waiting */
failed:
    pulse_gpu_timing_dispose(t);t->disabled=1;return 0;
}
static inline void pulse_gpu_timing_finish(PulseGpuTiming *t,ID3D11DeviceContext *ctx,int warm){
    if(!t->active)return;
    PulseGpuTimingSlot *s=&t->slots[t->active-1];
    ctx->lpVtbl->End(ctx,(ID3D11Asynchronous *)s->end);
    ctx->lpVtbl->End(ctx,(ID3D11Asynchronous *)s->disjoint);
    s->warm=warm!=0;s->sequence=++t->sequence;s->pending=1;t->active=0;
}
/* Poll oldest only; no out-of-order pressure accounting. Disjoint,
 * zero-frequency and obsolete quality samples cannot influence budget. */
static inline int pulse_gpu_timing_poll(PulseGpuTiming *t,ID3D11DeviceContext *ctx,uint32_t quality,uint64_t now,uint64_t *us){
    if(t->disabled)return 0;
    PulseGpuTimingSlot *s=NULL;
    for(unsigned i=0;i<PULSE_GPU_TIMING_SLOTS;i++)if(t->slots[i].pending&&(!s||t->slots[i].sequence<s->sequence))s=&t->slots[i];
    if(!s)return 0;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d={0};UINT64 start=0,end=0;
    HRESULT hr=ctx->lpVtbl->GetData(ctx,(ID3D11Asynchronous *)s->disjoint,&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if(hr==S_FALSE)return 0;if(FAILED(hr))goto failed;
    hr=ctx->lpVtbl->GetData(ctx,(ID3D11Asynchronous *)s->start,&start,sizeof(start),D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if(hr==S_FALSE)return 0;if(FAILED(hr))goto failed;
    hr=ctx->lpVtbl->GetData(ctx,(ID3D11Asynchronous *)s->end,&end,sizeof(end),D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if(hr==S_FALSE)return 0;if(FAILED(hr))goto failed;
    s->pending=0;
    uint64_t elapsed=pulse_render_timestamp_us(start,end,d.Frequency,d.Disjoint);
    if(!elapsed){pulse_render_inc(&t->discarded);return 0;}
    pulse_render_inc(&t->samples);t->last_us=elapsed;t->last_sample_ms=now;
    if(elapsed>t->max_us)t->max_us=elapsed;
    if(s->warm&&s->quality==quality){*us=elapsed;return 1;}
    return 0;
failed:
    t->disabled=1;return 0;
}
#endif
