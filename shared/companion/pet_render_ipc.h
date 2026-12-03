/* Private, fixed-size transport. Only the supervisor and broker share
 * the registration block; a pet sees only its own mailbox and wake event.
 * No named objects, PIDs, paths, or client-supplied pointers. */
#ifndef PULSE_PET_RENDER_IPC_H
#define PULSE_PET_RENDER_IPC_H
#include "pet_surface_win32.h"
#define PET_RENDER_SLOTS 63u
#define PET_RENDER_CONTROL_VERSION 3u /* private completion notification handle */
#define PET_RENDER_BROKER_COMMIT_MIB 128u
_Static_assert(PET_RENDER_SLOTS+1u<=MAXIMUM_WAIT_OBJECTS,"bounded broker wait set");
#define PET_RENDER_MAGIC UINT32_C(0x31524750)
enum { PET_RENDER_FREE=0, PET_RENDER_REGISTERED=1 };
enum { PET_RENDER_TEXTURE=0, PET_RENDER_COMPOSITION=1 };
enum { PET_RENDER_WAIT=0,PET_RENDER_IDLE=1,PET_RENDER_REQUEST=2,
    PET_RENDER_BUSY=3,PET_RENDER_FRAME=4,PET_RENDER_ACK=5,PET_RENDER_FAILED=6,PET_RENDER_PAUSED=7 };
enum { PET_RENDER_ACTIVE=0,PET_RENDER_CANCEL=1,PET_RENDER_RECYCLE=2,PET_RENDER_DOWNGRADE=3 };
typedef struct {
    volatile LONG state;
    uint32_t present_preference; /* supervisor-owned, not from child */
    uint64_t mapping,process,notify; /* supervisor duplicates EVENT_MODIFY_STATE only */
} pet_render_registration;
typedef struct {
    uint32_t magic,version;
    volatile LONG shutdown,availability;
    volatile LONG64 dispatches,sprites,hits,uploads,gpu_reserved_bytes;
    volatile LONG active_slots,paused_slots,light_slots,metrics_ready;
    pet_render_registration slots[PET_RENDER_SLOTS];
} pet_render_control;
typedef struct {
    volatile LONG state,cancel;
    uint32_t magic,width,height,opacity;
    uint32_t present_mode; /* immutable after IDLE publication */
    LUID adapter;
    volatile LONG64 texture,failure;
    uint8_t rgba[PET_FRAME_BYTES];
    volatile LONG notify_ready; /* broker-owned; never a handle or command */
} pet_render_mailbox;
_Static_assert(offsetof(pet_render_mailbox,texture)%8==0,"atomic texture handle");
static inline LONG pet_render_read(volatile LONG *value){
    /* Read-only acquire, not a locked RMW on each mailbox cache line.
     * Publishers still use InterlockedExchange/CAS. */
#if defined(__clang__) || defined(__GNUC__)
    return __atomic_load_n(value,__ATOMIC_ACQUIRE);
#else
    return InterlockedCompareExchange(value,0,0);
#endif
}
/* The mailbox is authoritative. An auto-reset notification is only a
 * wake hint; coalesced notifications do not lose a state transition. */
static inline void pet_render_publish_state(pet_render_mailbox *box,HANDLE notify,LONG state){
    InterlockedExchange(&box->state,state);
    if(notify&&!SetEvent(notify))InterlockedExchange(&box->notify_ready,0);
}
static inline BOOL pet_render_size(unsigned w,unsigned h){
    return w>=PET_FRAME_WIDTH/2&&w<=PET_FRAME_WIDTH*2&&
        h>=PET_FRAME_HEIGHT/2&&h<=PET_FRAME_HEIGHT*2;
}
/* One bit per registration. A snapshot is advisory: submission still
 * rechecks process, cancellation, state and bridge before acquiring it. */
static inline uint64_t pet_render_slot_bit(unsigned slot){
    return slot<PET_RENDER_SLOTS?UINT64_C(1)<<slot:0;
}
/* Keep first-frame, local GPU and small-group waits unchanged.
 * Stable shared-light consumers need only sample completion; messages
 * and stop/state events continue to wake immediately. */
static inline DWORD pet_render_peer_poll_ms(BOOL stable_light,unsigned population){
    if(!stable_light||population<=32u)return 8u;
    return population<=64u?16u:24u;
}
/* Keep a bounded watchdog for broker exit, missing notifications and
 * drivers that do not support shared-light presentation. */
static inline DWORD pet_render_completion_poll_ms(BOOL stable_light,BOOL notified,unsigned population){
    return stable_light&&notified?64u:pet_render_peer_poll_ms(stable_light,population);
}
/* Diagnostics are sampled by the manager, not consumed by the render
 * protocol. Publish at most once per 100 ms while busy; flush before an
 * unbounded wait so the final idle snapshot cannot remain stale. */
static inline BOOL pet_render_metrics_due(uint64_t now,uint64_t last,BOOL published,DWORD wait_ms){
    return !published||now<last||now-last>=100u||wait_ms==INFINITE;
}
/* Exact cache tile identity within one pinned compute batch. The source
 * atlas coordinates identify an already byte-compared, pinned cache cell.
 * Size and opacity are part of the output identity. */
typedef struct {
    uint32_t atlas_x,atlas_y,width,height,opacity;
} pet_render_tile_key;
static inline unsigned pet_render_tile_find(const pet_render_tile_key *keys,unsigned count,pet_render_tile_key key){
    for(unsigned i=0;i<count;i++)
        if(keys[i].atlas_x==key.atlas_x&&keys[i].atlas_y==key.atlas_y&&
           keys[i].width==key.width&&keys[i].height==key.height&&keys[i].opacity==key.opacity)return i;
    return count;
}
/* Unrelated broker wakes must not retry a backpressured flip queue early.
 * Bound the retry by the same existing 8 ms policy. */
static inline DWORD pet_render_retry_wait(uint64_t now,uint64_t retry_at){
    if(now>=retry_at)return 0;
    uint64_t remaining=retry_at-now;
    return remaining>8u?8u:(DWORD)remaining;
}
/* Advance only on successful submission, past the final selected slot.
 * Wakeups, fence polls and empty batches do not consume a turn. */
static inline unsigned pet_render_next_cursor(unsigned last){
    return (last+1u)%PET_RENDER_SLOTS;
}
/* Four ordinary cells fit the compact 2x2 scene. Larger requested
 * surfaces use the original maximum 2x2 arrangement of 200% cells.
 * Once expanded, keep capacity until broker exit to avoid resize churn. */
static inline unsigned pet_render_batch_factor(unsigned current,unsigned w,unsigned h){
    if(current>=4u)return 4u;
    return w>PET_FRAME_WIDTH||h>PET_FRAME_HEIGHT?4u:2u;
}
/* Only the serialized host producer selects registrations. A paused
 * registration still owns a slot. The broker alone retires slots. */
static inline unsigned pet_render_free_slot(pet_render_control *control){
    if(!control)return PET_RENDER_SLOTS;
    unsigned slot=0;
    while(slot<PET_RENDER_SLOTS&&pet_render_read(&control->slots[slot].state)!=PET_RENDER_FREE)++slot;
    return slot;
}
/* A free slot is not proof of an empty broker. Check every registration,
 * including paused clients and registrations not yet admitted by the GPU. */
static inline BOOL pet_render_registrations_empty(pet_render_control *control){
    if(!control)return FALSE;
    for(unsigned i=0;i<PET_RENDER_SLOTS;i++)
        if(pet_render_read(&control->slots[i].state)!=PET_RENDER_FREE)return FALSE;
    return TRUE;
}
/* Only the authenticated child changes dimensions, and only after the
 * broker has drained and acknowledged release of the prior generation. */
static inline BOOL pet_render_resume(pet_render_mailbox *box,unsigned w,unsigned h){
    if(!box||box->magic!=PET_RENDER_MAGIC||!pet_render_size(w,h)||
       pet_render_read(&box->state)!=PET_RENDER_PAUSED||
       (pet_render_read(&box->cancel)!=PET_RENDER_RECYCLE&&
        pet_render_read(&box->cancel)!=PET_RENDER_DOWNGRADE))return FALSE;
    box->width=w;box->height=h;
    InterlockedExchange64(&box->failure,0);
    InterlockedExchange(&box->cancel,PET_RENDER_ACTIVE);
    InterlockedExchange(&box->state,PET_RENDER_WAIT);
    return TRUE;
}
int pet_render_broker_run(HANDLE mapping,HANDLE wake);
#endif
