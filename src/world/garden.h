#ifndef ECLIPSE_WORLD_GARDEN_H
#define ECLIPSE_WORLD_GARDEN_H

#include "core/arena.h"
#include "core/assert.h"
#include "core/types.h"
#include "world/tree.h"

/* The diorama round the cherry tree, as plain data: a 10 m square of garden
   0.4 m thick, with a flagstone path, a gravel patch with a bench, two
   boulders, shrubs, ferns, a lawn and the tree's fallen petals. Pure and
   deterministic. North is +z, east is -x (world/eclipse.h); the walker
   starts on the path at z = +4 and looks along -z, so +x is to its right.

   This file is the layout and the formats. Three builders fill one
   garden_t: garden_ground_build (ground.c), garden_props_build (props.c)
   and garden_plants_build (plants.c). */

/* ---- layout ---------------------------------------------------------------- */

/* The diorama is a square slab centred on the origin, top face at y = 0. */
#define WORLD_SLAB_HALF_SIZE_M 5.0f

#define GARDEN_SLAB_THICKNESS_M 0.4f
/* The path runs the whole length of the slab along z. Its outer
   GARDEN_SETT_M on each side is a course of small setts; large flags lie
   between. Path and gravel are flat at y = 0. */
#define GARDEN_PATH_X0 (-1.8f) /* 2.0 m wide: two abreast */
#define GARDEN_PATH_X1 0.2f
#define GARDEN_SETT_M  0.26f
/* The flags between the setts lie in a random rectangular bond on a grid of
   GARDEN_BOND_COLS half-modules across (about 0.15 m) by GARDEN_BOND_ROWS
   of GARDEN_BOND_ROW_M along, centred on z = 0: flags 2 to 5 half-modules a
   side (0.30 x 0.30 m to 0.60 x 0.75 m), staggered, no four corners meeting,
   no joint across the path or along it longer than 0.9 m. GARDEN_BOND
   (garden.c), row-major from the lowest z, gives for each half-module
   c0 + 10 (dr + 6 ((w - 2) + 5 (h - 2))): its flag spans columns c0 to
   c0 + w and rows row - dr to row - dr + h. */
#define GARDEN_BOND_COLS  10
#define GARDEN_BOND_ROWS  68
#define GARDEN_BOND_ROW_M 0.15f
extern const u16 GARDEN_BOND[GARDEN_BOND_ROWS * GARDEN_BOND_COLS];

/* The slab's cut sides are a section through what lies above them
   (ground.c builds it, garden.glsl's garden_solid shades it). Depths are
   below the path's surface, y = 0. Where the path meets a side, its flags
   and its setts stand GARDEN_STONE_PROUD_M proud of the layers below
   them: the flags on a bed of sharp sand, flags and setts on a sub-base
   of crushed stone down to GARDEN_SUB_BASE_DEPTH_M, then subsoil. Along
   the lawn, the turf's edge (GARDEN_TURF_M thick) overhangs the soil's
   face by GARDEN_TURF_OVERHANG_M; under it the humus line, the topsoil
   and the subsoil, their thicknesses below the lawn's own surface. */
#define GARDEN_FLAG_DEPTH_M     0.065f
#define GARDEN_SETT_DEPTH_M     0.12f
#define GARDEN_SAND_DEPTH_M     0.11f /* the sand bed's bottom: 4.5 cm under the flags */
#define GARDEN_SUB_BASE_DEPTH_M 0.25f
#define GARDEN_STONE_PROUD_M    0.025f
#define GARDEN_TURF_M           0.02f
#define GARDEN_TURF_OVERHANG_M  0.012f
#define GARDEN_HUMUS_M          0.035f
#define GARDEN_TOPSOIL_M        0.18f

/* The bench stands on the gravel and faces the path (-x); its length runs
   along z. The slats' top faces are the horizontal rectangle
   [GARDEN_SEAT_X0, GARDEN_SEAT_X1] x [GARDEN_BENCH_Z -+ GARDEN_BENCH_LENGTH_M / 2]
   at y = GARDEN_SEAT_Y: a second receiver of the computed shadow. */
#define GARDEN_BENCH_X        1.45f
#define GARDEN_BENCH_Z        (-0.55f)
#define GARDEN_BENCH_LENGTH_M 1.5f
#define GARDEN_SEAT_Y         0.44f
#define GARDEN_SEAT_X0        (GARDEN_BENCH_X - 0.26f) /* front edge */
#define GARDEN_SEAT_X1        (GARDEN_BENCH_X + 0.18f) /* back edge, where the backrest rises */
#define GARDEN_CAST_TOP_M     1.6f /* above the bench, boulders and casting plants at rest */
#define GARDEN_BENCH_BACK_Y   0.86f                    /* top of the backrest */

typedef enum { GARDEN_SHRUB_GREEN, GARDEN_SHRUB_WHITE, GARDEN_SHRUB_PINK } garden_shrub_kind_t;

typedef struct {
    f32 x, z;   /* centre of its base */
    f32 radius; /* of its dome, metres */
    f32 height;
    garden_shrub_kind_t kind; /* green leaves only; with white flowers; covered in pink flowers */
} garden_shrub_t;

typedef struct {
    f32 x, z;
    f32 half[3]; /* half extents along its own x, y, z before the turn, of the
                    whole stone: GARDEN_BOULDER_BURIED of its height is below ground */
    f32 yaw;     /* radians about +y */
} garden_boulder_t;

typedef struct {
    f32 x, z;
    f32 radius; /* reach of its fronds */
} garden_fern_t;

#define GARDEN_BOULDER_BURIED 0.27f /* a boulder's share of its height below the ground */
#define GARDEN_SHRUB_COUNT   8
#define GARDEN_BOULDER_COUNT 2
#define GARDEN_FERN_COUNT    4
extern const garden_shrub_t   GARDEN_SHRUBS[GARDEN_SHRUB_COUNT];
extern const garden_boulder_t GARDEN_BOULDERS[GARDEN_BOULDER_COUNT];
extern const garden_fern_t    GARDEN_FERNS[GARDEN_FERN_COUNT];

/* The cherry's buttress roots, spreading from the trunk's foot into the
   lawn's mound: the trunk's foot swells towards each (world/tree_mesh.c),
   and the ground rises over each in a low ridge (garden_height) from
   GARDEN_ROOT_START_M out to `length` from the trunk's centre, where it
   has sunk into the soil. */
typedef struct {
    f32 azimuth; /* radians, from +x towards +z */
    f32 length;  /* metres, horizontal, from the trunk's centre */
    f32 radius;  /* at the trunk, metres */
} garden_root_t;
#define GARDEN_ROOT_COUNT   5
#define GARDEN_ROOT_START_M 0.16f
/* The mound and the soil heaped round the trunk (garden_height) stand about
   this high at its foot: the tree's wood lower down casts nothing onto the
   ground plane, y = 0, since its shadow would fall only on the mound
   (graphics/shadow.c, tests/shadow_reference.c's `ground`). */
#define GARDEN_TRUNK_FOOT_Y_M 0.19f
extern const garden_root_t GARDEN_ROOTS[GARDEN_ROOT_COUNT];

/* ---- the ground ------------------------------------------------------------ */

/* Smooth value noise in [0, 1], features one unit across. */
f32 garden_noise(f32 x, f32 z);

/* Signed distance to the gravel patch's edge, metres, negative inside. */
f32 garden_gravel_distance(f32 x, f32 z);
/* Conservative rectangle containing the gravel, including its wandering edge. */
void garden_gravel_bounds(f32 lo[2], f32 hi[2]);

/* Height of the ground at (x, z), metres: exactly 0 on the path and the
   gravel; the lawn lies 1 to 4 cm above them and mounds up round the trunk
   to meet its root flare. Never negative. */
f32 garden_height(f32 x, f32 z);

/* What covers the ground at (x, z). */
typedef struct {
    f32 gravel; /* 0..1, soft over a few centimetres at the patch's edge */
    f32 grass;  /* 0..1: how tall and dense the lawn's grass is here; 0 on
                   path and gravel, under boulders and the bench's feet, low
                   at the trunk and inside shrubs, highest in open lawn */
} garden_cover_t;
garden_cover_t garden_cover(f32 x, f32 z);

/* Moves the point (x, z) out of the trunk, the bench, the boulders and the
   shrubs, each a circle grown by `radius`. */
void garden_collide(f32 *x, f32 *z, f32 radius);

/* ---- static geometry ------------------------------------------------------- */

typedef enum {
    GARDEN_MAT_GROUND, /* the slab's top: lawn floor, flags, setts, gravel, chosen per pixel from world xz */
    GARDEN_MAT_SOIL,   /* the slab's cut sides below the stones and the turf, and its underside;
                          mapped from world position; uv.x: the ground's height above, param:
                          how many roots its top layer holds, 0..1 */
    GARDEN_MAT_ROCK,   /* boulders and the bench's foot pads; mapped from world position; uv.x: 1 on a
                          boulder's fracture face */
    GARDEN_MAT_WOOD,   /* bench slats; uv in metres, u along the grain */
    GARDEN_MAT_IRON,   /* the bench's cast-iron ends */
    GARDEN_MAT_STEM,   /* shrub stems; uv in metres, u round the stem, v along it */
    GARDEN_MAT_CARD,   /* the pinhole card of world/test_scene.h: debug page only, drawn on request */
    GARDEN_MAT_FOLIAGE, /* a shrub's inner foliage under its leaf layer, one part per shrub; uv:
                           azimuth turns, height fraction; param: (kind + 0.5) / 3, its
                           garden_shrub_kind_t */
    GARDEN_MAT_CUT_STONE, /* the path's flags and setts where a side cuts them: their split faces,
                             their undersides and ends; mapped from world position */
    GARDEN_MAT_COUNT
} garden_material_t;

/* 40 bytes, the GPU layout. Triangles are counter-clockwise seen from
   outside. */
typedef struct {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2]; /* see garden_material_t; 0 where the material maps from position */
    f32 sky;   /* share of the open sky's light that reaches the point past its own
                  object (under a slat, in a boulder's crevice, at its foot), 0..1 */
    f32 param; /* uniform in [0, 1) per piece (per slat, per stem, per boulder) */
} garden_vertex_t;

/* A run of indices with one material. Every part casts shadows except
   GARDEN_MAT_GROUND, GARDEN_MAT_SOIL and GARDEN_MAT_CUT_STONE. */
typedef struct {
    garden_material_t material;
    u32               first_index, index_count;
} garden_part_t;

/* ---- instanced plants -------------------------------------------------------- */

/* The small meshes the instances are drawn with (world/tree_mesh.h's vertex
   format and conventions). Flowers are the tree's (tree_flower_levels). */
typedef enum {
    GARDEN_KIND_BLADE,  /* a grass blade or a flower's stem: garden_blade_mesh */
    GARDEN_KIND_LEAF,   /* garden_leaf_mesh */
    GARDEN_KIND_FLOWER, /* tree_flower_levels */
    GARDEN_KIND_FROND,  /* a fern frond: garden_frond_mesh */
    GARDEN_KIND_PETAL,  /* a fallen petal: garden_petal_mesh; or a viburnum's floret, its colour's
                           alpha GARDEN_FLORET_ALPHA: that or garden_floret_mesh */
    GARDEN_KIND_SHOOT, /* fixed twig carrying a surface flower cluster from the shrub core */
    GARDEN_KIND_CYME,  /* the viburnum head carrying its individual florets */
    GARDEN_KIND_COUNT
} garden_kind_t;
#define GARDEN_FLORET_ALPHA 128u

/* 48 bytes, the GPU instance layout.
   BLADE:  pos its root on the ground, size its length, local +y from root
           to tip, +x across its width, +z the way it droops.
   LEAF:   as tree_instance_t: pos where its stalk leaves the twig, size the
           blade's length, local +y the upper face, +z along the stalk.
   FLOWER: as tree_instance_t: pos its centre, size its diameter, local +y
           the way it faces.
   FROND:  pos its base at the fern's crown, size its length, local +z
           outwards along it, +y its upper face.
   PETAL:  pos its centre where it lies, size its length, local +y its upper face. */
typedef struct {
    f32 pos[3]; /* rest pose */
    f32 size;   /* metres */
    f32 quat[4]; /* xyzw; rotates the local frame into the world */
    f32 seed;   /* uniform in [0, 1) */
    f32 sky;    /* share of the open sky's light that reaches it through its own
                   plant, 0..1: 1 for grass and petals, less the deeper a leaf
                   sits in its shrub */
    f32 sway;   /* metres its tip (BLADE, FROND) or all of it (LEAF, FLOWER)
                   travels downwind in a full gust; 0 for a fallen PETAL. For a viburnum
                   disc or floret, sway = -shoot tip y, seed = shoot tip z */
    u8  color[4]; /* rgb: its albedo, sRGB-encoded (a petal's or a blade's
                     main colour); a: a BLADE's width, a / 85 times its
                     mesh's; else unused, 255 */
} garden_instance_t;

/* A run of instances of one kind. In a set that does not cast (grass,
   flower stems and heads in the lawn, fallen petals) the order is random,
   so that any prefix is an even thinning of the whole; the lawn's grass is
   random within each of its tiles (see garden_t). */
typedef struct {
    garden_kind_t kind;
    u32           first, count;
    bool          casts; /* shrub leaves and flowers, fern fronds */
    bool          shrub; /* shrub leaves, flowers, buds and florets: renderer cells (world/cells.h) */
} garden_set_t;

/* ---- the whole garden ------------------------------------------------------ */

#define GARDEN_MAX_VERTICES  220000u
#define GARDEN_MAX_INDICES   900000u
#define GARDEN_MAX_PARTS     24u
#define GARDEN_MAX_INSTANCES 700000u
#define GARDEN_MAX_SETS      12u
/* The cover map: GARDEN_COVER_SIDE^2 RGBA8 texels over the slab top, texel
   (i, j) centred on x = -5 + (i + 0.5) * 10 / side, z = -5 + (j + 0.5) * 10 / side,
   row j after row j - 1. r: garden_cover's gravel; g: its grass; b: the
   cosine-weighted share of the sky seen from the ground there, past the
   tree's crown, the shrubs, the boulders and the bench; a: the
   cosine-weighted share of the sky the tree's crown alone hides there. */
#define GARDEN_COVER_SIDE 512u
/* The lawn's grass set comes in GARDEN_LAWN_TILES^2 square tiles of
   GARDEN_LAWN_TILE_M, tile (i, j) holding the blades rooted in
   x in -5 + [i, i + 1) GARDEN_LAWN_TILE_M, z likewise with j, row j after
   row j - 1, so a renderer can leave out the tiles it cannot see and draw
   only a prefix of a far one. */
#define GARDEN_LAWN_TILES  10u
#define GARDEN_LAWN_TILE_M 1.0f

typedef struct {
    garden_vertex_t   *vertices;  u32 vertex_count;
    u32               *indices;   u32 index_count;
    garden_part_t      parts[GARDEN_MAX_PARTS]; u32 part_count;
    garden_instance_t *instances; u32 instance_count;
    garden_set_t       sets[GARDEN_MAX_SETS];   u32 set_count;
    u32                lawn_set; /* the grass's set */
    /* Tile t's blades: lawn_tiles[t] .. lawn_tiles[t + 1], counted from the
       grass set's first. */
    u32                lawn_tiles[GARDEN_LAWN_TILES * GARDEN_LAWN_TILES + 1];
    u8                *cover; /* GARDEN_COVER_SIDE^2 * 4 bytes */
} garden_t;

#define GARDEN_ARENA_BYTES                                                                         \
    (GARDEN_MAX_VERTICES * sizeof(garden_vertex_t) + GARDEN_MAX_INDICES * sizeof(u32) +            \
     GARDEN_MAX_INSTANCES * sizeof(garden_instance_t) + GARDEN_COVER_SIDE * GARDEN_COVER_SIDE * 4u + 256u)

/* Allocates the arrays at their caps, empty. */
void garden_begin(garden_t *g, arena_t *arena);

/* The builders append to `g`; any order. Scratch memory they take from
   `arena` they give back before returning.
   ground: the slab's top as a grid that follows garden_height, its four cut
           sides (the lawn's turf and soil, the path's stones and its
           layers) and its underside, and the cover map (which reads `tree`).
   props:  the bench, the boulders and (CRESCENTS_DEBUG) the pinhole card.
   plants: grass, lawn flowers, shrubs with their stems, ferns, and the
           petals fallen from `tree`. */
void garden_ground_build(garden_t *g, const tree_t *tree, arena_t *arena);
void garden_props_build(garden_t *g, arena_t *arena);
void garden_lawn_build(garden_t *g, arena_t *arena);
void garden_beds_build(garden_t *g, const tree_t *tree, arena_t *arena);
void garden_plants_build(garden_t *g, const tree_t *tree, arena_t *arena);

/* Appending. A part or a set is everything appended between its begin and
   its end. garden_vertex returns the new vertex's index. */
static inline u32 garden_vertex(garden_t *g, garden_vertex_t v) {
    ASSERT(g->vertex_count < GARDEN_MAX_VERTICES);
    g->vertices[g->vertex_count] = v;
    return g->vertex_count++;
}

static inline void garden_triangle(garden_t *g, u32 a, u32 b, u32 c) {
    ASSERT(g->index_count + 3 <= GARDEN_MAX_INDICES);
    g->indices[g->index_count++] = a;
    g->indices[g->index_count++] = b;
    g->indices[g->index_count++] = c;
}

static inline void garden_part_begin(garden_t *g, garden_material_t material) {
    ASSERT(g->part_count < GARDEN_MAX_PARTS);
    g->parts[g->part_count] = (garden_part_t){ .material = material, .first_index = g->index_count };
}

static inline void garden_part_end(garden_t *g) {
    garden_part_t *p = &g->parts[g->part_count];
    p->index_count = g->index_count - p->first_index;
    if (p->index_count > 0)
        g->part_count++;
}

static inline void garden_instance(garden_t *g, garden_instance_t inst) {
    ASSERT(g->instance_count < GARDEN_MAX_INSTANCES);
    g->instances[g->instance_count++] = inst;
}

static inline void garden_set_begin(garden_t *g, garden_kind_t kind, bool casts) {
    ASSERT(g->set_count < GARDEN_MAX_SETS);
    g->sets[g->set_count] = (garden_set_t){ .kind = kind, .first = g->instance_count, .casts = casts };
}

static inline void garden_set_end(garden_t *g) {
    garden_set_t *s = &g->sets[g->set_count];
    s->count = g->instance_count - s->first;
    if (s->count > 0)
        g->set_count++;
}

/* ---- plant meshes (plants.c) ------------------------------------------------ */

#include "world/tree_mesh.h"

#define GARDEN_BLADE_VERTICES 21
void garden_blade_mesh(tree_element_vertex_t out[GARDEN_BLADE_VERTICES]);
/* The same blade in three segments and a tip, for far grass. */
#define GARDEN_BLADE_LIGHT_VERTICES 15
void garden_blade_light_mesh(tree_element_vertex_t out[GARDEN_BLADE_LIGHT_VERTICES]);
void garden_blade_tip(f32 out[3]);

#define GARDEN_FROND_SEGMENTS 10
#define GARDEN_FROND_VERTICES (GARDEN_FROND_SEGMENTS * 2 * 6)
void garden_frond_mesh(tree_element_vertex_t out[GARDEN_FROND_VERTICES]);
f32 garden_frond_cover(f32 u, f32 v);
#define GARDEN_FROND_SHADOW_VERTICES (GARDEN_FROND_SEGMENTS * 6)
void garden_frond_shadow_mesh(tree_element_vertex_t out[GARDEN_FROND_SHADOW_VERTICES]);

#define GARDEN_PETAL_VERTICES (TREE_FLOWER_PETAL_VERTICES / 5)
void garden_petal_mesh(tree_element_vertex_t out[GARDEN_PETAL_VERTICES]);

/* A shrub's leaf: tree_leaf_mesh's blade without its stalk, each half one
   triangle round the cut outline in that half's plane, with its normals and
   uv map, so it draws the same leaf as the blade's 4 triangles. */
#define GARDEN_LEAF_VERTICES 6
void garden_leaf_mesh(tree_element_vertex_t out[GARDEN_LEAF_VERTICES]);
#define GARDEN_FLORET_VERTICES 3
/* A viburnum's floret from afar: one flat triangle round the corolla
   (garden_floret_cover, cut by the shader) in garden_petal_mesh's uv;
   GARDEN_FLORET_ERROR bounds how far its seen surface lies from the
   cupped quad's (as tree_level_t's, mesh units). */
#define GARDEN_FLORET_ERROR .1255f
#define GARDEN_CYME_SIDES 8
#define GARDEN_CYME_VERTICES (6 * GARDEN_CYME_SIDES + TREE_STALK_VERTICES)
#define GARDEN_CYME_APEX .35f /* above the instance origin, in sizes */
void garden_cyme_mesh(tree_element_vertex_t out[GARDEN_CYME_VERTICES]);
void garden_floret_mesh(tree_element_vertex_t out[GARDEN_FLORET_VERTICES]);
f32 garden_floret_cover(f32 u, f32 v);

#endif
