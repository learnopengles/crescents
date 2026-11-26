#ifndef ECLIPSE_TESTS_GROUND_H
#define ECLIPSE_TESTS_GROUND_H

#include "tap.h"
#include "world/garden.h"
#include "world/walker.h"

#include <math.h>
#include <stdlib.h>

/* Weld only by position, not by mesh indices or normals. The cut edges and
   underside deliberately have their own vertices. */
typedef struct { i32 p[3]; u32 id; } ground_point_t;
typedef struct { u32 a, b, count; i32 direction; } ground_edge_t;
typedef struct { double t; u32 id; } ground_cut_t;

static int ground_point_order(const void *a, const void *b) {
    const ground_point_t *p = a, *q = b;
    for (u32 k = 0; k < 3; k++)
        if (p->p[k] != q->p[k]) return (p->p[k] > q->p[k]) ? 1 : -1;
    return 0;
}

static int ground_cut_order(const void *a, const void *b) {
    double x = ((const ground_cut_t *)a)->t, y = ((const ground_cut_t *)b)->t;
    return (x > y) - (x < y);
}

static void ground_edge_add(ground_edge_t *edges, u32 a, u32 b) {
    i32 direction = a < b ? 1 : -1;
    if (a > b) { u32 tmp = a; a = b; b = tmp; }
    u32 slot = (a * 73856093u ^ b * 19349663u) & ((1u << 18) - 1);
    while (edges[slot].count && (edges[slot].a != a || edges[slot].b != b))
        slot = (slot + 1) & ((1u << 18) - 1);
    edges[slot].a = a;
    edges[slot].b = b;
    edges[slot].count++;
    edges[slot].direction += direction;
}

static bool ground_closed(const garden_t *g) {
    static ground_point_t points[GARDEN_MAX_VERTICES];
    static u32 weld[GARDEN_MAX_VERTICES];
    static ground_edge_t edges[1u << 18];
    static ground_cut_t cuts[GARDEN_MAX_VERTICES];
    for (u32 i = 0; i < g->vertex_count; i++) {
        points[i].id = i;
        for (u32 k = 0; k < 3; k++)
            points[i].p[k] = (i32)lround(g->vertices[i].pos[k] * 1000000.0);
    }
    qsort(points, g->vertex_count, sizeof points[0], ground_point_order);
    u32 unique = 0;
    for (u32 i = 0; i < g->vertex_count; i++) {
        if (i == 0 || ground_point_order(points + i - 1, points + i)) unique++;
        weld[points[i].id] = unique - 1;
    }
    /* Compact after welding; the sort and scan above do not consult indices. */
    unique = 0;
    for (u32 i = 0; i < g->vertex_count; i++)
        if (i == 0 || ground_point_order(points + unique - 1, points + i))
            points[unique++] = points[i];
    for (u32 k = 0; k < g->index_count; k += 3) {
        for (u32 e = 0; e < 3; e++) {
            u32 a = weld[g->indices[k + e]], b = weld[g->indices[k + (e + 1) % 3]];
            double delta[3], length2 = 0;
            for (u32 c = 0; c < 3; c++) {
                delta[c] = (double)points[b].p[c] - points[a].p[c];
                length2 += delta[c] * delta[c];
            }
            if (length2 == 0) return false;
            if (length2 < 0.1 * 0.1 * 1e12) {
                ground_edge_add(edges, a, b);
                continue;
            }
            /* The specified two-triangle underside meets subdivided side
               edges. Split any long edge at all collinear mesh vertices by
               brute force, so the map checks geometric surface closure even
               at those T junctions. A gap or reversed face still fails. */
            /* The points are sorted by x first: only those within the
               edge's x range can lie on it. */
            i32 x0 = points[a].p[0] < points[b].p[0] ? points[a].p[0] : points[b].p[0];
            i32 x1 = points[a].p[0] < points[b].p[0] ? points[b].p[0] : points[a].p[0];
            u32 lo = 0, hi = unique;
            while (lo < hi) {
                u32 mid = (lo + hi) / 2;
                if (points[mid].p[0] < x0 - 1) lo = mid + 1; else hi = mid;
            }
            u32 count = 0;
            for (u32 i = lo; i < unique && points[i].p[0] <= x1 + 1; i++) {
                double dot = 0, off2 = 0;
                for (u32 c = 0; c < 3; c++)
                    dot += ((double)points[i].p[c] - points[a].p[c]) * delta[c];
                double t = dot / length2;
                if (t < 0 || t > 1) continue;
                for (u32 c = 0; c < 3; c++) {
                    double off = points[i].p[c] - points[a].p[c] - t * delta[c];
                    off2 += off * off;
                }
                if (off2 < 1) cuts[count++] = (ground_cut_t){ t, i };
            }
            qsort(cuts, count, sizeof cuts[0], ground_cut_order);
            for (u32 i = 1; i < count; i++)
                ground_edge_add(edges, cuts[i - 1].id, cuts[i].id);
        }
    }
    for (u32 i = 0; i < (1u << 18); i++)
        if (edges[i].count && (edges[i].count != 2 || edges[i].direction != 0)) return false;
    return true;
}

static double ground_volume(const garden_t *g) {
    double volume = 0;
    for (u32 i = 0; i < g->index_count; i += 3) {
        const f32 *a = g->vertices[g->indices[i]].pos;
        const f32 *b = g->vertices[g->indices[i + 1]].pos;
        const f32 *c = g->vertices[g->indices[i + 2]].pos;
        volume += (a[0] * ((double)b[1] * c[2] - (double)b[2] * c[1]) +
                   a[1] * ((double)b[2] * c[0] - (double)b[0] * c[2]) +
                   a[2] * ((double)b[0] * c[1] - (double)b[1] * c[0])) / 6;
    }
    return volume;
}

/* Channel c (2 the sky share, 3 the crown's) of the cover map at (x, z). */
static double ground_map(const garden_t *g, double x, double z, u32 c) {
    u32 i = (u32)((x + 5) * GARDEN_COVER_SIDE / 10);
    u32 j = (u32)((z + 5) * GARDEN_COVER_SIDE / 10);
    return g->cover[4 * (j * GARDEN_COVER_SIDE + i) + c] / 255.0;
}

static double ground_map_sky(const garden_t *g, double x, double z) {
    return ground_map(g, x, z, 2);
}

static double ground_slab_oracle(double tau) {
    /* 2 E3(tau) = integral_0^1 2 mu exp(-tau / mu) dmu.
       Midpoint quadrature, unrelated to the production ray sequence. */
    double sum = 0;
    for (u32 i = 0; i < 10000; i++) {
        double mu = (i + 0.5) / 10000;
        sum += 2 * mu * exp(-tau / mu) / 10000;
    }
    return sum;
}

static void test_ground(void) {
    tap_begin("garden ground");
    static u8 backing[GARDEN_ARENA_BYTES + (2u << 20)];
    static tree_instance_t flowers[160 * 160 * 4];
    arena_t arena;
    garden_t g;
    tree_t tree = { 0 };
    arena_init(&arena, backing, sizeof backing);
    garden_begin(&g, &arena);
    garden_ground_build(&g, &tree, &arena);
    printf("# ground: %u vertices, %u indices\n", g.vertex_count, g.index_count);
    TAP_OK(ground_closed(&g), "top, sides and underside close with two opposite uses of every geometric edge");
    double mean = 0;
    for (u32 j = 0; j < 101; j++)
        for (u32 i = 0; i < 101; i++)
            mean += garden_height(-5 + (i + 0.5f) * (10.0f / 101), -5 + (j + 0.5f) * (10.0f / 101)) /
                    (101.0 * 101.0);
    /* Integrating over the full slab is equivalent to lawn mean * lawn
       area because garden_height is exactly zero on path and gravel. */
    /* Less the band the soil's face is recessed by under the turf's
       overhang, round the 40 m of the sides. */
    double expected = 100 * (0.4 + mean) - 40 * GARDEN_TURF_OVERHANG_M * (0.4 - GARDEN_TURF_M);
    double volume = ground_volume(&g);
    TAP_OK(fabs(volume - expected) < 0.01 * expected, "divergence volume agrees with an independent finer height integral within 1%");
    /* The seat, 0.44 m wide and 1.5 m long, 0.39 m up, hides sin(atan(0.22 / 0.39)) *
       sin(atan(0.75 / 0.39)) = 0.44 of the cosine-weighted sky from the point
       below its middle; the backrest and the shrubs a little more. */
    double under = ground_map_sky(&g, (GARDEN_SEAT_X0 + GARDEN_SEAT_X1) / 2, GARDEN_BENCH_Z);
    TAP_OK(under > 0.44 && under < 0.58, "empty-tree sky under the bench seat is 1 - 0.44, less a little");
    TAP_OK(ground_map_sky(&g, -0.37, 1.83) > 0.97, "empty-tree sky on the open path is above 0.97");

    /* Stratified seeded positions: one equal-area blossom in each 25 cm
       cell, making density uniform without Monte Carlo density noise. */
    u32 rng = 0x8b9c541du;
    tree.blossoms = flowers;
    tree.blossom_count = sizeof flowers / sizeof flowers[0];
    for (u32 i = 0; i < tree.blossom_count; i++) {
        const u32 cell[3] = { i % 160, i / 160 % 4, i / (160 * 4) };
        for (u32 c = 0; c < 3; c++) {
            rng = rng * 1664525u + 1013904223u;
            flowers[i].pos[c] = (c == 1 ? 3 : -20) + (cell[c] + 0.1f + 0.8f * (rng >> 8) / 16777216.0f) * 0.25f;
        }
    }
    /* One optical depth, well into the slab's non-linear range (a thin
       slab would agree with any first-order guess). */
    for (u32 pass = 0; pass < 1; pass++) {
        double tau = 1.2;
        for (u32 i = 0; i < tree.blossom_count; i++)
            flowers[i].size = (f32)sqrt(tau * 0.25 * 0.25 * 0.25 / 0.30);
        /* Reuse the one garden allocation, replacing its mesh and map. */
        g.vertex_count = g.index_count = g.part_count = 0;
        garden_ground_build(&g, &tree, &arena);
        double actual = ground_map_sky(&g, -0.37, 1.83), oracle = ground_slab_oracle(tau);
        printf("# slab tau %.1f: map %.5f, 2 E3 %.5f\n", tau, actual, oracle);
        /* At (-0.37, 1.83), all shrubs/boulders are over 2 m away and the
           bench over 2.1 m away. The empty-tree map above measures <3%
           blocked cosine weight. Allow 0.04 total: that blocker share,
           8-bit rounding (<0.002), and finite slab/angular quadrature. */
        TAP_OK(fabs(actual - oracle) < 0.04, "uniform crown slab agrees with 2 E3(tau) within blocker and quadrature tolerance");
        /* The crown's share counts the crown alone: 1 - 2 E3(tau), less the
           rays under 8.5 degrees (sin^2 = 0.022 of the cosine weight) that
           leave the 40 m slab, 3 m up, through its side. */
        printf("# crown share %.5f, 1 - 2 E3 %.5f\n", ground_map(&g, -0.37, 1.83, 3), 1 - oracle);
        TAP_OK(fabs(ground_map(&g, -0.37, 1.83, 3) - (1 - oracle)) < 0.03,
               "the crown's own share under the slab is 1 - 2 E3(tau)");
    }

    /* 10 cm off the trunk's centre line: dead on it a circle gives no way round. */
    walker_t w = { .x = 2.7f, .z = 0 };
    walker_input_t forward = { .move_y = 1 };
    double closest = INFINITY;
    for (u32 i = 0; i < 600; i++) {
        walker_step(&w, &forward, 1.0f / 60);
        closest = fmin(closest, hypot(w.x - TREE_BASE_X, w.z - TREE_BASE_Z));
    }
    /* 0.28 m is the layout's trunk collision radius, stated here
       independently of the collision code. */
    TAP_OK(closest >= 0.28 + WALKER_RADIUS_M - 0.001, "walking at the trunk never enters its radius plus the walker's");
    TAP_OK(w.z < TREE_BASE_Z - 1.0f, "the walker slides round the trunk and walks on behind it");
}

#endif
