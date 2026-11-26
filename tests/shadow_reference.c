/* Host-only references (the card's ground shadow, the tree's alone on the
   bench seat or on the ground) and caster export. */
#include "core/assert.h"
#include "world/eclipse.h"
#include "world/garden.h"
#include "world/test_scene.h"
#include "world/tree.h"
#include "world/tree_mesh.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double dx, dz, weight; } ray_t;

/* The quadrature rays of the visible disc: a 128 x 128 grid, each point
   weighted by its limb darkening; dx, dz the ray's horizontal offset per
   metre of height. Returns the count; *total the sum of the weights. */
static int disc_rays(const eclipse_state_t *state, ray_t rays[128 * 128], double *total) {
    int count = 0;
    *total = 0;
    for (int j = 0; j < 128; j++) {
        double y = -1 + (j + 0.5) / 64;
        for (int i = 0; i < 128; i++) {
            double x = -1 + (i + 0.5) / 64, r2 = x * x + y * y;
            double mx = x - state->moon_x, my = y - state->moon_y;
            double k = state->moon_ratio;
            if (r2 > 1 || mx * mx + my * my <= k * k)
                continue;
            double mu = sqrt(1 - r2);
            double w = 1 - ECLIPSE_LIMB_U * (1 - mu) - ECLIPSE_LIMB_V * (1 - mu * mu);
            fvec3 d = eclipse_disc_direction(state, x, y);
            if (state->sun_dir.y <= 0 || d.y <= 0)
                continue;
            rays[count++] = (ray_t){ (double)d.x / d.y, (double)d.z / d.y, w };
            *total += w;
        }
    }
    return count;
}

/* Writes a size x size 16-bit PGM row by row; NULL on failure. */
static FILE *pgm_open(const char *path, int size) {
    FILE *out = fopen(path, "wb");
    if (!out) {
        perror(path);
        return NULL;
    }
    fprintf(out, "P5\n%d %d\n65535\n", size, size);
    return out;
}

static bool passes(const test_card_t *card, double x, double z) {
    if (fabs(x - card->centre_x) > card->half_size ||
        fabs(z - card->centre_z) > card->half_size)
        return true;
    for (int i = 0; i < TEST_CARD_HOLE_COUNT; i++) {
        if (fabs(x - card->holes[i].x) < card->holes[i].half &&
            fabs(z - card->holes[i].z) < card->holes[i].half)
            return true;
    }
    return false;
}

/* Centre of the card's shadow on the ground for this sun, and the side of the
   ground square the reference covers, in metres. */
#define PINHOLE_SIDE 1.2

static void shadow_centre(const eclipse_state_t *s, const test_card_t *card, double *cx, double *cz) {
    *cx = card->centre_x - (double)s->sun_dir.x * card->height / s->sun_dir.y;
    *cz = card->centre_z - (double)s->sun_dir.z * card->height / s->sun_dir.y;
}

static int pinhole(eclipse_state_t state, int size, const char *path) {
    static ray_t rays[128 * 128];
    static unsigned char row[1024 * 2];
    test_card_t card;
    test_scene_card(&card);
    double cx, cz;
    shadow_centre(&state, &card, &cx, &cz);
    double total, min_dx = INFINITY, max_dx = -INFINITY;
    double min_dz = INFINITY, max_dz = -INFINITY;
    int count = disc_rays(&state, rays, &total);
    for (int r = 0; r < count; r++) {
        rays[r].dx *= card.height;
        rays[r].dz *= card.height;
        min_dx = fmin(min_dx, rays[r].dx); max_dx = fmax(max_dx, rays[r].dx);
        min_dz = fmin(min_dz, rays[r].dz); max_dz = fmax(max_dz, rays[r].dz);
    }
    FILE *out = pgm_open(path, size);
    if (!out)
        return 1;
    double minimum = 1, maximum = 0, sum = 0;
    for (int j = 0; j < size; j++) {
        double z = cz - PINHOLE_SIDE / 2 + (j + 0.5) * PINHOLE_SIDE / size;
        for (int i = 0; i < size; i++) {
            double x = cx - PINHOLE_SIDE / 2 + (i + 0.5) * PINHOLE_SIDE / size;
            double value = 0;
            if (count > 0) {
                double x0 = x + min_dx, x1 = x + max_dx;
                double z0 = z + min_dz, z1 = z + max_dz;
                /* Exact bounds of all quadrature rays skip uniformly lit or
                   blocked pixels; boundary pixels still integrate every ray. */
                if (x1 < card.centre_x - card.half_size || x0 > card.centre_x + card.half_size ||
                    z1 < card.centre_z - card.half_size || z0 > card.centre_z + card.half_size) {
                    value = 1;
                } else {
                    bool boundary = x0 < card.centre_x - card.half_size ||
                                    x1 > card.centre_x + card.half_size ||
                                    z0 < card.centre_z - card.half_size ||
                                    z1 > card.centre_z + card.half_size;
                    for (int h = 0; h < TEST_CARD_HOLE_COUNT; h++) {
                        test_card_hole_t hole = card.holes[h];
                        boundary |= x1 > hole.x - hole.half && x0 < hole.x + hole.half &&
                                    z1 > hole.z - hole.half && z0 < hole.z + hole.half;
                    }
                    if (boundary) {
                        double lit = 0;
                        for (int r = 0; r < count; r++) {
                            if (passes(&card, x + rays[r].dx, z + rays[r].dz))
                                lit += rays[r].weight;
                        }
                        value = lit / total;
                    }
                }
            }
            minimum = fmin(minimum, value); maximum = fmax(maximum, value); sum += value;
            unsigned sample = (unsigned)(value * 65535 + 0.5);
            row[2 * i] = (unsigned char)(sample >> 8);
            row[2 * i + 1] = (unsigned char)(sample & 255);
        }
        if (fwrite(row, 2, (size_t)size, out) != (size_t)size) {
            fprintf(stderr, "%s: failed to write PGM samples\n", path);
            fclose(out);
            return 1;
        }
    }
    if (fclose(out) != 0) {
        perror(path);
        return 1;
    }
    fprintf(stderr, "min=%.9f max=%.9f mean=%.9f\n", minimum, maximum, sum / ((double)size * size));
    printf("%.9g %.9g %.9g\n", cx, cz, PINHOLE_SIDE);
    return 0;
}

/* A buffered OBJ writer: faces are written by hand, a million of them. */
typedef struct {
    FILE    *f;
    char     buf[1 << 20];
    size_t   n;
    unsigned next; /* index of the next vertex, 1-based */
} obj_t;

/* A failed write sets the stream's error flag, checked at the end. */
static void obj_flush(obj_t *o) {
    if (o->n)
        (void)fwrite(o->buf, 1, o->n, o->f);
    o->n = 0;
}

static void obj_reserve(obj_t *o, size_t bytes) {
    if (o->n + bytes > sizeof o->buf)
        obj_flush(o);
}

static void obj_vertex(obj_t *o, double x, double y, double z) {
    obj_reserve(o, 96);
    o->n += (size_t)snprintf(o->buf + o->n, 96, "v %.9g %.9g %.9g\n", x, y, z);
    o->next++;
}

static void obj_uint(obj_t *o, unsigned v) {
    char tmp[12];
    int  k = 0;
    do {
        tmp[k++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    o->buf[o->n++] = ' ';
    while (k)
        o->buf[o->n++] = tmp[--k];
}

/* A triangle of absolute 1-based vertex indices. */
static void obj_face(obj_t *o, unsigned a, unsigned b, unsigned c) {
    obj_reserve(o, 40);
    o->buf[o->n++] = 'f';
    obj_uint(o, a);
    obj_uint(o, b);
    obj_uint(o, c);
    o->buf[o->n++] = '\n';
}

/* v' = v + 2 q.xyz cross (q.xyz cross v + q.w v). */
static void quat_rotate(const f32 q[4], const double v[3], double out[3]) {
    double qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    double tx = qy * v[2] - qz * v[1] + qw * v[0];
    double ty = qz * v[0] - qx * v[2] + qw * v[1];
    double tz = qx * v[1] - qy * v[0] + qw * v[2];
    out[0] = v[0] + 2 * (qy * tz - qz * ty);
    out[1] = v[1] + 2 * (qz * tx - qx * tz);
    out[2] = v[2] + 2 * (qx * ty - qy * tx);
}

/* Every instance of a triangle-list mesh, its corners shared where the list
   repeats them: pos + rotate(quat, local * size). */
static void obj_instances(obj_t *o, const tree_element_vertex_t *mesh, unsigned count,
                          const tree_instance_t *in, u32 instances) {
    unsigned slot[64], unique = 0;
    unsigned first[64]; /* list index of each unique corner */
    for (unsigned i = 0; i < count; i++) {
        unsigned k = 0;
        while (k < unique && memcmp(mesh[first[k]].pos, mesh[i].pos, sizeof mesh[i].pos) != 0)
            k++;
        if (k == unique)
            first[unique++] = i;
        slot[i] = k;
    }
    for (u32 n = 0; n < instances; n++) {
        unsigned base = o->next;
        for (unsigned k = 0; k < unique; k++) {
            const f32 *p = mesh[first[k]].pos;
            double local[3] = { p[0] * (double)in[n].size, p[1] * (double)in[n].size, p[2] * (double)in[n].size };
            double w[3];
            quat_rotate(in[n].quat, local, w);
            obj_vertex(o, in[n].pos[0] + w[0], in[n].pos[1] + w[1], in[n].pos[2] + w[2]);
        }
        for (unsigned i = 0; i < count; i += 3)
            obj_face(o, base + slot[i], base + slot[i + 1], base + slot[i + 2]);
    }
}

/* Main-view corners share one index across v/vt/vn. The caster export above
   deliberately keeps its original position-only records and face format. */
static void obj_surface_vertex(obj_t *o, const double p[3], const f32 uv[2], const double n[3]) {
    obj_vertex(o, p[0], p[1], p[2]);
    obj_reserve(o, 160);
    o->n += (size_t)snprintf(o->buf + o->n, 160, "vt %.9g %.9g\nvn %.9g %.9g %.9g\n",
                            (double)uv[0], (double)uv[1], n[0], n[1], n[2]);
}

static void obj_surface_face(obj_t *o, unsigned a, unsigned b, unsigned c) {
    obj_reserve(o, 112);
    o->buf[o->n++] = 'f';
    const unsigned indices[3] = { a, b, c };
    for (unsigned k = 0; k < 3; k++) {
        /* Reuse the writer's decimal conversion, replacing its leading space
           with '/' for the second and third index of each corner. */
        for (unsigned j = 0; j < 3; j++) {
            size_t start = o->n;
            obj_uint(o, indices[k]);
            if (j)
                o->buf[start] = '/';
        }
    }
    o->buf[o->n++] = '\n';
}

static void obj_material(obj_t *o, const char *name) {
    obj_reserve(o, 64);
    o->n += (size_t)snprintf(o->buf + o->n, 64, "usemtl %s\n", name);
}

/* Deduplicate whole corners so petal creases, seams and smooth normals survive
   the import. Each call is just one material's part of the triangle list. */
static void obj_surface_instances(obj_t *o, const tree_element_vertex_t *mesh, unsigned count,
                                  const tree_instance_t *in, u32 instances) {
    /* The bud body has the most corners of any one material part. */
    unsigned slot[TREE_BUD_OVOID_VERTICES], first[TREE_BUD_OVOID_VERTICES], unique = 0;
    ASSERT(count <= TREE_BUD_OVOID_VERTICES);
    for (unsigned i = 0; i < count; i++) {
        unsigned k = 0;
        while (k < unique && memcmp(&mesh[first[k]], &mesh[i], sizeof mesh[i]) != 0)
            k++;
        if (k == unique)
            first[unique++] = i;
        slot[i] = k;
    }
    for (u32 i = 0; i < instances; i++) {
        unsigned base = o->next;
        for (unsigned k = 0; k < unique; k++) {
            const tree_element_vertex_t *v = &mesh[first[k]];
            double p[3], normal[3], local[3], n[3];
            for (unsigned j = 0; j < 3; j++) {
                local[j] = v->pos[j] * (double)in[i].size;
                n[j] = v->normal[j];
            }
            quat_rotate(in[i].quat, local, p);
            quat_rotate(in[i].quat, n, normal);
            for (unsigned j = 0; j < 3; j++)
                p[j] += in[i].pos[j];
            obj_surface_vertex(o, p, v->uv, normal);
        }
        for (unsigned k = 0; k < count; k += 3)
            obj_surface_face(o, base + slot[k], base + slot[k + 1], base + slot[k + 2]);
    }
}

/* The corner of a quad mesh (a triangle list) at uv, interpolated. */
static void element_at_uv(const tree_element_vertex_t *quads, unsigned count, double u, double v,
                          tree_element_vertex_t *out) {
    for (unsigned t = 0; t < count; t += 3) {
        const tree_element_vertex_t *a = &quads[t], *b = a + 1, *c = a + 2;
        double d = (b->uv[0] - a->uv[0]) * (double)(c->uv[1] - a->uv[1]) -
                   (c->uv[0] - a->uv[0]) * (double)(b->uv[1] - a->uv[1]);
        double wb = ((u - a->uv[0]) * (c->uv[1] - a->uv[1]) - (c->uv[0] - a->uv[0]) * (v - a->uv[1])) / d;
        double wc = ((b->uv[0] - a->uv[0]) * (v - a->uv[1]) - (u - a->uv[0]) * (b->uv[1] - a->uv[1])) / d;
        if (wb < -1e-6 || wc < -1e-6 || wb + wc > 1 + 1e-6)
            continue;
        for (unsigned j = 0; j < 3; j++) {
            out->pos[j] = (f32)((1 - wb - wc) * a->pos[j] + wb * b->pos[j] + wc * c->pos[j]);
            out->normal[j] = (f32)((1 - wb - wc) * a->normal[j] + wb * b->normal[j] + wc * c->normal[j]);
        }
        out->uv[0] = (f32)u;
        out->uv[1] = (f32)v;
        return;
    }
}

/* A petal or a leaf blade as the page draws it: its quads cut to the
   outline, in CUT_SLICES strips from base to tip of `columns` corners each
   (3 keeps a leaf's fold). A petal's notch, 1.5% of its area, is left out.
   Returns the vertex count, at most 6 * CUT_SLICES * (columns - 1). */
#define CUT_SLICES 5
static unsigned cut_to_outline(const tree_element_vertex_t *quads, unsigned count, unsigned columns, int petal,
                               tree_element_vertex_t *out) {
    tree_element_vertex_t row[CUT_SLICES + 1][3];
    for (unsigned k = 0; k <= CUT_SLICES; k++) {
        f32 v = (f32)k / CUT_SLICES, inner, outer;
        if (petal)
            tree_petal_outline(v, &inner, &outer);
        else
            outer = tree_leaf_half_width(v);
        /* Tessellate the closure: the open outline guards return -1 at
           the endpoints, whose limiting width is zero. */
        outer = fmaxf(outer, 0.0f);
        for (unsigned j = 0; j < columns; j++)
            element_at_uv(quads, count, 0.5 + ((double)j / (columns - 1) - 0.5) * outer, v, &row[k][j]);
    }
    unsigned n = 0;
    for (unsigned k = 0; k < CUT_SLICES; k++) {
        for (unsigned j = 0; j + 1 < columns; j++) {
            const tree_element_vertex_t *q[4] = { &row[k][j], &row[k][j + 1], &row[k + 1][j + 1], &row[k + 1][j] };
            for (unsigned t = 0; t < 2; t++) {
                const tree_element_vertex_t *a = q[0], *b = q[1 + t], *c = q[2 + t];
                if (memcmp(a->pos, b->pos, sizeof a->pos) == 0 || memcmp(b->pos, c->pos, sizeof b->pos) == 0 ||
                    memcmp(a->pos, c->pos, sizeof a->pos) == 0)
                    continue; /* the strip closes to a point at the base and the tip */
                double e1[3], e2[3], facing = 0;
                for (unsigned i = 0; i < 3; i++) {
                    e1[i] = b->pos[i] - a->pos[i];
                    e2[i] = c->pos[i] - a->pos[i];
                }
                facing += (e1[1] * e2[2] - e1[2] * e2[1]) * a->normal[0];
                facing += (e1[2] * e2[0] - e1[0] * e2[2]) * a->normal[1];
                facing += (e1[0] * e2[1] - e1[1] * e2[0]) * a->normal[2];
                out[n++] = *a;
                out[n++] = facing >= 0 ? *b : *c;
                out[n++] = facing >= 0 ? *c : *b;
            }
        }
    }
    return n;
}

static int obj_close(obj_t *o, const char *path) {
    obj_flush(o);
    bool failed = ferror(o->f) != 0;
    if (fclose(o->f) != 0) failed = true;
    if (failed) fprintf(stderr, "%s: failed to write OBJ\n", path);
    return failed;
}

/* Both meshes borrow the same arena. The caller frees its backing storage. */
static void *reference_tree(tree_t *tree, tree_wood_mesh_t *wood) {
    size_t bytes = TREE_ARENA_BYTES + (16u << 20);
    void *backing = malloc(bytes);
    if (!backing) {
        fprintf(stderr, "out of memory\n");
        return NULL;
    }
    arena_t arena;
    arena_init(&arena, backing, bytes);
    tree_build(tree, &arena);
    tree_wood_mesh_build(tree, wood, &arena);
    return backing;
}

/* Rest-pose beauty geometry only, no scene boxes or stamen cone. */
static int export_tree_obj(const char *path) {
    static obj_t o;
    tree_t tree;
    tree_wood_mesh_t wood;
    void *backing = reference_tree(&tree, &wood);
    if (!backing) return 1;
    tree_element_vertex_t flower[TREE_FLOWER_VERTICES], leaf[TREE_LEAF_VERTICES], bud[TREE_BUD_VERTICES];
    tree_flower_mesh(flower);
    tree_leaf_mesh(leaf);
    tree_bud_mesh(bud);
    o.f = fopen(path, "w");
    if (!o.f) {
        perror(path);
        free(backing);
        return 1;
    }
    o.next = 1;
    obj_material(&o, "wood");
    unsigned base = o.next;
    for (u32 i = 0; i < wood.vertex_count; i++) {
        const tree_wood_vertex_t *v = &wood.vertices[i];
        double p[3] = { v->pos[0], v->pos[1], v->pos[2] };
        double n[3] = { v->normal[0], v->normal[1], v->normal[2] };
        obj_surface_vertex(&o, p, v->uv, n);
    }
    for (u32 i = 0; i < wood.index_count; i += 3)
        obj_surface_face(&o, base + wood.indices[i], base + wood.indices[i + 1], base + wood.indices[i + 2]);
    tree_element_vertex_t cut[6 * CUT_SLICES * 2];
    obj_material(&o, "petal");
    for (unsigned p = 0; p < 5; p++) {
        unsigned n = cut_to_outline(flower + p * (TREE_FLOWER_PETAL_VERTICES / 5), TREE_FLOWER_PETAL_VERTICES / 5,
                                    2, 1, cut);
        obj_surface_instances(&o, cut, n, tree.blossoms, tree.blossom_count);
    }
    obj_material(&o, "stalk");
    obj_surface_instances(&o, leaf + TREE_LEAF_BLADE_VERTICES, TREE_LEAF_VERTICES - TREE_LEAF_BLADE_VERTICES,
                          tree.leaves, tree.leaf_count);
    obj_surface_instances(&o, flower + TREE_FLOWER_PETAL_VERTICES + TREE_FLOWER_STAMEN_VERTICES,
                          TREE_FLOWER_STALK_VERTICES, tree.blossoms, tree.blossom_count);
    obj_surface_instances(&o, bud + TREE_BUD_OVOID_VERTICES, TREE_BUD_VERTICES - TREE_BUD_OVOID_VERTICES, tree.buds,
                          tree.bud_count);
    obj_material(&o, "bud");
    obj_surface_instances(&o, bud, TREE_BUD_OVOID_VERTICES, tree.buds, tree.bud_count);
    obj_material(&o, "leaf");
    obj_surface_instances(&o, cut, cut_to_outline(leaf, TREE_LEAF_BLADE_VERTICES, 3, 0, cut), tree.leaves,
                          tree.leaf_count);
    free(backing);
    return obj_close(&o, path);
}

/* What the shadow pass draws, in the rest pose: the casting boxes, the wood,
   every flower (its shadow mesh), every leaf and every bud. */
static int export_obj(const char *path) {
    static scene_box_t boxes[TEST_SCENE_MAX_BOXES];
    static obj_t o;
    static const unsigned faces[6][4] = {
        { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 },
        { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 },
    };
    tree_t tree;
    tree_wood_mesh_t wood;
    void *backing = reference_tree(&tree, &wood);
    if (!backing) return 1;
    tree_element_vertex_t flower[TREE_FLOWER_SHADOW_VERTICES], leaf[TREE_LEAF_SHADOW_VERTICES],
        bud[TREE_BUD_SHADOW_VERTICES];
    tree_flower_shadow_mesh(flower);
    tree_leaf_shadow_mesh(leaf);
    tree_bud_shadow_mesh(bud);

    u32 count = test_scene_build(boxes, TEST_SCENE_MAX_BOXES);
    o.f = fopen(path, "w");
    if (!o.f) {
        perror(path);
        free(backing);
        return 1;
    }
    o.next = 1;
    fprintf(o.f, "# Casters of the ground shadow, rest pose; metres, Y up. Boxes and wood\n"
                 "# are outward CCW; flowers, leaves and buds are two-sided.\n");
    for (u32 i = 0; i < count; i++) {
        const scene_box_t *b = &boxes[i];
        unsigned base = o.next;
        for (unsigned v = 0; v < 8; v++) {
            double c[3] = { (v & 1 ? 0.5 : -0.5) * b->size[0], (v & 2 ? 0.5 : -0.5) * b->size[1],
                            (v & 4 ? 0.5 : -0.5) * b->size[2] };
            obj_vertex(&o, b->centre[0] + c[0], b->centre[1] + c[1], b->centre[2] + c[2]);
        }
        for (int f = 0; f < 6; f++) {
            obj_face(&o, base + faces[f][0], base + faces[f][1], base + faces[f][2]);
            obj_face(&o, base + faces[f][0], base + faces[f][2], base + faces[f][3]);
        }
    }
    unsigned base = o.next;
    for (u32 i = 0; i < wood.vertex_count; i++)
        obj_vertex(&o, wood.vertices[i].pos[0], wood.vertices[i].pos[1], wood.vertices[i].pos[2]);
    for (u32 i = 0; i < wood.index_count; i += 3)
        obj_face(&o, base + wood.indices[i], base + wood.indices[i + 1], base + wood.indices[i + 2]);
    obj_instances(&o, flower, TREE_FLOWER_SHADOW_VERTICES, tree.blossoms, tree.blossom_count);
    obj_instances(&o, leaf, TREE_LEAF_SHADOW_VERTICES, tree.leaves, tree.leaf_count);
    obj_instances(&o, bud, TREE_BUD_SHADOW_VERTICES, tree.buds, tree.bud_count);
    free(backing);
    return obj_close(&o, path);
}

/* THE TREE ALONE ON A RECEIVER. The tree's shadow-pass geometry in the rest
   pose (as obj exports it), cast onto the receiver's plane along every
   quadrature ray: a pixel centre is blocked by a ray when it lies in a
   triangle's projection at a point that was more than the receiver's floor
   above the plane (the height interpolates exactly: the projection is
   affine), as the page draws it (graphics/shadow.c). The seat: the plane
   y = GARDEN_SEAT_Y, floor SEAT_FLOOR_M. The ground: y = 0, floor
   GARDEN_TRUNK_FOOT_Y_M. Pixel centres as pinhole's, in the square of `side`
   round (cx, cz). */
#define SEAT_FLOOR_M 0.005

typedef struct { double x[3], z[3], s[3]; } cast_tri_t;

typedef struct {
    cast_tri_t *tris;
    size_t      count, cap;
    double      kx0, kx1, kz0, kz1;   /* the rays' offsets per metre of height */
    double      x0, x1, z0, z1;       /* the square */
    double      plane_y, floor_m;     /* the receiver */
} cast_set_t;

/* Keeps a triangle that some ray can cast into the square. */
static void cast_keep(cast_set_t *set, const double p[3][3]) {
    cast_tri_t t;
    double gx0 = INFINITY, gx1 = -INFINITY, gz0 = INFINITY, gz1 = -INFINITY, top = -INFINITY;
    for (int i = 0; i < 3; i++) {
        t.x[i] = p[i][0];
        t.z[i] = p[i][2];
        t.s[i] = p[i][1] - set->plane_y;
        top = fmax(top, t.s[i]);
        gx0 = fmin(gx0, fmin(t.x[i] - set->kx0 * t.s[i], t.x[i] - set->kx1 * t.s[i]));
        gx1 = fmax(gx1, fmax(t.x[i] - set->kx0 * t.s[i], t.x[i] - set->kx1 * t.s[i]));
        gz0 = fmin(gz0, fmin(t.z[i] - set->kz0 * t.s[i], t.z[i] - set->kz1 * t.s[i]));
        gz1 = fmax(gz1, fmax(t.z[i] - set->kz0 * t.s[i], t.z[i] - set->kz1 * t.s[i]));
    }
    if (top < set->floor_m || gx1 < set->x0 || gx0 > set->x1 || gz1 < set->z0 || gz0 > set->z1)
        return;
    if (set->count == set->cap) {
        set->cap  = set->cap ? 2 * set->cap : 4096;
        set->tris = realloc(set->tris, set->cap * sizeof *set->tris);
        if (!set->tris) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
    }
    set->tris[set->count++] = t;
}

static void cast_instances(cast_set_t *set, const tree_element_vertex_t *mesh, unsigned count,
                           const tree_instance_t *in, u32 instances) {
    for (u32 n = 0; n < instances; n++) {
        for (unsigned t = 0; t < count; t += 3) {
            double p[3][3];
            for (unsigned c = 0; c < 3; c++) {
                const f32 *v = mesh[t + c].pos;
                double local[3] = { v[0] * (double)in[n].size, v[1] * (double)in[n].size, v[2] * (double)in[n].size };
                quat_rotate(in[n].quat, local, p[c]);
                for (int j = 0; j < 3; j++)
                    p[c][j] += in[n].pos[j];
            }
            cast_keep(set, p);
        }
    }
}

static int tree_alone(eclipse_state_t state, int size, double cx, double cz, double side,
                      double plane_y, double floor_m, const char *path) {
    static ray_t rays[128 * 128];
    static unsigned char row[1024 * 2];
    double total;
    int count = disc_rays(&state, rays, &total);
    cast_set_t set = { .kx0 = INFINITY, .kx1 = -INFINITY, .kz0 = INFINITY, .kz1 = -INFINITY,
                       .x0 = cx - side / 2, .x1 = cx + side / 2, .z0 = cz - side / 2, .z1 = cz + side / 2,
                       .plane_y = plane_y, .floor_m = floor_m };
    for (int r = 0; r < count; r++) {
        set.kx0 = fmin(set.kx0, rays[r].dx); set.kx1 = fmax(set.kx1, rays[r].dx);
        set.kz0 = fmin(set.kz0, rays[r].dz); set.kz1 = fmax(set.kz1, rays[r].dz);
    }

    tree_t tree;
    tree_wood_mesh_t wood;
    void *backing = reference_tree(&tree, &wood);
    if (!backing) return 1;
    double *lit = calloc((size_t)size * size, sizeof *lit);
    unsigned char *blocked = malloc((size_t)size * size);
    if (!lit || !blocked) {
        fprintf(stderr, "out of memory\n");
        free(backing);
        free(lit);
        free(blocked);
        return 1;
    }
    tree_element_vertex_t flower[TREE_FLOWER_SHADOW_VERTICES], leaf[TREE_LEAF_SHADOW_VERTICES],
        bud[TREE_BUD_SHADOW_VERTICES];
    tree_flower_shadow_mesh(flower);
    tree_leaf_shadow_mesh(leaf);
    tree_bud_shadow_mesh(bud);
    for (u32 i = 0; i < wood.index_count; i += 3) {
        double p[3][3];
        for (int c = 0; c < 3; c++)
            for (int j = 0; j < 3; j++)
                p[c][j] = wood.vertices[wood.indices[i + c]].pos[j];
        cast_keep(&set, p);
    }
    cast_instances(&set, flower, TREE_FLOWER_SHADOW_VERTICES, tree.blossoms, tree.blossom_count);
    cast_instances(&set, leaf, TREE_LEAF_SHADOW_VERTICES, tree.leaves, tree.leaf_count);
    cast_instances(&set, bud, TREE_BUD_SHADOW_VERTICES, tree.buds, tree.bud_count);
    free(backing);

    double px = side / size;
    for (int r = 0; r < count; r++) {
        memset(blocked, 0, (size_t)size * size);
        for (size_t n = 0; n < set.count; n++) {
            const cast_tri_t *t = &set.tris[n];
            double gx[3], gz[3];
            for (int i = 0; i < 3; i++) {
                gx[i] = t->x[i] - rays[r].dx * t->s[i];
                gz[i] = t->z[i] - rays[r].dz * t->s[i];
            }
            double area = (gx[1] - gx[0]) * (gz[2] - gz[0]) - (gx[2] - gx[0]) * (gz[1] - gz[0]);
            if (area == 0)
                continue;
            /* Pixel (i, j) has its centre at x0 + (i + 0.5) px. */
            int i0 = (int)fmax(0, ceil((fmin(gx[0], fmin(gx[1], gx[2])) - set.x0) / px - 0.5));
            int i1 = (int)fmin(size - 1, floor((fmax(gx[0], fmax(gx[1], gx[2])) - set.x0) / px - 0.5));
            int j0 = (int)fmax(0, ceil((fmin(gz[0], fmin(gz[1], gz[2])) - set.z0) / px - 0.5));
            int j1 = (int)fmin(size - 1, floor((fmax(gz[0], fmax(gz[1], gz[2])) - set.z0) / px - 0.5));
            for (int j = j0; j <= j1; j++) {
                double z = set.z0 + (j + 0.5) * px;
                for (int i = i0; i <= i1; i++) {
                    double x = set.x0 + (i + 0.5) * px;
                    /* Barycentric weights of the projected triangle. */
                    double w1 = ((x - gx[0]) * (gz[2] - gz[0]) - (gx[2] - gx[0]) * (z - gz[0])) / area;
                    double w2 = ((gx[1] - gx[0]) * (z - gz[0]) - (x - gx[0]) * (gz[1] - gz[0])) / area;
                    double w0 = 1 - w1 - w2;
                    if (w0 >= 0 && w1 >= 0 && w2 >= 0 && w0 * t->s[0] + w1 * t->s[1] + w2 * t->s[2] >= set.floor_m)
                        blocked[(size_t)j * size + i] = 1;
                }
            }
        }
        for (size_t k = 0; k < (size_t)size * size; k++)
            if (!blocked[k])
                lit[k] += rays[r].weight;
    }

    FILE *out = pgm_open(path, size);
    if (!out)
        return 1;
    double sum = 0;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            double value = count > 0 ? lit[(size_t)j * size + i] / total : 0;
            sum += value;
            unsigned sample = (unsigned)(value * 65535 + 0.5);
            row[2 * i] = (unsigned char)(sample >> 8);
            row[2 * i + 1] = (unsigned char)(sample & 255);
        }
        if (fwrite(row, 2, (size_t)size, out) != (size_t)size) {
            fprintf(stderr, "%s: failed to write PGM samples\n", path);
            fclose(out);
            return 1;
        }
    }
    free(set.tris);
    free(lit);
    free(blocked);
    if (fclose(out) != 0) {
        perror(path);
        return 1;
    }
    fprintf(stderr, "rays=%d triangles=%zu mean=%.9f\n", count, set.count, sum / ((double)size * size));
    return 0;
}

/* Everything the Blender reference needs, from the project's own functions. */
static int params(eclipse_state_t s) {
    test_card_t card;
    test_scene_card(&card);
    double cx, cz;
    shadow_centre(&s, &card, &cx, &cz);
    fvec3 f = s.sun_dir, right = s.sun_right, up = s.sun_up;
    printf("{\"sun_dir\":[%.9g,%.9g,%.9g], \"right\":[%.9g,%.9g,%.9g], \"up\":[%.9g,%.9g,%.9g], "
           "\"tan_radius\":%.9g, \"moon_ratio\":%.9g, \"moon_x\":%.9g, \"moon_y\":%.9g, "
           "\"limb_u\":%.9g, \"limb_v\":%.9g, \"visible_flux\":%.9g, \"obscuration\":%.9g, "
           "\"direct_flux\":%.9g, \"cx\":%.9g, \"cz\":%.9g}\n",
           f.x, f.y, f.z, right.x, right.y, right.z, up.x, up.y, up.z, ECLIPSE_SUN_TAN_RADIUS,
           s.moon_ratio, s.moon_x, s.moon_y, ECLIPSE_LIMB_U, ECLIPSE_LIMB_V, s.visible_flux_rgb[1],
           s.obscuration, s.direct_flux_rgb[1], cx, cz);
    return 0;
}

int main(int argc, char **argv) {
    f32 path = eclipse_reference_path();
    if (argc > 3 && strcmp(argv[argc - 2], "--path") == 0) {
        char  *end;
        double value = strtod(argv[argc - 1], &end);
        if (end == argv[argc - 1] || *end || !isfinite(value) || value < 0 || value > 1)
            goto usage;
        path  = (f32)value;
        argc -= 2;
    }
    eclipse_place_t place = eclipse_place_from_path(path);
    if (argc == 3 && strcmp(argv[1], "tree-obj") == 0)
        return export_tree_obj(argv[2]);
    if (argc == 3 && strcmp(argv[1], "obj") == 0)
        return export_obj(argv[2]);
    if (argc == 8 && (strcmp(argv[1], "seat") == 0 || strcmp(argv[1], "ground") == 0)) {
        double v[5];
        for (int i = 0; i < 5; i++) {
            char *end;
            errno = 0;
            v[i] = strtod(argv[2 + i], &end);
            if (errno || end == argv[2 + i] || *end || !isfinite(v[i]))
                goto usage;
        }
        if (v[1] < 1 || v[1] > 1024 || v[1] != floor(v[1]) || v[4] <= 0)
            goto usage;
        bool ground = strcmp(argv[1], "ground") == 0;
        return tree_alone(eclipse_state_from_slider_at_place((f32)v[0], &place), (int)v[1], v[2],
                          v[3], v[4], ground ? 0.0 : GARDEN_SEAT_Y,
                          ground ? GARDEN_TRUNK_FOOT_Y_M : SEAT_FLOOR_M, argv[7]);
    }
    if ((argc == 5 && strcmp(argv[1], "pinhole") == 0) ||
        (argc == 3 && strcmp(argv[1], "params") == 0)) {
        char *end;
        errno = 0;
        double slider = strtod(argv[2], &end);
        if (errno || end == argv[2] || *end || !isfinite(slider) || fabs(slider) > 3.402823466e38)
            goto usage;
        if (argc == 3)
            return params(eclipse_state_from_slider_at_place((f32)slider, &place));
        errno = 0;
        long size = strtol(argv[3], &end, 10);
        if (errno || end == argv[3] || *end || size < 1 || size > 1024)
            goto usage;
        return pinhole(eclipse_state_from_slider_at_place((f32)slider, &place), (int)size, argv[4]);
    }
usage:
    fprintf(stderr,
            "usage: %s pinhole <slider> <size_px:1..1024> <out.pgm>\n"
            "       %s seat|ground <slider> <size_px:1..1024> <cx> <cz> <side_m> <out.pgm>\n"
            "       %s obj <out.obj>\n"
            "       %s tree-obj <out.obj>\n"
            "       %s params <slider>\n       Append --path <0..1> to choose the central-line "
            "place.\n",
            argv[0], argv[0], argv[0], argv[0], argv[0]);
    return 1;
}
