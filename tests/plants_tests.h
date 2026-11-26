#ifndef ECLIPSE_TESTS_PLANTS_H
#define ECLIPSE_TESTS_PLANTS_H

#include "world/garden.h"

/* Solid-foot oracle: rotate a world point into each independently defined
   ellipse, using double precision rather than the builder's distances. */
static bool plants_on_rock(double x, double z) {
    for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++) {
        const garden_boulder_t *b  = &GARDEN_BOULDERS[i];
        double                  dx = x - b->x, dz = z - b->z;
        double                  a = (cos(b->yaw) * dx - sin(b->yaw) * dz) / b->half[0];
        double                  c = (sin(b->yaw) * dx + cos(b->yaw) * dz) / b->half[2];
        if (a * a + c * c < 1)
            return true;
    }
    return false;
}

static u32 plants_shrub(const garden_instance_t *a, double *radius) {
    u32 best = 0;
    *radius  = 1e20;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *s = &GARDEN_SHRUBS[i];
        double x = (a->pos[0] - s->x) / s->radius, z = (a->pos[2] - s->z) / s->radius;
        double y = (a->pos[1] - garden_height(s->x, s->z)) / s->height;
        double r = sqrt(x * x + y * y + z * z);
        if (r < *radius) {
            best    = i;
            *radius = r;
        }
    }
    return best;
}

static double plants_triangle_area(const tree_element_vertex_t *a) {
    double p[3], q[3];
    for (u32 i = 0; i < 3; i++) {
        p[i] = a[1].pos[i] - a[0].pos[i];
        q[i] = a[2].pos[i] - a[0].pos[i];
    }
    double x = p[1] * q[2] - p[2] * q[1], y = p[2] * q[0] - p[0] * q[2],
           z = p[0] * q[1] - p[1] * q[0];
    return 0.5 * sqrt(x * x + y * y + z * z);
}

static void test_plant_cheap_meshes(void) {
    tap_begin("garden: leaf kite and floret triangle");
    static tree_element_vertex_t leaf[TREE_LEAF_VERTICES], kite[GARDEN_LEAF_VERTICES],
        petal[GARDEN_PETAL_VERTICES], floret[GARDEN_FLORET_VERTICES];
    tree_leaf_mesh(leaf);
    garden_leaf_mesh(kite);
    garden_petal_mesh(petal);
    garden_floret_mesh(floret);
    bool same = true;
    /* Scan beyond both meshes' uv bounds to test both directions, including
       the extrapolated kite vertices. Original curve, independently in double. */
    for (u32 i = 0; i <= 256; i++)
        for (u32 j = 0; j <= 256; j++) {
            double u = -.5 + 2.0 * i / 256, v = -.25 + 1.5 * j / 256;
            bool cut = v > 0 && v < 1 && fabs(2 * u - 1) <= 1.5 * sqrt(3 * v) * (1 - v);
            bool actual = fabs(2 * u - 1) <= tree_leaf_half_width((f32)v);
            same &= actual == cut;
            if (!cut)
                continue;
            level_point_t a, b;
            bool has_a = level_uv(leaf, TREE_LEAF_BLADE_VERTICES, u, v, &a);
            bool has_b = level_uv(kite, GARDEN_LEAF_VERTICES, u, v, &b);
            same &= has_a && has_b;
            if (has_a && has_b) {
                level_point_t d = lp_sub(a, b);
                same &= lp_dot(d, d) <= 1e-10;
            }
        }
    TAP_OK(same, "folded kite and four-triangle leaf cover the same uv at the same 3D points (1e-5)");
    bool contains = true;
    for (u32 i = 0; i < 1024; i++) {
        double a = 2 * 3.141592653589793 * i / 1024;
        double r = .95 * (.5 + .5 * pow(fabs(cos(2.5 * a)), .6));
        for (u32 j = 0; j <= 32; j++) {
            double f = (double)j / 32, u = .5 + .5 * f * r * cos(a), v = .5 + f * r * sin(a) / 2.2;
            level_point_t p;
            contains &= level_uv(floret, GARDEN_FLORET_VERTICES, u, v, &p);
            /* Stay off the equality boundary, where float trig can round
               either way; the interior and exterior must match the shader. */
            if (j < 32)
                contains &= garden_floret_cover((f32)u, (f32)v) > 0;
        }
    }
    double error = level_hausdorff((level_surface_t){petal, GARDEN_PETAL_VERTICES, 2},
                                   (level_surface_t){floret, GARDEN_FLORET_VERTICES, 2});
    printf("# floret Hausdorff %g\n", error);
    TAP_OK(contains && level_tight(GARDEN_FLORET_ERROR, error),
           "one triangle contains the corolla and its bound encloses brute-force error within 15 percent");
}

/* Compare emitted blade area in the same world-space cells before and after
   flower placement. The pink shrub fits in a 64-cell span on every axis. */
typedef struct {
    double area[2];
    u32 count;
} plant_cell_t;
static plant_cell_t plant_cells[64 * 64 * 64];
static const garden_t *capture_foliage;

static void plant_cell_area(const garden_instance_t *leaf, unsigned after) {
    u32 cell = 0;
    for (u32 j = 0; j < 3; j++)
        cell = 64 * cell + ((int)floor(leaf->pos[j] / .06) & 63);
    plant_cells[cell].area[after] += (double)leaf->size * leaf->size;
    plant_cells[cell].count += !after;
}

void plant_test_capture(const garden_t *g, const garden_set_t *set) {
    if (g != capture_foliage)
        return;
    capture_foliage = NULL;
    for (u32 i = 0; i < set->count; i++) {
        const garden_instance_t *leaf = g->instances + set->first + i;
        double radius;
        if (GARDEN_SHRUBS[plants_shrub(leaf, &radius)].kind == GARDEN_SHRUB_PINK)
            plant_cell_area(leaf, 0);
    }
}

/* The garden's plants, built once and shared by the plants and life tests. */
static const garden_t *the_plants(void) {
    static u8       backing[GARDEN_ARENA_BYTES + 320u * 1024u];
    static garden_t garden;
    static bool     built = false;
    if (!built) {
        arena_t arena;
        arena_init(&arena, backing, sizeof backing);
        garden_begin(&garden, &arena);
        capture_foliage = &garden;
        garden_plants_build(&garden, the_tree(), &arena);
        built = true;
    }
    return &garden;
}

/* Project each emitted triangle, expanding each vertex by its maximum
   displacement about the shader hinge. A positive separating interval
   proves clearance at rest and for every simultaneous pair of poses. */
enum { AZ_HEAD, AZ_STALK, AZ_BUD, AZ_TWIG, AZ_STEM, AZ_BRANCH, AZ_KINDS };
typedef struct {
    fvec3 p;
    f32 motion;
} az_vertex_t;
typedef struct {
    fvec3 lo, hi;
} az_box_t;
typedef struct {
    az_vertex_t v[3];
    f32 sway, lateral;
    az_box_t box;
} az_tri_t;
typedef struct {
    az_tri_t *tri;
    u32 n, kind, owner;
    az_box_t box;
} az_part_t;

static az_box_t az_box(az_vertex_t v) {
    fvec3 d = { v.motion, v.motion, v.motion };
    return (az_box_t){ fvec3_sub(v.p, d), fvec3_add(v.p, d) };
}
static az_box_t az_union(az_box_t a, az_box_t b) {
    return (az_box_t){ { fminf(a.lo.x, b.lo.x), fminf(a.lo.y, b.lo.y), fminf(a.lo.z, b.lo.z) },
                       { fmaxf(a.hi.x, b.hi.x), fmaxf(a.hi.y, b.hi.y), fmaxf(a.hi.z, b.hi.z) } };
}
static f32 az_box_gap(az_box_t a, az_box_t b) {
    fvec3 d = fvec3_sub(a.lo, b.hi), e = fvec3_sub(b.lo, a.hi);
    return fmaxf(fmaxf(d.x, e.x), fmaxf(fmaxf(d.y, e.y), fmaxf(d.z, e.z)));
}
static f32 az_axis(const az_tri_t *a, const az_tri_t *b, fvec3 axis) {
    f32 len = sqrtf(fvec3_dot(axis, axis));
    if (len == 0) return 0;
    axis = fvec3_scale(axis, 1 / len);
    f32 lo[2] = { INFINITY, INFINITY }, hi[2] = { -INFINITY, -INFINITY };
    for (u32 k = 0; k < 2; k++)
        for (u32 j = 0; j < 3; j++) {
            az_vertex_t v = (k ? b : a)->v[j];
            f32 d = fvec3_dot(axis, fvec3_sub(v.p, a->v[0].p));
            lo[k] = fminf(lo[k], d - v.motion);
            hi[k] = fmaxf(hi[k], d + v.motion);
        }
    if (a->sway) {
        f32 z = -axis.z * a->sway, x = fabsf(axis.x) * a->lateral;
        lo[0] += fminf(0, z - x);
        hi[0] += fmaxf(0, z + x);
    }
    return fmaxf(lo[0] - hi[1], lo[1] - hi[0]);
}
static f32 az_tri_gap(const az_tri_t *a, const az_tri_t *b, f32 best) {
    f32 gap = az_box_gap(a->box, b->box);
    fvec3 ea[3], eb[3];
    if (gap >= best) return best;
    for (u32 j = 0; j < 3; j++) {
        ea[j] = fvec3_sub(a->v[(j + 1) % 3].p, a->v[j].p);
        eb[j] = fvec3_sub(b->v[(j + 1) % 3].p, b->v[j].p);
    }
    gap = fmaxf(gap, az_axis(a, b, fvec3_cross(ea[0], ea[1])));
    gap = fmaxf(gap, az_axis(a, b, fvec3_cross(eb[0], eb[1])));
    for (u32 i = 0; i < 3 && gap < best; i++)
        for (u32 j = 0; j < 3 && gap < best; j++) {
            gap = fmaxf(gap, az_axis(a, b, fvec3_cross(ea[i], eb[j])));
            fvec3 d = fvec3_sub(a->v[i].p, b->v[j].p);
            gap = fmaxf(gap, az_axis(a, b, d));
            gap = fmaxf(gap, az_axis(a, b, fvec3_cross(ea[i], fvec3_cross(d, ea[i]))));
            gap = fmaxf(gap, az_axis(a, b, fvec3_cross(eb[j], fvec3_cross(d, eb[j]))));
        }
    /* With moving vertices the closest separating axis can lie between
       the rest-pose edge normals. Also try directions on the unit cube. */
    if (a->sway && gap < .00002f)
        for (int x = 0; x <= 2 && gap < .00002f; x++)
            for (int y = -2; y <= 2 && gap < .00002f; y++)
                for (int z = -2; z <= 2 && gap < .00002f; z++)
                    gap = fmaxf(gap, az_axis(a, b, (fvec3){ x, y, z }));
    return fminf(best, gap);
}

static f32 az_part_gap(const az_part_t *a, const az_part_t *b, f32 best) {
    if (best <= 0 || az_box_gap(a->box, b->box) >= best)
        return best;
    for (u32 k = 0; k < a->n; k++) {
        if (az_box_gap(a->tri[k].box, b->box) >= best)
            continue;
        for (u32 l = 0; l < b->n; l++)
            best = az_tri_gap(a->tri + k, b->tri + l, best);
    }
    return best;
}
static fvec3 az_world(const garden_instance_t *a, double x, double y, double z) {
    double out[3];
    quat_turn(a->quat, (double[3]){ x, y, z }, out);
    return (fvec3){ a->pos[0] + a->size * out[0], a->pos[1] + a->size * out[1], a->pos[2] + a->size * out[2] };
}
static void az_fill(az_part_t *part, az_tri_t *tri, u32 kind, u32 owner, const garden_instance_t *a,
                    const tree_element_vertex_t *mesh, u32 n, f32 chord) {
    *part = (az_part_t){ .kind = kind, .owner = owner, .tri = tri, .n = n / 3 };
    for (u32 i = 0; i < n; i++, mesh++) {
        const f32 *p = mesh->pos;
        fvec3 arm = { p[0], p[1] + TREE_FLOWER_STALK, p[2] };
        az_vertex_t v = { az_world(a, p[0], p[1], p[2]), chord * a->size * fvec3_length(arm) };
        az_tri_t *t0 = &tri[i / 3];
        t0->v[i % 3] = v;
        t0->box = i % 3 ? az_union(t0->box, az_box(v)) : az_box(v);
        part->box = i ? az_union(part->box, az_box(v)) : az_box(v);
    }
}
static void test_azalea(const garden_t *g) {
    f32 angle = 0, sideways = 0;
    FILE *fp = fopen(SHADER_DIR "plant_pose.glsl", "r");
    char line[256];
    while (fp && fgets(line, sizeof line, fp)) {
        sscanf(line, " const float PLANT_TURN_RAD = %f", &angle);
        sscanf(line, " const float PLANT_FLUTTER = %f", &sideways);
    }
    if (fp) fclose(fp);
    /* For a unit quaternion the rotation chord is twice |q.xyz|. */
    f32 chord = sqrtf(2) * angle;
    static tree_element_vertex_t levels[TREE_FLOWER_LEVEL_VERTICES], head[TREE_FLOWER_LEVEL_VERTICES],
        stalk[TREE_FLOWER_LEVEL_VERTICES], bud[GARDEN_LEAF_VERTICES], twig[TREE_STALK_VERTICES];
    tree_flower_levels(levels);
    u32 nh = 0, ns = 0;
    for (u32 i = 0; i < TREE_FLOWER_LEVEL_VERTICES; i += 3) {
        bool pedicel = fminf(levels[i].pos[1], fminf(levels[i + 1].pos[1], levels[i + 2].pos[1])) < -.5f;
        memcpy(pedicel ? stalk + ns : head + nh, levels + i, 3 * sizeof *levels);
        if (pedicel)
            ns += 3;
        else
            nh += 3;
    }
    garden_leaf_mesh(bud);
    tree_stalk_mesh(twig, 0, .003f, -1, .012f, false);
    const garden_set_t *sets[AZ_KINDS] = { 0 }, *leaves = NULL;
    for (u32 i = 0; i < g->set_count; i++) {
        const garden_set_t *set = &g->sets[i];
        if (!set->shrub) continue;
        if (set->kind == GARDEN_KIND_SHOOT) sets[AZ_TWIG] = set;
        if (set->kind == GARDEN_KIND_FLOWER) sets[AZ_HEAD] = sets[AZ_STALK] = set;
        if (set->kind == GARDEN_KIND_LEAF) {
            if (leaves)
                sets[AZ_BUD] = set;
            else
                leaves = set;
        }
    }
    if (!leaves || !sets[AZ_HEAD] || !sets[AZ_BUD] || !sets[AZ_TWIG]) {
        TAP_OK(false, "azalea emits complete flowering parts");
        return;
    }
    const tree_element_vertex_t *meshes[] = { head, stalk, bud, twig };
    u32 vertices[] = { nh, ns, GARDEN_LEAF_VERTICES, TREE_STALK_VERTICES };
    u32 capacity = g->index_count / 72, triangles = g->index_count / 3;
    for (u32 k = 0; k < AZ_STEM; k++) {
        capacity += sets[k]->count;
        triangles += vertices[k] / 3 * sets[k]->count;
    }
    az_part_t *parts = calloc(capacity, sizeof *parts);
    az_tri_t *tris = calloc(triangles, sizeof *tris);
    u32 n = 0, nt = 0, count[AZ_KINDS] = { 0 }, surface = 0;
    bool       whole = true;
    /* HEAD's size quartiles in metres. Bound each rank within three percent. */
    const f32             quartile[] = { .02303f, .02784f, .03103f };
    u32                   below[3] = { 0 }, above[3] = { 0 };
    u32                   next_flower = 0, histogram[6] = { 0 };
    const garden_shrub_t *s = &GARDEN_SHRUBS[2];
    for (u32 kind = 0; kind < AZ_STEM; kind++) {
        const garden_set_t *set = sets[kind];
        for (u32 j = 0; j < set->count; j++) {
            const garden_instance_t *a = &g->instances[set->first + j];
            if (kind == AZ_HEAD)
                for (u32 q = 0; q < 3; q++) {
                    below[q] += a->size < .97f * quartile[q];
                    above[q] += a->size > 1.03f * quartile[q];
                }
            if (kind == AZ_TWIG) {
                double radius;
                if (GARDEN_SHRUBS[plants_shrub(a, &radius)].kind != GARDEN_SHRUB_PINK)
                    continue;
                u32   cluster = count[AZ_TWIG];
                fvec3 tip     = az_world(a, 0, 0, 0);
                u32   start   = next_flower;
                fvec3 root = az_world(a, 0, -1, 0), stem = fvec3_sub(tip, root);
                while (next_flower < sets[AZ_HEAD]->count) {
                    const garden_instance_t *f = &g->instances[sets[AZ_HEAD]->first + next_flower];
                    fvec3 base = az_world(f, 0, -TREE_FLOWER_STALK, 0), d = fvec3_sub(base, root);
                    f32   t = f32_clamp(fvec3_dot(d, stem) / fvec3_dot(stem, stem), 0, 1);
                    if (fvec3_length(fvec3_sub(d, fvec3_scale(stem, t))) > .002f)
                        break;
                    if (next_flower == start)
                        whole &= fvec3_length(fvec3_sub(base, tip)) < .002f;
                    whole &= f->size >= (next_flower == start ? .028f : .018f) &&
                             f->size <= (next_flower == start ? .038f : .032f);
                    next_flower++;
                }
                u32 flowers = next_flower - start;
                if (flowers < 2 || flowers > 5)
                    whole = false;
                else
                    histogram[flowers]++;
                if (cluster < sets[AZ_BUD]->count) {
                    fvec3 base  = az_world(&g->instances[sets[AZ_BUD]->first + cluster], 0, 0, .3f);
                    fvec3 d     = fvec3_sub(base, root);
                    f32   t     = f32_clamp(fvec3_dot(d, stem) / fvec3_dot(stem, stem), 0, 1);
                    whole      &= fvec3_length(fvec3_sub(d, fvec3_scale(stem, t))) < .004f;
                }
                for (u32 k = 0; k < leaves->count; k++) {
                    const garden_instance_t *leaf = &g->instances[leaves->first + k];
                    if (fabsf(leaf->pos[0] - tip.x) > .1f || fabsf(leaf->pos[2] - tip.z) > .1f)
                        continue;
                    tree_element_vertex_t mesh[GARDEN_LEAF_VERTICES];
                    memcpy(mesh, bud, sizeof mesh);
                    bool close = false;
                    for (u32 v = 0; v < GARDEN_LEAF_VERTICES; v++) {
                        f32  *p     = mesh[v].pos;
                        f32 width = leaf->color[3] < 253 ? 2 * leaf->color[3] / 255.f : 1;
                        fvec3 world = az_world(leaf, width * p[0], p[1], p[2]);
                        p[0] = world.x; p[1] = world.y; p[2] = world.z;
                        if (v % 3 == 2) {
                            level_triangle_t t = level_triangle(mesh + v - 2);
                            close |= level_closest(&t, (level_point_t){{tip.x, tip.y, tip.z}}, 0) < .0181 * .0181;
                        }
                    }
                    if (close) {
                        surface++;
                        break;
                    }
                }
            }
            az_fill(&parts[n++], tris + nt, kind, j, a, meshes[kind], vertices[kind], kind <= AZ_STALK ? chord : 0);
            nt += vertices[kind] / 3;
            count[kind]++;
        }
    }
    /* A six-sided outer shoot has three seven-vertex rings and 24
       triangles. Identify it by its emitted base radius and bark material. */
    for (u32 i = 0; i < g->part_count; i++) {
        garden_part_t part = g->parts[i];
        if (part.material != GARDEN_MAT_STEM) continue;
        for (u32 j = part.first_index; j + 72 <= part.first_index + part.index_count; j += 3) {
            u32 v = g->indices[j];
            garden_vertex_t *p = g->vertices + v;
            if (v + 6 >= g->vertex_count || g->indices[j + 1] != v + 7 || p->uv[0] != 0 || p->uv[1] != 0 ||
                hypotf(p->pos[0] - s->x, p->pos[2] - s->z) > 1)
                continue;
            f32 radius = p[6].uv[0] / (2 * PI_F32);
            u32 kind = fabsf(radius - .003f) < 1e-7f ? AZ_STEM : AZ_BRANCH;
            if (kind == AZ_BRANCH && fabsf(radius - .006f) > 1e-7f) continue;
            tree_element_vertex_t mesh[72];
            for (u32 k = 0; k < 72; k++) memcpy(mesh[k].pos, g->vertices[g->indices[j + k]].pos, sizeof mesh[k].pos);
            garden_instance_t identity = { .size = 1, .quat = { 0, 0, 0, 1 } };
            az_fill(&parts[n++], tris + nt, kind, count[kind]++, &identity, mesh, 72, 0);
            nt += 24;
            j += 69;
        }
    }
    f32 gaps[AZ_KINDS][AZ_KINDS];
    for (u32 i = 0; i < AZ_KINDS; i++)
        for (u32 j = 0; j < AZ_KINDS; j++) gaps[i][j] = INFINITY;
    for (u32 i = 0; i < n; i++)
        for (u32 j = 0; j < i; j++) {
            const az_part_t *a = &parts[i], *b = &parts[j];
            if (a->kind == AZ_STALK && b->kind == AZ_HEAD && a->owner == b->owner) continue;
            u32 low = a->kind < b->kind ? a->kind : b->kind;
            u32 high = a->kind < b->kind ? b->kind : a->kind;
            f32 *gap = &gaps[low][high];
            *gap = az_part_gap(a, b, *gap);
        }
    /* Enclose the three drift endpoints (calm and both crosswind
       extremes) and the rotation about the leaf base at every shader phase. */
    f32 leaf_gap[3] = { INFINITY, INFINITY, INFINITY };
    fvec3 wind = { 0 };
    fp = fopen(SHADER_DIR "wind.glsl", "r");
    while (fp && fgets(line, sizeof line, fp))
        if (sscanf(line, " const vec3 WIND_DIR = vec3(%f, %f, %f)", &wind.x, &wind.y, &wind.z) == 3)
            break;
    if (fp)
        fclose(fp);
    u32 pink_leaves = 0;
    for (u32 i = 0; i < leaves->count; i++) {
        const garden_instance_t *leaf = &g->instances[leaves->first + i];
        double radius;
        if (GARDEN_SHRUBS[plants_shrub(leaf, &radius)].kind != GARDEN_SHRUB_PINK)
            continue;
        pink_leaves++;
        plant_cell_area(leaf, 1);
        az_tri_t tri[GARDEN_LEAF_VERTICES / 3];
        az_part_t blade = { .tri = tri, .n = GARDEN_LEAF_VERTICES / 3 };
        for (u32 k = 0; k < GARDEN_LEAF_VERTICES; k++) {
            const f32 *v = bud[k].pos;
            f32 width = leaf->color[3] < 253 ? 2 * leaf->color[3] / 255.f : 1;
            fvec3 local = { v[0] * width, v[1], v[2] };
            az_vertex_t vert = { az_world(leaf, local.x, local.y, local.z),
                                 chord * leaf->size * fvec3_length(local) };
            az_tri_t *t = &tri[k / 3];
            t->v[k % 3] = vert;
            t->box = k % 3 ? az_union(t->box, az_box(vert)) : az_box(vert);
            if (k % 3 == 2) {
                t->sway = leaf->sway;
                t->lateral = sideways * t->sway;
                t->box.lo.z -= t->sway;
                t->box.lo.x -= t->lateral;
                t->box.hi.x += t->lateral;
                blade.box = k == 2 ? t->box : az_union(blade.box, t->box);
            }
        }
        for (u32 j = 0; j < n && parts[j].kind <= AZ_BUD; j++) {
            az_part_t *part = &parts[j];
            f32 *gap = &leaf_gap[part->kind];
            *gap = az_part_gap(&blade, part, *gap);
        }
    }
    printf("# %u pink leaves, leaf-to-head/stalk/bud gap (mm) %.4f %.4f %.4f\n", pink_leaves,
           1000 * fmaxf(0, leaf_gap[0]), 1000 * fmaxf(0, leaf_gap[1]), 1000 * fmaxf(0, leaf_gap[2]));
    TAP_OK(wind.x == 0 && wind.y == 0 && wind.z == -1 && sideways > 0 && leaf_gap[0] > 1e-6f &&
               leaf_gap[1] > 1e-6f && leaf_gap[2] > 1e-6f,
           "moving azalea blades clear flower heads, stalks and buds");
    u32 populated = 0, sparse = 0;
    double area[2] = { 0 };
    for (size_t i = 0; i < sizeof plant_cells / sizeof plant_cells[0]; i++) {
        const plant_cell_t *c = plant_cells + i;
        area[0] += c->area[0];
        area[1] += c->area[1];
        if (c->count >= 8) {
            populated++;
            sparse += c->area[1] < .5 * c->area[0];
        }
    }
    TAP_OK(populated && area[1] >= .85 * area[0] && sparse < .08 * populated,
           "retain 85% of blade area and half the local cover in 92% of populated 6 cm cells");
    bool clear = angle > 0 && count[AZ_STEM] > 0 && count[AZ_BRANCH] > 0;
    for (u32 i = 0; i < AZ_KINDS; i++) {
        printf("# azalea gap %u (mm):", i);
        for (u32 j = i; j < AZ_KINDS; j++) {
            printf(" %.4f", 1000 * fmaxf(0, gaps[i][j]));
            /* HEAD has both shared sockets and two crossings between fixed lobe branches. */
            if (i == AZ_BRANCH && j == AZ_BRANCH) continue;
            clear &= isfinite(gaps[i][j]) && gaps[i][j] > 1e-6f;
        }
        puts("");
    }
    printf("# azalea %u blossoms, %u twigs, %u buds, %u outer stems, %u sites within 18.1 mm of foliage\n",
           count[AZ_HEAD], count[AZ_TWIG], count[AZ_BUD], count[AZ_STEM], surface);
    TAP_OK(clear, "azalea triangle pairs stay separated throughout shader flutter");
    printf("# clusters of 2/3/4/5: %u %u %u %u\n", histogram[2], histogram[3], histogram[4], histogram[5]);
    for (u32 q = 0; q < 3; q++)
        whole &= 4 * below[q] < (q + 1) * count[AZ_HEAD] && 4 * above[q] < (3 - q) * count[AZ_HEAD];
    for (u32 k = 2; k <= 5; k++)
        whole &= histogram[k] >= .21f * count[AZ_TWIG] && histogram[k] <= .29f * count[AZ_TWIG];
    TAP_OK(whole && next_flower == count[AZ_HEAD] && count[AZ_HEAD] >= 3600 && count[AZ_BUD] == count[AZ_TWIG] &&
               surface == count[AZ_TWIG],
           "dense whole azalea clusters sit at the leaf surface");
    free(tris);
    free(parts);
}

static void test_plants(void) {
    tap_begin("garden: plants");
    const garden_t *g = the_plants();
    test_azalea(g);
    for (u32 i = 0; i < g->set_count; i++)
        printf("# plant set %u: kind %u, %u instances, casts %u\n", i, g->sets[i].kind,
               g->sets[i].count, g->sets[i].casts);

    /* The sets by what they are, not by their order. */
    const garden_set_t *lawn = &g->sets[g->lawn_set], *stems = lawn + 1, *heads = lawn + 2, *petals = NULL;
    for (u32 i = 0; i < g->set_count; i++)
        if (g->sets[i].kind == GARDEN_KIND_PETAL)
            petals = &g->sets[i];

    bool roots = true, heights = true;
    for (const garden_set_t *set = lawn; set <= stems; set++) {
        for (u32 i = 0; i < set->count; i += 3) {
            const garden_instance_t *a = &g->instances[set->first + i];
            double                   x = a->pos[0], z = a->pos[2];
            roots   &= !(x >= GARDEN_PATH_X0 && x <= GARDEN_PATH_X1) &&
                       garden_gravel_distance(x, z) >= -0.05f && !plants_on_rock(x, z) &&
                       hypot(x - TREE_BASE_X, z - TREE_BASE_Z) >= 0.2;
            heights &= fabs(a->pos[1] - garden_height(x, z)) <= 1e-4;
        }
    }
    TAP_OK(roots && heights,
           "grass and flower stems avoid hard ground and the trunk; roots meet the terrain");

    /* Each tile's run holds the blades rooted in its square, and any prefix
       of it thins the tile evenly: its first quarter holds 21..29 percent
       of each populated half (about 2,000 blades: three standard errors). */
    bool tiled = g->lawn_tiles[0] == 0 && g->lawn_tiles[GARDEN_LAWN_TILES * GARDEN_LAWN_TILES] == lawn->count,
         thinning = true;
    for (u32 t = 0; t < GARDEN_LAWN_TILES * GARDEN_LAWN_TILES; t++) {
        u32 all[2] = { 0 }, prefix[2] = { 0 }, n = g->lawn_tiles[t + 1] - g->lawn_tiles[t];
        double x0 = -5 + (t % GARDEN_LAWN_TILES) * GARDEN_LAWN_TILE_M, z0 = -5 + (t / GARDEN_LAWN_TILES) * GARDEN_LAWN_TILE_M;
        for (u32 i = 0; i < n; i++) {
            const garden_instance_t *a = &g->instances[lawn->first + g->lawn_tiles[t] + i];
            double u = (a->pos[0] - x0) / GARDEN_LAWN_TILE_M, v = (a->pos[2] - z0) / GARDEN_LAWN_TILE_M;
            tiled &= u >= -1e-6 && u < 1 + 1e-6 && v >= -1e-6 && v < 1 + 1e-6;
            u32 q = u >= 0.5;
            all[q]++;
            prefix[q] += i < n / 4;
        }
        for (u32 q = 0; q < 2; q++)
            if (all[q] > 1500)
                thinning &= prefix[q] >= 0.21 * all[q] && prefix[q] <= 0.29 * all[q];
    }
    TAP_OK(tiled && thinning, "the lawn's tiles hold the blades rooted in them; a tile's first quarter thins it evenly");

    /* The shrubs are not domes: seen from above, the outermost foliage in
       sixteen directions round each shrub's centre differs by a quarter or
       more between the nearest and the farthest (a dome's by a few percent). */
    static double reach[GARDEN_SHRUB_COUNT][16];
    for (u32 i = 0; i < g->set_count; i++) {
        const garden_set_t *set = &g->sets[i];
        if (set->kind != GARDEN_KIND_LEAF || !set->casts)
            continue;
        for (u32 k = 0; k < set->count; k += 4) {
            const garden_instance_t *a = &g->instances[set->first + k];
            double                   r;
            u32                      shrub = plants_shrub(a, &r);
            double dx = a->pos[0] - GARDEN_SHRUBS[shrub].x, dz = a->pos[2] - GARDEN_SHRUBS[shrub].z;
            u32    sector = (u32)floor((atan2(dz, dx) + PI_F32) / (2 * PI_F32) * 16) & 15;
            reach[shrub][sector] = fmax(reach[shrub][sector], hypot(dx, dz));
        }
    }
    bool lobed = true;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        double lo = 1e9, hi = 0;
        for (u32 k = 0; k < 16; k++) {
            lo = fmin(lo, reach[i][k]);
            hi = fmax(hi, reach[i][k]);
        }
        printf("# shrub %u: outline from above %.2f..%.2f m\n", i, lo, hi);
        lobed &= lo > 0 && hi >= 1.25 * lo;
    }
    TAP_OK(lobed, "every shrub's outline from above varies by a quarter or more round it");

    static tree_element_vertex_t frond[GARDEN_FROND_VERTICES], shadow[GARDEN_FROND_SHADOW_VERTICES];
    garden_frond_mesh(frond);
    garden_frond_shadow_mesh(shadow);
    double full = 0, cut = 0, shadow_area = 0;
    /* Triangle-barycentric quadrature, independent of the shadow builder's
       rectangular UV integration. Both subtriangles of each lattice cell. */
    enum { QUADRATURE = 40 };
    for (u32 t = 0; t < GARDEN_FROND_VERTICES; t += 3) {
        const tree_element_vertex_t *a     = &frond[t];
        double                       area  = plants_triangle_area(a);
        full                              += area;
        for (u32 i = 0; i < QUADRATURE; i++)
            for (u32 j = 0; j < QUADRATURE - i; j++) {
                for (u32 half = 0; half < 2; half++) {
                    if (half && i + j + 1 >= QUADRATURE)
                        continue;
                    double b  = (i + (half ? 2.0 / 3 : 1.0 / 3)) / QUADRATURE,
                           c  = (j + (half ? 2.0 / 3 : 1.0 / 3)) / QUADRATURE;
                    double u  = (1 - b - c) * a[0].uv[0] + b * a[1].uv[0] + c * a[2].uv[0];
                    double v  = (1 - b - c) * a[0].uv[1] + b * a[1].uv[1] + c * a[2].uv[1];
                    cut      += area / (QUADRATURE * QUADRATURE) * garden_frond_cover(u, v);
                }
            }
    }
    for (u32 t = 0; t < GARDEN_FROND_SHADOW_VERTICES; t += 3)
        shadow_area += plants_triangle_area(&shadow[t]);
    printf("# frond: cut %.3f%%, shadow area error %.3f%%\n", 100 * cut / full,
           100 * fabs(shadow_area / cut - 1));
    TAP_OK(cut > 0 && fabs(shadow_area / cut - 1) <= 0.03,
           "frond shadow triangles match numerically cut 3D strip area within 3 percent");
    bool pinnae = true;
    for (u32 side = 0; side < 2; side++) {
        u32  runs     = 0;
        bool previous = false;
        for (u32 i = 0; i < 8192; i++) {
            bool inside = garden_frond_cover(side ? 0.8f : 0.2f, ((f32)i + 0.5f) / 8192) > 0;
            if (inside && !previous)
                runs++;
            previous = inside;
        }
        printf("# frond side %u: %u separate pinnae\n", side, runs);
        pinnae &= runs >= 18;
    }
    TAP_OK(pinnae && cut / full >= 0.35 && cut / full <= 0.60,
           "the cut strip has 18 or more separate pinnae on each side and covers 35..60 percent");

    bool rocks = true, resting = true;
    u32  close = 0, far = 0, edge = 0, middle = 0, seat = 0;
    for (u32 i = 0; i < petals->count; i++) {
        const garden_instance_t *a = &g->instances[petals->first + i];
        f32                      x = a->pos[0], z = a->pos[2];
        bool on_path = x >= GARDEN_PATH_X0 && x <= GARDEN_PATH_X1;
        bool on_seat = x >= GARDEN_SEAT_X0 && x <= GARDEN_SEAT_X1 && fabsf(z - GARDEN_BENCH_Z) <= GARDEN_BENCH_LENGTH_M / 2;
        rocks   &= !plants_on_rock(x, z);
        resting &= on_seat ? fabs(a->pos[1] - (GARDEN_SEAT_Y + 0.001)) < 1e-4
                   : on_path ? fabs(a->pos[1] - 0.0015) < 1e-4 : a->pos[1] >= garden_height(x, z);
        double r  = hypot(x - TREE_BASE_X, z - TREE_BASE_Z);
        close    += r <= 2.5;
        far      += r > 4;
        seat     += on_seat;
        /* The path's outer 0.3 m each side against its middle 0.6 m, in the
           band beside the crown where the fall is about even along z. */
        if (on_path && z > -3.5f && z < 0.5f) {
            f32 d = fminf(x - GARDEN_PATH_X0, GARDEN_PATH_X1 - x);
            edge   += d < 0.3f;
            middle += d > 0.9f;
        }
    }
    /* Brute-force clipped areas: the trunk is close to two slab edges, so
       whole-circle areas would misstate the near/far density ratio. */
    u32 close_area = 0, far_area = 0;
    for (u32 z = 0; z < 125; z++)
        for (u32 x = 0; x < 125; x++) {
            double r2   = pow(-5 + (x + 0.5) * 0.08 - TREE_BASE_X, 2) +
                          pow(-5 + (z + 0.5) * 0.08 - TREE_BASE_Z, 2);
            close_area += r2 <= 2.5 * 2.5;
            far_area   += r2 > 4 * 4;
        }
    printf("# petals: near/far density %.2f, path edge/middle density %.2f, %u on the seat\n",
           (double)close * far_area / (far * close_area), (double)edge * 0.6 / (middle * 0.6), seat);
    TAP_OK(resting && rocks, "fallen petals lie on the seat, the path or above the lawn, and avoid rock footprints");
    TAP_OK((double)close * far_area >= 3.0 * far * close_area,
           "petal density near the tree is at least three times the distant density");
    /* Edge strips 2 x 0.3 m against a middle strip 0.6 m wide: equal areas. */
    TAP_OK(edge >= 2 * middle && seat >= 10 && seat <= 60,
           "petals drift along the path's edges (twice its middle's density) and lie a few dozen on the seat");

    bool attached = true;
    static tree_element_vertex_t blade_mesh[GARDEN_BLADE_VERTICES];
    static tree_element_vertex_t flower[TREE_FLOWER_VERTICES];
    garden_blade_mesh(blade_mesh);
    tree_flower_mesh(flower);
    double root = stalk_length(flower, TREE_FLOWER_VERTICES);
    /* The tip triangle's first two corners are opposite edges of the blade. */
    const tree_element_vertex_t *end = blade_mesh + GARDEN_BLADE_VERTICES - 3;
    double tip[3], chord[3];
    for (u32 j = 0; j < 3; j++) {
        tip[j] = 0;
        chord[j] = 0;
        for (u32 k = 0; k < 3; k++) {
            if (end[k].uv[1] == 1)
                tip[j] = end[k].pos[j];
            else
                chord[j] -= .5 * end[k].pos[j];
        }
        chord[j] += tip[j];
    }
    for (u32 i = 0; i < stems->count; i += 37) {
        const garden_instance_t *a = &g->instances[stems->first + i],
                                *b = &g->instances[heads->first + i];
        double blade[3]            = { tip[0] * a->size, tip[1] * a->size, tip[2] * a->size },
               stalk[3]            = { 0, -root * b->size, 0 }, t[3], h[3];
        quat_turn(a->quat, blade, t);
        quat_turn(b->quat, stalk, h);
        double gap2 = 0;
        for (u32 j = 0; j < 3; j++)
            gap2 += pow(a->pos[j] + t[j] - b->pos[j] - h[j], 2);
        double tangent[3], axis[3], up[] = {0, 1, 0};
        quat_turn(a->quat, chord, tangent);
        quat_turn(b->quat, up, axis);
        double alignment = (tangent[0]*axis[0] + tangent[1]*axis[1] + tangent[2]*axis[2]) /
                           sqrt(tangent[0]*tangent[0] + tangent[1]*tangent[1] + tangent[2]*tangent[2]);
        attached &= alignment > cos(2 * 3.14159265 / 180) && gap2 < 4e-8;
    }
    TAP_OK(attached, "sampled lawn flower stalks meet their paired stem tips within 0.2 mm and follow the final chord within two degrees");
}

#endif
