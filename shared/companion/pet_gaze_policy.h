#ifndef PULSE_PET_GAZE_POLICY_H
#define PULSE_PET_GAZE_POLICY_H
#include <stdint.h>
#include <math.h>

/* OpenPetsHQ/openpets@2f02bb04d872dec6923a47572343305235c63482:
 * codex-pets-core.ts and pet-window-gaze.ts. Native physical pixels,
 * no CSS flip or carrier inset in this standalone surface. */
#define PET_GAZE_INTERVAL 100u
#define PET_GAZE_IDLE_RESET 1200u
#define PET_GAZE_MOVEMENT_PAUSE 180u
#define PET_GAZE_NONE (-1)

/* Population hint is advisory and bounded, never a control command. */
static inline unsigned pet_gaze_population_interval(unsigned count){
    if(count<=8u)return 100u;
    if(count<=32u)return 200u;
    if(count<=64u)return 350u;
    return 500u;
}
/* Stable per-process phase spreads optional gaze work rather than
 * synchronizing hundreds of owner loops on the same tick. */
static inline uint64_t pet_gaze_poll_after(uint64_t now,unsigned interval,uint32_t seed){
    if(interval<=PET_GAZE_INTERVAL)return now+PET_GAZE_INTERVAL;
    uint64_t phase=((uint64_t)seed*2654435761u)%interval;
    uint64_t delay=interval-(now%interval+phase)%interval;
    return now>UINT64_MAX-delay?UINT64_MAX:now+delay;
}

typedef struct {
    uint64_t next, moved_at, suspended_until;
    int32_t x, y;
    int seeded, moved, direction;
} pet_gaze;

static inline int pet_gaze_direction(double dx, double dy) {
    if (!isfinite(dx) || !isfinite(dy) || dx * dx + dy * dy <= 576.0)
        return PET_GAZE_NONE;
    /* Clockwise quadrant basis: compare vector components against
     * half-sector slopes. Symmetry keeps multipliers below one. */
    const double t1=0.19891236737965800691; /* tan(pi/16) */
    const double t2=0.66817863791929891999; /* tan(3*pi/16) */
    double u,v;
    int base;
    if(dx>=0){
        if(dy<=0){base=0;u=-dy;v=dx;}
        else{base=4;u=dx;v=dy;}
    }else{
        if(dy>=0){base=8;u=dy;v=-dx;}
        else{base=12;u=-dx;v=-dy;}
    }
    int sector;
    if(v<=u)sector=v>=u*t2?2:(v>=u*t1?1:0);
    else sector=u<=v*t1?4:(u<=v*t2?3:2);
    return (base+sector)&15;
}

static inline void pet_gaze_reset(pet_gaze *g) {
    *g = (pet_gaze){.direction = PET_GAZE_NONE};
}

static inline void pet_gaze_suspend(pet_gaze *g, uint64_t now) {
    pet_gaze_reset(g);
    g->suspended_until = now + PET_GAZE_MOVEMENT_PAUSE;
    g->next = g->suspended_until;
}

/* Called only after the owner's deadline. The first sample is a baseline,
 * not movement. No catch-up samples after suspension. */
static inline int pet_gaze_observe(pet_gaze *g, uint64_t now,
    int32_t x, int32_t y, double anchor_x, double anchor_y) {
    if (now < g->suspended_until) return PET_GAZE_NONE;
    g->next = now + PET_GAZE_INTERVAL;
    if (g->seeded && (g->x != x || g->y != y)) {
        g->moved = 1;
        g->moved_at = now;
    }
    g->seeded = 1;
    g->x = x; g->y = y;
    g->direction = g->moved && now >= g->moved_at &&
        now - g->moved_at < PET_GAZE_IDLE_RESET ?
        pet_gaze_direction((double)x - anchor_x, (double)y - anchor_y) : PET_GAZE_NONE;
    return g->direction;
}

/* When there is no recent cursor movement, no anchor calculation can
 * affect the neutral pose. Keep the exact polling cadence and movement
 * history; active gaze still queries real bounds, including after moves. */
static inline int pet_gaze_stationary(pet_gaze *g,uint64_t now,int32_t x,int32_t y){
    if(!g->seeded||now<g->suspended_until||x!=g->x||y!=g->y)return 0;
    if(g->moved&&(now<g->moved_at||now-g->moved_at<PET_GAZE_IDLE_RESET))return 0;
    g->direction=PET_GAZE_NONE;
    g->next=now+PET_GAZE_INTERVAL;
    return 1;
}

/* Screen-space bounds may have a negative origin on secondary monitors. */
static inline int pet_gaze_observe_bounds(pet_gaze *g, uint64_t now,
    int32_t x, int32_t y, int32_t left, int32_t top, int32_t right, int32_t bottom,
    double anchor_x, double anchor_y) {
    if (right <= left || bottom <= top || !isfinite(anchor_x) || !isfinite(anchor_y) ||
        anchor_x < 0 || anchor_x > 1 || anchor_y < 0 || anchor_y > 1) {
        pet_gaze_reset(g);
        g->next = now + PET_GAZE_INTERVAL;
        return PET_GAZE_NONE;
    }
    return pet_gaze_observe(g, now, x, y,
        (double)left + ((double)right - left) * anchor_x,
        (double)top + ((double)bottom - top) * anchor_y);
}

static inline int pet_gaze_eligible(unsigned version, int enabled, int visible,
    int reduced, int pressed, int activity, unsigned row) {
    return version == 2 && enabled && visible && !reduced && !pressed && !activity && row == 0;
}
#endif
