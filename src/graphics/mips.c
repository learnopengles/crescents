#include "graphics/mips.h"

#include "core/assert.h"
#include "graphics/gfx.h"

#include <math.h>

/* The chain is averaged at 16 bits, so rounding does not build up from level
   to level, and colour is averaged in linear light. Each 64x64 tile of level 0
   descends to one texel in small buffers. The grid of those texels then
   descends to the last level. */
#define MIPS_TILE  64
#define MIPS_GRID  (GFX_TEXTURE_MAX_SIDE / MIPS_TILE)
#define MIPS_LEVELS 12
STATIC_ASSERT(GFX_TEXTURE_MAX_SIDE == 1 << (MIPS_LEVELS - 1), "one level per halving");

static struct {
    u16  decode_srgb[256];   /* sRGB code to linear, 0 to 65535 */
    u8   encode_srgb[65536]; /* linear to the nearest sRGB code */
    bool tables;
    u16  a[(MIPS_TILE / 2) * (MIPS_TILE / 2) * 4], b[(MIPS_TILE / 4) * (MIPS_TILE / 4) * 4];
    u16  grid[MIPS_GRID * MIPS_GRID * 4];
} mp;

typedef struct {
    u8    *pixels;
    i32    side;
    size_t offset[MIPS_LEVELS];
} chain_t;

static void make_tables(void) {
    for (i32 k = 0; k < 256; k++) {
        f64 c = k / 255.0;
        f64 l = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
        mp.decode_srgb[k] = (u16)lround(l * 65535.0);
    }
    for (i32 v = 0; v < 65536; v++) {
        f64 l = v / 65535.0;
        f64 c = l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1.0 / 2.4) - 0.055;
        mp.encode_srgb[v] = (u8)lround(c * 255.0);
    }
    mp.tables = true;
}

/* The inner loops are specialised on channels and colour space so the
   compiler can unroll them and vectorise the linear channels. */
#define INLINE static inline __attribute__((always_inline))

/* 16-bit linear to 8 bits: round(v / 257), exactly for every v. */
INLINE u8 encode_linear(u32 v) {
    return (u8)((v * 255u + 32895u) >> 16);
}

/* Writes n x n texels at (x0, y0) of `level`. */
INLINE void put_kind(const chain_t *c, i32 level, i32 x0, i32 y0, const u16 *src, i32 n, i32 ch, bool srgb) {
    i32 level_side = c->side >> level;
    for (i32 y = 0; y < n; y++) {
        u8 *out = c->pixels + c->offset[level] + ((size_t)(y0 + y) * level_side + x0) * ch;
        const u16 *in = src + (size_t)y * n * ch;
        for (i32 x = 0; x < n; x++)
            for (i32 k = 0; k < ch; k++)
                out[ch * x + k] = srgb && k < 3 ? mp.encode_srgb[in[ch * x + k]] : encode_linear(in[ch * x + k]);
    }
}

/* out (half x half) from in (2 half x 2 half), both 16-bit. */
INLINE void box_kind(u16 *out, const u16 *in, i32 half, i32 ch) {
    i32 row = 2 * half * ch;
    for (i32 y = 0; y < half; y++) {
        const u16 *r0 = in + (size_t)(2 * y) * row, *r1 = r0 + row;
        u16 *o = out + (size_t)y * half * ch;
        for (i32 x = 0; x < half; x++)
            for (i32 k = 0; k < ch; k++) {
                i32 l = 2 * ch * x + k, r = l + ch;
                o[ch * x + k] = (u16)(((u32)r0[l] + r0[r] + r1[l] + r1[r] + 2u) >> 2);
            }
    }
}

/* Level 1 of a tile (half x half) from level 0 at r0, rows `row` bytes apart. */
INLINE void first_kind(u16 *out, const u8 *r0, size_t row, i32 half, i32 ch, bool srgb) {
    for (i32 y = 0; y < half; y++, r0 += 2 * row) {
        const u8 *r1 = r0 + row;
        u16 *o = out + (size_t)y * half * ch;
        for (i32 x = 0; x < half; x++)
            for (i32 k = 0; k < ch; k++) {
                i32 l = 2 * ch * x + k, r = l + ch;
                if (srgb && k < 3) {
                    const u16 *d = mp.decode_srgb;
                    o[ch * x + k] = (u16)(((u32)d[r0[l]] + d[r0[r]] + d[r1[l]] + d[r1[r]] + 2u) >> 2);
                } else {
                    u32 sum = (u32)r0[l] + r0[r] + r1[l] + r1[r];
                    o[ch * x + k] = (u16)((sum * 257u + 2u) >> 2);
                }
            }
    }
}

/* `cur` holds n x n texels of `level` at (x0, y0). Writes the levels below it
   until one texel remains, and returns the buffer that holds it. */
INLINE const u16 *descend_kind(const chain_t *c, u16 *cur, u16 *spare, i32 n, i32 level, i32 x0, i32 y0,
                               i32 ch, bool srgb) {
    while (n > 1) {
        n /= 2, level++, x0 /= 2, y0 /= 2;
        box_kind(spare, cur, n, ch);
        put_kind(c, level, x0, y0, spare, n, ch, srgb);
        u16 *t = cur;
        cur = spare, spare = t;
    }
    return cur;
}

INLINE void build_kind(const chain_t *c, i32 ch, bool srgb) {
    i32 side = c->side, tile = side < MIPS_TILE ? side : MIPS_TILE, tiles = side / tile, half = tile / 2;
    size_t row = (size_t)side * (size_t)ch;
    for (i32 ty = 0; ty < tiles; ty++)
        for (i32 tx = 0; tx < tiles; tx++) {
            first_kind(mp.a, c->pixels + (size_t)ty * tile * row + (size_t)tx * tile * ch, row, half, ch, srgb);
            put_kind(c, 1, tx * half, ty * half, mp.a, half, ch, srgb);
            const u16 *last = descend_kind(c, mp.a, mp.b, half, 1, tx * half, ty * half, ch, srgb);
            for (i32 k = 0; k < ch; k++)
                mp.grid[(ty * tiles + tx) * ch + k] = last[k];
        }
    /* Each tile is one texel at the level of its own side. */
    if (tiles > 1)
        descend_kind(c, mp.grid, mp.b, tiles, __builtin_ctz((u32)tile), 0, 0, ch, srgb);
}

static void build_colour(const chain_t *c) { build_kind(c, 4, true); }
static void build_rgba(const chain_t *c) { build_kind(c, 4, false); }
static void build_rg(const chain_t *c) { build_kind(c, 2, false); }

i32 mips_build(u8 *pixels, i32 side, i32 channels, bool srgb) {
    ASSERT(side >= 1 && side <= GFX_TEXTURE_MAX_SIDE && (side & (side - 1)) == 0);
    ASSERT((channels == 2 && !srgb) || channels == 4);
    if (!mp.tables)
        make_tables();
    chain_t c = { .pixels = pixels, .side = side };
    i32 levels = 1;
    for (i32 s = side; s > 1; s /= 2) {
        size_t bytes = (size_t)s * (size_t)s * (size_t)channels;
        c.offset[levels] = c.offset[levels - 1] + bytes;
        levels++;
    }
    if (side > 1)
        (srgb ? build_colour : channels == 4 ? build_rgba : build_rg)(&c);
    return levels;
}
