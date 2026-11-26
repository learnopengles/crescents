#include "world/garden.h"
#include "core/random.h"
#include "core/math.h"

#include <math.h>
#include <string.h>

#define DEG (PI_F32 / 180.0f)
#define GOLDEN_ANGLE (137.507764f * DEG)
#define TUFT_SIDE 300u /* 900 tufts / m^2 */
#define TUFT_ROOT_RADIUS_M 0.012f
#define LAWN_MIN_LENGTH_M 0.045f
#define LAWN_EXTRA_LENGTH_M 0.035f
#define SHOULDER_MIN_LENGTH_M 0.03f
#define SHOULDER_EXTRA_LENGTH_M 0.02f
#define MEADOW_MIN_LENGTH_M 0.15f
#define MEADOW_EXTRA_LENGTH_M 0.10f
#define LAWN_NOISE_SCALE_M 0.7f
#define MOSS_RADIUS_M 0.6f
#define MOSS_MIN_LENGTH_M 0.03f
#define MOSS_EXTRA_LENGTH_M 0.02f
#define LAWN_FLOWERS 1400u
#define FALLEN_PETALS 50000u
#define SHRUB_LITTER  160u /* fallen leaves under each shrub */
#define SEAT_PETALS 40u
#define PETAL_GAP_M 0.003f /* hard ground: centres no closer, so they overlap a little */
#define PETAL_DOWNWIND_M 0.6f
#define PETAL_WIND_STD_M 0.5f
#define PETAL_SPREAD_STD_M 0.9f
#define PETAL_BUCKETS 16384u
#define FROND_HALF_WIDTH 0.17f
#define FROND_FOLD (12.0f * DEG)
#define BLADE_BEND (50.0f * DEG)

/* All mutable state belongs to a build. The small mesh builders need no arena. */
typedef struct {
    garden_t *g;
    u32       rng;
} plants_t;


static fvec3 position(const garden_instance_t *a) {
    return (fvec3){ a->pos[0], a->pos[1], a->pos[2] };
}

/* Uniform solid angle in a cone, including the axis; used for leaf faces. */
static fvec3 cone(plants_t *p, fvec3 n, f32 angle) {
    f32   c = rng_range(&p->rng, cosf(angle), 1.0f), a = rng_range(&p->rng, 0, 2 * PI_F32);
    fvec3 side = fvec3_rotate(fvec3_perpendicular(n), n, a);
    return fvec3_add(fvec3_scale(n, c), fvec3_scale(side, sqrtf(1 - c * c)));
}

static void quaternion(fvec3 y, fvec3 z, f32 q[4]) {
    fvec3 x  = fvec3_cross(y, z);
    f32   tr = x.x + y.y + z.z;
    if (tr > 0) {
        f32 s = 2 * sqrtf(1 + tr);
        q[0]  = (y.z - z.y) / s;
        q[1]  = (z.x - x.z) / s;
        q[2]  = (x.y - y.x) / s;
        q[3]  = s * 0.25f;
    } else if (x.x > y.y && x.x > z.z) {
        f32 s = 2 * sqrtf(1 + x.x - y.y - z.z);
        q[0]  = s * 0.25f;
        q[1]  = (y.x + x.y) / s;
        q[2]  = (z.x + x.z) / s;
        q[3]  = (y.z - z.y) / s;
    } else if (y.y > z.z) {
        f32 s = 2 * sqrtf(1 + y.y - x.x - z.z);
        q[0]  = (y.x + x.y) / s;
        q[1]  = s * 0.25f;
        q[2]  = (z.y + y.z) / s;
        q[3]  = (z.x - x.z) / s;
    } else {
        f32 s = 2 * sqrtf(1 + z.z - x.x - y.y);
        q[0]  = (z.x + x.z) / s;
        q[1]  = (z.y + y.z) / s;
        q[2]  = s * 0.25f;
        q[3]  = (x.y - y.x) / s;
    }
    f32 inv = 1 / sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (u32 i = 0; i < 4; i++)
        q[i] *= inv;
}

static fvec3 turn(const f32 q[4], fvec3 v) {
    fvec3 axis = { q[0], q[1], q[2] }, t = fvec3_scale(fvec3_cross(axis, v), 2);
    return fvec3_add(v, fvec3_add(fvec3_scale(t, q[3]), fvec3_cross(axis, t)));
}

static garden_instance_t instance(plants_t *p, fvec3 at, f32 size, fvec3 y, f32 spin) {
    garden_instance_t a = {
        .pos = { at.x, at.y, at.z }, .size = size, .seed = rng_unit(&p->rng), .sky = 1
    };
    quaternion(y, fvec3_rotate(fvec3_perpendicular(y), y, spin), a.quat);
    return a;
}

static void color(plants_t *p, garden_instance_t *a, f32 r, f32 g, f32 b) {
    f32 light = rng_range(&p->rng, 0.88f, 1.12f), hue = rng_range(&p->rng, -4, 4);
    a->color[0] = (u8)f32_clamp(r * light + hue, 0, 255);
    a->color[1] = (u8)f32_clamp(g * light, 0, 255);
    a->color[2] = (u8)f32_clamp(b * light - hue, 0, 255);
    a->color[3] = 255;
}

static void swap(garden_instance_t *a, garden_instance_t *b) {
    garden_instance_t t = *a;
    *a                  = *b;
    *b                  = t;
}

static void shuffle(plants_t *p, u32 first, u32 count) {
    for (u32 i = count; i > 1; i--)
        swap(&p->g->instances[first + i - 1], &p->g->instances[first + (u32)(rng_unit(&p->rng) * i)]);
}

/* ---- small meshes --------------------------------------------------------- */

static tree_element_vertex_t element(fvec3 pos, fvec3 normal, f32 u, f32 v) {
    return (tree_element_vertex_t){ .pos    = { pos.x, pos.y, pos.z },
                                    .normal = { normal.x, normal.y, normal.z },
                                    .uv     = { u, v } };
}

static void triangle(tree_element_vertex_t *out, u32 *n, tree_element_vertex_t a,
                     tree_element_vertex_t b, tree_element_vertex_t c) {
    fvec3 pa = { a.pos[0], a.pos[1], a.pos[2] }, pb = { b.pos[0], b.pos[1], b.pos[2] },
          pc     = { c.pos[0], c.pos[1], c.pos[2] };
    fvec3 normal = { a.normal[0] + b.normal[0] + c.normal[0],
                     a.normal[1] + b.normal[1] + c.normal[1],
                     a.normal[2] + b.normal[2] + c.normal[2] };
    bool  ccw    = fvec3_dot(fvec3_cross(fvec3_sub(pb, pa), fvec3_sub(pc, pa)), normal) >= 0;
    out[(*n)++]  = a;
    out[(*n)++]  = ccw ? b : c;
    out[(*n)++]  = ccw ? c : b;
}

static fvec3 blade_axis(f32 t) {
    return (fvec3){ 0, sinf(BLADE_BEND * t) / BLADE_BEND, (1 - cosf(BLADE_BEND * t)) / BLADE_BEND };
}

void garden_blade_tip(f32 out[3]) {
    fvec3 a = blade_axis(1);
    out[0]  = a.x;
    out[1]  = a.y;
    out[2]  = a.z;
}

/* A blade through the given rows (fraction along it, width in lengths),
   closed by a tip; uv x across, y along. */
static u32 blade(tree_element_vertex_t *out, const f32 (*rows)[2], u32 row_count) {
    tree_element_vertex_t previous[2];
    u32                   n = 0;
    for (u32 i = 0; i < row_count; i++) {
        tree_element_vertex_t row[2];
        f32                   t = rows[i][0], angle = BLADE_BEND * t;
        for (u32 edge = 0; edge < 2; edge++) {
            f32   sign   = edge ? 1.0f : -1.0f;
            fvec3 pos    = blade_axis(t);
            pos.x        = sign * rows[i][1] * 0.5f;
            fvec3 normal = { sign * sinf(20 * DEG), sinf(angle) * cosf(20 * DEG),
                             -cosf(angle) * cosf(20 * DEG) };
            row[edge]    = element(pos, normal, (f32)edge, t);
        }
        if (i) {
            triangle(out, &n, previous[0], previous[1], row[1]);
            triangle(out, &n, previous[0], row[1], row[0]);
        }
        previous[0] = row[0];
        previous[1] = row[1];
    }
    tree_element_vertex_t tip =
        element(blade_axis(1), (fvec3){ 0, sinf(BLADE_BEND), -cosf(BLADE_BEND) }, 0.5f, 1);
    triangle(out, &n, previous[0], previous[1], tip);
    return n;
}

void garden_blade_mesh(tree_element_vertex_t out[GARDEN_BLADE_VERTICES]) {
    static const f32 rows[4][2] = {
        { 0, 0.030f }, { 1.0f / 3, 0.034f }, { 2.0f / 3, 0.026f }, { 0.9f, 0.012f }
    };
    u32 n = blade(out, rows, 4);
    ASSERT(n == GARDEN_BLADE_VERTICES);
}

void garden_blade_light_mesh(tree_element_vertex_t out[GARDEN_BLADE_LIGHT_VERTICES]) {
    static const f32 rows[3][2] = { { 0, 0.030f }, { 1.0f / 3, 0.034f }, { 2.0f / 3, 0.026f } };
    u32 n = blade(out, rows, 3);
    ASSERT(n == GARDEN_BLADE_LIGHT_VERTICES);
}

/* A forward-swept row of narrow lances, separated even at their widest.
   Shader counterpart needs only abs, pow, floor and sin; no pinna table. */
f32 garden_frond_cover(f32 u, f32 v) {
    if (u < 0 || u > 1 || v < 0 || v > 1)
        return 0;
    f32 a = fabsf(2 * u - 1), envelope = powf(4 * v * (1 - v), 0.4f);
    if (a <= 0.018f)
        return 1;
    if (a >= envelope)
        return 0;
    f32 t = a / envelope, phase = 32 * v - 0.65f * t;
    /* Each pinna lobed along its length: seven rounded teeth. */
    return fabsf(phase - floorf(phase) - 0.5f) < 0.40f * sinf(PI_F32 * t) * (0.72f + 0.28f * fabsf(sinf(7 * PI_F32 * t))) ? 1 : 0;
}

static tree_element_vertex_t frond_vertex(f32 x, f32 v) {
    f32   k = 5 * PI_F32 / 6, slope = 0.5f * k * cosf(k * v) - 0.9f * v;
    fvec3 normal =
        fvec3_normalize((fvec3){ x == 0 ? 0 : (x < 0 ? 1 : -1) * tanf(FROND_FOLD), 1, -slope });
    return element((fvec3){ x, 0.5f * sinf(k * v) - 0.45f * v * v + fabsf(x) * tanf(FROND_FOLD), v }, normal,
                   0.5f + x / (2 * FROND_HALF_WIDTH), v);
}

void garden_frond_mesh(tree_element_vertex_t out[GARDEN_FROND_VERTICES]) {
    u32 n = 0;
    for (u32 i = 0; i < GARDEN_FROND_SEGMENTS; i++) {
        f32 v0 = (f32)i / GARDEN_FROND_SEGMENTS, v1 = (f32)(i + 1) / GARDEN_FROND_SEGMENTS;
        for (u32 side = 0; side < 2; side++) {
            f32 x0 = ((f32)side - 1) * FROND_HALF_WIDTH, x1 = (f32)side * FROND_HALF_WIDTH;
            tree_element_vertex_t a = frond_vertex(x0, v0), b = frond_vertex(x1, v0),
                                  c = frond_vertex(x1, v1), d = frond_vertex(x0, v1);
            triangle(out, &n, a, b, c);
            triangle(out, &n, a, c, d);
        }
    }
}

void garden_frond_shadow_mesh(tree_element_vertex_t out[GARDEN_FROND_SHADOW_VERTICES]) {
    /* Per-segment midpoint quadrature of the mask, not a guessed global
       opacity. Both halves are planar within a segment, so the Jacobian
       is constant. Preserve their true area when flattening the V. */
    enum { SAMPLES = 128 };
    u32 n = 0;
    for (u32 i = 0; i < GARDEN_FROND_SEGMENTS; i++) {
        f32 v0 = (f32)i / GARDEN_FROND_SEGMENTS, v1 = (f32)(i + 1) / GARDEN_FROND_SEGMENTS;
        f32 coverage = 0;
        for (u32 y = 0; y < SAMPLES; y++)
            for (u32 x = 0; x < SAMPLES; x++)
                coverage += garden_frond_cover(((f32)x + 0.5f) / SAMPLES,
                                               v0 + (v1 - v0) * ((f32)y + 0.5f) / SAMPLES);
        coverage                /= SAMPLES * SAMPLES;
        tree_element_vertex_t a = frond_vertex(0, v0), b = frond_vertex(0, v1);
        f32                   dz = v1 - v0, dy = b.pos[1] - a.pos[1], len2 = dz * dz + dy * dy;
        f32 half                 = FROND_HALF_WIDTH * coverage *
                                   sqrtf(1 + tanf(FROND_FOLD) * tanf(FROND_FOLD) * dz * dz / len2);
        tree_element_vertex_t al = a, ar = a, bl = b, br = b;
        al.pos[0] = bl.pos[0] = -half;
        ar.pos[0] = br.pos[0] = half;
        triangle(out, &n, al, ar, br);
        triangle(out, &n, al, br, bl);
    }
}

void garden_petal_mesh(tree_element_vertex_t out[GARDEN_PETAL_VERTICES]) {
    /* A fallen petal or floret, free of the attached flower's folded claw, evaluated on its own
       to avoid its 5 kB whole-flower temporary on the browser's stack. */
    const f32 length = 0.44f, width = 0.40f, start = 21 * DEG, end = 31 * DEG, mean = 26 * DEG;
    tree_element_vertex_t v[3][3];
    f32                   k = (end - start) / length;
    for (u32 i = 0; i < 3; i++)
        for (u32 j = 0; j < 3; j++) {
            f32   along = 0.5f * i * length, across = 0.5f * ((f32)j - 1) * width,
                  theta  = start + k * along;
            fvec3 flat   = { -sinf(theta), cosf(theta), 0 };
            fvec3 normal = fvec3_normalize(
                fvec3_sub(flat, (fvec3){ 0, 0, (2 * across / width) * tanf(30 * DEG) }));
            fvec3 pos = { 0.02f + (sinf(theta) - sinf(start)) / k, (cosf(start) - cosf(theta)) / k,
                          across };
            pos       = fvec3_add(pos, fvec3_scale(flat, 0.25f * width * tanf(30 * DEG) *
                                                             powf(2 * across / width, 2)));
            v[i][j]   = element(pos, normal, 0.5f * j, 0.5f * i);
        }
    u32 n = 0;
    for (u32 i = 0; i < 2; i++)
        for (u32 j = 0; j < 2; j++) {
            triangle(out, &n, v[i][j], v[i][j + 1], v[i + 1][j + 1]);
            triangle(out, &n, v[i][j], v[i + 1][j + 1], v[i + 1][j]);
        }
    f32 lo = 1e9f, hi = -1e9f, mean_y = 0;
    for (u32 i = 0; i < n; i++) {
        f32 x = out[i].pos[0], y = out[i].pos[1], nx = out[i].normal[0], ny = out[i].normal[1];
        out[i].pos[0]     = -out[i].pos[2];
        out[i].pos[1]     = -sinf(mean) * x + cosf(mean) * y;
        out[i].pos[2]     = cosf(mean) * x + sinf(mean) * y;
        out[i].normal[0]  = -out[i].normal[2];
        out[i].normal[1]  = -sinf(mean) * nx + cosf(mean) * ny;
        out[i].normal[2]  = cosf(mean) * nx + sinf(mean) * ny;
        lo                = fminf(lo, out[i].pos[2]);
        hi                = fmaxf(hi, out[i].pos[2]);
        mean_y           += out[i].pos[1] / n;
    }
    for (u32 i = 0; i < n; i++) {
        out[i].pos[0] /= hi - lo;
        out[i].pos[1]  = (out[i].pos[1] - mean_y) / (hi - lo);
        out[i].pos[2]  = (out[i].pos[2] - 0.5f * (lo + hi)) / (hi - lo);
    }
}

/* Affine extension of a triangle's position and normal maps, also beyond
   its uv edges. Keeps the original interpolated normals in the seen area. */
static tree_element_vertex_t extend_triangle(const tree_element_vertex_t *a, f32 u, f32 v) {
    f32 x1 = a[1].uv[0] - a[0].uv[0], y1 = a[1].uv[1] - a[0].uv[1];
    f32 x2 = a[2].uv[0] - a[0].uv[0], y2 = a[2].uv[1] - a[0].uv[1];
    f32 b = ((u - a[0].uv[0]) * y2 - (v - a[0].uv[1]) * x2) / (x1 * y2 - y1 * x2);
    f32 c = (x1 * (v - a[0].uv[1]) - y1 * (u - a[0].uv[0])) / (x1 * y2 - y1 * x2);
    tree_element_vertex_t out = {.uv = {u, v}};
    for (u32 j = 0; j < 3; j++) {
        out.pos[j] = a[0].pos[j] + b * (a[1].pos[j] - a[0].pos[j]) + c * (a[2].pos[j] - a[0].pos[j]);
        out.normal[j] =
            a[0].normal[j] + b * (a[1].normal[j] - a[0].normal[j]) + c * (a[2].normal[j] - a[0].normal[j]);
    }
    return out;
}

void garden_leaf_mesh(tree_element_vertex_t out[GARDEN_LEAF_VERTICES]) {
    tree_element_vertex_t blade[TREE_LEAF_VERTICES]; /* 960 bytes */
    tree_leaf_mesh(blade);
    u32 n = 0;
    /* Tangents to 1.5 sqrt(3v)(1-v) at v=1/9 and v=1 meet at
       (v=11/27, |a|=8sqrt(3)/9), with midrib intercepts -5/27 and 1.
       Total uv area .912383, against 1 for the two original quads.
       A tiny outward margin protects containment after float rounding. */
    for (u32 half = 0; half < 2; half++) {
        const tree_element_vertex_t *a = blade + half * 6;
        f32 side = half ? 1.0f : -1.0f;
        tree_element_vertex_t b = extend_triangle(a, .5f, -5.0f / 27 - .00001f);
        tree_element_vertex_t t = extend_triangle(a, .5f, 1.00001f);
        tree_element_vertex_t e =
            extend_triangle(a, .5f + side * (4 * sqrtf(3.0f) / 9 + .00001f), 11.0f / 27);
        triangle(out, &n, b, e, t);
    }
}

f32 garden_floret_cover(f32 u, f32 v) {
    /* garden.glsl holds the same five-lobed corolla, step for step. */
    f32 x = 2 * u - 1, y = 2.2f * v - 1.1f;
    f32 r = sqrtf(x * x + y * y);
    f32 lobes = .50f + .50f * powf(fabsf(cosf(2.5f * atan2f(y, x))), .6f);
    return r <= .95f * lobes ? 1.0f : 0.0f;
}

void garden_floret_mesh(tree_element_vertex_t out[GARDEN_FLORET_VERTICES]) {
    tree_element_vertex_t petal[GARDEN_PETAL_VERTICES];
    garden_petal_mesh(petal);
    /* Three supporting lines of the five-lobed corolla, expanded outwards
       before rounding. The flat plane goes through the near mesh's central
       eye so its contact with the cyme survives the LOD transition. */
    const f32 uv[3][2] = {{-.14548f, .92785f}, {.33095f, -.35459f}, {1.34122f, .90826f}};
    tree_element_vertex_t v[3];
    for (u32 k = 0; k < 3; k++) {
        v[k] = (tree_element_vertex_t){.uv = {uv[k][0], uv[k][1]}};
        v[k].pos[0] = (uv[k][0] - .5f) * (petal[1].pos[0] - petal[0].pos[0]) * 2;
        v[k].pos[1] = petal[2].pos[1]; /* central eye, uv (.5, .5) */
        v[k].pos[2] = uv[k][1] - .5f;
        v[k].normal[0] = (uv[k][0] - .5f) * 2 * (petal[1].normal[0] - petal[0].normal[0]);
        v[k].normal[1] = .95f;
        v[k].normal[2] = petal[1].normal[2] * (1 - 2 * uv[k][1]);
    }
    u32 n = 0;
    triangle(out, &n, v[0], v[1], v[2]);
}

/* ---- lawn ----------------------------------------------------------------- */

static f32 boulder_distance(f32 x, f32 z) {
    f32 nearest = 100;
    for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++) {
        const garden_boulder_t *b  = &GARDEN_BOULDERS[i];
        f32                     dx = x - b->x, dz = z - b->z, c = cosf(b->yaw), s = sinf(b->yaw);
        f32 lx = (c * dx - s * dz) / b->half[0], lz = (s * dx + c * dz) / b->half[2];
        nearest = fminf(nearest, (sqrtf(lx * lx + lz * lz) - 1) * fminf(b->half[0], b->half[2]));
    }
    return nearest;
}

/* garden_cover has soft transitions; never put a root into a solid foot
   or into the small bare centre of the root flare. */
/* Whether a root at (x, z) may grow: off the path, the gravel, the rocks,
   the trunk, the shrubs' and ferns' centres; with `margin` metres to spare
   (a tuft whose centre passes with a margin passes for all its blades). */
static bool root_clear(f32 x, f32 z, f32 m) {
    if (fabsf(x) > WORLD_SLAB_HALF_SIZE_M - m || fabsf(z) > WORLD_SLAB_HALF_SIZE_M - m ||
        (x >= GARDEN_PATH_X0 - m && x <= GARDEN_PATH_X1 + m) ||
        hypotf(x - TREE_BASE_X, z - TREE_BASE_Z) < 0.2f + m || garden_gravel_distance(x, z) <= -0.045f + 2 * m || /* tufts grow a little into the gravel */
        boulder_distance(x, z) <= 2 * m)
        return false;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        if (hypotf(x - GARDEN_SHRUBS[i].x, z - GARDEN_SHRUBS[i].z) <= 0.35f * GARDEN_SHRUBS[i].radius + m)
            return false;
    for (u32 i = 0; i < GARDEN_FERN_COUNT; i++)
        if (hypotf(x - GARDEN_FERNS[i].x, z - GARDEN_FERNS[i].z) <= 0.08f + m)
            return false;
    return true;
}

static bool root_allowed(f32 x, f32 z) {
    return root_clear(x, z, 0);
}

/* How far (x, z) is from a hard edge: the path, the gravel, the slab's rim. */
static f32 edge_distance(f32 x, f32 z) {
    f32 path = x > GARDEN_PATH_X1 ? x - GARDEN_PATH_X1 : GARDEN_PATH_X0 - x;
    f32 rim  = WORLD_SLAB_HALF_SIZE_M - fmaxf(fabsf(x), fabsf(z));
    return fminf(fminf(path, garden_gravel_distance(x, z)), rim);
}

static f32 ease(f32 lo, f32 hi, f32 v) {
    f32 t = f32_clamp((v - lo) / (hi - lo), 0, 1);
    return t * t * (3 - 2 * t);
}

/* 0 in open lawn, 1 in the low mossy turf round the trunk and under the
   shrubs' skirts, soft between. */
static f32 mossiness(f32 x, f32 z) {
    /* Patchy round the trunk: a few longer blades stand against its bark. */
    f32 m = (1 - f32_clamp((hypotf(x - TREE_BASE_X, z - TREE_BASE_Z) - MOSS_RADIUS_M) / 0.5f, 0, 1)) *
            (0.55f + 0.45f * ease(0.35f, 0.65f, garden_noise(x * 9.0f + 1.7f, z * 9.0f + 6.1f)));
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        f32 d = hypotf(x - GARDEN_SHRUBS[i].x, z - GARDEN_SHRUBS[i].z) / GARDEN_SHRUBS[i].radius;
        m = fmaxf(m, 1 - f32_clamp((d - 0.9f) / 0.35f, 0, 1));
    }
    return m;
}

/* The lawn as it is kept: 1 in the mown shoulder, 30 to 50 cm along the
   path and round the gravel; 0 beyond, soft between. */
static f32 shoulder(f32 x, f32 z) {
    f32 path = x > GARDEN_PATH_X1 ? x - GARDEN_PATH_X1 : GARDEN_PATH_X0 - x;
    f32 w    = 0.40f + 0.20f * (garden_noise(x * 1.1f + 3.3f, z * 1.1f + 7.7f) - 0.5f);
    return 1 - ease(w - 0.08f, w + 0.08f, fminf(path, garden_gravel_distance(x, z)));
}

/* 1 in the meadow: patches a metre or two across, beyond the shoulder, away
   from the trunk's and the shrubs' mossy feet. */
static f32 meadow(f32 x, f32 z) {
    return ease(0.48f, 0.58f, garden_noise(x * 0.55f + 21.3f, z * 0.55f + 4.1f)) * (1 - shoulder(x, z)) *
           (1 - mossiness(x, z));
}

/* The lawn's length at (x, z): 3 to 5 cm in the shoulder, 4.5 to 8 cm in
   the lawn beyond, 15 to 25 cm in the meadow, low and mossy near the tree
   and the shrubs. */
/* 1 in the tufts of the lawn's own grass that stand against the trunk's
   foot, in front of its bark between the roots; 0 elsewhere. */
static f32 foot_tuft(f32 x, f32 z) {
    f32 r = hypotf(x - TREE_BASE_X, z - TREE_BASE_Z);
    return r < 0.55f && garden_noise(x * 14.0f + 3.1f, z * 14.0f + 7.9f) > 0.45f ? 1.0f - ease(0.35f, 0.55f, r) : 0.0f;
}

static f32 lawn_length(f32 x, f32 z, f32 grass) {
    f32 slow  = garden_noise(x / LAWN_NOISE_SCALE_M + 6.1f, z / LAWN_NOISE_SCALE_M + 2.3f);
    f32 open  = LAWN_MIN_LENGTH_M + LAWN_EXTRA_LENGTH_M * grass * slow;
    f32 tall  = MEADOW_MIN_LENGTH_M + MEADOW_EXTRA_LENGTH_M * slow;
    f32 len   = open + (tall - open) * meadow(x, z);
    f32 mown  = SHOULDER_MIN_LENGTH_M + SHOULDER_EXTRA_LENGTH_M * slow;
    len      += (mown - len) * shoulder(x, z);
    f32 moss  = MOSS_MIN_LENGTH_M + MOSS_EXTRA_LENGTH_M * slow;
    len += (moss - len) * mossiness(x, z);
    return fmaxf(len, 0.11f * foot_tuft(x, z));
}

/* The lawn tile (garden.h) a root at (x, z) lies in. */
static u32 in_tile(f32 x, f32 z) {
    i32 i = (i32)floorf((x + WORLD_SLAB_HALF_SIZE_M) / GARDEN_LAWN_TILE_M), j = (i32)floorf((z + WORLD_SLAB_HALF_SIZE_M) / GARDEN_LAWN_TILE_M);
    i = i < 0 ? 0 : (i >= (i32)GARDEN_LAWN_TILES ? (i32)GARDEN_LAWN_TILES - 1 : i);
    j = j < 0 ? 0 : (j >= (i32)GARDEN_LAWN_TILES ? (i32)GARDEN_LAWN_TILES - 1 : j);
    return (u32)j * GARDEN_LAWN_TILES + (u32)i;
}

/* The cover map's channel c (garden.h) at (x, z), 0..1. */
static f32 cover_at(const garden_t *g, f32 x, f32 z, u32 c) {
    i32 i = (i32)((x + WORLD_SLAB_HALF_SIZE_M) * (GARDEN_COVER_SIDE / 10.0f)), j = (i32)((z + WORLD_SLAB_HALF_SIZE_M) * (GARDEN_COVER_SIDE / 10.0f));
    i = i < 0 ? 0 : i >= (i32)GARDEN_COVER_SIDE ? (i32)GARDEN_COVER_SIDE - 1 : i;
    j = j < 0 ? 0 : j >= (i32)GARDEN_COVER_SIDE ? (i32)GARDEN_COVER_SIDE - 1 : j;
    return g->cover[4 * ((u32)j * GARDEN_COVER_SIDE + (u32)i) + c] / 255.0f;
}

/* A blade's width (garden_instance_t's colour a), times the mesh's own. */
static void blade_width(garden_instance_t *a, f32 width) {
    a->color[3] = (u8)f32_clamp(width * 85.0f + 0.5f, 1, 255);
}

/* The lawn (shoulder, meadow, lawn_length): tufts of fine blades with
   some broader ones, leaf rosettes of daisy and plantain and trefoils of
   clover among them, dense and short in the mown shoulder, fewer and long
   in the meadow, sparse and mossy under the crown, thin in a few trodden
   spots. Its colour changes at the garden's scale: yellow-green in the open
   sun, deeper green where the sky is low and damp, olive under the crown. */
static void grass(plants_t *p) {
    garden_t *g = p->g;
    garden_set_begin(g, GARDEN_KIND_BLADE, false);
    g->lawn_set = g->set_count;
    u32 first = g->instance_count, per_tile = TUFT_SIDE / GARDEN_LAWN_TILES;
    STATIC_ASSERT(TUFT_SIDE % GARDEN_LAWN_TILES == 0, "whole tufts per tile");
    for (u32 tile = 0; tile < GARDEN_LAWN_TILES * GARDEN_LAWN_TILES; tile++) {
        u32 tile_first = g->instance_count;
        g->lawn_tiles[tile] = tile_first - first;
        for (u32 tj = 0; tj < per_tile; tj++)
        for (u32 ti = 0; ti < per_tile; ti++) {
            u32 i = (tile % GARDEN_LAWN_TILES) * per_tile + ti, j = (tile / GARDEN_LAWN_TILES) * per_tile + tj;
            f32 x     = -WORLD_SLAB_HALF_SIZE_M + ((f32)i + rng_unit(&p->rng)) * (10.0f / TUFT_SIDE);
            f32 z     = -WORLD_SLAB_HALF_SIZE_M + ((f32)j + rng_unit(&p->rng)) * (10.0f / TUFT_SIDE);
            f32 cover = garden_cover(x, z).grass;
            /* A few thin, trodden spots. */
            f32 worn = ease(0.78f, 0.86f, garden_noise(x * 1.6f + 51.0f, z * 1.6f + 27.0f));
            if (rng_unit(&p->rng) >= cover * (1 - 0.5f * worn) || !root_allowed(x, z))
                continue;
            f32  mown    = shoulder(x, z), tall = meadow(x, z), crown = cover_at(g, x, z, 3);
            f32  sky     = cover_at(g, x, z, 2);
            f32  length  = lawn_length(x, z, cover) * (1 - 0.6f * ease(0.15f, 0.45f, crown) * (1 - foot_tuft(x, z)));
            /* Unmown against part of a boulder's foot: taller tufts. */
            length = fmaxf(length, 0.16f * (1 - ease(0.03f, 0.15f, boulder_distance(x, z))) *
                                   ease(0.45f, 0.6f, garden_noise(x * 4.0f + 61.0f, z * 4.0f + 3.0f)));
            /* A slow direction field: neighbouring clumps lean together. */
            f32  heading = 4 * PI_F32 * garden_noise(x * 0.5f + 3.7f, z * 0.5f + 8.1f) + rng_range(&p->rng, -0.5f, 0.5f);
            f32  edge    = edge_distance(x, z), tuft_moss = fmaxf(mossiness(x, z), ease(0.2f, 0.5f, crown));
            /* The gravel's and the rocks' distances stretch by up to two:
               twice the root radius covers them. */
            bool clear   = root_clear(x, z, TUFT_ROOT_RADIUS_M);
            bool over_rim = false;
            if (edge < 0.06f) {
                /* Lean out over the stone, or over the slab's rim. */
                f32 ex = x > GARDEN_PATH_X1 && x - GARDEN_PATH_X1 <= edge + 1e-4f ? -1.0f
                         : x < GARDEN_PATH_X0 && GARDEN_PATH_X0 - x <= edge + 1e-4f ? 1.0f : 0.0f;
                if (ex != 0)
                    heading = atan2f(ex, 0) + rng_range(&p->rng, -0.4f, 0.4f);
                over_rim = WORLD_SLAB_HALF_SIZE_M - fmaxf(fabsf(x), fabsf(z)) <= edge + 1e-4f;
                if (over_rim) /* turned by noise */
                    heading = (fabsf(x) > fabsf(z) ? atan2f(x, 0) : atan2f(0, z)) +
                              0.8f * (garden_noise(x * 23.0f, z * 23.0f) - 0.5f);
            }
            /* Garden-scale colour (sRGB bytes): lawn green, yellow-green in
               the open sun, deeper green in damp shade, olive under the
               crown and in the moss. */
            f32 sun = ease(0.75f, 0.95f, sky) * (1 - crown), damp = ease(0.75f, 0.45f, sky) * (1 - crown);
            f32 cr = 81 + 22 * sun - 18 * damp, cg = 113 + 8 * sun - 13 * damp, cb = 44 + 4 * sun - 4 * damp;
            f32 olive = fmaxf(tuft_moss, ease(0.3f, 0.6f, crown));
            cr += (86 - cr) * olive; cg += (96 - cg) * olive; cb += (45 - cb) * olive;
            f32 kind = rng_unit(&p->rng);
            u32 count;
            /* A rosette: a daisy's or a plantain's broad leaves lying out,
               or clover's three; in the shoulder and the lawn. */
            if (!over_rim && tall < 0.3f && kind < 0.035f + 0.05f * ease(0.6f, 0.75f, garden_noise(x * 2.1f + 9.0f, z * 2.1f + 2.0f))) {
                bool clover = garden_noise(x * 2.1f + 9.0f, z * 2.1f + 2.0f) > 0.6f;
                count = clover ? 3 : 4 + (u32)(3 * rng_unit(&p->rng));
                f32 turn = rng_range(&p->rng, 0, 2 * PI_F32);
                for (u32 k = 0; k < count; k++) {
                    f32 h = turn + 2 * PI_F32 * (f32)k / (f32)count + rng_range(&p->rng, -0.25f, 0.25f);
                    f32 lean = rng_range(&p->rng, 62 * DEG, 78 * DEG);
                    fvec3 y = { sinf(lean) * sinf(h), cosf(lean), sinf(lean) * cosf(h) };
                    garden_instance_t a = instance(p, (fvec3){ x, garden_height(x, z), z },
                                                   clover ? rng_range(&p->rng, 0.012f, 0.018f) : rng_range(&p->rng, 0.03f, 0.055f), y,
                                                   rng_range(&p->rng, -0.2f, 0.2f));
                    a.sway = 0.1f * a.size;
                    color(p, &a, clover ? 58 : 64, clover ? 98 : 92, clover ? 46 : 40);
                    blade_width(&a, clover ? 2.9f : 2.4f);
                    garden_instance(g, a);
                }
                continue;
            }
            /* Blades per tuft: dense where mown, fewer where long or mossy. */
            f32 per = 7.5f + 2.5f * mown - 2.5f * tall - 3.0f * tuft_moss + 4.0f * foot_tuft(x, z);
            count = (u32)fmaxf(2, per - 1.5f + 3 * rng_unit(&p->rng));
            for (u32 k = 0; k < count; k++) {
                f32 az = rng_range(&p->rng, 0, 2 * PI_F32), r = TUFT_ROOT_RADIUS_M * sqrtf(rng_unit(&p->rng));
                f32 rx = x + r * cosf(az), rz = z + r * sinf(az);
                if (!(clear || root_allowed(rx, rz)) || in_tile(rx, rz) != tile)
                    continue;
                /* Mostly upright; long meadow blades arch; at the rim the
                   last ones hang out over the turf's edge; trodden ones lie. */
                f32 lean = over_rim ? rng_range(&p->rng, 35 * DEG, 70 * DEG)
                                    : rng_range(&p->rng, 5 * DEG, 25 * DEG + 15 * DEG * tall + 30 * DEG * worn);
                f32 h    = heading + rng_range(&p->rng, -25 * DEG, 25 * DEG);
                fvec3 y  = { sinf(lean) * sinf(h), cosf(lean), sinf(lean) * cosf(h) };
                garden_instance_t a = instance(p, (fvec3){ rx, garden_height(rx, rz), rz },
                                               length * rng_range(&p->rng, 0.75f, 1.15f), y, rng_range(&p->rng, 0, 2 * PI_F32));
                a.sway = 0.30f * a.size;
                /* Colours (sRGB) of a single blade, about 0.08, 0.17, 0.03
                   linear (the shader takes half as its reflectance): the
                   lawn's measured 6 to 9% is the canopy's, after the blades
                   shade one another. A few seed stalks and dead blades in
                   the meadow. */
                f32 roll = rng_unit(&p->rng);
                if (roll < 0.03f * tall) {
                    a.size *= 1.25f;
                    a.sway = 0.30f * a.size;
                    color(p, &a, 116, 111, 80);
                } else if (roll < 0.01f + 0.03f * tall) {
                    color(p, &a, 110, 108, 66);
                } else {
                    color(p, &a, cr, cg, cb);
                }
                /* Fine leaves with some broader ones, broader still in the meadow. */
                blade_width(&a, rng_unit(&p->rng) < 0.2f + 0.1f * tall ? rng_range(&p->rng, 1.6f, 2.2f) : rng_range(&p->rng, 1.0f, 1.4f));
                garden_instance(g, a);
            }
        }
        shuffle(p, tile_first, g->instance_count - tile_first);
    }
    g->lawn_tiles[GARDEN_LAWN_TILES * GARDEN_LAWN_TILES] = g->instance_count - first;
    garden_set_end(g);
}

/* Daisies, buttercups and cuckooflowers in single-species drifts, most in
   the meadow, standing above it there, with empty lawn between; each with
   a rosette of basal leaves. Each head's own little stalk meets its blade
   tip. */
static void lawn_flowers(plants_t *p, arena_t *arena) {
    size_t             scratch = arena->used;
    garden_instance_t *heads   = ARENA_NEW_N(arena, garden_instance_t, LAWN_FLOWERS);
    garden_t          *g       = p->g;
    garden_set_begin(g, GARDEN_KIND_BLADE, false);
    u32 first = g->instance_count, n = 0;
    f32 tip[3];
    garden_blade_tip(tip);
    for (u32 attempt = 0; n < LAWN_FLOWERS && attempt < 20000; attempt++) {
        f32 cx = rng_range(&p->rng, -5, 5), cz = rng_range(&p->rng, -5, 5);
        if (garden_noise(cx * 0.8f + 32, cz * 0.8f + 9) < 0.58f - 0.4f * meadow(cx, cz))
            continue;
        f32 kind = rng_unit(&p->rng), spread = rng_range(&p->rng, 0.12f, 0.40f);
        u32 drift = 10 + (u32)(rng_unit(&p->rng) * 51);
        for (u32 k = 0; k < drift && n < LAWN_FLOWERS; k++) {
            f32 angle = rng_range(&p->rng, 0, 2 * PI_F32), r = spread * sqrtf(rng_unit(&p->rng));
            f32 x = cx + r * cosf(angle), z = cz + r * sinf(angle);
            if (!root_allowed(x, z) || garden_cover(x, z).grass < 0.5f ||
                fminf(fabsf(x - GARDEN_PATH_X0), fabsf(x - GARDEN_PATH_X1)) < 0.25f ||
                garden_gravel_distance(x, z) < 0.25f)
                continue;
            f32 above = lawn_length(x, z, 1.0f);
            garden_instance_t stem =
                instance(p, (fvec3){ x, garden_height(x, z), z }, above + rng_range(&p->rng, 0.02f, 0.08f),
                         cone(p, (fvec3){ 0, 1, 0 }, 15 * DEG), rng_range(&p->rng, 0, 2 * PI_F32));
            stem.sway = 0.30f * stem.size;
            color(p, &stem, 63, 86, 41);
            blade_width(&stem, 0.8f);
            f32   size = kind < 0.60f   ? rng_range(&p->rng, 0.018f, 0.024f)
                         : kind < 0.85f ? rng_range(&p->rng, 0.014f, 0.018f)
                                        : rng_range(&p->rng, 0.014f, 0.020f);
            /* Keep the flower's seeded roll when seating it on the blade. */
            fvec3 roll_axis = cone(p, (fvec3){0, 1, 0}, 25 * DEG);
            /* The chord of the blade mesh's final segment (t=.9 to 1). */
            fvec3 face = turn(stem.quat, fvec3_normalize(fvec3_sub(blade_axis(1), blade_axis(.9f))));
            fvec3 end  = fvec3_add(
                position(&stem),
                fvec3_scale(turn(stem.quat, (fvec3){ tip[0], tip[1], tip[2] }), stem.size));
            garden_instance_t head = instance(p, fvec3_add(end, fvec3_scale(face, TREE_FLOWER_STALK * size)),
                                              size, roll_axis, rng_range(&p->rng, 0, 2 * PI_F32));
            fvec3 z_axis = turn(head.quat, (fvec3){0, 0, 1});
            quaternion(face, fvec3_normalize(fvec3_sub(z_axis, fvec3_scale(face, fvec3_dot(z_axis, face)))), head.quat);
            head.seed              = stem.seed;
            head.sway              = stem.sway;
            if (kind < 0.55f)
                color(p, &head, 237, 237, 231);
            else if (kind < 0.78f)
                color(p, &head, 231, 196, 48);
            else
                color(p, &head, 225, 160, 188);
            garden_instance(g, stem);
            heads[n++] = head;
        }
    }
    ASSERT(n == LAWN_FLOWERS);
    garden_set_end(g);
    garden_set_begin(g, GARDEN_KIND_FLOWER, false);
    for (u32 i = 0; i < n; i++)
        garden_instance(g, heads[i]);
    for (u32 i = n; i > 1; i--) {
        u32 j = (u32)(rng_unit(&p->rng) * i);
        swap(&g->instances[first + i - 1], &g->instances[first + j]);
        swap(&g->instances[first + n + i - 1], &g->instances[first + n + j]);
    }
    garden_set_end(g);
    /* Each flower's basal leaves, lying out round its stem. */
    garden_set_begin(g, GARDEN_KIND_BLADE, false);
    for (u32 i = 0; i < n; i++) {
        fvec3 at = position(&g->instances[first + i]);
        u32 count = 3 + (u32)(3 * rng_unit(&p->rng));
        f32 spin = rng_range(&p->rng, 0, 2 * PI_F32);
        for (u32 l = 0; l < count; l++) {
            f32 h = spin + 2 * PI_F32 * (f32)l / (f32)count, lean = rng_range(&p->rng, 55 * DEG, 75 * DEG);
            garden_instance_t leaf = instance(p, at, rng_range(&p->rng, 0.03f, 0.05f),
                                              (fvec3){ sinf(lean) * sinf(h), cosf(lean), sinf(lean) * cosf(h) }, 0);
            leaf.sway = 0.1f * leaf.size;
            color(p, &leaf, 60, 92, 40);
            blade_width(&leaf, 2.6f);
            garden_instance(g, leaf);
        }
    }
    garden_set_end(g);
    arena->used = scratch;
}

/* ---- shrubs --------------------------------------------------------------- */

/* A curved, tapered six-sided tube. The radius changes smoothly at forks;
   each piece has metre UVs and the shrub's one stable bark parameter. */
static void stem_tube(garden_t *g, fvec3 a, fvec3 bend, fvec3 b, f32 r0, f32 r1, f32 param,
                      u32 steps, const garden_shrub_t *shrub) {
    u32   previous = 0;
    f32   along    = 0;
    fvec3 last     = a;
    fvec3 frame_x  = fvec3_perpendicular(fvec3_normalize(fvec3_sub(bend, a)));
    for (u32 i = 0; i <= steps; i++) {
        f32   t   = (f32)i / steps;
        fvec3 pos = fvec3_add(
            fvec3_add(fvec3_scale(a, (1 - t) * (1 - t)), fvec3_scale(bend, 2 * t * (1 - t))),
            fvec3_scale(b, t * t));
        fvec3 tangent = fvec3_normalize(
            fvec3_add(fvec3_scale(fvec3_sub(bend, a), 1 - t), fvec3_scale(fvec3_sub(b, bend), t)));
        if (steps == 1)
            tangent = fvec3_normalize(fvec3_sub(b, a));
        /* Transport the ring frame, avoiding a discontinuous choice of
           perpendicular as an axis passes through vertical. */
        fvec3 x =
            fvec3_normalize(fvec3_sub(frame_x, fvec3_scale(tangent, fvec3_dot(frame_x, tangent))));
        fvec3 z     = fvec3_cross(x, tangent);
        frame_x     = x;
        along      += sqrtf(fvec3_dot(fvec3_sub(pos, last), fvec3_sub(pos, last)));
        last        = pos;
        f32 radius  = r0 + (r1 - r0) * t;
        u32 ring    = g->vertex_count;
        f32 dx = (pos.x - shrub->x) / shrub->radius, dz = (pos.z - shrub->z) / shrub->radius;
        f32 dy = (pos.y - garden_height(shrub->x, shrub->z)) / shrub->height;
        f32 sky =
            0.15f + 0.35f * f32_clamp((sqrtf(dx * dx + dy * dy + dz * dz) - 0.6f) / 0.4f, 0, 1);
        for (u32 k = 0; k <= 6; k++) {
            f32   angle  = 2 * PI_F32 * (k % 6) / 6;
            fvec3 normal = fvec3_add(fvec3_scale(x, cosf(angle)), fvec3_scale(z, sinf(angle)));
            fvec3 at     = fvec3_add(pos, fvec3_scale(normal, radius));
            garden_vertex(g, (garden_vertex_t){ .pos    = { at.x, at.y, at.z },
                                                .normal = { normal.x, normal.y, normal.z },
                                                .uv  = { 2 * PI_F32 * radius * (f32)k / 6, along },
                                                .sky = sky,
                                                .param = param });
        }
        if (i)
            for (u32 k = 0; k < 6; k++) {
                garden_triangle(g, previous + k, ring + k, ring + k + 1);
                garden_triangle(g, previous + k, ring + k + 1, previous + k + 1);
            }
        previous = ring;
    }
}

/* A shrub is the union of 4 to 9 unequal ellipsoidal lobes standing round
   its table entry, some leaning out; its foliage lies in sprays along
   twigs over that union's outer surface, with 20 to 40 shoots standing
   proud of it. Three plants: GREEN a dense, small-leaved box or holly;
   WHITE a viburnum with larger matt leaves and dense trusses of white
   florets at its shoot ends; PINK an azalea in full flower, spreading and
   ragged, its blossom nearly covering its small leaves, with buds. */

#define LOBES_MAX      9u
#define SHOOTS_MIN     20u
#define SHOOTS_MAX     40u
#define SPRAY_LEAVES   9u

typedef struct {
    fvec3 c;      /* centre */
    f32   rx, ry; /* horizontal and vertical semi-axes */
    f32   tint;   /* the lobe's own lightness, -1..1 */
} lobe_t;

typedef struct {
    lobe_t lobes[LOBES_MAX];
    u32    lobe_count;
    f32    ground;
    f32    param;
} shrub_t;

/* Per kind: leaf length range (m), leaves per m^2 of surface, leaf colours
   (sRGB: mature, young), flower sites per m^2. */
typedef struct {
    f32 leaf_min, leaf_max, leaves_per_m2;
    u8  leaf[3], young[3];
    f32 lobe_spread, lobe_low; /* how far lobes stand out, how low they sit */
} shrub_style_t;

static const shrub_style_t SHRUB_STYLE[3] = {
    /* A single leaf's colour, mature linear (0.095, 0.189, 0.054) for the
       box, (0.108, 0.216, 0.06) for the azalea, (0.066, 0.136, 0.042) for the
       viburnum's dark, matt leaves 5 to 6.5 cm long (the shader takes 0.6 of
       it as its reflectance, 5 to 11%); young ones yellower and lighter. The
       foliage's measured 5 to 8% from above is the shrub's, after its
       leaves shade one another. */
    [GARDEN_SHRUB_GREEN] = { 0.018f, 0.026f, 7800.0f, { 87, 121, 66 }, { 131, 163, 77 }, 0.62f, 0.15f },
    [GARDEN_SHRUB_WHITE] = { 0.050f, 0.065f, 1100.0f, { 72, 104, 58 }, { 120, 150, 72 }, 0.65f, 0.20f },
    [GARDEN_SHRUB_PINK]  = { 0.016f, 0.022f, 10400.0f, { 93, 129, 70 }, { 133, 162, 78 }, 0.75f, 0.30f },
};

static f32 lobe_value(const lobe_t *l, fvec3 p) {
    f32 x = (p.x - l->c.x) / l->rx, y = (p.y - l->c.y) / l->ry, z = (p.z - l->c.z) / l->rx;
    return x * x + y * y + z * z;
}

/* The lobes round shrub s: one main lobe and 3 to 8 others of unequal size,
   standing out and leaning at random; together about the table's radius
   and height. */
static void shrub_lobes(plants_t *p, const garden_shrub_t *s, shrub_t *out) {
    const shrub_style_t *st = &SHRUB_STYLE[s->kind];
    out->ground     = garden_height(s->x, s->z);
    out->param      = rng_unit(&p->rng);
    out->lobe_count = 4 + (u32)(rng_unit(&p->rng) * 6);
    if (out->lobe_count > LOBES_MAX)
        out->lobe_count = LOBES_MAX;
    f32 phase = rng_range(&p->rng, 0, 2 * PI_F32);
    for (u32 i = 0; i < out->lobe_count; i++) {
        lobe_t *l = &out->lobes[i];
        if (i == 0) {
            l->rx = s->radius * rng_range(&p->rng, 0.55f, 0.68f);
            l->ry = s->height * rng_range(&p->rng, 0.50f, 0.60f);
            l->c  = (fvec3){ s->x + rng_range(&p->rng, -0.08f, 0.08f) * s->radius, out->ground + s->height - l->ry * 1.05f,
                             s->z + rng_range(&p->rng, -0.08f, 0.08f) * s->radius };
        } else {
            f32 az = phase + 2 * PI_F32 * ((f32)i + rng_range(&p->rng, -0.3f, 0.3f)) / (out->lobe_count - 1);
            f32 out_r = s->radius * rng_range(&p->rng, st->lobe_spread * 0.6f, st->lobe_spread);
            l->rx = s->radius * rng_range(&p->rng, 0.30f, 0.52f);
            l->ry = s->height * rng_range(&p->rng, 0.28f, 0.48f);
            f32 top = s->height * rng_range(&p->rng, 0.45f - st->lobe_low, 0.95f);
            l->c = (fvec3){ s->x + out_r * cosf(az), out->ground + fmaxf(top - l->ry, 0.35f * l->ry),
                            s->z + out_r * sinf(az) };
            /* Some lean: stretch the lobe outwards and up. */
            if (rng_unit(&p->rng) < 0.4f) {
                l->c.x += 0.15f * s->radius * cosf(az);
                l->c.z += 0.15f * s->radius * sinf(az);
                l->ry  *= 1.15f;
            }
        }
        l->tint = rng_range(&p->rng, -1, 1);
    }
}

/* Whether p lies inside a lobe other than `skip`, by more than `margin` of
   its size. */
static bool inside_other(const shrub_t *sh, u32 skip, fvec3 p, f32 margin) {
    for (u32 i = 0; i < sh->lobe_count; i++)
        if (i != skip && lobe_value(&sh->lobes[i], p) < (1 - margin) * (1 - margin))
            return true;
    return false;
}

/* A point on the union's outer surface, `depth` metres inside it, its
   lobe and outward normal; picked by area. Fails (returns false) rarely,
   when every try lands inside another lobe. */
static bool shrub_point(plants_t *p, const shrub_t *sh, f32 depth, f32 min_y, fvec3 *at, fvec3 *normal, u32 *lobe) {
    f32 total = 0;
    for (u32 i = 0; i < sh->lobe_count; i++)
        total += sh->lobes[i].rx * (sh->lobes[i].rx + sh->lobes[i].ry);
    for (u32 attempt = 0; attempt < 64; attempt++) {
        f32 pick = rng_unit(&p->rng) * total;
        u32 i    = 0;
        while (i + 1 < sh->lobe_count && pick > sh->lobes[i].rx * (sh->lobes[i].rx + sh->lobes[i].ry)) {
            pick -= sh->lobes[i].rx * (sh->lobes[i].rx + sh->lobes[i].ry);
            i++;
        }
        const lobe_t *l = &sh->lobes[i];
        f32 cy = rng_range(&p->rng, -0.6f, 1.0f), az = rng_range(&p->rng, 0, 2 * PI_F32), r = sqrtf(1 - cy * cy);
        fvec3 q = { r * cosf(az), cy, r * sinf(az) };
        fvec3 surface = { l->c.x + q.x * l->rx, l->c.y + q.y * l->ry, l->c.z + q.z * l->rx };
        fvec3 n = fvec3_normalize((fvec3){ q.x / l->rx, q.y / l->ry, q.z / l->rx });
        if (surface.y < sh->ground + min_y || inside_other(sh, i, surface, 0.04f))
            continue;
        *at     = fvec3_sub(surface, fvec3_scale(n, depth));
        *normal = n;
        *lobe   = i;
        return true;
    }
    return false;
}

static void color_bytes(plants_t *p, garden_instance_t *a, const u8 c[3], f32 light) {
    color(p, a, c[0] * light, c[1] * light, c[2] * light);
}

/* A leaf whose stalk leaves the twig at `at`, pointing along `along`,
   upper face towards `face`. */
static garden_instance_t leaf_at(plants_t *p, fvec3 at, fvec3 along, fvec3 face, f32 size) {
    face          = fvec3_normalize(fvec3_sub(face, fvec3_scale(along, fvec3_dot(face, along))));
    garden_instance_t a = { .pos = { at.x, at.y, at.z }, .size = size, .seed = rng_unit(&p->rng) };
    quaternion(face, along, a.quat);
    return a;
}

/* The share of the open sky that reaches a point `depth` inside shrub s at
   height fraction y. */
static f32 shrub_sky(f32 depth, f32 y) {
    return f32_clamp((0.40f + 0.60f * y) * expf(-7 * fmaxf(depth, 0)), 0.08f, 1);
}

/* A spray: a twig from `base` along `dir` for `length`, leaves alternating
   along its outer part, the last ones young; returns the twig's tip. */
static fvec3 spray(plants_t *p, const garden_shrub_t *s, const shrub_t *sh, u32 lobe, fvec3 base, fvec3 dir,
                   fvec3 normal, f32 length, u32 leaves, f32 depth) {
    const shrub_style_t *st = &SHRUB_STYLE[s->kind];
    fvec3 side = fvec3_normalize(fvec3_cross(dir, normal));
    f32   lobe_light = 1 + 0.12f * sh->lobes[lobe].tint;
    for (u32 j = 0; j < leaves; j++) {
        /* The box and the viburnum: opposite pairs, each pair turned a
           quarter from the last; the azalea: alternate, gathered towards the
           shoot's end. */
        bool  paired = s->kind != GARDEN_SHRUB_PINK;
        f32   step   = paired ? (f32)(j / 2) : (f32)j;
        f32   t      = paired ? 0.25f + 0.75f * (step + 0.5f) / (f32)((leaves + 1) / 2)
                              : 1.0f - 0.6f * powf(((f32)j + rng_unit(&p->rng)) / leaves, 1.6f);
        fvec3 at = fvec3_add(base, fvec3_scale(dir, t * length));
        f32   spread = rng_range(&p->rng, 30, 70) * DEG;
        f32   turn   = paired ? step * 0.5f * PI_F32 + (j % 2 ? PI_F32 : 0.0f) + rng_range(&p->rng, -0.15f, 0.15f)
                              : (f32)j * GOLDEN_ANGLE + rng_range(&p->rng, -0.4f, 0.4f);
        fvec3 out    = fvec3_rotate(side, dir, turn);
        out          = fvec3_normalize(fvec3_add(out, fvec3_scale(normal, 0.6f)));
        fvec3 along  = fvec3_normalize(fvec3_add(fvec3_scale(dir, cosf(spread)), fvec3_scale(out, sinf(spread))));
        along       = fvec3_normalize(fvec3_add(along, (fvec3){ 0, rng_range(&p->rng, -0.15f, 0.25f), 0 }));
        fvec3 face  = fvec3_normalize(fvec3_add(fvec3_add(normal, (fvec3){ 0, rng_range(&p->rng, 0.3f, 0.9f), 0 }),
                                                fvec3_scale(out, rng_range(&p->rng, -0.5f, 0.5f))));
        bool  young = j + 2 >= leaves && depth < 0.015f;
        f32   size  = rng_range(&p->rng, st->leaf_min, st->leaf_max) * (young ? 0.75f : 1.0f);
        garden_instance_t a = leaf_at(p, at, along, face, size);
        f32 y   = (at.y - sh->ground) / s->height;
        a.sky   = shrub_sky(depth - 0.4f * t * length, y);
        a.sway  = 0.010f * f32_clamp(y, 0, 1) * rng_range(&p->rng, 0.7f, 1.3f);
        color_bytes(p, &a, young ? st->young : st->leaf, lobe_light * rng_range(&p->rng, 0.88f, 1.12f));
        if (s->kind == GARDEN_SHRUB_WHITE)
            a.color[3] = 160; /* a broad oval, 1.8 times as long as wide (garden.glsl) */
        garden_instance(p->g, a);
    }
    return fvec3_add(base, fvec3_scale(dir, length));
}

/* A twig direction from a surface point: mostly outwards, turned along the
   surface by a slow direction per lobe, so neighbouring sprays agree. */
static fvec3 twig_direction(plants_t *p, fvec3 normal, f32 lobe_angle) {
    fvec3 t = fvec3_perpendicular(normal);
    t       = fvec3_rotate(t, normal, lobe_angle + rng_range(&p->rng, -0.6f, 0.6f));
    return fvec3_normalize(fvec3_add(fvec3_scale(normal, 0.6f), t));
}

/* The dense inner foliage: each lobe CORE_IN_M inside, as a dark leafy
   shell, one part per shrub (it shows only through the openings). */
#define CORE_IN_M     0.12f /* directly under the leaf layer (shrub_foliage) */
#define CORE_BUMP_M   0.03f /* lumps at the scale of a spray */
#define CORE_SEGMENTS 28u
#define CORE_RINGS    16u
/* The core's radial displacement at unit direction q of lobe i: lumps a
   spray across, so the inner mass reads as more foliage, not a surface. */
static f32 core_bump(fvec3 q, u32 i) {
    f32 a = garden_noise(q.x * 5.0f + q.y * 2.0f + (f32)i * 7.3f, q.z * 5.0f - q.y * 3.0f + (f32)i * 3.1f);
    f32 b = garden_noise(q.x * 11.0f - q.z * 4.0f + 40.0f, q.y * 11.0f + q.z * 6.0f + (f32)i);
    return CORE_BUMP_M * (0.65f * a + 0.35f * b - 0.5f) * 2.0f;
}

static fvec3 core_point(const lobe_t *l, f32 rx, f32 ry, fvec3 q, u32 i) {
    f32 d = core_bump(q, i);
    return (fvec3){ l->c.x + q.x * (rx + d), l->c.y + q.y * (ry + d), l->c.z + q.z * (rx + d) };
}

static void shrub_core(plants_t *p, const garden_shrub_t *s, const shrub_t *sh) {
    garden_t *g = p->g;
    garden_part_begin(g, GARDEN_MAT_FOLIAGE);
    for (u32 i = 0; i < sh->lobe_count; i++) {
        const lobe_t *l = &sh->lobes[i];
        f32 rx = fmaxf(l->rx - CORE_IN_M, 0.05f), ry = fmaxf(l->ry - CORE_IN_M, 0.05f);
        u32 first = g->vertex_count;
        for (u32 r = 0; r <= CORE_RINGS; r++) {
            f32 polar = PI_F32 * (f32)r / CORE_RINGS; /* 0 at the top */
            for (u32 k = 0; k <= CORE_SEGMENTS; k++) {
                f32   az = 2 * PI_F32 * (f32)(k % CORE_SEGMENTS) / CORE_SEGMENTS;
                fvec3 q  = { sinf(polar) * cosf(az), cosf(polar), sinf(polar) * sinf(az) };
                fvec3 at = core_point(l, rx, ry, q, i);
                at.y     = fmaxf(at.y, sh->ground - 0.02f);
                /* The normal from the displaced surface's neighbours. */
                f32   e  = 0.02f;
                fvec3 qa = fvec3_normalize(fvec3_rotate(q, (fvec3){ 0, 1, 0 }, e));
                fvec3 tq = fabsf(q.y) > 0.999f ? (fvec3){ 1, 0, 0 } : fvec3_normalize(fvec3_cross((fvec3){ 0, 1, 0 }, q));
                fvec3 qb = fvec3_normalize(fvec3_rotate(q, tq, e));
                fvec3 du = fvec3_sub(core_point(l, rx, ry, qa, i), core_point(l, rx, ry, q, i));
                fvec3 dv = fvec3_sub(core_point(l, rx, ry, qb, i), core_point(l, rx, ry, q, i));
                fvec3 n  = fvec3_cross(du, dv);
                fvec3 out = fvec3_normalize((fvec3){ q.x / rx, q.y / ry, q.z / rx });
                f32   nl = sqrtf(fvec3_dot(n, n));
                n        = nl > 1e-9f ? fvec3_scale(n, (fvec3_dot(n, out) < 0 ? -1.0f : 1.0f) / nl) : out;
                f32   y  = (at.y - sh->ground) / s->height;
                garden_vertex(g, (garden_vertex_t){ .pos = { at.x, at.y, at.z }, .normal = { n.x, n.y, n.z },
                                                    .uv = { (f32)k / CORE_SEGMENTS, y },
                                                    .sky = shrub_sky(CORE_IN_M, y),
                                                    .param = ((f32)s->kind + 0.5f) / 3.0f });
            }
        }
        for (u32 r = 0; r < CORE_RINGS; r++)
            for (u32 k = 0; k < CORE_SEGMENTS; k++) {
                u32 a = first + r * (CORE_SEGMENTS + 1) + k, b = a + CORE_SEGMENTS + 1;
                garden_triangle(g, a, a + 1, b);
                garden_triangle(g, a + 1, b + 1, b);
            }
    }
    garden_part_end(g);
}

static fvec3 lobe_stem_tip(const lobe_t *l) {
    return (fvec3){l->c.x, l->c.y - .3f * l->ry, l->c.z};
}

typedef struct { fvec3 a, b; } branch_segment_t;

/* Stems from the base into each lobe, then out to a few spray roots. */
static void shrub_wood(plants_t *p, const garden_shrub_t *s, const shrub_t *sh, branch_segment_t *branches, u32 *count) {
    fvec3 base = { s->x, sh->ground, s->z };
    for (u32 i = 0; i < sh->lobe_count; i++) {
        const lobe_t *l = &sh->lobes[i];
        fvec3 into = lobe_stem_tip(l);
        fvec3 foot = { base.x + rng_range(&p->rng, -0.05f, 0.05f), base.y, base.z + rng_range(&p->rng, -0.05f, 0.05f) };
        fvec3 bend = { foot.x, foot.y + 0.4f * (into.y - foot.y), foot.z };
        stem_tube(p->g, foot, bend, into, 0.012f, 0.007f, sh->param, 3, s);
        u32 twigs = 3 + (u32)(rng_unit(&p->rng) * 3);
        for (u32 k = 0; k < twigs; k++) {
            fvec3 at, n;
            u32   lobe;
            if (!shrub_point(p, sh, 0.06f, 0.05f, &at, &n, &lobe))
                continue;
            fvec3 mid = fvec3_scale(fvec3_add(into, at), 0.5f);
            mid.y    += 0.04f;
            if (branches) {
                fvec3 middle = fvec3_lerp(fvec3_lerp(into, mid, .5f), fvec3_lerp(mid, at, .5f), .5f);
                branches[(*count)++] = (branch_segment_t){ into, middle };
                branches[(*count)++] = (branch_segment_t){ middle, at };
            }
            stem_tube(p->g, into, mid, at, 0.006f, 0.003f, sh->param, 2, s);
        }
    }
}

static void shrub_foliage(plants_t *p, const garden_shrub_t *s, const shrub_t *sh) {
    const shrub_style_t *st = &SHRUB_STYLE[s->kind];
    f32 area = 0;
    for (u32 i = 0; i < sh->lobe_count; i++)
        area += 2 * PI_F32 * sh->lobes[i].rx * (sh->lobes[i].rx + sh->lobes[i].ry) * 0.5f;
    area *= 0.75f; /* the outer union is less than the lobes' sum */
    u32 leaves = (u32)(area * st->leaves_per_m2), made = 0;
    f32 lobe_angle[LOBES_MAX];
    for (u32 i = 0; i < sh->lobe_count; i++)
        lobe_angle[i] = rng_range(&p->rng, 0, 2 * PI_F32);
    while (made < leaves) {
        /* From the surface down to the core, most in the outer 4 cm. */
        f32   u     = rng_unit(&p->rng);
        f32   depth = -0.015f + (CORE_IN_M + 0.015f) * u * u;
        fvec3 at, n;
        u32   lobe;
        if (!shrub_point(p, sh, depth, 0.03f, &at, &n, &lobe))
            continue;
        fvec3 dir = twig_direction(p, n, lobe_angle[lobe]);
        u32   count = SPRAY_LEAVES - 2 + (u32)(rng_unit(&p->rng) * 5);
        spray(p, s, sh, lobe, fvec3_sub(at, fvec3_scale(dir, 0.04f)), dir, n,
              rng_range(&p->rng, 1.8f, 3.0f) * st->leaf_max, count, depth);
        made += count;
    }
}

/* A shoot standing 5 to 20 cm proud of the surface, bare at its base,
   leafy along its outer half; returns its tip and outward direction. */
static fvec3 shoot(plants_t *p, const garden_shrub_t *s, const shrub_t *sh, fvec3 *out_dir, branch_segment_t *wood) {
    fvec3 at, n;
    u32   lobe = 0;
    for (u32 tries = 0; tries < 8 && !shrub_point(p, sh, 0.05f, 0.25f * s->height, &at, &n, &lobe); tries++) {}
    fvec3 dir    = fvec3_normalize(fvec3_add(fvec3_scale(n, 1.0f), (fvec3){ 0, rng_range(&p->rng, 0.1f, 0.5f), 0 }));
    f32   proud  = rng_range(&p->rng, 0.05f, 0.20f), length = proud + 0.05f;
    fvec3 tip    = fvec3_add(at, fvec3_scale(dir, length));
    fvec3 bend   = fvec3_add(fvec3_scale(fvec3_add(at, tip), 0.5f), (fvec3){ 0, 0.02f, 0 });
    stem_tube(p->g, at, bend, tip, 0.0030f, 0.0018f, sh->param, 2, s);
    spray(p, s, sh, lobe, fvec3_add(at, fvec3_scale(dir, 0.5f * length)), dir, n, 0.5f * length,
          4 + (u32)(rng_unit(&p->rng) * 4), -0.02f);
    /* The last two rings of the two-step quadratic shoot are at t=.5 and 1. */
    fvec3 middle = fvec3_add(fvec3_scale(fvec3_add(at, tip), .25f), fvec3_scale(bend, .5f));
    if (wood) {
        wood[0] = (branch_segment_t){at, middle};
        wood[1] = (branch_segment_t){middle, tip};
    }
    *out_dir = s->kind == GARDEN_SHRUB_WHITE ? fvec3_normalize(fvec3_sub(tip, middle)) : dir;
    return tip;
}

/* One instanced receptacle per viburnum head. The florets sit directly
   on its upper facets, each with its own corolla and pale eye. */
static fvec3 cyme_rim(u32 i) {
    f32 a = 2 * PI_F32 * (f32)(i % GARDEN_CYME_SIDES) / GARDEN_CYME_SIDES;
    return (fvec3){cosf(a) / 1.7f, .14f, sinf(a) / 1.7f};
}

void garden_cyme_mesh(tree_element_vertex_t out[GARDEN_CYME_VERTICES]) {
    u32 n = 0;
    for (u32 i = 0; i < GARDEN_CYME_SIDES; i++) {
        fvec3 a = cyme_rim(i), b = cyme_rim(i + 1);
        for (u32 top = 0; top < 2; top++) {
            fvec3 c = {0, top ? GARDEN_CYME_APEX : -.035f, 0};
            fvec3 normal = fvec3_normalize(fvec3_cross(fvec3_sub(a, c), fvec3_sub(b, c)));
            if ((normal.y > 0) != (top != 0))
                normal = fvec3_scale(normal, -1);
            triangle(out, &n, element(c, normal, 0, top), element(a, normal, 0, top), element(b, normal, 0, top));
        }
    }
    tree_stalk_mesh(out + n, 0, .015f, -TREE_FLOWER_STALK, .025f, false);
}

/* The disc casts for the entire head. Its stalk starts at the same shoot
   tip that supplies the wind hinge for each of its florets. */
typedef struct {
    garden_instance_t disc;
    u32 florets;
} cyme_t;

#define HEADS_CAP 2048u

static void truss(plants_t *p, const shrub_t *sh, const garden_shrub_t *s, fvec3 tip, fvec3 dir, cyme_t *heads,
                  u32 *head_count) {
    f32 size = 1.7f * rng_range(&p->rng, .036f, .052f);
    fvec3 at = fvec3_add(tip, fvec3_scale(dir, TREE_FLOWER_STALK * size));
    garden_instance_t disc = instance(p, at, size, dir, rng_range(&p->rng, 0, 2 * PI_F32));
    disc.sky = shrub_sky(0, (at.y - sh->ground) / s->height);
    disc.seed = tip.z;
    disc.sway = -tip.y;
    color(p, &disc, 226, 228, 216);
    ASSERT(*head_count < HEADS_CAP);
    heads[(*head_count)++] = (cyme_t){disc, 40 + (u32)(rng_unit(&p->rng) * 19)};
}

#define PETAL_QUAD_SPAN 0.42f
static void cyme_florets(plants_t *p, const cyme_t *h, fvec3 eye) {
    const garden_instance_t *disc = &h->disc;
    for (u32 j = 0; j < h->florets; j++) {
        f32 sector = (f32)j * GOLDEN_ANGLE * (GARDEN_CYME_SIDES / (2 * PI_F32));
        u32 i = (u32)sector;
        f32 v = sector - (f32)i, r = sqrtf(((f32)j + .5f) / h->florets);
        fvec3 a = cyme_rim(i), b = cyme_rim(i + 1), peak = {0, GARDEN_CYME_APEX, 0};
        fvec3 rim = fvec3_add(fvec3_scale(a, 1 - v), fvec3_scale(b, v));
        fvec3 local = fvec3_add(fvec3_scale(rim, r), fvec3_scale(peak, 1 - r));
        fvec3 at = fvec3_add(position(disc), turn(disc->quat, fvec3_scale(local, disc->size)));
        fvec3 face = turn(disc->quat, fvec3_normalize(fvec3_cross(fvec3_sub(b, peak), fvec3_sub(a, peak))));
        garden_instance_t f = instance(p, at, rng_range(&p->rng, .010f, .012f) / PETAL_QUAD_SPAN, face, rng_range(&p->rng, 0, 2 * PI_F32));
        fvec3 offset = turn(f.quat, fvec3_scale(eye, f.size));
        f.pos[0] -= offset.x; f.pos[1] -= offset.y; f.pos[2] -= offset.z;
        f.sky = disc->sky; f.seed = disc->seed; f.sway = disc->sway;
        color(p, &f, 231, 231, 223);
        f.color[3] = GARDEN_FLORET_ALPHA;
        garden_instance(p->g, f);
    }
}

typedef struct {
    fvec3 root, tip;
} shoot_site_t;

enum {
    AZALEA_SITES   = 1100,
    AZ_BUCKETS     = 16 * 32 * 32,
    AZ_PARTS       = 12 * AZALEA_SITES + 1500,
    AZ_CELLS_PER_M = 18,
    AZ_PLANES      = 13,
    AZ_SECTORS     = 8,
    AZ_TWIG_SHAPE  = 20,
    AZ_BUD_SHAPE   = 21,
    AZ_SHAPES      = 22
};
/* Project each mesh on the coordinate axes and the face and body diagonals.
   Flutter displaces a vertex by at most sqrt(2) * PLANT_TURN_RAD (< .085)
   times its distance from the stalk root (plant_pose.glsl). */
static const f32 AZ_TURN_CHORD = .085f;
static const f32 AZ_VERTEX_CHORD = 1.41421356f * .06f;
static const fvec3 az_axes[AZ_PLANES] = { { 1, 0, 0 },  { 0, 1, 0 },  { 0, 0, 1 },  { 1, 1, 0 },  { 1, -1, 0 },
                                          { 0, 1, 1 },  { 0, 1, -1 }, { 1, 0, 1 },  { 1, 0, -1 }, { 1, 1, 1 },
                                          { 1, 1, -1 }, { 1, -1, 1 }, { 1, -1, -1 } };
enum { AZ_FIXED = 49 };
/* Unique directions of the [-2,2] integer cube, up to scale and sign. */
typedef struct {
    f32 x[AZ_FIXED], y[AZ_FIXED], z[AZ_FIXED], down[AZ_FIXED], up[AZ_FIXED];
} az_axes_t;
typedef struct {
    fvec3 p[3];
    f32 r[3];
    fvec3 lo, hi;
    f32 low[AZ_FIXED], high[AZ_FIXED];
} az_tri_t;
typedef struct {
    fvec3 base, v[4];
    f32 r[4], sway;
} az_leaf_t;
typedef struct {
    f32   lo[AZ_PLANES], hi[AZ_PLANES], q[4];
    fvec3 dir;
    az_tri_t *tri;
    u32 n;
} az_shape_t;
typedef struct {
    fvec3 p;
    f32   size;
    u16   shape;
} az_piece_t;
typedef struct {
    f32 lo[AZ_PLANES], hi[AZ_PLANES];
} az_bounds_t;
typedef struct {
    az_shape_t  shape[1 + AZ_SECTORS * AZ_SHAPES];
    u16         bins[AZ_BUCKETS][64], count;
    u8          used[AZ_BUCKETS];
    az_bounds_t parts[AZ_PARTS];
    az_axes_t axes;
    u32 seen[AZ_PARTS], query;
    bool floral[AZ_PARTS];
    az_piece_t piece[AZ_PARTS];
    u16 hint[AZ_PARTS];
} az_grid_t;
static u32 az_bucket(int x, int y, int z) {
    return (((y & 15) * 32 + (z & 31)) * 32 + (x & 31));
}
static az_bounds_t az_bounds(const az_grid_t *g, az_piece_t p) {
    const az_shape_t *s = g->shape + p.shape;
    az_bounds_t       box;
    for (u32 i = 0; i < AZ_PLANES; i++) {
        f32 c     = fvec3_dot(p.p, az_axes[i]);
        box.lo[i] = c + s->lo[i] * p.size;
        box.hi[i] = c + s->hi[i] * p.size;
    }
    return box;
}
static bool az_overlap(const az_bounds_t *a, const az_bounds_t *b) {
    unsigned separated = 0;
    for (u32 j = 0; j < AZ_PLANES; j++)
        separated |= (a->lo[j] > b->hi[j]) | (a->hi[j] < b->lo[j]);
    return !separated;
}
/* Each moving triangle is enclosed by the convex hull of its three vertex
   balls. A leaf also translates over the triangle of possible gust offsets. */
typedef struct {
    f32 lo, hi;
} az_interval_t;
static inline az_interval_t az_interval(const az_tri_t *t, fvec3 axis, f32 len) {
    f32 u = fvec3_dot(axis, t->p[0]), v = fvec3_dot(axis, t->p[1]), w = fvec3_dot(axis, t->p[2]);
    return (az_interval_t){ fminf(u - len * t->r[0], fminf(v - len * t->r[1], w - len * t->r[2])),
                            fmaxf(u + len * t->r[0], fmaxf(v + len * t->r[1], w + len * t->r[2])) };
}
static inline bool az_separates(const az_tri_t *a, const az_tri_t *b, fvec3 axis, f32 sway, f32 eps) {
    f32 len = sqrtf(fvec3_dot(axis, axis));
    az_interval_t pa = az_interval(a, axis, len), pb = az_interval(b, axis, len);
    f32 down = -axis.z * sway, cross = .25f * fabsf(axis.x) * sway;
    return pa.lo + fminf(0, down - cross) > pb.hi + eps * len ||
           pb.lo > pa.hi + fmaxf(0, down + cross) + eps * len;
}
static bool az_batch(const az_tri_t *a, const az_tri_t *b, const fvec3 *axes, int count, f32 sway, f32 eps) {
    unsigned clear = 0;
    for (int k = 0; k < count; k++)
        clear |= az_separates(a, b, axes[k], sway, eps);
    return clear;
}
static bool az_tri_blocked(const az_tri_t *a, const az_tri_t *b, f32 sway, f32 eps) {
    /* Check the fixed directions together before trying the feature axes. */
    unsigned apart = 0;
    for (int k = 0; k < AZ_FIXED; k++)
        apart |= (a->low[k] > b->high[k]) | (a->high[k] < b->low[k]);
    if (apart)
        return false;
    fvec3 ea[3], eb[3];
    for (int i = 0; i < 3; i++) {
        ea[i] = fvec3_sub(a->p[(i + 1) % 3], a->p[i]);
        eb[i] = fvec3_sub(b->p[(i + 1) % 3], b->p[i]);
    }
    if (az_separates(a, b, fvec3_cross(ea[0], ea[1]), sway, eps) ||
        az_separates(a, b, fvec3_cross(eb[0], eb[1]), sway, eps))
        return false;
    for (int i = 0; i < 3; i++) {
        fvec3 axes[12];
        for (int j = 0; j < 3; j++) {
            fvec3 d = fvec3_sub(a->p[i], b->p[j]);
            axes[j * 4] = d;
            axes[j * 4 + 1] = fvec3_cross(ea[i], eb[j]);
            axes[j * 4 + 2] = fvec3_cross(ea[i], fvec3_cross(d, ea[i]));
            axes[j * 4 + 3] = fvec3_cross(eb[j], fvec3_cross(d, eb[j]));
        }
        if (az_batch(a, b, axes, 12, sway, eps))
            return false;
    }
    return true;
}
static void az_tri_box(const az_axes_t *axes, az_tri_t *t, f32 sway, f32 eps) {
    for (int i = 0; i < 3; i++) {
        fvec3 d = { t->r[i], t->r[i], t->r[i] };
        fvec3 a = fvec3_sub(t->p[i], d), b = fvec3_add(t->p[i], d);
        t->lo = i ? (fvec3){ fminf(t->lo.x, a.x), fminf(t->lo.y, a.y), fminf(t->lo.z, a.z) } : a;
        t->hi = i ? (fvec3){ fmaxf(t->hi.x, b.x), fmaxf(t->hi.y, b.y), fmaxf(t->hi.z, b.z) } : b;
    }
    for (int k = 0; k < AZ_FIXED; k++) {
        fvec3 axis = { axes->x[k], axes->y[k], axes->z[k] };
        az_interval_t bounds = az_interval(t, axis, 1);
        f32 lo = bounds.lo + sway * axes->down[k] - eps;
        f32 hi = bounds.hi + sway * axes->up[k] + eps;
        t->low[k] = lo;
        t->high[k] = hi;
    }
    t->lo.z -= sway;
    t->lo.x -= .25f * sway;
    t->hi.x += .25f * sway;
}
static bool az_leaf_hits(az_grid_t *g, u16 id, const az_leaf_t *leaf) {
    az_piece_t part = g->piece[id];
    const az_shape_t *shape = g->shape + part.shape;
    f32 inv = 1 / part.size, sway = leaf->sway * inv, eps = 1.1e-6f * inv;
    fvec3 offset = fvec3_sub(leaf->base, part.p);
    for (int half = 0; half < 2; half++) {
        az_tri_t a;
        for (int i = 0; i < 3; i++) {
            int k = i == 2 ? 2 + half : i;
            a.p[i] = fvec3_scale(fvec3_add(offset, leaf->v[k]), inv);
            a.r[i] = leaf->r[k] * inv;
        }
        az_tri_box(&g->axes, &a, sway, eps);
        for (u32 j = 0; j < shape->n; j++) {
            u32 k = j == 0 ? g->hint[id] : j == g->hint[id] ? 0 : j;
            const az_tri_t *b = shape->tri + (shape->n - 1 - k);
            if (a.lo.x > b->hi.x + eps || a.hi.x < b->lo.x - eps || a.lo.y > b->hi.y + eps ||
                a.hi.y < b->lo.y - eps || a.lo.z > b->hi.z + eps || a.hi.z < b->lo.z - eps)
                continue;
            if (az_tri_blocked(&a, b, sway, eps)) {
                g->hint[id] = k;
                return true;
            }
        }
    }
    return false;
}
/* Each cell stores the parts whose bounds reach it. A query returns the
   overlapping part index plus one, or zero when clear. */
static u16 az_bins(az_grid_t *g, const az_bounds_t *box, bool insert, const az_leaf_t *leaf) {
    int lo[3], hi[3];
    for (u32 i = 0; i < 3; i++) {
        lo[i] = (int)floorf(box->lo[i] * AZ_CELLS_PER_M);
        hi[i] = (int)floorf(box->hi[i] * AZ_CELLS_PER_M);
    }
    for (int y = lo[1]; y <= hi[1]; y++)
        for (int z = lo[2]; z <= hi[2]; z++)
            for (int x = lo[0]; x <= hi[0]; x++) {
                u32 h = az_bucket(x, y, z);
                if (insert) {
                    ASSERT(g->used[h] < 64);
                    g->bins[h][g->used[h]++] = g->count;
                } else {
                    for (int i = g->used[h] - 1; i >= 0; i--) {
                        u16 id = g->bins[h][i];
                        if (!az_overlap(box, g->parts + id))
                            continue;
                        if (leaf) {
                            if (g->seen[id] == g->query)
                                continue;
                            g->seen[id] = g->query;
                            if (!az_leaf_hits(g, id, leaf))
                                continue;
                        }
                        return 1 + id;
                    }
                }
            }
    return 0;
}
static void az_keep(az_grid_t *g, az_piece_t p) {
    ASSERT(g->count < AZ_PARTS);
    g->piece[g->count] = p;
    g->floral[g->count] = p.shape && (p.shape - 1) % AZ_SHAPES != AZ_TWIG_SHAPE;
    g->parts[g->count] = az_bounds(g, p);
    az_bins(g, &g->parts[g->count], true, NULL);
    g->count++;
}
static bool az_blocked(az_grid_t *g, az_piece_t p) {
    az_bounds_t box = az_bounds(g, p);
    return az_bins(g, &box, false, NULL);
}
static void az_extent(az_shape_t *s, fvec3 v, f32 radius) {
    for (u32 j = 0; j < AZ_PLANES; j++) {
        f32 p = fvec3_dot(v, az_axes[j]), r = radius * (j < 3 ? 1.f : j < 9 ? 1.414214f : 1.732051f);
        s->lo[j] = fminf(s->lo[j], p - r);
        s->hi[j] = fmaxf(s->hi[j], p + r);
    }
}
static void az_shapes(az_grid_t *g, arena_t *arena) {
    u32 n = 0;
    for (int x = 0; x <= 2; x++)
        for (int y = -2; y <= 2; y++)
            for (int z = -2; z <= 2; z++) {
                if ((!x && (y < 0 || (!y && z <= 0))) || !((x | y | z) & 1))
                    continue;
                fvec3 axis = fvec3_normalize((fvec3){ x, y, z });
                g->axes.x[n] = axis.x;
                g->axes.y[n] = axis.y;
                g->axes.z[n] = axis.z;
                g->axes.down[n] = fminf(0, -axis.z - .25f * fabsf(axis.x));
                g->axes.up[n++] = fmaxf(0, -axis.z + .25f * fabsf(axis.x));
            }
    ASSERT(n == AZ_FIXED);
    tree_element_vertex_t *mesh = ARENA_NEW_N(arena, tree_element_vertex_t, TREE_FLOWER_LEVEL_VERTICES);
    tree_flower_levels(mesh);
    /* Several detail levels share the same calyx, pedicel and petals. */
    u32 vertices = 0, stalks = 0;
    for (u32 i = 0; i < TREE_FLOWER_LEVEL_VERTICES; i += 3) {
        u32 j = 0;
        while (j < vertices && (memcmp(mesh[i].pos, mesh[j].pos, sizeof mesh[i].pos) ||
                                memcmp(mesh[i + 1].pos, mesh[j + 1].pos, sizeof mesh[i].pos) ||
                                memcmp(mesh[i + 2].pos, mesh[j + 2].pos, sizeof mesh[i].pos)))
            j += 3;
        if (j != vertices)
            continue;
        if (j != i)
            memcpy(mesh + j, mesh + i, 3 * sizeof *mesh);
        vertices += 3;
        stalks += fminf(mesh[j].pos[1], fminf(mesh[j + 1].pos[1], mesh[j + 2].pos[1])) < -.5f;
    }
    az_extent(g->shape, (fvec3){ 0 }, 1); /* wood spheres */
    for (u32 k = 0; k < AZ_SECTORS; k++) {
        f32         phi = 2 * PI_F32 * k / AZ_SECTORS;
        fvec3       out = { cosf(phi), 0, sinf(phi) }, side = { -sinf(phi), 0, cosf(phi) };
        fvec3       dir = fvec3_add(fvec3_scale(out, .8f), (fvec3){ 0, .6f, 0 });
        az_shape_t *sh  = g->shape + 1 + k * AZ_SHAPES;
        /* The leading flower, then whorls of two, three and four lateral faces. */
        for (int m = 0; m < 10; m++) {
            static const f32 turns[] = { 0, 0, .5f, 0, 1.f / 3, 2.f / 3, 0, .25f, .5f, .75f };
            /* Reuse lateral orientations shared by two or more whorl sizes. */
            int source = 1;
            while (source < m && turns[source] != turns[m])
                source++;
            if (source < m) {
                memcpy(sh + 2 * m, sh + 2 * source, 2 * sizeof *sh);
                continue;
            }
            fvec3            face    = m ? fvec3_rotate(side, dir, 2 * PI_F32 * turns[m]) : dir;
            quaternion(face, m ? dir : side, sh[2 * m].q);
            sh[2 * m].dir = face;
            sh[2 * m].tri = ARENA_NEW_N(arena, az_tri_t, vertices / 3);
            sh[2 * m + 1].tri = sh[2 * m].tri + vertices / 3 - stalks;
            for (u32 i = 0; i < vertices; i += 3) {
                bool stalk = fminf(mesh[i].pos[1], fminf(mesh[i + 1].pos[1], mesh[i + 2].pos[1])) < -.5f;
                az_shape_t *part = sh + 2 * m + stalk;
                az_tri_t *tri = part->tri + part->n++;
                for (u32 j = i; j < i + 3; j++) {
                    f32  *v     = mesh[j].pos;
                    fvec3 arm   = { v[0], v[1] + TREE_FLOWER_STALK, v[2] };
                    fvec3 local = { v[0], v[1] + (stalk ? .45f : 0), v[2] };
                    tri->p[j - i] = turn(sh[2 * m].q, local);
                    tri->r[j - i] = AZ_VERTEX_CHORD * fvec3_length(arm);
                    az_extent(part, tri->p[j - i], AZ_TURN_CHORD * fvec3_length(arm));
                }
                az_tri_box(&g->axes, tri, 0, 0);
            }
        }
        tree_element_vertex_t blade[GARDEN_LEAF_VERTICES];
        garden_leaf_mesh(blade);
        az_shape_t *bud = sh + AZ_BUD_SHAPE;
        bud->n = GARDEN_LEAF_VERTICES / 3;
        bud->tri = ARENA_NEW_N(arena, az_tri_t, bud->n);
        f32 q[4];
        quaternion(fvec3_normalize(fvec3_sub(side, fvec3_scale(dir, fvec3_dot(side, dir)))), dir, q);
        for (u32 i = 0; i < GARDEN_LEAF_VERTICES; i++) {
            const f32 *p = blade[i].pos;
            bud->tri[i / 3].p[i % 3] = fvec3_sub(turn(q, (fvec3){ p[0], p[1], p[2] }), fvec3_scale(dir, .65f));
            if (i % 3 == 2)
                az_tri_box(&g->axes, bud->tri + i / 3, 0, 0);
        }
        /* Twig tube and folded bud blade, in their own mesh units. */
        az_extent(sh + AZ_TWIG_SHAPE, fvec3_scale(dir, -.5f), .012f);
        az_extent(sh + AZ_TWIG_SHAPE, fvec3_scale(dir, .5f), .012f);
        az_extent(sh + AZ_BUD_SHAPE, fvec3_scale(dir, -.65f), .47f);
        az_extent(sh + AZ_BUD_SHAPE, fvec3_scale(dir, .65f), .47f);
    }
}
static bool azalea_cluster(plants_t *p, const shrub_t *sh, const garden_shrub_t *s, az_grid_t *grid, fvec3 tip,
                           u32 facing, const f32 *size, u32 n, shoot_site_t *site, garden_instance_t *pink_bud) {
    u16        start = 1 + facing * AZ_SHAPES;
    fvec3      dir = grid->shape[start].dir, side = grid->shape[start + 2].dir;
    fvec3      root = fvec3_sub(tip, fvec3_scale(dir, .058f));
    az_piece_t parts[12];
    u32        num = 0;
    parts[num++]   = (az_piece_t){ fvec3_lerp(tip, root, .5f), .058f, start + AZ_TWIG_SHAPE };
    if (az_blocked(grid, parts[0]))
        return false;
    for (u32 j = 0; j < n; j++) {
        static const u16 whorl[] = { 0, 0, 0, 0, 2, 5 };
        u16              m       = j ? whorl[n] + j : 0;
        u16              id      = start + 2 * m;
        fvec3            face    = grid->shape[id].dir;
        /* Lateral stalks emerge successively lower down the twig. */
        fvec3 base = fvec3_add(tip, fvec3_scale(dir, j ? -.006f * j : .0002f));
        if (j)
            base = fvec3_add(base, fvec3_scale(face, .0008f));
        fvec3 at     = fvec3_add(base, fvec3_scale(face, TREE_FLOWER_STALK * size[j]));
        parts[num++] = (az_piece_t){ at, size[j], id };
        parts[num++] = (az_piece_t){ fvec3_sub(at, fvec3_scale(face, .45f * size[j])), size[j], id + 1 };
        if (az_blocked(grid, parts[num - 2]) || az_blocked(grid, parts[num - 1]))
            return false;
    }
    fvec3 bud    = fvec3_add(fvec3_sub(tip, fvec3_scale(dir, .046f)), fvec3_scale(side, .001f));
    parts[num++] = (az_piece_t){ fvec3_add(bud, fvec3_scale(dir, .0065f)), .010f, start + AZ_BUD_SHAPE };
    if (az_blocked(grid, parts[num - 1]))
        return false;
    /* Commit the support, bud and every blossom together. */
    for (u32 i = 0; i < num; i++)
        az_keep(grid, parts[i]);
    for (u32 j = 0; j < n; j++) {
        az_piece_t        a = parts[1 + 2 * j];
        garden_instance_t f = { .pos = { a.p.x, a.p.y, a.p.z }, .size = a.size, .seed = rng_unit(&p->rng) };
        memcpy(f.quat, grid->shape[a.shape].q, sizeof f.quat);
        f.sky = shrub_sky(0, (a.p.y - sh->ground) / s->height);
        if (rng_unit(&p->rng) < .25f)
            color(p, &f, 237, 149, 179);
        else
            color(p, &f, 231, 97, 149);
        garden_instance(p->g, f);
    }
    *site         = (shoot_site_t){ root, tip };
    *pink_bud     = leaf_at(p, bud, dir, side, .010f);
    pink_bud->sky = .8f;
    color(p, pink_bud, 200, 60, 110);
    return true;
}
typedef struct {
    f32 base, middle, tip, width, fold, corner_motion;
} az_blade_t;

/* A host blade can also turn or shorten in place if its cluster tip remains
   within 18 mm. Test the projection onto each fold and its three edges. */
static bool az_supports(const az_leaf_t *blade, fvec3 tip) {
    fvec3 p = fvec3_sub(tip, blade->base);
    const f32 limit = .018f * .018f;
    for (int half = 0; half < 2; half++) {
        fvec3 v[3] = { blade->v[0], blade->v[1], blade->v[2 + half] };
        fvec3 normal = fvec3_cross(fvec3_sub(v[1], v[0]), fvec3_sub(v[2], v[0]));
        f32 height = fvec3_dot(fvec3_sub(p, v[0]), normal);
        if (height * height > limit * fvec3_dot(normal, normal))
            continue;
        bool inside = true;
        for (int i = 0; i < 3; i++) {
            fvec3 edge = fvec3_sub(v[(i + 1) % 3], v[i]), d = fvec3_sub(p, v[i]);
            inside &= fvec3_dot(fvec3_cross(edge, d), normal) >= 0;
            f32 t = f32_clamp(fvec3_dot(edge, d) / fvec3_dot(edge, edge), 0, 1);
            d = fvec3_sub(d, fvec3_scale(edge, t));
            if (fvec3_dot(d, d) <= limit)
                return true;
        }
        if (inside)
            return true;
    }
    return false;
}
/* The folded corners are symmetric across the midrib. Project the full
   blade once per axis and reuse those intervals for turns and shorter sizes. */
static bool az_fit_leaf(az_grid_t *grid, const az_blade_t *profile, garden_instance_t *leaf, u32 faces, u32 sizes,
                        const fvec3 *tip) {
    fvec3 forward = turn(leaf->quat, (fvec3){ 0, 0, leaf->size });
    fvec3 right = turn(leaf->quat, (fvec3){ leaf->size, 0, 0 });
    fvec3 up = turn(leaf->quat, (fvec3){ 0, leaf->size, 0 });
    az_bounds_t origin, blade[2];
    const f32 margin = .00008f; /* 0.08 mm clearance beyond the motion envelope */
    for (u32 j = 0; j < AZ_PLANES; j++) {
        f32 len = j < 3 ? 1.f : j < 9 ? 1.414214f : 1.732051f;
        f32 along = fvec3_dot(forward, az_axes[j]), across = fvec3_dot(right, az_axes[j]);
        for (u32 k = 0; k < (faces == 4 ? 2u : 1u); k++) {
            f32 a = along * profile->base, b = along * profile->middle, c = along * profile->tip;
            f32 r = leaf->size * len;
            f32 side = fabsf(across) * profile->width + fabsf(fvec3_dot(up, az_axes[j])) * profile->fold +
                       profile->corner_motion * r;
            blade[k].lo[j] = fminf(a - (AZ_TURN_CHORD * profile->base) * r,
                                   fminf(b - side, c - (AZ_TURN_CHORD * profile->tip) * r));
            blade[k].hi[j] = fmaxf(a + (AZ_TURN_CHORD * profile->base) * r,
                                   fmaxf(b + side, c + (AZ_TURN_CHORD * profile->tip) * r));
            f32 tmp = along;
            along = across;
            across = tmp;
        }
        /* plant_drift sweeps the base from calm to sway * (±.25, 0, -1). */
        f32 at = fvec3_dot(position(leaf), az_axes[j]), z = -az_axes[j].z, x = .25f * fabsf(az_axes[j].x);
        origin.lo[j] = at + leaf->sway * fminf(0, z - x) - margin;
        origin.hi[j] = at + leaf->sway * fmaxf(0, z + x) + margin;
    }
    u16 last = 0;
    static const f32 scales[] = { 1, .65f, .35f };
    for (u32 cut = 0; cut < sizes; cut++) {
        f32 scale = scales[cut];
        for (u32 face = 0; face < faces; face++) {
            static const u8 order[] = { 0, 2, 3, 1 }; /* original, quarter turns, reversal */
            u32 dir = order[face];
            az_bounds_t box;
            const az_bounds_t *b = &blade[dir / 2];
            for (int k = 0; k < AZ_PLANES; k++) {
                box.lo[k] = origin.lo[k] + scale * (dir % 2 ? -b->hi[k] : b->lo[k]);
                box.hi[k] = origin.hi[k] + scale * (dir % 2 ? -b->lo[k] : b->hi[k]);
            }
            bool overlap = az_bins(grid, &box, false, NULL);
            bool check_tip = tip && (cut || dir);
            if (overlap || check_tip) {
                fvec3 z = dir < 2 ? forward : right, x = dir < 2 ? right : fvec3_scale(forward, -1);
                f32 sign = dir % 2 ? -scale : scale;
                z = fvec3_scale(z, sign);
                x = fvec3_scale(x, sign * profile->width);
                fvec3 middle = fvec3_add(fvec3_scale(z, profile->middle), fvec3_scale(up, profile->fold * scale));
                az_leaf_t swept = { .base = position(leaf),
                                    .sway = leaf->sway,
                                    .v = { fvec3_scale(z, profile->base), fvec3_scale(z, profile->tip),
                                           fvec3_add(middle, x), fvec3_sub(middle, x) } };
                if (check_tip && !az_supports(&swept, *tip))
                    continue;
                if (overlap) {
                    for (int i = 0; i < 4; i++)
                        swept.r[i] = AZ_VERTEX_CHORD * fvec3_length(swept.v[i]);
                    if (last && az_overlap(&box, grid->parts + last - 1) && az_leaf_hits(grid, last - 1, &swept))
                        continue;
                    grid->query++;
                    last = az_bins(grid, &box, false, &swept);
                    if (last)
                        continue;
                }
            }
            if (dir) {
                /* Rotate about local y by 180, 90 or -90 degrees. */
                static const f32 sn[] = { 0, 1, .70710678f, -.70710678f }, cs[] = { 1, 0, .70710678f, .70710678f };
                f32 *q = leaf->quat, x = q[0], y = q[1], z = q[2], w = q[3];
                q[0] = cs[dir] * x - sn[dir] * z;
                q[1] = cs[dir] * y + sn[dir] * w;
                q[2] = cs[dir] * z + sn[dir] * x;
                q[3] = cs[dir] * w - sn[dir] * y;
            }
            leaf->size *= scale;
            return true;
        }
    }
    return false;
}
/* Prune against just the buds, pedicels and heads in the finished clusters. */
static void azalea_trim(garden_t *g, az_grid_t *grid, u32 first, u32 end, const shoot_site_t *sites,
                        const u16 *host) {
    for (u32 h = 0; h < AZ_BUCKETS; h++) {
        u32 n = 0;
        for (u32 i = 0; i < grid->used[h]; i++)
            if (grid->floral[grid->bins[h][i]])
                grid->bins[h][n++] = grid->bins[h][i];
        grid->used[h] = n;
    }
    tree_element_vertex_t mesh[GARDEN_LEAF_VERTICES];
    garden_leaf_mesh(mesh);
    const f32 *edge = mesh[5].pos;
    az_blade_t blade = { mesh[0].pos[2], edge[2],
                         mesh[2].pos[2], edge[0],
                         edge[1],        AZ_TURN_CHORD * fvec3_length((fvec3){ edge[0], edge[1], edge[2] }) };
    u32 kept = first;
    for (u32 i = first; i < end; i++) {
        garden_instance_t leaf = g->instances[i];
        u32 owner = host[i - first];
        if (az_fit_leaf(grid, &blade, &leaf, 4, 3, owner ? &sites[owner - 1].tip : NULL)) {
            g->instances[kept++] = leaf;
            continue;
        }
        if (!owner)
            continue;
        /* A colliding blade that originally supported the cluster keeps
           growing from that shoot, between its flower stalks. */
        const shoot_site_t *site = sites + owner - 1;
        fvec3 axis = fvec3_normalize(fvec3_sub(site->tip, site->root));
        fvec3 side = fvec3_perpendicular(axis);
        bool found = false;
        for (int trial = 0; trial < 48 && !found; trial++) {
            fvec3 dir = fvec3_rotate(side, axis, GOLDEN_ANGLE * trial);
            f32 depth = .015f - .003f * (trial % 5);
            f32 tilt = trial % 2 ? -.45f : .45f;
            dir = fvec3_normalize(fvec3_add(dir, fvec3_scale(axis, tilt)));
            fvec3 pos = fvec3_sub(site->tip, fvec3_scale(axis, depth));
            leaf.pos[0] = pos.x;
            leaf.pos[1] = pos.y;
            leaf.pos[2] = pos.z;
            fvec3 normal = fvec3_normalize(fvec3_sub(axis, fvec3_scale(dir, fvec3_dot(axis, dir))));
            quaternion(normal, dir, leaf.quat);
            found = az_fit_leaf(grid, &blade, &leaf, 1, 3, NULL);
        }
        if (found)
            g->instances[kept++] = leaf;
    }
    /* Foliage is the closed set just before the open blossom set. */
    u32 removed = end - kept;
    memmove(g->instances + kept, g->instances + end, (g->instance_count - end) * sizeof *g->instances);
    g->instance_count -= removed;
    g->sets[g->set_count - 1].count -= removed;
    g->sets[g->set_count].first -= removed;
}

static u32 azalea_clusters(plants_t *p, const shrub_t *sh, const garden_shrub_t *s, shoot_site_t *sites,
                           garden_instance_t *buds, u32 shoot_leaves, u32 first_leaf, u32 end_leaf,
                           const branch_segment_t *branches, u32 segments) {
    /* Borrow the unused end of the instance buffer for this startup step.
       Reserve room for every flower this call can append before the scratch. */
    u32 first_free = p->g->instance_count + 5 * AZALEA_SITES;
    ASSERT(first_free < GARDEN_MAX_INSTANCES);
    arena_t scratch;
    arena_init(&scratch, p->g->instances + first_free,
               (GARDEN_MAX_INSTANCES - first_free) * sizeof(garden_instance_t));
    az_grid_t *grid = ARENA_NEW(&scratch, az_grid_t);
    az_shapes(grid, &scratch);
    /* Visit only lattice points within 18 mm of the midrib or blade. */
    enum { NX = 96, NY = 64, NZ = 96 };
    typedef u16 leaf_layer_t[NZ][NX];
    /* Remember the leaf at each eligible tip so trimming preserves its cover. */
    ASSERT(end_leaf - shoot_leaves < UINT16_MAX);
    u16 *host = ARENA_NEW_N(&scratch, u16, end_leaf - shoot_leaves);
    leaf_layer_t *foliage = ARENA_NEW_N(&scratch, leaf_layer_t, NY);
    const f32     spacing = .022f;
    fvec3         corner  = { s->x - .5f * NX * spacing, sh->ground - .04f, s->z - .5f * NZ * spacing };
    for (u32 lf = first_leaf; lf < end_leaf; lf++) {
        const garden_instance_t *leaf     = p->g->instances + lf;
        fvec3                    base     = fvec3_scale(fvec3_sub(position(leaf), corner), 1 / spacing);
        static const fvec3       sample[] = {
            { 0, 0, .31f }, { 0, 0, .8f }, { 0, 0, 1.29f }, { .2f, .04251f, .65f }, { -.2f, .04251f, .65f }
        };
        for (u32 k = 0; k < 5; k++) {
            fvec3 m = fvec3_add(base, turn(leaf->quat, fvec3_scale(sample[k], leaf->size / spacing)));
            int   x = (int)m.x, y = (int)m.y, z = (int)m.z;
            if ((u32)x >= NX - 1 || (u32)y >= NY - 1 || (u32)z >= NZ - 1)
                continue;
            /* Squared distance to the next lattice corner differs by 1 - 2d. */
            f32 dx = m.x - x, dy = m.y - y, dz = m.z - z;
            f32 distance = dx * dx + dy * dy + dz * dz, limit = (.018f / spacing) * (.018f / spacing);
            for (int j = 0; j < 2; j++)
                for (int l = 0; l < 2; l++) {
                    f32 d    = distance + j * (1 - 2 * dy) + l * (1 - 2 * dz);
                    u16 *row = &foliage[y + j][z + l][x];
                    u16 id = lf - shoot_leaves + 1;
                    u16 near = d < limit ? id : 0, far = d + 1 - 2 * dx < limit ? id : 0;
                    row[0] = near > row[0] ? near : row[0];
                    row[1] = far > row[1] ? far : row[1];
                }
        }
    }
    /* Cover each straight wood segment, including its thicker base ring. */
    for (u32 j = 0; j < segments; j++) {
        fvec3 a = branches[j].a, b = branches[j].b;
        f32   len   = fvec3_length(fvec3_sub(b, a));
        u32   steps = 1 + (u32)(len / .018f);
        for (u32 k = 0; k < steps; k++)
            az_keep(grid, (az_piece_t){ fvec3_lerp(a, b, (k + .5f) / steps), .006f + .5f * len / steps, 0 });
    }
    u32 count = 0, n = 0;
    f32 size[5];
    for (int y = NY - 1; y >= 0; y--)
        for (int cell = 0; cell < NX * NZ; cell++) {
            int x = cell % NX, z = cell / NX;
            if (!foliage[y][z][x])
                continue;
            /* A rejected cluster carries its original size draws to the next site. */
            if (!n) {
                n = 2 + (u32)(4 * rng_unit(&p->rng));
                for (u32 j = 0; j < n; j++)
                    size[j] = j ? rng_range(&p->rng, .018f, .032f) : rng_range(&p->rng, .028f, .038f);
            }
            fvec3 tip = fvec3_add(corner, (fvec3){ x * spacing, y * spacing, z * spacing });
            if (tip.y < sh->ground + .065f)
                continue;
            f32              azimuth   = atan2f(tip.z - s->z, tip.x - s->x) / (2 * PI_F32);
            u32              sector    = (u32)((azimuth + 1) * AZ_SECTORS + .5f) % AZ_SECTORS;
            static const u32 offsets[] = { 0, 1, AZ_SECTORS - 1 };
            for (u32 orient = 0; orient < 3; orient++) {
                u32 facing = (sector + offsets[orient]) % AZ_SECTORS;
                if (!azalea_cluster(p, sh, s, grid, tip, facing, size, n, sites + count, buds + count))
                    continue;
                u32 witness = foliage[y][z][x] - 1;
                ASSERT(!host[witness]);
                host[witness] = count + 1;
                /* Retire nearby tips in the unvisited half of the grid. */
                for (int dy = -2; dy <= 0; dy++)
                    for (int dz = -2; dz <= 2; dz++) {
                        if (y + dy < 0 || z + dz < 0 || z + dz >= NZ)
                            continue;
                        for (int dx = -2; dx <= 2; dx++)
                            if (dx * dx + dy * dy + dz * dz < 9 && x + dx >= 0 && x + dx < NX)
                                foliage[y + dy][z + dz][x + dx] = 0;
                    }
                if (++count == AZALEA_SITES)
                    goto finished;
                n = 0;
                break;
            }
        }
finished:
    azalea_trim(p->g, grid, shoot_leaves, end_leaf, sites, host);
    return count;
}

static void shrubs(plants_t *p, arena_t *arena) {
    garden_t *g = p->g;
    size_t    scratch = arena->used;
    shrub_t  *sh = ARENA_NEW_N(arena, shrub_t, GARDEN_SHRUB_COUNT);
    garden_instance_t *buds = ARENA_NEW_N(arena, garden_instance_t, AZALEA_SITES);
    cyme_t *heads = ARENA_NEW_N(arena, cyme_t, HEADS_CAP);
    u32     head_count = 0;
    fvec3 *tips = ARENA_NEW_N(arena, fvec3, GARDEN_SHRUB_COUNT * SHOOTS_MAX * 2);
    fvec3 *dirs = tips + GARDEN_SHRUB_COUNT * SHOOTS_MAX;
    branch_segment_t *branches = ARENA_NEW_N(arena, branch_segment_t, (LOBES_MAX * 5 + SHOOTS_MAX) * 2);
    u32 segments = 0;
    u32 shoot_count[GARDEN_SHRUB_COUNT], shoot_leaves = 0, first_leaf = 0, end_leaf = 0;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        shrub_lobes(p, &GARDEN_SHRUBS[i], &sh[i]);

    garden_part_begin(g, GARDEN_MAT_STEM);
    garden_set_begin(g, GARDEN_KIND_LEAF, true);
    g->sets[g->set_count].shrub = true;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *s = &GARDEN_SHRUBS[i];
        if (s->kind == GARDEN_SHRUB_PINK)
            shoot_leaves = g->instance_count;
        shrub_wood(p, s, &sh[i], s->kind == GARDEN_SHRUB_PINK ? branches : NULL, &segments);
        shoot_count[i] = SHOOTS_MIN + (u32)(rng_unit(&p->rng) * (SHOOTS_MAX - SHOOTS_MIN + 1));
        if (shoot_count[i] > SHOOTS_MAX)
            shoot_count[i] = SHOOTS_MAX;
        for (u32 k = 0; k < shoot_count[i]; k++) {
            branch_segment_t *wood = s->kind == GARDEN_SHRUB_PINK ? branches + segments : NULL;
            tips[i * SHOOTS_MAX + k] = shoot(p, s, &sh[i], &dirs[i * SHOOTS_MAX + k], wood);
            if (wood) segments += 2;
        }
        u32 first = g->instance_count;
        shrub_foliage(p, s, &sh[i]);
        if (s->kind == GARDEN_SHRUB_PINK) {
            first_leaf = first;
            end_leaf = g->instance_count;
        }
    }
    garden_part_end(g);
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        shrub_core(p, &GARDEN_SHRUBS[i], &sh[i]);

    /* Viburnum trusses on shoots and across the upper foliage, azalea
       clusters across the leaf surface. Buds join the leaves. */
    shoot_site_t *supports[GARDEN_SHRUB_COUNT] = {0};
    u32 support_count[GARDEN_SHRUB_COUNT] = {0};
    u32 bud_count = 0;
    garden_set_end(g);
    garden_set_begin(g, GARDEN_KIND_FLOWER, true);
    g->sets[g->set_count].shrub = true;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *s = &GARDEN_SHRUBS[i];
        if (s->kind == GARDEN_SHRUB_GREEN)
            continue;
        if (s->kind == GARDEN_SHRUB_PINK) {
            plants_t flowers = {g, 0xae35d901u};
            supports[i] = ARENA_NEW_N(arena, shoot_site_t, AZALEA_SITES);
            support_count[i] = bud_count = azalea_clusters(&flowers, &sh[i], s, supports[i], buds, shoot_leaves,
                                                           first_leaf, end_leaf, branches, segments);
            p->rng = 0xa847082du; /* original seed at the start of the remaining viburnum */
            continue;
        }
        f32 area = 0;
        for (u32 l = 0; l < sh[i].lobe_count; l++)
            area += PI_F32 * sh[i].lobes[l].rx * (sh[i].lobes[l].rx + sh[i].lobes[l].ry) * 0.75f;
        for (u32 k = 0; k < shoot_count[i]; k++)
            truss(p, &sh[i], s, tips[i * SHOOTS_MAX + k], dirs[i * SHOOTS_MAX + k], heads, &head_count);
        u32 sites = (u32)(area * 90);
        supports[i] = ARENA_NEW_N(arena, shoot_site_t, sites);
        for (u32 k = 0; k < sites; k++) {
            fvec3 at, n;
            u32   lobe;
            if (!shrub_point(p, &sh[i], 0.015f, 0.35f * s->height, &at, &n, &lobe))
                continue;
            fvec3 root = lobe_stem_tip(&sh[i].lobes[lobe]);
            supports[i][support_count[i]++] = (shoot_site_t){root, at};
            truss(p, &sh[i], s, at, fvec3_normalize(fvec3_sub(at, root)), heads, &head_count);
        }
    }
    garden_set_end(g);
    garden_set_begin(g, GARDEN_KIND_CYME, true);
    g->sets[g->set_count].shrub = true;
    for (u32 i = 0; i < head_count; i++)
        garden_instance(g, heads[i].disc);
    garden_set_end(g);
    /* The buds: small pointed leaves in the azalea's pink, cast like leaves. */
    garden_set_begin(g, GARDEN_KIND_LEAF, true);
    g->sets[g->set_count].shrub = true;
    for (u32 i = 0; i < bud_count; i++)
        garden_instance(g, buds[i]);
    garden_set_end(g);
    garden_set_begin(g, GARDEN_KIND_PETAL, false);
    g->sets[g->set_count].shrub = true;
    tree_element_vertex_t petal[GARDEN_PETAL_VERTICES];
    garden_petal_mesh(petal);
    fvec3 eye = {petal[2].pos[0], petal[2].pos[1], petal[2].pos[2]}; /* uv (.5, .5) */
    for (u32 i = 0; i < head_count; i++)
        cyme_florets(p, &heads[i], eye);
    garden_set_end(g);

    /* The sampled foliage surface is outside the drawn core. Give each
       such cluster a real twig from inside its lobe to its common site. */
    garden_set_begin(g, GARDEN_KIND_SHOOT, false);
    g->sets[g->set_count].shrub = true;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        for (u32 j = 0; j < support_count[i]; j++) {
            shoot_site_t s = supports[i][j];
            fvec3 d = fvec3_sub(s.tip, s.root), axis = fvec3_normalize(d);
            garden_instance_t shoot = {.pos = {s.tip.x, s.tip.y, s.tip.z}, .size = sqrtf(fvec3_dot(d, d)),
                                       .sky = .65f, .color = {73, 71, 41, 255}};
            quaternion(axis, fvec3_perpendicular(axis), shoot.quat);
            garden_instance(g, shoot);
        }
    }
    garden_set_end(g);
    arena->used = scratch;
}

/* ---- ferns and fallen blossom -------------------------------------------- */

/* Shuttlecocks: one crown, a ring of arching mature fronds and a small,
   upright, paler centre of new growth. */
static void ferns(plants_t *p) {
    garden_set_begin(p->g, GARDEN_KIND_FROND, true);
    const f32 base_angle = atanf(0.5f * 5 * PI_F32 / 6);
    for (u32 i = 0; i < GARDEN_FERN_COUNT; i++) {
        const garden_fern_t *f   = &GARDEN_FERNS[i];
        u32                  old = 10 + (u32)(5 * rng_unit(&p->rng)), young = 3 + (u32)(3 * rng_unit(&p->rng));
        f32                  phase = rng_range(&p->rng, 0, 2 * PI_F32);
        for (u32 j = 0; j < old + young; j++) {
            bool fresh = j >= old;
            f32  az =
                phase + 2 * PI_F32 * ((f32)j + rng_range(&p->rng, -0.16f, 0.16f)) / (fresh ? young : old);
            /* A shuttlecock: the young fronds steep in the middle, the old
               ones rising before they arch out and down (the frond's own
               curve) at their tips. */
            f32   tilt = (fresh ? rng_range(&p->rng, 64, 80) : rng_range(&p->rng, 34, 50)) * DEG - base_angle;
            fvec3 z    = { sinf(az) * cosf(tilt), sinf(tilt), cosf(az) * cosf(tilt) };
            fvec3 y    = { -sinf(az) * sinf(tilt), cosf(tilt), -cosf(az) * sinf(tilt) };
            f32   size = f->radius * (fresh ? rng_range(&p->rng, 0.35f, 0.6f) : rng_range(&p->rng, 0.8f, 1.3f));
            garden_instance_t a = { .pos  = { f->x, garden_height(f->x, f->z), f->z },
                                    .size = size,
                                    .seed = rng_unit(&p->rng),
                                    .sky  = 1,
                                    .sway = 0.05f * size };
            quaternion(y, z, a.quat);
            if (fresh)
                color(p, &a, 86, 110, 50);
            else
                color(p, &a, 60, 88, 38);
            garden_instance(p->g, a);
        }
    }
    garden_set_end(p->g);
}

static bool on_seat(f32 x, f32 z) {
    return x >= GARDEN_SEAT_X0 && x <= GARDEN_SEAT_X1 &&
           fabsf(z - GARDEN_BENCH_Z) <= 0.5f * GARDEN_BENCH_LENGTH_M;
}

static u32 petal_bucket(i32 x, i32 z) {
    return ((u32)x * 73856093u ^ (u32)z * 19349663u) & (PETAL_BUCKETS - 1);
}

static bool petal_space(const garden_t *g, const u32 *heads, const u32 *next, u32 first, f32 x,
                        f32 z) {
    i32 cx = (i32)floorf(x / PETAL_GAP_M), cz = (i32)floorf(z / PETAL_GAP_M);
    for (i32 j = -1; j <= 1; j++)
        for (i32 i = -1; i <= 1; i++)
            for (u32 n = heads[petal_bucket(cx + i, cz + j)]; n; n = next[n - 1]) {
                const garden_instance_t *a  = &g->instances[first + n - 1];
                f32                      dx = a->pos[0] - x, dz = a->pos[2] - z;
                if (dx * dx + dz * dz < PETAL_GAP_M * PETAL_GAP_M)
                    return false;
            }
    return true;
}

static void gaussian_pair(plants_t *p, f32 *x, f32 *z) {
    f32 radius = sqrtf(-2 * logf(fmaxf(rng_unit(&p->rng), 1.0e-7f))), a = rng_range(&p->rng, 0, 2 * PI_F32);
    *x = radius * cosf(a);
    *z = radius * sinf(a);
}

/* How far (x, z), on the flags between the path's setts, lies from the
   nearest joint of GARDEN_BOND's flags (world/garden.h). */
static f32 flag_joint_distance(f32 x, f32 z) {
    f32 a = GARDEN_PATH_X0 + GARDEN_SETT_M, col_m = (GARDEN_PATH_X1 - GARDEN_SETT_M - a) / GARDEN_BOND_COLS;
    f32 z0 = -0.5f * GARDEN_BOND_ROWS * GARDEN_BOND_ROW_M;
    i32 col = (i32)floorf((x - a) / col_m), row = (i32)floorf((z - z0) / GARDEN_BOND_ROW_M);
    if (col < 0 || col >= GARDEN_BOND_COLS || row < 0 || row >= GARDEN_BOND_ROWS)
        return 1.0f;
    u32 v = GARDEN_BOND[row * GARDEN_BOND_COLS + col];
    u32 c0 = v % 10, dr = (v / 10) % 6, w = (v / 60) % 5 + 2, h = v / 300 + 2;
    f32 lx = a + c0 * col_m, hx = lx + w * col_m, lz = z0 + (f32)((i32)row - (i32)dr) * GARDEN_BOND_ROW_M,
        hz = lz + h * GARDEN_BOND_ROW_M;
    return fminf(fminf(x - lx, hx - x), fminf(z - lz, hz - z));
}

/* Where fallen petals stay, 0..1: in drifts patchy at about half a metre,
   thick against the path's kerb setts and in the lee of the bench's feet
   and the boulders, thin across the path's walked middle. No band follows
   an outline: every pocket is broken up by the same patchiness. */
static f32 petal_settle(f32 x, f32 z) {
    f32 n = garden_noise(x * 2.2f + 5.3f, z * 2.2f + 1.9f), drift = 0.1f + 0.9f * n * n * (3 - 2 * n) * n;
    f32 fine = garden_noise(x * 7.0f + 2.1f, z * 7.0f + 8.3f);
    f32 shelter = 0.35f;
    if (x >= GARDEN_PATH_X0 && x <= GARDEN_PATH_X1) {
        f32 edge = fminf(x - GARDEN_PATH_X0, GARDEN_PATH_X1 - x);
        shelter = edge < GARDEN_SETT_M + 0.06f ? 0.6f + 0.4f * fine : 0.12f + 0.15f * fine;
        if (flag_joint_distance(x, z) < 0.012f) /* the joints between the flags */
            shelter = fmaxf(shelter, 0.55f + 0.45f * fine);
    }
    if (boulder_distance(x, z) < 0.15f)
        shelter = fmaxf(shelter, 0.5f + 0.5f * fine);
    if (fabsf(z - GARDEN_BENCH_Z) <= 0.5f * GARDEN_BENCH_LENGTH_M + 0.1f && fabsf(x - GARDEN_BENCH_X) < 0.35f)
        shelter = fmaxf(shelter, 0.4f + 0.6f * fine);
    return drift * shelter;
}

/* The tree's petal colours (tree.glsl: deeper pink at the base, pale at
   the tip, a third of the flowers paler), sRGB. */
static void petal_color(plants_t *p, garden_instance_t *a) {
    f32 tint = rng_unit(&p->rng);
    if (tint < 0.03f)
        color(p, a, 200, 150, 140); /* browning */
    else if (tint < 0.40f)
        color(p, a, 218, 111, 147);
    else if (tint < 0.75f)
        color(p, a, 232, 148, 171);
    else
        color(p, a, 243, 172, 188);
}

/* A pink fall beneath the crown, blown south, settling in drifts (see
   petal_settle); a few dozen on the seat. */
static void fallen_petals(plants_t *p, const tree_t *tree, arena_t *arena) {
    ASSERT(tree->blossom_count > 0);
    size_t scratch = arena->used;
    u32   *heads   = ARENA_NEW_N(arena, u32, PETAL_BUCKETS),
        *next      = ARENA_NEW_N(arena, u32, FALLEN_PETALS);
    garden_t *g    = p->g;
    garden_set_begin(g, GARDEN_KIND_PETAL, false);
    u32 first = g->instance_count, made = 0, on_seat_count = 0;
    for (u32 attempt = 0; made < FALLEN_PETALS && attempt < 2000000; attempt++) {
        f32 x, z;
        if (rng_unit(&p->rng) < 0.96f) {
            const tree_instance_t *b = &tree->blossoms[(u32)(rng_unit(&p->rng) * tree->blossom_count)];
            f32                    nx, nz, wind, unused;
            gaussian_pair(p, &nx, &nz);
            gaussian_pair(p, &wind, &unused);
            x = b->pos[0] + PETAL_SPREAD_STD_M * nx;
            z = b->pos[2] - PETAL_DOWNWIND_M + PETAL_SPREAD_STD_M * nz + PETAL_WIND_STD_M * wind;
        } else {
            x = rng_range(&p->rng, -5, 5);
            z = rng_range(&p->rng, -5, 5);
        }
        if (fabsf(x) > WORLD_SLAB_HALF_SIZE_M || fabsf(z) > WORLD_SLAB_HALF_SIZE_M ||
            hypotf(x - TREE_BASE_X, z - TREE_BASE_Z) < 0.18f || boulder_distance(x, z) < 0)
            continue;
        /* The settling test first: it rejects most tries. */
        if (rng_unit(&p->rng) > petal_settle(x, z))
            continue;
        bool blocked = false;
        for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
            if (hypotf(x - GARDEN_SHRUBS[i].x, z - GARDEN_SHRUBS[i].z) < 0.8f * GARDEN_SHRUBS[i].radius)
                blocked = true;
        if (blocked)
            continue;
        bool seat = on_seat(x, z), hard = seat || (x >= GARDEN_PATH_X0 && x <= GARDEN_PATH_X1) ||
                                          garden_gravel_distance(x, z) <= 0;
        if (seat && on_seat_count >= SEAT_PETALS)
            continue;
        if (hard && !petal_space(g, heads, next, first, x, z))
            continue;
        f32   y = seat   ? GARDEN_SEAT_Y + 0.001f
                  : hard ? 0.0015f
                         : garden_height(x, z) + rng_range(&p->rng, 0.02f, 0.25f) * lawn_length(x, z, garden_cover(x, z).grass);
        fvec3 face = cone(p, (fvec3){ 0, 1, 0 }, (seat ? 8 : hard ? 14 : 35) * DEG);
        if (rng_unit(&p->rng) < 1.0f / 3)
            face = fvec3_scale(face, -1);
        garden_instance_t a = instance(p, (fvec3){ x, y, z }, rng_range(&p->rng, 0.008f, 0.018f), face,
                                       rng_range(&p->rng, 0, 2 * PI_F32));
        petal_color(p, &a);
        garden_instance(g, a);
        on_seat_count += seat;
        if (hard) {
            u32 bucket = petal_bucket((i32)floorf(x / PETAL_GAP_M), (i32)floorf(z / PETAL_GAP_M));
            next[made] = heads[bucket];
            heads[bucket] = made + 1;
        }
        made++;
    }
    ASSERT(made == FALLEN_PETALS);
    /* Under each shrub's skirt, its own fallen leaves: dull olive to brown. */
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *sh = &GARDEN_SHRUBS[i];
        for (u32 k = 0; k < SHRUB_LITTER; k++) {
            f32 a = rng_range(&p->rng, 0, 2 * PI_F32), r = sh->radius * sqrtf(rng_range(&p->rng, 0.25f, 1.1f));
            f32 x = sh->x + r * cosf(a), z = sh->z + r * sinf(a);
            if (fabsf(x) > WORLD_SLAB_HALF_SIZE_M || fabsf(z) > WORLD_SLAB_HALF_SIZE_M || (x >= GARDEN_PATH_X0 && x <= GARDEN_PATH_X1))
                continue;
            garden_instance_t l = instance(p, (fvec3){ x, garden_height(x, z) + 0.004f, z }, rng_range(&p->rng, 0.02f, 0.04f),
                                           cone(p, (fvec3){ 0, 1, 0 }, 30 * DEG), rng_range(&p->rng, 0, 2 * PI_F32));
            if (rng_unit(&p->rng) < 0.5f)
                color(p, &l, 96, 84, 46);
            else
                color(p, &l, 120, 92, 58);
            garden_instance(g, l);
            made++;
        }
    }
    shuffle(p, first, FALLEN_PETALS);
    garden_set_end(g);
    arena->used = scratch;
}

void garden_lawn_build(garden_t *g, arena_t *arena) {
    ASSERT(g && arena);
    plants_t p = { g, 0x6a09e667u };
    grass(&p);
    lawn_flowers(&p, arena);
}

void garden_beds_build(garden_t *g, const tree_t *tree, arena_t *arena) {
    ASSERT(g && tree && arena);
    /* Its own seed keeps the beds and petals independent of the lawn. */
    plants_t p = { g, 0x25002c6eu };
    shrubs(&p, arena);
    ferns(&p);
    fallen_petals(&p, tree, arena);
}

void garden_plants_build(garden_t *g, const tree_t *tree, arena_t *arena) {
    garden_lawn_build(g, arena);
    garden_beds_build(g, tree, arena);
}
