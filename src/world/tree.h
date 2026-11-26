#ifndef ECLIPSE_WORLD_TREE_H
#define ECLIPSE_WORLD_TREE_H

#include "core/arena.h"
#include "core/types.h"

/* One mature flowering cherry in full bloom, a few young leaves at the shoot
   tips, as plain data: a hierarchy of branches (polylines of nodes with a
   radius), the flowers and the leaves. Pure and deterministic.

   `sky` (nodes and instances) is the cosine-weighted share of the upper
   hemisphere's light that reaches the point through the crown.
   `side` is mean transmittance towards all azimuths at elevations 0..30 degrees,
   with no cosine weight, through the same grid, extinction and trilinear blend.
   Flower and leaf area is binned into a coarse 3D grid of area density; each
   cell marches 32 directions per band through the grid with
   Beer-Lambert extinction; points take the trilinear blend of their cells. */

#define TREE_BASE_X 2.6f /* trunk base on the ground, world metres; ground is y = 0 */
#define TREE_BASE_Z (-2.6f)
#define TREE_FLOWER_BASE (-0.07f) /* common petal claw and end of the pedicel */
#define TREE_FLOWER_STALK 0.85f /* from scar to flower frame origin, in diameters */
#define TREE_BUD_STALK    1.5f
#define TREE_MAX_LEVELS   5 /* branch levels 0 (trunk) .. 4 */
#define TREE_MAX_BRANCHES 8192
#define TREE_MAX_NODES    40000
#define TREE_MAX_BLOSSOMS 140000
#define TREE_MAX_LEAVES   5000
#define TREE_MAX_BUDS     50000
#define TREE_NO_PARENT    0xFFFFu

typedef struct {
    f32 pos[3]; /* rest pose */
    f32 radius;
    f32 sky;
    f32 side;
} tree_node_t;

typedef struct {
    u16 parent;     /* the branch this one grows from; TREE_NO_PARENT for the trunk */
    u16 level;      /* 0 trunk; a child's level is its parent's + 1 */
    u32 first_node; /* nodes[first_node .. first_node + node_count) run from base to tip */
    u32 node_count; /* >= 2 */
    f32 attach_u;   /* where on the parent it starts: arc length from the parent's base / the parent's length */
    f32 length;     /* arc length of its own polyline, metres */
    f32 phase;      /* uniform in [0, 1), for the wind */
} tree_branch_t;

/* One flower, bud or leaf; 52 bytes, used as the GPU instance layout.
   Flowers and buds grow in umbels: every flower and bud of a cluster stands
   on a stalk from one point just inside its branch's bark, and in the rest
   pose no corolla or bud touches another or any wood.
   Flower: pos is its centre, size its diameter, local +y the way it faces;
   its five claws meet the calyx at y=-.07; the pedicel runs from y=-.85 to -.07.
   Bud: pos is where the bud meets its stalk, size its length, local +y the
   way it points; its stalk runs back to the scar, TREE_BUD_STALK sizes long.
   Leaf: pos is where its stalk leaves the twig, size the blade's length,
   local +y the upper-face normal, local +z along the stalk (0.3 * size)
   and on to the blade's tip. */
typedef struct {
    f32 pos[3];   /* rest pose */
    f32 size;     /* metres */
    f32 quat[4];  /* xyzw; rotates the local frame into the world */
    f32 branch;   /* index of the branch it grows from */
    f32 attach_u; /* where on that branch, same definition as tree_branch_t.attach_u */
    f32 seed;     /* uniform in [0, 1) */
    f32 sky;      /* see above */
    f32 side;     /* see above */
} tree_instance_t;

typedef struct {
    tree_branch_t   *branches; u32 branch_count;
    tree_node_t     *nodes;    u32 node_count;
    tree_instance_t *blossoms; u32 blossom_count;
    tree_instance_t *leaves;   u32 leaf_count;
    tree_instance_t *buds;     u32 bud_count;
} tree_t;

/* What tree_build needs at most: the outputs at their caps, the density and
   visibility grids (the latter reused for sky and side), the child lists that
   fair the radii, the table that keeps flowers, buds and wood apart (given
   back before it returns), and alignment slack. */
#define TREE_SKY_GRID_CELLS (32 * 24 * 32)
#define TREE_CLEAR_BUCKETS  (1u << 18)
#define TREE_CLEAR_SOLIDS      330000u
#define TREE_CLEAR_SOLID_BYTES 36u
#define TREE_ARENA_BYTES                                                                           \
    (TREE_MAX_BRANCHES * sizeof(tree_branch_t) + TREE_MAX_NODES * sizeof(tree_node_t) +            \
     (TREE_MAX_BLOSSOMS + TREE_MAX_LEAVES + TREE_MAX_BUDS) * sizeof(tree_instance_t) +             \
     2 * TREE_SKY_GRID_CELLS * sizeof(f32) + 2 * TREE_MAX_BRANCHES * sizeof(u16) +                     \
     TREE_CLEAR_BUCKETS * sizeof(u32) + TREE_CLEAR_SOLIDS * TREE_CLEAR_SOLID_BYTES + 256)

/* Scratch carried between the branch and blossom passes. The table's
   storage belongs to the caller's arena until tree_grow_finish. */
typedef struct {
    u32 *head;
    struct tree_clear_solid *solids;
    u32 count, fixed_count; /* wood and leaves at the tail of each chain */
    u32 last[8]; /* recent blockers shared by rays on the same twig */
} tree_clearance_t;

typedef struct {
    tree_t *tree;
    const f64 *sine;
    tree_clearance_t clearance;
    size_t scratch;
    u32 rng, next_branch;
} tree_growth_t;

enum { TREE_BLOOM_STEPS = 4 };
void tree_grow_begin(tree_growth_t *growth, tree_t *out, arena_t *arena);
void tree_grow_bloom(tree_growth_t *growth);
void tree_grow_finish(tree_growth_t *growth, arena_t *arena);
void tree_light(tree_t *out, arena_t *arena);

/* Deterministic: the same tree every call. Allocates from `arena`. */
void tree_build(tree_t *out, arena_t *arena);

#endif
