#ifndef PULSE_PET_STATE_WIN32_H
#define PULSE_PET_STATE_WIN32_H
#include "pet_surface_win32.h"

/* Private inherited reaction channel. The first aligned LONG retains V1
 * semantics; optional V2 policy word is a bounded group population hint.
 * Upper 27 bits of the reaction word are a nonzero generation, low 4 bits are an
 * explicit stable reaction code. High bit is reserved. One serialized
 * writer, one reader; no pointers, strings, paths or unbounded queue.
 * The reader maps FILE_MAP_READ only. Windows aligned 32-bit reads are
 * atomic; the writer publishes with InterlockedExchange before SetEvent. */
enum {
    PET_STATE_IDLE = 0, PET_STATE_THINKING = 1, PET_STATE_WORKING = 2,
    PET_STATE_EDITING = 3, PET_STATE_RUNNING = 4, PET_STATE_TESTING = 5,
    PET_STATE_WAITING = 6, PET_STATE_WAVING = 7, PET_STATE_SUCCESS = 8,
    PET_STATE_ERROR = 9, PET_STATE_CELEBRATING = 10,
    PET_STATE_HIDE = 11, PET_STATE_SHOW = 12,
    PET_STATE_INPUT_PASS = 13, PET_STATE_INPUT_RESTORE = 14
};
#define PET_STATE_MAX_GENERATION 0x07ffffffu
#define PET_STATE_POLICY_WORDS 2u
#define PET_STATE_CURSOR_WORDS 7u
#define PET_STATE_CURSOR_MAX_AGE_MS 350u
#define PET_STATE_POPULATION_MAX 128u

static inline BOOL pet_state_valid(DWORD word) {
    return (word >> 4) >= 1 && (word >> 4) <= PET_STATE_MAX_GENERATION &&
        (word & 15u) <= PET_STATE_INPUT_RESTORE;
}

static inline DWORD pet_state_read(const volatile LONG *slot) {
    return (DWORD)*slot;
}

/* V3: one serialized writer, read-only readers. An odd sequence means
 * publication in progress. Readers never do an RMW on the read-only view. */
static inline void pet_state_cursor_publish(volatile LONG *slot,const POINT *point,DWORD tick,BOOL valid){
    InterlockedIncrement(slot+2);
    slot[3]=point->x;slot[4]=point->y;
    slot[5]=(LONG)tick;slot[6]=valid?1:0;
    MemoryBarrier();
    InterlockedIncrement(slot+2);
}
static inline BOOL pet_state_cursor_read_sample(const volatile LONG *slot,DWORD now,POINT *out,DWORD *sample_tick){
    for(unsigned attempt=0;attempt<2u;attempt++){
        DWORD first=pet_state_read(slot+2);
        if(!first||(first&1u))continue;
        MemoryBarrier();
        POINT value={slot[3],slot[4]};
        DWORD stamp=pet_state_read(slot+5),valid=pet_state_read(slot+6);
        MemoryBarrier();
        if(first!=pet_state_read(slot+2))continue;
        if(valid!=1u||(DWORD)(now-stamp)>PET_STATE_CURSOR_MAX_AGE_MS)return FALSE;
        *out=value;if(sample_tick)*sample_tick=stamp;return TRUE;
    }
    return FALSE;
}
static inline BOOL pet_state_cursor_read(const volatile LONG *slot,DWORD now,POINT *out){
    return pet_state_cursor_read_sample(slot,now,out,NULL);
}
#endif
