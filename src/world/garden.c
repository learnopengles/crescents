#include "world/garden.h"
#include "core/random.h"
#include "core/math.h"

#include <math.h>

STATIC_ASSERT(sizeof(garden_vertex_t) == 40, "garden_vertex_t is the GPU vertex layout");
STATIC_ASSERT(sizeof(garden_instance_t) == 48, "garden_instance_t is the GPU instance layout");

/* As in docs/reference_diorama.webp: left of the path, from the back, a large
   white-flowering shrub, a green one, the pink one, a fern by a boulder and
   a large green shrub with a fern at the front; right of it the tree with
   the bench before it on gravel, a boulder and a fern by the bench's near
   end, shrubs along the front and the right edge, and one behind the tree. */
const garden_shrub_t GARDEN_SHRUBS[GARDEN_SHRUB_COUNT] = {
    { -3.80f, -3.60f, 0.95f, 1.25f, GARDEN_SHRUB_WHITE }, { -3.00f, -2.10f, 0.72f, 1.00f, GARDEN_SHRUB_GREEN },
    { -3.95f, -0.50f, 0.72f, 0.95f, GARDEN_SHRUB_PINK },  { -3.55f, 3.45f, 1.15f, 1.20f, GARDEN_SHRUB_GREEN },
    { 1.75f, 3.95f, 0.80f, 0.95f, GARDEN_SHRUB_GREEN },   { 3.80f, 3.20f, 0.95f, 1.15f, GARDEN_SHRUB_WHITE },
    { 4.30f, 1.40f, 0.60f, 0.80f, GARDEN_SHRUB_GREEN },   { 1.00f, -4.20f, 0.70f, 1.00f, GARDEN_SHRUB_GREEN },
};
const garden_boulder_t GARDEN_BOULDERS[GARDEN_BOULDER_COUNT] = {
    { -3.35f, 1.55f, { 0.55f, 0.28f, 0.42f }, 0.5f },  /* 0.40 m out of the ground */
    { 2.80f, 0.80f, { 0.42f, 0.30f, 0.36f }, -0.6f }, /* as high as the seat, under a metre across */
};
/* Five unequal roots, the longest towards the open lawn. */
const garden_root_t GARDEN_ROOTS[GARDEN_ROOT_COUNT] = {
    { 0.35f, 0.50f, 0.055f }, { 1.55f, 0.40f, 0.042f }, { 2.70f, 0.50f, 0.050f },
    { 3.90f, 0.34f, 0.038f }, { 5.05f, 0.47f, 0.050f },
};

/* Laid out offline by a seeded backtracking fill under garden.h's rules and
   kept as data. */
const u16 GARDEN_BOND[GARDEN_BOND_ROWS * GARDEN_BOND_COLS] = {
     120,  120,  120,  120,  424,  424,  424,  424,  308,  308,
     130,  130,  130,  130,  434,  434,  434,  434,  318,  318,
     720,  720,  720,  720,  444,  444,  444,  444,  328,  328,
     730,  730,  730,  730,  304,  304,  726,  726,  726,  726,
     740,  740,  740,  740,  314,  314,  736,  736,  736,  736,
     750,  750,  750,  750,  324,  324,  746,  746,  746,  746,
      60,   60,   60,  363,  363,  363,  756,  756,  756,  756,
      70,   70,   70,  373,  373,  373,    6,    6,  308,  308,
     360,  360,  360,  383,  383,  383,   16,   16,  318,  318,
     370,  370,  370,    3,    3,  665,  665,  665,  328,  328,
     380,  380,  380,   13,   13,  675,  675,  675,  308,  308,
       0,    0,  662,  662,  662,  685,  685,  685,  318,  318,
      10,   10,  672,  672,  672,  695,  695,  695,  328,  328,
     600,  600,  682,  682,  682,    5,    5,  367,  367,  367,
     610,  610,  692,  692,  692,   15,   15,  377,  377,  377,
     620,  620,    2,    2,  664,  664,  664,  387,  387,  387,
     630,  630,   12,   12,  674,  674,  674,  367,  367,  367,
     720,  720,  720,  720,  684,  684,  684,  377,  377,  377,
     730,  730,  730,  730,  694,  694,  694,  387,  387,  387,
     740,  740,  740,  740,    4,    4,  426,  426,  426,  426,
     750,  750,  750,  750,   14,   14,  436,  436,  436,  436,
      60,   60,   60,  663,  663,  663,  446,  446,  446,  446,
      70,   70,   70,  673,  673,  673,  306,  306,    8,    8,
     660,  660,  660,  683,  683,  683,  316,  316,   18,   18,
     670,  670,  670,  693,  693,  693,  326,  326,  608,  608,
     680,  680,  680,    3,    3,  365,  365,  365,  618,  618,
     690,  690,  690,   13,   13,  375,  375,  375,  628,  628,
     600,  600,  362,  362,  362,  385,  385,  385,  638,  638,
     610,  610,  372,  372,  372,    5,    5,  367,  367,  367,
     620,  620,  382,  382,  382,   15,   15,  377,  377,  377,
     630,  630,  302,  302,   64,   64,   64,  387,  387,  387,
       0,    0,  312,  312,   74,   74,   74,  367,  367,  367,
      10,   10,  322,  322,   64,   64,   64,  377,  377,  377,
     420,  420,  420,  420,   74,   74,   74,  387,  387,  387,
     430,  430,  430,  430,    4,    4,  426,  426,  426,  426,
     440,  440,  440,  440,   14,   14,  436,  436,  436,  436,
     660,  660,  660,  363,  363,  363,  446,  446,  446,  446,
     670,  670,  670,  373,  373,  373,    6,    6,  308,  308,
     680,  680,  680,  383,  383,  383,   16,   16,  318,  318,
     690,  690,  690,  303,  303,   65,   65,   65,  328,  328,
      60,   60,   60,  313,  313,   75,   75,   75,  308,  308,
      70,   70,   70,  323,  323,   65,   65,   65,  318,  318,
     600,  600,  362,  362,  362,   75,   75,   75,  328,  328,
     610,  610,  372,  372,  372,    5,    5,  667,  667,  667,
     620,  620,  382,  382,  382,   15,   15,  677,  677,  677,
     630,  630,  302,  302,   64,   64,   64,  687,  687,  687,
       0,    0,  312,  312,   74,   74,   74,  697,  697,  697,
      10,   10,  322,  322,  604,  604,  426,  426,  426,  426,
     420,  420,  420,  420,  614,  614,  436,  436,  436,  436,
     430,  430,  430,  430,  624,  624,  446,  446,  446,  446,
     440,  440,  440,  440,  634,  634,  306,  306,    8,    8,
     600,  600,  122,  122,  122,  122,  316,  316,   18,   18,
     610,  610,  132,  132,  132,  132,  326,  326,    8,    8,
     620,  620,   62,   62,   62,  365,  365,  365,   18,   18,
     630,  630,   72,   72,   72,  375,  375,  375,    8,    8,
      60,   60,   60,    3,    3,  385,  385,  385,   18,   18,
      70,   70,   70,   13,   13,  305,  305,  667,  667,  667,
     600,  600,   62,   62,   62,  315,  315,  677,  677,  677,
     610,  610,   72,   72,   72,  325,  325,  687,  687,  687,
     620,  620,  602,  602,  364,  364,  364,  697,  697,  697,
     630,  630,  612,  612,  374,  374,  374,   67,   67,   67,
       0,    0,  622,  622,  384,  384,  384,   77,   77,   77,
      10,   10,  632,  632,  304,  304,  126,  126,  126,  126,
     120,  120,  120,  120,  314,  314,  136,  136,  136,  136,
     130,  130,  130,  130,  324,  324,  726,  726,  726,  726,
     360,  360,  360,  363,  363,  363,  736,  736,  736,  736,
     370,  370,  370,  373,  373,  373,  746,  746,  746,  746,
     380,  380,  380,  383,  383,  383,  756,  756,  756,  756,
};

const garden_fern_t GARDEN_FERNS[GARDEN_FERN_COUNT] = {
    { -3.77f, 1.13f, 0.45f }, { -2.75f, 4.40f, 0.45f }, { 3.27f, 0.42f, 0.40f }, { 2.75f, 4.45f, 0.40f }, /* the first and third against the boulders' feet */
};

/* The gravel: a seating bay, a rounded rectangle whose path side lies under
   the path, so it meets the setts in a straight line along its whole
   length; 0.95 m of gravel before the seat, 0.7 m past its ends, 0.55 m
   behind it. Its outline wanders by a few centimetres only. */
#define GRAVEL_X        0.95f
#define GRAVEL_Z        (-0.525f)
#define GRAVEL_HALF_X   1.25f
#define GRAVEL_HALF_Z   1.475f
#define GRAVEL_CORNER_M 0.50f
#define GRAVEL_WOBBLE_M 0.04f

#define LAWN_RISE_M     0.25f /* the lawn reaches its height this far from path and gravel */
#define LAWN_STEP_M     0.012f
#define LAWN_ROLL_M     0.025f
#define MOUND_HEIGHT_M  0.075f
#define COLLAR_M        0.025f /* the soil heaped against the trunk's foot, over its flared base */
#define ROOT_RIDGE_M    0.05f  /* the ground's rise over a root, at the trunk */
#define ROOT_RIDGE_W_M  0.08f  /* its half width */
#define MOUND_RADIUS_M  0.80f
#define TRUNK_RADIUS_M  0.28f /* for the walker */
#define BENCH_RADIUS_M  0.36f

void garden_gravel_bounds(f32 lo[2], f32 hi[2]) {
    lo[0] = GRAVEL_X - GRAVEL_HALF_X - GRAVEL_WOBBLE_M;
    hi[0] = GRAVEL_X + GRAVEL_HALF_X + GRAVEL_WOBBLE_M;
    lo[1] = GRAVEL_Z - GRAVEL_HALF_Z - GRAVEL_WOBBLE_M;
    hi[1] = GRAVEL_Z + GRAVEL_HALF_Z + GRAVEL_WOBBLE_M;
}

static f32 smooth(f32 lo, f32 hi, f32 v) {
    f32 t = f32_clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/* Uniform in [0, 1) per lattice cell (lowbias32). */
static f32 cell_hash(i32 x, i32 z) {
    u32 h = (u32)x * 0x8da6b343u ^ (u32)z * 0xd8163841u;
    return random_fraction(lowbias32(h));
}

f32 garden_noise(f32 x, f32 z) {
    f32 fx = floorf(x), fz = floorf(z);
    i32 ix = (i32)fx, iz = (i32)fz;
    f32 u = x - fx, v = z - fz;
    u = u * u * (3.0f - 2.0f * u);
    v = v * v * (3.0f - 2.0f * v);
    f32 a = cell_hash(ix, iz), b = cell_hash(ix + 1, iz);
    f32 c = cell_hash(ix, iz + 1), d = cell_hash(ix + 1, iz + 1);
    return (a + (b - a) * u) * (1.0f - v) + (c + (d - c) * u) * v;
}

f32 garden_gravel_distance(f32 x, f32 z) {
    f32 qx = fabsf(x - GRAVEL_X) - (GRAVEL_HALF_X - GRAVEL_CORNER_M);
    f32 qz = fabsf(z - GRAVEL_Z) - (GRAVEL_HALF_Z - GRAVEL_CORNER_M);
    f32 ox = qx > 0.0f ? qx : 0.0f, oz = qz > 0.0f ? qz : 0.0f;
    f32 inside = qx > qz ? qx : qz;
    f32 box = sqrtf(ox * ox + oz * oz) + (inside < 0.0f ? inside : 0.0f) - GRAVEL_CORNER_M;
    return box + GRAVEL_WOBBLE_M * (garden_noise(1.7f * x + 3.1f, 1.7f * z + 8.4f) - 0.5f);
}

/* Distance into the lawn from the nearest path or gravel edge; <= 0 on them. */
static f32 lawn_distance(f32 x, f32 z) {
    f32 path   = x > GARDEN_PATH_X1 ? x - GARDEN_PATH_X1 : GARDEN_PATH_X0 - x;
    f32 gravel = garden_gravel_distance(x, z);
    return path < gravel ? path : gravel;
}

f32 garden_height(f32 x, f32 z) {
    f32 d = lawn_distance(x, z);
    if (d <= 0.0f)
        return 0.0f;
    f32 rx = x - TREE_BASE_X, rz = z - TREE_BASE_Z;
    f32 mound = MOUND_HEIGHT_M * expf(-(rx * rx + rz * rz) / (MOUND_RADIUS_M * MOUND_RADIUS_M)) +
                COLLAR_M * smooth(0.42f, 0.17f, sqrtf(rx * rx + rz * rz));
    /* A low ridge over each root, fading towards its end. */
    f32 ridge = 0.0f;
    if (rx * rx + rz * rz < 0.8f * 0.8f) {
        for (u32 i = 0; i < GARDEN_ROOT_COUNT; i++) {
            const garden_root_t *r = &GARDEN_ROOTS[i];
            f32 ux = cosf(r->azimuth), uz = sinf(r->azimuth);
            f32 along = rx * ux + rz * uz, across = -rx * uz + rz * ux;
            f32 t = f32_clamp((along - GARDEN_ROOT_START_M) / (r->length - GARDEN_ROOT_START_M), 0.0f, 1.0f);
            if (along < 0.0f)
                continue;
            f32 w = ROOT_RIDGE_W_M * (0.6f + 0.4f * (1.0f - t)) * r->radius / 0.08f;
            ridge = fmaxf(ridge, ROOT_RIDGE_M * powf(1.0f - t, 0.7f) * expf(-(across * across) / (w * w)));
        }
    }
    f32 roll  = LAWN_ROLL_M * garden_noise(0.6f * x + 11.3f, 0.6f * z + 4.7f);
    return smooth(0.0f, LAWN_RISE_M, d) * (LAWN_STEP_M + roll + mound + ridge);
}

garden_cover_t garden_cover(f32 x, f32 z) {
    garden_cover_t c = { 0 };
    if (x >= GARDEN_PATH_X0 && x <= GARDEN_PATH_X1)
        return c;
    /* The gravel thins into the grass over some 12 cm; the grass reaches a
       few centimetres into it. */
    f32 gd = garden_gravel_distance(x, z), pd = x > GARDEN_PATH_X1 ? x - GARDEN_PATH_X1 : GARDEN_PATH_X0 - x;
    c.gravel = smooth(0.07f, -0.06f, gd);
    f32 g = fminf(smooth(0.01f, 0.12f, pd), smooth(-0.05f, 0.10f, gd));
    f32 rx = x - TREE_BASE_X, rz = z - TREE_BASE_Z;
    g *= 1.0f - 0.45f * expf(-(rx * rx + rz * rz) / (0.33f * 0.33f)); /* turf thinning at the trunk, up to its bark */
    g *= 0.72f + 0.28f * garden_noise(0.9f * x + 5.2f, 0.9f * z + 1.9f);
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *s = &GARDEN_SHRUBS[i];
        g *= 0.6f + 0.4f * smooth(0.35f, 1.0f, hypotf(x - s->x, z - s->z) / s->radius); /* the lawn runs in under the skirt */
    }
    for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++) {
        const garden_boulder_t *b = &GARDEN_BOULDERS[i];
        f32 cy = cosf(b->yaw), sy = sinf(b->yaw), dx = x - b->x, dz = z - b->z;
        f32 lx = (cy * dx - sy * dz) / b->half[0], lz = (sy * dx + cy * dz) / b->half[2];
        g *= smooth(0.80f, 0.98f, hypotf(lx, lz));
    }
    for (u32 i = 0; i < GARDEN_FERN_COUNT; i++)
        g *= smooth(0.08f, 0.25f, hypotf(x - GARDEN_FERNS[i].x, z - GARDEN_FERNS[i].z));
    c.grass = g;
    return c;
}

static void push_out(f32 *x, f32 *z, f32 cx, f32 cz, f32 r) {
    f32 dx = *x - cx, dz = *z - cz, d = hypotf(dx, dz);
    if (d >= r)
        return;
    if (d < 1.0e-4f) {
        dx = 1.0f;
        dz = 0.0f;
        d  = 1.0f;
    }
    *x = cx + dx / d * r;
    *z = cz + dz / d * r;
}

void garden_collide(f32 *x, f32 *z, f32 radius) {
    ASSERT(x != NULL && z != NULL);
    for (int pass = 0; pass < 2; pass++) { /* twice: one circle may push into the next */
        push_out(x, z, TREE_BASE_X, TREE_BASE_Z, TRUNK_RADIUS_M + radius);
        for (int k = -1; k <= 1; k++)
            push_out(x, z, GARDEN_BENCH_X - 0.03f, GARDEN_BENCH_Z + (f32)k * 0.5f, BENCH_RADIUS_M + radius);
        for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++) {
            const garden_boulder_t *b = &GARDEN_BOULDERS[i];
            f32 r = 0.9f * (b->half[0] > b->half[2] ? b->half[0] : b->half[2]);
            push_out(x, z, b->x, b->z, r + radius);
        }
        for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
            push_out(x, z, GARDEN_SHRUBS[i].x, GARDEN_SHRUBS[i].z, 0.85f * GARDEN_SHRUBS[i].radius + radius);
    }
}

void garden_begin(garden_t *g, arena_t *arena) {
    ASSERT(g != NULL && arena != NULL);
    *g = (garden_t){
        .vertices  = ARENA_NEW_N(arena, garden_vertex_t, GARDEN_MAX_VERTICES),
        .indices   = ARENA_NEW_N(arena, u32, GARDEN_MAX_INDICES),
        .instances = ARENA_NEW_N(arena, garden_instance_t, GARDEN_MAX_INSTANCES),
        .cover     = ARENA_NEW_N(arena, u8, GARDEN_COVER_SIDE * GARDEN_COVER_SIDE * 4u),
    };
}
