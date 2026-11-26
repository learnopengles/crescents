#include "graphics/mips.h"
#include "tap.h"

#include <math.h>

/* The mip chain against a float chain built here from the sRGB formulas:
   every level averaged in linear light from the exact level above, encoded
   once. High-contrast speckle is where averaging sRGB codes goes dark. */
static f64 mips_to_linear(u8 v, bool srgb) {
    f64 c = v / 255.0;
    return !srgb ? c : c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static f64 mips_to_code(f64 l, bool srgb) {
    return 255.0 * (!srgb ? l : l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1.0 / 2.4) - 0.055);
}

static void test_mips_case(i32 side, i32 channels, bool srgb, const char *within, const char *unbiased) {
    static u8 pixels[256 * 256 * 4 * 4 / 3 + 16];
    static f64 ref[2][256 * 256 * 4];
    u32 state = 12345u + (u32)side * 7u + (u32)channels;
    for (i32 i = 0; i < side * side * channels; i++) {
        state = state * 1664525u + 1013904223u;
        u8 v = (u8)(state >> 24);
        pixels[i] = (state >> 16) & 1u ? (u8)(200 + v % 56) : (u8)(v % 40);
        ref[0][i] = mips_to_linear(pixels[i], srgb && i % channels < 3);
    }
    i32 levels = mips_build(pixels, side, channels, srgb);
    bool close = levels == __builtin_ctz((u32)side) + 1, flat = true;
    size_t offset = 0;
    for (i32 level = 1, s = side; level < levels; level++) {
        offset += (size_t)s * s * channels;
        s /= 2;
        const f64 *above = ref[(level - 1) & 1];
        f64 *here = ref[level & 1], bias = 0.0;
        for (i32 y = 0; y < s; y++)
            for (i32 x = 0; x < s; x++)
                for (i32 k = 0; k < channels; k++) {
                    i32 row = 2 * s * channels, l = 2 * y * row + 2 * x * channels + k;
                    f64 mean = (above[l] + above[l + channels] + above[l + row] + above[l + row + channels]) / 4.0;
                    here[(y * s + x) * channels + k] = mean;
                    f64 d = pixels[offset + (size_t)(y * s + x) * channels + k] -
                            mips_to_code(mean, srgb && k < 3);
                    close = close && fabs(d) <= 1.0;
                    bias += d;
                }
        /* Exact ties round one way, an eighth of a code at most; rounding
           from 8 bits at each level would add an eighth per level. */
        if (s * s * channels >= 1024)
            flat = flat && fabs(bias / (s * s * channels)) < 0.2;
    }
    TAP_OK(close, within);
    if (unbiased)
        TAP_OK(flat, unbiased);
}

static void test_mips(void) {
    tap_begin("mip chains");
    /* 256 a side crosses tiles; 32 is a single tile. */
    test_mips_case(256, 4, true, "sRGB colour mips are within a code of linear-light averages",
                   "sRGB colour mips do not drift brighter or darker level by level");
    test_mips_case(256, 2, false, "two-channel mips are within a code of exact averages",
                   "two-channel mips do not drift with rounding level by level");
    test_mips_case(32, 4, true, "a single-tile chain is within a code of linear-light averages", NULL);
}
