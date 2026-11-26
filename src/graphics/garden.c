#include "core/assert.h"
#include "core/log.h"
#include "graphics/shadow.h"
#include "world/cells.h"
#include "world/shadow_reach.h"
#include "world/garden.h"
#include "world/tree.h"

#include <math.h>

#include <stddef.h>
#include <string.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"
#include "graphics/shader_garden.h"

/* The garden (world/garden.h): one vertex and one u32 index buffer for the
   static parts, drawn part by part with the material as a uniform; one
   instance buffer for every set of plants, drawn set by set over one small
   welded mesh per kind; the cover map as a texture. Casting: every static
   part but the ground, the soil and (while it is off) the card, onto both
   receivers and into the garden sun shadow map; the sets that cast (shrub leaves and
   flowers, fern fronds) with their cheaper cast meshes into the garden sun shadow map,
   posed at rest, and into the accumulated shadow on the ground only from the plants whose
   shadow can reach the path or the gravel for some sun of the slider: the
   lawn takes the plants' shadows from the garden sun shadow map (lighting.glsl's
   sun_share), and a shrub's ten thousand leaves, layered deep, are by far
   the dearest thing to draw for every sun sample. The seat has its own
   subset too: distant plants can shadow it at low sun. */

/* The seat's top, grown by a millimetre so its edges stay on it (sun_share). */
#define SEAT_EDGE_M 0.001f
/* Bounds include wind and plant tips; the shared sun cover adds its
   finite-ray angular margin (world/eclipse.c and shadow_reach.c). */
#define REACH_MARGIN_M 0.15f
#define FERN_HEIGHT_M  0.6f
#define SEAT_CELLS_MAX 2048u
#define SEAT_CELL_M    0.5f
#define PLANTS         (GARDEN_SHRUB_COUNT + GARDEN_FERN_COUNT)
/* The lawn's level of detail: every blade of a tile in view is drawn, the
   light blade (the full one without its row at 0.9) where the tile's
   longest blade spans fewer than LIGHT_PX scene pixels at the tile's nearest
   point. Their outlines part by at most 1.1% of a blade's length (with the
   blade's bend of 50 degrees), so by under half a pixel there. */
#define LIGHT_PX 45.0f
#define LAWN_TOP_M 0.45f /* above every blade's tip, for the tiles' boxes */
/* The shrubs' sets (garden_set_t.shrub) go up sorted into cells of
   SHRUB_CELL_M (world/cells.h); the main view leaves out the cells whose
   grown box is out of view and draws the rest at their levels
   (gfx_level): a flower at the tree's (world/tree_mesh.h), a floret as one
   triangle (garden_floret_mesh) where that moves no outline by a pixel; a
   leaf has one mesh, the kite, exact at every size. */
#define SHRUB_CELL_M    0.5f
#define SHRUB_CELLS_MAX 2048 /* all the shrubs' sets together */
static const tree_level_t LEAF_LEVELS[1] = { { 0, GARDEN_LEAF_VERTICES, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } } };
static const tree_level_t PETAL_LEVELS[2] = {
    { 0, GARDEN_PETAL_VERTICES, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } },
    { GARDEN_PETAL_VERTICES, GARDEN_FLORET_VERTICES, { GARDEN_FLORET_ERROR, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } },
};

static struct {
    sg_buffer vbo, ibo, instances;
    sg_buffer mesh_vbo[GARDEN_KIND_COUNT], mesh_ibo[GARDEN_KIND_COUNT], cast_vbo[GARDEN_KIND_COUNT];
    int       cast_vertices[GARDEN_KIND_COUNT];
    f32       cast_extent[GARDEN_KIND_COUNT];
    cell_t   *seat_cells;
    u32       seat_cell_first[GARDEN_MAX_SETS + 1];
    bool      seat_visible[SEAT_CELLS_MAX], seat_part_visible[GARDEN_MAX_PARTS];
    f32       part_lo[GARDEN_MAX_PARTS][3], part_hi[GARDEN_MAX_PARTS][3];
    f32       mesh_reach[GARDEN_KIND_COUNT]; /* the farthest a vertex of any level lies from the origin, sizes */
    sg_buffer light_vbo, light_ibo; /* garden_blade_light_mesh */
    u32       lawn_set, lawn_tiles[GARDEN_LAWN_TILES * GARDEN_LAWN_TILES + 1];
    f32       lawn_longest[GARDEN_LAWN_TILES * GARDEN_LAWN_TILES]; /* each tile's longest blade, m */
    garden_part_t parts[GARDEN_MAX_PARTS];
    u32           part_count;
    garden_set_t  sets[GARDEN_MAX_SETS];
    u32           set_count;
    cell_t       *cells[GARDEN_MAX_SETS]; /* a shrub set's cells, else NULL */
    u32           cell_count[GARDEN_MAX_SETS];
    f32           drift[GARDEN_MAX_SETS]; /* the farthest the wind moves an instance of the set, m */
    sg_buffer     casters[GFX_RECEIVER_COUNT];     /* plants reaching each hard receiver */
    bool          part_reaches[GARDEN_MAX_PARTS][GFX_RECEIVER_COUNT];
    u32           caster_first[GFX_RECEIVER_COUNT][GARDEN_MAX_SETS];
    u32           caster_count[GFX_RECEIVER_COUNT][GARDEN_MAX_SETS];
    sg_image      cover, bond;
    sg_view       cover_view, bond_view;
    sg_shader     ground_shd, solid_shd, plant_shd, cast_static_shd, cast_plant_shd, map_static_shd, map_plant_shd;
    sg_pipeline   ground_pip, solid_pip, plant_pip, cast_static_pip, cast_plant_pip, map_static_pip, map_plant_pip;
    sg_pipeline   mask_static_pip, mask_plant_pip; /* gfx_garden_cast_mask */
#ifdef CRESCENTS_DEBUG
    bool          card;
#endif
    bool          initialized;
} gd;

/* The scanned material a static part reads, or -1. */
static int part_material(garden_material_t m) {
    switch (m) {
    case GARDEN_MAT_SOIL: return GFX_MATERIAL_SOIL;
    case GARDEN_MAT_CUT_STONE: return GFX_MATERIAL_STONE;
    case GARDEN_MAT_ROCK: return GFX_MATERIAL_ROCK;
    case GARDEN_MAT_WOOD: return GFX_MATERIAL_WOOD;
    case GARDEN_MAT_STEM: return GFX_MATERIAL_BARK;
    default: return -1;
    }
}

/* Only a debug build has the card (world/props.c). */
static bool part_shown(const garden_part_t *p) {
#ifdef CRESCENTS_DEBUG
    return p->material != GARDEN_MAT_CARD || gd.card;
#else
    (void)p;
    return true;
#endif
}

static bool part_casts(const garden_part_t *p) {
    return p->material != GARDEN_MAT_GROUND && p->material != GARDEN_MAT_SOIL && p->material != GARDEN_MAT_CUT_STONE &&
           part_shown(p);
}

/* Whether part i casts onto receiver r (see part_reaches). */
static bool part_casts_onto(u32 i, u32 r) {
    return part_casts(&gd.parts[i]) && gd.part_reaches[i][r];
}

/* Grass, lawn flowers and fallen petals cast nothing and take the
   ground's rule for the sun; a lawn flower's head rides on its stem. */
static bool set_lying(const garden_set_t *s) {
    return !s->casts && !s->shrub;
}

/* The levels a kind's welded mesh holds, the full mesh first. */
static const tree_level_t *kind_levels(garden_kind_t kind, int *count) {
    static const tree_level_t blade = { 0, GARDEN_BLADE_VERTICES, { 0 }, { 0 } },
                              frond = { 0, GARDEN_FROND_VERTICES, { 0 }, { 0 } },
                              shoot = { 0, TREE_STALK_VERTICES, { 0 }, { 0 } },
                              cyme = { 0, GARDEN_CYME_VERTICES, { 0 }, { 0 } };
    *count = 1;
    switch (kind) {
    case GARDEN_KIND_CYME: return &cyme;
    case GARDEN_KIND_SHOOT: return &shoot;
    case GARDEN_KIND_BLADE: return &blade;
    case GARDEN_KIND_LEAF: return LEAF_LEVELS;
    case GARDEN_KIND_FLOWER: *count = TREE_FLOWER_LEVEL_COUNT; return TREE_FLOWER_LEVELS;
    case GARDEN_KIND_FROND: return &frond;
    default: *count = 2; return PETAL_LEVELS;
    }
}

/* The full mesh of a set's kind. */
static const tree_level_t *full_mesh(const garden_set_t *s) {
    int count;
    return kind_levels(s->kind, &count);
}

static sg_vertex_layout_state static_layout(int pos, int normal, int uv, int sky_param) {
    sg_vertex_layout_state l = { .buffers[0] = { .stride = sizeof(garden_vertex_t) } };
    l.attrs[pos] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3,
                                           .offset = offsetof(garden_vertex_t, pos) };
    if (normal >= 0) {
        l.attrs[normal]    = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3,
                                                     .offset = offsetof(garden_vertex_t, normal) };
        l.attrs[uv]        = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT2,
                                                     .offset = offsetof(garden_vertex_t, uv) };
        l.attrs[sky_param] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT2,
                                                     .offset = offsetof(garden_vertex_t, sky) };
    }
    return l;
}

/* A negative slot is an attribute the shader does not take. */
static sg_vertex_layout_state plant_layout(int pos, int normal, int uv, int inst_pos, int inst_quat, int inst_data,
                                           int inst_color) {
    sg_vertex_layout_state l = {
        .buffers = {
            [0] = { .stride = sizeof(tree_element_vertex_t) },
            [1] = { .stride = sizeof(garden_instance_t), .step_func = SG_VERTEXSTEP_PER_INSTANCE },
        },
    };
    l.attrs[pos] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3, .buffer_index = 0,
                                           .offset = offsetof(tree_element_vertex_t, pos) };
    if (normal >= 0)
        l.attrs[normal] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3, .buffer_index = 0,
                                                  .offset = offsetof(tree_element_vertex_t, normal) };
    l.attrs[uv]        = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT2, .buffer_index = 0,
                                                 .offset = offsetof(tree_element_vertex_t, uv) };
    l.attrs[inst_pos]  = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT4, .buffer_index = 1,
                                                 .offset = offsetof(garden_instance_t, pos) };
    l.attrs[inst_quat] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT4, .buffer_index = 1,
                                                 .offset = offsetof(garden_instance_t, quat) };
    l.attrs[inst_data] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3, .buffer_index = 1,
                                                 .offset = offsetof(garden_instance_t, seed) };
    if (inst_color >= 0)
        l.attrs[inst_color] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_UBYTE4N, .buffer_index = 1,
                                                      .offset = offsetof(garden_instance_t, color) };
    return l;
}

static f32 mesh_extent(const tree_element_vertex_t *v, int count) {
    f32 extent = 0;
    for (int i = 0; i < count; i++) {
        const f32 *p = v[i].pos;
        extent = fmaxf(extent, sqrtf(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]));
    }
    return extent;
}

static void make_meshes(arena_t *scratch) {
    size_t mark = scratch->used; /* the flower's levels are too large for the stack */
    STATIC_ASSERT(TREE_FLOWER_LEVEL_VERTICES >= GARDEN_FROND_VERTICES && TREE_FLOWER_LEVEL_VERTICES >= GARDEN_BLADE_VERTICES &&
                      TREE_FLOWER_LEVEL_VERTICES >= GARDEN_CYME_VERTICES &&
                      TREE_FLOWER_LEVEL_VERTICES >= GARDEN_LEAF_VERTICES &&
                      TREE_FLOWER_LEVEL_VERTICES >= GARDEN_PETAL_VERTICES + GARDEN_FLORET_VERTICES,
                  "one list holds any plant mesh");
    tree_element_vertex_t *list = ARENA_NEW_N(scratch, tree_element_vertex_t, TREE_FLOWER_LEVEL_VERTICES);
    static const char *labels[GARDEN_KIND_COUNT] = { "garden-blade", "garden-leaf", "garden-flower",
                                                     "garden-frond", "garden-petal", "garden-shoot", "garden-cyme" };
    for (int k = 0; k < GARDEN_KIND_COUNT; k++) {
        u32 n = 0;
        switch ((garden_kind_t)k) {
        case GARDEN_KIND_BLADE:  garden_blade_mesh(list);  n = GARDEN_BLADE_VERTICES; break;
        case GARDEN_KIND_LEAF:   garden_leaf_mesh(list);   n = GARDEN_LEAF_VERTICES; break;
        case GARDEN_KIND_FLOWER: tree_flower_levels(list); n = TREE_FLOWER_LEVEL_VERTICES; break;
        case GARDEN_KIND_FROND:  garden_frond_mesh(list);  n = GARDEN_FROND_VERTICES; break;
        case GARDEN_KIND_CYME: garden_cyme_mesh(list); n = GARDEN_CYME_VERTICES; break;
        case GARDEN_KIND_SHOOT:
            tree_stalk_mesh(list, 0, .003f, -1, .012f, false);
            n = TREE_STALK_VERTICES;
            break;
        case GARDEN_KIND_PETAL:
            garden_petal_mesh(list);
            garden_floret_mesh(list + GARDEN_PETAL_VERTICES);
            n = GARDEN_PETAL_VERTICES + GARDEN_FLORET_VERTICES;
            break;
        default: break;
        }
        gfx_welded(scratch, list, n, labels[k], &gd.mesh_vbo[k], &gd.mesh_ibo[k]);
        /* A broader leaf is drawn up to twice as wide (garden.glsl). */
        for (u32 i = 0; i < n; i++) {
            const f32 *p = list[i].pos;
            f32 x = k == GARDEN_KIND_LEAF ? 2.0f * p[0] : p[0];
            gd.mesh_reach[k] = fmaxf(gd.mesh_reach[k], sqrtf(x * x + p[1] * p[1] + p[2] * p[2]));
        }
    }
    garden_blade_light_mesh(list);
    gfx_welded(scratch, list, GARDEN_BLADE_LIGHT_VERTICES, "garden-blade-light", &gd.light_vbo, &gd.light_ibo);
    /* The cast meshes of the kinds that cast. */
    tree_leaf_shadow_mesh(list);
    gd.cast_vbo[GARDEN_KIND_LEAF]      = gfx_buffer(list, TREE_LEAF_SHADOW_VERTICES * sizeof *list, false, "garden-leaf-cast");
    gd.cast_vertices[GARDEN_KIND_LEAF] = TREE_LEAF_SHADOW_VERTICES;
    gd.cast_extent[GARDEN_KIND_LEAF] = mesh_extent(list, TREE_LEAF_SHADOW_VERTICES);
    tree_flower_shadow_mesh(list);
    gd.cast_vbo[GARDEN_KIND_FLOWER]      = gfx_buffer(list, TREE_FLOWER_SHADOW_VERTICES * sizeof *list, false,
                                                      "garden-flower-cast");
    gd.cast_vertices[GARDEN_KIND_FLOWER] = TREE_FLOWER_SHADOW_VERTICES;
    gd.cast_extent[GARDEN_KIND_FLOWER] = mesh_extent(list, TREE_FLOWER_SHADOW_VERTICES);
    gd.cast_vbo[GARDEN_KIND_CYME] = gfx_buffer(list, TREE_FLOWER_SHADOW_VERTICES * sizeof *list, false, "garden-cyme-cast");
    gd.cast_vertices[GARDEN_KIND_CYME] = TREE_FLOWER_SHADOW_VERTICES;
    gd.cast_extent[GARDEN_KIND_CYME] = gd.cast_extent[GARDEN_KIND_FLOWER];
    garden_frond_shadow_mesh(list);
    gd.cast_vbo[GARDEN_KIND_FROND]      = gfx_buffer(list, GARDEN_FROND_SHADOW_VERTICES * sizeof *list, false,
                                                     "garden-frond-cast");
    gd.cast_vertices[GARDEN_KIND_FROND] = GARDEN_FROND_SHADOW_VERTICES;
    gd.cast_extent[GARDEN_KIND_FROND] = mesh_extent(list, GARDEN_FROND_SHADOW_VERTICES);
    scratch->used = mark;
}

/* Cyme instances carry their hinge height in sway. A .16 rad turn
   moves a point within .16 m of the hinge by at most .026 m. */
static f32 plant_travel(const garden_instance_t *in) {
    return in->sway < 0.0f ? .026f : in->sway;
}

/* Plant p (shrubs, then ferns): its base, reach and height. */
static void plant(u32 p, f32 *x, f32 *z, f32 *r, f32 *h) {
    if (p < GARDEN_SHRUB_COUNT) {
        *x = GARDEN_SHRUBS[p].x, *z = GARDEN_SHRUBS[p].z, *r = GARDEN_SHRUBS[p].radius, *h = GARDEN_SHRUBS[p].height;
    } else {
        const garden_fern_t *f = &GARDEN_FERNS[p - GARDEN_SHRUB_COUNT];
        *x = f->x, *z = f->z, *r = f->radius, *h = FERN_HEIGHT_M;
    }
}

/* Sweep an enclosing box against the seat, or the path and a conservative
   gravel rectangle. Receiver bounds stop at the slab: no near-horizon
   projection is followed past its edge. */
static bool box_reaches(const eclipse_sun_sweep_t *sweep, const f32 lo[3], const f32 hi[3], u32 receiver) {
    f32 lower[3], upper[3];
    for (int c = 0; c < 3; c++) {
        lower[c] = lo[c] - REACH_MARGIN_M;
        upper[c] = hi[c] + REACH_MARGIN_M;
    }
    if (receiver == GFX_RECEIVER_SEAT) {
        const f32 rlo[3] = { GARDEN_SEAT_X0, GARDEN_SEAT_Y,
                             GARDEN_BENCH_Z - 0.5f * GARDEN_BENCH_LENGTH_M };
        const f32 rhi[3] = { GARDEN_SEAT_X1, GARDEN_SEAT_Y,
                             GARDEN_BENCH_Z + 0.5f * GARDEN_BENCH_LENGTH_M };
        return shadow_sweep_reaches(sweep, lower, upper, rlo, rhi, NULL);
    }
    const f32 path_lo[3] = { GARDEN_PATH_X0, 0, -WORLD_SLAB_HALF_SIZE_M };
    const f32 path_hi[3] = { GARDEN_PATH_X1, 0, WORLD_SLAB_HALF_SIZE_M };
    if (shadow_sweep_reaches(sweep, lower, upper, path_lo, path_hi, NULL))
        return true;
    f32 gravel_lo[2], gravel_hi[2];
    garden_gravel_bounds(gravel_lo, gravel_hi);
    f32 rlo[3] = { fmaxf(gravel_lo[0], -WORLD_SLAB_HALF_SIZE_M), 0,
                    fmaxf(gravel_lo[1], -WORLD_SLAB_HALF_SIZE_M) };
    f32 rhi[3] = { fminf(gravel_hi[0], WORLD_SLAB_HALF_SIZE_M), 0,
                    fminf(gravel_hi[1], WORLD_SLAB_HALF_SIZE_M) };
    return shadow_sweep_reaches(sweep, lower, upper, rlo, rhi, NULL);
}

/* A dome's box includes its whole continuous height range, rather than
   eight projected heights that can jump over a receiver at low sun. */
static bool plant_reaches(const eclipse_sun_sweep_t *sweep, u32 p, u32 receiver) {
    f32 x, z, r, h;
    plant(p, &x, &z, &r, &h);
    f32 base = garden_height(x, z);
    const f32 lo[3] = { x - r, base, z - r }, hi[3] = { x + r, base + h, z + r };
    return box_reaches(sweep, lo, hi, receiver);
}

/* Which receivers each static part casts onto. The shrubs' stems stand
   inside their foliage and cast into the garden sun shadow map only. */
static void find_part_reach(const garden_t *g, const eclipse_sun_sweep_t *sweep) {
    for (u32 p = 0; p < g->part_count; p++) {
        f32 lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        for (u32 i = 0; i < g->parts[p].index_count; i++) {
            const f32 *v = g->vertices[g->indices[g->parts[p].first_index + i]].pos;
            for (int c = 0; c < 3; c++) {
                lo[c] = fminf(lo[c], v[c]);
                hi[c] = fmaxf(hi[c], v[c]);
            }
        }
        for (int c = 0; c < 3; c++) {
            gd.part_lo[p][c] = lo[c] - GFX_CAST_ROUNDING_M;
            gd.part_hi[p][c] = hi[c] + GFX_CAST_ROUNDING_M;
        }
        for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++)
            gd.part_reaches[p][r] = g->parts[p].material != GARDEN_MAT_STEM &&
                                    (g->parts[p].material == GARDEN_MAT_CARD || box_reaches(sweep, lo, hi, r));
        log_event("garden_part", "material=%d triangles=%u onto_ground=%d onto_seat=%d", (int)g->parts[p].material,
                  g->parts[p].index_count / 3, gd.part_reaches[p][0], gd.part_reaches[p][1]);
    }
}

/* The plant an instance belongs to: the nearest in units of its size. */
static u32 instance_plant(const garden_instance_t *a) {
    u32 best = 0;
    f32 best_d = 1.0e30f;
    for (u32 p = 0; p < PLANTS; p++) {
        f32 x, z, r, h;
        plant(p, &x, &z, &r, &h);
        f32 dx = (a->pos[0] - x) / r, dz = (a->pos[2] - z) / r, d = dx * dx + dz * dz;
        if (d < best_d) {
            best_d = d;
            best   = p;
        }
    }
    return best;
}

/* Whether instance a of plant p casts into a receiver's accumulated shadow: the plant's
   shadow reaches that receiver, and a shrub's leaf lies in the outer 5 cm of
   its foliage (plants.c's sky share, (0.4 + 0.6 y) exp(-7 depth), tells
   how deep): the inner leaves shade only the foliage core, which casts
   too. */
static bool casts_receiver(const garden_instance_t *a, u32 p, const bool *reaches, garden_kind_t kind) {
    if (!reaches[p])
        return false;
    if (p >= GARDEN_SHRUB_COUNT || kind != GARDEN_KIND_LEAF)
        return true;
    const garden_shrub_t *s = &GARDEN_SHRUBS[p];
    f32 y = f32_clamp((a->pos[1] - garden_height(s->x, s->z)) / s->height, 0.0f, 1.0f);
    return a->sky >= expf(-7.0f * 0.05f) * (0.40f + 0.60f * y);
}

/* Build each receiver's subset in the already uploaded CPU array's unused
   lawn prefix. Casting sets follow the lawn, so their source data stays
   intact for the next receiver. Upload each subset before reusing the prefix. */
static void make_plant_casters(const garden_t *g, const eclipse_sun_sweep_t *sweep, arena_t *scratch) {
    u32 prefix = g->instance_count;
    for (u32 s = 0; s < g->set_count; s++)
        if (g->sets[s].casts && g->sets[s].first < prefix)
            prefix = g->sets[s].first;
    garden_instance_t *keep = g->instances;
    /* Plant ownership is the same for both receivers. Keep it in scratch
       until both subsets are uploaded. The caster suffix is never moved. */
    STATIC_ASSERT(PLANTS <= 256, "plant indices fit in a byte");
    u8 *owner = ARENA_NEW_N(scratch, u8, g->instance_count - prefix);
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++) {
        bool reaches[PLANTS];
        u32 plants = 0, n = 0;
        for (u32 p = 0; p < PLANTS; p++)
            plants += reaches[p] = plant_reaches(sweep, p, r);
        for (u32 s = 0; s < g->set_count; s++) {
            gd.caster_first[r][s] = n;
            if (!g->sets[s].casts)
                continue;
            for (u32 i = 0; i < g->sets[s].count; i++) {
                u32 index = g->sets[s].first + i;
                const garden_instance_t *a = &g->instances[index];
                if (r == GFX_RECEIVER_GROUND)
                    owner[index - prefix] = (u8)instance_plant(a);
                if (casts_receiver(a, owner[index - prefix], reaches, g->sets[s].kind)) {
                    ASSERT(n < prefix);
                    keep[n++] = *a;
                }
            }
            gd.caster_count[r][s] = n - gd.caster_first[r][s];
        }
        if (r == GFX_RECEIVER_SEAT) {
            /* The main-view cells index full sets, not these receiver subsets. */
            u32 used = 0;
            for (u32 s = 0; s < g->set_count; s++) {
                gd.seat_cell_first[s] = used;
                garden_kind_t kind = g->sets[s].kind;
                garden_instance_t *items = keep + gd.caster_first[r][s];
                u32 count = gd.caster_count[r][s];
                u32 cells = cells_sort(items, count, sizeof *items, SEAT_CELL_M,
                                       gd.seat_cells + used, SEAT_CELLS_MAX - used, scratch);
                for (u32 j = used; j < used + cells; j++) {
                    cell_t *cell = &gd.seat_cells[j];
                    /* Turning about a pivot <= one size from the origin
                       reaches (extent + 2) sizes. Drift is level; fronds
                       instead bend from rest, with t^2 <= 1 and t^4 <= 1. */
                    f32 radius = 0, drift = 0, drop = 0;
                    for (u32 i = cell->first; i < cell->first + cell->count; i++) {
                        const garden_instance_t *in = &items[i];
                        f32 d = 1.031f * plant_travel(in);
                        radius = fmaxf(radius, in->size * (gd.cast_extent[kind] +
                                          (kind == GARDEN_KIND_FROND ? 0.0f : 2.0f)));
                        drift = fmaxf(drift, d);
                        if (kind == GARDEN_KIND_FROND)
                            drop = fmaxf(drop, d*d / (2.0f*in->size));
                    }
                    for (int a = 0; a < 3; a++) {
                        f32 grow = radius + GFX_CAST_ROUNDING_M + (a == 1 ? 0 : drift);
                        cell->lo[a] -= grow + (a == 1 ? drop : 0);
                        cell->hi[a] += grow;
                    }
                }
                used += cells;
            }
            gd.seat_cell_first[g->set_count] = used;
        }
        if (n > 0)
            gd.casters[r] = gfx_buffer(keep, n * sizeof *keep, false,
                                      r == GFX_RECEIVER_GROUND ? "garden-ground-casters" : "garden-seat-casters");
        log_event(r == GFX_RECEIVER_GROUND ? "garden_ground_casters" : "garden_seat_casters",
                  "plants=%u/%u instances=%u", plants, PLANTS, n);
    }
}

gfx_garden_build_t gfx_garden_begin(arena_t *perm, const tree_t *tree) {
    ASSERT(!gd.initialized && tree != NULL);
    gd.seat_cells = ARENA_NEW_N(perm, cell_t, SEAT_CELLS_MAX);
    cell_t *pool = ARENA_NEW_N(perm, cell_t, SHRUB_CELLS_MAX);
    size_t mark = perm->used;
    log_event("garden_build", "begin");
    garden_t *g = ARENA_NEW(perm, garden_t);
    garden_begin(g, perm);
    garden_ground_build(g, tree, perm);
    garden_props_build(g, perm);
    return (gfx_garden_build_t){ .garden = g, .cells = pool, .mark = mark };
}

void gfx_garden_upload(arena_t *perm, const tree_t *tree, gfx_garden_build_t build) {
    log_event("garden_build", "end");
    garden_t *g = build.garden;
    cell_t *const pool = build.cells;
    cell_t *cells = pool;
    size_t peak = gfx_life_init(perm, g, tree);

    /* The shrubs' sets sorted by cell for the main view. Nothing depends on
       an instance's place in its set but the main view's order of drawing:
       the casters take each plant's instances wherever they lie
       (make_plant_casters), a cast counts a texel once whatever covers it
       and the sun map keeps the nearest depth. */
    for (u32 i = 0; i < g->set_count; i++) {
        const garden_set_t *s = &g->sets[i];
        if (!s->shrub)
            continue;
        gd.cells[i]      = cells;
        gd.cell_count[i] = cells_sort(g->instances + s->first, s->count, sizeof(garden_instance_t), SHRUB_CELL_M,
                                      cells, SHRUB_CELLS_MAX - (u32)(cells - pool), perm);
        cells += gd.cell_count[i];
        for (u32 j = 0; j < s->count; j++)
            gd.drift[i] = fmaxf(gd.drift[i], plant_travel(&g->instances[s->first + j]));
        gd.drift[i] *= 1.04f; /* plant_drift's flutter across: sqrt(1 + 0.25^2) */
    }

    gd.vbo       = gfx_buffer(g->vertices, g->vertex_count * sizeof(garden_vertex_t), false, "garden-vertices");
    gd.ibo       = gfx_buffer(g->indices, g->index_count * sizeof(u32), true, "garden-indices");
    gd.instances = gfx_buffer(g->instances, g->instance_count * sizeof(garden_instance_t), false, "garden-instances");
    memcpy(gd.parts, g->parts, sizeof gd.parts);
    memcpy(gd.sets, g->sets, sizeof gd.sets);
    gd.part_count = g->part_count;
    gd.set_count  = g->set_count;
    gd.lawn_set   = g->lawn_set;
    memcpy(gd.lawn_tiles, g->lawn_tiles, sizeof gd.lawn_tiles);
    for (u32 t = 0; t < GARDEN_LAWN_TILES * GARDEN_LAWN_TILES; t++)
        for (u32 i = g->lawn_tiles[t]; i < g->lawn_tiles[t + 1]; i++)
            gd.lawn_longest[t] = fmaxf(gd.lawn_longest[t], g->instances[g->sets[g->lawn_set].first + i].size);
    gd.cover      = sg_make_image(&(sg_image_desc){
        .width        = GARDEN_COVER_SIDE,
        .height       = GARDEN_COVER_SIDE,
        .pixel_format = SG_PIXELFORMAT_RGBA8,
        .data.mip_levels[0] = { g->cover, GARDEN_COVER_SIDE * GARDEN_COVER_SIDE * 4u },
        .label        = "garden-cover",
    });
    gd.cover_view = sg_make_view(&(sg_view_desc){ .texture.image = gd.cover });
    /* The flags' bond as a texture: r + 256 g per half-module. */
    u8 *bond = ARENA_NEW_N(perm, u8, GARDEN_BOND_COLS * GARDEN_BOND_ROWS * 4);
    for (u32 i = 0; i < GARDEN_BOND_COLS * GARDEN_BOND_ROWS; i++) {
        bond[4 * i + 0] = (u8)(GARDEN_BOND[i] & 255u);
        bond[4 * i + 1] = (u8)(GARDEN_BOND[i] >> 8);
    }
    gd.bond = sg_make_image(&(sg_image_desc){
        .width        = GARDEN_BOND_COLS,
        .height       = GARDEN_BOND_ROWS,
        .pixel_format = SG_PIXELFORMAT_RGBA8,
        .data.mip_levels[0] = { bond, GARDEN_BOND_COLS * GARDEN_BOND_ROWS * 4u },
        .label        = "garden-bond",
    });
    gd.bond_view = sg_make_view(&(sg_view_desc){ .texture.image = gd.bond });
    make_meshes(perm);
    size_t reach_mark = perm->used;
    eclipse_sun_sweep_t sweep = eclipse_sun_sweep(perm);
    make_plant_casters(g, &sweep, perm);
    find_part_reach(g, &sweep);
    if (perm->used > peak)
        peak = perm->used;
    perm->used = reach_mark;

    u32 triangles = 0, cast_static[GFX_RECEIVER_COUNT] = { 0 }, cast_plants[GFX_RECEIVER_COUNT] = { 0 };
    for (u32 i = 0; i < gd.part_count; i++) {
        if (gd.parts[i].material != GARDEN_MAT_CARD)
            triangles += gd.parts[i].index_count / 3;
        for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++)
            if (part_casts_onto(i, r))
                cast_static[r] += gd.parts[i].index_count / 3;
    }
    for (u32 i = 0; i < gd.set_count; i++) {
        const garden_set_t *s = &gd.sets[i];
        triangles += s->count * full_mesh(s)->count / 3;
        for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++)
            if (s->casts)
                cast_plants[r] += gd.caster_count[r][i] * (u32)gd.cast_vertices[s->kind] / 3;
        log_event("garden_set", "kind=%d count=%u casts=%d", (int)s->kind, s->count, s->casts ? 1 : 0);
    }
    log_event("garden_init", "vertices=%u triangles=%u parts=%u instances=%u sets=%u perm_peak_kb=%zu "
              "main_triangles=%u cast_triangles_ground=%u cast_triangles_seat=%u",
              g->vertex_count, g->index_count / 3, g->part_count, g->instance_count, g->set_count,
              peak / 1024, triangles, cast_static[0] + cast_plants[0], cast_static[1] + cast_plants[1]);
    perm->used = build.mark;
}

void gfx_garden_pipelines(void) {
    /* The main view: two colour targets (the scene and its sky mask, gfx.c). */
    const sg_depth_state scene_depth = { .pixel_format  = SG_PIXELFORMAT_DEPTH,
                                         .compare       = SG_COMPAREFUNC_LESS_EQUAL,
                                         .write_enabled = true };
    sg_pipeline_desc main = {
        .layout       = static_layout(ATTR_garden_ground_position, ATTR_garden_ground_normal, ATTR_garden_ground_uv,
                                      ATTR_garden_ground_sky_param),
        .index_type   = SG_INDEXTYPE_UINT32,
        .depth        = scene_depth,
        .color_count  = 2,
        .colors       = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
                          [1] = { .pixel_format = SG_PIXELFORMAT_R8 } },
        .sample_count = GFX_SCENE_SAMPLES,
        .cull_mode    = SG_CULLMODE_BACK,
        .face_winding = SG_FACEWINDING_CCW,
    };
    STATIC_ASSERT(ATTR_garden_ground_position == ATTR_garden_solid_position &&
                  ATTR_garden_ground_normal == ATTR_garden_solid_normal && ATTR_garden_ground_uv == ATTR_garden_solid_uv &&
                  ATTR_garden_ground_sky_param == ATTR_garden_solid_sky_param, "one layout for both");
    gd.ground_shd = sg_make_shader(garden_ground_shader_desc(SG_BACKEND_WGPU));
    main.shader   = gd.ground_shd;
    main.label    = "garden-ground";
    gd.ground_pip = sg_make_pipeline(&main);
    gd.solid_shd  = sg_make_shader(garden_solid_shader_desc(SG_BACKEND_WGPU));
    main.shader   = gd.solid_shd;
    main.label    = "garden-solid";
    gd.solid_pip  = sg_make_pipeline(&main);
    gd.plant_shd  = sg_make_shader(garden_plant_shader_desc(SG_BACKEND_WGPU));
    main.shader   = gd.plant_shd;
    main.layout   = plant_layout(ATTR_garden_plant_position, ATTR_garden_plant_normal, ATTR_garden_plant_uv,
                                 ATTR_garden_plant_inst_pos, ATTR_garden_plant_inst_quat, ATTR_garden_plant_inst_data,
                                 ATTR_garden_plant_inst_color);
    main.index_type = SG_INDEXTYPE_UINT16;
    main.cull_mode  = SG_CULLMODE_NONE; /* thin, two-sided */
    main.label      = "garden-plants";
    gd.plant_pip    = sg_make_pipeline(&main);

    /* The casts onto a receiver, once a frame (gfx_garden_cast): MAX into
       R of its count only, every fragment written, depth neither tested
       nor written. */
    sg_pipeline_desc cast = {
        .depth        = { .pixel_format = SG_PIXELFORMAT_DEPTH16, .compare = SG_COMPAREFUNC_ALWAYS },
        .colors[0]    = { .pixel_format = SG_PIXELFORMAT_RG8,
                          .write_mask   = SG_COLORMASK_R,
                          .blend = { .enabled        = true,
                                     .src_factor_rgb = SG_BLENDFACTOR_ONE,
                                     .dst_factor_rgb = SG_BLENDFACTOR_ONE,
                                     .op_rgb         = SG_BLENDOP_MAX } },
        .sample_count = 1,
        .cull_mode    = SG_CULLMODE_NONE,
    };
    gd.cast_static_shd = sg_make_shader(cast_static_shader_desc(SG_BACKEND_WGPU));
    cast.shader        = gd.cast_static_shd;
    cast.layout        = static_layout(ATTR_cast_static_position, -1, -1, -1);
    cast.index_type    = SG_INDEXTYPE_UINT32;
    cast.label         = "garden-cast-static";
    gd.cast_static_pip = sg_make_pipeline(&cast);
    gd.cast_plant_shd  = sg_make_shader(cast_plant_shader_desc(SG_BACKEND_WGPU));
    cast.shader        = gd.cast_plant_shd;
    cast.layout        = plant_layout(ATTR_cast_plant_position, -1, ATTR_cast_plant_uv, ATTR_cast_plant_inst_pos,
                                      ATTR_cast_plant_inst_quat, ATTR_cast_plant_inst_data, -1);
    cast.index_type    = SG_INDEXTYPE_NONE;
    cast.label         = "garden-cast-plants";
    gd.cast_plant_pip  = sg_make_pipeline(&cast);
    /* The same programs into an R8 mask, no depth (gfx_garden_cast_mask). */
    cast.depth         = (sg_depth_state){ .pixel_format = SG_PIXELFORMAT_NONE };
    cast.colors[0]     = (sg_color_target_state){ .pixel_format = SG_PIXELFORMAT_R8 };
    cast.label         = "garden-mask-plants";
    gd.mask_plant_pip  = sg_make_pipeline(&cast);
    cast.shader        = gd.cast_static_shd;
    cast.layout        = static_layout(ATTR_cast_static_position, -1, -1, -1);
    cast.index_type    = SG_INDEXTYPE_UINT32;
    cast.label         = "garden-mask-static";
    gd.mask_static_pip = sg_make_pipeline(&cast);

    /* The garden sun shadow map: depth only. */
    gd.map_static_shd = sg_make_shader(sun_map_static_shader_desc(SG_BACKEND_WGPU));
    gd.map_static_pip = sun_map_pipeline(gd.map_static_shd, static_layout(ATTR_sun_map_static_position, -1, -1, -1),
                                         SG_INDEXTYPE_UINT32, "garden-sun-map-static", false);
    gd.map_plant_shd = sg_make_shader(sun_map_plant_shader_desc(SG_BACKEND_WGPU));
    gd.map_plant_pip = sun_map_pipeline(gd.map_plant_shd,
        plant_layout(ATTR_sun_map_plant_position, -1, ATTR_sun_map_plant_uv, ATTR_sun_map_plant_inst_pos,
                     ATTR_sun_map_plant_inst_quat, ATTR_sun_map_plant_inst_data, -1),
        SG_INDEXTYPE_NONE, "garden-sun-map-plants", false);
    gd.initialized    = true;
}

#ifdef CRESCENTS_DEBUG
void gfx_garden_set_card(bool on) {
    ASSERT(gd.initialized);
    gd.card = on;
}
#endif

u32 gfx_garden_seat_cells(void) {
    return gd.seat_cell_first[gd.set_count];
}

void gfx_garden_seat_prepare(const gfx_seat_query_t *q) {
    ASSERT(gd.initialized);
    for (u32 i = 0; i < gfx_garden_seat_cells(); i++) {
        const cell_t *c = &gd.seat_cells[i];
        gd.seat_visible[i] = shadow_cone_reaches(&q->cone, c->lo, c->hi, q->lo, q->hi);
    }
    for (u32 i = 0; i < gd.part_count; i++)
        gd.seat_part_visible[i] = shadow_cone_reaches(&q->cone, gd.part_lo[i], gd.part_hi[i], q->lo, q->hi);
}

/* The static parts that cast onto `receiver` (all that cast for
   GFX_RECEIVER_COUNT: the garden sun shadow map), then the sets that cast, with the
   pipelines and vertex uniforms given; *kind (in params) is set to each
   set's kind. plants: 1 the receiver's subset, 2 all (the garden sun shadow map). */
static void draw_casters(u32 receiver, sg_pipeline static_pip, sg_pipeline plant_pip, int ub, void *params, size_t size,
                         f32 *kind, int plants, const cast_once_params_t *once) {
    sg_apply_pipeline(static_pip);
    sg_apply_bindings(&(sg_bindings){ .vertex_buffers[0] = gd.vbo, .index_buffer = gd.ibo });
    sg_apply_uniforms(ub, &(sg_range){ params, size });
    if (once)
        sg_apply_uniforms(UB_cast_once_params, &(sg_range){ once, sizeof *once });
    bool seat = receiver == GFX_RECEIVER_SEAT;
    for (u32 i = 0; i < gd.part_count; i++)
        if ((receiver == GFX_RECEIVER_COUNT ? part_casts(&gd.parts[i]) : part_casts_onto(i, receiver)) &&
            (!seat || gd.seat_part_visible[i]))
            sg_draw((int)gd.parts[i].first_index, (int)gd.parts[i].index_count, 1);
    sg_apply_pipeline(plant_pip);
    for (u32 i = 0; i < gd.set_count; i++) {
        const garden_set_t *s = &gd.sets[i];
        u32 count = plants == 2 ? s->count : gd.caster_count[receiver][i];
        if (!s->casts || count == 0)
            continue;
        sg_apply_bindings(&(sg_bindings){
            .vertex_buffers        = { gd.cast_vbo[s->kind], plants == 2 ? gd.instances : gd.casters[receiver] },
            .vertex_buffer_offsets = { 0, (int)((plants == 2 ? s->first : gd.caster_first[receiver][i]) * sizeof(garden_instance_t)) },
        });
        *kind = (f32)s->kind;
        sg_apply_uniforms(ub, &(sg_range){ params, size });
        if (once)
            sg_apply_uniforms(UB_cast_once_params, &(sg_range){ once, sizeof *once });
        int vertices = gd.cast_vertices[s->kind];
        if (seat) {
            u32 first = 0, run = 0;
            for (u32 j = gd.seat_cell_first[i]; j < gd.seat_cell_first[i+1]; j++) {
                if (!gd.seat_visible[j]) continue;
                const cell_t *cell = &gd.seat_cells[j];
                if (cell->first != first + run) {
                    if (run) sg_draw_ex(0, vertices, (int)run, 0, (int)first);
                    first = cell->first; run = 0;
                }
                run += cell->count;
            }
            if (run) sg_draw_ex(0, vertices, (int)run, 0, (int)first);
        } else {
            sg_draw(0, vertices, (int)count);
        }
    }
}

void gfx_garden_cast(const gfx_cast_t *cast, u32 receiver, u32 samples) {
    ASSERT(gd.initialized && receiver < GFX_RECEIVER_COUNT && samples >= 1 && samples <= 255);
    STATIC_ASSERT(sizeof(cast_params_t) == sizeof(gfx_cast_t), "gfx_cast_t is cast.glsl's uniform block");
    cast_params_t p;
    memcpy(&p, cast, sizeof p);
    cast_once_params_t once = { .once = { ((f32)samples + 0.25f) / 255.0f, 0.0f, 0.0f, 0.0f } };
    draw_casters(receiver, gd.cast_static_pip, gd.cast_plant_pip, UB_cast_params, &p, sizeof p, &p.wind[2],
                 1, &once);
}

void gfx_garden_cast_mask(const gfx_cast_t *cast, u32 receiver) {
    ASSERT(gd.initialized && receiver < GFX_RECEIVER_COUNT);
    cast_params_t p;
    memcpy(&p, cast, sizeof p);
    cast_once_params_t once = { .once = { 1.0f, 0.0f, 0.0f, 0.0f } };
    draw_casters(receiver, gd.mask_static_pip, gd.mask_plant_pip, UB_cast_params, &p, sizeof p, &p.wind[2], 1, &once);
}

void gfx_garden_cast_map(const fmat4 *view_proj) {
    ASSERT(gd.initialized);
    /* At rest: a shrub's leaves move a centimetre or so, and the map is
       drawn only when the sun moves. */
    sun_map_vs_params_t p = { .sun_view_proj = *view_proj };
    draw_casters(GFX_RECEIVER_COUNT, gd.map_static_pip, gd.map_plant_pip, UB_sun_map_vs_params, &p, sizeof p, &p.wind[2],
                 2, NULL);
}

/* The lawn tile by tile: every blade of those in view, the full or the light
   blade by size on screen (LIGHT_PX). The plant pipeline and the bindings'
   samplers and views are the caller's; this binds the meshes and the
   instances. */
static void draw_lawn(const gfx_view_t *view, garden_vs_params_t *vs, garden_fs_params_t *fs) {
    const garden_set_t *s = &gd.sets[gd.lawn_set];
    vs->wind[2] = fs->sun[3] = (f32)GARDEN_KIND_BLADE;
    vs->wind[3] = 0.0f;
    vs->eye[3]  = view->pixel_rad;
    fs->eye[3]  = 1.0f;
    sg_apply_uniforms(UB_garden_vs_params, &(sg_range){ vs, sizeof *vs });
    sg_apply_uniforms(UB_garden_fs_params, &(sg_range){ fs, sizeof *fs });
    for (u32 t = 0; t < GARDEN_LAWN_TILES * GARDEN_LAWN_TILES; t++) {
        u32 first = gd.lawn_tiles[t], count = gd.lawn_tiles[t + 1] - first;
        f32 lo[3] = { -5.0f + (f32)(t % GARDEN_LAWN_TILES) * GARDEN_LAWN_TILE_M, 0.0f,
                      -5.0f + (f32)(t / GARDEN_LAWN_TILES) * GARDEN_LAWN_TILE_M };
        f32 hi[3] = { lo[0] + GARDEN_LAWN_TILE_M, LAWN_TOP_M, lo[2] + GARDEN_LAWN_TILE_M };
        f32 near_w;
        lo[0] -= view->eye.x; hi[0] -= view->eye.x;
        lo[1] -= view->eye.y; hi[1] -= view->eye.y;
        lo[2] -= view->eye.z; hi[2] -= view->eye.z;
        if (count == 0 || gfx_box_outside(&view->view_proj, lo, hi, &near_w))
            continue;
        bool light = near_w > 0.0f && gd.lawn_longest[t] / (near_w * view->pixel_rad) < LIGHT_PX;
        sg_apply_bindings(&(sg_bindings){
            .vertex_buffers        = { light ? gd.light_vbo : gd.mesh_vbo[GARDEN_KIND_BLADE], gd.instances },
            .vertex_buffer_offsets = { 0, (int)((s->first + first) * sizeof(garden_instance_t)) },
            .index_buffer          = light ? gd.light_ibo : gd.mesh_ibo[GARDEN_KIND_BLADE],
            .views                 = { [VIEW_cover_tex] = gd.cover_view, [VIEW_ground_tex] = shadow_receiver(GFX_RECEIVER_GROUND)->history,
                                       [VIEW_frame_tex] = view->frame_tex, [VIEW_seat_tex] = shadow_receiver(GFX_RECEIVER_SEAT)->history,
                                       [VIEW_sun_map_tex] = sun_map_props()->view },
            .samplers              = { [SMP_history_smp] = view->linear_smp, [SMP_frame_smp] = view->linear_smp,
                                       [SMP_sun_map_smp] = sun_map_props()->smp },
        });
        sg_draw(0, light ? GARDEN_BLADE_LIGHT_VERTICES : GARDEN_BLADE_VERTICES, (int)count);
    }
}

/* Instances [first, first + count) of a set (counted from its first) at `level`. */
static void draw_run(const tree_level_t *level, u32 first, u32 count) {
    if (count > 0)
        sg_draw_ex((int)level->first, (int)level->count, (int)count, 0, (int)first);
}

/* A shrub's set, its mesh and instances bound, cell by cell: none of a cell
   whose box, grown by its largest element's reach and the wind's drift, is
   out of view; else the level for the size on screen of its largest
   element at the nearest depth of its positions (gfx_level). From the
   eye's side along z (the cells sort along z first, as the tree's), so the
   near leaves hide the far before they are shaded; neighbouring cells at
   one level are one draw. */
static void draw_cells(const gfx_view_t *view, u32 i) {
    int count;
    const tree_level_t *levels = kind_levels(gd.sets[i].kind, &count);
    const f32 *m = view->view_proj.m;
    bool forward = m[11] >= 0.0f; /* clip w grows with z */
    int run_level = 0;
    u32 run_first = 0, run_count = 0;
    for (u32 n = 0; n < gd.cell_count[i]; n++) {
        const cell_t *cell = &gd.cells[i][forward ? n : gd.cell_count[i] - 1 - n];
        f32 grow = gd.mesh_reach[gd.sets[i].kind] * cell->size + gd.drift[i], near_w;
        f32 lo[3] = { (cell->lo[0] - view->eye.x) - grow, (cell->lo[1] - view->eye.y) - grow,
                      (cell->lo[2] - view->eye.z) - grow };
        f32 hi[3] = { (cell->hi[0] - view->eye.x) + grow, (cell->hi[1] - view->eye.y) + grow,
                      (cell->hi[2] - view->eye.z) + grow };
        if (gfx_box_outside(&view->view_proj, lo, hi, &near_w))
            continue;
        near_w += grow * (fabsf(m[3]) + fabsf(m[7]) + fabsf(m[11])); /* the positions' box, as gfx_tree_draw */
        int level = near_w > 0.0f ? gfx_level(levels, count, cell->size / (near_w * view->pixel_rad), near_w * view->pixel_rad * GFX_FADE_PIXELS) : 0;
        if (level == run_level && cell->first == run_first + run_count) {
            run_count += cell->count;
        } else if (level == run_level && cell->first + cell->count == run_first) {
            run_first = cell->first;
            run_count += cell->count;
        } else {
            draw_run(&levels[run_level], run_first, run_count);
            run_level = level;
            run_first = cell->first;
            run_count = cell->count;
        }
    }
    draw_run(&levels[run_level], run_first, run_count);
}

void gfx_garden_draw(const gfx_view_t *view, int what) {
    ASSERT(gd.initialized);
    const gfx_sun_map_t  *props  = sun_map_props();
    const gfx_receiver_t *ground = shadow_receiver(GFX_RECEIVER_GROUND), *seat = shadow_receiver(GFX_RECEIVER_SEAT);
    garden_vs_params_t vs = {
        .view_proj = view->view_proj,
        .eye       = { view->eye.x, view->eye.y, view->eye.z, view->pixel_rad },
        .wind      = { view->wind[0], view->wind[1], 0.0f, 0.0f },
    };
    garden_fs_params_t fs = {
        .prop_view_proj = props->view_proj,
        .sun            = { view->sun.x, view->sun.y, view->sun.z, 0.0f },
        .prop_map       = { props->params[0], props->params[1], props->params[2], props->params[3] },
        .ground         = { ground->u[0], shadow_history_scale(), GARDEN_SEAT_Y, 0.0f },
        .seat_u         = { seat->u[0], seat->u[1], seat->u[2], seat->u[3] },
        .seat_v         = { seat->v[0], seat->v[1], seat->v[2], seat->v[3] },
        .seat           = { GARDEN_SEAT_X0 - SEAT_EDGE_M, GARDEN_SEAT_X1 + SEAT_EDGE_M,
                            GARDEN_BENCH_Z - 0.5f * GARDEN_BENCH_LENGTH_M - SEAT_EDGE_M,
                            GARDEN_BENCH_Z + 0.5f * GARDEN_BENCH_LENGTH_M + SEAT_EDGE_M },
        .eye            = { view->eye.x, view->eye.y, view->eye.z, 0.0f },
        .path           = { GARDEN_PATH_X0, GARDEN_PATH_X1, GARDEN_SETT_M, GARDEN_BOND_ROW_M },
        .trunk          = { TREE_BASE_X, TREE_BASE_Z, 0.0f, 0.0f },
        .section        = { GARDEN_FLAG_DEPTH_M, GARDEN_SETT_DEPTH_M, GARDEN_SAND_DEPTH_M, GARDEN_SUB_BASE_DEPTH_M },
        .horizons       = { GARDEN_TURF_M, GARDEN_TURF_M + GARDEN_HUMUS_M, GARDEN_TURF_M + GARDEN_HUMUS_M + GARDEN_TOPSOIL_M,
                            0.0f },
    };
    sg_sampler mat_smp = gfx_texture_sampler(), lin = view->linear_smp;

    /* The static parts: the ground's top alone, or every other. */
    if (what != GFX_GARDEN_PLANTS) {
        sg_apply_pipeline(what == GFX_GARDEN_GROUND ? gd.ground_pip : gd.solid_pip);
        sg_apply_uniforms(UB_garden_vs_params, &SG_RANGE(vs));
    }
    for (u32 i = 0; i < gd.part_count && what != GFX_GARDEN_PLANTS; i++) {
        const garden_part_t *part = &gd.parts[i];
        if (!part_shown(part) || (part->material == GARDEN_MAT_GROUND) != (what == GFX_GARDEN_GROUND))
            continue;
        sg_bindings b = {
            .vertex_buffers[0] = gd.vbo,
            .index_buffer      = gd.ibo,
            .samplers          = { [SMP_material_smp] = mat_smp, [SMP_history_smp] = lin, [SMP_frame_smp] = lin },
        };
        b.views[VIEW_cover_tex]  = gd.cover_view;
        b.views[VIEW_ground_tex] = ground->history;
        b.views[VIEW_frame_tex]  = view->frame_tex;
        b.views[VIEW_lawn_diff_tex] = gfx_texture(GFX_MATERIAL_LAWN, GFX_MAP_DIFFUSE);
        b.views[VIEW_bond_tex]      = gd.bond_view;
        if (part->material == GARDEN_MAT_GROUND) {
            b.views[VIEW_lawn_nor_tex]    = gfx_texture(GFX_MATERIAL_LAWN, GFX_MAP_NORMAL);
            b.views[VIEW_lawn_arm_tex]    = gfx_texture(GFX_MATERIAL_LAWN, GFX_MAP_ARM);
            b.views[VIEW_stone_diff_tex]  = gfx_texture(GFX_MATERIAL_STONE, GFX_MAP_DIFFUSE);
            b.views[VIEW_stone_nor_tex]   = gfx_texture(GFX_MATERIAL_STONE, GFX_MAP_NORMAL);
            b.views[VIEW_stone_arm_tex]   = gfx_texture(GFX_MATERIAL_STONE, GFX_MAP_ARM);
            b.views[VIEW_gravel_diff_tex] = gfx_texture(GFX_MATERIAL_GRAVEL, GFX_MAP_DIFFUSE);
            b.views[VIEW_gravel_nor_tex]  = gfx_texture(GFX_MATERIAL_GRAVEL, GFX_MAP_NORMAL);
            b.views[VIEW_gravel_arm_tex]  = gfx_texture(GFX_MATERIAL_GRAVEL, GFX_MAP_ARM);
            b.views[VIEW_seat_tex]        = seat->history;
            b.views[VIEW_sun_map_tex]     = props->view;
            b.samplers[SMP_sun_map_smp]   = props->smp;
        } else {
            int m = part_material(part->material);
            gfx_material_t tm = m >= 0 ? (gfx_material_t)m : GFX_MATERIAL_WOOD; /* bound, not read */
            b.views[VIEW_mat_diff_tex] = gfx_texture(tm, GFX_MAP_DIFFUSE);
            b.views[VIEW_mat_nor_tex]  = gfx_texture(tm, GFX_MAP_NORMAL);
            b.views[VIEW_mat_arm_tex]  = gfx_texture(tm, GFX_MAP_ARM);
            b.views[VIEW_seat_tex]     = seat->history;
            b.views[VIEW_sun_map_tex]  = props->view;
            b.samplers[SMP_sun_map_smp] = props->smp;
        }
        sg_apply_bindings(&b);
        fs.sun[3] = (f32)part->material;
        sg_apply_uniforms(UB_garden_fs_params, &SG_RANGE(fs));
        sg_draw((int)part->first_index, (int)part->index_count, 1);
    }

    if (what != GFX_GARDEN_PLANTS)
        return;
    /* The plants. */
    sg_apply_pipeline(gd.plant_pip);
    for (u32 i = 0; i < gd.set_count; i++) {
        const garden_set_t *s = &gd.sets[i];
        if (i == gd.lawn_set) {
            draw_lawn(view, &vs, &fs);
            continue;
        }
        sg_bindings b = {
            .vertex_buffers        = { gd.mesh_vbo[s->kind], gd.instances },
            .vertex_buffer_offsets = { 0, (int)(s->first * sizeof(garden_instance_t)) },
            .index_buffer          = gd.mesh_ibo[s->kind],
            .samplers              = { [SMP_history_smp] = lin, [SMP_frame_smp] = lin, [SMP_sun_map_smp] = props->smp },
        };
        b.views[VIEW_cover_tex]   = gd.cover_view;
        b.views[VIEW_ground_tex]  = ground->history;
        b.views[VIEW_frame_tex]   = view->frame_tex;
        b.views[VIEW_seat_tex]    = seat->history;
        b.views[VIEW_sun_map_tex] = props->view;
        sg_apply_bindings(&b);
        bool lying = set_lying(s);
        vs.wind[2] = fs.sun[3] = (f32)s->kind;
        vs.wind[3] = lying && s->kind == GARDEN_KIND_FLOWER ? 1.0f : 0.0f;
        vs.eye[3]  = view->pixel_rad * (s->kind == GARDEN_KIND_BLADE ? 1.0f : GFX_FADE_PIXELS);
        fs.eye[3]  = lying ? 1.0f : 0.0f;
        sg_apply_uniforms(UB_garden_vs_params, &SG_RANGE(vs));
        sg_apply_uniforms(UB_garden_fs_params, &SG_RANGE(fs));
        if (gd.cells[i] != NULL)
            draw_cells(view, i);
        else
            draw_run(full_mesh(s), 0, s->count);
    }
}

sg_view gfx_garden_cover(void) {
    return gd.cover_view;
}

void gfx_garden_shutdown(void) {
    if (!gd.initialized)
        return;
    gfx_life_shutdown();
    sg_destroy_pipeline(gd.map_plant_pip);
    sg_destroy_pipeline(gd.map_static_pip);
    sg_destroy_pipeline(gd.mask_plant_pip);
    sg_destroy_pipeline(gd.mask_static_pip);
    sg_destroy_pipeline(gd.cast_plant_pip);
    sg_destroy_pipeline(gd.cast_static_pip);
    sg_destroy_pipeline(gd.plant_pip);
    sg_destroy_pipeline(gd.solid_pip);
    sg_destroy_pipeline(gd.ground_pip);
    sg_destroy_shader(gd.map_plant_shd);
    sg_destroy_shader(gd.map_static_shd);
    sg_destroy_shader(gd.cast_plant_shd);
    sg_destroy_shader(gd.cast_static_shd);
    sg_destroy_shader(gd.plant_shd);
    sg_destroy_shader(gd.solid_shd);
    sg_destroy_shader(gd.ground_shd);
    sg_destroy_view(gd.bond_view);
    sg_destroy_image(gd.bond);
    sg_destroy_view(gd.cover_view);
    sg_destroy_image(gd.cover);
    sg_destroy_buffer(gd.light_ibo);
    sg_destroy_buffer(gd.light_vbo);
    for (int k = 0; k < GARDEN_KIND_COUNT; k++) {
        sg_destroy_buffer(gd.cast_vbo[k]);
        sg_destroy_buffer(gd.mesh_ibo[k]);
        sg_destroy_buffer(gd.mesh_vbo[k]);
    }
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++)
        sg_destroy_buffer(gd.casters[r]);
    sg_destroy_buffer(gd.instances);
    sg_destroy_buffer(gd.ibo);
    sg_destroy_buffer(gd.vbo);
    gd.initialized = false;
}
