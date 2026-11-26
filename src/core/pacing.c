#include "core/pacing.h"
#include "core/assert.h"

#include <math.h>

void pacing_init(pacing_t *p, u32 min_k, u32 max_k, u32 start_k) {
    ASSERT(p != NULL && min_k >= 1 && min_k <= max_k);
    ASSERT(start_k >= min_k && start_k <= max_k);
    *p = (pacing_t){
        .min_k     = min_k,
        .max_k     = max_k,
        .k         = start_k,
        .ceiling   = max_k,
        .n         = 1,
        .period_ms = 1000.0f / PACING_TARGET_HZ,
    };
}

static void restart_counters(pacing_t *p) {
    p->settle      = PACING_SETTLE_FRAMES;
    p->block       = 0;
    p->lates       = 0;
    p->good_frames = 0;
}

/* Mean of a cluster; an empty one counts as longer than any. */
static f32 slot_mean(const pacing_t *p, u32 i) {
    return p->slot_n[i] > 0 ? p->slot_ms[i] / (f32)p->slot_n[i] : INFINITY;
}

/* Adds an interval to the cluster it belongs to, or starts a cluster in an
   empty slot or in place of the longest one, if the interval is shorter:
   only the shortest intervals matter. */
static void gather(pacing_t *p, f32 dt_ms) {
    u32 longest = 0;
    for (u32 i = 0; i < PACING_SLOTS; i++) {
        f32 mean = slot_mean(p, i);
        if (p->slot_n[i] > 0 && fabsf(dt_ms - mean) <= PACING_TOLERANCE * mean) {
            p->slot_ms[i] += dt_ms;
            p->slot_n[i]++;
            return;
        }
        if (mean > slot_mean(p, longest))
            longest = i;
    }
    if (dt_ms < slot_mean(p, longest)) {
        p->slot_ms[longest] = dt_ms;
        p->slot_n[longest]  = 1;
    }
}

static void learn_period(pacing_t *p, f32 dt_ms) {
    p->stale = fabsf(dt_ms - p->period_ms) <= PACING_TOLERANCE * p->period_ms ? 0 : p->stale + 1;
    gather(p, dt_ms);
    p->window_ms += dt_ms;
    if (p->window_ms < PACING_WINDOW_MS)
        return;
    f32 shortest = INFINITY;
    for (u32 i = 0; i < PACING_SLOTS; i++) {
        if (p->slot_n[i] >= PACING_RECUR && slot_mean(p, i) < shortest)
            shortest = slot_mean(p, i);
        p->slot_ms[i] = 0.0f;
        p->slot_n[i]  = 0;
    }
    p->window_ms = 0.0f;
    /* Longer intervals that recur are a page that is behind, not a screen. */
    if (shortest > PACING_PERIOD_MAX_MS)
        return;
    bool changed = !p->known || fabsf(shortest - p->period_ms) > PACING_TOLERANCE * p->period_ms;
    p->period_ms = shortest;
    p->known     = true;
    if (changed) {
        /* The whole divisor nearest refresh / 60: the rate nearest 60 per second. */
        p->n            = (u32)fmaxf(1.0f, roundf(1000.0f / (PACING_TARGET_HZ * shortest)));
        p->ceiling      = p->max_k;
        p->hold         = 0;
        p->stale        = 0;
        restart_counters(p);
    }
}

bool pacing_refresh(pacing_t *p, f32 dt_ms, f32 gpu_ms) {
    ASSERT(p != NULL);
    learn_period(p, dt_ms);
    p->since_ms += dt_ms;
    f32 period = p->period_ms;
    if (!p->known) {
        if (p->since_ms < PACING_UNKNOWN_DRAW * period)
            return false;
        p->since_ms = 0.0f;
        return true;
    }
    if (p->since_ms < ((f32)p->n - PACING_DRAW_EARLY) * period)
        return false;

    /* A drawn refresh. */
    f32  frame_ms = p->since_ms;
    f32  budget   = (f32)p->n * period;
    bool missed   = frame_ms > ((f32)p->n + PACING_LATE_SLACK) * period && p->stale < PACING_FRESH;
    p->since_ms   = 0.0f;
    if (gpu_ms > 0.0f)
        p->gpu_ms = p->gpu_ms == 0.0f ? gpu_ms : p->gpu_ms + (gpu_ms - p->gpu_ms) * PACING_GPU_SMOOTHING;
    bool late = missed || p->gpu_ms > PACING_GPU_LATE * budget;
    if (p->settle > 0) {
        p->settle--;
        late = false;
    }
    if (p->hold > 0 && --p->hold == 0)
        p->ceiling = p->max_k;

    if (late) {
        p->good_frames = 0;
        if (++p->lates >= PACING_LATE_FRAMES) {
            if (p->k > p->min_k) {
                u32 before = p->k;
                p->k       = before >= p->min_k + PACING_DROP ? before - PACING_DROP : p->min_k;
                p->ceiling = before - 1;
                p->hold    = PACING_HOLD_FRAMES;
            }
            /* With K at its floor nothing more: the page draws as fast as the GPU allows. */
            restart_counters(p);
            return true;
        }
    } else if (p->gpu_ms <= budget && ++p->good_frames >= PACING_RAISE_FRAMES) {
        p->good_frames = 0;
        if (p->k < p->ceiling)
            p->k++;
    }
    if (++p->block >= PACING_BLOCK) {
        p->block = 0;
        p->lates = 0;
    }
    return true;
}
