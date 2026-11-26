#include "graphics/shadow_average.h"

#include <math.h>

#define SHADOW_WIND_TAU_S 0.5f
#define SHADOW_CALM_MIN_TAU_S 0.25f
#define SHADOW_CALM_MAX_WINDOW 512.0f

f32 shadow_calm_tau_s(f32 play_speed) {
    /* Aim for 6 simulated seconds per time constant and cap it at 4 real
       seconds. The 0.25 s floor allows 15 simulated seconds at 60x. At the
       reference Path that is under 0.37% of the solar diameter in lunar
       motion and 12 mm of sun-centre drift on the seat for a caster 5 m
       above it. Lower sun can project farther. */
    return fmaxf(SHADOW_CALM_MIN_TAU_S, 6.0f / fmaxf(play_speed, 6.0f / 4.0f));
}

f32 shadow_calm_window(f32 tau_s, f32 dt_s, u32 n) {
    /* At 60 fps and 1x, the cap leaves the two phone rates at 4 s and
       shortens a 16-sample frame's time constant to about 0.77 s. */
    if (dt_s <= 0.0f)
        return SHADOW_CALM_MAX_WINDOW;
    return fminf(SHADOW_CALM_MAX_WINDOW, fmaxf((f32)n, logf(2.0f) * tau_s * (f32)n / dt_s));
}

u32 shadow_static_batch(u32 fresh, u32 want) {
    u32 remaining = SHADOW_STATIC_SAMPLES - fresh;
    return want < remaining ? want : remaining;
}

shadow_average_t shadow_count_step(f32 prior, u32 n, f32 window, bool history_counts) {
    if (prior == 0.0f)
        return (shadow_average_t){ .gain = 1.0f, .keep = 1.0f, .weight = (f32)n };

    f32 factor = 1.0f;
    if (!history_counts) {
        /* A floating-point target uses 1 - src alpha, including negative
           alpha. A power of two scales the stored binary16 fraction exactly. */
        int exponent;
        frexpf(fminf(window, prior), &exponent);
        factor = ldexpf(1.0f, exponent - 1);
        prior = 1.0f;
    } else if (window > 0.0f && prior + (f32)n > 2.0f * window) {
        factor = 0.5f;
        /* A fully refined pause can leave 2048 samples. Fit the new batch
           under 1024 in the same blend even when one halving leaves no room. */
        if (factor * prior + (f32)n > 2.0f * SHADOW_CALM_MAX_WINDOW)
            factor = 0.25f;
    }

    /* Above the subnormal range, halving is exact. Whole additions through
       2048 lose fractional bits only when crossing to a coarser binade,
       by less than one new ulp at each crossing. Each halving reduces
       previous error too. */
    return (shadow_average_t){ .gain = 1.0f, .keep = 1.0f - factor, .weight = factor * prior + (f32)n };
}

shadow_average_t shadow_wind_step(f32 prior, u32 n, f32 dt_s, bool history_counts, bool wind_full) {
    f32 samples = (f32)n;
    if (prior == 0.0f)
        return (shadow_average_t){ .gain = 1.0f / samples, .keep = 1.0f, .weight = samples };

    /* Once full, use the exponential coefficient for the current frame
       duration and track the remaining sample weight. At 60 fps, the
       binary16 stall in [0.5, 1) is about 0.75% (2^-12 / alpha) under
       round-to-nearest and 1.49% under truncation. */
    f32 alpha = 1.0f - expf(-dt_s / SHADOW_WIND_TAU_S);
    f32 total = prior;
    if (alpha > 0.0f) {
        f32 mean_alpha = samples / (prior + samples);
        wind_full |= alpha >= mean_alpha;
        if (wind_full)
            total = (1.0f - alpha) * prior + samples;
        else {
            total = prior + samples;
            alpha = mean_alpha;
        }
    }
    f32 keep = history_counts ? 1.0f - (1.0f - alpha) / prior : alpha;
    return (shadow_average_t){ .gain = alpha / samples, .keep = keep, .weight = total, .wind_full = wind_full };
}
