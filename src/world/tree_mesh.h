#ifndef ECLIPSE_WORLD_TREE_MESH_H
#define ECLIPSE_WORLD_TREE_MESH_H

#include "core/arena.h"
#include "core/types.h"
#include "world/tree.h"

/* The tree's triangles, as the GPU draws them. Pure and deterministic. */

/* Wood, 56 bytes: one ring per node (on the trunk's foot also one between
   nodes; one extra seam vertex so uv wraps) and a
   closing tip vertex per branch. branch: the branch index; u: the arc fraction
   along it (as tree_branch_t.attach_u); sky, side and radius (the branch's, before
   fluting, metres): the node's. The trunk and the limbs are fluted: each ring
   swells into 3 to 5 rounded lobes that twist slowly along the branch, by up
   to TREE_FLUTE_MAX of the radius (on the trunk fading out below its foot's
   TREE_FOOT_H_M); normals follow the lobes.
   Child bases are buried on the parent axis, without collar swelling;
   junction normals fair the two surfaces together. A terminal fork extends
   the parent's last three radii into its largest arm, tapering the last
   rings inside it. Only the trunk's base ring reaches below y = 0, cut
   along the ground and leaving the normals intact. uv tiles a bark
   texture: x 0..k once around, y the integral of k / circumference along
   the branch, k = max(1, round(base circumference / 1.6 m)); on the trunk x
   runs by arc length round each ring and y by distance along the axis at
   the ring's own circumference, so the bark's bands stay level hoops. */
typedef struct {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
    f32 branch;
    f32 u;
    f32 sky;
    f32 radius;
    f32 side;
    f32 soil; /* on the trunk the height above the ground (garden_height), else TREE_NO_SOIL */
} tree_wood_vertex_t;
#define TREE_NO_SOIL 1000.0f

#define TREE_COLLAR_SWELL  0.0f
#define TREE_COLLAR_RADII  1.5f

#define TREE_FLUTE_MAX    0.10f

/* Indexed triangles, counter-clockwise seen from outside. */
typedef struct {
    tree_wood_vertex_t *vertices;
    u32                 vertex_count;
    u32                *indices;
    u32                 index_count;
} tree_wood_mesh_t;

/* The trunk's foot is its own skin, a radius R(theta, y) round its axis: a
   mild concave flare all round and one buttress ridge per GARDEN_ROOTS
   entry (world/garden.h) whose crest leaves the trunk tangentially and runs
   out to the root's length at y = 0, passing under the mound on the way.
   Below y = 0 the radius stays as at 0, and the trunk's lowest ring lies
   TREE_FOOT_BURIED_M under the ground at every vertex. */
#define TREE_FOOT_H_M      0.62f
#define TREE_FOOT_BURIED_M 0.08f

/* Skins every branch of `tree` as a tube. Allocates from `arena`. */
void tree_wood_mesh_build(const tree_t *tree, tree_wood_mesh_t *out, arena_t *arena);

/* A flower, a bud or a leaf in its local frame (see tree_instance_t) at unit size:
   a triangle list, 32 bytes a vertex, counter-clockwise seen from the side
   the normal points to. */
typedef struct {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
} tree_element_vertex_t;

/* Three-sided tapered tube along local y (or z), six triangles. */
#define TREE_STALK_VERTICES 18
void tree_stalk_mesh(tree_element_vertex_t out[TREE_STALK_VERTICES], f32 y0, f32 r0, f32 y1, f32 r1, bool along_z);

/* Flower, main view, in three parts that uv.x tells apart:
   petals  (uv.x 0..1): 5 cupped quads of 8 triangles, the first
           TREE_FLOWER_PETAL_VERTICES; uv covers one quad, x across, y 0..1
           from base to tip. The petal is the part of its quad inside
           tree_petal_outline, which the fragment shader cuts out;
   stamens (uv.x 2..3): a cone of 8 triangles, apex at the centre (y 0.02),
           rim radius 0.20 at y 0.22; uv (2 + angle / 2 pi, radius fraction 0..1);
   calyx and stalk (uv.x 4..5): five cup facets with their outer edges cut into sepals
           (uv.y negative), and a triangular tube tapering from radius .024
           at the scar (y -.85) to .013 at the petal claws (y -.07). */
#define TREE_FLOWER_PETAL_VERTICES   120
#define TREE_FLOWER_STAMEN_VERTICES  24
#define TREE_FLOWER_STALK_VERTICES   33
#define TREE_FLOWER_VERTICES                                                                       \
    (TREE_FLOWER_PETAL_VERTICES + TREE_FLOWER_STAMEN_VERTICES + TREE_FLOWER_STALK_VERTICES)
void tree_flower_mesh(tree_element_vertex_t out[TREE_FLOWER_VERTICES]);

/* A petal's outline in its quad: at v from base (0) to tip (1) it covers
   inner <= |a| <= outer, a running -1..1 across the quad. Outside
   0 < v < 1 it returns outer < 0 (no covered point). */
void tree_petal_outline(f32 v, f32 *inner, f32 *outer);
/* Disc flower at local (x, z): 1 if covered, the nearest petal's quad uv
   in *u, *v (across 0..1, base to tip 0..1). */
f32 tree_flower_disc(f32 x, f32 z, f32 *u, f32 *v);

/* Flower, shadow pass: 5 flat triangles on the petals' mean planes, each as
   long as a petal and of its outline's area. */
#define TREE_FLOWER_SHADOW_VERTICES 15
void tree_flower_shadow_mesh(tree_element_vertex_t out[TREE_FLOWER_SHADOW_VERTICES]);

/* Bud, main view: a smooth six-sided ovoid of 24 triangles (the first
   TREE_BUD_OVOID_VERTICES), length 1 along +y and 0.5 wide (uv.x 0..1, y
   0..1 from base to tip), on a 3-sided stalk of 6 triangles from y 0 to
   y -1.5 (uv.x 4..5, y 0 at the bud to 1 at the spur). */
#define TREE_BUD_OVOID_VERTICES 72
#define TREE_BUD_VERTICES       90
void tree_bud_mesh(tree_element_vertex_t out[TREE_BUD_VERTICES]);

/* Bud, main view, from afar: a square bipyramid of 8 triangles (the first
   TREE_BUD_FAR_BODY_VERTICES) whose surface area is the ovoid's, so its
   outline averaged over all directions is too; its ring at y 0.4 (uv.y
   0.4); and the stalk as a 3-sided spike to the spur. 11 triangles. */
#define TREE_BUD_FAR_BODY_VERTICES 24
#define TREE_BUD_FAR_VERTICES      33
void tree_bud_far_mesh(tree_element_vertex_t out[TREE_BUD_FAR_VERTICES]);

/* Bud, shadow pass: two crossed kites through +y, 2 triangles each, of
   length 1 and the ovoid's mean outline area from the side, without the
   stalk. */
#define TREE_BUD_SHADOW_VERTICES 12
void tree_bud_shadow_mesh(tree_element_vertex_t out[TREE_BUD_SHADOW_VERTICES]);

/* Leaf, main view: a blade of two quads (4 triangles, the first 12
   vertices) folded along the midrib, uv x across, y 0..1 from stalk to tip,
   cut by the fragment shader to |a| <= tree_leaf_half_width(y) (a as for a
   petal); and before it a 3-sided stalk of 6 triangles from the origin, 0.3
   long (uv.x 4..5). */
#define TREE_LEAF_BLADE_VERTICES 12
#define TREE_LEAF_VERTICES       30
void tree_leaf_mesh(tree_element_vertex_t out[TREE_LEAF_VERTICES]);
/* Negative outside 0 < v < 1: no covered point. */
f32  tree_leaf_half_width(f32 v);

/* Leaf, shadow pass: a flat kite of 2 triangles where the blade is, of its
   length and its area projected onto the local y = 0 plane. */
#define TREE_LEAF_SHADOW_VERTICES 6
void tree_leaf_shadow_mesh(tree_element_vertex_t out[TREE_LEAF_SHADOW_VERTICES]);

/* The main view's levels of detail of a flower and a bud (graphics/tree.c
   and garden.c choose per group of instances): a kind's levels lie in one
   triangle list, each a run of it, the full mesh first, then cheaper ones,
   most triangles first. Nothing is left out with distance: a cheaper level
   takes over only where, times the element's size in pixels, its outline
   bound (tree_level_error) is under a pixel.
   Flower: the full mesh (59 triangles); kite petals, per petal 2
   triangles folded along the midrib round the cut outline, with the
   stamens' fan of 3 triangles and the stalk as a 3-sided spike and five calyx facets (21);
   single petals, per petal 1 flat triangle round the outline, with the
   same tails (16); each of the two without its tails (10 and 5); single
   petals with the fan and a flat stalk triangle and calyx (14). The
   petals keep the full one's uv (extrapolated past the quad), so the
   fragment shader cuts the same outline and shades it alike. A cup (3)
   fans from an axial centre at y = .043118 to three raised corners,
   following the petals' rise; last is a disc (1), flat at y = .1184.
   Both enclose the whole axial projection, use uv = (x - 10, z), and
   inward-leaning normals; uv.x < -5 identifies their cut. tree_flower_disc
   cuts their five petals and returns the petal uv for colour; neither
   has stamens or stalk.
   Bud: the full mesh (30); the bipyramid with its spike (11); the
   bipyramid alone (8).
   A level's outline bound: the symmetric Hausdorff distance between its
   seen surface and the full mesh's (what the shader keeps of each), mesh
   units, per part (body: the petals or the bud; stamens; stalk) as
   s(d) scaled + fixed, s the share of its size the vertex shader leaves a
   part at distance d (element.glsl's element_faded, 1 for the body). A
   part both meshes have: scaled its Hausdorff distance, fixed 0; a part
   the level drops: scaled its reach from the point it shrinks to, fixed
   that point's distance from the level's seen surface. Stalks retain their
   length throughout the width fade, so their bound stays at full reach
   until every facet has zero area. Measured by brute
   force (tests/unit_tests.c), rounded up. Projected onto any screen an
   outline moves by at most the bound times the pixels per unit. */
typedef struct {
    u32 first, count;        /* its vertices in the kind's list */
    f32 scaled[3], fixed[3]; /* body, stamens, stalk */
} tree_level_t;
#define TREE_FLOWER_LEVEL_COUNT    8
#define TREE_FLOWER_LEVEL_VERTICES 342
extern const tree_level_t TREE_FLOWER_LEVELS[TREE_FLOWER_LEVEL_COUNT];
void tree_flower_levels(tree_element_vertex_t out[TREE_FLOWER_LEVEL_VERTICES]);
#define TREE_BUD_LEVEL_COUNT    3
#define TREE_BUD_LEVEL_VERTICES 123
extern const tree_level_t TREE_BUD_LEVELS[TREE_BUD_LEVEL_COUNT];
void tree_bud_levels(tree_element_vertex_t out[TREE_BUD_LEVEL_VERTICES]);
/* The vertex shader's fade (element.glsl's STAMEN_FADE_M, STALK_FADE_M hold
   the same): stamens shrink in all axes, stalks narrow across their axes. */
#define TREE_STAMEN_FADE_START_M 1.5f
#define TREE_STAMEN_FADE_END_M   2.5f
#define TREE_STALK_FADE_END_M    5.0f
/* A level's outline bound at distance_m metres, mesh units. */
f32 tree_level_error(const tree_level_t *level, f32 distance_m);

#endif
