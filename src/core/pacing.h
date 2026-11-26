#ifndef ECLIPSE_CORE_PACING_H
#define ECLIPSE_CORE_PACING_H

#include "core/types.h"

/* Frame pacing: which display refreshes are drawn, and how many sun samples
   (K) the shadow pass draws in each.

   The page draws on every n-th refresh and nothing in between, n the
   whole divisor nearest refresh / 60: 60 per second on 60, 120 and 240 Hz
   screens, near 60 on others. Inside the budget of n periods K is
   governed: late frames drop it, good frames raise it. With K at its
   floor and frames still late nothing more happens: the page keeps
   drawing every n-th refresh and the browser shows them as fast as the
   GPU manages.

   The refresh period is the mean of the shortest callback interval that
   recurs in a 1 s window, no longer than 20.8 ms: a page that is behind
   shows 33 ms intervals on a 60 Hz screen, which must not pass for a
   30 Hz screen. (On a 120 Hz screen it may pass for a 60 Hz one, which
   keeps the same budget of 16.7 ms.) Until it is known nothing is
   governed and a refresh is drawn once 0.75 of 16.7 ms has passed, so a
   fast screen is not drawn at its full rate even then.

   A refresh is drawn once n - 1/4 periods have passed since the last. A
   drawn frame is late if it came after more than n + 1/2 periods while
   the period is fresh (one of the last 4 intervals was one period), or if
   the smoothed submit-to-done time is over 1.25 budgets. Four late frames
   in a block of 16 drop K by 2 and cap it one below its old value for 600
   frames; 30 frames on time and within the budget raise K by 1. After any
   action 6 frames are not judged. */

#define PACING_TARGET_HZ        60.0f   /* the rate aimed at */
#define PACING_WINDOW_MS        1000.0f /* period learning: a screen change is followed within 1-2 s */
#define PACING_SLOTS            4u      /* interval clusters kept per window: the short ones are all that matter */
#define PACING_TOLERANCE        0.12f   /* one cluster: whole multiples of a period differ by 25% or more */
#define PACING_RECUR            4u      /* times a cluster recurs to be believed: one stray interval is not */
#define PACING_PERIOD_MAX_MS    20.8f   /* screens refresh at 48 Hz or faster; longer is a page behind */
#define PACING_UNKNOWN_DRAW     0.75f   /* before the period is known, draw after 12.5 ms: not a fast screen's full rate */
#define PACING_DRAW_EARLY       0.25f   /* callback timestamps jitter far less than a quarter period */
#define PACING_LATE_SLACK       0.5f    /* half a period past the budget is a missed refresh */
#define PACING_GPU_LATE         1.25f   /* a frame that fits finishes within its budget; 25% over is a queue */
#define PACING_FRESH            4u      /* a screen change makes at most 3 frames look late, fewer than act */
#define PACING_SETTLE_FRAMES    6u      /* time for an action's backlog to leave the smoothed reading */
#define PACING_GPU_SMOOTHING    0.2f    /* fast: a GPU backlog grows every frame */
#define PACING_BLOCK            16u     /* one hitch is not a trend; */
#define PACING_LATE_FRAMES      4u      /* a quarter of the frames is */
#define PACING_DROP             2u      /* K steps down twice as fast as it climbs */
#define PACING_HOLD_FRAMES      600u    /* K does not probe the cost that failed again at once */
#define PACING_RAISE_FRAMES     30u     /* K climbs half a second at a time at 60 per second */

typedef struct {
    u32  min_k, max_k, k;
    u32  ceiling;      /* K may not exceed this while hold > 0 */
    u32  hold;         /* drawn frames left before the ceiling returns to max_k */
    u32  n;            /* draw every n-th refresh: the rate nearest 60 per second */
    f32  since_ms;     /* time since the last drawn refresh */
    u32  settle;       /* drawn frames left whose lateness is not judged */
    u32  block;        /* drawn frames in the current block */
    u32  lates;        /* late frames in the current block */
    u32  good_frames;  /* frames towards the next raise */
    f32  gpu_ms;       /* smoothed submit-to-done time; 0 until known */
    bool known;        /* the period has been learned */
    f32  period_ms;
    u32  stale;        /* intervals since the last one near period_ms */
    f32  window_ms;    /* time gathered in the current window */
    f32  slot_ms[PACING_SLOTS]; /* interval clusters of the window: sums */
    u32  slot_n[PACING_SLOTS];  /* and counts; 0 is an empty slot */
} pacing_t;

void pacing_init(pacing_t *p, u32 min_k, u32 max_k, u32 start_k);
/* Call on every display refresh with the time since the previous one and
   the latest time from submitting a drawn frame to the GPU finishing it (0
   when none is known). Returns true when this refresh is drawn, with K in
   p->k; on false nothing is drawn. */
bool pacing_refresh(pacing_t *p, f32 dt_ms, f32 gpu_ms);

#endif
