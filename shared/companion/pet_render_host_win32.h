#ifndef PULSE_PET_RENDER_HOST_WIN32_H
#define PULSE_PET_RENDER_HOST_WIN32_H
#include "pet_render_ipc.h"
#include "pet_render_status.h"
typedef struct pet_render_host pet_render_host;
/* Invoke while the same executable is pinned and independently verified.
 * The host never loads the GPU driver. */
pet_render_host *pet_render_host_open(const wchar_t *image,wchar_t *env,const wchar_t *cwd);
void pet_render_host_close(pet_render_host **host);
void pet_render_host_summary(pet_render_host *host,pet_render_summary *out);
void pet_render_host_metrics(pet_render_host *host,pet_render_metrics *out);
/* -1 dead/invalid, otherwise PET_RENDER_WAIT/IDLE/FAILED. */
int pet_render_host_availability(pet_render_host *host);
/* True only for a healthy, ready broker with every registration occupied. */
BOOL pet_render_host_full(pet_render_host *host);
/* Owner-thread, nonblocking retirement for an overflow service.
 * NONE retains ownership and reservation; CLEAN permits future recreation;
 * FAILED has confirmed exit but must not restart during this session. */
typedef enum {
    PET_RENDER_REAP_NONE=0,PET_RENDER_REAP_CLEAN=1,PET_RENDER_REAP_FAILED=2
} pet_render_reap;
pet_render_reap pet_render_host_reap_idle(pet_render_host **host,uint64_t now,uint64_t idle_ms);
typedef struct {
    pet_render_host *host;
    HANDLE mapping,inherit[2];
    HANDLE notify; /* borrowed auto-reset child wake event; optional */
    unsigned slot,present_preference;
} pet_render_offer;
int pet_render_host_offer(pet_render_host *host,pet_render_offer *offer,unsigned scale);
int pet_render_host_offer_mode(pet_render_host *host,pet_render_offer *offer,unsigned scale,unsigned preference);
int pet_render_host_register(pet_render_offer *offer,HANDLE child);
void pet_render_offer_close(pet_render_offer *offer);
#endif
