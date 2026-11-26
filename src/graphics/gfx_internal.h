#ifndef ECLIPSE_GRAPHICS_GFX_INTERNAL_H
#define ECLIPSE_GRAPHICS_GFX_INTERNAL_H

/* sokol handles and calls shared between the graphics files. Not for other layers. */

#include "core/arena.h"
#include "core/math.h"
#include "core/types.h"
#include "graphics/gfx.h"
#include "world/cells.h"
#include "world/garden.h"
#include "world/life.h"
#include "world/shadow_reach.h"
#include "world/tree.h"
#include "world/tree_mesh.h"

#include "sokol_gfx.h"

#define GFX_SCENE_SAMPLES 4 /* the scene target's MSAA */
/* A light too small to resolve (the sky's stars and planets, a firefly's
   flash) is an angular Gaussian of this sigma, in scene pixels. */
#define GFX_SOURCE_SIGMA_PX 0.8f

/* At most a quarter of the shortest texel side of any shadow receiver. */
#define GFX_SHADOW_DRIFT_TEXELS 0.25

static inline f64 gfx_shadow_drift_limit(const gfx_frame_t *frame, f64 limit) {
    return frame->playing && !frame->eclipse_set ? limit : 0.0;
}

/* An attachment whose contents are discarded at the end of its pass. */
sg_image gfx_transient_image(sg_image_desc desc);
/* An immutable vertex or index buffer (gfx.c). */
sg_buffer gfx_buffer(const void *ptr, size_t size, bool index, const char *label);
/* The vertex and u16 index buffers of a triangle list, its repeated
   corners welded, so that a corner several triangles share is shaded once;
   scratch from `scratch`, given back. */
void gfx_welded(arena_t *scratch, const tree_element_vertex_t *list, u32 count, const char *label, sg_buffer *vbo,
                sg_buffer *ibo);

/* The scanned materials (textures.c), see gfx.h: each view stays valid
   until the next gfx_texture_ready, so read it every frame. */
void       gfx_textures_init(void);
sg_view    gfx_texture(gfx_material_t material, gfx_map_t map);
sg_sampler gfx_texture_sampler(void); /* linear, mipmapped, repeating */
void       gfx_textures_shutdown(void);

/* What the main view's draws share. */
typedef struct {
    fmat4      view_proj;
    fvec3      eye, sun; /* sun: unit direction to its centre */
    f32        wind[4];  /* x: time, y: strength */
    f32        pixel_rad; /* one scene pixel at the screen centre, radians */
    sg_view    frame_tex; /* sky table 5 */
    sg_sampler linear_smp; /* linear, clamped */
} gfx_view_t;

/* Whether the box lo..hi lies wholly outside one of view_proj's clip
   planes (gfx.c); *near_w (if not NULL) receives the least clip w of its
   corners, its nearest depth in front of the eye (<= 0: it reaches behind
   the eye). */
bool gfx_box_outside(const fmat4 *view_proj, const f32 lo[3], const f32 hi[3], f32 *near_w);

/* The main view's levels of detail (world/tree_mesh.h's tree_level_t, the
   full mesh first): the cheapest of `count` levels whose outline bound,
   for elements spanning `px` scene pixels at `distance_m`, stays under
   GFX_LEVEL_PX pixels (gfx.c). The callers take `px` at the cell's depth
   along the view axis; towards the frame's edge perspective stretches an
   outline by up to 1 / cos of the angle off the axis (1.5 at the corner of
   a 16:9 frame at 60 degrees), so the bound is that much looser there.
   Nothing is left out at any distance; a cheaper mesh takes over only
   where it would move an outline by about a pixel at most. */
/* Convert metres at this projection to metres at 1.25 mrad/pixel. */
#define GFX_FADE_PIXELS 800.0f
#define GFX_LEVEL_PX 1.0f
int gfx_level(const tree_level_t *levels, int count, f32 px, f32 distance_m);

/* ---- casters ------------------------------------------------------------------
   Every module that casts shadows draws itself, with its own pipelines, into
   the passes that shadow.c and sun_map.c open: the tree (tree.c) and the
   garden (garden.c). */

/* The shadow receivers (shadow.c): horizontal rectangles that accumulate the
   casters' shadow from the visible sun. */
enum { GFX_RECEIVER_GROUND, GFX_RECEIVER_SEAT, GFX_RECEIVER_COUNT };

/* One hard shadow: the casters projected along the direction to one point
   of the sun onto a receiver plane (shaders/cast.glsl). Into the receiver's
   count (RG8, additive, depth LESS): the tree writes R and G, every other
   caster R only, and the tree is drawn first. */
typedef struct {
    f32 sun_point[4]; /* xyz: unit direction to the sun sample */
    f32 plane_u[4];   /* clip x = dot(xyz, g) + w, g the point where the caster's ray meets the plane */
    f32 plane_v[4];   /* clip y likewise */
    f32 plane_n[4];   /* dot(xyz, p) + w = height of p above the plane */
    f32 layer[4];     /* x: this sample's depth layer, y: casters lower than this above the plane cast nothing, m */
    f32 wind[4];      /* x: time, y: strength */
} gfx_cast_t;

/* The height above which a caster casts onto `receiver` (shadow.c, layer.y
   plus the plane's height): `tree`, for the tree's casts. */
f32 shadow_cut_y(u32 receiver, bool tree);
/* What a caster drawn with cast_plain_fs keeps above shadow_cut_y beyond
   what the wind can move it: the rounding of its pose and of the
   interpolation. */
#define GFX_CAST_ROUNDING_M 0.001f

/* The seat's casters are culled per frame for the current sun: a cell or
   chunk is drawn only where a ray in the sun cone from it can meet
   the receiver's rectangle [lo, hi] (grown by half a texel for the
   jitter), prepared once a frame for all of its sun samples. */
typedef struct {
    shadow_cone_t cone;
    f32 lo[3], hi[3];
} gfx_seat_query_t;
/* Select ground runs for the whole solar disc. texels is the ground map side. */
void gfx_tree_ground_prepare(fvec3 sun, i32 texels);
void gfx_tree_seat_prepare(const gfx_seat_query_t *query);
void gfx_garden_seat_prepare(const gfx_seat_query_t *query);
void gfx_tree_seat_counts(u32 out[4]); /* flowers, leaves, buds, wood chunks: cells, for the log */
u32 gfx_garden_seat_cells(void);

/* Into the current pass. Each draws only what can reach `receiver`. The
   tree, once per sun sample, draws what stays above shadow_cut_y in every
   pose with cast_plain_fs, the rest with cast_fs. The garden, once a frame
   after the tree's `samples` sun samples of this pass, for the direction in
   `cast` (shaders/cast.glsl cast_once_fs): a texel it covers counts all
   `samples`. Its penumbrae are millimetres, so one direction a frame
   suffices; it changes every frame, so the moving average and the static
   mean still integrate them over the sun's disc. */
void gfx_tree_cast(const gfx_cast_t *cast, u32 receiver);
void gfx_garden_cast(const gfx_cast_t *cast, u32 receiver, u32 samples);
/* The garden's casters at rest, for the direction in `cast`, as 1 into the
   current pass's R8 mask (no depth); what lies below the receiver's cut
   casts nothing, as in the casts. */
void gfx_garden_cast_mask(const gfx_cast_t *cast, u32 receiver);
/* Depth only, into the current sun map pass (sun_map.c); view_proj takes
   world points to the map's clip space. */
void gfx_tree_cast_map(const fmat4 *view_proj, const f32 wind[4]);
void gfx_garden_cast_map(const fmat4 *view_proj); /* at rest */

/* ---- shadows and sun maps ----------------------------------------------------- */

/* A sun shadow map (sun_map.c), for the receivers: view_proj takes world
   points to its clip space (texture uv = (0.5 + 0.5 x, 0.5 - 0.5 y), depth z);
   params as sun_visibility's in shaders/sun_map.glsl; depth_m the metres
   per unit of its depth (zero for the tree without direct light).
   View and smp (a comparison sampler) are for binding. */
typedef struct {
    fmat4      view_proj;
    f32        params[4];
    f32        depth_m;
    sg_view    view;
    sg_sampler smp;
} gfx_sun_map_t;

/* ground_side: the ground receiver's side in texels (the seat's is fixed);
   garden_still as gfx_quality_settings_t's. */
void shadow_init(i32 ground_side, bool garden_still);
/* A receiver's accumulated shadow (see shadow.h) for sampling, with its texture
   uv = (dot(p, u.xyz) + u.w, dot(p, v.xyz) + v.w) for a world point p. */
typedef struct {
    f32     u[4], v[4];
    sg_view history;
} gfx_receiver_t;
const gfx_receiver_t *shadow_receiver(u32 receiver);

/* The tree sun shadow map fits the crown. The garden sun shadow map covers the
   other casters across the slab. */
void sun_map_init(bool phone);
sg_pipeline sun_map_pipeline(sg_shader shader, sg_vertex_layout_state layout, sg_index_type indices, const char *label, bool tree);
/* In direct light the tree redraws while windy and once when it settles.
   Both maps limit drift during play and catch up on pause or hand changes. */
void sun_map_update(const gfx_frame_t *frame, const f32 wind[4], bool tree_in_view);
const gfx_sun_map_t *sun_map_tree(void);
const gfx_sun_map_t *sun_map_props(void);
void sun_map_shutdown(void);

/* ---- the tree (tree.c) -------------------------------------------------------- */

/* Builds the tree's meshes from `tree` (CPU data from `perm`), its buffers
   and pipelines. */
void gfx_tree_upload(arena_t *perm, const tree_t *tree);
void gfx_tree_pipelines(void);
/* Draws the wind's pose texture every frame while the wind blows, clears it
   once when it settles. Before anything that draws the tree. */
void gfx_tree_pose_update(const f32 wind[4]);
bool gfx_tree_in_view(const fmat4 *view_proj, fvec3 eye);
/* That pose texture and its nonfiltering sampler, for the animals that sit
   on the tree (life.c). */
void gfx_tree_pose(sg_view *view, sg_sampler *smp);
/* Draws the tree's wood (elements false) or its flowers, buds and leaves
   into the current scene pass, lit through its sun map `map`. */
void gfx_tree_draw(const gfx_view_t *view, const gfx_sun_map_t *map, bool elements);
void gfx_tree_shutdown(void);

/* ---- the garden (garden.c) ---------------------------------------------------- */

/* Garden data and its mark in the arena, held until the upload. */
typedef struct {
    garden_t *garden;
    cell_t *cells;
    size_t mark;
} gfx_garden_build_t;

gfx_garden_build_t gfx_garden_begin(arena_t *perm, const tree_t *tree);
void gfx_garden_upload(arena_t *perm, const tree_t *tree, gfx_garden_build_t build);
void gfx_garden_pipelines(void);
/* Whether the pinhole card is drawn and cast. */
#ifdef CRESCENTS_DEBUG
void gfx_garden_set_card(bool on);
#endif
/* Draws `what` of the garden into the current scene pass: the static parts
   but the ground (opaque), the plants (cut out), or the ground's top. */
enum { GFX_GARDEN_SOLIDS, GFX_GARDEN_PLANTS, GFX_GARDEN_GROUND };
void gfx_garden_draw(const gfx_view_t *view, int what);
void gfx_garden_shutdown(void);
/* The cover map's view (world/garden.h), for the animals' light. */
sg_view gfx_garden_cover(void);

/* ---- the animals (life.c) ------------------------------------------------------ */

/* Finds their sites in the garden as it is built (world/life.h), builds
   their meshes (scratch from `scratch`, given back) and pipelines.
   Returns the scratch's peak use. */
size_t gfx_life_init(arena_t *scratch, const garden_t *g, const tree_t *tree);
/* Draws the LIFE_COUNT animals at `poses` and the nest into the current
   scene pass, after the sky (their wings' blur is blended); NULL: none. */
void gfx_life_draw(const gfx_view_t *view, const life_pose_t *poses);
void gfx_life_shutdown(void);

/* ---- the sky (sky.c) ---------------------------------------------------------- */

/* Builds sky tables 1-3 (recorded now, submitted with the first frame);
   `table_smp` is a linear clamp-to-edge sampler for reading them. */
void sky_init(sg_sampler table_smp);
/* Sky table 4 (see sky.h), with its sampler: linear, wraps in u. */
sg_view    sky_view_texture_view(void);
sg_sampler sky_view_sampler(void);
/* Sky table 5, read with texelFetch. */
sg_view sky_frame_texture_view(void);
sg_view sky_transmittance_texture_view(void);

/* The sun as sky.c builds the tables with it, so the scene uses the same
   numbers: the disc frame (as in eclipse_disc_direction) and, per channel,
   the photosphere's luminance at the disc centre above the atmosphere,
   E0 / (pi tan^2(sun radius)) / (1 - U / 3 - V / 2), kcd/m^2. */
typedef struct {
    fvec3 dir, right, up;
    f32   centre_luminance[3];
} sky_sun_t;
sky_sun_t sky_sun(void);

#endif
