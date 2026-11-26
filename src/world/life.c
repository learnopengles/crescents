#include "world/life.h"
#include "core/random.h"
#include "core/assert.h"
#include "world/walker.h"
#include "world/eclipse.h"
#include "world/tree_mesh.h"

#include <math.h>
#include <string.h>

/* ---- the species ----------------------------------------------------------------
   Light levels and the flash are in life.h. Values marked [est] are estimates for the garden. */

/* Two-spotted bumblebee queen, Bombus bimaculatus: with B. impatiens the
   first queens recorded on 11 and 13 April 2018 (Lanterman et al. 2019,
   Am. Midl. Nat. 182:131, https://metroparkstoledo.com/media/11276/lanterman-2019.pdf);
   16 to 22 mm long (Missouri Dept. of Conservation field guide); nests
   underground, often in old rodent burrows (same). Ground speeds 3.0 to
   15.7 m/s in open country (Osborne et al. 1999, J. Appl. Ecol.); among
   flowers far less [est]. Wing beat 150 to 162 Hz for B. impatiens queens
   (Billardon 2013, Univ. Ottawa thesis, Table 5.1): a blur at any frame
   rate. Before totality's light returns they fly no more, and "the change
   in buzzing was abrupt" (Science News, reporting Galen et al.); how soon they
   came out again is not published [est]. */
#define BEE_CRUISE_M_S   0.8f            /* between flowers [est] */
#define BEE_HOME_M_S     2.5f            /* flying home, slowed for a 10 m garden */
#define BEE_ACCEL_M_S2   5.0f
#define BEE_WORK_S       { 2.0f, 6.0f }  /* on one flower [est] */
#define BEE_LAG_S        { 20.0f, 90.0f } /* light back up to coming out [est] */
#define BEE_NOTICE_S     { 0.5f, 3.0f }  /* light down to heading home */
#define BEE_STAND_M      0.0057f         /* body centre above the toes in graphics/life.c */
#define BEE_CEILING_M    2.6f

/* Spring azure, Celastrina ladon: on the wing late March to mid-May
   (Illinois DNR), wingspan 22 to 35 mm (BAMONA). Flight speed and wing
   beat of small blues not published [est]. Settling takes minutes in life
   (under a lasting cloud, monarchs flew about 5 minutes before clustering
   again, Calvert et al. 1992). Butterflies at one site along the 2024 path
   came back about 40 minutes after third contact (Astronomy, cited in
   life.h). Here it takes tens of seconds. */
#define FLY_CRUISE_M_S   0.9f
#define FLY_ACCEL_M_S2   6.0f
#define FLY_FLAP_HZ      10.0f
#define FLY_SIT_S        { 4.0f, 14.0f }
#define FLY_LAG_S        { 30.0f, 90.0f }
#define FLY_NOTICE_S     { 3.0f, 12.0f }
#define FLY_STAND_M      0.0036f
/* The folded leaf is higher at the toes than at the midrib. */
#define LEAF_FOLD_AT_FLY_TOES_M (0.0029f * 0.213f)
#define FLY_CEILING_M    2.0f
#define FLY_CLOSED_RAD   1.56f /* wings held together over the back */
#define FLY_BASK_RAD     0.45f /* a basking V */
#define FLY_GLIDE_RAD    0.20f

/* Firefly: Pyractomena borealis, the spring treetop flasher, 11 to 19 mm.
   Its males fly "among the leafless branches 2-8 meters above the ground"
   (Lloyd 1966); here they keep below a standing eye (FF_CEILING_M), and
   some flash from the trunk's bark, where its females sit and its larvae
   pupate. Near 41 degrees north its adults are out from late April [est].
   On 8 April they are a few weeks early. Flight speed [est]. */
#define FF_CRUISE_M_S    0.35f
#define FF_ACCEL_M_S2    2.0f
#define FF_LAG_S         { 3.0f, 30.0f } /* dark to first rising */
#define FF_NOTICE_S      { 1.0f, 6.0f }
#define FF_STAND_M       0.00245f
#define FF_PERCHERS      4      /* flash from their resting place on the bark */
/* Never above a standing eye, less a margin: then no firefly is ever
   between a walker and the sun, wherever the sun stands above the horizon
   (the eclipsed sun, its inner corona and their glare included: at 2
   degrees of altitude the sight line falls 0.17 m over the slab's 10 m). */
#define FF_CEILING_M     (WALKER_EYE_HEIGHT_M - 0.25f)

#define SLAB_INSET_M     0.30f /* from the slab's edge */
/* The wind's motion of what an animal sat on stays with it over its first
   CARRY_M away (life_pose_t's perched), less than any two sites lie apart. */
#define CARRY_M          0.08f
#define EYE_CLEAR_M      0.60f /* an animal in flight keeps this far from the eye */
#define EYE_FLUSH_M      0.40f /* one sitting flies off when the eye comes this near */
#define SUBSTEP_S        (1.0f / 120.0f)
#define MAX_SUBSTEPS     12

/* ---- small helpers -------------------------------------------------------------- */

static fvec3 v3(f32 x, f32 y, f32 z) {
    return (fvec3){ x, y, z };
}
static fvec3 flat(fvec3 a) {
    return v3(a.x, 0.0f, a.z);
}

static f32 pick(u32 *s, const f32 range[2]) {
    return rng_range(s, range[0], range[1]);
}

static fvec3 rotate_q(const f32 q[4], fvec3 v) {
    fvec3 u = { q[0], q[1], q[2] };
    fvec3 t = fvec3_scale(fvec3_cross(u, v), 2.0f);
    return fvec3_add(fvec3_add(v, fvec3_scale(t, q[3])), fvec3_cross(u, t));
}

void life_basis_quat(fvec3 x, fvec3 y, fvec3 z, f32 q[4]) {
    f32 t = x.x + y.y + z.z;
    if (t > 0.0f) {
        f32 s = 2.0f * sqrtf(t + 1.0f);
        q[3] = 0.25f * s, q[0] = (y.z - z.y) / s, q[1] = (z.x - x.z) / s, q[2] = (x.y - y.x) / s;
    } else if (x.x > y.y && x.x > z.z) {
        f32 s = 2.0f * sqrtf(1.0f + x.x - y.y - z.z);
        q[3] = (y.z - z.y) / s, q[0] = 0.25f * s, q[1] = (y.x + x.y) / s, q[2] = (z.x + x.z) / s;
    } else if (y.y > z.z) {
        f32 s = 2.0f * sqrtf(1.0f + y.y - x.x - z.z);
        q[3] = (z.x - x.z) / s, q[0] = (y.x + x.y) / s, q[1] = 0.25f * s, q[2] = (z.y + y.z) / s;
    } else {
        f32 s = 2.0f * sqrtf(1.0f + z.z - x.x - y.y);
        q[3] = (x.y - y.x) / s, q[0] = (z.x + x.z) / s, q[1] = (z.y + y.z) / s, q[2] = 0.25f * s;
    }
}

/* ---- the flash -------------------------------------------------------------------- */

f32 life_flash(f32 t) {
    if (t <= 0.0f || t >= LIFE_FLASH_S)
        return 0.0f;
    f32 s = sinf(PI_F32 * t / LIFE_FLASH_S);
    return s * s;
}

/* CIE 1931 2-degree observer, the multi-lobe fit of Wyman, Sloan & Shirley
   2013 (JCGT 2:2, https://jcgt.org/published/0002/02/01/), as sky.c's stars. */
static f64 lobe(f64 l, f64 mu, f64 lo, f64 hi) {
    f64 t = (l - mu) / (l < mu ? lo : hi);
    return exp(-0.5 * t * t);
}

void life_lantern_colour(f32 out[3]) {
    f64 x = 0, y = 0, z = 0, sigma = LIFE_FLASH_FWHM_NM / 2.3548;
    for (f64 l = 380.0; l <= 780.0; l += 1.0) {
        f64 p = exp(-0.5 * (l - LIFE_FLASH_PEAK_NM) * (l - LIFE_FLASH_PEAK_NM) / (sigma * sigma));
        x += p * (1.056 * lobe(l, 599.8, 37.9, 31.0) + 0.362 * lobe(l, 442.0, 16.0, 26.7) - 0.065 * lobe(l, 501.1, 20.4, 26.2));
        y += p * (0.821 * lobe(l, 568.8, 46.9, 40.5) + 0.286 * lobe(l, 530.9, 16.3, 31.1));
        z += p * (1.217 * lobe(l, 437.0, 11.8, 36.0) + 0.681 * lobe(l, 459.0, 26.0, 13.8));
    }
    /* XYZ (D65) to linear Rec.2020, ITU-R BT.2020's primaries. */
    out[0] = (f32)((1.7166512 * x - 0.3556708 * y - 0.2533663 * z) / y);
    out[1] = (f32)((-0.6666844 * x + 1.6164812 * y + 0.0157685 * z) / y);
    out[2] = (f32)((0.0176399 * x - 0.0427706 * y + 0.9421031 * z) / y);
}

/* Its surface, by a fine sum over the ellipsoid's parameters. */
static f32 lantern_area(void) {
    static const f32 r_mm[3] = LIFE_LANTERN_RADII_MM;
    const f64 a = r_mm[0] * 1.0e-3, b = r_mm[1] * 1.0e-3, c = r_mm[2] * 1.0e-3, pi = acos(-1.0);
    enum { N = 96 };
    f64 sum = 0.0;
    for (u32 i = 0; i < N; i++)
        for (u32 j = 0; j < 2 * N; j++) {
            f64 t = pi * (i + 0.5) / N, p = pi * (j + 0.5) / N, st = sin(t), ct = cos(t), sp = sin(p), cp = cos(p);
            /* |dX/dt x dX/dp| for X = (a st cp, b st sp, c ct) */
            f64 nx = b * c * st * st * cp, ny = a * c * st * st * sp, nz = a * b * st * ct;
            sum += sqrt(nx * nx + ny * ny + nz * nz) * (pi / N) * (pi / N);
        }
    return (f32)sum;
}

f32 life_lantern_luminance(void) {
    return LIFE_FLASH_PEAK_LM / (PI_F32 * lantern_area());
}

fvec3 life_lantern_vertex(u32 i) {
    const f32 at[3] = LIFE_LANTERN_AT_MM, r[3] = LIFE_LANTERN_RADII_MM;
    f32 t = PI_F32 * (f32)(i / LIFE_LANTERN_SEGMENTS) / LIFE_LANTERN_RINGS;
    f32 f = 2.0f * PI_F32 * (f32)(i % LIFE_LANTERN_SEGMENTS) / LIFE_LANTERN_SEGMENTS;
    return v3(at[0] * 0.001f + r[0] * 0.001f * sinf(t) * cosf(f),
              at[1] * 0.001f + r[1] * 0.001f * sinf(t) * sinf(f),
              at[2] * 0.001f + r[2] * 0.001f * cosf(t));
}

void life_lantern_triangle(u32 i, u16 out[3]) {
    /* One triangle at each pole, two per quad between those rings. */
    u32 band = (i + LIFE_LANTERN_SEGMENTS) / (2 * LIFE_LANTERN_SEGMENTS);
    u32 side = i % LIFE_LANTERN_SEGMENTS;
    u16 a = (u16)(band * LIFE_LANTERN_SEGMENTS + side);
    u16 b = (u16)(band * LIFE_LANTERN_SEGMENTS + (side + 1) % LIFE_LANTERN_SEGMENTS);
    out[0] = a;
    if (i / LIFE_LANTERN_SEGMENTS % 2 == 0) {
        out[1] = (u16)(a + LIFE_LANTERN_SEGMENTS);
        out[2] = (u16)(b + LIFE_LANTERN_SEGMENTS);
    } else {
        out[1] = (u16)(b + LIFE_LANTERN_SEGMENTS);
        out[2] = b;
    }
}

f32 life_lantern_mesh_luminance(void) {
    f32 area = 0.0f;
    for (u32 i = 0; i < LIFE_LANTERN_TRIANGLES; i++) {
        u16 tri[3];
        life_lantern_triangle(i, tri);
        fvec3 p = life_lantern_vertex(tri[0]);
        fvec3 ab = fvec3_sub(life_lantern_vertex(tri[1]), p);
        fvec3 ac = fvec3_sub(life_lantern_vertex(tri[2]), p);
        area += 0.5f * fvec3_length(fvec3_cross(ab, ac));
    }
    /* Mean projected area is area / 4 for either convex surface.
       Dividing by the mesh area therefore gives the same mean intensity. */
    return LIFE_FLASH_PEAK_LM / (PI_F32 * area);
}

/* ---- the garden as obstacles ------------------------------------------------------- */

/* Distance from p to the surface of an ellipsoid of radii r about c
   (negative inside), approximated by the scaled radius. */
static f32 ellipsoid_distance(fvec3 p, fvec3 c, fvec3 r) {
    fvec3 d = fvec3_sub(p, c);
    fvec3 q = v3(d.x / r.x, d.y / r.y, d.z / r.z);
    f32 k = fvec3_length(q), m = fminf(r.x, fminf(r.y, r.z));
    return (k - 1.0f) * m;
}

static f32 segment_distance(fvec3 p, fvec3 a, fvec3 b) {
    fvec3 ab = fvec3_sub(b, a), ap = fvec3_sub(p, a);
    f32 t = f32_clamp(fvec3_dot(ap, ab) / fmaxf(fvec3_dot(ab, ab), 1.0e-12f), 0.0f, 1.0f);
    return fvec3_length(fvec3_sub(ap, fvec3_scale(ab, t)));
}

static fvec3 shrub_radii(const garden_shrub_t *s) {
    return v3(s->radius, s->height, s->radius);
}
static fvec3 shrub_centre(const garden_shrub_t *s) {
    return v3(s->x, garden_height(s->x, s->z), s->z);
}

/* A boulder as an ellipsoid of its half extents, turned by its yaw, grown
   for its lumps. */
static f32 boulder_distance(fvec3 p, const garden_boulder_t *b) {
    f32 ground = garden_height(b->x, b->z);
    f32 cy = ground - b->half[1] * 2.0f * GARDEN_BOULDER_BURIED + b->half[1];
    fvec3 d = v3(p.x - b->x, p.y - cy, p.z - b->z);
    f32 c = cosf(b->yaw), s = sinf(b->yaw);
    fvec3 local = v3(c * d.x - s * d.z, d.y, s * d.x + c * d.z);
    return ellipsoid_distance(local, v3(0, 0, 0), v3(b->half[0] * 1.12f, b->half[1] * 1.12f, b->half[2] * 1.12f));
}

static f32 box_distance(fvec3 p, fvec3 lo, fvec3 hi) {
    fvec3 c = fvec3_scale(fvec3_add(lo, hi), 0.5f), h = fvec3_scale(fvec3_sub(hi, lo), 0.5f);
    fvec3 q = v3(fabsf(p.x - c.x) - h.x, fabsf(p.y - c.y) - h.y, fabsf(p.z - c.z) - h.z);
    fvec3 o = v3(fmaxf(q.x, 0), fmaxf(q.y, 0), fmaxf(q.z, 0));
    return fvec3_length(o) + fminf(fmaxf(q.x, fmaxf(q.y, q.z)), 0.0f);
}

/* Clearance from p to everything solid in the garden, metres (negative
   inside): the ground, the shrubs, the boulders, the bench and the tree's
   low wood. Only nearby surfaces affect flight. */
/* The ground stands at most this high (the mound at the trunk's foot). */
#define GROUND_TOP_M 0.20f

static f32 clearance(const life_sites_t *s, fvec3 p) {
    f32 d = p.y < GROUND_TOP_M + 0.25f ? p.y - garden_height(p.x, p.z) : p.y - GROUND_TOP_M;
    d = fminf(d, 0.25f);
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *sh = &GARDEN_SHRUBS[i];
        if (fabsf(p.x - sh->x) < sh->radius + 0.30f && fabsf(p.z - sh->z) < sh->radius + 0.30f)
            d = fminf(d, ellipsoid_distance(p, s->shrub_centres[i], shrub_radii(sh)));
    }
    for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++) {
        const garden_boulder_t *b = &GARDEN_BOULDERS[i];
        f32 reach = 1.12f * fmaxf(b->half[0], b->half[2]) + 0.5f;
        if (fabsf(p.x - b->x) < reach && fabsf(p.z - b->z) < reach)
            d = fminf(d, boulder_distance(p, b));
    }
    d = fminf(d, box_distance(p, v3(GARDEN_SEAT_X0 - 0.06f, 0.0f, GARDEN_BENCH_Z - 0.5f * GARDEN_BENCH_LENGTH_M - 0.08f),
                              v3(GARDEN_SEAT_X1 + 0.10f, GARDEN_BENCH_BACK_Y + 0.03f,
                                 GARDEN_BENCH_Z + 0.5f * GARDEN_BENCH_LENGTH_M + 0.08f)));
    if (p.x < s->wood_lo.x - d || p.x > s->wood_hi.x + d ||
        p.z < s->wood_lo.z - d || p.z > s->wood_hi.z + d)
        return d;
    for (u32 i = 0; i < s->wood_count; i++) {
        const life_wood_t *w = &s->wood[i];
        /* A capsule outside the current clearance cannot be its minimum.
           Reject on an axis before projecting onto the segment. */
        f32 reach = d + w->radius;
        if (reach <= 0.0f ||
            (p.y - reach > w->a.y && p.y - reach > w->b.y) ||
            (p.y + reach < w->a.y && p.y + reach < w->b.y) ||
            (p.x - reach > w->a.x && p.x - reach > w->b.x) ||
            (p.x + reach < w->a.x && p.x + reach < w->b.x) ||
            (p.z - reach > w->a.z && p.z - reach > w->b.z) ||
            (p.z + reach < w->a.z && p.z + reach < w->b.z))
            continue;
        d = fminf(d, segment_distance(p, w->a, w->b) - w->radius);
    }
    return d;
}

static fvec3 clearance_gradient(const life_sites_t *s, fvec3 p) {
    const f32 e = 0.003f;
    fvec3 g = v3(clearance(s, v3(p.x + e, p.y, p.z)) - clearance(s, v3(p.x - e, p.y, p.z)),
                 clearance(s, v3(p.x, p.y + e, p.z)) - clearance(s, v3(p.x, p.y - e, p.z)),
                 clearance(s, v3(p.x, p.y, p.z + e)) - clearance(s, v3(p.x, p.y, p.z - e)));
    f32 l = fvec3_length(g);
    return l > 1.0e-9f ? fvec3_scale(g, 1.0f / l) : v3(0, 1, 0);
}

/* Which shrub a point lies on or in, or -1. */
static i32 shrub_at(fvec3 p) {
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        if (ellipsoid_distance(p, shrub_centre(&GARDEN_SHRUBS[i]), shrub_radii(&GARDEN_SHRUBS[i])) < 0.12f)
            return (i32)i;
    return -1;
}

/* Whether the straight flight a..b stays at least 4 cm from obstacles. */
static bool clear_line(const life_sites_t *s, fvec3 a, fvec3 b) {
    f32 l = fvec3_length(fvec3_sub(b, a));
    u32 n = 1 + (u32)(l / 0.05f);
    for (u32 i = 1; i < n; i++)
        if (clearance(s, fvec3_lerp(a, b, (f32)i / (f32)n)) < 0.04f)
            return false;
    return true;
}

/* ---- the sites ------------------------------------------------------------------------ */

static fvec3 node_at(const tree_node_t *n) {
    return v3(n->pos[0], n->pos[1], n->pos[2]);
}

static fvec3 instance_axis(const f32 q[4], fvec3 local) {
    return fvec3_normalize(rotate_q(q, local));
}

/* Keeps a candidate when it is at least `gap` from every kept one of the list. */
static bool apart(const life_flower_t *f, u32 n, fvec3 p, f32 gap) {
    for (u32 i = 0; i < n; i++)
        if (fvec3_length(fvec3_sub(f[i].pos, p)) < gap)
            return false;
    return true;
}
static bool perch_apart(const life_perch_t *f, u32 n, fvec3 p, f32 gap) {
    for (u32 i = 0; i < n; i++)
        if (fvec3_length(fvec3_sub(f[i].pos, p)) < gap)
            return false;
    return true;
}

static bool on_slab(fvec3 p, f32 inset) {
    return fabsf(p.x) < WORLD_SLAB_HALF_SIZE_M - inset && fabsf(p.z) < WORLD_SLAB_HALF_SIZE_M - inset;
}

/* How many of each kind (life_flower_kind_t) at most. */
static const u32 FLOWER_QUOTA[4] = { 24, 20, 16, 30 };

static void add_flower(life_sites_t *s, fvec3 pos, fvec3 face, u32 kind, f32 gap, life_host_t host) {
    u32 have = 0;
    for (u32 i = 0; i < s->flower_count; i++)
        have += s->flowers[i].kind == kind;
    if (have < FLOWER_QUOTA[kind] && s->flower_count < LIFE_MAX_FLOWERS && on_slab(pos, 0.5f) &&
        apart(s->flowers, s->flower_count, pos, gap))
        s->flowers[s->flower_count++] = (life_flower_t){ pos, face, kind, host };
}

/* What the wind does to a garden instance of `set` is done in its draw's
   shader: the animal's pose carries the instance and the draw's kind, and
   1 for a lawn flower's head (a flower in a set that does not cast), as
   graphics/garden.c draws them. */
static life_host_t plant_host(const garden_instance_t *a, const garden_set_t *set) {
    return (life_host_t){ .pos_size = { a->pos[0], a->pos[1], a->pos[2], a->size },
                          .quat     = { a->quat[0], a->quat[1], a->quat[2], a->quat[3] },
                          .data     = { a->seed, a->sky, a->sway, 0.0f },
                          .kind     = LIFE_HOST_PLANT,
                          .wind     = { (f32)set->kind, !set->casts && set->kind == GARDEN_KIND_FLOWER ? 1.0f : 0.0f } };
}

static life_host_t tree_host(const tree_instance_t *a) {
    return (life_host_t){ .pos_size = { a->pos[0], a->pos[1], a->pos[2], a->size },
                          .quat     = { a->quat[0], a->quat[1], a->quat[2], a->quat[3] },
                          .data     = { a->branch, a->attach_u, a->seed, a->sky },
                          .kind     = LIFE_HOST_TREE,
                          .wind     = { 0.0f, 0.0f } };
}

/* The leaf's middle: its stalk then half its blade along local +z. */
static fvec3 leaf_middle(const garden_instance_t *a) {
    fvec3 along = instance_axis(a->quat, v3(0, 0, 1));
    return fvec3_add(v3(a->pos[0], a->pos[1], a->pos[2]), fvec3_scale(along, 0.8f * a->size));
}

/* Bark contact on the drawn, faceted trunk. Cast horizontally from the
   node to preserve the original height and side, then take the face
   normal and the interpolated wind coordinate from the hit triangle. */
static life_perch_t bark_contact(const tree_wood_mesh_t *wood, fvec3 origin, fvec3 radial) {
    life_perch_t result = { 0 };
    f32 closest = INFINITY;
    for (u32 i = 0; i < wood->index_count; i += 3) {
        const tree_wood_vertex_t *a = &wood->vertices[wood->indices[i]];
        if (a->branch != 0)
            break;
        const tree_wood_vertex_t *b = &wood->vertices[wood->indices[i + 1]];
        const tree_wood_vertex_t *c = &wood->vertices[wood->indices[i + 2]];
        fvec3 p = v3(a->pos[0], a->pos[1], a->pos[2]);
        fvec3 e = fvec3_sub(v3(b->pos[0], b->pos[1], b->pos[2]), p);
        fvec3 f = fvec3_sub(v3(c->pos[0], c->pos[1], c->pos[2]), p);
        fvec3 cross = fvec3_cross(radial, f);
        f32 det = fvec3_dot(e, cross);
        if (det >= -1.0e-9f)
            continue;
        fvec3 off = fvec3_sub(origin, p), q = fvec3_cross(off, e);
        f32 u = fvec3_dot(off, cross) / det, v = fvec3_dot(radial, q) / det;
        f32 t = fvec3_dot(f, q) / det;
        if (t <= 0.0f || t >= closest || u < 0.0f || v < 0.0f || u + v > 1.0f)
            continue;
        closest = t;
        result = (life_perch_t){ fvec3_add(origin, fvec3_scale(radial, t)), fvec3_normalize(fvec3_cross(e, f)), v3(0, 1, 0),
                                 { .data = { 0.0f, a->u + u * (b->u - a->u) + v * (c->u - a->u) }, .kind = LIFE_HOST_WOOD } };
    }
    ASSERT(result.host.kind == LIFE_HOST_WOOD);
    return result;
}

/* Height maps from the generated foliage and flower heads. Shearing x,z
   by height gives the columns seen from overhead and from the sun at
   35, 49 and 60 degrees over the default eclipse site. Looking in the
   neighbouring 4 cm cells also rejects cover near the column's edge. */
enum { BASK_MAP_SIDE = 320, BASK_DIRECTIONS = 4, BASK_PER_SHRUB = 4, BASK_COUNT = 17 };

static i32 bask_cell(f32 x) {
    return (i32)floorf(x / 0.04f) + BASK_MAP_SIDE / 2;
}

static void bask_cover(f32 *maps, const fvec3 slopes[BASK_DIRECTIONS], fvec3 p) {
    for (u32 j = 0; j < BASK_DIRECTIONS; j++) {
        i32 x = bask_cell(p.x - p.y * slopes[j].x), z = bask_cell(p.z - p.y * slopes[j].z);
        if (x >= 0 && x < BASK_MAP_SIDE && z >= 0 && z < BASK_MAP_SIDE) {
            f32 *h = &maps[(j * BASK_MAP_SIDE + (u32)z) * BASK_MAP_SIDE + (u32)x];
            *h = fmaxf(*h, p.y);
        }
    }
}

static bool bask_exposed(const f32 *maps, const fvec3 slopes[BASK_DIRECTIONS], fvec3 p) {
    for (u32 j = 0; j < BASK_DIRECTIONS; j++) {
        i32 x = bask_cell(p.x - p.y * slopes[j].x), z = bask_cell(p.z - p.y * slopes[j].z);
        if (x < 1 || x >= BASK_MAP_SIDE - 1 || z < 1 || z >= BASK_MAP_SIDE - 1)
            return false;
        for (i32 dz = -1; dz <= 1; dz++)
            for (i32 dx = -1; dx <= 1; dx++)
                if (maps[(j * BASK_MAP_SIDE + (u32)(z + dz)) * BASK_MAP_SIDE + (u32)(x + dx)] > p.y + 0.025f)
                    return false;
    }
    return true;
}

static size_t basking_sites(life_sites_t *out, const garden_t *g, const tree_t *tree, arena_t *scratch) {
    size_t mark = scratch->used;
    f32 *maps = ARENA_NEW_N(scratch, f32, BASK_DIRECTIONS * BASK_MAP_SIDE * BASK_MAP_SIDE);
    eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    fvec3 sun = eclipse_state_for_place(0.5f, &place).sun_dir;
    fvec3 azimuth = fvec3_normalize(flat(sun));
    fvec3 slopes[BASK_DIRECTIONS] = { { 0 }, fvec3_scale(azimuth, 1.0f / tanf(35.0f * PI_F32 / 180.0f)),
                                      fvec3_scale(flat(sun), 1.0f / sun.y),
                                      fvec3_scale(azimuth, 1.0f / tanf(60.0f * PI_F32 / 180.0f)) };
    for (u32 si = 0; si < g->set_count; si++) {
        const garden_set_t *set = &g->sets[si];
        if (!set->shrub)
            continue;
        for (u32 k = 0; k < set->count; k++) {
            const garden_instance_t *a = &g->instances[set->first + k];
            fvec3 p = set->kind == GARDEN_KIND_LEAF ? leaf_middle(a) : v3(a->pos[0], a->pos[1], a->pos[2]);
            bask_cover(maps, slopes, p);
        }
    }
    const tree_instance_t *crown[] = { tree->blossoms, tree->leaves, tree->buds };
    const u32 counts[] = { tree->blossom_count, tree->leaf_count, tree->bud_count };
    for (u32 i = 0; i < 3; i++)
        for (u32 k = 0; k < counts[i]; k++) {
            const f32 *p = crown[i][k].pos;
            bask_cover(maps, slopes, v3(p[0], p[1], p[2]));
        }

    u32 chosen[GARDEN_SHRUB_COUNT] = { 0 };
    for (u32 si = 0; si < g->set_count && out->perch_count < BASK_COUNT; si++) {
        const garden_set_t *set = &g->sets[si];
        if (!set->shrub || set->kind != GARDEN_KIND_LEAF)
            continue;
        for (u32 k = 0; k < set->count && out->perch_count < BASK_COUNT; k++) {
            const garden_instance_t *a = &g->instances[set->first + k];
            if (a->sky < 0.85f || a->size < 0.018f || a->color[0] > 2 * a->color[1])
                continue;
            fvec3 up = instance_axis(a->quat, v3(0, 1, 0));
            if (up.y < 0.9f)
                continue;
            fvec3 mid = leaf_middle(a);
            if (!on_slab(mid, 0.5f) || !bask_exposed(maps, slopes, mid))
                continue;
            i32 shrub = shrub_at(mid);
            if (shrub < 0 || chosen[shrub] >= BASK_PER_SHRUB || !perch_apart(out->perches, out->perch_count, mid, 0.3f))
                continue;
            chosen[shrub]++;
            out->perches[out->perch_count++] = (life_perch_t){ mid, up, instance_axis(a->quat, v3(0, 0, 1)), plant_host(a, set) };
        }
    }
    size_t peak = scratch->used;
    scratch->used = mark;
    return peak;
}

/* The disc's nominal dome apex is between florets. Find the closest real
   corolla eye, at uv (1/2, 1/2) in the near petal mesh. */
static void viburnum_contacts(life_sites_t *out, const garden_t *g) {
    tree_element_vertex_t petal[GARDEN_PETAL_VERTICES];
    garden_petal_mesh(petal);
    const tree_element_vertex_t *centre = NULL;
    for (u32 i = 0; i < GARDEN_PETAL_VERTICES; i++)
        if (petal[i].uv[0] == 0.5f && petal[i].uv[1] == 0.5f)
            centre = &petal[i];
    ASSERT(centre);
    for (u32 i = 0; i < out->flower_count; i++) {
        life_flower_t *f = &out->flowers[i];
        if (f->kind != LIFE_FLOWER_VIBURNUM)
            continue;
        f32 best = INFINITY;
        fvec3 target = f->pos;
        for (u32 si = 0; si < g->set_count; si++) {
            const garden_set_t *set = &g->sets[si];
            if (!set->shrub || set->kind != GARDEN_KIND_PETAL)
                continue;
            for (u32 k = 0; k < set->count; k++) {
                const garden_instance_t *a = &g->instances[set->first + k];
                fvec3 p = v3(a->pos[0], a->pos[1], a->pos[2]), d = fvec3_sub(p, target);
                if (fvec3_dot(d, d) > 0.035f * 0.035f)
                    continue;
                p = fvec3_add(p, rotate_q(a->quat, fvec3_scale(v3(centre->pos[0], centre->pos[1], centre->pos[2]), a->size)));
                d = fvec3_sub(p, target);
                f32 d2 = fvec3_dot(d, d);
                if (d2 < best) {
                    best = d2;
                    f->pos = p;
                    f->face = instance_axis(a->quat, v3(centre->normal[0], centre->normal[1], centre->normal[2]));
                    f->host = plant_host(a, set);
                }
            }
        }
        ASSERT(best < INFINITY);
    }
}

static fvec3 flower_contact(const f32 pos[3], const f32 quat[4], f32 size, fvec3 petal) {
    return fvec3_add(v3(pos[0], pos[1], pos[2]), rotate_q(quat, fvec3_scale(petal, size)));
}

size_t life_sites_build(life_sites_t *out, const garden_t *g, const tree_t *tree, arena_t *scratch) {
    ASSERT(out != NULL && g != NULL && tree != NULL);
    memset(out, 0, sizeof *out);
    /* The middle of the first cupped petal (uv 0.5, 0.5) is solid.
       The cone's apex has no coverage in the stamen material. */
    size_t flower_mark = scratch->used;
    tree_element_vertex_t *flower = ARENA_NEW_N(scratch, tree_element_vertex_t, TREE_FLOWER_VERTICES);
    tree_flower_mesh(flower);
    fvec3 contact = v3(flower[2].pos[0], flower[2].pos[1], flower[2].pos[2]);
    size_t peak = scratch->used;
    scratch->used = flower_mark;
    /* Flowers, from the garden's own instances: every k-th of each kind
       that an insect can reach, spread apart. */
    for (u32 si = 0; si < g->set_count; si++) {
        const garden_set_t *set = &g->sets[si];
        if (set->kind != GARDEN_KIND_FLOWER && set->kind != GARDEN_KIND_CYME)
            continue;
        u32 stride = set->casts ? 7 : 11;
        for (u32 k = 0; k < set->count; k += stride) {
            const garden_instance_t *a = &g->instances[set->first + k];
            fvec3 pos = v3(a->pos[0], a->pos[1], a->pos[2]), face = instance_axis(a->quat, v3(0, 1, 0));
            if (!set->casts) { /* the lawn's daisies, buttercups and cuckooflowers */
                if (face.y > 0.6f)
                    add_flower(out, flower_contact(a->pos, a->quat, a->size, contact), face, LIFE_FLOWER_LAWN, 0.25f, plant_host(a, set));
            } else if (set->kind == GARDEN_KIND_CYME) { /* refined to a drawn floret eye below */
                if (face.y > 0.35f && a->sky > 0.75f)
                    add_flower(out, fvec3_add(pos, fvec3_scale(face, GARDEN_CYME_APEX * a->size)), face, LIFE_FLOWER_VIBURNUM, 0.20f,
                               (life_host_t){ .kind = LIFE_HOST_NONE });
            } else if (face.y > 0.2f && a->sky > 0.75f) { /* an azalea */
                add_flower(out, flower_contact(a->pos, a->quat, a->size, contact), face, LIFE_FLOWER_AZALEA, 0.15f, plant_host(a, set));
            }
        }
    }
    /* The cherry's lowest blossom at the crown's rim, open to the side and
       facing out or down, reached from below the crown. */
    for (u32 k = 0; k < tree->blossom_count; k += 3) {
        const tree_instance_t *a = &tree->blossoms[k];
        fvec3 pos = v3(a->pos[0], a->pos[1], a->pos[2]), face = instance_axis(a->quat, v3(0, 1, 0));
        fvec3 out_dir = fvec3_normalize(v3(pos.x - TREE_BASE_X, 0.0f, pos.z - TREE_BASE_Z));
        if (pos.y > 1.75f && pos.y < 2.35f && a->side > 0.55f && fvec3_dot(face, out_dir) > 0.3f && face.y < 0.3f)
            add_flower(out, flower_contact(a->pos, a->quat, a->size, contact), face, LIFE_FLOWER_CHERRY, 0.30f, tree_host(a));
    }
    viburnum_contacts(out, g);
    size_t bask = basking_sites(out, g, tree, scratch);
    if (bask > peak)
        peak = bask;
    /* Outer leaves low on the shrubs' sides to hang under. */
    for (u32 si = 0; si < g->set_count; si++) {
        const garden_set_t *set = &g->sets[si];
        if (set->kind != GARDEN_KIND_LEAF || !set->shrub)
            continue;
        for (u32 k = 0; k < set->count; k += 13) {
            const garden_instance_t *a = &g->instances[set->first + k];
            if (a->size < 0.03f || a->color[0] > 2 * a->color[1]) /* small or a bud */
                continue;
            fvec3 mid = leaf_middle(a), up = instance_axis(a->quat, v3(0, 1, 0));
            fvec3 along = instance_axis(a->quat, v3(0, 0, 1));
            i32 shrub = shrub_at(mid);
            if (shrub < 0 || !on_slab(mid, 0.5f))
                continue;
            const garden_shrub_t *sh = &GARDEN_SHRUBS[shrub];
            f32 rel = (mid.y - garden_height(sh->x, sh->z)) / sh->height, outer = 0.92f * (0.4f + 0.6f * rel);
            if (a->sky < outer)
                continue;
            if (rel > 0.3f && rel < 0.6f && up.y > 0.8f && out->roost_count < LIFE_MAX_ROOSTS &&
                perch_apart(out->roosts, out->roost_count, mid, 0.3f))
                out->roosts[out->roost_count++] = (life_perch_t){ mid, up, along, plant_host(a, set) };
        }
    }
    /* The tree's wood below 2.4 m, as capsules; and the bark a firefly
       rests on by day. This stretch of trunk is below the forks, so its
       geometry needs only the trunk's nodes. Use the renderer's builder. */
    size_t mark = scratch->used;
    tree_t trunk = *tree;
    trunk.branch_count = 1;
    trunk.node_count = tree->branches[0].node_count;
    tree_wood_mesh_t wood;
    tree_wood_mesh_build(&trunk, &wood, scratch);
    for (u32 b = 0; b < tree->branch_count; b++) {
        const tree_branch_t *br = &tree->branches[b];
        for (u32 n = 0; n + 1 < br->node_count; n++) {
            const tree_node_t *p = &tree->nodes[br->first_node + n], *q = &tree->nodes[br->first_node + n + 1];
            if (fminf(p->pos[1], q->pos[1]) > 2.4f || p->radius < 0.012f || out->wood_count >= LIFE_MAX_WOOD)
                continue;
            out->wood[out->wood_count++] =
                (life_wood_t){ v3(p->pos[0], p->pos[1], p->pos[2]), v3(q->pos[0], q->pos[1], q->pos[2]),
                               fmaxf(p->radius, q->radius) * 1.15f };
        }
        if (br->level != 0)
            continue;
        const tree_node_t *nodes = &tree->nodes[br->first_node];
        for (u32 n = 0; n < br->node_count && out->rest_count < LIFE_MAX_RESTS; n++) {
            const tree_node_t *p = &nodes[n];
            if (p->pos[1] < 0.7f || p->pos[1] > 1.3f)
                continue;
            for (u32 k = 0; k < 3 && out->rest_count < LIFE_MAX_RESTS; k++) {
                f32 a = 2.1f * (f32)out->rest_count + 0.7f * (f32)k;
                fvec3 radial = v3(cosf(a), 0.0f, sinf(a));
                out->rests[out->rest_count++] = bark_contact(&wood, node_at(p), radial);
            }
        }
    }
    if (scratch->used > peak)
        peak = scratch->used;
    scratch->used = mark;
    /* The nest: a hole at the foot of the boulder by the bench, on its side
       towards the path's start where the grass is short. */
    const garden_boulder_t *rock = &GARDEN_BOULDERS[1];
    f32 best = -1.0e9f;
    for (u32 k = 0; k < 36; k++) {
        f32 a = 2.0f * PI_F32 * (f32)k / 36.0f;
        fvec3 dir = v3(cosf(a), 0.0f, sinf(a));
        f32 r = 0.05f;
        fvec3 p = v3(rock->x + dir.x * r, 0.0f, rock->z + dir.z * r);
        while (r < 1.5f && boulder_distance(v3(p.x, garden_height(p.x, p.z) + 0.01f, p.z), rock) < 0.03f) {
            r += 0.01f;
            p = v3(rock->x + dir.x * r, 0.0f, rock->z + dir.z * r);
        }
        garden_cover_t cover = garden_cover(p.x, p.z);
        fvec3 to_view = fvec3_normalize(v3(-0.8f - p.x, 0.0f, 4.0f - p.z)); /* the walker's start */
        f32 score = fvec3_dot(dir, to_view) - 2.0f * cover.grass - 4.0f * cover.gravel;
        if (score > best) {
            best          = score;
            out->nest     = v3(p.x, garden_height(p.x, p.z), p.z);
            out->nest_out = dir;
        }
    }
    return peak;
}

/* ---- the animals ------------------------------------------------------------------------- */

enum { BEE_IN, BEE_OUT, BEE_GO, BEE_WORK, BEE_HOME, BEE_ENTER };
enum { FLY_WANDER, FLY_GO, FLY_SIT, FLY_HANG };
enum { FF_REST, FF_FLY, FF_RETURN, FF_PERCH, FF_LAND };
enum { WHY_NECTAR, WHY_BASK, WHY_SETTLE, WHY_ROOST };

struct life_animal {
    fvec3 pos, vel;
    fvec3 fwd, up;          /* the body's frame */
    u32   state, why;
    f32   t, dwell;         /* in this state; how long to stay */
    i32   site;             /* flower, perch, roost or rest; -1 */
    fvec3 at, approach;     /* landing point and the way to come in (unit, away from it) */
    fvec3 land_up, land_fwd;
    fvec3 via;              /* a detour on the way, if `detour` */
    bool  detour, guided;   /* guided flight stays on a checked route */
    u8    escape_turn;
    fvec3 wobble, wobble_to;
    f32   wobble_t;
    f32   dark_t, dim_t, bright_t; /* time the light has stayed past the kind's levels */
    f32   lag, notice;
    f32   wings, phase;     /* pose; a butterfly's beat phase */
    f32   glide_t;          /* a butterfly's glide left */
    f32   flash_t, next_flash;
    f32   seed;
    u32   home;             /* rest or roost index */
    u32   region;           /* a firefly's: 0 the trunk, 1 + k shrub k, 99 the lawn */
    u32   rest_attempt;     /* changes the bearing of a blocked firefly return */
    fvec3 entry;            /* clear end of the landing corridor */
    fvec3 exit;
    bool  local;           /* on the site side of exit */
    bool  approaching;     /* between entry and touchdown */
    f32   free_m;          /* lower bound on clearance at pos, or 0 to resample */
    life_host_t on;         /* what `at` lies on */
    /* The pose's host (life_pose_t): `carry`, at `carry_at`, by `perched`.
       Landing on it, perched rises from carry_w (at carry_d from it) to 1
       on arrival; leaving, it falls from carry_w to 0 over CARRY_M from
       carry_from. It changes host only at 0. */
    life_host_t carry;
    fvec3 carry_at, carry_from;
    f32   carry_w, carry_d, perched;
    u32   carrying;         /* CARRY_NONE, CARRY_LANDING, CARRY_LEAVING */
};

enum { CARRY_NONE, CARRY_LANDING, CARRY_LEAVING };

static fvec3 frame_fwd(fvec3 heading, f32 pitch) {
    return fvec3_add(fvec3_scale(heading, cosf(pitch)), v3(0, sinf(pitch), 0));
}

/* Sets a landing at point `at` on `host` (NULL: on what does not move)
   with its surface's `up`, facing `fwd`. */
static void land_on(life_animal_t *a, fvec3 at, const life_host_t *host, fvec3 up, fvec3 fwd, fvec3 approach) {
    a->at       = at;
    a->on       = host ? *host : (life_host_t){ .kind = LIFE_HOST_NONE };
    a->land_up  = up;
    a->land_fwd = fvec3_normalize(fvec3_sub(fwd, fvec3_scale(up, fvec3_dot(fwd, up))));
    a->approach = approach;
    a->detour   = false;
    a->approaching = false;
    a->free_m = 0.0f;
}

/* Plan an open flight to the clear end of a site's corridor. */
static void plan_to(const life_sites_t *s, life_animal_t *a, u32 kind, fvec3 to) {
    a->detour = a->guided = false;
    a->escape_turn = 0;
    fvec3 from = a->local ? a->exit : a->pos;
    if (clear_line(s, from, to))
        return;
    fvec3 mid = fvec3_lerp(from, to, 0.5f), side = fvec3_perpendicular(fvec3_normalize(fvec3_sub(to, from)));
    side = fvec3_normalize(flat(side));
    const fvec3 tries[6] = { v3(0, 0.35f, 0), v3(0, 0.7f, 0), fvec3_scale(side, 0.6f), fvec3_scale(side, -0.6f),
                             fvec3_add(v3(0, 0.5f, 0), fvec3_scale(side, 0.8f)), fvec3_add(v3(0, 0.5f, 0), fvec3_scale(side, -0.8f)) };
    for (u32 i = 0; i < 6; i++) {
        fvec3 via = fvec3_add(mid, tries[i]);
        f32 ceiling = kind == LIFE_FIREFLY ? FF_CEILING_M : kind == LIFE_BEE ? BEE_CEILING_M : FLY_CEILING_M;
        via.y = fminf(via.y, ceiling - 0.05f);
        if (on_slab(via, SLAB_INSET_M) && clearance(s, via) > 0.1f &&
            clear_line(s, from, via) && clear_line(s, via, to)) {
            a->via    = via;
            a->detour = true;
            return;
        }
    }
    a->guided = true;
}

/* From a real site, find a local corridor leading out of its clearance.
   Each trial must lead continuously away from the solid envelope until it
   is clear. Open-flight routing begins and ends at that clear point. */
static fvec3 site_entry(const life_sites_t *s, fvec3 at, fvec3 preferred, f32 minimum, f32 ceiling) {
    const f32 start = clearance(s, at);
    fvec3 best = at;
    f32 best_reach = 1.2f;
    for (u32 k = 0; k < 26; k++) {
        fvec3 dir = k == 0 ? preferred : v3(0, 1, 0);
        if (k >= 2) {
            f32 angle = (f32)((k - 2) % 8) * (PI_F32 / 4.0f);
            dir = fvec3_normalize(v3(cosf(angle), 0.5f * (f32)((k - 2) / 8) - 0.5f, sinf(angle)));
        }
        f32 previous = start;
        for (f32 reach = 0.02f; reach < best_reach; reach += 0.02f) {
            f32 distance = reach < minimum && reach + 0.02f > minimum ? minimum : reach;
            fvec3 p = fvec3_add(at, fvec3_scale(dir, distance));
            if (!on_slab(p, SLAB_INSET_M) || p.y > ceiling)
                break;
            f32 c = clearance(s, p);
            if (c < fminf(previous, 0.025f) - 0.001f)
                break;
            if (distance >= minimum && c >= 0.13f) {
                /* Use the natural facing where it clears quickly. From
                   deep among the leaves, prefer a shorter way out. */
                if (distance <= minimum + 0.16f)
                    return p;
                best_reach = distance;
                best = p;
                break;
            }
            previous = c;
        }
    }
    return best;
}

static void plan(life_t *l, life_animal_t *a, u32 kind) {
    f32 reach = kind == LIFE_BEE ? 0.07f : 0.06f;
    f32 ceiling = kind == LIFE_BEE ? BEE_CEILING_M : FLY_CEILING_M;
    a->entry = site_entry(&l->sites, a->at, a->approach, reach, ceiling);
    plan_to(&l->sites, a, kind, a->entry);
}

static bool near_eye(fvec3 p, fvec3 eye, f32 r) {
    return fvec3_length(fvec3_sub(p, eye)) < r;
}

/* A flower for a bee or a butterfly near `from`, not taken by another
   animal, not by the eye; `kind_pref` the kind it was just on (-1 none),
   which it keeps to most of the time (flower constancy). */
static i32 choose_flower(life_t *l, u32 self, fvec3 from, i32 kind_pref, fvec3 eye) {
    const life_sites_t *s = &l->sites;
    f32 total = 0.0f;
    f32 w[LIFE_MAX_FLOWERS];
    for (u32 i = 0; i < s->flower_count; i++) {
        w[i] = 0.0f;
        const life_flower_t *f = &s->flowers[i];
        if (near_eye(f->pos, eye, EYE_CLEAR_M + 0.2f) ||
            (life_kind(self) == LIFE_BUTTERFLY && f->pos.y + FLY_STAND_M * f->face.y > FLY_CEILING_M))
            continue;
        bool taken = false;
        for (u32 j = 0; j < LIFE_COUNT; j++)
            taken |= j != self && l->animals[j].site == (i32)i && life_kind(j) != LIFE_FIREFLY &&
                     (l->animals[j].state == BEE_GO || l->animals[j].state == BEE_WORK ||
                      life_kind(j) == LIFE_BUTTERFLY);
        if (taken)
            continue;
        f32 d = fvec3_length(fvec3_sub(f->pos, from));
        if (d < 0.05f)
            continue;
        w[i] = 1.0f / (0.3f + d * d) * (kind_pref < 0 || (i32)f->kind == kind_pref ? 1.0f : 0.25f);
        total += w[i];
    }
    if (total <= 0.0f)
        return -1;
    f32 r = rng_unit(&l->rng) * total;
    for (u32 i = 0; i < s->flower_count; i++) {
        r -= w[i];
        if (r <= 0.0f && w[i] > 0.0f)
            return (i32)i;
    }
    return -1;
}

static void land_on_flower(life_animal_t *a, const life_flower_t *f, f32 stand, u32 *rng) {
    fvec3 fwd = fvec3_perpendicular(f->face);
    f32 spin = rng_range(rng, 0.0f, 2.0f * PI_F32);
    fwd = fvec3_add(fvec3_scale(fwd, cosf(spin)), fvec3_scale(fvec3_cross(f->face, fwd), sinf(spin)));
    /* Come in along its face, from a little above where it faces sideways. */
    fvec3 approach = fvec3_normalize(fvec3_add(f->face, v3(0, 0.3f, 0)));
    land_on(a, fvec3_add(f->pos, fvec3_scale(f->face, stand)), &f->host, f->face, fwd, approach);
}

/* ---- flight ------------------------------------------------------------------------ */

typedef struct {
    f32 accel, ceiling, wobble, wobble_hz;
} flight_t;

static const flight_t FLIGHT[3] = {
    [LIFE_BEE]       = { BEE_ACCEL_M_S2, BEE_CEILING_M, 0.30f, 4.0f },
    [LIFE_BUTTERFLY] = { FLY_ACCEL_M_S2, FLY_CEILING_M, 0.75f, 5.0f },
    [LIFE_FIREFLY]   = { FF_ACCEL_M_S2, FF_CEILING_M, 0.12f, 0.8f },
};

/* Redirect the step along a contact plane. A head-on hit has no preferred
   tangent, so use the route direction or either tangent to the surface. */
static fvec3 slide_step(fvec3 step, fvec3 normal, fvec3 goal) {
    fvec3 tangent = fvec3_sub(step, fvec3_scale(normal, fvec3_dot(step, normal)));
    if (fvec3_dot(tangent, tangent) < 1e-5f * fvec3_dot(step, step))
        tangent = fvec3_sub(goal, fvec3_scale(normal, fvec3_dot(goal, normal)));
    if (fvec3_dot(tangent, tangent) < 1e-12f)
        tangent = fvec3_perpendicular(normal);
    return fvec3_scale(fvec3_normalize(tangent), fvec3_length(step));
}

/* One substep of flight towards `goal`, braking to arrive, with the kind's
   wandering, kept clear of the garden, the slab's edge, its ceiling and
   the eye. */
static bool fly_step(life_t *l, life_animal_t *a, u32 kind, fvec3 goal, f32 speed, f32 h, fvec3 eye) {
    const flight_t *f = &FLIGHT[kind];
    a->wobble_t -= h;
    if (a->wobble_t <= 0.0f) {
        a->wobble_to = v3(rng_range(&l->rng, -1, 1), rng_range(&l->rng, -0.4f, 0.4f), rng_range(&l->rng, -1, 1));
        a->wobble_to = fvec3_scale(a->wobble_to, f->wobble * speed);
        a->wobble_t  = rng_range(&l->rng, 0.5f, 1.5f) / f->wobble_hz;
    }
    a->wobble = fvec3_lerp(a->wobble, a->wobble_to, fminf(1.0f, h * f->wobble_hz * 2.0f));
    fvec3 d = fvec3_sub(goal, a->pos);
    f32 dist = fvec3_length(d);
    f32 v = fminf(speed, sqrtf(2.0f * 0.6f * f->accel * dist));
    fvec3 want = dist > 1.0e-5f ? fvec3_scale(d, v / dist) : v3(0, 0, 0);
    want = fvec3_add(want, fvec3_scale(a->wobble, fminf(1.0f, dist / 0.15f)));
    /* Keep off things: steer away inside a few centimetres of them. */
    f32 c = a->free_m > 0.10f ? a->free_m : clearance(&l->sites, a->pos);
    if (c < 0.10f)
        want = fvec3_add(want, fvec3_scale(clearance_gradient(&l->sites, a->pos), (0.10f - c) * 8.0f));
    fvec3 e = fvec3_sub(a->pos, eye);
    f32 de = fvec3_length(e);
    if (de < EYE_CLEAR_M + 0.2f && de > 1.0e-4f)
        want = fvec3_add(want, fvec3_scale(e, (EYE_CLEAR_M + 0.2f - de) * 6.0f / de));
    /* Leave room for the weave and avoidance within the flight speed budget. */
    f32 limit = 1.65f * speed, wanted = fvec3_length(want);
    if (wanted > limit)
        want = fvec3_scale(want, limit / wanted);
    fvec3 dv = fvec3_sub(want, a->vel);
    f32 m = fvec3_length(dv), most = f->accel * h;
    if (m > most)
        dv = fvec3_scale(dv, most / m);
    a->vel = fvec3_add(a->vel, dv);
    fvec3 next    = fvec3_add(a->pos, fvec3_scale(a->vel, h));
    fvec3 step    = fvec3_sub(next, a->pos);
    bool  clipped = false;
    if (de > 1e-5f && near_eye(next, eye, EYE_CLEAR_M)) {
        fvec3 normal = fvec3_scale(e, 1 / de);
        if (fvec3_dot(step, normal) < 0) {
            step    = slide_step(step, normal, d);
            clipped = true;
        }
        if (de < EYE_CLEAR_M) {
            step       = fvec3_add(step, fvec3_scale(normal, fminf(2 * h, EYE_CLEAR_M - de)));
            f32 length = fvec3_length(step);
            if (length > limit * h)
                step = fvec3_scale(step, limit * h / length);
            clipped = true;
        }
        next = fvec3_add(a->pos, step);
    }
    f32  edge     = WORLD_SLAB_HALF_SIZE_M - SLAB_INSET_M;
    bool boundary = !on_slab(next, SLAB_INSET_M) || next.y > f->ceiling;
    if (boundary) {
        /* Project onto all contacted planes together. At a corner a
           head-on step can have no tangent left, so head back inside. */
        fvec3 tangent = step, inward = { 0 };
        if (fabsf(next.x) > edge) {
            tangent.x = 0;
            inward.x  = -copysignf(1, next.x);
        }
        if (fabsf(next.z) > edge) {
            tangent.z = 0;
            inward.z  = -copysignf(1, next.z);
        }
        if (next.y > f->ceiling) {
            tangent.y = 0;
            inward.y  = -1;
        }
        if (fvec3_length(tangent) < 1e-6f)
            tangent = inward;
        step    = fvec3_scale(fvec3_normalize(tangent), fvec3_length(step));
        next    = fvec3_add(a->pos, step);
        clipped = true;
    }
    a->free_m = fminf(c, a->pos.y - GROUND_TOP_M) - fvec3_length(step);
    if (h > 0 && a->free_m < .01f && clearance(&l->sites, next) < .01f) {
        fvec3 normal   = clearance_gradient(&l->sites, a->pos);
        f32   distance = fvec3_length(step);
        step           = slide_step(step, normal, d);
        next           = fvec3_add(a->pos, step);
        if (clearance(&l->sites, next) < fminf(c, .01f))
            next = fvec3_add(
                a->pos, fvec3_scale(fvec3_normalize(fvec3_add(step, fvec3_scale(normal, distance))),
                                    distance));
        clipped   = true;
        a->free_m = 0;
    }
    next.x = f32_clamp(next.x, -edge, edge);
    next.z = f32_clamp(next.z, -edge, edge);
    next.y = fminf(next.y, f->ceiling);
    if (clipped && h > 0)
        a->vel = fvec3_scale(fvec3_sub(next, a->pos), 1 / h);
    bool moving = fvec3_length(fvec3_sub(next, a->pos)) >= 0.01f * h;
    a->pos      = next;
    return dist < 0.03f || (moving && !boundary);
}

/* Follow the incoming heading around a corner. The radius shrinks as
   the animal brakes, so even a turn back down the entry corridor fits. */
static bool turn_step(life_animal_t *a, fvec3 goal, f32 speed, f32 *h) {
    fvec3 d = fvec3_sub(goal, a->pos), from = fvec3_normalize(a->vel), dir = fvec3_normalize(d);
    fvec3 axis = fvec3_cross(from, dir);
    f32   sine = fvec3_length(axis), dist = fvec3_length(d), angle = 12 * *h;
    if (dist < .0001f || atan2f(sine, fvec3_dot(from, dir)) <= angle + .004f)
        return false;
    axis      = sine > 1e-5f ? fvec3_scale(axis, 1 / sine) : fvec3_perpendicular(from);
    a->vel    = fvec3_scale(fvec3_rotate(from, axis, angle), fminf(speed, 5 * dist));
    a->pos    = fvec3_add(a->pos, fvec3_scale(a->vel, *h));
    a->free_m = 0;
    *h        = 0;
    return true;
}

/* A straight, bounded move along a site's local corridor. */
static bool move_to(life_animal_t *a, fvec3 goal, f32 speed, f32 *h) {
    a->free_m = 0.0f;
    fvec3 d = fvec3_sub(goal, a->pos);
    f32 dist = fvec3_length(d);
    if (dist > 0)
        a->vel = fvec3_scale(d, speed / dist);
    if (dist <= speed * *h) {
        a->pos = goal;
        if (speed > 0)
            *h -= dist / speed;
        return true;
    }
    a->pos = fvec3_add(a->pos, fvec3_scale(a->vel, *h));
    *h = 0;
    return false;
}

static bool settle_in(life_animal_t *a, f32 speed, f32 h) {
    bool there = move_to(a, a->at, speed, &h);
    a->vel = v3(0, 0, 0);
    return there;
}

static bool route_line(const life_sites_t *s, fvec3 from, fvec3 to, fvec3 eye) {
    return segment_distance(eye, from, to) >= EYE_CLEAR_M && clear_line(s, from, to);
}

/* A blocked low flight can need two or more turns. Find the next leg by
   searching backwards from the destination through clear points. The
   elevated points go over low obstacles and around anything tall. */
static fvec3 route_next(const life_sites_t *s, fvec3 from, fvec3 to, f32 ceiling, fvec3 eye) {
    enum { SIDE = 5, COUNT = 1 + SIDE * SIDE };
    if (route_line(s, from, to, eye))
        return to;
    fvec3 high_from = v3(from.x, ceiling - 0.025f, from.z), high_to = v3(to.x, high_from.y, to.z);
    bool lift_from = clearance(s, high_from) >= 0.04f && route_line(s, from, high_from, eye);
    bool lift_to = clearance(s, high_to) >= 0.04f && route_line(s, high_to, to, eye);
    if (lift_to && route_line(s, from, high_to, eye))
        return high_to;
    if (lift_from && (route_line(s, high_from, to, eye) ||
                      (lift_to && route_line(s, high_from, high_to, eye))))
        return high_from;

    fvec3 points[COUNT] = { to };
    u8 queue[COUNT] = { 0 };
    bool seen[COUNT] = { true };
    u32 count = 1, tail = 1;
    for (u32 i = 0; i < SIDE; i++)
        for (u32 j = 0; j < SIDE; j++) {
            fvec3 p = v3(2.0f * (f32)i - 4.0f, ceiling - 0.025f, 2.0f * (f32)j - 4.0f);
            if (clearance(s, p) >= 0.04f && !near_eye(p, eye, EYE_CLEAR_M))
                points[count++] = p;
        }
    for (u32 head = 0; head < tail;) {
        u32 begin = head, end = tail;
        fvec3 best = from;
        f32 distance = INFINITY;
        /* Of equally many turns, prefer the shortest new leg. */
        for (; head < end; head++) {
            fvec3 p = points[queue[head]];
            f32 d = fvec3_length(fvec3_sub(p, from));
            if (d < distance && d > 1.0e-4f && route_line(s, from, p, eye)) {
                distance = d;
                best = p;
            }
        }
        if (isfinite(distance))
            return best;
        for (u32 q = begin; q < end; q++) {
            fvec3 p = points[queue[q]];
            for (u32 i = 1; i < count; i++) {
                if (!seen[i] && route_line(s, p, points[i], eye)) {
                    seen[i] = true;
                    queue[tail++] = (u8)i;
                }
            }
        }
    }
    return from;
}

static void guided_step(life_t *l, life_animal_t *a, u32 kind, fvec3 to, f32 speed, f32 v, f32 *h, fvec3 eye) {
    const life_sites_t *s = &l->sites;
    const flight_t *f = &FLIGHT[kind];
    if (!a->detour && fvec3_length(fvec3_sub(a->pos, to)) == 0) {
        *h = 0;
        return;
    }
    if (a->detour && segment_distance(eye, a->pos, a->via) < EYE_CLEAR_M)
        a->detour = false; /* the walker crossed the route */
    if (!a->detour && clearance(s, a->pos) < 0.04f) {
        a->exit = site_entry(s, a->pos, clearance_gradient(s, a->pos), 0.0f, f->ceiling);
        if (fvec3_length(fvec3_sub(a->exit, a->pos)) > 0.0f) {
            a->local = true;
            return;
        }
    }
    if (!a->detour)
        a->via = route_next(s, a->pos, to, f->ceiling, eye);
    if (fvec3_length(fvec3_sub(a->via, a->pos)) == 0) {
        /* A route can be closed by the walker. Try a different way out on
           each attempt, then plan from the new point instead of retrying
           the same obstructed line to the destination. */
        f32   angle = (f32)(a->escape_turn++ % 8) * (PI_F32 / 4.0f);
        fvec3 away  = v3(cosf(angle), 0.5f, sinf(angle));
        fvec3 goal  = fvec3_add(a->pos, fvec3_scale(away, 0.5f));
        if (kind != LIFE_FIREFLY && near_eye(to, eye, EYE_CLEAR_M)) {
            fvec3 radial = fvec3_normalize(flat(fvec3_sub(a->pos, eye)));
            goal         = fvec3_add(eye, fvec3_add(fvec3_scale(radial, .75f),
                                                    v3(-.35f * radial.z, 0, .35f * radial.x)));
            goal.y       = f32_clamp(a->pos.y, .15f, f->ceiling - .1f);
        }
        fly_step(l, a, kind, goal, speed, *h, eye);
        *h = 0;
        return;
    }
    if (kind != LIFE_FIREFLY) {
        fvec3 d    = fvec3_sub(a->via, a->pos);
        f32   dist = fvec3_length(d);
        v          = fminf(v, sqrtf(.22f * .22f + 2 * f->accel * dist));
        if (clearance(s, a->pos) > .045f && turn_step(a, a->via, v, h))
            return;
    }
    a->detour = !move_to(a, a->via, v, h);
}

static bool cruise(life_t *l, life_animal_t *a, u32 kind, fvec3 to, f32 speed, f32 dt, fvec3 eye, bool landing) {
    if (!a->guided && a->detour && !a->local && fvec3_length(fvec3_sub(a->via, a->pos)) < 0.12f)
        a->detour = false;
    u32 n = 1 + (u32)(dt / SUBSTEP_S);
    n = n > MAX_SUBSTEPS ? MAX_SUBSTEPS : n;
    for (u32 k = 0; k < n; k++) {
        f32 h = dt / (f32)n;
        for (;;) {
            if (landing && !a->local && (!a->detour || (a->guided && fvec3_length(fvec3_sub(a->via, to)) == 0)) &&
                fvec3_length(fvec3_sub(to, a->pos)) <= (a->guided ? .004f : .03f)) {
                a->detour = false;
                a->exit = to;
                a->local = a->approaching = true;
            }
            if (h <= 0) break;
            f32 accel = FLIGHT[kind].accel;
            f32 v = fminf(speed, fvec3_length(a->vel) + accel * h);
            if (landing && a->approaching) {
                /* Brake along the corridor to zero speed at contact. */
                f32 dist = fvec3_length(fvec3_sub(a->at, a->pos));
                v = fminf(v, sqrtf(2 * accel * dist));
                if (turn_step(a, a->at, fminf(v, .22f), &h)) continue;
                if (move_to(a, a->at, v, &h)) {
                    a->vel = v3(0, 0, 0);
                    return true;
                }
            } else if (a->local) {
                if (move_to(a, a->exit, v, &h))
                    a->local = false;
            } else if (a->guided) {
                guided_step(l, a, kind, to, speed, v, &h, eye);
            } else {
                if (!fly_step(l, a, kind, a->detour ? a->via : to, speed, h, eye) ||
                    (!a->detour && fvec3_length(fvec3_sub(to, a->pos)) < 0.15f &&
                     clearance(&l->sites, to) >= 0.10f)) {
                    a->guided = true;
                    a->detour = false;
                }
                h = 0;
            }
        }
    }
    return false;
}

/* The body's frame in flight: heading along its velocity (or towards
   `look` while hovering), the head up by `pitch`, banked into turns. */
static void flight_frame(life_animal_t *a, fvec3 look, f32 pitch_slow, f32 pitch_fast, f32 dt) {
    fvec3 hv = flat(a->vel);
    f32 speed = fvec3_length(hv);
    fvec3 heading = speed > 0.12f ? fvec3_scale(hv, 1.0f / speed) : fvec3_normalize(flat(fvec3_sub(look, a->pos)));
    if (fvec3_length(flat(fvec3_sub(look, a->pos))) < 1.0e-4f && speed <= 0.12f)
        heading = fvec3_normalize(flat(a->fwd));
    f32 pitch = pitch_slow + (pitch_fast - pitch_slow) * f32_clamp(speed / 1.5f, 0.0f, 1.0f);
    fvec3 fwd = frame_fwd(heading, pitch);
    fvec3 up = fvec3_normalize(fvec3_sub(v3(0, 1, 0), fvec3_scale(fwd, fwd.y)));
    f32 k = 1.0f - expf(-dt * 10.0f);
    a->fwd = fvec3_normalize(fvec3_lerp(a->fwd, fwd, k));
    a->up  = fvec3_normalize(fvec3_lerp(a->up, up, k));
}

static void perched_frame(life_animal_t *a, f32 dt, f32 rate) {
    f32 k = 1.0f - expf(-dt * rate);
    a->fwd = fvec3_normalize(fvec3_lerp(a->fwd, a->land_fwd, k));
    a->up  = fvec3_normalize(fvec3_lerp(a->up, a->land_up, k));
}

/* ---- bees ----------------------------------------------------------------------------- */

static fvec3 nest_lip(const life_sites_t *s) {
    /* At 12 mm along +z the modelled rim slopes from its 3 mm ring to
       the 1.2 mm ring, both narrowed by the local wobble of the mesh. */
    return fvec3_add(s->nest, fvec3_add(fvec3_scale(s->nest_out, 0.012f), v3(0, 0.00286f + BEE_STAND_M, 0)));
}
static fvec3 nest_inside(const life_sites_t *s) {
    return fvec3_sub(s->nest, v3(0, 0.03f, 0));
}

static void bee_to_flower(life_t *l, u32 i, life_animal_t *a, fvec3 eye) {
    i32 prev = a->site >= 0 ? (i32)l->sites.flowers[a->site].kind : -1;
    i32 f = choose_flower(l, i, a->pos, prev, eye);
    a->site = f;
    if (f < 0) { /* Search the air above the occupied flowers. */
        fvec3 at = l->sites.flowers[rng_next(&l->rng) % l->sites.flower_count].pos;
        f32 edge = WORLD_SLAB_HALF_SIZE_M - SLAB_INSET_M;
        at.x = f32_clamp(at.x + rng_range(&l->rng, -.5f, .5f), -edge, edge);
        at.z = f32_clamp(at.z + rng_range(&l->rng, -.5f, .5f), -edge, edge);
        at.y = fminf(at.y + .25f, BEE_CEILING_M);
        land_on(a, at, NULL, v3(0, 1, 0), a->fwd, v3(0, 1, 0));
    } else {
        land_on_flower(a, &l->sites.flowers[f], BEE_STAND_M, &l->rng);
    }
    a->state = BEE_GO;
    a->t     = 0.0f;
    plan(l, a, LIFE_BEE);
}

static void bee_home(life_t *l, life_animal_t *a) {
    const life_sites_t *s = &l->sites;
    a->site  = -1;
    a->state = BEE_HOME;
    a->t     = 0.0f;
    land_on(a, nest_lip(s), NULL, v3(0, 1, 0), fvec3_scale(s->nest_out, -1.0f),
            fvec3_normalize(fvec3_add(v3(0, 1, 0), fvec3_scale(s->nest_out, 0.8f))));
    plan(l, a, LIFE_BEE);
}

static void bee_step(life_t *l, u32 i, f32 lux, fvec3 eye, f32 dt) {
    life_animal_t *a = &l->animals[i];
    const life_sites_t *s = &l->sites;
    static const f32 work[2] = BEE_WORK_S, lag[2] = BEE_LAG_S, notice[2] = BEE_NOTICE_S;
    a->dark_t   = lux < LIFE_BEE_HOME_LUX ? a->dark_t + dt : 0.0f;
    a->bright_t = lux > LIFE_BEE_OUT_LUX ? a->bright_t + dt : 0.0f;
    bool go_home = a->dark_t > a->notice;
    a->t += dt;
    switch (a->state) {
    case BEE_IN:
        a->pos = nest_inside(s);
        if (a->bright_t > a->lag) {
            a->state = BEE_OUT;
            a->t     = 0.0f;
            a->fwd   = s->nest_out;
            a->up    = v3(0, 1, 0);
        }
        break;
    case BEE_OUT: {
        /* Up out of the hole in a second, a moment on the lip, then off. */
        f32 u = fminf(a->t / 1.0f, 1.0f);
        a->pos = fvec3_lerp(nest_inside(s), nest_lip(s), u * u * (3.0f - 2.0f * u));
        a->fwd = fvec3_normalize(fvec3_lerp(v3(0, 1, 0), s->nest_out, u));
        a->up  = fvec3_normalize(fvec3_lerp(fvec3_scale(s->nest_out, -1.0f), v3(0, 1, 0), u));
        a->wings = 0.0f;
        if (go_home) {
            a->state = BEE_ENTER;
            a->t     = 0.0f;
        } else if (a->t > 1.6f) {
            a->notice = pick(&l->rng, notice);
            a->exit = site_entry(s, a->pos, v3(0, 1, 0), 0.0f, BEE_CEILING_M);
            a->local = true;
            bee_to_flower(l, i, a, eye);
            a->vel = v3(0, 0.3f, 0);
        }
        break;
    }
    case BEE_GO:
    case BEE_HOME: {
        if (a->state == BEE_GO && go_home)
            bee_home(l, a);
        if (a->state == BEE_GO) {
            bool retry = a->site < 0 && (a->t > 1 || fvec3_length(fvec3_sub(a->pos, a->entry)) < .15f);
            if (retry || (a->site >= 0 && near_eye(a->at, eye, EYE_CLEAR_M + .1f)))
                bee_to_flower(l, i, a, eye);
        }
        bool home = a->state == BEE_HOME;
        bool there = cruise(l, a, LIFE_BEE, a->entry, home ? BEE_HOME_M_S : BEE_CRUISE_M_S, dt, eye,
                            home || a->site >= 0);
        flight_frame(a, a->at, 0.70f, 0.30f, dt);
        a->wings = fminf(a->wings + dt * 8.0f, 1.0f);
        if (there) {
            a->state = a->state == BEE_HOME ? BEE_ENTER : BEE_WORK;
            a->t     = 0.0f;
            a->dwell = pick(&l->rng, work);
        } else if (!a->approaching && a->t > 25.0f) {
            if (a->state == BEE_HOME)
                bee_home(l, a);
            else
                bee_to_flower(l, i, a, eye);
        }
        break;
    }
    case BEE_WORK: {
        /* Working the flower: turning on it, a little shuffle. */
        a->wings = 0.0f;
        f32 turn = 0.6f * sinf(1.3f * l->time + 7.0f * a->seed);
        fvec3 side = fvec3_cross(a->land_up, a->land_fwd);
        a->land_fwd = fvec3_normalize(fvec3_add(a->land_fwd, fvec3_scale(side, turn * dt)));
        perched_frame(a, dt, 12.0f);
        if (go_home || a->t > a->dwell || near_eye(a->pos, eye, EYE_FLUSH_M)) {
            a->vel = fvec3_scale(a->land_up, 0.25f);
            if (go_home)
                bee_home(l, a);
            else
                bee_to_flower(l, i, a, eye);
        }
        break;
    }
    case BEE_ENTER: {
        a->wings = 0.0f;
        fvec3 lip = nest_lip(s);
        if (a->t < 0.4f) { /* down onto the lip */
            a->pos = fvec3_lerp(a->pos, lip, fminf(1.0f, dt * 10.0f));
        } else {
            f32 u = fminf((a->t - 0.4f) / 1.0f, 1.0f);
            a->pos = fvec3_lerp(lip, nest_inside(s), u * u);
            a->fwd = fvec3_normalize(fvec3_lerp(fvec3_scale(s->nest_out, -1.0f), v3(0, -1, 0), u * 0.8f));
            a->up  = fvec3_normalize(fvec3_lerp(v3(0, 1, 0), fvec3_scale(s->nest_out, -1.0f), u * 0.8f));
            if (u >= 1.0f) {
                a->state    = BEE_IN;
                a->lag      = pick(&l->rng, lag);
                a->bright_t = 0.0f;
            }
        }
        break;
    }
    default: break;
    }
}

/* ---- butterflies ------------------------------------------------------------------------ */

static void fly_wander(life_t *l, life_animal_t *a, fvec3 eye) {
    const life_sites_t *s = &l->sites;
    for (u32 k = 0; k < 12; k++) {
        /* Low over the lawn and round the shrubs and flowers. */
        const life_flower_t *f = &s->flowers[rng_next(&l->rng) % s->flower_count];
        fvec3 p = fvec3_add(f->pos, v3(rng_range(&l->rng, -1.2f, 1.2f), rng_range(&l->rng, 0.15f, 0.9f), rng_range(&l->rng, -1.2f, 1.2f)));
        p.y = fminf(p.y, FLY_CEILING_M - 0.2f);
        if (on_slab(p, SLAB_INSET_M + 0.2f) && clearance(s, p) > 0.2f && !near_eye(p, eye, EYE_CLEAR_M + 0.3f)) {
            land_on(a, p, NULL, v3(0, 1, 0), a->fwd, v3(0, 1, 0));
            a->state = FLY_WANDER;
            a->t     = 0.0f;
            a->site  = -1;
            a->why   = WHY_NECTAR;
            plan_to(s, a, LIFE_BUTTERFLY, a->at);
            return;
        }
    }
}

/* To a flower (nectar), a sunny leaf (bask or settle), or its roost. */
static void fly_land(life_t *l, u32 i, life_animal_t *a, u32 why, fvec3 eye) {
    const life_sites_t *s = &l->sites;
    if (why == WHY_ROOST) {
        const life_perch_t *r = &s->roosts[a->home];
        /* Hanging under the leaf: its back down, along the leaf, in from
           below and outside. */
        fvec3 out = fvec3_normalize(flat(fvec3_sub(r->pos, shrub_centre(&GARDEN_SHRUBS[shrub_at(r->pos) >= 0 ? shrub_at(r->pos) : 0]))));
        land_on(a, fvec3_sub(r->pos, fvec3_scale(r->up, FLY_STAND_M - LEAF_FOLD_AT_FLY_TOES_M)), &r->host, fvec3_scale(r->up, -1.0f), r->along,
                fvec3_normalize(fvec3_add(out, v3(0, -0.3f, 0))));
        a->site = -1;
    } else if (why == WHY_NECTAR) {
        i32 f = choose_flower(l, i, a->pos, -1, eye);
        if (f < 0) {
            fly_wander(l, a, eye);
            return;
        }
        a->site = f;
        land_on_flower(a, &s->flowers[f], FLY_STAND_M, &l->rng);
    } else {
        /* The nearest free sunny leaf. */
        i32 best = -1;
        f32 best_d = 1.0e9f;
        for (u32 k = 0; k < s->perch_count; k++) {
            f32 d = fvec3_length(fvec3_sub(s->perches[k].pos, a->pos)) * (0.7f + 0.6f * rng_unit(&l->rng));
            if (d < best_d && !near_eye(s->perches[k].pos, eye, EYE_CLEAR_M + 0.2f)) {
                best_d = d;
                best   = (i32)k;
            }
        }
        if (best < 0) {
            fly_wander(l, a, eye);
            return;
        }
        const life_perch_t *p = &s->perches[best];
        land_on(a, fvec3_add(p->pos, fvec3_scale(p->up, FLY_STAND_M + LEAF_FOLD_AT_FLY_TOES_M)), &p->host, p->up, p->along,
                fvec3_normalize(fvec3_add(p->up, v3(0, 0.2f, 0))));
        a->site = -1;
    }
    a->why   = why;
    a->state = FLY_GO;
    a->t     = 0.0f;
    plan(l, a, LIFE_BUTTERFLY);
}

static void fly_step_animal(life_t *l, u32 i, f32 lux, fvec3 eye, f32 dt) {
    life_animal_t *a = &l->animals[i];
    static const f32 sit[2] = FLY_SIT_S, lag[2] = FLY_LAG_S, notice[2] = FLY_NOTICE_S;
    a->dim_t    = lux < LIFE_FLY_SETTLE_LUX ? a->dim_t + dt : 0.0f;
    a->dark_t   = lux < LIFE_FLY_ROOST_LUX ? a->dark_t + dt : 0.0f;
    a->bright_t = lux > LIFE_FLY_OUT_LUX ? a->bright_t + dt : 0.0f;
    bool roost = a->dark_t > a->notice, settle = a->dim_t > a->notice;
    a->t += dt;
    if (a->state != FLY_HANG && a->why != WHY_ROOST) {
        if (roost || (settle && (a->state == FLY_WANDER || a->why == WHY_NECTAR))) {
            if (a->state == FLY_SIT)
                a->vel = fvec3_scale(a->land_up, 0.3f);
            fly_land(l, i, a, roost ? WHY_ROOST : WHY_SETTLE, eye);
        } else if (settle && a->why == WHY_BASK) {
            a->why = WHY_SETTLE; /* already on the right leaf, or on the way to it */
        }
    }
    if (a->state == FLY_WANDER || a->state == FLY_GO) {
        /* Slower and steadier in the dark, to its roost. */
        f32 speed = a->why == WHY_ROOST ? 0.5f * FLY_CRUISE_M_S : FLY_CRUISE_M_S;
        bool going = a->state == FLY_GO;
        bool there = cruise(l, a, LIFE_BUTTERFLY, going ? a->entry : a->at, speed, dt, eye, going);
        flight_frame(a, a->at, 0.35f, 0.20f, dt);
        /* Flapping, with short glides on spread wings. */
        a->glide_t -= dt;
        if (a->glide_t < -rng_range(&l->rng, 0.0f, 40.0f) * dt)
            a->glide_t = rng_range(&l->rng, 0.12f, 0.35f);
        if (a->glide_t > 0.0f && a->why != WHY_ROOST) {
            a->wings += (FLY_GLIDE_RAD - a->wings) * fminf(1.0f, dt * 20.0f);
        } else {
            a->phase += 2.0f * PI_F32 * FLY_FLAP_HZ * dt;
            a->wings = 0.25f + 1.05f * cosf(a->phase);
        }
        if (a->state == FLY_WANDER) {
            if (fvec3_length(fvec3_sub(a->at, a->pos)) < 0.15f || a->t > 8.0f) {
                f32 r = rng_unit(&l->rng);
                if (r < 0.35f)
                    fly_land(l, i, a, WHY_NECTAR, eye);
                else if (r < 0.55f && lux > LIFE_FLY_SETTLE_LUX)
                    fly_land(l, i, a, WHY_BASK, eye);
                else
                    fly_wander(l, a, eye);
            }
        } else if (there) {
            a->state = FLY_SIT;
            a->t     = 0.0f;
            a->dwell = pick(&l->rng, sit);
        } else if (!a->approaching && a->t > 25.0f) {
            fly_land(l, i, a, a->why, eye);
        }
        return;
    }
    if (a->state == FLY_SIT) {
        perched_frame(a, dt, 10.0f);
        /* Wings: closed while it feeds, a V in the sun; a slow opening now
           and then; closed once settled. */
        f32 target = a->why == WHY_BASK ? FLY_BASK_RAD + 0.15f * sinf(0.5f * l->time + 9.0f * a->seed)
                     : a->why == WHY_NECTAR ? FLY_CLOSED_RAD - 0.6f * fmaxf(0.0f, sinf(0.4f * l->time + 5.0f * a->seed) - 0.6f) * 2.5f
                     : FLY_CLOSED_RAD;
        a->wings += (target - a->wings) * fminf(1.0f, dt * 6.0f);
        if (a->why == WHY_ROOST) {
            a->state = FLY_HANG;
            a->t     = 0.0f;
            a->lag   = pick(&l->rng, lag);
            return;
        }
        if (near_eye(a->pos, eye, EYE_FLUSH_M) || (!settle && a->t > a->dwell) ||
            (a->why == WHY_SETTLE && !settle && a->bright_t > a->lag)) {
            a->vel = fvec3_scale(a->land_up, 0.3f);
            fly_wander(l, a, eye);
        }
        return;
    }
    /* FLY_HANG: still, wings closed, until the light has been back long enough. */
    a->wings += (FLY_CLOSED_RAD - a->wings) * fminf(1.0f, dt * 6.0f);
    perched_frame(a, dt, 10.0f);
    if (a->bright_t > a->lag) {
        a->vel   = v3(0, -0.1f, 0);
        a->why   = WHY_NECTAR;
        a->notice = pick(&l->rng, notice);
        fly_wander(l, a, eye);
    }
}

/* ---- fireflies ---------------------------------------------------------------------------- */

static void ff_waypoint(life_t *l, life_animal_t *a, fvec3 eye) {
    const life_sites_t *s = &l->sites;
    for (u32 k = 0; k < 16; k++) {
        fvec3 p;
        if (a->region == 0) { /* round the trunk, under the crown */
            f32 ang = rng_range(&l->rng, 0, 2 * PI_F32), r = rng_range(&l->rng, 0.5f, 2.2f);
            p = v3(TREE_BASE_X + r * cosf(ang), rng_range(&l->rng, 0.3f, FF_CEILING_M - 0.05f), TREE_BASE_Z + r * sinf(ang));
        } else if (a->region <= GARDEN_SHRUB_COUNT) { /* about a shrub, low */
            const garden_shrub_t *sh = &GARDEN_SHRUBS[a->region - 1];
            f32 ang = rng_range(&l->rng, 0, 2 * PI_F32), r = sh->radius + rng_range(&l->rng, 0.1f, 0.6f);
            p = v3(sh->x + r * cosf(ang), rng_range(&l->rng, 0.2f, fminf(sh->height + 0.15f, FF_CEILING_M - 0.05f)),
                   sh->z + r * sinf(ang));
        } else { /* the lawn between, just over the grass */
            p = v3(rng_range(&l->rng, 0.6f, 4.4f), rng_range(&l->rng, 0.2f, 0.8f), rng_range(&l->rng, -4.4f, 4.4f));
        }
        p.y += garden_height(p.x, p.z);
        p.y = fminf(p.y, FF_CEILING_M - 0.05f);
        if (on_slab(p, SLAB_INSET_M + 0.1f) && clearance(s, p) > 0.12f && !near_eye(p, eye, EYE_CLEAR_M + 0.3f)) {
            land_on(a, p, NULL, v3(0, 1, 0), a->fwd, v3(0, 1, 0));
            plan_to(s, a, LIFE_FIREFLY, a->at);
            return;
        }
    }
}

static const life_perch_t *ff_rest(const life_t *l, const life_animal_t *a) {
    return a->home < l->sites.rest_count ? &l->sites.rests[a->home] : &l->sites.roosts[a->home - l->sites.rest_count];
}

static void ff_rest_pose(life_t *l, life_animal_t *a) {
    const life_perch_t *r = ff_rest(l, a);
    bool under = a->home >= l->sites.rest_count; /* under a leaf: back down */
    fvec3 up = under ? fvec3_scale(r->up, -1.0f) : r->up;
    fvec3 approach = r->up;
    if (under) {
        i32 shrub = shrub_at(r->pos);
        if (shrub >= 0)
            approach = fvec3_normalize(flat(fvec3_sub(r->pos, shrub_centre(&GARDEN_SHRUBS[shrub]))));
        else
            approach = fvec3_normalize(flat(r->along));
    }
    land_on(a, fvec3_add(r->pos, fvec3_scale(up, FF_STAND_M - (under ? 0.0036f * 0.213f : 0.0f))), &r->host, up, r->along, approach);
}

static void ff_plan_rest(life_t *l, life_animal_t *a) {
    const life_sites_t *s = &l->sites;
    a->state = FF_RETURN;
    a->t = 0.0f;
    static const i32 turns[] = { 0, 1, -1, 2, -2, 3, -3, 4 };
    u32 k = a->rest_attempt++ % 16;
    f32 angle = (f32)turns[k % 8] * (PI_F32 / 4.0f);
    f32 c = cosf(angle), z = sinf(angle);
    fvec3 approach = fvec3_normalize(v3(c * a->approach.x - z * a->approach.z, k < 8 ? 0.0f : 0.5f,
                                       z * a->approach.x + c * a->approach.z));
    f32 reach = a->home < s->rest_count ? 0.20f : 0.30f;
    a->entry = site_entry(s, a->at, approach, reach, FF_CEILING_M);
    plan_to(s, a, LIFE_FIREFLY, a->entry);
}

static void ff_emerge(life_t *l, life_animal_t *a, fvec3 eye, bool percher) {
    static const f32 notice[2] = FF_NOTICE_S;
    a->notice     = pick(&l->rng, notice);
    a->flash_t    = 0.0f;
    a->next_flash = rng_range(&l->rng, 0.5f, 1.0f) * LIFE_FLASH_PERIOD_S;
    if (percher) {
        a->state = FF_PERCH;
    } else {
        if (a->state == FF_REST)
            a->vel = fvec3_scale(ff_rest(l, a)->up, 0.15f);
        else
            a->t = 0.0f;
        a->state = FF_FLY;
        ff_waypoint(l, a, eye);
    }
}

static void ff_step(life_t *l, u32 i, f32 lux, fvec3 eye, f32 dt) {
    life_animal_t *a = &l->animals[i];
    static const f32 lag[2] = FF_LAG_S;
    a->dark_t   = lux < LIFE_FIREFLY_START_LUX ? a->dark_t + dt : 0.0f;
    a->bright_t = lux > LIFE_FIREFLY_STOP_LUX ? a->bright_t + dt : 0.0f;
    bool out = a->dark_t > a->lag, back = a->bright_t > a->notice;
    bool percher = i - LIFE_BEES - LIFE_BUTTERFLIES < FF_PERCHERS;
    a->t += dt;
    if ((a->state == FF_RETURN || a->state == FF_LAND) && out)
        ff_emerge(l, a, eye, false);
    /* Flashing while out: one flash every period, a little irregular. */
    bool active = a->state == FF_FLY || a->state == FF_PERCH;
    a->flash_t += dt;
    if (active && a->flash_t > a->next_flash) {
        a->flash_t    = 0.0f;
        a->next_flash = LIFE_FLASH_PERIOD_S * rng_range(&l->rng, 0.85f, 1.15f);
    }
    bool flying = a->state == FF_FLY || a->state == FF_RETURN || a->state == FF_LAND;
    a->wings = flying ? fminf(a->wings + dt * 6.0f, 1.0f) : 0.0f;
    switch (a->state) {
    case FF_REST:
    case FF_PERCH:
        settle_in(a, 0.05f, dt);
        perched_frame(a, dt, 6.0f);
        if (a->state == FF_REST && out) {
            ff_emerge(l, a, eye, percher);
        } else if (a->state == FF_PERCH && back) {
            a->state = FF_REST;
            a->lag   = pick(&l->rng, lag);
        }
        break;
    case FF_FLY:
    case FF_RETURN: {
        if (a->state == FF_FLY && back) {
            ff_rest_pose(l, a);
            a->rest_attempt = 0;
            ff_plan_rest(l, a);
        }
        fvec3 to = a->state == FF_RETURN ? a->entry : a->at;
        fvec3 goal = to;
        /* A little lift while it flashes. */
        if (a->flash_t < 0.4f && a->state == FF_FLY)
            goal.y = fminf(goal.y + 0.1f, FF_CEILING_M);
        cruise(l, a, LIFE_FIREFLY, goal, FF_CRUISE_M_S, dt, eye, false);
        flight_frame(a, a->at, 0.45f, 0.25f, dt);
        if (a->state == FF_FLY) {
            if (fvec3_length(fvec3_sub(a->at, a->pos)) < 0.12f || a->t > 12.0f) {
                a->t = 0.0f;
                ff_waypoint(l, a, eye);
            }
        } else if (!a->local && !a->detour && fvec3_length(fvec3_sub(to, a->pos)) < 0.03f &&
                   segment_distance(eye, a->pos, a->at) >= EYE_CLEAR_M) {
            a->state = FF_LAND;
            a->exit = a->entry;
            a->local = true;
        } else if (a->t > 30.0f) {
            ff_plan_rest(l, a);
        }
        break;
    }
    case FF_LAND: {
        if (segment_distance(eye, a->pos, a->at) < EYE_CLEAR_M) {
            ff_plan_rest(l, a);
            break;
        }
        /* From the clear entry, commit to the checked line to the perch.
           Its end is deliberately inside the obstacle's avoidance zone. */
        f32 speed = fminf(FF_CRUISE_M_S, 0.05f + fvec3_length(fvec3_sub(a->at, a->pos)));
        perched_frame(a, dt, 6.0f);
        if (settle_in(a, speed, dt)) {
            a->state = FF_REST;
            a->t     = 0.0f;
            a->lag   = pick(&l->rng, lag);
        }
        break;
    }
    default: break;
    }
}

/* ---- moving with what it sits on ------------------------------------------------------------ */

/* Follow the host continuously from the final approach through take-off. */
static bool perching(const life_animal_t *a, u32 kind) {
    u32 state = a->state;
    switch (kind) {
    case LIFE_BEE: return state == BEE_WORK || (state == BEE_GO && a->approaching);
    case LIFE_BUTTERFLY: return state == FLY_SIT || state == FLY_HANG || (state == FLY_GO && a->approaching);
    default: return state == FF_LAND || state == FF_REST || state == FF_PERCH;
    }
}

/* 1 at 0, 0 from 1 on, smooth at both ends. */
static f32 ease_out(f32 x) {
    x = f32_clamp(x, 0.0f, 1.0f);
    return 1.0f - x * x * (3.0f - 2.0f * x);
}

/* Updates a's host in its pose and how much the host's motion moves it,
   continuously: as it lands, as it leaves and between hosts. */
static void carry(life_animal_t *a, u32 kind) {
    if (a->carrying == CARRY_LEAVING) {
        a->perched = a->carry_w * ease_out(fvec3_length(fvec3_sub(a->pos, a->carry_from)) / CARRY_M);
        if (a->perched <= 0.0f)
            a->carrying = CARRY_NONE;
    }
    bool landing = perching(a, kind) && a->on.kind != LIFE_HOST_NONE;
    if (landing && a->carrying == CARRY_NONE) {
        a->carry    = a->on;
        a->carry_at = a->at;
        a->perched  = 0.0f;
    }
    fvec3 off = fvec3_sub(a->carry_at, a->at);
    bool here = landing && fvec3_dot(off, off) == 0.0f; /* landing on what it carries */
    if (here && a->carrying != CARRY_LANDING) {
        a->carrying = CARRY_LANDING;
        a->carry_w  = a->perched;
        a->carry_d  = fvec3_length(fvec3_sub(a->pos, a->at));
    }
    if (a->carrying == CARRY_LANDING && here) {
        f32 d = fvec3_length(fvec3_sub(a->pos, a->at));
        a->perched = a->carry_d > 0.0f ? 1.0f - (1.0f - a->carry_w) * ease_out(1.0f - d / a->carry_d) : 1.0f;
    } else if (a->carrying == CARRY_LANDING) {
        a->carrying   = CARRY_LEAVING;
        a->carry_w    = a->perched;
        a->carry_from = a->pos;
    }
}

/* ---- the whole --------------------------------------------------------------------------- */

void life_init(life_t *l, const life_sites_t *sites, arena_t *arena) {
    ASSERT(l != NULL && sites != NULL && sites->flower_count > 0 && sites->perch_count > 0 &&
           sites->roost_count >= LIFE_BUTTERFLIES && sites->rest_count > 0);
    memset(l, 0, sizeof *l);
    l->sites   = *sites;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        l->sites.shrub_centres[i] = shrub_centre(&GARDEN_SHRUBS[i]);
    l->sites.wood_lo = v3(INFINITY, 0, INFINITY);
    l->sites.wood_hi = v3(-INFINITY, 0, -INFINITY);
    for (u32 i = 0; i < sites->wood_count; i++) {
        const life_wood_t *w = &sites->wood[i];
        l->sites.wood_lo.x = fminf(l->sites.wood_lo.x, fminf(w->a.x, w->b.x) - w->radius);
        l->sites.wood_lo.z = fminf(l->sites.wood_lo.z, fminf(w->a.z, w->b.z) - w->radius);
        l->sites.wood_hi.x = fmaxf(l->sites.wood_hi.x, fmaxf(w->a.x, w->b.x) + w->radius);
        l->sites.wood_hi.z = fmaxf(l->sites.wood_hi.z, fmaxf(w->a.z, w->b.z) + w->radius);
    }
    l->animals = ARENA_NEW_N(arena, life_animal_t, LIFE_COUNT);
    memset(l->animals, 0, LIFE_COUNT * sizeof *l->animals);
    l->rng = 0x9E3779B9u;
    static const f32 bee_notice[2] = BEE_NOTICE_S, fly_notice[2] = FLY_NOTICE_S, ff_lag[2] = FF_LAG_S;
    fvec3 far_eye = v3(0, -100, 0);
    for (u32 i = 0; i < LIFE_COUNT; i++) {
        life_animal_t *a = &l->animals[i];
        a->seed = rng_unit(&l->rng);
        a->site = -1;
        a->fwd  = v3(0, 0, 1);
        a->up   = v3(0, 1, 0);
        switch (life_kind(i)) {
        case LIFE_BEE:
            /* Out foraging, each on a flower of its own. */
            a->notice = pick(&l->rng, bee_notice);
            a->pos    = sites->flowers[(i * 7) % sites->flower_count].pos;
            bee_to_flower(l, i, a, far_eye);
            if (a->site < 0)
                break;
            a->pos   = a->at;
            a->exit  = a->entry;
            a->local = true;
            a->state = BEE_WORK;
            a->dwell = rng_range(&l->rng, 0.5f, 5.0f);
            a->fwd   = a->land_fwd;
            a->up    = a->land_up;
            break;
        case LIFE_BUTTERFLY:
            a->notice = pick(&l->rng, fly_notice);
            a->home   = (i - LIFE_BEES) * (sites->roost_count / LIFE_BUTTERFLIES);
            a->pos    = fvec3_add(sites->flowers[(i * 13) % sites->flower_count].pos, v3(0, 0.4f, 0));
            a->why    = WHY_NECTAR;
            fly_wander(l, a, far_eye);
            break;
        default: {
            u32 f = i - LIFE_BEES - LIFE_BUTTERFLIES;
            /* Perchers and half the flyers rest on the trunk, the others
               under shrub leaves near their own shrub. */
            a->region = f < FF_PERCHERS ? 0 : f % 3 == 0 ? 0 : f % 3 == 1 ? 1 + (f * 5) % GARDEN_SHRUB_COUNT : 99;
            if (f < FF_PERCHERS || a->region == 0 || sites->roost_count <= LIFE_BUTTERFLIES) {
                a->home = (f * 5) % sites->rest_count;
            } else {
                u32 spare = sites->roost_count - LIFE_BUTTERFLIES;
                a->home = sites->rest_count + LIFE_BUTTERFLIES + f % spare;
            }
            a->lag = pick(&l->rng, ff_lag);
            ff_rest_pose(l, a);
            a->rest_attempt = 0;
            ff_plan_rest(l, a);
            a->exit = a->entry;
            a->local = true;
            a->state = FF_REST;
            a->pos   = a->at;
            a->fwd   = a->land_fwd;
            a->up    = a->land_up;
            break;
        }
        }
    }
    life_step(l, 1.0e5f, far_eye, 0.0f);
}

void life_step(life_t *l, f32 lux, fvec3 eye, f32 dt_s) {
    ASSERT(l != NULL);
    f32 dt = f32_clamp(dt_s, 0.0f, 0.1f);
    l->time += dt;
    for (u32 i = 0; i < LIFE_COUNT; i++) {
        switch (life_kind(i)) {
        case LIFE_BEE: bee_step(l, i, lux, eye, dt); break;
        case LIFE_BUTTERFLY: fly_step_animal(l, i, lux, eye, dt); break;
        default: ff_step(l, i, lux, eye, dt); break;
        }
        life_animal_t *a = &l->animals[i];
        life_pose_t *p = &l->poses[i];
        fvec3 pos = a->pos;
        /* A butterfly's body rises on each downstroke. */
        if (life_kind(i) == LIFE_BUTTERFLY && (a->state == FLY_WANDER || a->state == FLY_GO))
            pos.y += 0.004f * sinf(a->phase);
        fvec3 z = fvec3_normalize(a->fwd), y = fvec3_normalize(fvec3_sub(a->up, fvec3_scale(z, fvec3_dot(a->up, z))));
        fvec3 x = fvec3_cross(y, z);
        *p = (life_pose_t){ .pos = { pos.x, pos.y, pos.z }, .scale = 1.0f, .wings = a->wings, .seed = a->seed };
        carry(a, life_kind(i));
        if (a->carrying != CARRY_NONE) {
            p->host    = a->carry;
            p->perched = a->perched;
        }
        life_basis_quat(x, y, z, p->quat);
        if (life_kind(i) == LIFE_BEE && a->state == BEE_IN)
            p->scale = 0.0f;
        if (life_kind(i) == LIFE_FIREFLY && (a->state == FF_FLY || a->state == FF_PERCH)) {
            p->displaying = 1.0f;
            p->lantern = life_flash(a->flash_t);
        }
    }
}

bool life_open_flight(const life_t *l, u32 i) {
    ASSERT(i < LIFE_COUNT);
    const life_animal_t *a = &l->animals[i];
    if (a->local)
        return false;
    switch (life_kind(i)) {
    case LIFE_BEE: return a->state == BEE_GO || a->state == BEE_HOME;
    case LIFE_BUTTERFLY: return a->state == FLY_WANDER || a->state == FLY_GO;
    default: return a->state == FF_FLY || a->state == FF_RETURN;
    }
}

fvec3 life_position(const life_t *l, u32 i) {
    ASSERT(i < LIFE_COUNT);
    return l->animals[i].pos;
}

bool life_home(const life_t *l, u32 i) {
    ASSERT(i < LIFE_COUNT);
    const life_animal_t *a = &l->animals[i];
    switch (life_kind(i)) {
    case LIFE_BEE: return a->state == BEE_IN;
    case LIFE_BUTTERFLY: return a->state == FLY_HANG;
    default: return a->state == FF_REST;
    }
}
