#ifndef ECLIPSE_GRAPHICS_SHADOW_AVERAGE_H
#define ECLIPSE_GRAPHICS_SHADOW_AVERAGE_H

#include "core/types.h"

#define SHADOW_STATIC_SAMPLES 1024u

typedef struct {
    f32 gain, keep, weight;
    bool wind_full;
} shadow_average_t;

f32 shadow_calm_tau_s(f32 play_speed);
f32 shadow_calm_window(f32 tau_s, f32 dt_s, u32 n);
u32 shadow_static_batch(u32 fresh, u32 want);

/* Both steps use count * gain + history * (1 - keep), with n positive.
   Start with zero prior weight after a restart. A zero window adds counts
   without halving at rest, starting from counts or zero weight. */
shadow_average_t shadow_count_step(f32 prior, u32 n, f32 window, bool history_counts);
shadow_average_t shadow_wind_step(f32 prior, u32 n, f32 dt_s, bool history_counts, bool wind_full);

#endif
