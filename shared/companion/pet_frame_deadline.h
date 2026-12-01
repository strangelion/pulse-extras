#ifndef PULSE_PET_FRAME_DEADLINE_H
#define PULSE_PET_FRAME_DEADLINE_H
#include <stdint.h>

/* Win32 INFINITE is reserved for an absent deadline, not a large
 * finite delay. No catch-up frame queue or unsigned time underflow. */
static inline uint32_t pet_deadline_wait(uint64_t now,uint64_t due){
    if(due<=now)return 0;
    uint64_t delta=due-now;
    return delta>=UINT32_MAX?UINT32_MAX-1u:(uint32_t)delta;
}
static inline uint64_t pet_frame_deadline(uint64_t sampled,uint32_t delay){
    return sampled>UINT64_MAX-delay?UINT64_MAX:sampled+delay;
}
#endif
