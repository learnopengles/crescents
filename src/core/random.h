#ifndef ECLIPSE_CORE_RANDOM_H
#define ECLIPSE_CORE_RANDOM_H

#include "core/types.h"

/* Chris Wellons' lowbias32 integer hash. */
static inline u32 lowbias32(u32 x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

/* Xorshift32. Each caller keeps its own nonzero seed. */
static inline u32 rng_next(u32 *seed) {
    u32 x = *seed;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *seed = x;
}

/* The upper 24 bits give an exactly representable fraction in [0, 1). */
static inline f32 random_fraction(u32 bits) {
    return (f32)(bits >> 8) * (1.0f / 16777216.0f);
}

static inline f32 rng_unit(u32 *seed) {
    return random_fraction(rng_next(seed));
}

static inline f32 rng_range(u32 *seed, f32 lo, f32 hi) {
    return lo + (hi - lo) * rng_unit(seed);
}

#endif
