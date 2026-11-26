#include "core/assert.h"
#include "core/log.h"
#include "graphics/gfx.h"
#include "world/shadow_reach.h"
#include "world/cells.h"
#include "world/garden.h"
#include "world/tree.h"
#include "world/tree_mesh.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"
#include "graphics/shader_tree.h"

/* The wind's branch textures (shaders/wind.glsl): branch b at row
   b / POSE_ROW_BRANCHES, column b % POSE_ROW_BRANCHES. The branch table
   (RGBA32F, static): three texels, (base xyz, length), (unit chord base to
   tip xyz, attach_u), (parent or -1, level, phase, 0). The pose texture
   (RGBA16F, drawn each windy frame): two texels. */
#define POSE_ROW_BRANCHES 64 /* WIND_ROW_BRANCHES in shaders/wind.glsl */

/* The seat's subset covers the whole Path/travel sun family. Mesh/flutter
   and branch wind extents are included before the finite-ray angular margin. */
#define SEAT_REACH_M 0.10f
#define SEAT_CELL_M  0.5f

/* The casts drawn with cast_plain_fs (gfx_internal.h): what stays above
   shadow_cut_y in every pose. The wind (shaders/wind.glsl) moves a point at
   arc fraction u of a branch by the branch's tip offset times w(u) <= 1 plus
   its base's offset, its ancestors' tip offsets times w <= 1. A tip offset
   is at most strength * gust * WIND_FLEX_M / WIND_FLEX_LENGTH_M * length *
   |(WIND_LEAN + WIND_SWAY, WIND_SWAY * WIND_ACROSS)| long, strength and gust
   at most 1, the ratio at most 0.025 per metre (level 2) and the last factor
   sqrt(1 + 0.16^2) = 1.013: WIND_REACH_PER_M of the branch's length. So no
   point moves farther than WIND_REACH_PER_M times the sum of the lengths up
   its chain of branches. An element's flutter turns its local frame about a
   pivot on local y (WIND_FLUTTER_PIVOT: -0.85 flower, 0 leaf, -1.5 bud) by a
   unit quaternion whose x and z are each at most half WIND_FLUTTER_RAD (0.035,
   0.12, 0.035), so it moves a point d sizes from the pivot by at most
   sqrt(2) WIND_FLUTTER_RAD d. Over the cast meshes d is at most 1.15, 1.30
   and 2.50 sizes, a move of 0.06, 0.22 and 0.12 sizes; a point r sizes from
   the origin stays within r + 2 sizes of it with ample room. */
#define WIND_REACH_PER_M 0.026f

/* What an element draw is, in the wind uniform's z (shaders/wind.glsl) and
   tree_fs_params.sun.w. */
enum { KIND_FLOWER, KIND_LEAF, KIND_BUD, KIND_COUNT };
static const int KIND_SHADOW_VERTICES[KIND_COUNT] = { TREE_FLOWER_SHADOW_VERTICES, TREE_LEAF_SHADOW_VERTICES,
                                                      TREE_BUD_SHADOW_VERTICES };

/* The main view's levels of detail per kind (world/tree_mesh.h), each a run
   of the kind's welded mesh, chosen per cell by gfx_level (gfx_internal.h)
   for the size on screen of the cell's largest element at the cell's
   nearest point; the leaf has one. */
static const tree_level_t LEAF_LEVEL[1] = { { 0, TREE_LEAF_VERTICES, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } } };
static const tree_level_t *const KIND_LEVEL[KIND_COUNT] = { TREE_FLOWER_LEVELS, LEAF_LEVEL, TREE_BUD_LEVELS };
static const int KIND_LEVELS[KIND_COUNT] = { TREE_FLOWER_LEVEL_COUNT, 1, TREE_BUD_LEVEL_COUNT };

/* The main view culls and chooses levels per cell (world/cells.h) of
   CELL_M: a cell's box of positions grown by ELEMENT_REACH of its largest
   size (a leaf's tip lies 1.3 sizes from its position, a flower's spur
   0.85, a bud's 1.5) and by WIND_REACH_M, above the largest offset the wind
   gives any point of the tree (shaders/wind.glsl: 0.17 m, the sum of
   WIND_FLEX_M scaled by length along its deepest chain of branches). */
#define CELL_M        0.5f
#define CELLS_MAX     1024
#define SLABS_MAX     64 /* cells along z */
#define ELEMENT_REACH 1.51f
#define WIND_REACH_M  0.2f

/* What casts onto one receiver: wood triangles (indices into the wood's
   vertices) and the flowers, leaves and buds (tree_instance_t, by kind).
   The casts draw split_ibo, with wood_above indices above the receiver's
   cut (a prefix on the ground, a prefix per spatial chunk on the seat),
   and every instance (all stay above it, see
   assert_above). The ground's are the whole tree, which the main view and
   the sun map draw too: they draw wood_ibo, the mesh's own order (the order
   settles ties in depth), and the instances sorted by cell (gfx_tree_init). */
typedef struct {
    sg_buffer wood_ibo, split_ibo, instances[KIND_COUNT];
    u32       wood_index_count, counts[KIND_COUNT];
    u32       wood_above;
} casters_t;

/* What draw_casters draws of a casters_t: everything (the map), or the
   wood above the cut and the elements, or the rest of the wood. */
enum { PART_ALL, PART_ABOVE, PART_REST };

typedef struct { u32 first, count; } seat_run_t;
typedef struct {
    seat_run_t *runs;
    u32 count, barrier;
} seat_runs_t;

/* The wood (tree_wood_vertex_t, u32 indices), the flower, leaf and bud meshes
   (tree_element_vertex_t, world/tree_mesh.h: every level of a kind welded
   into one vertex and one u16 index buffer, so that a corner shared by
   several triangles is shaded once) and their cheaper shadow meshes
   (triangle lists); the casters per receiver, the ground's being the whole
   tree, sorted by cell, which the main view and the sun map draw too; and
   the wind's pose texture (see shaders/wind.glsl), with a nonfiltering
   sampler for texelFetch. */
static struct {
    sg_buffer   wood_vbo, mesh_vbo[KIND_COUNT], mesh_ibo[KIND_COUNT], shadow_vbo[KIND_COUNT];
    casters_t   casters[GFX_RECEIVER_COUNT];
    cell_t     *cells[KIND_COUNT];               /* the ground casters' instances by cell */
    u32         cell_count[KIND_COUNT];
    cell_t     *seat_cells[KIND_COUNT], *seat_chunks;
    u32         seat_cell_count[KIND_COUNT], seat_chunk_count;
    u32        *seat_above; /* each chunk's prefix of indices above the cut */
    seat_runs_t seat_elements[KIND_COUNT], seat_wood[2]; /* above the cut, then the rest */
    seat_runs_t ground_elements[KIND_COUNT];
    f32         cast_extent[KIND_COUNT], wind_bound;
    f32         bounds_lo[3], bounds_hi[3];
    u32         slabs[KIND_COUNT][SLABS_MAX + 1]; /* where each slab of cells along z starts, and the end */
    u32         slab_count[KIND_COUNT];
    sg_shader   wood_shd, element_shd, cast_wood_shd, cast_element_shd, map_wood_shd, map_element_shd, pose_shd;
    sg_pipeline wood_pip, element_pip, cast_wood_pip, cast_element_pip, map_wood_pip, map_element_pip, pose_pip;
    sg_shader   cast_wood_plain_shd;
    sg_pipeline cast_wood_plain_pip;

    sg_image   branch_image, pose_image;
    sg_view    branch_view, pose_att, pose_tex;
    sg_sampler pose_smp;
    bool       pose_windy; /* the pose texture holds a windy pose: clear it when the wind settles */
    bool       initialized;
} tr;

/* The instance attributes shared by the main view's and the casts' element
   pipelines; a negative slot is an attribute the shader does not take. */
static sg_vertex_layout_state element_layout(int pos, int normal, int uv, int inst_pos, int inst_quat,
                                             int inst_data, int inst_side) {
    sg_vertex_layout_state l = {
        .buffers = {
            [0] = { .stride = sizeof(tree_element_vertex_t) },
            [1] = { .stride = sizeof(tree_instance_t), .step_func = SG_VERTEXSTEP_PER_INSTANCE },
        },
    };
    l.attrs[pos] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3, .buffer_index = 0,
                                           .offset = offsetof(tree_element_vertex_t, pos) };
    if (normal >= 0)
        l.attrs[normal] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3, .buffer_index = 0,
                                                  .offset = offsetof(tree_element_vertex_t, normal) };
    if (uv >= 0)
        l.attrs[uv] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT2, .buffer_index = 0,
                                              .offset = offsetof(tree_element_vertex_t, uv) };
    l.attrs[inst_pos]  = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT4, .buffer_index = 1,
                                                 .offset = offsetof(tree_instance_t, pos) };
    l.attrs[inst_quat] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT4, .buffer_index = 1,
                                                 .offset = offsetof(tree_instance_t, quat) };
    if (inst_data >= 0)
        l.attrs[inst_data] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT4, .buffer_index = 1,
                                                     .offset = offsetof(tree_instance_t, branch) };
    if (inst_side >= 0)
        l.attrs[inst_side] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT, .buffer_index = 1,
                                                     .offset = offsetof(tree_instance_t, side) };
    return l;
}

/* The wood's attributes for the casts' pipelines. */
static sg_vertex_layout_state wood_cast_layout(int pos, int wood) {
    sg_vertex_layout_state l = { .buffers[0] = { .stride = sizeof(tree_wood_vertex_t) } };
    l.attrs[pos]  = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3,
                                            .offset = offsetof(tree_wood_vertex_t, pos) };
    l.attrs[wood] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT4,
                                            .offset = offsetof(tree_wood_vertex_t, branch) };
    return l;
}

#ifndef CRESCENTS_BAKED_SEAT
/* A ball enclosing a caster in every pose, against the seat's rectangle. */
static bool reaches_seat(const eclipse_sun_sweep_t *s, const f32 p[3], f32 radius, u32 *recent) {
    const f32 receiver_lo[3] = { GARDEN_SEAT_X0, GARDEN_SEAT_Y,
                                 GARDEN_BENCH_Z - 0.5f * GARDEN_BENCH_LENGTH_M };
    const f32 receiver_hi[3] = { GARDEN_SEAT_X1, GARDEN_SEAT_Y,
                                 GARDEN_BENCH_Z + 0.5f * GARDEN_BENCH_LENGTH_M };
    f32 lo[3], hi[3];
    for (int c = 0; c < 3; c++) {
        lo[c] = p[c] - radius;
        hi[c] = p[c] + radius;
    }
    return shadow_sweep_reaches(s, lo, hi, receiver_lo, receiver_hi, recent);
}

#endif

static void include_bounds(const f32 lo[3], const f32 hi[3], f32 grow) {
    for (int axis = 0; axis < 3; axis++) {
        tr.bounds_lo[axis] = fminf(tr.bounds_lo[axis], lo[axis] - grow);
        tr.bounds_hi[axis] = fmaxf(tr.bounds_hi[axis], hi[axis] + grow);
    }
}

/* Per branch, how far the wind can move a point of it (WIND_REACH_PER_M),
   in `scratch`. */
static f32 *wind_reach(const tree_t *tree, arena_t *scratch) {
    f32 *reach = ARENA_NEW_N(scratch, f32, tree->branch_count);
    for (u32 b = 0; b < tree->branch_count; b++) {
        f32 length = 0.0f;
        for (u32 a = b;; a = tree->branches[a].parent) {
            length += tree->branches[a].length;
            if (tree->branches[a].parent == TREE_NO_PARENT)
                break;
        }
        reach[b] = WIND_REACH_PER_M * length;
    }
    return reach;
}

/* Whether the wood triangle `tri` (three indices) stays above `cut` in
   every pose. */
static bool wood_above(const u32 *tri, const tree_wood_vertex_t *vertices, const f32 *reach, f32 cut) {
    for (int j = 0; j < 3; j++) {
        const tree_wood_vertex_t *v = &vertices[tri[j]];
        if (v->pos[1] - reach[(u32)v->branch] <= cut)
            return false;
    }
    return true;
}

/* Whether an instance stays above `cut` in every pose; `extent`: how far its
   kind's cast mesh reaches from its origin, in sizes. */
static bool instance_above(const tree_instance_t *in, f32 extent, const f32 *reach, f32 cut) {
    return in->pos[1] - in->size * (extent + 2.0f) - reach[(u32)in->branch] > cut;
}

static bool marked(const u32 *bits, u32 i) {
    return (bits[i / 32] & (1u << (i % 32))) != 0;
}

/* Stable partition of all wood triangles. Return the index count above the cut. */
static u32 split_wood(const tree_wood_mesh_t *wood, const f32 *reach, f32 cut, u32 *out) {
    u32 n = 0, above = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (u32 t = 0; t < wood->index_count / 3; t++)
            if (wood_above(&wood->indices[3 * t], wood->vertices, reach, cut) == (pass == 0))
                for (int j = 0; j < 3; j++)
                    out[n++] = wood->indices[3 * t + j];
        if (pass == 0) above = n;
    }
    return above;
}

/* The casts draw every element with cast_plain_fs: each one that casts
   onto a receiver must stay above its cut. Should the tree ever grow one
   lower, split the elements as the wood is (those above first, a discarding
   element program for the rest). */
static void assert_above(const tree_instance_t *in, u32 count, f32 extent, const f32 *reach, f32 cut) {
    for (u32 i = 0; i < count; i++)
        ASSERT(instance_above(&in[i], extent, reach, cut));
}

static void shadow_extents(const tree_element_vertex_t *const mesh[KIND_COUNT], f32 extent[KIND_COUNT]) {
    for (int k = 0; k < KIND_COUNT; k++) {
        extent[k] = 0;
        for (int i = 0; i < KIND_SHADOW_VERTICES[k]; i++) {
            const f32 *p = mesh[k][i].pos;
            extent[k] = fmaxf(extent[k], sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
        }
    }
}

#ifdef CRESCENTS_BAKED_SEAT
#include "tree_seat.h"
#else
static void seat_instances(const eclipse_sun_sweep_t *s, const tree_instance_t *all, u32 count,
                           const f32 *reach, f32 extent, u32 *recent, u32 *bits) {
    for (u32 i = 0; i < count; i++) {
        const tree_instance_t *in = &all[i];
        f32 radius = in->size * (extent + 2.0f) + reach[(u32)in->branch] + SEAT_REACH_M;
        if (reaches_seat(s, in->pos, radius, recent))
            bits[i / 32] |= 1u << (i % 32);
    }
}

static void seat_triangles(const eclipse_sun_sweep_t *s, const tree_wood_mesh_t *wood, const f32 *reach,
                           u32 *recent, u32 *bits) {
    for (u32 t = 0; t < wood->index_count / 3; t++) {
        const f32 *v[3] = { wood->vertices[wood->indices[3 * t]].pos, wood->vertices[wood->indices[3 * t + 1]].pos,
                            wood->vertices[wood->indices[3 * t + 2]].pos };
        f32 centre[3], r2 = 0.0f, wind = 0.0f;
        for (int j = 0; j < 3; j++)
            centre[j] = (v[0][j] + v[1][j] + v[2][j]) * (1.0f / 3.0f);
        for (int q = 0; q < 3; q++) {
            f32 dx = v[q][0] - centre[0], dy = v[q][1] - centre[1], dz = v[q][2] - centre[2];
            r2 = fmaxf(r2, dx * dx + dy * dy + dz * dz);
            wind = fmaxf(wind, reach[(u32)wood->vertices[wood->indices[3 * t + q]].branch]);
        }
        if (reaches_seat(s, centre, sqrtf(r2) + wind + SEAT_REACH_M, recent))
            bits[t / 32] |= 1u << (t % 32);
    }
}
#endif

#ifdef CRESCENTS_GENERATE_SEAT
static void write_seat_bits(const char *name, const u32 *bits, u32 count) {
    printf("enum { %s_count = %u };\nstatic const u32 %s[] = {", name, count, name);
    for (u32 i = 0; i < count / 32 + 1; i++) {
        if (i % 8 == 0)
            printf("\n   ");
        printf(" 0x%08xu,", bits[i]);
    }
    puts("\n};");
}

void gfx_bake_tree_seat(arena_t *scratch) {
    tree_t tree;
    tree_wood_mesh_t wood;
    tree_build(&tree, scratch);
    tree_wood_mesh_build(&tree, &wood, scratch);
    const f32 *reach = wind_reach(&tree, scratch);
    tree_element_vertex_t *flower = ARENA_NEW_N(scratch, tree_element_vertex_t, TREE_FLOWER_SHADOW_VERTICES);
    tree_element_vertex_t *leaf = ARENA_NEW_N(scratch, tree_element_vertex_t, TREE_LEAF_SHADOW_VERTICES);
    tree_element_vertex_t *bud = ARENA_NEW_N(scratch, tree_element_vertex_t, TREE_BUD_SHADOW_VERTICES);
    tree_flower_shadow_mesh(flower);
    tree_leaf_shadow_mesh(leaf);
    tree_bud_shadow_mesh(bud);
    f32 extent[KIND_COUNT];
    shadow_extents((const tree_element_vertex_t *const[]){ flower, leaf, bud }, extent);
    eclipse_sun_sweep_t sweep = eclipse_sun_sweep(scratch);
    u32 recent = sweep.count;
    const tree_instance_t *all[KIND_COUNT] = { tree.blossoms, tree.leaves, tree.buds };
    const u32 counts[KIND_COUNT] = { tree.blossom_count, tree.leaf_count, tree.bud_count };
    static const char *names[KIND_COUNT] = { "seat_flowers", "seat_leaves", "seat_buds" };
    puts("/* Generated by tools/bake_seat.c. */");
    size_t mark = scratch->used;
    for (int k = 0; k < KIND_COUNT; k++) {
        u32 *bits = ARENA_NEW_N(scratch, u32, counts[k] / 32 + 1);
        seat_instances(&sweep, all[k], counts[k], reach, extent[k], &recent, bits);
        write_seat_bits(names[k], bits, counts[k]);
        scratch->used = mark;
    }
    u32 triangles = wood.index_count / 3;
    u32 *bits = ARENA_NEW_N(scratch, u32, triangles / 32 + 1);
    seat_triangles(&sweep, &wood, reach, &recent, bits);
    write_seat_bits("seat_wood", bits, triangles);
}
#endif

/* The seat's casters: copies of the instances and wood triangles that can
   reach it, marked in a bit set first, built in `scratch` and given back
   (one kind at a time, never a second whole tree); the
   wood above its cut first within each spatial chunk. Retained cells and
   chunks enclose every wind pose (reach and extent as instance_above's). */
static void build_seat_casters(const tree_t *tree, const tree_wood_mesh_t *wood, const f32 *reach,
                               const f32 extent[KIND_COUNT], arena_t *scratch) {
    f32 cut = shadow_cut_y(GFX_RECEIVER_SEAT, true) + GFX_CAST_ROUNDING_M;
    casters_t *c = &tr.casters[GFX_RECEIVER_SEAT];
    size_t sweep_mark = scratch->used;
#ifdef CRESCENTS_BAKED_SEAT
    static const u32 *const instance_bits[KIND_COUNT] = { seat_flowers, seat_leaves, seat_buds };
    ASSERT(tree->blossom_count == seat_flowers_count && tree->leaf_count == seat_leaves_count &&
           tree->bud_count == seat_buds_count && wood->index_count / 3 == seat_wood_count);
#else
    eclipse_sun_sweep_t s = eclipse_sun_sweep(scratch);
    u32 recent = s.count;
#endif
    size_t mark = scratch->used;
    size_t peak = mark;
    const tree_instance_t *all[KIND_COUNT] = { tree->blossoms, tree->leaves, tree->buds };
    const u32 counts[KIND_COUNT] = { tree->blossom_count, tree->leaf_count, tree->bud_count };
    static const char *labels[KIND_COUNT] = { "seat-blossom-instances", "seat-leaf-instances",
                                              "seat-bud-instances" };
    for (int k = 0; k < KIND_COUNT; k++) {
#ifdef CRESCENTS_BAKED_SEAT
        const u32 *bits = instance_bits[k];
#else
        u32 *bits = ARENA_NEW_N(scratch, u32, counts[k] / 32 + 1);
        seat_instances(&s, all[k], counts[k], reach, extent[k], &recent, bits);
#endif
        u32 n = 0;
        for (u32 i = 0; i < counts[k] / 32 + 1; i++)
            n += (u32)__builtin_popcount(bits[i]);
        c->counts[k] = n;
        if (n > 0) {
            tree_instance_t *keep = ARENA_NEW_N(scratch, tree_instance_t, n);
            for (u32 i = 0, j = 0; i < counts[k]; i++)
                if (marked(bits, i))
                    keep[j++] = all[k][i];
            assert_above(keep, n, extent[k], reach, cut);
            tr.seat_cell_count[k] = cells_sort(keep, n, sizeof *keep, SEAT_CELL_M, tr.seat_cells[k], CELLS_MAX, scratch);
            for (u32 j = 0; j < tr.seat_cell_count[k]; j++) {
                cell_t *cell = &tr.seat_cells[k][j];
                f32 wind = 0;
                for (u32 i = cell->first; i < cell->first + cell->count; i++)
                    wind = fmaxf(wind, reach[(u32)keep[i].branch]);
                f32 grow = cell->size * (extent[k] + 2.0f) + wind + GFX_CAST_ROUNDING_M;
                for (int a = 0; a < 3; a++) {
                    cell->lo[a] -= grow;
                    cell->hi[a] += grow;
                }
            }
            c->instances[k] = gfx_buffer(keep, n * sizeof *keep, false, labels[k]);
        }
        if (scratch->used > peak)
            peak = scratch->used;
        scratch->used = mark;
    }
    u32 triangles = wood->index_count / 3;
#ifdef CRESCENTS_BAKED_SEAT
    const u32 *bits = seat_wood;
#else
    u32 *bits = ARENA_NEW_N(scratch, u32, triangles / 32 + 1);
    seat_triangles(&s, wood, reach, &recent, bits);
#endif
    u32 n = 0;
    for (u32 i = 0; i < triangles / 32 + 1; i++)
        n += (u32)__builtin_popcount(bits[i]);
    c->wood_index_count = 3 * n;
    c->wood_above = 0;
    if (n > 0) {
        /* A sortable record starts with centroid xyz and size, as cells_sort
           requires. The mesh stays untouched; only the seat's index copy moves. */
        typedef struct { f32 pos[3], size; u32 triangle; } triangle_t;
        triangle_t *items = ARENA_NEW_N(scratch, triangle_t, n);
        for (u32 t = 0, j = 0; t < triangles; t++)
            if (marked(bits, t)) {
                triangle_t *item = &items[j++];
                item->triangle = t;
                for (int a = 0; a < 3; a++)
                    for (int v = 0; v < 3; v++)
                        item->pos[a] += wood->vertices[wood->indices[3*t+v]].pos[a] / 3.0f;
            }
        tr.seat_chunk_count = cells_sort(items, n, sizeof *items, SEAT_CELL_M, tr.seat_chunks, CELLS_MAX, scratch);
        u32 *indices = ARENA_NEW_N(scratch, u32, 3 * n);
        for (u32 j = 0; j < tr.seat_chunk_count; j++) {
            cell_t *chunk = &tr.seat_chunks[j];
            u32 first = chunk->first, count = chunk->count, out = 3*first;
            f32 wind = 0;
            for (int a = 0; a < 3; a++) { chunk->lo[a] = 1e30f; chunk->hi[a] = -1e30f; }
            for (int pass = 0; pass < 2; pass++) {
                for (u32 i = first; i < first + count; i++) {
                    const u32 *tri = &wood->indices[3*items[i].triangle];
                    if (wood_above(tri, wood->vertices, reach, cut) != (pass == 0))
                        continue;
                    for (int v = 0; v < 3; v++) {
                        indices[out++] = tri[v];
                        const tree_wood_vertex_t *vertex = &wood->vertices[tri[v]];
                        wind = fmaxf(wind, reach[(u32)vertex->branch]);
                        for (int a = 0; a < 3; a++) {
                            chunk->lo[a] = fminf(chunk->lo[a], vertex->pos[a]);
                            chunk->hi[a] = fmaxf(chunk->hi[a], vertex->pos[a]);
                        }
                    }
                }
                if (pass == 0) tr.seat_above[j] = out - 3*first;
            }
            c->wood_above += tr.seat_above[j];
            chunk->first = 3*first; chunk->count = 3*count;
            for (int a = 0; a < 3; a++) {
                chunk->lo[a] -= wind + GFX_CAST_ROUNDING_M;
                chunk->hi[a] += wind + GFX_CAST_ROUNDING_M;
            }
        }
        c->split_ibo = gfx_buffer(indices, 3 * n * sizeof *indices, true, "seat-wood-indices");
    }
    if (scratch->used > peak)
        peak = scratch->used;
    scratch->used = sweep_mark;
    log_event("seat_casters", "flowers=%u/%u leaves=%u/%u buds=%u/%u wood_triangles=%u/%u perm_free_kb=%zu "
              "subset_peak_kb=%zu perm_peak_kb=%zu",
              c->counts[KIND_FLOWER], tree->blossom_count, c->counts[KIND_LEAF], tree->leaf_count,
              c->counts[KIND_BUD], tree->bud_count, n, triangles, arena_remaining(scratch) / 1024,
              (peak - sweep_mark) / 1024, peak / 1024);
}

static sg_pipeline cast_pipeline(sg_shader shader, sg_vertex_layout_state layout, sg_index_type indices, const char *label) {
    return sg_make_pipeline(&(sg_pipeline_desc){
        .shader = shader,
        .layout = layout,
        .index_type = indices,
        .depth = { .pixel_format = SG_PIXELFORMAT_DEPTH16, .compare = SG_COMPAREFUNC_LESS, .write_enabled = true },
        .colors[0] = {
            .pixel_format = SG_PIXELFORMAT_RG8, .write_mask = SG_COLORMASK_RG,
            .blend = { .enabled = true, .src_factor_rgb = SG_BLENDFACTOR_ONE, .dst_factor_rgb = SG_BLENDFACTOR_ONE },
        },
        .sample_count = 1,
        .cull_mode = SG_CULLMODE_NONE,
        .label = label,
    });
}

void gfx_tree_upload(arena_t *perm, const tree_t *tree) {
    ASSERT(!tr.initialized && tree != NULL);
    ASSERT(sg_query_features().draw_base_instance); /* the cells' runs (gfx_tree_draw) */
    for (int k = 0; k < KIND_COUNT; k++) {
        tr.cells[k] = ARENA_NEW_N(perm, cell_t, CELLS_MAX);
        tr.seat_cells[k] = ARENA_NEW_N(perm, cell_t, CELLS_MAX);
        tr.seat_elements[k].runs = ARENA_NEW_N(perm, seat_run_t, CELLS_MAX);
    }
    tr.seat_chunks = ARENA_NEW_N(perm, cell_t, CELLS_MAX);
    tr.seat_above = ARENA_NEW_N(perm, u32, CELLS_MAX);
    for (int i = 0; i < 2; i++)
        tr.seat_wood[i].runs = ARENA_NEW_N(perm, seat_run_t, CELLS_MAX);
    size_t mark = perm->used;
    tree_wood_mesh_t wood;
    tree_wood_mesh_build(tree, &wood, perm);
    tree_element_vertex_t flower_shadow[TREE_FLOWER_SHADOW_VERTICES], leaf_shadow[TREE_LEAF_SHADOW_VERTICES],
        bud_shadow[TREE_BUD_SHADOW_VERTICES];
    tree_flower_shadow_mesh(flower_shadow);
    tree_leaf_shadow_mesh(leaf_shadow);
    tree_bud_shadow_mesh(bud_shadow);

    tr.wood_vbo = gfx_buffer(wood.vertices, wood.vertex_count * sizeof(tree_wood_vertex_t), false,
                            "tree-wood-vertices");
    tr.shadow_vbo[KIND_FLOWER] = gfx_buffer(flower_shadow, sizeof flower_shadow, false, "tree-flower-shadow");
    tr.shadow_vbo[KIND_LEAF]   = gfx_buffer(leaf_shadow, sizeof leaf_shadow, false, "tree-leaf-shadow");
    tr.shadow_vbo[KIND_BUD]    = gfx_buffer(bud_shadow, sizeof bud_shadow, false, "tree-bud-shadow");

    /* The casters (casters_t). The whole tree's instances go up sorted by
       cell (world/cells.h), for the main view's culling and levels: copies,
       since the garden's fallen petals pick flowers by index
       (world/plants.c). Nothing else depends on their order: each sample of
       a cast counts a texel once whatever covers it (shaders/cast.glsl), the
       sun map keeps the nearest depth, and the wind poses an instance by
       its branch. */
    const tree_element_vertex_t *cast_mesh[KIND_COUNT] = { flower_shadow, leaf_shadow, bud_shadow };
    f32 extent[KIND_COUNT];
    shadow_extents(cast_mesh, extent);
    const f32 *reach = wind_reach(tree, perm);
    for (u32 b = 0; b < tree->branch_count; b++)
        tr.wind_bound = fmaxf(tr.wind_bound, reach[b]);
    /* Extra room for half-float pose rounding and the scene's matrix. */
    tr.wind_bound += 0.01f;
    memcpy(tr.cast_extent, extent, sizeof extent);
    for (int axis = 0; axis < 3; axis++) {
        tr.bounds_lo[axis] = INFINITY;
        tr.bounds_hi[axis] = -INFINITY;
    }
    for (u32 i = 0; i < wood.vertex_count; i++)
        include_bounds(wood.vertices[i].pos, wood.vertices[i].pos, tr.wind_bound);
    f32 ground_cut = shadow_cut_y(GFX_RECEIVER_GROUND, true) + GFX_CAST_ROUNDING_M;
    casters_t *ground = &tr.casters[GFX_RECEIVER_GROUND];
    *ground = (casters_t){
        .wood_ibo         = gfx_buffer(wood.indices, wood.index_count * sizeof(u32), true, "tree-wood-indices"),
        .wood_index_count = wood.index_count,
    };
    const tree_instance_t *all[KIND_COUNT] = { tree->blossoms, tree->leaves, tree->buds };
    const u32 counts[KIND_COUNT] = { tree->blossom_count, tree->leaf_count, tree->bud_count };
    static const char *labels[KIND_COUNT] = { "tree-blossom-instances", "tree-leaf-instances", "tree-bud-instances" };
    for (int k = 0; k < KIND_COUNT; k++) {
        size_t sub = perm->used;
        tree_instance_t *sorted = ARENA_NEW_N(perm, tree_instance_t, counts[k]);
        memcpy(sorted, all[k], counts[k] * sizeof *sorted);
        tr.cell_count[k] = cells_sort(sorted, counts[k], sizeof *sorted, CELL_M, tr.cells[k], CELLS_MAX, perm);
        for (u32 c = 0; c < tr.cell_count[k]; c++) {
            const cell_t *cell = &tr.cells[k][c];
            include_bounds(cell->lo, cell->hi, ELEMENT_REACH * cell->size + WIND_REACH_M + tr.wind_bound);
            if (c == 0 || floorf(tr.cells[k][c].lo[2] / CELL_M) != floorf(tr.cells[k][c - 1].lo[2] / CELL_M)) {
                ASSERT(tr.slab_count[k] < SLABS_MAX);
                tr.slabs[k][tr.slab_count[k]++] = c;
            }
        }
        tr.slabs[k][tr.slab_count[k]] = tr.cell_count[k];
        assert_above(sorted, counts[k], extent[k], reach, ground_cut);
        ground->instances[k] = gfx_buffer(sorted, counts[k] * sizeof *sorted, false, labels[k]);
        ground->counts[k]    = counts[k];
        perm->used = sub;
    }
    u32 *split = ARENA_NEW_N(perm, u32, wood.index_count);
    ground->wood_above = split_wood(&wood, reach, ground_cut, split);
    ground->split_ibo  = gfx_buffer(split, wood.index_count * sizeof *split, true, "tree-wood-cast-indices");
    build_seat_casters(tree, &wood, reach, extent, perm);
    const casters_t *seat = &tr.casters[GFX_RECEIVER_SEAT];
    log_event("tree_cast_split", "wood_triangles above/all ground=%u/%u seat=%u/%u (every element above)",
              ground->wood_above / 3, ground->wood_index_count / 3, seat->wood_above / 3, seat->wood_index_count / 3);
    perm->used = mark;

    for (int k = 0; k < KIND_COUNT; k++)
        tr.ground_elements[k].runs = ARENA_NEW_N(perm, seat_run_t, tr.cell_count[k]);
    mark = perm->used;

    /* Each kind's levels, one list, in `perm`: too large for the stack. */
    tree_element_vertex_t *list = ARENA_NEW_N(perm, tree_element_vertex_t, TREE_FLOWER_LEVEL_VERTICES);
    STATIC_ASSERT(TREE_FLOWER_LEVEL_VERTICES >= TREE_BUD_LEVEL_VERTICES && TREE_FLOWER_LEVEL_VERTICES >= TREE_LEAF_VERTICES,
                  "one list holds any kind's levels");
    static const char *mesh_labels[KIND_COUNT] = { "tree-flower", "tree-leaf", "tree-bud" };
    static const u32 list_vertices[KIND_COUNT] = { TREE_FLOWER_LEVEL_VERTICES, TREE_LEAF_VERTICES, TREE_BUD_LEVEL_VERTICES };
    for (int k = 0; k < KIND_COUNT; k++) {
        if (k == KIND_FLOWER)
            tree_flower_levels(list);
        else if (k == KIND_LEAF)
            tree_leaf_mesh(list);
        else
            tree_bud_levels(list);
        gfx_welded(perm, list, list_vertices[k], mesh_labels[k], &tr.mesh_vbo[k], &tr.mesh_ibo[k]);
    }
    perm->used = mark;

    /* The wind's branch table and pose texture, all zero (the rest pose). */
    ASSERT(tree->branch_count >= 1 && tree->branch_count <= TREE_MAX_BRANCHES);
    i32 pose_rows = (i32)((tree->branch_count + POSE_ROW_BRANCHES - 1) / POSE_ROW_BRANCHES);
    u32 records   = (u32)pose_rows * POSE_ROW_BRANCHES;
    f32 *table    = ARENA_NEW_N(perm, f32, records * 12u);
    for (u32 b = 0; b < records; b++) {
        f32 *r = table + 12u * b;
        for (int k = 0; k < 12; k++)
            r[k] = 0.0f;
        r[8] = -1.0f;
        if (b >= tree->branch_count)
            continue;
        const tree_branch_t *br  = &tree->branches[b];
        const f32           *p0  = tree->nodes[br->first_node].pos;
        const f32           *p1  = tree->nodes[br->first_node + br->node_count - 1].pos;
        fvec3                dir = fvec3_normalize((fvec3){ p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] });
        r[0] = p0[0];  r[1] = p0[1];  r[2] = p0[2];  r[3] = br->length;
        r[4] = dir.x;  r[5] = dir.y;  r[6] = dir.z;  r[7] = br->attach_u;
        r[8] = br->parent == TREE_NO_PARENT ? -1.0f : (f32)br->parent;
        r[9] = (f32)br->level;
        r[10] = br->phase;
    }
    tr.branch_image = sg_make_image(&(sg_image_desc){
        .width        = 3 * POSE_ROW_BRANCHES,
        .height       = pose_rows,
        .pixel_format = SG_PIXELFORMAT_RGBA32F,
        .data.mip_levels[0] = { table, records * 12u * sizeof(f32) },
        .label        = "wind-branches",
    });
    perm->used = mark;
    tr.branch_view = sg_make_view(&(sg_view_desc){ .texture.image = tr.branch_image });
    tr.pose_image  = sg_make_image(&(sg_image_desc){
        .usage        = { .color_attachment = true },
        .width        = 2 * POSE_ROW_BRANCHES,
        .height       = pose_rows,
        .pixel_format = SG_PIXELFORMAT_RGBA16F,
        .sample_count = 1,
        .label        = "wind-pose",
    });
    tr.pose_att = sg_make_view(&(sg_view_desc){ .color_attachment.image = tr.pose_image });
    tr.pose_tex = sg_make_view(&(sg_view_desc){ .texture.image = tr.pose_image });
    tr.pose_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_NEAREST,
        .mag_filter = SG_FILTER_NEAREST,
        .wrap_u     = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v     = SG_WRAP_CLAMP_TO_EDGE,
        .label      = "wind-pose",
    });
    log_event("tree_init", "pose=%dx%d branches=%u wood_vertices=%u wood_triangles=%u flowers=%u buds=%u leaves=%u "
              "cells=%u/%u/%u",
              2 * POSE_ROW_BRANCHES, pose_rows, tree->branch_count, wood.vertex_count, wood.index_count / 3, tree->blossom_count,
              tree->bud_count, tree->leaf_count, tr.cell_count[KIND_FLOWER], tr.cell_count[KIND_LEAF], tr.cell_count[KIND_BUD]);
    tr.initialized = true;
}

void gfx_tree_pipelines(void) {
    tr.pose_shd = sg_make_shader(wind_pose_shader_desc(SG_BACKEND_WGPU));
    tr.pose_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader       = tr.pose_shd,
        .depth        = { .pixel_format = SG_PIXELFORMAT_NONE },
        .colors[0]    = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
        .sample_count = 1,
        .label        = "wind-pose",
    });
    tr.pose_windy = true; /* clears it with the first frame */

    const sg_depth_state scene_depth = { .pixel_format  = SG_PIXELFORMAT_DEPTH,
                                         .compare       = SG_COMPAREFUNC_LESS_EQUAL,
                                         .write_enabled = true };
    tr.wood_shd = sg_make_shader(tree_wood_shader_desc(SG_BACKEND_WGPU));
    tr.wood_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = tr.wood_shd,
        .layout = {
            .buffers[0] = { .stride = sizeof(tree_wood_vertex_t) },
            .attrs = {
                [ATTR_tree_wood_position] = { .format = SG_VERTEXFORMAT_FLOAT3,
                                              .offset = offsetof(tree_wood_vertex_t, pos) },
                [ATTR_tree_wood_normal]   = { .format = SG_VERTEXFORMAT_FLOAT3,
                                              .offset = offsetof(tree_wood_vertex_t, normal) },
                [ATTR_tree_wood_uv]       = { .format = SG_VERTEXFORMAT_FLOAT2,
                                              .offset = offsetof(tree_wood_vertex_t, uv) },
                [ATTR_tree_wood_wood]     = { .format = SG_VERTEXFORMAT_FLOAT4,
                                              .offset = offsetof(tree_wood_vertex_t, branch) },
                [ATTR_tree_wood_wood_side] = { .format = SG_VERTEXFORMAT_FLOAT2,
                                               .offset = offsetof(tree_wood_vertex_t, side) },
            },
        },
        .index_type   = SG_INDEXTYPE_UINT32,
        .depth        = scene_depth,
        .color_count  = 2, /* the scene's colour and its sky mask (gfx.c) */
        .colors       = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
                          [1] = { .pixel_format = SG_PIXELFORMAT_R8 } },
        .sample_count = GFX_SCENE_SAMPLES,
        .cull_mode    = SG_CULLMODE_BACK,
        .face_winding = SG_FACEWINDING_CCW,
        .label        = "tree-wood",
    });

    tr.element_shd = sg_make_shader(tree_element_shader_desc(SG_BACKEND_WGPU));
    tr.element_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = tr.element_shd,
        .layout = element_layout(ATTR_tree_element_position, ATTR_tree_element_normal, ATTR_tree_element_uv,
                                 ATTR_tree_element_inst_pos, ATTR_tree_element_inst_quat,
                                 ATTR_tree_element_inst_data, ATTR_tree_element_inst_side),
        .index_type   = SG_INDEXTYPE_UINT16,
        .depth        = scene_depth,
        .color_count  = 2, /* the scene's colour and its sky mask (gfx.c) */
        .colors       = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
                          [1] = { .pixel_format = SG_PIXELFORMAT_R8 } },
        .sample_count = GFX_SCENE_SAMPLES,
        .cull_mode    = SG_CULLMODE_NONE,
        .face_winding = SG_FACEWINDING_CCW,
        .label        = "tree-elements",
    });

    /* The casts onto a receiver: R and G of its count (gfx_cast_t), nothing
       culled (the elements are two-sided, and a sample may see any face). */
    tr.cast_wood_shd = sg_make_shader(cast_wood_shader_desc(SG_BACKEND_WGPU));
    tr.cast_wood_pip = cast_pipeline(tr.cast_wood_shd,
        wood_cast_layout(ATTR_cast_wood_position, ATTR_cast_wood_wood),
        SG_INDEXTYPE_UINT32, "tree-cast-wood");
    tr.cast_element_shd = sg_make_shader(cast_element_shader_desc(SG_BACKEND_WGPU));
    tr.cast_element_pip = cast_pipeline(tr.cast_element_shd,
        element_layout(ATTR_cast_element_position, -1, -1, ATTR_cast_element_inst_pos,
                       ATTR_cast_element_inst_quat, ATTR_cast_element_inst_data, -1),
        SG_INDEXTYPE_NONE, "tree-cast-elements");
    tr.cast_wood_plain_shd = sg_make_shader(cast_wood_plain_shader_desc(SG_BACKEND_WGPU));
    tr.cast_wood_plain_pip = cast_pipeline(tr.cast_wood_plain_shd,
        wood_cast_layout(ATTR_cast_wood_plain_position, ATTR_cast_wood_plain_wood),
        SG_INDEXTYPE_UINT32, "tree-cast-wood-plain");
    tr.map_wood_shd = sg_make_shader(sun_map_wood_shader_desc(SG_BACKEND_WGPU));
    tr.map_wood_pip = sun_map_pipeline(tr.map_wood_shd,
        wood_cast_layout(ATTR_sun_map_wood_position, ATTR_sun_map_wood_wood),
        SG_INDEXTYPE_UINT32, "sun-map-wood", true);
    tr.map_element_shd = sg_make_shader(sun_map_element_shader_desc(SG_BACKEND_WGPU));
    tr.map_element_pip = sun_map_pipeline(tr.map_element_shd,
        element_layout(ATTR_sun_map_element_position, -1, -1, ATTR_sun_map_element_inst_pos,
                       ATTR_sun_map_element_inst_quat, ATTR_sun_map_element_inst_data, -1),
        SG_INDEXTYPE_NONE, "sun-map-elements", true);


}

void gfx_tree_pose_update(const f32 wind[4]) {
    ASSERT(tr.initialized);
    bool windy = wind[1] > 0.0f;
    if (!windy && !tr.pose_windy)
        return;
    tr.pose_windy = windy;
    sg_begin_pass(&(sg_pass){
        .action      = { .colors[0] = { .load_action  = SG_LOADACTION_CLEAR,
                                        .store_action = SG_STOREACTION_STORE,
                                        .clear_value  = { 0.0f, 0.0f, 0.0f, 0.0f } } },
        .attachments = { .colors[0] = tr.pose_att },
        .label       = "wind-pose",
    });
    if (windy) {
        wind_pose_params_t params = { .wind = { wind[0], wind[1], 0.0f, 0.0f } };
        sg_apply_pipeline(tr.pose_pip);
        sg_apply_bindings(&(sg_bindings){ .views[VIEW_branch_tex]   = tr.branch_view,
                                          .samplers[SMP_branch_smp] = tr.pose_smp });
        sg_apply_uniforms(UB_wind_pose_params, &SG_RANGE(params));
        sg_draw(0, 3, 1);
    }
    sg_end_pass();
}

void gfx_tree_pose(sg_view *view, sg_sampler *smp) {
    ASSERT(tr.initialized);
    *view = tr.pose_tex;
    *smp  = tr.pose_smp;
}

void gfx_tree_seat_counts(u32 out[4]) {
    for (int k = 0; k < KIND_COUNT; k++) out[k] = tr.seat_cell_count[k];
    out[3] = tr.seat_chunk_count;
}

static void seat_run_add(seat_runs_t *list, u32 first, u32 count, u32 max_gap) {
    if (count == 0)
        return;
    if (list->count) {
        seat_run_t *last = &list->runs[list->count - 1];
        u32 end = last->first + last->count;
        if (end == first || (end >= list->barrier && first - end <= max_gap)) {
            last->count = first + count - last->first;
            return;
        }
    }
    list->runs[list->count++] = (seat_run_t){ first, count };
}

/* Each slope interval encloses the whole solar cone. The 2 mm guard
   covers projection rounding within 16 m when sample y is above 1/8. */
typedef struct { f64 lo[2], hi[2]; } seat_slopes_t;

static seat_slopes_t cone_slopes(const double axis[3]) {
    seat_slopes_t slopes;
    const f64 radius = ECLIPSE_SUN_TAN_RADIUS + 1e-5;
    for (int i = 0; i < 2; i++) {
        f64 slope = axis[2 * i] / axis[1];
        f64 margin = radius * (1 + fabs(slope)) / (axis[1] - radius);
        slopes.lo[i] = slope - margin;
        slopes.hi[i] = slope + margin;
    }
    return slopes;
}

static bool seat_misses(const cell_t *c, const gfx_seat_query_t *q, const seat_slopes_t *slopes) {
    f64 low = (f64)c->lo[1] - q->lo[1], high = (f64)c->hi[1] - q->lo[1];
    if (low < 0 || c->hi[1] > 16.0f || c->lo[0] < -16.0f || c->hi[0] > 16.0f ||
        c->lo[2] < -16.0f || c->hi[2] > 16.0f)
        return false;
    for (int i = 0; i < 2; i++) {
        f64 a = slopes->lo[i], b = slopes->hi[i];
        int axis = 2 * i;
        if (c->lo[axis] - b * (b > 0 ? high : low) > q->hi[axis] + 0.002 ||
            c->hi[axis] - a * (a < 0 ? high : low) < q->lo[axis] - 0.002)
            return true;
    }
    return false;
}

static void seat_cell_add(seat_runs_t *list, const cell_t *c, const gfx_seat_query_t *q,
                          const seat_slopes_t *slopes, u32 max_gap) {
    if (max_gap && seat_misses(c, q, slopes))
        return;
    if (shadow_cone_reaches(&q->cone, c->lo, c->hi, q->lo, q->hi))
        seat_run_add(list, c->first, c->count, max_gap);
    else
        list->barrier = c->first + c->count;
}

void gfx_tree_seat_prepare(const gfx_seat_query_t *q) {
    ASSERT(tr.initialized);
    bool bridge = q->cone.axis[1] >= 0.13;
    seat_slopes_t slopes = bridge ? cone_slopes(q->cone.axis) : (seat_slopes_t){0};
    for (int k = 0; k < KIND_COUNT; k++) {
        seat_runs_t *list = &tr.seat_elements[k];
        list->count = list->barrier = 0;
        for (u32 i = 0; i < tr.seat_cell_count[k]; i++)
            seat_cell_add(list, &tr.seat_cells[k][i], q, &slopes, bridge ? 192 : 0);
    }

    seat_runs_t *wood = tr.seat_wood;
    wood[0].count = wood[0].barrier = wood[1].count = wood[1].barrier = 0;
    const casters_t *seat = &tr.casters[GFX_RECEIVER_SEAT];
    for (u32 i = 0; i < tr.seat_chunk_count; i++) {
        const cell_t *c = &tr.seat_chunks[i];
        if (seat->wood_above == seat->wood_index_count) {
            seat_cell_add(&wood[0], c, q, &slopes, bridge ? 768 : 0);
        } else if (shadow_cone_reaches(&q->cone, c->lo, c->hi, q->lo, q->hi)) {
            u32 above = tr.seat_above[i];
            seat_run_add(&wood[0], c->first, above, 0);
            seat_run_add(&wood[1], c->first + above, c->count - above, 0);
        }
    }
}

void gfx_tree_ground_prepare(fvec3 sun, i32 texels) {
    f32 side = WORLD_SLAB_HALF_SIZE_M;
    f32 h = side + side / (f32)texels; /* grow the slab by half a texel for jitter */
    gfx_seat_query_t slab = { .lo = { -h, 0.0f, -h }, .hi = { h, 0.0f, h } };
    bool can_cull = sun.y >= 0.13f;
    seat_slopes_t slopes = can_cull ? cone_slopes((double[3]){ sun.x, sun.y, sun.z }) : (seat_slopes_t){0};
    for (int k = 0; k < KIND_COUNT; k++) {
        seat_runs_t *runs = &tr.ground_elements[k];
        runs->count = runs->barrier = 0;
        if (!can_cull) {
            seat_run_add(runs, 0, tr.casters[GFX_RECEIVER_GROUND].counts[k], 0);
            continue;
        }
        for (u32 i = 0; i < tr.cell_count[k]; i++) {
            cell_t cell = tr.cells[k][i];
            f32 grow = (tr.cast_extent[k] + 2.0f) * cell.size + tr.wind_bound;
            for (int axis = 0; axis < 3; axis++) {
                cell.lo[axis] -= grow;
                cell.hi[axis] += grow;
            }
            if (!seat_misses(&cell, &slab, &slopes))
                seat_run_add(runs, cell.first, cell.count, 0);
        }
    }
}

bool gfx_tree_in_view(const fmat4 *view_proj, fvec3 eye) {
    f32 lo[3] = { tr.bounds_lo[0] - eye.x, tr.bounds_lo[1] - eye.y, tr.bounds_lo[2] - eye.z };
    f32 hi[3] = { tr.bounds_hi[0] - eye.x, tr.bounds_hi[1] - eye.y, tr.bounds_hi[2] - eye.z };
    return !gfx_box_outside(view_proj, lo, hi, NULL);
}

/* `part` of c's wood and elements with the casts' or the map's pipelines,
   whose vertex uniforms are `params`; *kind (in params) is set to each
   element set's kind. element_pip is not used for PART_REST. */
static void draw_casters(const casters_t *c, int part, sg_pipeline wood_pip, sg_pipeline element_pip, int ub,
                         void *params, size_t size, f32 *kind) {
    bool seat = c == &tr.casters[GFX_RECEIVER_SEAT] && part != PART_ALL;
    u32 wood_first = part == PART_REST ? c->wood_above : 0;
    u32 n     = part == PART_ABOVE ? c->wood_above : c->wood_index_count - wood_first;
    if (n > 0) {
        sg_apply_pipeline(wood_pip);
        sg_apply_bindings(&(sg_bindings){ .vertex_buffers[0]      = tr.wood_vbo,
                                          .index_buffer           = part == PART_ALL ? c->wood_ibo : c->split_ibo,
                                          .views[VIEW_pose_tex]   = tr.pose_tex,
                                          .samplers[SMP_pose_smp] = tr.pose_smp });
        sg_apply_uniforms(ub, &(sg_range){ params, size });
        if (seat) {
            const seat_runs_t *list = &tr.seat_wood[part == PART_REST];
            for (u32 j = 0; j < list->count; j++)
                sg_draw((int)list->runs[j].first, (int)list->runs[j].count, 1);
        } else {
            sg_draw((int)wood_first, (int)n, 1);
        }
    }
    if (part == PART_REST)
        return;
    sg_apply_pipeline(element_pip);
    for (int k = 0; k < KIND_COUNT; k++) {
        if (c->counts[k] == 0)
            continue;
        sg_apply_bindings(&(sg_bindings){ .vertex_buffers         = { tr.shadow_vbo[k], c->instances[k] },
                                          .views[VIEW_pose_tex]   = tr.pose_tex,
                                          .samplers[SMP_pose_smp] = tr.pose_smp });
        *kind = (f32)k;
        sg_apply_uniforms(ub, &(sg_range){ params, size });
        if (part != PART_ALL) {
            const seat_runs_t *list = seat ? &tr.seat_elements[k] : &tr.ground_elements[k];
            for (u32 j = 0; j < list->count; j++)
                sg_draw_ex(0, KIND_SHADOW_VERTICES[k], (int)list->runs[j].count, 0, (int)list->runs[j].first);
        } else {
            sg_draw(0, KIND_SHADOW_VERTICES[k], (int)c->counts[k]);
        }
    }
}

void gfx_tree_cast(const gfx_cast_t *cast, u32 receiver) {
    ASSERT(tr.initialized && receiver < GFX_RECEIVER_COUNT);
    STATIC_ASSERT(sizeof(cast_params_t) == sizeof(gfx_cast_t), "gfx_cast_t is cast.glsl's uniform block");
    cast_params_t p;
    memcpy(&p, cast, sizeof p);
    const casters_t *c = &tr.casters[receiver];
    draw_casters(c, PART_ABOVE, tr.cast_wood_plain_pip, tr.cast_element_pip, UB_cast_params, &p, sizeof p, &p.wind[2]);
    draw_casters(c, PART_REST, tr.cast_wood_pip, tr.cast_element_pip, UB_cast_params, &p, sizeof p, &p.wind[2]);
}

void gfx_tree_cast_map(const fmat4 *view_proj, const f32 wind[4]) {
    ASSERT(tr.initialized);
    sun_map_vs_params_t p = { .sun_view_proj = *view_proj, .wind = { wind[0], wind[1], 0.0f, 0.0f } };
    draw_casters(&tr.casters[GFX_RECEIVER_GROUND], PART_ALL, tr.map_wood_pip, tr.map_element_pip,
                 UB_sun_map_vs_params, &p, sizeof p, &p.wind[2]);
}

/* The instances of cells [first, first + count) of `kind` at `level`, drawn
   as one run. */
static void draw_run(int kind, int level, u32 first, u32 count) {
    const tree_level_t *l = &KIND_LEVEL[kind][level];
    if (count > 0)
        sg_draw_ex((int)l->first, (int)l->count, (int)count, 0, (int)first);
}

void gfx_tree_draw(const gfx_view_t *view, const gfx_sun_map_t *map, bool elements) {
    ASSERT(tr.initialized);
    const casters_t *all = &tr.casters[GFX_RECEIVER_GROUND];
    fvec3 eye = view->eye, sun_dir = view->sun;
    tree_vs_params_t vs = { .view_proj = view->view_proj,
                            .wind      = { view->wind[0], view->wind[1], view->wind[2], view->wind[3] },
                            .eye       = { eye.x, eye.y, eye.z, view->pixel_rad * GFX_FADE_PIXELS } };
    tree_fs_params_t fs = { .sun_view_proj = map->view_proj,
                            .sun           = { sun_dir.x, sun_dir.y, sun_dir.z, 0.0f },
                            .eye           = { eye.x, eye.y, eye.z, 0.0f },
                            .sun_map       = { map->params[0], map->params[1], map->params[2], map->params[3] },
                            .sun_depth     = { map->depth_m, 0.0f, 0.0f, 0.0f } };
    sg_view    frame_tex = view->frame_tex;
    sg_sampler frame_smp = view->linear_smp;

    if (!elements) {
        sg_apply_pipeline(tr.wood_pip);
        sg_apply_bindings(&(sg_bindings){
            .vertex_buffers[0] = tr.wood_vbo,
            .index_buffer      = all->wood_ibo,
            .views = { [VIEW_frame_tex]     = frame_tex,
                       [VIEW_sun_map_tex]   = map->view,
                       [VIEW_sun_map_raw_tex] = map->view,
                       [VIEW_bark_diff_tex] = gfx_texture(GFX_MATERIAL_BARK, GFX_MAP_DIFFUSE),
                       [VIEW_bark_nor_tex]  = gfx_texture(GFX_MATERIAL_BARK, GFX_MAP_NORMAL),
                       [VIEW_bark_arm_tex]  = gfx_texture(GFX_MATERIAL_BARK, GFX_MAP_ARM),
                       [VIEW_pose_tex]      = tr.pose_tex },
            .samplers = { [SMP_frame_smp] = frame_smp, [SMP_sun_map_smp] = map->smp, [SMP_bark_smp] = gfx_texture_sampler(),
                          [SMP_pose_smp] = tr.pose_smp, [SMP_sun_map_raw_smp] = tr.pose_smp },
        });
        sg_apply_uniforms(UB_tree_vs_params, &SG_RANGE(vs));
        sg_apply_uniforms(UB_tree_fs_params, &SG_RANGE(fs));
        sg_draw(0, (int)all->wood_index_count, 1);
        return;
    }

    /* The elements cell by cell: none of a cell whose grown box is out of
       view; else the level for the size on screen, at the box's nearest
       depth, of its largest element. Neighbouring cells at one level are
       one draw. */
    sg_apply_pipeline(tr.element_pip);
    for (int k = 0; k < KIND_COUNT; k++) {
        sg_apply_bindings(&(sg_bindings){
            .vertex_buffers = { tr.mesh_vbo[k], all->instances[k] },
            .index_buffer   = tr.mesh_ibo[k],
            .views          = { [VIEW_frame_tex] = frame_tex, [VIEW_sun_map_tex] = map->view,
                                [VIEW_sun_map_raw_tex] = map->view, [VIEW_pose_tex] = tr.pose_tex },
            .samplers       = { [SMP_frame_smp] = frame_smp, [SMP_sun_map_smp] = map->smp,
                                [SMP_sun_map_raw_smp] = tr.pose_smp, [SMP_pose_smp] = tr.pose_smp },
        });
        fs.sun[3] = vs.wind[2] = (f32)k;
        sg_apply_uniforms(UB_tree_vs_params, &SG_RANGE(vs));
        sg_apply_uniforms(UB_tree_fs_params, &SG_RANGE(fs));
        /* Slab by slab along z from the eye's side (the cells sort along z
           first), so that near flowers are drawn before those they hide:
           clip w grows with z where m[11] > 0. */
        const f32 *m = view->view_proj.m;
        for (u32 si = 0; si < tr.slab_count[k]; si++) {
            u32 s = m[11] >= 0.0f ? si : tr.slab_count[k] - 1 - si;
            int run_level = 0;
            u32 run_first = 0, run_count = 0;
            for (u32 c = tr.slabs[k][s]; c < tr.slabs[k][s + 1]; c++) {
                const cell_t *cell = &tr.cells[k][c];
                f32 grow = ELEMENT_REACH * cell->size + WIND_REACH_M, near_w;
                f32 lo[3] = { (cell->lo[0] - eye.x) - grow, (cell->lo[1] - eye.y) - grow, (cell->lo[2] - eye.z) - grow };
                f32 hi[3] = { (cell->hi[0] - eye.x) + grow, (cell->hi[1] - eye.y) + grow, (cell->hi[2] - eye.z) + grow };
                if (gfx_box_outside(&view->view_proj, lo, hi, &near_w))
                    continue;
                /* The nearest depth of the positions' box: w is linear, so growing
                   the box by `grow` lowers its least w by grow (|m3| + |m7| + |m11|). */
                near_w += grow * (fabsf(m[3]) + fabsf(m[7]) + fabsf(m[11]));
                int level = near_w > 0.0f ? gfx_level(KIND_LEVEL[k], KIND_LEVELS[k],
                                                       cell->size / (near_w * view->pixel_rad), near_w * vs.eye[3])
                                          : 0;
                if (level == run_level && cell->first == run_first + run_count) {
                    run_count += cell->count;
                } else {
                    draw_run(k, run_level, run_first, run_count);
                    run_level = level;
                    run_first = cell->first;
                    run_count = cell->count;
                }
            }
            draw_run(k, run_level, run_first, run_count);
        }
    }
}

void gfx_tree_shutdown(void) {
    if (!tr.initialized)
        return;
    sg_destroy_pipeline(tr.pose_pip);
    sg_destroy_shader(tr.pose_shd);
    sg_destroy_sampler(tr.pose_smp);
    sg_destroy_view(tr.pose_tex);
    sg_destroy_view(tr.pose_att);
    sg_destroy_image(tr.pose_image);
    sg_destroy_view(tr.branch_view);
    sg_destroy_image(tr.branch_image);
    sg_destroy_pipeline(tr.map_element_pip);
    sg_destroy_pipeline(tr.map_wood_pip);
    sg_destroy_pipeline(tr.cast_wood_plain_pip);
    sg_destroy_pipeline(tr.cast_element_pip);
    sg_destroy_pipeline(tr.cast_wood_pip);
    sg_destroy_pipeline(tr.element_pip);
    sg_destroy_pipeline(tr.wood_pip);
    sg_destroy_shader(tr.map_element_shd);
    sg_destroy_shader(tr.map_wood_shd);
    sg_destroy_shader(tr.cast_wood_plain_shd);
    sg_destroy_shader(tr.cast_element_shd);
    sg_destroy_shader(tr.cast_wood_shd);
    sg_destroy_shader(tr.element_shd);
    sg_destroy_shader(tr.wood_shd);
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++) {
        for (int k = 0; k < KIND_COUNT; k++)
            sg_destroy_buffer(tr.casters[r].instances[k]);
        sg_destroy_buffer(tr.casters[r].split_ibo);
        sg_destroy_buffer(tr.casters[r].wood_ibo);
    }
    for (int k = 0; k < KIND_COUNT; k++) {
        sg_destroy_buffer(tr.shadow_vbo[k]);
        sg_destroy_buffer(tr.mesh_ibo[k]);
        sg_destroy_buffer(tr.mesh_vbo[k]);
    }
    sg_destroy_buffer(tr.wood_vbo);
    tr.initialized = false;
}
