#include "graphics/shadow_average.h"
#include "world/eclipse.h"

#include <math.h>

/* Round a nonnegative, finite binary32 through binary16 and decode it
   again. Use the spacing in its binade, or 2^-24 for subnormals. */
static f32 shadow_half(f32 value, bool nearest) {
    int exponent;
    frexpf(value, &exponent);
    int shift = exponent > -13 ? exponent - 11 : -24;
    f32 units = ldexpf(value, -shift);
    u32 whole = (u32)units;
    f32 fraction = units - (f32)whole;
    if (nearest && (fraction > 0.5f || (fraction == 0.5f && (whole & 1u))))
        whole++;
    return ldexpf((f32)whole, shift);
}

static f32 shadow_mix(shadow_average_t step, f32 history, u32 blocked) {
    return (1.0f - step.keep) * history + step.gain * (f32)blocked;
}

static void test_shadow_half_store(void) {
    const u32 sizes[] = { 1, 2, 16 }, percentages[] = { 60, 90, 97, 100 };
    const f32 dt = 1.0f / 60.0f, limit = 0.001f;
    const f32 old_alpha = 1.0f - expf(-dt / 4.0f);
    bool means = true, full = true, old_fails = true, rounding = true, crossed = false;
    double worst_mean = 0.0, worst_full = 0.0;
    f32 stalled[2];
    for (u32 mode = 0; mode < 2; mode++) {
        bool nearest = mode != 0;
        f32 old = 0.5f;
        for (u32 i = 0; i < 6000; i++)
            old = shadow_half((1.0f - old_alpha) * old + old_alpha, nearest);
        stalled[mode] = old;
        old_fails &= 1.0f - old > limit;

        for (u32 k = 0; k < 3; k++) {
            u32 n = sizes[k];
            f32 w = shadow_calm_window(4.0f, dt, n);
            for (u32 p = 0; p < 4; p++) {
                u32 percent = percentages[p];
                f32 t = 1024.0f, history = 512.0f, all_blocked = 0.0f, all_t = 0.0f;
                double sum = 0.0;
                for (u32 i = 0; i < 12000; i++) {
                    /* Balanced sequence with exactly 'percent' blocked samples per 100. */
                    u32 b = ((i + 1) * n * percent) / 100 - (i * n * percent) / 100;
                    shadow_average_t step = shadow_count_step(t, n, w, true);
                    f32 old_part = (1.0f - step.keep) * history;
                    f32 unrounded = old_part + (f32)b;
                    history = shadow_half(unrounded, nearest);
                    t = step.weight;
                    if (history != unrounded) {
                        int exponent;
                        frexpf(unrounded, &exponent);
                        f32 ulp = ldexpf(1.0f, exponent - 11);
                        rounding &= old_part < ldexpf(1.0f, exponent - 1) &&
                                    fabsf(history - unrounded) < ulp;
                        crossed = true;
                    }
                    if (percent == 100) {
                        step = shadow_count_step(all_t, n, w, true);
                        all_blocked = shadow_half(shadow_mix(step, all_blocked, n), nearest);
                        all_t = step.weight;
                        full &= (f32)((double)all_blocked / all_t) == 1.0f;
                    }
                    if (i >= 6000) {
                        sum += history / (double)t;
                        if (percent == 100)
                            worst_full = fmax(worst_full, fabs(history / (double)t - 1.0));
                    }
                }
                double error = fabs(sum / 6000 - percent / 100.0);
                means &= error < limit;
                worst_mean = fmax(worst_mean, error);
            }
        }
    }
    printf("# max mean error %.6f, max full-shadow residual after a mixed seed %.6f\n", worst_mean, worst_full);
    TAP_OK(full && means && worst_full < limit,
           "half-float counts give exact persistent full shadow and keep mixed-seed results within 0.001");
    printf("# round-1 full-shadow stall: %.5f truncation, %.5f nearest\n", stalled[0], stalled[1]);
    TAP_OK(old_fails, "the former four-second exponential blend fails that bound in both store modes");
    TAP_OK(crossed && rounding, "fraction bits are lost only at a coarser binade, by less than its spacing");
}

static void test_shadow_halving(void) {
    const u32 sizes[] = { 1, 2, 16 };
    static double weights[24 * 512];
    double minimum = INFINITY;
    bool continuous = true;
    bool ceiling = true;
    for (u32 k = 0; k < 3; k++) {
        u32 n = sizes[k], used = 0;
        f32 w = shadow_calm_window(4.0f, 1.0f / 60.0f, n), total = 0.0f;
        while (used + n <= 22.0f * w) {
            shadow_average_t step = shadow_count_step(total, n, w, true);
            if (step.keep == 0.5f) {
                /* A fixed prior fraction and a wholly blocked new frame. */
                double before = 0.375;
                double after = shadow_mix(step, (f32)(total * before), n) / (double)step.weight;
                double expected = before + (1.0 - before) * n / (total / 2.0 + n);
                continuous &= fabs(after - expected) < 1e-7;
                for (u32 i = 0; i < used; i++)
                    weights[i] /= 2;
            }
            total = step.weight;
            ceiling &= total <= 1024.0f;
            for (u32 i = 0; i < n; i++)
                weights[used++] = 1;
            if (used > 20.0f * w) {
                double sum = 0, sum_sq = 0;
                for (u32 i = 0; i < used; i++) {
                    sum += weights[i];
                    sum_sq += weights[i] * weights[i];
                }
                minimum = fmin(minimum, sum * sum / sum_sq / w);
            }
        }
    }
    TAP_OK(continuous && ceiling, "a halving changes the displayed fraction only by the new frame's contribution");
    printf("# minimum effective sample count %.3f times W\n", minimum);
    TAP_OK(minimum >= 2.5, "brute-force effective sample count exceeds 2.5 W throughout each settled cycle");
}

static void test_shadow_pause(void) {
    f32 total = 1024.0f, history = total;
    u32 fresh = 0, n, blocked = 0;
    bool pause = true;
    while ((n = shadow_static_batch(fresh, 15)) != 0) {
        u32 count = n / 2;
        shadow_average_t step = shadow_count_step(total, n, 0.0f, true);
        total = step.weight;
        history = shadow_half(shadow_mix(step, history, count), false);
        fresh += n;
        blocked += count;
        double share = 1024.0 / (1024 + fresh);
        double expected = share + (1.0 - share) * blocked / fresh;
        pause &= total <= 2048.0f && fabs(history / (double)total - expected) < 1e-12;
    }
    TAP_OK(pause && fresh == 1024 && total == 2048.0f,
           "pause adds exactly 1024 fresh samples and preserves the seed share within the 2048 total");
    shadow_average_t play = shadow_count_step(total, 16, 512.0f, true);
    shadow_average_t from_exact = shadow_count_step(1024.0f, 1, 166.0f, true);
    TAP_OK(play.weight == 528.0f && play.keep == 0.75f &&
               shadow_mix(play, history, 8) / (double)play.weight == (history / 4.0 + 8) / 528.0 &&
               from_exact.weight == 513.0f && shadow_mix(from_exact, 768.0f, 1) == 385.0f,
           "one blend on play from a full pause carries the old count and stays under 1024");
}

static void test_shadow_wind(void) {
    const u32 n = 2;
    const f32 dt = 1.0f / 60.0f;
    const f32 alpha = 1.0f - expf(-dt / 0.5f);
    const u32 counts[] = { 0, 1, 2, 2 };
    double history = 0;
    u32 blocked = 0;
    shadow_average_t step = { 0 };
    bool ramp = true, wind = true;
    for (u32 i = 0; i < 60; i++) {
        u32 count = counts[i % 4];
        step = shadow_wind_step(step.weight, n, dt, false, step.wind_full);
        history = (1.0 - step.keep) * history + step.gain * count;
        blocked += count;
        if (i < 30)
            ramp &= fabs(history - blocked / (2.0 * (i + 1))) < 1e-7;
        else
            wind &= step.keep == alpha && step.gain == alpha / (f32)n;
    }
    step = shadow_wind_step(step.weight, 16, dt / 2, false, step.wind_full);
    f32 fast_alpha = 1.0f - expf(-(dt / 2) / 0.5f);
    wind &= step.keep == fast_alpha && step.gain == fast_alpha / 16.0f;
    step = shadow_wind_step(320.5f, n, dt, true, false);
    double expected = (1.0 - alpha) * 160.0 / 320.5 + (double)alpha / n;
    TAP_OK(ramp && wind && fabs(shadow_mix(step, 160.0f, 1) - expected) < 1e-5,
           "wind ramps by sample weight, then uses a half-second exponential and divides a seed count by its total");

    bool conversion = true;
    for (u32 power = 1; power <= 512; power *= 2) {
        /* Use each limit in turn, and values between successive powers. */
        f32 bound = fminf(512.0f, 1.75f * (f32)power);
        for (u32 window_limits = 0; window_limits < 2; window_limits++) {
            f32 prior = window_limits ? 512.0f : bound;
            f32 window = window_limits ? bound : 512.0f;
            step = shadow_count_step(prior, 1, window, false);
            conversion &= step.weight == (f32)(power + 1) && 1.0f - step.keep == (f32)power;
            for (u32 bits = 0; bits <= 0x3c00; bits++) {
                u32 exponent = bits >> 10, mantissa = bits & 1023;
                f32 value = exponent ? ldexpf((f32)(1024 + mantissa), (int)exponent - 25)
                                     : ldexpf((f32)mantissa, -24);
                f32 scaled = (1.0f - step.keep) * value;
                conversion &= scaled == power * (double)value &&
                              shadow_half(scaled, false) == scaled && shadow_half(scaled, true) == scaled;
            }
        }
    }
    TAP_OK(conversion, "power-of-two scaling is exact for all 15361 binary16 fractions and both seed limits");
}

static void test_shadow_lag(void) {
    const f32 rates[] = { 1.0f, 10.0f, 60.0f, 1.0f };
    const u32 sizes[] = { 1, 2, 16, 16 };
    const double expected_tau[] = { 4.0, 0.6, 0.25, 4.0 };
    const double moon_limit[] = { 0.0010, 0.0015, 0.0037, 0.0002 }; /* fraction of the solar diameter */
    const double seat_limit[] = { 0.0032, 0.0048, 0.012, 0.00062 }; /* metres */
    const f32 dt = 1.0f / 60.0f;
    eclipse_place_t p = eclipse_place_from_path(eclipse_reference_path());
    for (u32 i = 0; i < 4; i++) {
        f32 tau = shadow_calm_tau_s(rates[i]);
        f32 w = shadow_calm_window(tau, dt, sizes[i]);
        double achieved_tau = w * (double)dt / (sizes[i] * log(2.0));
        double expected_window = fmin(512.0, log(2.0) * sizes[i] * 60.0 * expected_tau[i]);
        TAP_OK(fabs(tau - expected_tau[i]) < 1e-7 && fabs(w - expected_window) < 5e-5,
               "the requested time constant sets W up to the 512-sample cap");
        double lag = achieved_tau * rates[i], moon = 0.0, seat = 0.0;
        for (double t = p.c1_ut; t + lag <= p.c4_ut; t += 1.0) {
            eclipse_state_t a = eclipse_state_for_place(eclipse_travel_for_ut(t, &p), &p);
            eclipse_state_t b = eclipse_state_for_place(eclipse_travel_for_ut(t + lag, &p), &p);
            moon = fmax(moon, hypot(a.moon_x - b.moon_x, a.moon_y - b.moon_y) / 2);
            seat = fmax(seat, 5 * hypot((double)a.sun_dir.x / a.sun_dir.y - (double)b.sun_dir.x / b.sun_dir.y,
                                      (double)a.sun_dir.z / a.sun_dir.y - (double)b.sun_dir.z / b.sun_dir.y));
        }
        printf("# %.0fx, %u samples/frame, tau %.3f s: %.3f%% solar diameter, %.2f mm on the seat\n",
               rates[i], sizes[i], achieved_tau, 100 * moon, 1000 * seat);
        TAP_OK(moon <= moon_limit[i] && seat <= seat_limit[i], "lunar motion and reference seat drift fit the lag bounds");
    }
}

static void test_shadow_average(void) {
    tap_begin("shadow averaging");
    test_shadow_half_store();
    test_shadow_halving();
    test_shadow_pause();
    test_shadow_wind();
    test_shadow_lag();
}
