#include "world/tree.h"
#include "core/random.h"
#include "world/tree_mesh.h"
#include "core/assert.h"
#include "core/math.h"

#include <math.h>
#include <string.h>

STATIC_ASSERT(sizeof(tree_node_t) == 24, "tree_node_t layout");
STATIC_ASSERT(sizeof(tree_instance_t) == 52, "tree_instance_t is the GPU instance layout");
STATIC_ASSERT(TREE_MAX_BRANCHES <= TREE_NO_PARENT, "branch indices fit in u16");

/* A short trunk divides into a vase of unequal limbs that run, forking, all
   the way to the crown's edge. Each carries spreading boughs, the boughs
   flowering branchlets, the branchlets twigs; the flowers sit in dense
   sleeves round that fine wood, so the crown is strings of blossom with sky
   between them, not a filled volume. Every thickness follows from the twigs
   by the pipe model, back to the trunk. */

#define DEG          (PI_F32 / 180.0f)
#define PIPE_EXP     2.0f         /* Leonardo's rule: cross-sections add at a fork (trees measure 1.8 to 2.3) */
#define MAX_TURN     (9.5f * DEG) /* per segment: a skinned tube stays smooth */
#define NODE_FLOOR   1.86f        /* lowest node outside the trunk and limb bases */
#define SCAFFOLDS    5
#define TRUNK_STEPS  32           /* of TRUNK_STEP in height, to the final fork */
#define TRUNK_STEP   0.05f
#define CROWN_WIDEST 2.3f         /* height below which the crown's limit is a plain radius */
#define CROWN_TOP    5.25f

/* Sky grid: 8 x 6 x 8 m of 0.25 m cells around the tree. */
#define SKY_N_X   32
#define SKY_N_Y   24
#define SKY_N_Z   32
#define SKY_CELL  0.25f
#define SKY_DIRS  32
STATIC_ASSERT(SKY_N_X * SKY_N_Y * SKY_N_Z == TREE_SKY_GRID_CELLS, "sky grid size");

typedef struct {
    tree_t *t;
    u32     rng;
    const f64 *sine;
} gen_t;

static const fvec3 UP = { 0.0f, 1.0f, 0.0f };

static fvec3 node_pos(const tree_t *t, u32 i) {
    return (fvec3){ t->nodes[i].pos[0], t->nodes[i].pos[1], t->nodes[i].pos[2] };
}

/* Turns the unit vector d towards the unit vector want by at most MAX_TURN. */
static fvec3 turn_towards(fvec3 d, fvec3 want) {
    f32 c = fvec3_dot(d, want);
    if (c >= cosf(MAX_TURN))
        return want;
    fvec3 perp = fvec3_sub(want, fvec3_scale(d, c));
    perp = fvec3_length(perp) > 1e-6f ? fvec3_normalize(perp) : fvec3_perpendicular(d);
    return fvec3_normalize(fvec3_add(fvec3_scale(d, cosf(MAX_TURN)), fvec3_scale(perp, sinf(MAX_TURN))));
}

/* Where the limbs leave the trunk and how they run. The last two are the
   trunk's final fork. Azimuth 135 degrees is over the lawn towards the path. */
typedef struct {
    f32 height, azimuth, length, rise, end_rise;
} scaffold_t;

static const scaffold_t SCAFFOLD[SCAFFOLDS] = {
    { 1.00f, 135.0f, 4.2f, 54.0f,  5.0f }, /* the long low limb */
    { 1.20f, 351.0f, 4.4f, 55.0f, 12.0f },
    { 1.40f, 222.0f, 4.6f, 56.0f, 28.0f },
    { 1.60f, 279.0f, 3.7f, 84.0f, 52.0f }, /* the two leaders */
    { 1.60f,  78.0f, 5.0f, 76.0f, 32.0f },
};

/* The crown's limit: 1 on an uneven dome, widest low, that reaches furthest
   over the lawn and least towards the garden's corner. Growth stops where a
   branch passes its own share of it, so the outline is ragged. */
static f32 crown_q(fvec3 p) {
    f32 x = p.x - TREE_BASE_X, z = p.z - TREE_BASE_Z;
    f32 az = atan2f(z, x);
    f32 r = 3.35f + 0.10f * cosf(az - 135.0f * DEG) + 0.10f * sinf(3.0f * az + 1.0f);
    f32 v = fmaxf(p.y - CROWN_WIDEST, 0.0f) / (CROWN_TOP - CROWN_WIDEST);
    return (x * x + z * z) / (r * r) + v * v;
}

static fvec3 outward(fvec3 p) {
    fvec3 r = { p.x - TREE_BASE_X, 0.0f, p.z - TREE_BASE_Z };
    return fvec3_length(r) > 1e-4f ? fvec3_normalize(r) : (fvec3){ 1.0f, 0.0f, 0.0f };
}

/* How one axis grows. Its target elevation runs from elev0 at the base to
   elev1 at the tip; it zigzags by zig_amp at buds zig_len apart. */
typedef struct {
    f32   length, step;
    f32   elev0, elev1, bend;
    f32   zig_amp, zig_len;
    fvec3 heading;    /* horizontal unit: where it is heading */
    f32   exempt_len; /* the stretch from its base allowed below NODE_FLOOR; it holds elev0 there */
    f32   limit;      /* it stops where crown_q passes this */
} grow_t;

/* Grows one branch from p, initially along d. Returns its index, or -1 when
   no room, the floor or the crown's limit leaves it shorter than one segment. */
static i32 grow(gen_t *g, u32 parent, u32 level, f32 attach_u, fvec3 p, fvec3 d, const grow_t *gp) {
    tree_t *t = g->t;
    if (t->branch_count >= TREE_MAX_BRANCHES || t->node_count + 2 > TREE_MAX_NODES)
        return -1;
    u32   first = t->node_count;
    fvec3 zig   = fvec3_perpendicular(d);
    f32   next_bud = gp->zig_len * rng_range(&g->rng, 0.3f, 1.0f);
    f32   s = 0.0f;
    u32   steps = (u32)ceilf(gp->length / gp->step);

    t->nodes[t->node_count++] = (tree_node_t){ .pos = { p.x, p.y, p.z } };
    for (u32 i = 0; i < steps && t->node_count < TREE_MAX_NODES; i++) {
        f32 u = fmaxf(s - gp->exempt_len, 0.0f) / (gp->length - gp->exempt_len);
        f32 e = gp->elev0 + (gp->elev1 - gp->elev0) * powf(u, gp->bend);
        bool exempt = s + gp->step <= gp->exempt_len;
        if (!exempt && p.y < NODE_FLOOR + 0.35f)
            e = fmaxf(e, (NODE_FLOOR + 0.35f - p.y) * 2.0f);
        if (s >= next_bud) { /* a bud: the axis kinks the other way */
            next_bud += gp->zig_len * rng_range(&g->rng, 0.6f, 1.4f);
            zig = fvec3_rotate(fvec3_scale(zig, -1.0f), d, rng_range(&g->rng, -0.7f, 0.7f));
        }
        fvec3 want = fvec3_add(fvec3_scale(gp->heading, cosf(e)), fvec3_scale(UP, sinf(e)));
        fvec3 z    = fvec3_sub(zig, fvec3_scale(want, fvec3_dot(zig, want)));
        want = fvec3_normalize(fvec3_add(want, fvec3_scale(z, tanf(gp->zig_amp))));
        if (i > 0) /* the first segment keeps its departure from the parent */
            d = turn_towards(d, want);

        fvec3 np = fvec3_add(p, fvec3_scale(d, gp->step));
        f32 q = crown_q(np);
        if (!exempt && (np.y < NODE_FLOOR || (q > gp->limit && q > crown_q(p))))
            break;
        t->nodes[t->node_count++] = (tree_node_t){ .pos = { np.x, np.y, np.z } };
        p = np;
        s += gp->step;
    }
    u32 count = t->node_count - first;
    if (count < 2) {
        t->node_count = first;
        return -1;
    }
    u32 b = t->branch_count++;
    t->branches[b] = (tree_branch_t){
        .parent = (u16)parent, .level = (u16)level, .first_node = first, .node_count = count,
        .attach_u = attach_u, .length = s, .phase = rng_unit(&g->rng),
    };
    return (i32)b;
}

/* The point of branch b at arc length s, with the unit tangent there. */
static fvec3 branch_at(const tree_t *t, u32 b, f32 s, fvec3 *tangent, f32 *radius) {
    const tree_branch_t *br = &t->branches[b];
    u32 i = br->first_node;
    for (u32 k = 0; k + 1 < br->node_count; k++, i++) {
        fvec3 a = node_pos(t, i), c = node_pos(t, i + 1);
        f32   seg = fvec3_length(fvec3_sub(c, a));
        if (s <= seg || k + 2 == br->node_count) {
            f32 f = f32_clamp(s / seg, 0.0f, 1.0f);
            if (tangent)
                *tangent = fvec3_normalize(fvec3_sub(c, a));
            if (radius)
                *radius = t->nodes[i].radius + (t->nodes[i + 1].radius - t->nodes[i].radius) * f;
            return fvec3_add(a, fvec3_scale(fvec3_sub(c, a), f));
        }
        s -= seg;
    }
    ASSERT_MSG(0, "branch with fewer than two nodes");
    return (fvec3){ 0 };
}

/* Side branches of each level (2 boughs, 3 branchlets, 4 twigs) on their parent. */
typedef struct {
    f32 start;              /* fraction of the parent's length before the first */
    f32 gap_lo, gap_hi;     /* metres between successive ones */
    f32 len_lo, len_hi;     /* at the parent's base; falls off towards its tip */
    f32 len_falloff;
    f32 angle_lo, angle_hi; /* from the parent's axis, degrees */
    f32 flat;               /* how far the departures are pressed into a level fan, 0..1;
                               a bough that leaves upwards is left to stand */
    /* Target elevation at the tip, degrees: random in elev1 low in the crown,
       raised by `lift` at its top, where the shoots stand up. */
    f32 elev1_lo, elev1_hi, lift, bend;
    f32 step, zig_amp, zig_len;
    f32 outward;            /* pull of the heading away from the trunk */
    f32 limit;              /* see grow_t; the fine wood may pass the dome */
} side_rule_t;

static const side_rule_t SIDE_RULES[TREE_MAX_LEVELS] = {
    [2] = { 0.0f, 0.31f, 0.47f, 1.4f, 2.3f, 0.50f, 40.0f, 60.0f, 0.8f,
            -15.0f, 5.0f, 30.0f, 0.8f, 0.10f, 6.0f, 0.30f, 0.25f, 0.95f },
    [3] = { 0.10f, 0.115f, 0.18f, 0.45f, 1.0f, 0.40f, 40.0f, 70.0f, 0.4f,
            -30.0f, -5.0f, 45.0f, 1.0f, 0.08f, 9.0f, 0.16f, 0.15f, 1.12f },
    [4] = { 0.08f, 0.030f, 0.048f, 0.08f, 0.30f, 0.30f, 35.0f, 70.0f, 0.0f,
            -45.0f, -10.0f, 50.0f, 1.0f, 0.05f, 9.0f, 0.07f, 0.10f, 1.12f },
};

/* The parent's length at which a branchlet or twig has its rule's length. */
static const f32 REF_PARENT_M[TREE_MAX_LEVELS] = { [3] = 1.6f, [4] = 0.7f };

static f32 elevation(fvec3 d) {
    return asinf(f32_clamp(d.y, -1.0f, 1.0f));
}

/* 0 low in the crown to 1 at its top. */
static f32 crown_height(fvec3 p) {
    return f32_clamp((p.y - 2.8f) / 1.8f, 0.0f, 1.0f);
}

static void grow_children(gen_t *g, u32 b);

/* A limb's co-dominant arm: it leaves at a narrow angle, leaning `toward`
   (horizontal unit), and runs about as far as the limb itself, so the frame
   is repeated Ys. */
static void grow_arm(gen_t *g, u32 b, f32 s, fvec3 toward, f32 angle, f32 end_rise) {
    tree_t *t = g->t;
    f32 len = t->branches[b].length;
    fvec3 tan;
    fvec3 p = branch_at(t, b, s, &tan, NULL);
    fvec3 side = fvec3_normalize(fvec3_sub(toward, fvec3_scale(tan, fvec3_dot(toward, tan))));
    f32 ang = (angle + rng_range(&g->rng, -5.0f, 5.0f)) * DEG;
    fvec3 d = fvec3_normalize(fvec3_add(fvec3_scale(tan, cosf(ang)), fvec3_scale(side, sinf(ang))));
    fvec3 h = fvec3_normalize((fvec3){ d.x, 0.0f, d.z });
    grow_t gp = {
        .length = (len - s) * rng_range(&g->rng, 0.85f, 1.0f), .step = 0.08f,
        .elev0 = elevation(d), .elev1 = (end_rise + rng_range(&g->rng, -8.0f, 10.0f)) * DEG, .bend = 0.75f,
        .zig_amp = 12.0f * DEG, .zig_len = 0.6f, .heading = h, .limit = rng_range(&g->rng, 0.85f, 1.0f),
    };
    i32 c = grow(g, b, 2, s / len, p, d, &gp);
    if (c >= 0)
        grow_children(g, (u32)c);
}

static void grow_children(gen_t *g, u32 b) {
    tree_t *t     = g->t;
    u32     level = t->branches[b].level + 1u;
    if (level >= TREE_MAX_LEVELS)
        return;
    const side_rule_t *r = &SIDE_RULES[level];
    /* Twigs draw from a sequence of their parent's own, so their number can
       change without moving the wood that carries them. */
    gen_t own = { .t = t, .rng = (b + 1u) * 2654435761u };
    if (level == TREE_MAX_LEVELS - 1u)
        g = &own;
    f32 len = t->branches[b].length;
    f32 spin = rng_range(&g->rng, 0.0f, 2.0f * PI_F32);
    for (f32 s = fmaxf(len * r->start, level == 2 ? 0.9f : 0.0f); s < len - 0.03f;
         s += rng_range(&g->rng, r->gap_lo, r->gap_hi)) {
        spin += (144.0f + rng_range(&g->rng, -25.0f, 25.0f)) * DEG;
        fvec3 tan;
        fvec3 p    = branch_at(t, b, s, &tan, NULL);
        fvec3 side = fvec3_rotate(fvec3_perpendicular(tan), tan, spin);
        if (side.y < 0.0f || level > 2)
            side.y *= 1.0f - r->flat;
        side = fvec3_sub(side, fvec3_scale(tan, fvec3_dot(side, tan)));
        side = fvec3_length(side) > 0.1f ? fvec3_normalize(side) : fvec3_normalize(fvec3_cross(tan, UP));
        f32   ang = rng_range(&g->rng, r->angle_lo, r->angle_hi) * DEG;
        fvec3 d   = fvec3_normalize(fvec3_add(fvec3_scale(tan, cosf(ang)), fvec3_scale(side, sinf(ang))));
        fvec3 h   = { d.x, 0.0f, d.z };
        h = fvec3_length(h) > 0.05f ? fvec3_normalize(h) : outward(p);
        h = fvec3_normalize(fvec3_add(fvec3_scale(h, 1.0f - r->outward), fvec3_scale(outward(p), r->outward)));
        if (fvec3_length(h) < 1e-3f)
            h = outward(p);
        f32 u = s / len;
        grow_t gp = {
            .length = rng_range(&g->rng, r->len_lo, r->len_hi) * (1.0f - r->len_falloff * u) *
                      (level == 2 ? 1.0f : f32_clamp(sqrtf(len / REF_PARENT_M[level]), 0.7f, 1.5f)),
            .step = r->step, .elev0 = elevation(d),
            .elev1 = (rng_range(&g->rng, r->elev1_lo, r->elev1_hi) + r->lift * crown_height(p)) * DEG +
                     (level == 2 ? 0.5f * fmaxf(elevation(d), 0.0f) : 0.0f),
            .bend = r->bend, .zig_amp = r->zig_amp * DEG, .zig_len = r->zig_len,
            .heading = h, .limit = r->limit * (level == 2 ? rng_range(&g->rng, 0.85f, 1.0f) : 1.0f),
        };
        i32 c = grow(g, b, level, u, p, d, &gp);
        if (c >= 0)
            grow_children(g, (u32)c);
    }
}

/* The trunk's radius over the pipe model's at height y. Below the lowest
   limb it also carries the disused pipes of the branches it has shed
   (Shinozaki's pipe model): cross-section grows by DISUSED_PIPES of the
   crown's per metre downwards, so the trunk tapers to the first fork. Its
   flare into the roots is its skin's (world/tree_mesh.c). */
#define DISUSED_PIPES 0.6f  /* per metre below the lowest limb */
static f32 trunk_flare(f32 y) {
    return sqrtf(1.0f + DISUSED_PIPES * fmaxf(SCAFFOLD[0].height - y, 0.0f));
}

/* Radii by the pipe model: a node's cross-section (to the power PIPE_EXP) is
   its own wood's plus that of every child that leaves further out. Children
   come after their parents, so a reverse pass sees each branch complete. */
static void compute_radii(tree_t *t) {
    static const f32 tip[TREE_MAX_LEVELS]   = { 0.007f, 0.0021f, 0.00175f, 0.0012f, 0.0009f };
    static const f32 taper[TREE_MAX_LEVELS] = { 0.010f, 0.006f, 0.005f, 0.0030f, 0.0019f };
    for (u32 b = t->branch_count; b-- > 0;) {
        tree_branch_t *br = &t->branches[b];
        f32 s = 0.0f;
        for (u32 k = 0; k < br->node_count; k++) {
            tree_node_t *n = &t->nodes[br->first_node + k];
            if (k > 0)
                s += fvec3_length(fvec3_sub(node_pos(t, br->first_node + k), node_pos(t, br->first_node + k - 1)));
            f32 own = tip[br->level] + taper[br->level] * fmaxf(br->length - s, 0.0f);
            n->radius = powf(powf(own, PIPE_EXP) + n->radius, 1.0f / PIPE_EXP);
            if (br->level == 0)
                n->radius *= trunk_flare(n->pos[1]);
        }
        if (br->parent == TREE_NO_PARENT)
            continue;
        /* Add this branch's base to the parent's nodes up to where it leaves. */
        const tree_branch_t *pb = &t->branches[br->parent];
        f32 at = br->attach_u * pb->length + 1e-4f, ps = 0.0f;
        f32 add = powf(t->nodes[br->first_node].radius, PIPE_EXP);
        for (u32 k = 0; k < pb->node_count; k++) {
            if (k > 0)
                ps += fvec3_length(fvec3_sub(node_pos(t, pb->first_node + k), node_pos(t, pb->first_node + k - 1)));
            if (ps > at)
                break;
            t->nodes[pb->first_node + k].radius += add;
        }
    }
}

/* ---- the limbs' set under their own weight -------------------------------
   A branch grows straight towards its target and is then bent by everything
   it carries: at each node the curvature is the bending moment of the wood
   and blossom beyond it over its stiffness, M / (E I) with I = pi r^4 / 4.
   On the limbs and boughs E is an effective modulus: a limb is loaded
   while it grows and each year's wood is laid down on the bent form, so
   the set accumulates far past the elastic sag of the final limb; the
   young branchlets and twigs bend elastically. At each fork the continuing axis
   turns away from the side branch by FORK_TURN times their area ratio (the
   tree forks sympodially: a strong side branch takes over part of the
   lead), and the youngest YOUNG_M of every shoot turns back up towards
   the elevation it grew at (gravitropism). The trunk stays as grown. */
#define WOOD_KG_M3   900.0f  /* green cherry wood */
#define BLOOM_KG_M   0.03f   /* flowers per metre of flowering shoot: ~1.5 g umbels 5 cm apart */
#define SAG_MODULUS  3.0e8f  /* Pa, effective, on the perennial limbs and boughs */
#define GREEN_MODULUS 8.0e9f /* Pa, green cherry wood: branchlets and twigs are too young to have set */
#define FORK_TURN    (30.0f * DEG)
#define YOUNG_M      0.35f
#define MAX_BRANCH_NODES_BEND 256

typedef struct { f32 m[9]; fvec3 o, n; } motion_t; /* x -> n + m (x - o) */

static fvec3 mat_apply(const f32 m[9], fvec3 v) {
    return (fvec3){ m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
                    m[6] * v.x + m[7] * v.y + m[8] * v.z };
}

static void mat_mul(const f32 a[9], const f32 b[9], f32 out[9]) {
    f32 r[9];
    for (u32 i = 0; i < 3; i++)
        for (u32 j = 0; j < 3; j++)
            r[3 * i + j] = a[3 * i] * b[j] + a[3 * i + 1] * b[3 + j] + a[3 * i + 2] * b[6 + j];
    for (u32 i = 0; i < 9; i++)
        out[i] = r[i];
}

/* Rotation by `angle` about the unit axis k, as a matrix. */
static void mat_rotation(fvec3 k, f32 angle, f32 m[9]) {
    f32 c = cosf(angle), s = sinf(angle), t = 1.0f - c;
    m[0] = t * k.x * k.x + c;       m[1] = t * k.x * k.y - s * k.z; m[2] = t * k.x * k.z + s * k.y;
    m[3] = t * k.x * k.y + s * k.z; m[4] = t * k.y * k.y + c;       m[5] = t * k.y * k.z - s * k.x;
    m[6] = t * k.x * k.z - s * k.y; m[7] = t * k.y * k.z + s * k.x; m[8] = t * k.z * k.z + c;
}

/* The node of branch b at or below arc fraction u. */
static u32 node_below(const tree_t *t, u32 b, f32 u) {
    const tree_branch_t *br = &t->branches[b];
    f32 at = u * br->length, s = 0.0f;
    for (u32 k = 1; k < br->node_count; k++) {
        s += fvec3_length(fvec3_sub(node_pos(t, br->first_node + k), node_pos(t, br->first_node + k - 1)));
        if (s > at + 1e-4f)
            return k - 1;
    }
    return br->node_count - 1;
}

static void bend_under_load(tree_t *t, arena_t *arena) {
    size_t scratch = arena->used;
    u32 nb = t->branch_count;
    /* Per node: the mass of its segment to the next node (at the segment's
       middle) and of the whole systems that leave between them; then summed
       from the tip, everything beyond the node. */
    f32      *mass  = ARENA_NEW_N(arena, f32, t->node_count);
    fvec3    *first = ARENA_NEW_N(arena, fvec3, t->node_count);
    u32      *at    = ARENA_NEW_N(arena, u32, nb);
    u16      *head  = ARENA_NEW_N(arena, u16, nb), *next = ARENA_NEW_N(arena, u16, nb);
    motion_t *move  = ARENA_NEW_N(arena, motion_t, nb);
    fvec3    *grown = ARENA_NEW_N(arena, fvec3, MAX_BRANCH_NODES_BEND);
    for (u32 b = 0; b < nb; b++)
        head[b] = TREE_NO_PARENT;
    for (u32 b = nb; b-- > 1;) {
        at[b] = node_below(t, t->branches[b].parent, t->branches[b].attach_u);
        next[b] = head[t->branches[b].parent];
        head[t->branches[b].parent] = (u16)b;
    }
    for (u32 b = 0; b < nb; b++) {
        const tree_branch_t *br = &t->branches[b];
        for (u32 k = 0; k < br->node_count; k++) {
            u32 i = br->first_node + k;
            mass[i] = 0.0f;
            first[i] = (fvec3){ 0 };
            if (k + 1 < br->node_count) {
                f32 r = 0.5f * (t->nodes[i].radius + t->nodes[i + 1].radius);
                f32 m = (WOOD_KG_M3 * PI_F32 * r * r + (br->level >= 3 ? BLOOM_KG_M : 0.0f)) *
                        fvec3_length(fvec3_sub(node_pos(t, i + 1), node_pos(t, i)));
                mass[i] = m;
                first[i] = fvec3_scale(fvec3_scale(fvec3_add(node_pos(t, i), node_pos(t, i + 1)), 0.5f), m);
            }
        }
    }
    for (u32 b = nb; b-- > 0;) { /* children come after their parents: each is complete here */
        const tree_branch_t *br = &t->branches[b];
        for (u32 k = br->node_count - 1; k-- > 0;) {
            mass[br->first_node + k] += mass[br->first_node + k + 1];
            first[br->first_node + k] = fvec3_add(first[br->first_node + k], first[br->first_node + k + 1]);
        }
        if (b) { /* the whole system, carried by the parent from at[b] on (summed below it later) */
            const tree_branch_t *pb = &t->branches[br->parent];
            mass[pb->first_node + at[b]] += mass[br->first_node];
            first[pb->first_node + at[b]] = fvec3_add(first[pb->first_node + at[b]], first[br->first_node]);
        }
    }
    static const f32 ident[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    for (u32 b = 1; b < nb; b++) {
        const tree_branch_t *br = &t->branches[b];
        ASSERT(br->node_count <= MAX_BRANCH_NODES_BEND);
        motion_t mv;
        if (br->parent == 0) {
            for (u32 i = 0; i < 9; i++)
                mv.m[i] = ident[i];
            mv.o = mv.n = node_pos(t, br->first_node);
        } else {
            mv = move[b];
        }
        f32 rot[9];
        for (u32 i = 0; i < 9; i++)
            rot[i] = mv.m[i];
        for (u32 k = 0; k < br->node_count; k++)
            grown[k] = node_pos(t, br->first_node + k);
        fvec3 p = fvec3_add(mv.n, mat_apply(mv.m, fvec3_sub(grown[0], mv.o)));
        f32   arc = 0.0f;
        fvec3 pending = { 0 }; /* rotation still to make, as axis times angle */
        for (u32 k = 0; k < br->node_count; k++) {
            u32 i = br->first_node + k;
            t->nodes[i].pos[0] = p.x;
            t->nodes[i].pos[1] = p.y;
            t->nodes[i].pos[2] = p.z;
            if (k + 1 == br->node_count)
                break;
            fvec3 seg0 = fvec3_sub(grown[k + 1], grown[k]);
            f32   ds = fvec3_length(seg0);
            fvec3 tan = fvec3_normalize(mat_apply(rot, seg0));
            /* Bending: the moment of the load beyond this node. */
            fvec3 c = fvec3_add(p, mat_apply(rot, fvec3_sub(fvec3_scale(first[i], 1.0f / mass[i]), grown[k])));
            fvec3 torque = fvec3_scale(fvec3_cross(fvec3_sub(c, p), (fvec3){ 0.0f, -9.81f, 0.0f }), mass[i]);
            torque = fvec3_sub(torque, fvec3_scale(tan, fvec3_dot(torque, tan)));
            f32 r = t->nodes[i].radius, tq = fvec3_length(torque), step[9];
            if (tq > 1e-9f) {
                f32 e = br->level <= 2 ? SAG_MODULUS : GREEN_MODULUS;
                f32 bend = tq / (e * 0.25f * PI_F32 * r * r * r * r) * ds;
                mat_rotation(fvec3_scale(torque, 1.0f / tq), fminf(bend, 0.5f * MAX_TURN), step);
                mat_mul(step, rot, rot);
            }
            /* The systems that leave here move with this segment. */
            for (u32 cb = head[b]; cb != TREE_NO_PARENT; cb = next[cb]) {
                if (at[cb] != k)
                    continue;
                for (u32 q = 0; q < 9; q++)
                    move[cb].m[q] = rot[q];
                move[cb].o = grown[k];
                move[cb].n = p;
            }
            /* The next node on this segment's line; then, for the segments
               after it, the axis turns away from each system that left
               here by its share of the fork, and young wood turns up. */
            p = fvec3_add(p, mat_apply(rot, seg0));
            for (u32 cb = head[b]; cb != TREE_NO_PARENT; cb = next[cb]) {
                if (at[cb] != k)
                    continue;
                const tree_branch_t *child = &t->branches[cb];
                fvec3 cd = mat_apply(rot, fvec3_sub(node_pos(t, child->first_node + 1), node_pos(t, child->first_node)));
                fvec3 axis = fvec3_cross(tan, cd);
                f32   share = t->nodes[child->first_node].radius / fmaxf(r, 1e-6f);
                if (fvec3_length(axis) > 1e-6f)
                    pending = fvec3_add(pending, fvec3_scale(fvec3_normalize(axis), -FORK_TURN * fminf(share * share, 1.0f)));
            }
            arc += ds;
            fvec3 d = fvec3_normalize(mat_apply(rot, seg0));
            f32 left = br->length - arc;
            if (br->level >= 2 && left < YOUNG_M) {
                f32 drop = elevation(fvec3_normalize(seg0)) - elevation(d);
                fvec3 axis = fvec3_cross(d, UP);
                if (drop > 0.0f && fvec3_length(axis) > 1e-4f)
                    pending = fvec3_add(pending, fvec3_scale(fvec3_normalize(axis), drop * ds / fmaxf(left + ds, ds)));
            }
            /* Turns are spread over the following segments: a skinned tube
               stays smooth. */
            f32 turn = fvec3_length(pending);
            if (turn > 1e-6f) {
                f32 now = fminf(turn, 0.5f * MAX_TURN);
                mat_rotation(fvec3_scale(pending, 1.0f / turn), now, step);
                mat_mul(step, rot, rot);
                pending = fvec3_scale(pending, (turn - now) / turn);
            }
        }
    }
    arena->used = scratch;
}

/* How low the crown may hang at p: a garden cherry is pruned for those who
   walk under it, high over the path and the way to the bench (azimuth
   about PRUNE_WALK_AZ from the trunk), lower over the lawn and behind the
   bench; a few fine sprays (PRUNE_TRAIL of them) trail lower still. */
#define PRUNE_WALK_M  2.1f
#define PRUNE_LAWN_M  1.6f
#define PRUNE_WALK_AZ (160.0f * DEG)
#define PRUNE_TRAIL   0.12f
#define PRUNE_TRAIL_M 0.25f
static f32 prune_floor(fvec3 p) {
    f32 d = atan2f(p.z - TREE_BASE_Z, p.x - TREE_BASE_X) - PRUNE_WALK_AZ;
    d = fabsf(d - 2.0f * PI_F32 * floorf(d / (2.0f * PI_F32) + 0.5f));
    f32 x = f32_clamp((60.0f * DEG - d) / (20.0f * DEG), 0.0f, 1.0f);
    return PRUNE_LAWN_M + (PRUNE_WALK_M - PRUNE_LAWN_M) * x * x * (3.0f - 2.0f * x);
}

/* Most candidates are above even the clearance over the walk. */
static bool below_bloom_floor(fvec3 p) {
    return p.y < PRUNE_WALK_M + .04f && p.y < prune_floor(p) + .04f;
}

/* Wood that its own weight has brought below prune_floor is cut back to
   the last node above it, with all it carries; a limb is kept down to
   head height (NODE_FLOOR) over the walk, and only once it has risen above
   it. */
static void prune_to_head_height(tree_t *t, arena_t *arena) {
    size_t scratch = arena->used;
    u32  nb = t->branch_count;
    u32 *kept = ARENA_NEW_N(arena, u32, nb), *index = ARENA_NEW_N(arena, u32, nb);
    f32 *old_length = ARENA_NEW_N(arena, f32, nb), *cut_s = ARENA_NEW_N(arena, f32, nb);
    for (u32 b = 0; b < nb; b++) {
        const tree_branch_t *br = &t->branches[b];
        old_length[b] = br->length;
        kept[b] = br->node_count;
        cut_s[b] = br->length + 1.0f;
        if (b > 0) {
            u32 pa = br->parent;
            if (kept[pa] == 0 || br->attach_u * old_length[pa] > cut_s[pa]) {
                kept[b] = 0;
                continue;
            }
        }
        if (br->level == 0)
            continue;
        bool risen = br->level >= 2;
        f32  s = 0.0f, before = 0.0f; /* arc lengths to nodes k and k - 1 */
        for (u32 k = 0; k < br->node_count; k++) {
            if (k > 0) {
                before = s;
                s += fvec3_length(fvec3_sub(node_pos(t, br->first_node + k), node_pos(t, br->first_node + k - 1)));
            }
            fvec3 at = node_pos(t, br->first_node + k);
            f32 trail = br->level >= 3 && random_fraction(b * 2654435761u) < PRUNE_TRAIL ? PRUNE_TRAIL_M : 0.0f;
            if (at.y >= NODE_FLOOR)
                risen = true;
            f32 floor = br->level == 1 ? fminf(prune_floor(at), NODE_FLOOR) : prune_floor(at) - trail;
            if (at.y < floor && risen) {
                kept[b] = k;
                cut_s[b] = before;
                break;
            }
        }
        if (kept[b] < 2)
            kept[b] = 0;
    }
    u32 nodes = 0, branches = 0;
    for (u32 b = 0; b < nb; b++) {
        if (kept[b] == 0)
            continue;
        tree_branch_t br = t->branches[b];
        for (u32 k = 0; k < kept[b]; k++)
            t->nodes[nodes + k] = t->nodes[br.first_node + k];
        br.first_node = nodes;
        br.node_count = kept[b];
        br.length = 0.0f;
        for (u32 k = 1; k < kept[b]; k++)
            br.length += fvec3_length(fvec3_sub(node_pos(t, nodes + k), node_pos(t, nodes + k - 1)));
        if (b > 0) {
            br.attach_u = br.attach_u * old_length[br.parent] / t->branches[index[br.parent]].length;
            br.parent = (u16)index[br.parent];
        }
        index[b] = branches;
        t->branches[branches++] = br;
        nodes += kept[b];
    }
    t->branch_count = branches;
    t->node_count = nodes;
    for (u32 i = 0; i < nodes; i++)
        t->nodes[i].radius = 0.0f;
    arena->used = scratch;
}

#define LIMB_COLLAR       0.15f
#define LIMB_COLLAR_RADII 1.5f

/* Before the flowers are placed: their stalks end at the faired surface. */
static void fair_radii(tree_t *t, arena_t *arena) {
    u16 *first = ARENA_NEW_N(arena, u16, t->branch_count), *next = ARENA_NEW_N(arena, u16, t->branch_count);
    for (u32 b = 0; b < t->branch_count; b++)
        first[b] = TREE_NO_PARENT;
    for (u32 b = 1; b < t->branch_count; b++) {
        u32 p = t->branches[b].parent;
        next[b] = first[p];
        first[p] = b;
    }
    /* Visit parents first, while each child's base still has its growth
       radius. Replace each discrete pipe demand with a centred smoothstep.
       Near-equal arms use a longer, three-radius shoulder below the fork. */
    for (u32 b = 0; b < t->branch_count; b++) {
        const tree_branch_t *br = &t->branches[b];
        f32 arc[256], area[256];
        ASSERT(br->node_count <= 256);
        arc[0] = 0.0f;
        for (u32 k = 0; k < br->node_count; k++) {
            tree_node_t *n = &t->nodes[br->first_node + k];
            if (k)
                arc[k] = arc[k - 1] + fvec3_length(fvec3_sub(node_pos(t, br->first_node + k),
                                                   node_pos(t, br->first_node + k - 1)));
            f32 root = br->level == 0 ? trunk_flare(n->pos[1]) : 1.0f;
            area[k] = powf(n->radius / root, PIPE_EXP);
        }
        for (u32 c = first[b]; c != TREE_NO_PARENT; c = next[c]) {
            const tree_branch_t *child = &t->branches[c];
            f32 r = t->nodes[child->first_node].radius;
            f32 at = child->attach_u * br->length;
            f32 parent_r;
            branch_at(t, b, at, NULL, &parent_r);
            f32 width = r > 0.6f * parent_r ? 3.0f * r : 2.0f * r;
            f32 demand = powf(r, PIPE_EXP);
            for (u32 k = 0; k < br->node_count; k++) {
                f32 x = f32_clamp((at + 0.5f * width - arc[k]) / width, 0.0f, 1.0f);
                f32 weight = x * x * (3.0f - 2.0f * x);
                area[k] += demand * (weight - (arc[k] <= at + 1e-4f ? 1.0f : 0.0f));
            }
        }
        for (u32 k = 0; k < br->node_count; k++) {
            tree_node_t *n = &t->nodes[br->first_node + k];
            f32 root = br->level == 0 ? trunk_flare(n->pos[1]) : 1.0f;
            n->radius = powf(fmaxf(area[k], 1e-12f), 1.0f / PIPE_EXP) * root;
        }
        if (br->parent != TREE_NO_PARENT) {
            f32 parent_r;
            branch_at(t, br->parent, br->attach_u * t->branches[br->parent].length, NULL, &parent_r);
            f32 length = 1.5f * parent_r;
            for (u32 k = 0; k < br->node_count && arc[k] < length; k++) {
                f32 x = arc[k] / length;
                f32 weight = x * x * (3.0f - 2.0f * x);
                tree_node_t *n = &t->nodes[br->first_node + k];
                f32 cap = parent_r * (0.78f + 0.14f * weight);
                n->radius = fminf(n->radius, cap);
            }
        }
        /* Respect the buried base as well as a 4% bound on coarse, thick
           scaffold rings. Restrict the larger radius, never expose a base
           by growing it back out. Thin-tip taper is unchanged. */
        if (br->level <= 1) {
            for (u32 pass = 0; pass < 2; pass++) {
                for (u32 j = 1; j < br->node_count; j++) {
                    u32 k = pass == 0 ? j : br->node_count - j;
                    tree_node_t *a = &t->nodes[br->first_node + k - 1], *n = a + 1;
                    if (a->radius <= 0.04f || n->radius <= 0.04f || (br->level == 0 && a->pos[1] < 0.4f))
                        continue;
                    a->radius = fminf(a->radius, n->radius * 1.0399f);
                    n->radius = fminf(n->radius, a->radius * 1.0399f);
                }
            }
        }
        /* A limb's collar: the trunk's wood laid over its base swells it by
           LIMB_COLLAR where it leaves, fading over LIMB_COLLAR_RADII of the
           trunk's radius. */
        if (br->level == 1) {
            f32 trunk_r;
            branch_at(t, 0, br->attach_u * t->branches[0].length, NULL, &trunk_r);
            f32 length = LIMB_COLLAR_RADII * trunk_r;
            for (u32 k = 0; k < br->node_count && arc[k] < length; k++) {
                f32 x = arc[k] / length;
                t->nodes[br->first_node + k].radius *= 1.0f + LIMB_COLLAR * (1.0f - x) * (1.0f - x) * (1.0f + 2.0f * x);
            }
        }
    }
}

/* Rotation taking the local frame (x, y, z) into the world; y, z unit and
   orthogonal. */
static void frame_quat(fvec3 y, fvec3 z, f32 q[4]) {
    fvec3 x = fvec3_cross(y, z);
    f32 m00 = x.x, m11 = y.y, m22 = z.z, tr = m00 + m11 + m22;
    f32 qx, qy, qz, qw;
    if (tr > 0.0f) {
        f32 s = sqrtf(tr + 1.0f) * 2.0f;
        qw = 0.25f * s; qx = (y.z - z.y) / s; qy = (z.x - x.z) / s; qz = (x.y - y.x) / s;
    } else if (m00 > m11 && m00 > m22) {
        f32 s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
        qw = (y.z - z.y) / s; qx = 0.25f * s; qy = (y.x + x.y) / s; qz = (z.x + x.z) / s;
    } else if (m11 > m22) {
        f32 s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
        qw = (z.x - x.z) / s; qx = (y.x + x.y) / s; qy = 0.25f * s; qz = (z.y + y.z) / s;
    } else {
        f32 s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
        qw = (x.y - y.x) / s; qx = (z.x + x.z) / s; qy = (z.y + y.z) / s; qz = 0.25f * s;
    }
    f32 n = 1.0f / sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
    q[0] = qx * n; q[1] = qy * n; q[2] = qz * n; q[3] = qw * n;
}

/* The fan tries millions of azimuths. Rotate the nearest of 128 unit
   directions by the residual (at most pi/128); the Taylor remainder of
   either component is below 4e-13, before rounding to a float. */
#define FAN_STEPS 128
static void fan_angle(const gen_t *g, f32 angle, f32 *sn, f32 *cs) {
    const f64 step = 2.0 * PI_F64 / FAN_STEPS;
    int       i    = (int)(angle / step + FAN_STEPS + .5) - FAN_STEPS;
    f64       a = angle - i * step, a2 = a * a;
    f64       sin_a  = a * (1 + a2 * (-1. / 6 + a2 / 120));
    f64       cos_a  = 1 + a2 * (-.5 + a2 / 24);
    f64       sine   = g->sine[(u32)i & (FAN_STEPS - 1)],
              cosine = g->sine[((u32)i + FAN_STEPS / 4) & (FAN_STEPS - 1)];
    *sn              = (f32)(sine * cos_a + cosine * sin_a);
    *cs              = (f32)(cosine * cos_a - sine * sin_a);
}

static fvec3 random_unit(gen_t *g) {
    f32 y = rng_range(&g->rng, -1.0f, 1.0f), a = rng_range(&g->rng, 0.0f, 2.0f * PI_F32), r = sqrtf(1.0f - y * y);
    f32 sn, cs;
    fan_angle(g, a, &sn, &cs);
    return (fvec3){ r * cs, y, r * sn };
}

static tree_instance_t instance(gen_t *g, fvec3 pos, f32 size, fvec3 y, fvec3 z, u32 b, f32 u) {
    tree_instance_t in = { .pos = { pos.x, pos.y, pos.z }, .size = size, .branch = (f32)b,
                           .attach_u = u, .seed = rng_unit(&g->rng) };
    frame_quat(y, z, in.quat);
    return in;
}

/* A direction within UMBEL_SPREAD of the unit axis, at angle a round it,
   tipped down by UMBEL_DROOP: the stalks of an umbel fan out from the spur
   and droop under the flowers' weight. */
#define UMBEL_SPREAD (80.0f * DEG)
#define UMBEL_DROOP  0.3f
static fvec3 umbel_dir(gen_t *g, fvec3 axis, f32 a) {
    f32   c = rng_range(&g->rng, cosf(UMBEL_SPREAD), 0.9f);
    fvec3 n = fvec3_perpendicular(axis), m = fvec3_cross(axis, n);
    f32   sn, cs;
    fan_angle(g, a, &sn, &cs);
    fvec3 d = fvec3_add(
        fvec3_scale(axis, c),
        fvec3_scale(fvec3_add(fvec3_scale(n, cs), fvec3_scale(m, sn)), sqrtf(1.0f - c * c)));
    return fvec3_normalize(fvec3_add(d, (fvec3){ 0.0f, -UMBEL_DROOP, 0.0f }));
}

/* Nothing passes through anything else. Every corolla and bud is a ball and
   every piece of wood a round-ended rod in one table, chained by hashed cell
   (index + 1; 0 ends a chain), and a flower or bud goes only where its own
   ball is clear of them all. A solid is entered in every cell within its
   radius less CLEAR_SMALL of its axis, so a ball of radius R can touch only
   solids entered in the cells within R + CLEAR_SMALL of its centre. */
#define CLEAR_CELL .075f
#define CLEAR_SMALL 0.016f /* the largest corolla's ball: flowers and twigs enter few cells */
/* A corolla's ball, in flower diameters: tree_mesh.c's petals end 0.42 from
   the flower's axis and 0.20 above its centre, and the ball about that
   point of the axis holds all of them. */
#define COROLLA_UP  0.20f
#define COROLLA_OUT 0.42f
#define BUD_BALL    0.5f /* of a bud's length, about its middle */
typedef struct tree_clear_solid {
    fvec3 a, d; /* the axis runs from a to a + d; d is zero for a ball */
    f32   inv;  /* 1 / d.d for a rod; a head ball carries -(instance index + 1) */
    f32   r;
    u32   next;
} solid_t;
STATIC_ASSERT(sizeof(solid_t) == TREE_CLEAR_SOLID_BYTES, "tree.h sizes the arena by this");
typedef tree_clearance_t clear_t;

static i32 clear_cell(f32 x) {
    return (i32)floorf(x * (1.0f / CLEAR_CELL));
}

static u32 clear_bucket(i32 x, i32 y, i32 z) {
    /* Wrap a 64 x 32 x 128 lattice in contiguous 2 x 2 x 2 blocks.
       Aliases add candidates; the distance test still uses world positions. */
    STATIC_ASSERT(TREE_CLEAR_BUCKETS == 64u * 32u * 128u, "wrapped clearance grid");
    u32 a = (u32)x & 63u, b = (u32)y & 31u, c = (u32)z & 127u;
    return ((a >> 1) << 13) | ((b >> 1) << 9) | ((c >> 1) << 3) | ((a & 1) << 2) | ((b & 1) << 1) |
           (c & 1);
}

static void clear_add(clear_t *h, fvec3 a, fvec3 d, f32 r) {
    f32 reach = fmaxf(r - CLEAR_SMALL, 0.0f), dd = fvec3_dot(d, d);
    if (dd == 0 && reach == 0) {
        u32 *head = &h->head[clear_bucket(clear_cell(a.x), clear_cell(a.y), clear_cell(a.z))];
        ASSERT(h->count < TREE_CLEAR_SOLIDS);
        h->solids[h->count] = (solid_t){ .a = a, .r = r, .next = *head };
        *head               = ++h->count;
        return;
    }
    for (i32 x = clear_cell(a.x + fminf(d.x, 0.0f) - reach); x <= clear_cell(a.x + fmaxf(d.x, 0.0f) + reach); x++) {
        for (i32 y = clear_cell(a.y + fminf(d.y, 0.0f) - reach); y <= clear_cell(a.y + fmaxf(d.y, 0.0f) + reach); y++) {
            for (i32 z = clear_cell(a.z + fminf(d.z, 0.0f) - reach); z <= clear_cell(a.z + fmaxf(d.z, 0.0f) + reach); z++) {
                ASSERT(h->count < TREE_CLEAR_SOLIDS);
                u32 *head = &h->head[clear_bucket(x, y, z)];
                h->solids[h->count] = (solid_t){ a, d, dd > 0.0f ? 1.0f / dd : 0.0f, r, *head };
                *head = ++h->count;
            }
        }
    }
}

static bool touches(const solid_t *o, fvec3 c, f32 r) {
    f32 px = c.x - o->a.x, py = c.y - o->a.y, pz = c.z - o->a.z;
    if (o->inv > 0.0f) {
        f32 t  = (px * o->d.x + py * o->d.y + pz * o->d.z) * o->inv;
        t      = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        px    -= o->d.x * t;
        py    -= o->d.y * t;
        pz    -= o->d.z * t;
    }
    return px * px + py * py + pz * pz < (r + o->r) * (r + o->r);
}

/* Whether the ball of radius r at c touches nothing in the table. Plain
   arithmetic: this is where the tree's build spends its time. */
static bool clear_at(clear_t *h, fvec3 c, f32 r) {
    for (u32 i = 0; i < 8 && h->last[i]; i++) {
        if (touches(&h->solids[h->last[i] - 1], c, r)) {
            u32 id     = h->last[i];
            h->last[i] = h->last[0];
            h->last[0] = id;
            return false;
        }
    }
    /* The largest query radius is 32 mm, less than half a cell. Visit the
       home cell first, then up to one neighbour per axis. */
    f32 reach = r + CLEAR_SMALL;
    i32 x0 = clear_cell(c.x), y0 = clear_cell(c.y), z0 = clear_cell(c.z);
    i32 nx = clear_cell(c.x + reach) - clear_cell(c.x - reach);
    i32 ny = clear_cell(c.y + reach) - clear_cell(c.y - reach);
    i32 nz = clear_cell(c.z + reach) - clear_cell(c.z - reach);
    i32 dx = clear_cell(c.x - reach) == x0 ? 1 : -1;
    i32 dy = clear_cell(c.y - reach) == y0 ? 1 : -1;
    i32 dz = clear_cell(c.z - reach) == z0 ? 1 : -1;
    for (i32 ix = 0; ix <= nx; ix++) {
        i32 x = x0 + ix * dx;
        for (i32 iy = 0; iy <= ny; iy++) {
            i32 y = y0 + iy * dy;
            for (i32 iz = 0; iz <= nz; iz++) {
                i32 z = z0 + iz * dz;
                for (u32 i = h->head[clear_bucket(x, y, z)]; i != 0; i = h->solids[i - 1].next) {
                    const solid_t *o = &h->solids[i - 1];
                    if (touches(o, c, r)) {
                        memmove(h->last + 1, h->last, sizeof h->last - sizeof h->last[0]);
                        h->last[0] = i;
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

/* Enters the wood that flowers can reach (the trunk ends below them all). */
static void clear_add_wood(clear_t *h, const tree_t *t) {
    for (u32 b = 1; b < t->branch_count; b++) {
        const tree_branch_t *br = &t->branches[b];
        for (u32 k = 1; k < br->node_count; k++) {
            const tree_node_t *n = &t->nodes[br->first_node + k];
            fvec3 a = node_pos(t, br->first_node + k - 1), d = fvec3_sub(node_pos(t, br->first_node + k), a);
            f32   r = fmaxf(n[-1].radius, n->radius);
            if (a.y + fmaxf(d.y, 0.0f) + r > PRUNE_LAWN_M - PRUNE_TRAIL_M - 0.05f)
                clear_add(h, a, d, r);
        }
    }
}

/* One small young bronze leaf at most flowering shoot tips. Its blade is
   entered as a rod (tree_mesh.c's leaf: 0.3 to 1.3 sizes along its z, 0.45
   wide), so flowers and buds keep off it. */
static void add_leaves(gen_t *g, clear_t *clear) {
    tree_t *t = g->t;
    for (u32 b = 0; b < t->branch_count; b++) {
        const tree_branch_t *br = &t->branches[b];
        if (br->level < 3 || rng_unit(&g->rng) > 0.6f)
            continue;
        u32 n    = 1;
        f32 spin = rng_range(&g->rng, 0.0f, 2.0f * PI_F32);
        for (u32 k = 0; k < n && t->leaf_count < TREE_MAX_LEAVES; k++) {
            f32   s = fmaxf(br->length - rng_range(&g->rng, 0.0f, 0.025f), 0.0f);
            fvec3 tan;
            fvec3 p = branch_at(t, b, s, &tan, NULL);
            spin += (144.0f + rng_range(&g->rng, -25.0f, 25.0f)) * DEG;
            fvec3 side = fvec3_rotate(fvec3_perpendicular(tan), tan, spin);
            f32   ang  = rng_range(&g->rng, 25.0f, 60.0f) * DEG;
            fvec3 z    = fvec3_normalize(fvec3_add(fvec3_scale(tan, cosf(ang)), fvec3_scale(side, sinf(ang))));
            if (below_bloom_floor(p))
                continue;
            fvec3 y = fvec3_sub(UP, fvec3_scale(z, z.y));
            y = fvec3_length(y) > 1e-3f ? fvec3_normalize(y) : fvec3_perpendicular(z);
            y = fvec3_rotate(y, z, rng_range(&g->rng, -0.5f, 0.5f));
            f32 size = rng_range(&g->rng, 0.025f, 0.04f);
            clear_add(clear, fvec3_add(p, fvec3_scale(z, 0.45f * size)), fvec3_scale(z, 0.7f * size), 0.23f * size);
            t->leaves[t->leaf_count++] = instance(g, p, size, y, z, b, s / br->length);
        }
    }
}

static fvec3 instance_axis(const tree_instance_t *in, fvec3 local) {
    fvec3 q = {in->quat[0], in->quat[1], in->quat[2]};
    fvec3 d = fvec3_scale(fvec3_cross(q, local), 2.0f);
    return fvec3_add(local, fvec3_add(fvec3_scale(d, in->quat[3]), fvec3_cross(q, d)));
}

/* Single-cell reservations can move after the original umbels have filled. */
static u32 *ball_bucket(clear_t *h, fvec3 p) {
    return &h->head[clear_bucket(clear_cell(p.x), clear_cell(p.y), clear_cell(p.z))];
}

static void remove_ball(clear_t *h, u32 id) {
    solid_t *ball = &h->solids[id];
    u32     *link = ball_bucket(h, ball->a);
    while (*link != id + 1)
        link = &h->solids[*link - 1].next;
    *link = ball->next;
    memset(h->last, 0, sizeof h->last);
}

static void put_ball(clear_t *h, u32 id, fvec3 at, f32 radius, u32 index) {
    u32 *head     = ball_bucket(h, at);
    h->solids[id] = (solid_t){ .a = at, .r = radius, .inv = -(f32)(index + 1), .next = *head };
    *head         = id + 1;
}

static void seat_head(tree_instance_t *in, fvec3 at, fvec3 dir) {
    fvec3 z      = instance_axis(in, (fvec3){ 0, 0, 1 });
    fvec3 across = fvec3_sub(z, fvec3_scale(dir, fvec3_dot(z, dir)));
    frame_quat(dir, fvec3_length(across) > .0001f ? fvec3_normalize(across) : fvec3_perpendicular(dir), in->quat);
    in->pos[0] = at.x;
    in->pos[1] = at.y;
    in->pos[2] = at.z;
}

/* The short, unopened buds reserve space while the umbels are populated.
   When their stalks extend, try their original ray first, then fan about
   their scar into free space. A bud ball occupies exactly one hash cell. */
static void extend_buds(gen_t *g, clear_t *clear) {
    tree_t *t    = g->t;
    u32     kept = 0;
    for (u32 i = 0; i < t->bud_count; i++) {
        tree_instance_t in = t->buds[i];
        u32             id = (u32)in.sky;
        remove_ball(clear, id);
        fvec3 face = instance_axis(&in, UP), dir = face;
        fvec3 scar = { in.pos[0], in.pos[1], in.pos[2] };
        f32   size = in.size;
        for (u32 k = 0; k < 512; k++) {
            if (k) {
                fvec3 ray = random_unit(g);
                dir = k < 48 ? fvec3_normalize(fvec3_add(face, fvec3_scale(ray, .04f * k))) : ray;
                if (k >= 96)
                    size = rng_range(&g->rng, .010f, .014f);
            }
            fvec3 at   = fvec3_add(scar, fvec3_scale(dir, TREE_BUD_STALK * size));
            fvec3 ball = fvec3_add(at, fvec3_scale(dir, .5f * size));
            if (below_bloom_floor(at) || !clear_at(clear, ball, BUD_BALL * size))
                continue;
            put_ball(clear, id, ball, BUD_BALL * size, TREE_MAX_BLOSSOMS + kept);
            if (k)
                seat_head(&in, at, dir);
            else {
                in.pos[0] = at.x;
                in.pos[1] = at.y;
                in.pos[2] = at.z;
            }
            in.size         = size;
            t->buds[kept++] = in;
            break;
        }
    }
    t->bud_count = kept;
}

static fvec3 head_position(const tree_instance_t *in) {
    return (fvec3){ in->pos[0], in->pos[1], in->pos[2] };
}

/* In the common reservation table, bud indices follow the open-flower capacity. */
static tree_instance_t *reserved_head(tree_t *tree, u32 id) {
    return id < TREE_MAX_BLOSSOMS ? &tree->blossoms[id] : &tree->buds[id - TREE_MAX_BLOSSOMS];
}

/* Try k at a new pose for a head, given a copy of its pose: roll it about
   its stalk (the first six tries of a roll), or aim a new ray from its scar
   and, from the fourth try, shorten it. Only arithmetic and draws from
   g->rng, so the page can replay the try that the search chose. False for
   a roll, which keeps the head's ball; else *ball is the new ball's centre. */
static bool try_head(gen_t *g, tree_instance_t *c, bool bud, u32 k, bool roll, fvec3 *ball) {
    if (roll && k <= 6) {
        /* Roll about the stalk in the flower's own frame. Five petals
           repeat every 72 degrees; try the opposite gap, then either side. */
        static const f32 sn[] = { .30901699f, .15643447f,  -.15643447f,
                                  .23344536f, -.23344536f, .07845910f };
        static const f32 cs[] = { .95105652f, .98768834f, .98768834f,
                                  .97236992f, .97236992f, .99691733f };
        f32 q[4], a = cs[k - 1], b = sn[k - 1];
        memcpy(q, c->quat, sizeof q);
        /* Right-multiply by the local y rotation, using its half angle. */
        c->quat[0] = a * q[0] - b * q[2];
        c->quat[1] = a * q[1] + b * q[3];
        c->quat[2] = a * q[2] + b * q[0];
        c->quat[3] = a * q[3] - b * q[1];
        return false;
    }
    f32   stalk = bud ? TREE_BUD_STALK : TREE_FLOWER_STALK, lift = bud ? .5f : COROLLA_UP;
    f32   min_size = bud ? .010f : .030f;
    fvec3 face = instance_axis(c, UP);
    fvec3 scar = fvec3_sub(head_position(c), fvec3_scale(face, stalk * c->size));
    fvec3 ray  = random_unit(g);
    fvec3 dir  = k < 16 ? fvec3_normalize(fvec3_add(face, fvec3_scale(ray, .06f * k))) : ray;
    if (k >= 4) {
        c->size = k % 4 ? rng_range(&g->rng, min_size, c->size) : min_size;
        if (k % 3)
            dir = fvec3_normalize(fvec3_add(face, fvec3_scale(ray, .04f * (1 + k % 12))));
    }
    fvec3 at = fvec3_add(scar, fvec3_scale(dir, stalk * c->size));
    *ball    = fvec3_add(at, fvec3_scale(dir, lift * c->size));
    seat_head(c, at, dir);
    return true;
}

#ifdef CRESCENTS_GENERATE_STALKS
/* tools/bake_stalks.c records the search's choices and checks their replay. */
tree_t *stalk_bake_begin(const tree_t *tree, u32 rng);
void    stalk_bake_step(u32 step, u32 head);
u32     stalk_bake_steps(const u16 **steps, const u32 **heads);
void    stalk_bake_end(const tree_t *searched, const tree_t *replayed);
#endif

#if defined(CRESCENTS_BAKED_STALKS) || defined(CRESCENTS_GENERATE_STALKS)
/* Replay the search's redirects. Each step holds the tries it made, then
   whether it rolled and whether the head moved (tries << 2 | roll << 1 |
   moved); each moved head's reservation index follows in heads. The tries
   before the chosen one only advance the generator by their draws in
   try_head: none for a roll, two for a ray and one for a drawn size. */
static void replay_stalks(gen_t *g, const u16 *steps, u32 count, const u32 *heads) {
    for (u32 s = 0; s < count; s++) {
        u32  tries = steps[s] >> 2u;
        bool roll = steps[s] & 2u, moved = steps[s] & 1u;
        for (u32 k = 1; k < tries + !moved; k++)
            for (u32 n = roll && k <= 6 ? 0 : k >= 4 && k % 4 ? 3 : 2; n > 0; n--)
                rng_next(&g->rng);
        if (moved) {
            fvec3 ball;
            u32   id = *heads++;
            try_head(g, reserved_head(g->t, id), id >= TREE_MAX_BLOSSOMS, tries, roll, &ball);
        }
    }
}
#endif

#ifdef CRESCENTS_BAKED_STALKS
#include "tree_stalks.h"

static void uncross_stalks(gen_t *g, clear_t *h, arena_t *arena) {
    (void)h;
    (void)arena;
    ASSERT(g->t->blossom_count == STALK_BLOSSOMS && g->t->bud_count == STALK_BUDS &&
           g->rng == STALK_RNG);
    replay_stalks(g, STALK_STEPS, sizeof STALK_STEPS / sizeof STALK_STEPS[0], STALK_HEADS);
}
#else
/* A 1/32-diameter cell is about a millimetre on the tree. Row bits
   cover the actual petal cut, with successively wider bands for a stalk's
   thickness and for relative motion on different twigs. Build once. */
#define PETAL_GRID 40
#define PETAL_BANDS 7
typedef struct {
    u64 row[PETAL_BANDS][PETAL_GRID][PETAL_GRID];
} petal_grid_t;

static void fill_petal_grid(petal_grid_t *g, const tree_element_vertex_t *mesh) {
    memset(g, 0, sizeof *g);
    for (u32 i = 0; i < TREE_FLOWER_PETAL_VERTICES; i += 3) {
        const tree_element_vertex_t *v = mesh + i;
        for (int j = 0; j <= 96; j++)
            for (int k = 0; k <= 96 - j; k++) {
                f32 a = (f32)j / 96, b = (f32)k / 96, c = 1 - a - b;
                f32 u = a * v[0].uv[0] + b * v[1].uv[0] + c * v[2].uv[0];
                f32 y = a * v[0].uv[1] + b * v[1].uv[1] + c * v[2].uv[1], lo, hi;
                tree_petal_outline(y, &lo, &hi);
                if (fabsf(2 * u - 1) > hi || fabsf(2 * u - 1) < lo)
                    continue;
                int pos[3];
                for (int l = 0; l < 3; l++)
                    pos[l] =
                        (int)((a * v[0].pos[l] + b * v[1].pos[l] + c * v[2].pos[l] + .625f) * 32);
                g->row[0][pos[0]][pos[1]] |= (u64)1 << pos[2];
            }
    }
    for (u32 band = 1; band < PETAL_BANDS; band++)
        for (u32 x = 1; x + 1 < PETAL_GRID; x++)
            for (u32 y = 1; y + 1 < PETAL_GRID; y++) {
                u64 bits = 0;
                for (u32 i = x - 1; i <= x + 1; i++)
                    for (u32 j = y - 1; j <= y + 1; j++)
                        bits |= g->row[band - 1][i][j];
                g->row[band][x][y] = bits | (bits << 1) | (bits >> 1);
            }
}

/* Walk a stalk through the visible cut of a neighbouring corolla. */
static bool cuts_corolla(fvec3 root, fvec3 tip, const tree_instance_t *flower,
                         const petal_grid_t *grid, u32 clearance) {
    fvec3 axis = fvec3_sub(tip, root), rel = fvec3_sub(root, head_position(flower));
    tree_instance_t inverse  = *flower;
    inverse.quat[3]         *= -1;
    fvec3 p                  = fvec3_scale(instance_axis(&inverse, rel), 1 / flower->size);
    fvec3 d                  = fvec3_scale(instance_axis(&inverse, axis), 1 / flower->size);
    /* The highest petal corner is at y=.275. Walk the clipped shaft more
       finely when only the undilated petal cells guard the contact. */
    f32 pad = (clearance + 1) / 32.0f;
    f32 low = TREE_FLOWER_BASE - pad, high = .28f + pad;
    if (fminf(p.y, p.y + d.y) > high || fmaxf(p.y, p.y + d.y) < low)
        return false;
    int steps = clearance ? 24 : 96;
    int first = 0, last = steps;
    if (fabsf(d.y) > .01f) {
        f32 lo = (low - p.y) * (steps / d.y), hi = (high - p.y) * (steps / d.y);
        first = (int)fmaxf(0, fminf(lo, hi));
        last  = (int)fminf(steps, fmaxf(lo, hi) + 1);
    }
    int stride = clearance >= 2 ? 3 : clearance ? 2 : 1;
    for (int k = first; k <= last; k += stride) {
        fvec3 a = fvec3_add(p, fvec3_scale(d, (f32)k / steps));
        int   x = (int)((a.x + .625f) * 32);
        int   y = (int)((a.y + .625f) * 32);
        int   z = (int)((a.z + .625f) * 32);
        if ((unsigned)x < PETAL_GRID && (unsigned)y < PETAL_GRID && (unsigned)z < PETAL_GRID &&
            (grid->row[clearance][x][y] & ((u64)1 << z)))
            return true;
    }
    return false;
}

/* A ball query can discard a whole stalk before transforming it into
   petal space. The projecting factor is constant along a candidate ray. */
static bool near_shaft(fvec3 root, fvec3 ray, f32 inv_len2, fvec3 centre, f32 radius) {
    fvec3 rel = fvec3_sub(centre, root);
    f32   t   = f32_clamp(fvec3_dot(ray, rel) * inv_len2, 0, 1);
    fvec3 d   = fvec3_sub(rel, fvec3_scale(ray, t));
    return fvec3_dot(d, d) <= radius * radius;
}

static u32 petal_band(u32 cells, const tree_instance_t *a, const tree_instance_t *b) {
    /* Different branches can move relative to each other as well as nod. */
    return cells && a->branch != b->branch ? cells + 4 : cells;
}

static u32 crosses_head(const tree_t *tree, const clear_t *h, u32 id, const tree_instance_t *flower,
                        const petal_grid_t *grid, u32 clearance, bool incoming) {
    fvec3 face = instance_axis(flower, UP), p = head_position(flower);
    bool  source_bud = h->solids[id].inv <= -(f32)(TREE_MAX_BLOSSOMS + 1);
    fvec3 scar       = fvec3_sub(
        p, fvec3_scale(face, (source_bud ? TREE_BUD_STALK : TREE_FLOWER_STALK) * flower->size));
    fvec3 tip = source_bud ? p : fvec3_add(p, fvec3_scale(face, TREE_FLOWER_BASE * flower->size));
    /* Search from the shaft midpoint (at most 15 mm from either end), or
       from the flower centre for incoming shafts (a scar can be 40 mm
       from its reservation). Include the petal radius and a wind margin. */
    fvec3 mid   = incoming ? p : fvec3_scale(fvec3_add(scar, tip), .5f);
    f32   reach    = incoming ? .063f : .041f;
    fvec3 ray      = fvec3_sub(tip, scar);
    f32   inv_len2 = 1.0f / fvec3_dot(ray, ray);
    fvec3 centre   = fvec3_add(p, fvec3_scale(face, COROLLA_UP * flower->size));
    for (i32 x = clear_cell(mid.x - reach); x <= clear_cell(mid.x + reach); x++)
        for (i32 y = clear_cell(mid.y - reach); y <= clear_cell(mid.y + reach); y++)
            for (i32 z = clear_cell(mid.z - reach); z <= clear_cell(mid.z + reach); z++)
                for (u32 n = h->head[clear_bucket(x, y, z)]; n > h->fixed_count; n = h->solids[n - 1].next) {
                    const solid_t *ball = &h->solids[n - 1];
                    if (n == id + 1 || ball->inv >= 0 || fabsf(mid.x - ball->a.x) > reach ||
                        fabsf(mid.y - ball->a.y) > reach || fabsf(mid.z - ball->a.z) > reach)
                        continue;
                    u32  j   = (u32)(-ball->inv) - 1;
                    bool bud = j >= TREE_MAX_BLOSSOMS;
                    if (!incoming) {
                        if (bud)
                            continue;
                        u32 band = petal_band(clearance, flower, &tree->blossoms[j]);
                        /* sqrt(3)/32 bounds a petal voxel diagonal. The initial
                           reservation may sit 0.30 mm outward of the drawn head. */
                        f32 radius = ball->r * (1 + (band + 1) * (.0542f / COROLLA_OUT)) + .00031f;
                        if (near_shaft(scar, ray, inv_len2, ball->a, radius) &&
                            cuts_corolla(scar, tip, &tree->blossoms[j], grid, band))
                            return j + 1;
                    } else {
                        const tree_instance_t *other =
                            bud ? &tree->buds[j - TREE_MAX_BLOSSOMS] : &tree->blossoms[j];
                        fvec3 a = head_position(other),
                              d = fvec3_scale(instance_axis(other, UP), other->size);
                        fvec3 root =
                            fvec3_sub(a, fvec3_scale(d, bud ? TREE_BUD_STALK : TREE_FLOWER_STALK));
                        fvec3 end = bud ? a : fvec3_add(a, fvec3_scale(d, TREE_FLOWER_BASE));
                        fvec3 shaft  = fvec3_sub(end, root);
                        u32   band   = petal_band(clearance, flower, other);
                        f32   radius = (COROLLA_OUT + (band + 1) * .0542f) * flower->size;
                        if (near_shaft(root, shaft, 1.0f / fvec3_dot(shaft, shaft), centre,
                                       radius) &&
                            cuts_corolla(root, end, flower, grid, band))
                            return j + 1;
                    }
                }
    return 0;
}

/* Protect the particular stem/head pair throughout the search, even when
   a tightly packed site has to use a narrower band for other neighbours. */
static bool pair_touch(const tree_instance_t *stem, bool bud, const tree_instance_t *flower,
                       const petal_grid_t *grid, u32 band) {
    fvec3 axis = fvec3_scale(instance_axis(stem, UP), stem->size), p = head_position(stem);
    fvec3 root = fvec3_sub(p, fvec3_scale(axis, bud ? TREE_BUD_STALK : TREE_FLOWER_STALK));
    fvec3 tip  = bud ? p : fvec3_add(p, fvec3_scale(axis, TREE_FLOWER_BASE));
    return cuts_corolla(root, tip, flower, grid, petal_band(band, stem, flower));
}

/* Re-aim rays whose neighbours enter the clearance band. Both directions
   are checked before moving it, so moving a corolla cannot strand it across
   a previously clear stalk. Both heads stay on their original scars. */
static bool redirect_head(gen_t *g, clear_t *h, u32 i, const petal_grid_t *grid, u32 clearance,
                          bool roll, const tree_instance_t *other, bool bud) {
    bool             source_bud = i >= TREE_MAX_BLOSSOMS;
    tree_instance_t *in         = reserved_head(g->t, i);
    f32              radius     = source_bud ? BUD_BALL : COROLLA_OUT;
    u32              id         = (u32)in->sky;
    solid_t          old        = h->solids[id];
    remove_ball(h, id);
    u32 attempts = clearance == 2 ? 20u : clearance ? 40u : 512u, k = 1;
    for (; k <= attempts; k++) {
        tree_instance_t candidate = *in;
        fvec3           ball      = old.a;
        if (try_head(g, &candidate, source_bud, k, roll, &ball) &&
            (below_bloom_floor(head_position(&candidate)) ||
             !clear_at(h, ball, radius * candidate.size)))
            continue;
        if (roll ? pair_touch(other, bud, &candidate, grid, clearance)
                 : pair_touch(&candidate, source_bud, other, grid, clearance))
            continue;
        /* Early choices keep the wider wind margin; the tightest sites
           get a second visit before side is filled with canopy light. */
        u32 guard = k <= 12 ? 2 : clearance ? 1 : 0;
        if ((!(roll && k <= 6) && crosses_head(g->t, h, id, &candidate, grid, guard, false)) ||
            (!source_bud && crosses_head(g->t, h, id, &candidate, grid, guard, true)))
            continue;
        if (!guard)
            candidate.side = 1;
        *in = candidate;
        old = (solid_t){ .a = ball, .r = radius * in->size };
        break;
    }
    put_ball(h, id, old.a, old.r, i);
    bool moved = k <= attempts;
#ifdef CRESCENTS_GENERATE_STALKS
    stalk_bake_step((moved ? k : attempts) << 2u | (u32)roll << 1u | moved, i);
#endif
    return moved;
}

static bool separate_pair(gen_t *g, clear_t *h, const petal_grid_t *grid, u32 source, u32 target,
                          u32 band) {
    bool                   bud  = source >= TREE_MAX_BLOSSOMS;
    const tree_instance_t *stem = reserved_head(g->t, source);
    /* A tight bud can steer on its own narrow stalk. For two flowers try
       rolling the obstructing corolla before moving either stalk. */
    if (bud && redirect_head(g, h, source, grid, band, false, &g->t->blossoms[target], false))
        return true;
    return redirect_head(g, h, target, grid, band, true, stem, bud) ||
           (!bud && redirect_head(g, h, source, grid, band, false, &g->t->blossoms[target], false));
}

static void uncross_stalks(gen_t *g, clear_t *h, arena_t *arena) {
    tree_element_vertex_t *mesh = ARENA_NEW_N(arena, tree_element_vertex_t, TREE_FLOWER_VERTICES);
    tree_flower_mesh(mesh);
    petal_grid_t *grid = ARENA_NEW(arena, petal_grid_t);
    fill_petal_grid(grid, mesh);
    for (u32 i = 0; i < g->t->blossom_count + g->t->bud_count; i++) {
        bool             bud = i >= g->t->blossom_count;
        tree_instance_t *in  = bud ? &g->t->buds[i - g->t->blossom_count] : &g->t->blossoms[i];
        for (int clearance = 2, tries = 0; clearance >= 0 && tries < 12; clearance--, tries++) {
            u32 hit = crosses_head(g->t, h, (u32)in->sky, in, grid, clearance, false);
            if (!hit)
                break;
            u32 source = bud ? TREE_MAX_BLOSSOMS + i - g->t->blossom_count : i;
            if (separate_pair(g, h, grid, source, hit - 1, clearance))
                clearance++; /* recheck the new ray or the space freed by the moved corolla */
            else if (clearance == 1)
                in->side = 1;
        }
    }
    /* If the one-cell wind margin failed, earlier shafts or their targets
       may now have more room. Recheck only those exceptional sites. */
    for (u32 i = 0; i < g->t->blossom_count + g->t->bud_count; i++) {
        bool             bud = i >= g->t->blossom_count;
        tree_instance_t *in  = bud ? &g->t->buds[i - g->t->blossom_count] : &g->t->blossoms[i];
        if (in->side == 0)
            continue;
        u32 id = bud ? TREE_MAX_BLOSSOMS + i - g->t->blossom_count : i;
        for (int incoming = 0; incoming <= !bud; incoming++) {
            for (int tries = 0; tries < 4; tries++) {
                u32 hit = crosses_head(g->t, h, (u32)in->sky, in, grid, 1, incoming);
                if (!hit)
                    break;
                u32 source = incoming ? hit - 1 : id, target = incoming ? id : hit - 1;
                if (!separate_pair(g, h, grid, source, target, 1)) {
                    bool                   is_bud = source >= TREE_MAX_BLOSSOMS;
                    const tree_instance_t *stem   = reserved_head(g->t, source);
                    if (!pair_touch(stem, is_bud, &g->t->blossoms[target], grid, 0) ||
                        !separate_pair(g, h, grid, source, target, 0))
                        break;
                }
            }
        }
    }
}
#endif

#define BARE_STRETCH_M 0.12f /* a twig flowers or is bare in stretches this long */
#define BARE_SHARE 0.15f     /* of them bare */
#define INNER_SPURS 0.65f    /* the share of spurs kept deep in the crown */
#define LIT_EXTRA 7.0f       /* more flowers to an umbel at the crown's lit ends */

/* Umbels along older laterals as well as the twigs: open flowers and
   often a bud on stalks that all leave one point just inside the bark
   (cherry flower buds sit on the wood itself), so every stalk ends in its
   branch. A flower or bud that would touch wood, a leaf, another flower or
   a bud tries other directions and is left out when none is free. The
   leaves go in first. */
static void prepare_bloom(tree_growth_t *growth, tree_t *tree, arena_t *arena) {
    *growth = (tree_growth_t){ .tree = tree, .scratch = arena->used };
    f64 *sine = ARENA_NEW_N(arena, f64, FAN_STEPS);
    for (u32 i = 0; i < FAN_STEPS; i++)
        sine[i] = sin(i * (2.0 * PI_F64 / FAN_STEPS));
    growth->sine = sine;
    clear_t *clear = &growth->clearance;
    clear->head = ARENA_NEW_N(arena, u32, TREE_CLEAR_BUCKETS);
    clear->solids = ARENA_NEW_N(arena, solid_t, TREE_CLEAR_SOLIDS);
    gen_t gen = { .t = tree, .rng = 0x6A09E667u, .sine = sine };
    clear_add_wood(clear, tree);
    add_leaves(&gen, clear);
    clear->fixed_count = clear->count;
    growth->rng = gen.rng;
}

void tree_grow_bloom(tree_growth_t *growth) {
    tree_t *t = growth->tree;
    gen_t gen = { .t = t, .rng = growth->rng, .sine = growth->sine };
    gen_t *g = &gen;
    clear_t *clear = &growth->clearance;
    u32 batch = (t->branch_count + TREE_BLOOM_STEPS - 1) / TREE_BLOOM_STEPS;
    u32 end = growth->next_branch + batch;
    if (end > t->branch_count)
        end = t->branch_count;
    for (u32 b = growth->next_branch; b < end; b++) {
        const tree_branch_t *br = &t->branches[b];
        if (br->level < 1)
            continue;
        f32 spin = rng_range(&g->rng, 0.0f, 2.0f * PI_F32);
        static const f32 start[TREE_MAX_LEVELS] = { [1] = 0.75f, [2] = 0.45f, [3] = 0.08f, [4] = 0.0f };
        static const f32 gap[TREE_MAX_LEVELS]   = { [1] = 0.014f, [2] = 0.014f, [3] = 0.010f, [4] = 0.008f };
        for (f32 s = 0.015f + start[br->level] * br->length; s < br->length;
             s += gap[br->level] * rng_range(&g->rng, 0.8f, 1.2f)) {
            spin += (144.0f + rng_range(&g->rng, -25.0f, 25.0f)) * DEG;
            fvec3 tan;
            f32   r;
            fvec3 p    = branch_at(t, b, s, &tan, &r);
            /* Bare lengths between the flowering spurs, and fewer spurs deep
               inside the crown than at its lit ends. */
            u32 h = (b + 1u) * 2654435761u ^ (u32)(s / BARE_STRETCH_M) * 2246822519u;
            h = (h ^ (h >> 15)) * 0x2c1b3c6du;
            if (random_fraction(h ^ (h >> 12)) < BARE_SHARE)
                continue;
            f32 lit = f32_clamp((sqrtf(crown_q(p)) - 0.45f) / 0.45f, 0.0f, 1.0f);
            if (rng_unit(&g->rng) > INNER_SPURS + (1.0f - INNER_SPURS) * lit)
                continue;
            fvec3 side = fvec3_rotate(fvec3_perpendicular(tan), tan, spin);
            fvec3 axis = fvec3_normalize(fvec3_add(side, fvec3_scale(outward(p), 0.3f)));
            fvec3 spur = fvec3_add(p, fvec3_scale(side, 0.85f * r));
            /* The packing site uses the mean branch radius. Seat the common
               scar inside even the flat faces of the four-sided twigs. */
            fvec3 scar = fvec3_sub(spur, fvec3_scale(side, 0.00030f));
            f32   u    = s / br->length;
            f32 fullness = rng_unit(&g->rng);
            /* Fuller corymbs on the lit outer sprays. */
            u32 n = 4u + (u32)(fullness * fullness * 5.0f + LIT_EXTRA * lit);
            f32 fan = rng_range(&g->rng, 0.0f, 2.0f * PI_F32);
            /* Stop after five consecutive misses. */
            for (u32 k = 0, missed = 0; k < n && missed < 5 && t->blossom_count < TREE_MAX_BLOSSOMS; k++) {
                /* Full bloom: most corollas are fully open, a few smaller. */
                f32 size = 0.030f + 0.008f * powf(rng_unit(&g->rng), 0.3f);
                missed++;
                for (u32 attempt = 0; attempt < 4; attempt++) {
                    fvec3 dir = umbel_dir(g, axis, attempt ? rng_range(&g->rng, 0.0f, 2.0f * PI_F32)
                                                           : fan + 2.0f * PI_F32 * ((f32)k + rng_range(&g->rng, -0.1f, 0.1f)) / (f32)n);
                    /* Flowers open slightly towards the crown's sides, still
                       within about 15 degrees of the umbel's ray. Its stalk,
                       including its throat, runs straight back to the spur. */
                    fvec3 face = fvec3_add(dir, fvec3_scale(random_unit(g), 0.08f));
                    face.y *= 0.7f;
                    face = fvec3_normalize(face);
                    fvec3 c    = fvec3_add(spur, fvec3_scale(face, TREE_FLOWER_STALK * size));
                    fvec3 ball = fvec3_add(c, fvec3_scale(face, COROLLA_UP * size));
                    if (below_bloom_floor(c) || !clear_at(clear, ball, COROLLA_OUT * size))
                        continue;
                    clear_add(clear, ball, (fvec3){ 0 }, COROLLA_OUT * size);
                    fvec3 z = fvec3_rotate(fvec3_perpendicular(face), face, rng_range(&g->rng, 0.0f, 2.0f * PI_F32));
                    fvec3 at = fvec3_add(scar, fvec3_scale(face, TREE_FLOWER_STALK * size));
                    tree_instance_t blossom = instance(g, at, size, face, z, b, u);
                    blossom.sky = (f32)(clear->count - 1); /* reservation until uncross_stalks */
                    clear->solids[clear->count - 1].inv = -(f32)(t->blossom_count + 1);
                    t->blossoms[t->blossom_count++] = blossom;
                    missed = 0;
                    break;
                }
            }
            /* Reserve an unopened bud near the scar before extending its stalk. */
            if (rng_unit(&g->rng) < 0.6f && t->bud_count < TREE_MAX_BUDS) {
                for (u32 attempt = 0; attempt < 4; attempt++) {
                    fvec3 dir  = umbel_dir(g, axis, rng_range(&g->rng, 0.0f, 2.0f * PI_F32));
                    f32   size = rng_range(&g->rng, 0.010f, 0.014f);
                    fvec3 c    = fvec3_add(spur, fvec3_scale(dir, size));
                    fvec3 ball = fvec3_add(c, fvec3_scale(dir, 0.5f * size));
                    if (below_bloom_floor(c) || !clear_at(clear, ball, BUD_BALL * size))
                        continue;
                    clear_add(clear, ball, (fvec3){ 0 }, BUD_BALL * size);
                    fvec3 z = fvec3_rotate(fvec3_perpendicular(dir), dir, rng_range(&g->rng, 0.0f, 2.0f * PI_F32));
                    tree_instance_t bud = instance(g, scar, size, dir, z, b, u);
                    bud.sky = (f32)(clear->count - 1); /* reservation, until extend_buds */
                    t->buds[t->bud_count++] = bud;
                    break;
                }
            }
        }
    }
    growth->rng = gen.rng;
    growth->next_branch = end;
}

void tree_grow_finish(tree_growth_t *growth, arena_t *arena) {
    tree_t *t = growth->tree;
    ASSERT(growth->next_branch == t->branch_count);
    gen_t gen = { .t = t, .rng = growth->rng, .sine = growth->sine };
    extend_buds(&gen, &growth->clearance);
#ifdef CRESCENTS_GENERATE_STALKS
    gen_t replay = { .t = stalk_bake_begin(t, gen.rng), .rng = gen.rng, .sine = gen.sine };
#endif
    uncross_stalks(&gen, &growth->clearance, arena);
#ifdef CRESCENTS_GENERATE_STALKS
    const u16 *steps;
    const u32 *heads;
    u32        count = stalk_bake_steps(&steps, &heads);
    replay_stalks(&replay, steps, count, heads);
    stalk_bake_end(t, replay.t);
#endif
    arena->used = growth->scratch;
}

static i32 sky_cell_index(i32 x, i32 y, i32 z) {
    return (z * SKY_N_Y + y) * SKY_N_X + x;
}

static fvec3 sky_origin(void) {
    return (fvec3){ TREE_BASE_X - 0.5f * SKY_N_X * SKY_CELL, 0.0f, TREE_BASE_Z - 0.5f * SKY_N_Z * SKY_CELL };
}

/* The 8 cells around p for trilinear blending, and their weights. */
static void sky_corners(fvec3 p, i32 idx[8], f32 w[8]) {
    fvec3 o = sky_origin();
    f32   gx = (p.x - o.x) / SKY_CELL - 0.5f, gy = (p.y - o.y) / SKY_CELL - 0.5f,
          gz = (p.z - o.z) / SKY_CELL - 0.5f;
    gx = f32_clamp(gx, 0.0f, SKY_N_X - 1.001f);
    gy = f32_clamp(gy, 0.0f, SKY_N_Y - 1.001f);
    gz = f32_clamp(gz, 0.0f, SKY_N_Z - 1.001f);
    i32 x0 = (i32)gx, y0 = (i32)gy, z0 = (i32)gz;
    f32 fx = gx - x0, fy = gy - y0, fz = gz - z0;
    for (i32 k = 0; k < 8; k++) {
        i32 dx = k & 1, dy = (k >> 1) & 1, dz = k >> 2;
        idx[k] = sky_cell_index(x0 + dx, y0 + dy, z0 + dz);
        w[k]   = (dx ? fx : 1.0f - fx) * (dy ? fy : 1.0f - fy) * (dz ? fz : 1.0f - fz);
    }
}

static void sky_mark(f32 *sky, const f32 pos[3]) {
    i32 idx[8];
    f32 w[8];
    sky_corners((fvec3){ pos[0], pos[1], pos[2] }, idx, w);
    for (i32 k = 0; k < 8; k++)
        sky[idx[k]] = 1.0f;
}

static f32 sky_at(const f32 *sky, const f32 pos[3]) {
    i32 idx[8];
    f32 w[8], v = 0.0f;
    sky_corners((fvec3){ pos[0], pos[1], pos[2] }, idx, w);
    for (i32 k = 0; k < 8; k++)
        v += w[k] * sky[idx[k]];
    return v;
}

static void deposit(f32 *sigma, const f32 pos[3], f32 area) {
    fvec3 o = sky_origin();
    i32   x = (i32)((pos[0] - o.x) / SKY_CELL), y = (i32)((pos[1] - o.y) / SKY_CELL),
          z = (i32)((pos[2] - o.z) / SKY_CELL);
    if (x < 0 || y < 0 || z < 0 || x >= SKY_N_X || y >= SKY_N_Y || z >= SKY_N_Z)
        return;
    /* Randomly oriented discs: extinction is half the area density. */
    sigma[sky_cell_index(x, y, z)] += 0.5f * area / (SKY_CELL * SKY_CELL * SKY_CELL);
}

void tree_light(tree_t *t, arena_t *arena) {
    f32 *sigma = ARENA_NEW_N(arena, f32, TREE_SKY_GRID_CELLS);
    f32 *sky   = ARENA_NEW_N(arena, f32, TREE_SKY_GRID_CELLS);
    for (u32 i = 0; i < t->blossom_count; i++) {
        f32 d = t->blossoms[i].size;
        deposit(sigma, t->blossoms[i].pos, 0.2f * PI_F32 * d * d); /* five petals: ~80% of the disc */
    }
    for (u32 i = 0; i < t->leaf_count; i++) {
        f32 l = t->leaves[i].size;
        deposit(sigma, t->leaves[i].pos, 0.35f * l * l);
    }

    /* Reuse the visibility grid for the two bands; density is unchanged. */
    for (u32 band = 0; band < 2; band++) {
        for (u32 c = 0; c < TREE_SKY_GRID_CELLS; c++)
            sky[c] = 0.0f;
        /* Mark the cells some point blends from, then light only those. */
        for (u32 i = 0; i < t->node_count; i++)
            sky_mark(sky, t->nodes[i].pos);
        for (u32 i = 0; i < t->blossom_count; i++)
            sky_mark(sky, t->blossoms[i].pos);
        for (u32 i = 0; i < t->leaf_count; i++)
            sky_mark(sky, t->leaves[i].pos);
        for (u32 i = 0; i < t->bud_count; i++)
            sky_mark(sky, t->buds[i].pos);

        fvec3 dirs[SKY_DIRS];
        for (u32 i = 0; i < SKY_DIRS; i++) {
            if (band == 0) { /* cosine-distributed over the upper hemisphere */
                f32 u = (i + 0.5f) / SKY_DIRS, r = sqrtf(u), a = (f32)i * 2.3999632f;
                dirs[i] = (fvec3){ r * cosf(a), sqrtf(1.0f - u), r * sinf(a) };
            } else { /* 16 azimuths x 2 equal-solid-angle elevation strata, 0..30 degrees */
                f32 y = ((f32)(i / 16) + 0.5f) * 0.25f;
                f32 r = sqrtf(1.0f - y * y), a = 2.0f * PI_F32 * ((f32)(i % 16) + 0.5f) / 16.0f;
                dirs[i] = (fvec3){ r * cosf(a), y, r * sinf(a) };
            }
        }
        for (i32 z = 0; z < SKY_N_Z; z++) {
            for (i32 y = 0; y < SKY_N_Y; y++) {
                for (i32 x = 0; x < SKY_N_X; x++) {
                    i32 c = sky_cell_index(x, y, z);
                    if (sky[c] == 0.0f)
                        continue;
                    f32 sum = 0.0f;
                    for (u32 i = 0; i < SKY_DIRS; i++) {
                        f32 tau = 0.0f;
                        f32 px = x + 0.5f, py = y + 0.5f, pz = z + 0.5f;
                        for (f32 k = 0.5f; tau < 7.0f; k += 1.0f) {
                            i32 qx = (i32)(px + dirs[i].x * k), qy = (i32)(py + dirs[i].y * k),
                                qz = (i32)(pz + dirs[i].z * k);
                            if (qx < 0 || qy < 0 || qz < 0 || qx >= SKY_N_X || qy >= SKY_N_Y || qz >= SKY_N_Z)
                                break;
                            tau += sigma[sky_cell_index(qx, qy, qz)] * SKY_CELL;
                        }
                        sum += expf(-tau);
                    }
                    sky[c] = sum / SKY_DIRS;
                }
            }
        }
        for (u32 i = 0; i < t->node_count; i++) {
            f32 v = sky_at(sky, t->nodes[i].pos);
            if (band == 0)
                t->nodes[i].sky = v;
            else
                t->nodes[i].side = v;
        }
        for (u32 i = 0; i < t->blossom_count; i++) {
            f32 v = sky_at(sky, t->blossoms[i].pos);
            if (band == 0)
                t->blossoms[i].sky = v;
            else
                t->blossoms[i].side = v;
        }
        for (u32 i = 0; i < t->leaf_count; i++) {
            f32 v = sky_at(sky, t->leaves[i].pos);
            if (band == 0)
                t->leaves[i].sky = v;
            else
                t->leaves[i].side = v;
        }
        for (u32 i = 0; i < t->bud_count; i++) {
            f32 v = sky_at(sky, t->buds[i].pos);
            if (band == 0)
                t->buds[i].sky = v;
            else
                t->buds[i].side = v;
        }
    }
}

void tree_grow_begin(tree_growth_t *growth, tree_t *out, arena_t *arena) {
    *out = (tree_t){
        .branches = ARENA_NEW_N(arena, tree_branch_t, TREE_MAX_BRANCHES),
        .nodes    = ARENA_NEW_N(arena, tree_node_t, TREE_MAX_NODES),
        .blossoms = ARENA_NEW_N(arena, tree_instance_t, TREE_MAX_BLOSSOMS),
        .leaves   = ARENA_NEW_N(arena, tree_instance_t, TREE_MAX_LEAVES),
        .buds     = ARENA_NEW_N(arena, tree_instance_t, TREE_MAX_BUDS),
    };
    gen_t g = { .t = out, .rng = 0x2545F491u };

    /* One smooth lean and S sweep, with a gradual turn away from each
       departing lower limb. Fixed height steps put the forks on real nodes. */
    fvec3 p = { TREE_BASE_X, 0.0f, TREE_BASE_Z };
    f32 arc = 0.0f;
    for (u32 k = 0; k <= TRUNK_STEPS; k++) {
        out->nodes[out->node_count++] = (tree_node_t){ .pos = { p.x, p.y, p.z } };
        if (k == TRUNK_STEPS)
            break;
        f32 y = ((f32)k + 0.5f) * TRUNK_STEP;
        f32 dx = 0.13f + 0.10f * cosf(2.0f * PI_F32 * y / (TRUNK_STEPS * TRUNK_STEP));
        f32 dz = -0.08f;
        for (u32 i = 0; i + 2 < SCAFFOLDS; i++) {
            f32 u = f32_clamp((y - SCAFFOLD[i].height + 0.10f) / 0.20f, 0.0f, 1.0f);
            f32 turn = 0.20f * u * u * (3.0f - 2.0f * u);
            dx -= turn * cosf(SCAFFOLD[i].azimuth * DEG);
            dz -= turn * sinf(SCAFFOLD[i].azimuth * DEG);
        }
        fvec3 step = { TRUNK_STEP * dx, TRUNK_STEP, TRUNK_STEP * dz };
        p = fvec3_add(p, step);
        arc += fvec3_length(step);
    }
    out->branches[out->branch_count++] = (tree_branch_t){
        .parent = TREE_NO_PARENT, .level = 0, .first_node = 0, .node_count = out->node_count,
        .length = arc, .phase = rng_unit(&g.rng),
    };

    /* Separate sequences keep each limb system independent of its neighbours. */
    static const u32 seeds[SCAFFOLDS] = { 3777279546u, 1138067991u, 4096307437u, 3263512842u, 2654435769u };
    for (u32 i = 0; i < SCAFFOLDS; i++) {
        g.rng = seeds[i];
        const scaffold_t *l = &SCAFFOLD[i];
        u32 at = (u32)lroundf(l->height / TRUNK_STEP);
        f32 s = 0.0f;
        for (u32 k = 1; k <= at; k++)
            s += fvec3_length(fvec3_sub(node_pos(out, k), node_pos(out, k - 1)));
        f32 az = l->azimuth * DEG, e = l->rise * DEG;
        fvec3 h = { cosf(az), 0.0f, sinf(az) };
        fvec3 d = fvec3_add(fvec3_scale(h, cosf(e)), fvec3_scale(UP, sinf(e)));
        f32 clear = (NODE_FLOOR + 0.1f - l->height) / sinf(e); /* along the limb to head height */
        grow_t gp = {
            .length = l->length, .step = 0.08f, .elev0 = e, .elev1 = l->end_rise * DEG,
            .bend = 0.75f, .zig_amp = 12.0f * DEG, .zig_len = 0.7f, .heading = h,
            .exempt_len = clear + 0.1f, .limit = 1.0f,
        };
        i32 c = grow(&g, 0, 1, s / arc, node_pos(out, at), d, &gp);
        ASSERT(c >= 0);
        /* Three arms: to alternate sides of a spreading limb. A leader's
           first rises steeply over the crown's middle (the upright one's
           over the gap between the two leaders, or the top is a ring with
           a notch), its others go out to either side below it. A limb and
           its arms end at four different elevations: the limb at the tier
           nearest its own run, the arms at the others, the first and
           longest the highest. Every limb's share of the crown is then
           filled from the rim to the top of the dome. */
        static const f32 at_m[3] = { 0.15f, 0.8f, 1.55f }, angle[3] = { 46.0f, 36.0f, 33.0f },
                         tier[4] = { 78.0f, 48.0f, 28.0f, 8.0f };
        bool leader = l->rise > 65.0f;
        u32  own = leader ? 1u : 0u; /* a leader's first arm takes the top tier */
        for (u32 k = 1; k < 4 && !leader; k++)
            own = fabsf(tier[k] - l->end_rise) < fabsf(tier[own] - l->end_rise) ? k : own;
        for (u32 k = 0; k < 3; k++) {
            f32 turn = !leader ? ((k + i) % 2u ? 90.0f : -90.0f)
                       : k == 0 ? (i % 2u ? 115.0f : 155.0f) : k == 1 ? -28.0f : 28.0f;
            fvec3 toward = { cosf(az + turn * DEG), 0.0f, sinf(az + turn * DEG) };
            grow_arm(&g, (u32)c, clear + at_m[k] + rng_range(&g.rng, -0.1f, 0.15f), toward, angle[k],
                     tier[k < own ? k : k + 1u]);
        }
        grow_children(&g, (u32)c);
    }

    compute_radii(out);
    bend_under_load(out, arena);
    prune_to_head_height(out, arena);
    compute_radii(out);
    fair_radii(out, arena);
    prepare_bloom(growth, out, arena);
}

void tree_build(tree_t *out, arena_t *arena) {
    tree_growth_t growth;
    tree_grow_begin(&growth, out, arena);
    for (u32 i = 0; i < TREE_BLOOM_STEPS; i++)
        tree_grow_bloom(&growth);
    tree_grow_finish(&growth, arena);
    tree_light(out, arena);
}
