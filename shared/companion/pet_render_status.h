/* Separate child-to-supervisor telemetry. Never writable through the
 * existing read-only host reaction channel. No command authority. */
#ifndef PULSE_PET_RENDER_STATUS_H
#define PULSE_PET_RENDER_STATUS_H
#include <windows.h>
#include <stdint.h>
enum { PET_RENDER_UNKNOWN=0,PET_RENDER_CPU=1,PET_RENDER_LOCAL=2,PET_RENDER_SHARED=3 };
enum { PET_RENDER_REASON_NONE=0,PET_RENDER_REASON_FORCED=1,PET_RENDER_REASON_INIT=2,
    PET_RENDER_REASON_RUNTIME=3,PET_RENDER_REASON_REBUILD=4,PET_RENDER_REASON_INPUT=5 };
#define PET_RENDER_DIAG_MAGIC UINT32_C(0x31445250)
typedef struct {
    uint32_t magic;
    volatile LONG status; /* mode low 8, reason next 8 */
    volatile LONG64 frames;
} pet_render_diag;
typedef struct {
    uint32_t unknown,cpu,local,shared;
    uint32_t forced,init_failed,runtime_failed,rebuild,input;
    uint32_t broker_active,broker_available,rate_samples,rate_x10,reserved;
    uint64_t frames,dispatches,sprites,hits,uploads;
} pet_render_summary;
_Static_assert(sizeof(pet_render_diag)==16,"diagnostic map ABI");
_Static_assert(sizeof(pet_render_summary)==96,"diagnostic summary ABI");
typedef struct {
    uint64_t native_id,frames;
    uint32_t status,rate_x10; /* UINT32_MAX rate = unsampled */
} pet_render_row;
_Static_assert(sizeof(pet_render_row)==24,"render row ABI");
static inline void pet_render_note(pet_render_diag *d,unsigned mode,unsigned reason){
    if(!d||d->magic!=PET_RENDER_DIAG_MAGIC)return;
    InterlockedIncrement64(&d->frames);
    InterlockedExchange(&d->status,(LONG)(mode|(reason<<8)));
}
#endif
