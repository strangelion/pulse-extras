/* Shared finite, reversible analytic motion. No platform dependencies.
 * Track is ABI-stable for existing native/Zig clients. */
#ifndef PULSE_RENDER_MOTION_H
#define PULSE_RENDER_MOTION_H
#include <stdint.h>
#include <stddef.h>
#include <math.h>
typedef struct {
    uint64_t start_ms;
    float from,current,target;
    uint32_t active;
    float velocity,initial_velocity; /* progress per millisecond */
    uint32_t spring,duration_ms;
} PulseMotionTrack;
_Static_assert(sizeof(PulseMotionTrack)==40 && offsetof(PulseMotionTrack,velocity)==24,"motion ABI");

static inline float pulse_motion_unit(float x) { return x<0?0:x>1?1:x; }
static inline float pulse_motion_smooth(float p) {
    p=pulse_motion_unit(p);return p*p*(3.0f-2.0f*p);
}
/* Quintic C2 smootherstep (zero velocity and acceleration at both endpoints). */
static inline float pulse_motion_smoother(float p) {
    p=pulse_motion_unit(p);return p*p*p*(p*(p*6.0f-15.0f)+10.0f);
}
/* A periodic indicator must return to its initial position before restarting,
 * rather than jumping across the island at the end of every cycle. */
static inline float pulse_motion_pulse(float p) {
    float wave=sinf(3.14159265358979323846f*pulse_motion_unit(p));
    return wave*wave;
}
static inline void pulse_motion_snap(PulseMotionTrack *t,float value) {
    t->from=value;t->current=value;t->target=value;t->active=0;
    t->velocity=0;t->initial_velocity=0;t->spring=0;t->duration_ms=0;
}
/* Solve x'' + 2*zeta*omega*x' + omega^2*(x-target)=0.
 * Closed form uses monotonic wall time, not accumulated frame integration.
 * zeta=.66, omega*duration=10: underdamped, ~6.3% nominal overshoot.
 * Clamp visual travel to [-.08,1.08], with a hard deadline and exact settle.
 * The derivative is retained on interruption, including rapid reversal. */
static inline int pulse_motion_advance(PulseMotionTrack *t,uint64_t now,uint32_t duration) {
    if(!t->active) return 0;
    uint32_t ms=t->duration_ms?t->duration_ms:duration;
    uint64_t elapsed=now>=t->start_ms?now-t->start_ms:0;
    if(!ms||elapsed>=ms) {pulse_motion_snap(t,t->target);return 1;}
    float dt=(float)elapsed;
    if(t->spring) {
        const float omega=10.0f/(float)ms, damping=.66f*omega;
        const float wd=.7512656f*omega;
        float a=t->from-t->target;
        float b=(t->initial_velocity+damping*a)/wd;
        float sinv=sinf(wd*dt),cosv=cosf(wd*dt),decay=expf(-damping*dt);
        float x=a*cosv+b*sinv;
        float value=t->target+decay*x;
        t->velocity=decay*(-damping*x+wd*(-a*sinv+b*cosv));
        if(value>1.08f||value<-.08f) {
            value=value>1.08f?1.08f:-.08f;
            t->velocity=0;
        }
        t->current=value;
    } else {
        float p=dt/(float)ms, inv=1.0f-p;
        t->current=t->from+(t->target-t->from)*(1.0f-inv*inv*inv);
        t->velocity=(t->target-t->from)*3.0f*inv*inv/(float)ms;
    }
    return 1;
}
static inline float pulse_motion_spring_glow(float p) {
    return pulse_motion_unit(fabsf(p-pulse_motion_unit(p))*12.5f);
}
static inline void pulse_motion_retarget_mode(PulseMotionTrack *t,float target,uint64_t now,uint32_t duration,int enabled,int spring) {
    (void)pulse_motion_advance(t,now,duration);
    if(!enabled||!duration||(t->current==target&&fabsf(t->velocity)<.00001f)) {pulse_motion_snap(t,target);return;}
    /* Repeated input notifications must not keep resetting the deadline. */
    if(t->active&&t->target==target&&t->spring==(uint32_t)(spring!=0)&&t->duration_ms==duration)return;
    float v=t->velocity;
    if(v>.02f)v=.02f;
    if(v<-.02f)v=-.02f;
    t->from=t->current;t->target=target;t->start_ms=now;t->active=1;
    t->initial_velocity=v;t->spring=spring!=0;t->duration_ms=duration;
}
static inline void pulse_motion_retarget(PulseMotionTrack *t,float target,uint64_t now,uint32_t duration,int enabled) {
    pulse_motion_retarget_mode(t,target,now,duration,enabled,0);
}
#endif
