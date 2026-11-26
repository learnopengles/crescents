#include "world/garden.h"
#include "core/math.h"

#include <math.h>

#define GROUND_CELLS 200u
#define SKY_SIDE 96u
#define SKY_RAYS 48u
#define CROWN_CELL_M 0.25f
#define SOLID_COUNT (GARDEN_SHRUB_COUNT + GARDEN_BOULDER_COUNT)
#define SIDE_ROWS 7u
#define UNDER_DROP_M 0.006f /* the turf's underside slopes this much down to the soil's face */
#define UNDER_SKY 0.35f     /* the sky share under an overhang */

typedef struct {
    f32 lo[3];
    u32 n[3];
    f32 *density;
} crown_t;

typedef struct {
    f32 x, y, z, cy, sy, rx, ry, rz;
    bool upper;
    f32 dir[SKY_RAYS][3], inv_a[SKY_RAYS];
} solid_t;

static f32 grid_coord(u32 i) {
    return ((f32)i - 100.0f) / 20.0f; /* divided, so the path's edges are exact */
}

/* The grid column nearest x. */
static u32 grid_column(f32 x) {
    return (u32)(lroundf(x * 20.0f) + 100);
}

/* The convex polygon p[0..count), or one whose only reflex corner is p[0],
   as a fan from p[0] with its own vertices, all with normal n, wound to
   face along n. top and roots: garden_vertex_t's uv.x and param for
   GARDEN_MAT_SOIL. */
static void fan(garden_t *g, const f32 (*p)[3], u32 count, const f32 n[3], f32 sky, f32 top, f32 roots) {
    f32 a[3], b[3];
    for (u32 c = 0; c < 3; c++) {
        a[c] = p[1][c] - p[0][c];
        b[c] = p[2][c] - p[0][c];
    }
    f32 facing = (a[1] * b[2] - a[2] * b[1]) * n[0] + (a[2] * b[0] - a[0] * b[2]) * n[1] +
                 (a[0] * b[1] - a[1] * b[0]) * n[2];
    u32 first = g->vertex_count;
    for (u32 k = 0; k < count; k++)
        garden_vertex(g, (garden_vertex_t){ .pos = { p[k][0], p[k][1], p[k][2] }, .normal = { n[0], n[1], n[2] },
                                            .uv = { top, 0 }, .sky = sky, .param = roots });
    for (u32 k = 1; k + 1 < count; k++) {
        if (facing > 0)
            garden_triangle(g, first, first + k, first + k + 1);
        else
            garden_triangle(g, first, first + k + 1, first + k);
    }
}

/* How many roots the soil's top layer holds under the side's point (x, z):
   those of the shrubs and ferns within about a metre of it. */
static f32 side_roots(f32 x, f32 z) {
    f32 r = 0;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        r = fmaxf(r, 1 - f32_clamp(hypotf(x - GARDEN_SHRUBS[i].x, z - GARDEN_SHRUBS[i].z) - GARDEN_SHRUBS[i].radius, 0, 1));
    for (u32 i = 0; i < GARDEN_FERN_COUNT; i++)
        r = fmaxf(r, 1 - f32_clamp(hypotf(x - GARDEN_FERNS[i].x, z - GARDEN_FERNS[i].z) - GARDEN_FERNS[i].radius, 0, 1));
    return r;
}

/* The sides' outward normals in x, z, round the slab: -x, +z, +x, -z. */
static const f32 SIDE_NORMAL[4][2] = { { -1, 0 }, { 0, 1 }, { 1, 0 }, { 0, -1 } };

/* Where the path meets the sides z = +-5: the flags and setts its edge
   cuts, standing proud, their tops (part GARDEN_MAT_GROUND, `ground`
   true) or their faces, undersides and ends (GARDEN_MAT_CUT_STONE), or
   the sand, the sub-base and the subsoil under them (GARDEN_MAT_SOIL). The
   lawn's columns at the path's edges (ground_mesh) meet these exactly. */
static void path_section(garden_t *g, garden_material_t m) {
    const f32 inner = GARDEN_PATH_X0 + GARDEN_SETT_M, outer = GARDEN_PATH_X1 - GARDEN_SETT_M;
    const f32 F = GARDEN_FLAG_DEPTH_M, K = GARDEN_SETT_DEPTH_M, H = GARDEN_SLAB_THICKNESS_M;
    const f32 T = GARDEN_TURF_M, U = GARDEN_TURF_M + UNDER_DROP_M;
    const f32 up[3] = { 0, 1, 0 }, down[3] = { 0, -1, 0 };
    u32 i0 = grid_column(GARDEN_PATH_X0), i1 = grid_column(GARDEN_PATH_X1);
    ASSERT(grid_coord(i0) == GARDEN_PATH_X0 && grid_coord(i1) == GARDEN_PATH_X1 && i1 - i0 + 3 <= 64);
    /* The breaks along x: the grid's columns and the setts' inner edges. */
    f32 at[64];
    u32 n = 0;
    for (u32 i = i0; i <= i1; i++) {
        f32 x = grid_coord(i);
        if (n > 0 && at[n - 1] < inner && x > inner) at[n++] = inner;
        if (n > 0 && at[n - 1] < outer && x > outer) at[n++] = outer;
        at[n++] = x;
    }
    for (u32 side = 1; side < 4; side += 2) {
        f32 s = SIDE_NORMAL[side][1], edge = 5 * s, face = s * (5 - GARDEN_TURF_OVERHANG_M);
        f32 front = s * (5 - GARDEN_TURF_OVERHANG_M + GARDEN_STONE_PROUD_M);
        f32 out[3] = { 0, 0, s };
        if (m == GARDEN_MAT_GROUND) {
            /* The stones' tops between the grid's edge and their faces, cell
               by cell of the grid, with the breaks on their outer edge. */
            for (u32 k = 0; k + 1 < n;) {
                f32 p[5][3] = { { at[k], 0, edge }, { at[k], 0, front } };
                u32 c = 2;
                do p[c][0] = at[++k], p[c][1] = 0, p[c++][2] = front;
                while (at[k] != grid_coord(grid_column(at[k])));
                p[c][0] = at[k], p[c][1] = 0, p[c++][2] = edge;
                fan(g, (const f32 (*)[3])p, c, up, 1, 0, 0);
            }
            continue;
        }
        for (u32 k = 0; k + 1 < n; k++) {
            f32 x0 = at[k], x1 = at[k + 1], d = x1 <= inner || x0 >= outer ? K : F;
            if (m == GARDEN_MAT_CUT_STONE) {
                /* A sett's face in two, so the flags' and the steps' corners
                   meet its edges at vertices. */
                const f32 face_q[4][3] = { { x0, 0, front }, { x1, 0, front }, { x1, -F, front }, { x0, -F, front } };
                const f32 face_k[4][3] = { { x0, -F, front }, { x1, -F, front }, { x1, -K, front }, { x0, -K, front } };
                const f32 under[4][3] = { { x0, -d, face }, { x1, -d, face }, { x1, -d, front }, { x0, -d, front } };
                fan(g, face_q, 4, out, 1, 0, 0);
                if (d > F)
                    fan(g, face_k, 4, out, 1, 0, 0);
                fan(g, under, 4, down, UNDER_SKY, 0, 0);
            } else {
                if (d < K) {
                    const f32 upper[4][3] = { { x0, -d, face }, { x1, -d, face }, { x1, -K, face }, { x0, -K, face } };
                    fan(g, upper, 4, out, 1, 0, 0);
                }
                const f32 low[4][3] = { { x0, -K, face }, { x1, -K, face }, { x1, -H, face }, { x0, -H, face } };
                fan(g, low, 4, out, 1, 0, 0);
            }
        }
        if (m != GARDEN_MAT_CUT_STONE)
            continue;
        /* The setts' sides where the flags are shallower, and the path's
           ends against the lawn, round the turf's overhang. */
        const f32 to_flags[3] = { 1, 0, 0 }, to_flags_r[3] = { -1, 0, 0 };
        const f32 step_l[4][3] = { { inner, -F, face }, { inner, -F, front }, { inner, -K, front }, { inner, -K, face } };
        const f32 step_r[4][3] = { { outer, -F, face }, { outer, -F, front }, { outer, -K, front }, { outer, -K, face } };
        fan(g, step_l, 4, to_flags, 0.7f, 0, 0);
        fan(g, step_r, 4, to_flags_r, 0.7f, 0, 0);
        for (u32 e = 0; e < 2; e++) {
            f32 x = e ? GARDEN_PATH_X1 : GARDEN_PATH_X0;
            const f32 end[7][3] = { { x, -T, edge }, { x, 0, edge }, { x, 0, front }, { x, -F, front },
                                    { x, -K, front }, { x, -K, face }, { x, -U, face } };
            const f32 away[3] = { e ? 1.0f : -1.0f, 0, 0 };
            fan(g, end, 7, away, 1, 0, 0);
        }
    }
}

/* Whether the cell from grid column k to k + 1 of a side lies on the path. */
static bool side_on_path(u32 side, f32 x0, f32 x1) {
    return side % 2 == 1 && fminf(x0, x1) >= GARDEN_PATH_X0 && fmaxf(x0, x1) <= GARDEN_PATH_X1;
}

static void ground_mesh(garden_t *g) {
    u32 first = g->vertex_count;
    garden_part_begin(g, GARDEN_MAT_GROUND);
    for (u32 j = 0; j <= GROUND_CELLS; j++) {
        for (u32 i = 0; i <= GROUND_CELLS; i++) {
            f32 x = grid_coord(i), z = grid_coord(j);
            f32 dx = (garden_height(x + 0.01f, z) - garden_height(x - 0.01f, z)) / 0.02f;
            f32 dz = (garden_height(x, z + 0.01f) - garden_height(x, z - 0.01f)) / 0.02f;
            f32 inv = 1.0f / sqrtf(1.0f + dx * dx + dz * dz);
            garden_vertex(g, (garden_vertex_t){ .pos = { x, garden_height(x, z), z },
                .normal = { -dx * inv, inv, -dz * inv }, .sky = 1.0f });
        }
    }
    for (u32 j = 0; j < GROUND_CELLS; j++) {
        for (u32 i = 0; i < GROUND_CELLS; i++) {
            u32 a = first + j * (GROUND_CELLS + 1) + i, b = a + GROUND_CELLS + 1;
            garden_triangle(g, a, b, a + 1);
            garden_triangle(g, a + 1, b, b + 1);
        }
    }
    path_section(g, GARDEN_MAT_GROUND);
    garden_part_end(g);

    /* Along the lawn each side is a run of columns, SIDE_ROWS vertices
       each: the turf's edge from the top grid's down GARDEN_TURF_M (its top
       normal turned half up, a rounded edge), its underside going in under
       the overhang, then the soil's face, recessed by GARDEN_TURF_OVERHANG_M
       (both sides' at a corner), with a row at the setts' depth that the
       path's section meets. */
    const f32 T = GARDEN_TURF_M, U = GARDEN_TURF_M + UNDER_DROP_M, I = GARDEN_TURF_OVERHANG_M;
    garden_part_begin(g, GARDEN_MAT_SOIL);
    for (u32 side = 0; side < 4; side++) {
        const f32 *o = SIDE_NORMAL[side];
        u32 start = g->vertex_count;
        for (u32 k = 0; k <= GROUND_CELLS; k++) {
            u32 i = side == 0 ? 0 : side == 1 ? k : side == 2 ? GROUND_CELLS : GROUND_CELLS - k;
            u32 j = side == 0 ? k : side == 1 ? GROUND_CELLS : side == 2 ? GROUND_CELLS - k : 0;
            const f32 *e = g->vertices[first + j * (GROUND_CELLS + 1) + i].pos;
            const f32 *corner = k == 0 ? SIDE_NORMAL[(side + 3) % 4] : k == GROUND_CELLS ? SIDE_NORMAL[(side + 1) % 4] : NULL;
            f32 ix = e[0] - I * (o[0] + (corner ? corner[0] : 0)), iz = e[2] - I * (o[1] + (corner ? corner[1] : 0));
            f32 h = e[1], roots = side_roots(e[0], e[2]);
            const f32 r = 0.70710678f, d = 0.89442719f;
            const struct { f32 x, y, z, nx, ny, nz, sky; } rows[SIDE_ROWS] = {
                { e[0], h, e[2], o[0] * r, r, o[1] * r, 1 },              /* the turf's edge */
                { e[0], h - T, e[2], o[0], 0, o[1], 1 },
                { e[0], h - T, e[2], o[0] * 0.5f * d, -d, o[1] * 0.5f * d, UNDER_SKY }, /* its underside */
                { ix, h - U, iz, o[0] * 0.5f * d, -d, o[1] * 0.5f * d, UNDER_SKY },
                { ix, h - U, iz, o[0], 0, o[1], 0.8f },                   /* the soil's face */
                { ix, -GARDEN_SETT_DEPTH_M, iz, o[0], 0, o[1], 1 },
                { ix, -GARDEN_SLAB_THICKNESS_M, iz, o[0], 0, o[1], 1 },
            };
            for (u32 v = 0; v < SIDE_ROWS; v++)
                garden_vertex(g, (garden_vertex_t){ .pos = { rows[v].x, rows[v].y, rows[v].z },
                    .normal = { rows[v].nx, rows[v].ny, rows[v].nz }, .uv = { h, 0 }, .sky = rows[v].sky,
                    .param = roots });
        }
        for (u32 k = 0; k < GROUND_CELLS; k++) {
            u32 a = start + SIDE_ROWS * k, b = a + SIDE_ROWS;
            if (side_on_path(side, g->vertices[a].pos[0], g->vertices[b].pos[0]))
                continue;
            static const u32 faces[4][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 5, 6 } };
            for (u32 f = 0; f < 4; f++) {
                u32 u = faces[f][0], l = faces[f][1];
                garden_triangle(g, a + u, a + l, b + u);
                garden_triangle(g, a + l, b + l, b + u);
            }
        }
    }
    path_section(g, GARDEN_MAT_SOIL);
    u32 bottom = g->vertex_count;
    for (u32 k = 0; k < 4; k++)
        garden_vertex(g, (garden_vertex_t){
            .pos = { (k & 1 ? 1 : -1) * (5.0f - I), -GARDEN_SLAB_THICKNESS_M, (k & 2 ? 1 : -1) * (5.0f - I) },
            .normal = { 0, -1, 0 }, .sky = 1.0f });
    garden_triangle(g, bottom, bottom + 1, bottom + 2);
    garden_triangle(g, bottom + 1, bottom + 3, bottom + 2);
    garden_part_end(g);
    garden_part_begin(g, GARDEN_MAT_CUT_STONE);
    path_section(g, GARDEN_MAT_CUT_STONE);
    garden_part_end(g);
}

#ifndef CRESCENTS_BAKED_COVER
static crown_t crown_grid(const tree_t *tree, arena_t *arena) {
    crown_t c = { 0 };
    if (tree->blossom_count + tree->leaf_count == 0)
        return c;
    f32 hi[3] = { -INFINITY, -INFINITY, -INFINITY };
    for (u32 a = 0; a < 3; a++)
        c.lo[a] = INFINITY;
    for (u32 set = 0; set < 2; set++) {
        const tree_instance_t *v = set ? tree->leaves : tree->blossoms;
        u32 count = set ? tree->leaf_count : tree->blossom_count;
        for (u32 i = 0; i < count; i++) {
            for (u32 a = 0; a < 3; a++) {
                c.lo[a] = fminf(c.lo[a], v[i].pos[a]);
                hi[a] = fmaxf(hi[a], v[i].pos[a]);
            }
        }
    }
    size_t cells = 1;
    for (u32 a = 0; a < 3; a++) {
        c.lo[a] = floorf(c.lo[a] / CROWN_CELL_M) * CROWN_CELL_M;
        c.n[a] = (u32)floorf((hi[a] - c.lo[a]) / CROWN_CELL_M) + 1;
        cells *= c.n[a];
    }
    c.density = ARENA_NEW_N(arena, f32, cells);
    for (u32 set = 0; set < 2; set++) {
        const tree_instance_t *v = set ? tree->leaves : tree->blossoms;
        u32 count = set ? tree->leaf_count : tree->blossom_count;
        for (u32 i = 0; i < count; i++) {
            u32 x = (u32)((v[i].pos[0] - c.lo[0]) / CROWN_CELL_M);
            u32 y = (u32)((v[i].pos[1] - c.lo[1]) / CROWN_CELL_M);
            u32 z = (u32)((v[i].pos[2] - c.lo[2]) / CROWN_CELL_M);
            c.density[(z * c.n[1] + y) * c.n[0] + x] +=
                (set ? 0.17f : 0.30f) * v[i].size * v[i].size /
                (CROWN_CELL_M * CROWN_CELL_M * CROWN_CELL_M);
        }
    }
    return c;
}

/* Exact segment lengths through piecewise-constant density, including cells
   entered from outside the crown. No fixed-step overcount at the boundary. */
static f32 crown_transmit(const crown_t *c, const f32 p[3], const f32 d[3]) {
    if (!c->density)
        return 1.0f;
    f32 enter = 0.0f, leave = INFINITY, inv[3];
    for (u32 a = 0; a < 3; a++) {
        inv[a] = 1.0f / d[a];
        f32 t0 = (c->lo[a] - p[a]) * inv[a];
        f32 t1 = (c->lo[a] + c->n[a] * CROWN_CELL_M - p[a]) * inv[a];
        enter = fmaxf(enter, fminf(t0, t1));
        leave = fminf(leave, fmaxf(t0, t1));
    }
    if (enter >= leave)
        return 1.0f;
    i32 cell[3], step[3];
    f32 next[3], delta[3];
    for (u32 a = 0; a < 3; a++) {
        cell[a] = (i32)floorf((p[a] + enter * d[a] - c->lo[a]) / CROWN_CELL_M);
        if (cell[a] < 0) cell[a] = 0;
        if (cell[a] >= (i32)c->n[a]) cell[a] = (i32)c->n[a] - 1;
        step[a] = d[a] > 0 ? 1 : -1;
        next[a] = (c->lo[a] + (cell[a] + (step[a] > 0)) * CROWN_CELL_M - p[a]) * inv[a];
        delta[a] = fabsf(CROWN_CELL_M * inv[a]);
    }
    f32 tau = 0;
    while (enter < leave) {
        u32 a = next[0] < next[1] ? 0 : 1;
        if (next[2] < next[a]) a = 2;
        f32 end = fminf(next[a], leave);
        tau += c->density[((u32)cell[2] * c->n[1] + (u32)cell[1]) * c->n[0] + (u32)cell[0]] *
               fmaxf(end - enter, 0.0f);
        enter = end;
        cell[a] += step[a];
        if (cell[a] < 0 || cell[a] >= (i32)c->n[a]) break;
        next[a] += delta[a];
    }
    return expf(-tau);
}

static void solids_init(solid_t *solids, const f32 (*dirs)[3]) {
    for (u32 i = 0; i < SOLID_COUNT; i++) {
        solid_t *s = &solids[i];
        if (i < GARDEN_SHRUB_COUNT) {
            const garden_shrub_t *v = &GARDEN_SHRUBS[i];
            *s = (solid_t){ .x = v->x, .y = garden_height(v->x, v->z), .z = v->z,
                .cy = 1, .rx = 1 / v->radius, .ry = 1 / v->height, .rz = 1 / v->radius, .upper = true };
        } else {
            const garden_boulder_t *v = &GARDEN_BOULDERS[i - GARDEN_SHRUB_COUNT];
            *s = (solid_t){ .x = v->x, .y = garden_height(v->x, v->z) + v->half[1] * (1 - 2 * GARDEN_BOULDER_BURIED),
                .z = v->z, .cy = cosf(v->yaw), .sy = sinf(v->yaw),
                .rx = 1 / v->half[0], .ry = 1 / v->half[1], .rz = 1 / v->half[2] };
        }
        for (u32 k = 0; k < SKY_RAYS; k++) {
            s->dir[k][0] = (s->cy * dirs[k][0] - s->sy * dirs[k][2]) * s->rx;
            s->dir[k][1] = dirs[k][1] * s->ry;
            s->dir[k][2] = (s->sy * dirs[k][0] + s->cy * dirs[k][2]) * s->rz;
            const f32 *d = s->dir[k];
            s->inv_a[k] = 1 / (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        }
    }
}

static bool box_hit(const f32 p[3], const f32 d[3], f32 x0, f32 x1, f32 y0, f32 y1) {
    f32 lo = fmaxf(0, (y0 - p[1]) / d[1]), hi = (y1 - p[1]) / d[1];
    f32 a = (x0 - p[0]) / d[0], b = (x1 - p[0]) / d[0];
    lo = fmaxf(lo, fminf(a, b)); hi = fminf(hi, fmaxf(a, b));
    a = (GARDEN_BENCH_Z - GARDEN_BENCH_LENGTH_M / 2 - p[2]) / d[2];
    b = (GARDEN_BENCH_Z + GARDEN_BENCH_LENGTH_M / 2 - p[2]) / d[2];
    return fmaxf(lo, fminf(a, b)) <= fminf(hi, fmaxf(a, b));
}

/* The cosine-weighted shares of the sky seen from the ground at (x, z):
   *sky past everything, *crown_share hidden by the tree's crown alone. */
static void sky_at(f32 x, f32 z, const crown_t *c, const solid_t *solids, const f32 (*dirs)[3], f32 *sky,
                   f32 *crown_share) {
    f32 p[3] = { x, garden_height(x, z), z };
    f32 offset[SOLID_COUNT][3], cc[SOLID_COUNT];
    bool inside = false; /* within a shrub's or a boulder's footprint: no sky */
    for (u32 i = 0; i < SOLID_COUNT; i++) {
        const solid_t *s = &solids[i];
        f32 dx = x - s->x, dz = z - s->z;
        offset[i][0] = (s->cy * dx - s->sy * dz) * s->rx;
        offset[i][1] = (p[1] - s->y) * s->ry;
        offset[i][2] = (s->sy * dx + s->cy * dz) * s->rz;
        f32 horizontal = offset[i][0] * offset[i][0] + offset[i][2] * offset[i][2];
        inside |= horizontal <= 1;
        cc[i] = horizontal + offset[i][1] * offset[i][1] - 1;
    }
    f32 sum = 0, crown = 0;
    for (u32 k = 0; k < SKY_RAYS; k++) {
        const f32 *d = dirs[k];
        f32 through = crown_transmit(c, p, d);
        crown += 1 - through;
        bool blocked = inside || box_hit(p, d, GARDEN_SEAT_X0, GARDEN_SEAT_X1, 0.39f, GARDEN_SEAT_Y) ||
            box_hit(p, d, GARDEN_SEAT_X1 + 0.02f, GARDEN_SEAT_X1 + 0.14f, 0.50f, GARDEN_BENCH_BACK_Y);
        for (u32 i = 0; i < SOLID_COUNT && !blocked; i++) {
            const solid_t *s = &solids[i];
            const f32 *o = offset[i], *v = s->dir[k];
            f32 b = o[0] * v[0] + o[1] * v[1] + o[2] * v[2];
            if (b >= 0) continue;
            f32 det = b * b - cc[i] / s->inv_a[k];
            if (det < 0) continue;
            f32 near = (-b - sqrtf(det)) * s->inv_a[k];
            f32 far = (-b + sqrtf(det)) * s->inv_a[k];
            blocked = far >= fmaxf(near, s->upper ? fmaxf(0, (s->y - p[1]) / d[1]) : 0);
        }
        if (!blocked) sum += through;
    }
    *sky = sum / SKY_RAYS;
    *crown_share = crown / SKY_RAYS;
}

static void cover_grids(const tree_t *tree, arena_t *arena, f32 *sky, f32 *crowned) {
    size_t mark = arena->used;
    crown_t crown = crown_grid(tree, arena);
    f32 (*dirs)[3] = arena_alloc(arena, SKY_RAYS * sizeof *dirs, _Alignof(f32));
    for (u32 k = 0; k < SKY_RAYS; k++) {
        /* Equal-area points on the disk lift to a cosine-weighted hemisphere. */
        f32 u = (k + 0.5f) / SKY_RAYS, angle = (k + 0.5f) * 2.39996323f;
        dirs[k][0] = sqrtf(u) * cosf(angle);
        dirs[k][1] = sqrtf(1 - u);
        dirs[k][2] = sqrtf(u) * sinf(angle);
    }
    solid_t *solids = ARENA_NEW_N(arena, solid_t, SOLID_COUNT);
    solids_init(solids, (const f32 (*)[3])dirs);
    for (u32 j = 0; j < SKY_SIDE; j++)
        for (u32 i = 0; i < SKY_SIDE; i++)
            sky_at(-5 + i * (10.0f / (SKY_SIDE - 1)), -5 + j * (10.0f / (SKY_SIDE - 1)), &crown, solids,
                   (const f32 (*)[3])dirs, &sky[j * SKY_SIDE + i], &crowned[j * SKY_SIDE + i]);
    arena->used = mark;
}
#endif

#ifdef CRESCENTS_BAKED_COVER
#include "ground_cover.h"
STATIC_ASSERT(sizeof COVER_SKY == SKY_SIDE * SKY_SIDE * sizeof(f32) &&
              sizeof COVER_CROWN == sizeof COVER_SKY, "cover ray grid dimensions");
#endif

#ifdef CRESCENTS_GENERATE_COVER
static void print_grid(const char *name, const f32 *grid) {
    printf("static const f32 %s[] = {\n", name);
    for (u32 i = 0; i < SKY_SIDE * SKY_SIDE; i++) {
        printf("%s%af,%s", i % 8 == 0 ? "    " : " ", (double)grid[i], i % 8 == 7 ? "\n" : "");
    }
    puts("};");
}

void garden_bake_cover(const tree_t *tree, arena_t *arena) {
    f32 *sky = ARENA_NEW_N(arena, f32, SKY_SIDE * SKY_SIDE), *crowned = ARENA_NEW_N(arena, f32, SKY_SIDE * SKY_SIDE);
    cover_grids(tree, arena, sky, crowned);
    puts("/* Generated by tools/bake_cover.c. */");
    print_grid("COVER_SKY", sky);
    print_grid("COVER_CROWN", crowned);
}
#endif

void garden_ground_build(garden_t *g, const tree_t *tree, arena_t *arena) {
    ASSERT(g != NULL && tree != NULL && arena != NULL);
    ground_mesh(g);
#ifdef CRESCENTS_BAKED_COVER
    const f32 *sky = COVER_SKY, *crowned = COVER_CROWN;
#else
    size_t mark = arena->used;
    f32 *sky = ARENA_NEW_N(arena, f32, SKY_SIDE * SKY_SIDE), *crowned = ARENA_NEW_N(arena, f32, SKY_SIDE * SKY_SIDE);
    cover_grids(tree, arena, sky, crowned);
#endif
    for (u32 j = 0; j < GARDEN_COVER_SIDE; j++) {
        f32 z = -5 + (j + 0.5f) * (10.0f / GARDEN_COVER_SIDE);
        f32 v = (j + 0.5f) * ((SKY_SIDE - 1.0f) / GARDEN_COVER_SIDE);
        u32 iz = (u32)v;
        v -= iz;
        for (u32 i = 0; i < GARDEN_COVER_SIDE; i++) {
            f32 x = -5 + (i + 0.5f) * (10.0f / GARDEN_COVER_SIDE);
            garden_cover_t cover = garden_cover(x, z);
            f32 u = (i + 0.5f) * ((SKY_SIDE - 1.0f) / GARDEN_COVER_SIDE);
            u32 ix = (u32)u;
            u -= ix;
            const f32 *s = sky + iz * SKY_SIDE + ix, *t = crowned + iz * SKY_SIDE + ix;
            f32 b = (s[0] + (s[1] - s[0]) * u) * (1 - v) +
                    (s[SKY_SIDE] + (s[SKY_SIDE + 1] - s[SKY_SIDE]) * u) * v;
            f32 a = (t[0] + (t[1] - t[0]) * u) * (1 - v) +
                    (t[SKY_SIDE] + (t[SKY_SIDE + 1] - t[SKY_SIDE]) * u) * v;
            u8 *out = g->cover + 4 * (j * GARDEN_COVER_SIDE + i);
            out[0] = (u8)(255 * cover.gravel + 0.5f);
            out[1] = (u8)(255 * cover.grass + 0.5f);
            out[2] = (u8)(255 * b + 0.5f);
            out[3] = (u8)(255 * a + 0.5f);
        }
    }
#ifndef CRESCENTS_BAKED_COVER
    arena->used = mark;
#endif
}
