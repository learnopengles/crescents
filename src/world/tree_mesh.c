#include "world/tree_mesh.h"
#include "world/garden.h"
#include "core/assert.h"
#include "core/math.h"

#include <math.h>

STATIC_ASSERT(sizeof(tree_wood_vertex_t) == 56, "tree_wood_vertex_t is the GPU vertex layout");
STATIC_ASSERT(sizeof(tree_element_vertex_t) == 32, "tree_element_vertex_t is the GPU vertex layout");

#define DEG              (PI_F32 / 180.0f)
#define BARK_TILE_M      1.6f /* circumference of one bark tile at a branch's base */

/* Enough sides on the trunk and the limbs to round off their lobes. */
static const u32 SIDES[TREE_MAX_LEVELS] = { 160, 24, 8, 6, 4 }; /* the trunk: its foot's narrow ridges */
#define MAX_BRANCH_NODES 256
#define MAX_SIDES        160
#define FLUTE_TWIST      0.5f /* radians the lobes turn per metre along a branch */

static fvec3 node_pos(const tree_t *t, u32 i) {
    return (fvec3){ t->nodes[i].pos[0], t->nodes[i].pos[1], t->nodes[i].pos[2] };
}

/* v reflected in the plane through the origin with normal n (|n|^2 = nn). */
static fvec3 reflect(fvec3 v, fvec3 n, f32 nn) {
    return fvec3_sub(v, fvec3_scale(n, 2.0f * fvec3_dot(n, v) / nn));
}

static fvec3 npos(const tree_node_t *n) {
    return (fvec3){ n->pos[0], n->pos[1], n->pos[2] };
}

/* The ring direction at node k of `count`: the mean of the segments meeting
   there, so each ring bisects its bend. */
static fvec3 ring_tangent(const tree_node_t *nodes, u32 count, u32 k) {
    fvec3 d = { 0.0f, 0.0f, 0.0f };
    if (k > 0)
        d = fvec3_add(d, fvec3_normalize(fvec3_sub(npos(&nodes[k]), npos(&nodes[k - 1]))));
    if (k + 1 < count)
        d = fvec3_add(d, fvec3_normalize(fvec3_sub(npos(&nodes[k + 1]), npos(&nodes[k]))));
    return fvec3_normalize(d);
}

static void put_vertex(tree_wood_vertex_t *v, fvec3 p, fvec3 n, f32 uvx, f32 uvy, u32 b, f32 u,
                       const tree_node_t *node) {
    *v = (tree_wood_vertex_t){ .pos = { p.x, p.y, p.z }, .normal = { n.x, n.y, n.z }, .uv = { uvx, uvy },
                               .branch = (f32)b, .u = u, .sky = node->sky, .radius = node->radius,
                               .side = node->side, .soil = TREE_NO_SOIL };
}


/* The trunk's foot (tree_mesh.h): its radius at world azimuth theta and
   height y, for the trunk's own radius base there and base0 at y = 0, and
   the derivative by theta. Parameter set c of the foot's design. */
#define FOOT_WEB     0.30f /* the flare all round at the ground, in trunk radii */
#define FOOT_CREST_P 2.4f  /* a crest leaves the trunk slowly and runs out near the ground */
#define FOOT_W0      2.4f  /* a ridge's half-width where it joins the trunk, in root radii */
#define FOOT_W1      1.6f  /* and at its end: a root ends as a broad back sinking into the soil */
#define FOOT_REACH   1.0f  /* the crest's radius at y = 0, in root lengths */
#define FOOT_TURN    0.22f /* how far a root wanders to one side, radians */
#define FOOT_FINE_M  0.75f /* rings below this are 2.5 cm apart */
static f32 foot_radius(f32 theta, f32 y, f32 base, f32 base0, f32 *d_theta) {
    f32 s = f32_clamp((TREE_FOOT_H_M - y) / TREE_FOOT_H_M, 0.0f, 1.0f);
    f32 web = base * (1.0f + FOOT_WEB * s * s), r = web;
    *d_theta = 0.0f;
    for (u32 i = 0; i < GARDEN_ROOT_COUNT; i++) {
        const garden_root_t *root = &GARDEN_ROOTS[i];
        f32 h = TREE_FOOT_H_M * (0.75f + 0.25f * root->radius / 0.055f); /* a thicker root leaves higher */
        f32 si = f32_clamp((h - y) / h, 0.0f, 1.0f);
        f32 crest = base + (FOOT_REACH * root->length - base0) * powf(si, FOOT_CREST_P);
        if (crest <= web)
            continue;
        f32 sigma = root->radius * (FOOT_W0 + (FOOT_W1 - FOOT_W0) * si) / crest;
        f32 d = theta - root->azimuth - FOOT_TURN * sinf(7.0f * root->azimuth + 1.0f) * si * si;
        d -= 2.0f * PI_F32 * floorf(d / (2.0f * PI_F32) + 0.5f);
        f32 lobe = expf(-(d / sigma) * (d / sigma));
        r += (crest - web) * lobe;
        *d_theta += (crest - web) * lobe * (-2.0f * d / (sigma * sigma));
    }
    return r;
}

/* The fluting's relative amplitude at arc fraction u along a branch of
   `level`, at height y: on the trunk from TREE_FLUTE_MAX at the base to 6% at
   the top, fading out down its foot below TREE_FOOT_H_M; on a limb from 6% at
   its base to 3% at mid-length and 0 from 0.7 of its length. */
static f32 flute_amplitude(u32 level, f32 u, f32 y) {
    if (level == 0) {
        f32 f = f32_clamp(y / TREE_FOOT_H_M, 0.0f, 1.0f);
        return (TREE_FLUTE_MAX - 0.04f * u) * f * f;
    }
    if (level == 1)
        return u < 0.5f ? 0.06f - 0.06f * u : 0.03f * fmaxf(1.0f - (u - 0.5f) / 0.2f, 0.0f);
    return 0.0f;
}

/* One lobe per period of x, in [-1, 1]: broad rounded tops, narrow creased
   grooves. *slope: its derivative. */
static f32 lobe(f32 x, f32 *slope) {
    f32 m = 0.5f + 0.5f * cosf(x), r = sqrtf(m);
    *slope = -0.5f * sinf(x) / fmaxf(r, 1e-4f);
    return 2.0f * r - 1.0f;
}

typedef struct {
    const tree_node_t *nodes;
    const f32         *arc; /* arc length at each node */
    f32                total;
    u32                level, lobes;
    f32                phase, collar_length;
} flute_t;

/* The surface's distance from the axis at node k, angle a round the ring;
   *d_da: its derivative in a. */
static f32 ring_radius(const flute_t *f, u32 k, f32 a, f32 *d_da) {
    f32 amp = flute_amplitude(f->level, f->total > 0.0f ? f->arc[k] / f->total : 0.0f, f->nodes[k].pos[1]);
    f32 slope, r = f->nodes[k].radius;
    f32 l = lobe((f32)f->lobes * (a - f->phase - FLUTE_TWIST * f->arc[k]), &slope);
    f32 x = f->collar_length > 0.0f ? fminf(f->arc[k] / f->collar_length, 1.0f) : 1.0f;
    f32 collar = 1.0f + TREE_COLLAR_SWELL * (1.0f - x) * (1.0f - x) * (1.0f + 2.0f * x);
    *d_da = r * collar * amp * (f32)f->lobes * slope;
    return r * collar * (1.0f + amp * l);
}

/* How far the trunk's rings at height y are turned to lie level: fully on
   its foot, none from FOOT_FINE_M up (above, a ring is square to the
   leaning trunk). */
static f32 foot_level(f32 y) {
    f32 x = f32_clamp((FOOT_FINE_M - y) / (FOOT_FINE_M - TREE_FOOT_H_M), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

static fvec3 level_ring(fvec3 d, f32 y) {
    return fvec3_normalize(fvec3_sub(d, fvec3_scale((fvec3){ 0.0f, 1.0f, 0.0f }, d.y * foot_level(y))));
}

/* The trunk's skin at ring k, angle a round it, towards dir (side: d dir /
   da): its fluted ring, and below TREE_FOOT_H_M its foot, with the
   fluting's share on top; and the derivative by a. */
static f32 trunk_skin(const flute_t *f, u32 k, f32 a, fvec3 dir, fvec3 side, f32 *d_da) {
    f32 d_ring, r_ring = ring_radius(f, k, a, &d_ring);
    f32 y = f->nodes[k].pos[1], base = f->nodes[k].radius;
    if (y >= TREE_FOOT_H_M) {
        *d_da = d_ring;
        return r_ring;
    }
    f32 d_theta, foot = foot_radius(atan2f(dir.z, dir.x), y, base, f->nodes[0].radius, &d_theta);
    f32 dtheta_da = (dir.x * side.z - dir.z * side.x) / fmaxf(dir.x * dir.x + dir.z * dir.z, 1e-6f);
    *d_da = d_theta * dtheta_da * r_ring / base + foot * d_ring / base;
    return foot * r_ring / base;
}

/* Radius of the parent's wood at the junction, not its nearest node. */
static f32 parent_radius(const tree_t *tree, const tree_branch_t *br) {
    const tree_branch_t *parent = &tree->branches[br->parent];
    f32 left = br->attach_u * parent->length;
    for (u32 k = 1; k < parent->node_count; k++) {
        const tree_node_t *a = &tree->nodes[parent->first_node + k - 1], *b = a + 1;
        f32 seg = fvec3_length(fvec3_sub(node_pos(tree, parent->first_node + k),
                                   node_pos(tree, parent->first_node + k - 1)));
        if (left <= seg || k + 1 == parent->node_count)
            return a->radius + (b->radius - a->radius) * f32_clamp(left / seg, 0.0f, 1.0f);
        left -= seg;
    }
    ASSERT(0);
    return 0.0f;
}

/* Approximate signed distance and normal of the wood's mean cross-section.
   These axes include the terminal section tucked into a daughter. */
static f32 wood_distance(const tree_t *tree, const fvec3 *axis, const f32 *radii,
                          u32 b, fvec3 p, fvec3 *normal, f32 *radius) {
    const tree_branch_t *br = &tree->branches[b];
    f32 best = 1e30f, taper = 0.0f;
    fvec3 radial = { 0 }, tangent = { 0 };
    for (u32 k = 1; k < br->node_count; k++) {
        u32 i = br->first_node + k - 1;
        fvec3 d = fvec3_sub(axis[i + 1], axis[i]), v = fvec3_sub(p, axis[i]);
        f32 dd = fvec3_dot(d, d), f = f32_clamp(fvec3_dot(v, d) / dd, 0.0f, 1.0f);
        v = fvec3_sub(v, fvec3_scale(d, f));
        f32 dist2 = fvec3_dot(v, v);
        if (dist2 < best) {
            best = dist2;
            radial = v;
            tangent = fvec3_scale(d, 1.0f / sqrtf(dd));
            *radius = radii[i] + (radii[i + 1] - radii[i]) * f;
            taper = (radii[i + 1] - radii[i]) / sqrtf(dd);
        }
    }
    f32 distance = sqrtf(best);
    *normal = distance > 1e-6f
        ? fvec3_normalize(fvec3_sub(fvec3_scale(radial, 1.0f / distance), fvec3_scale(tangent, taper)))
        : tangent;
    return distance - *radius;
}

/* Both intersecting skins use the same smooth-min distance gradient. This
   fairs their normals into one dividing stem without an inflated collar. */
static fvec3 join_normal(const tree_t *tree, const fvec3 *axis, const f32 *radii,
                          u32 other, fvec3 p, fvec3 n, f32 own_distance, fvec3 own_normal, f32 own_radius) {
    fvec3 normal;
    f32 radius = 0.0f;
    f32 distance = wood_distance(tree, axis, radii, other, p, &normal, &radius);
    f32 width = 1.2f * fminf(own_radius, radius);
    f32 difference = distance - own_distance;
    if (width <= 0.0f || fabsf(difference) >= width || fvec3_dot(own_normal, normal) <= 0.0f)
        return n;
    f32 weight = 0.5f + 0.5f * difference / width;
    fvec3 common = fvec3_normalize(fvec3_add(fvec3_scale(own_normal, weight), fvec3_scale(normal, 1.0f - weight)));
    f32 x = 1.0f - fabsf(difference) / width;
    f32 w = x * x * (3.0f - 2.0f * x);
    return fvec3_normalize(fvec3_add(fvec3_scale(n, 1.0f - w), fvec3_scale(common, w)));
}

void tree_wood_mesh_build(const tree_t *tree, tree_wood_mesh_t *out, arena_t *arena) {
    /* The trunk's rings: one per node, and on its foot one between. */
    const tree_branch_t *trunk = &tree->branches[0];
    u32 fine_count = trunk->node_count;
    for (u32 k = 0; k + 1 < trunk->node_count; k++)
        fine_count += fminf(tree->nodes[trunk->first_node + k].pos[1], tree->nodes[trunk->first_node + k + 1].pos[1]) < FOOT_FINE_M;
    u32 vertex_count = 0, index_count = 0;
    for (u32 b = 0; b < tree->branch_count; b++) {
        const tree_branch_t *br = &tree->branches[b];
        u32 sides = SIDES[br->level], rings = b == 0 ? fine_count : br->node_count;
        vertex_count += rings * (sides + 1) + 1;
        index_count += (rings - 1) * sides * 6 + sides * 3;
    }
    *out = (tree_wood_mesh_t){
        .vertices = ARENA_NEW_N(arena, tree_wood_vertex_t, vertex_count),
        .indices  = ARENA_NEW_N(arena, u32, index_count),
    };
    size_t scratch = arena->used; /* everything below is given back */
    tree_node_t *fine = ARENA_NEW_N(arena, tree_node_t, fine_count);
    u32 *ring_of = ARENA_NEW_N(arena, u32, trunk->node_count);
    for (u32 k = 0, m = 0; k < trunk->node_count; k++) {
        const tree_node_t *n = &tree->nodes[trunk->first_node + k];
        ring_of[k] = m;
        fine[m++] = *n;
        if (k + 1 < trunk->node_count && fminf(n[0].pos[1], n[1].pos[1]) < FOOT_FINE_M) {
            tree_node_t mid;
            for (u32 c = 0; c < 3; c++)
                mid.pos[c] = 0.5f * (n[0].pos[c] + n[1].pos[c]);
            mid.radius = 0.5f * (n[0].radius + n[1].radius);
            mid.sky = 0.5f * (n[0].sky + n[1].sky);
            mid.side = 0.5f * (n[0].side + n[1].side);
            fine[m++] = mid;
        }
    }
    f32 *around = ARENA_NEW_N(arena, f32, MAX_SIDES + 1); /* arc length round the trunk's ring */
    around[MAX_SIDES] = 0.0f;

    /* Child lists, zeroed, from the arena: the browser's stack is 64 kB. */
    u16 *end_child   = ARENA_NEW_N(arena, u16, tree->branch_count);
    u16 *first_child = ARENA_NEW_N(arena, u16, tree->branch_count);
    u16 *next_child  = ARENA_NEW_N(arena, u16, tree->branch_count);
    for (u32 c = 1; c < tree->branch_count; c++) {
        const tree_branch_t *child = &tree->branches[c];
        next_child[c] = first_child[child->parent];
        first_child[child->parent] = c;
        if (child->attach_u > 0.999f &&
            (!end_child[child->parent] || tree->nodes[child->first_node].radius >
                tree->nodes[tree->branches[end_child[child->parent]].first_node].radius))
            end_child[child->parent] = c;
    }
    for (u32 b = 0; b < tree->branch_count; b++) {
        const tree_branch_t *br = &tree->branches[b];
        const tree_node_t   *nodes = b == 0 ? fine : &tree->nodes[br->first_node];
        u32 count = b == 0 ? fine_count : br->node_count;
        u32 sides = SIDES[br->level];
        u32 ring0 = out->vertex_count;

        ASSERT(count <= MAX_BRANCH_NODES);
        f32 arc[MAX_BRANCH_NODES];
        arc[0] = 0.0f;
        for (u32 k = 1; k < count; k++)
            arc[k] = arc[k - 1] + fvec3_length(fvec3_sub(npos(&nodes[k]), npos(&nodes[k - 1])));
        f32 total = arc[count - 1];
        /* Keep full width over the actual fork. Extend and then taper the
           terminal rings into the largest daughter to bury the tip cone. */
        f32 end_fair = end_child[b] ? 3.0f * nodes[count - 1].radius : 0.0f;
        fvec3 end_shift = { 0 };
        if (end_child[b]) {
            const tree_branch_t *child = &tree->branches[end_child[b]];
            fvec3 direction = ring_tangent(&tree->nodes[child->first_node], child->node_count, 0);
            end_shift = fvec3_scale(direction, 1.5f * nodes[count - 1].radius);
        }
        f32 tiles = fmaxf(1.0f, roundf(2.0f * PI_F32 * nodes[0].radius / BARK_TILE_M));
        flute_t flute = { .nodes = nodes, .arc = arc, .total = total, .level = br->level,
                          .lobes = 3u + (u32)(br->phase * 3.0f), .phase = br->phase * 6.0f * PI_F32,
                          .collar_length = br->level >= 1 && br->level <= 3
                                               ? TREE_COLLAR_RADII * parent_radius(tree, br) : 0.0f };

        fvec3 tan    = ring_tangent(nodes, count, 0);
        fvec3 normal = fvec3_perpendicular(tan);
        f32   uvy = 0.0f, trunk_v = 0.0f;
        for (u32 k = 0; k < count; k++) {
            fvec3 p = npos(&nodes[k]);
            if (k > 0) {
                /* Parallel transport by double reflection (Wang et al. 2008):
                   reflect the frame in the plane bisecting the segment, then
                   in the plane taking the reflected tangent to the new one. */
                fvec3 prev = npos(&nodes[k - 1]);
                fvec3 next_tan = ring_tangent(nodes, count, k);
                fvec3 v1 = fvec3_sub(p, prev);
                f32   c1 = fvec3_dot(v1, v1);
                fvec3 nl = reflect(normal, v1, c1), tl = reflect(tan, v1, c1);
                fvec3 v2 = fvec3_sub(next_tan, tl);
                f32   c2 = fvec3_dot(v2, v2);
                normal = c2 > 1e-12f ? reflect(nl, v2, c2) : nl;
                tan    = next_tan;
                normal = fvec3_normalize(fvec3_sub(normal, fvec3_scale(tan, fvec3_dot(normal, tan))));

                /* uv.y += k * integral of ds / (2 pi r(s)), r linear over the segment. */
                f32 seg = sqrtf(c1), r0 = nodes[k - 1].radius, r1 = nodes[k].radius;
                f32 inv = fabsf(r1 - r0) > 1e-7f ? logf(r1 / r0) / (r1 - r0) : 1.0f / r0;
                uvy += tiles * seg * inv / (2.0f * PI_F32);
            }
            fvec3 bin = fvec3_cross(tan, normal);
            f32   u   = total > 0.0f ? arc[k] / total : 0.0f;
            u32   k0 = k > 0 ? k - 1 : k, k1 = k + 1 < count ? k + 1 : k;
            if (b == 0) {
                f32 last_perimeter = around[sides];
                around[0] = 0.0f;
                for (u32 j = 1; j <= sides; j++) {
                    f32 a0 = 2.0f * PI_F32 * (f32)(j - 1) / (f32)sides, a1 = 2.0f * PI_F32 * (f32)j / (f32)sides, unused;
                    fvec3 d0 = level_ring(fvec3_add(fvec3_scale(normal, cosf(a0)), fvec3_scale(bin, sinf(a0))), p.y);
                    fvec3 d1 = level_ring(fvec3_add(fvec3_scale(normal, cosf(a1)), fvec3_scale(bin, sinf(a1))), p.y);
                    fvec3 q0 = fvec3_scale(d0, trunk_skin(&flute, k, a0, d0, (fvec3){ 0 }, &unused));
                    fvec3 q1 = fvec3_scale(d1, trunk_skin(&flute, k, a1, d1, (fvec3){ 0 }, &unused));
                    around[j] = around[j - 1] + fvec3_length(fvec3_sub(q1, q0));
                }
                if (k > 0)
                    trunk_v += tiles * fvec3_length(fvec3_sub(p, npos(&nodes[k - 1]))) / (0.5f * (around[sides] + last_perimeter));
            }
            for (u32 j = 0; j <= sides; j++) {
                f32   a    = 2.0f * PI_F32 * (f32)(j % sides) / (f32)sides;
                fvec3 dir  = fvec3_add(fvec3_scale(normal, cosf(a)), fvec3_scale(bin, sinf(a)));
                fvec3 side = fvec3_sub(fvec3_scale(bin, cosf(a)), fvec3_scale(normal, sinf(a)));
                fvec3 along = tan, shift = { 0 };
                if (b == 0 && p.y < FOOT_FINE_M) { /* the foot's rings lie level */
                    dir = level_ring(dir, p.y);
                    side = level_ring(side, p.y);
                    along = fvec3_normalize(fvec3_add(tan, fvec3_scale(fvec3_sub((fvec3){ 0.0f, 1.0f, 0.0f }, tan), foot_level(p.y))));
                }
                f32   d_da, unused;
                f32   r, d_ds;
                if (b == 0) {
                    r = trunk_skin(&flute, k, a, dir, side, &d_da);
                    d_ds = (trunk_skin(&flute, k1, a, dir, side, &unused) - trunk_skin(&flute, k0, a, dir, side, &unused)) /
                           fmaxf(arc[k1] - arc[k0], 1e-6f);
                } else {
                    r = ring_radius(&flute, k, a, &d_da);
                    d_ds = (ring_radius(&flute, k1, a, &unused) - ring_radius(&flute, k0, a, &unused)) /
                           fmaxf(arc[k1] - arc[k0], 1e-6f);
                }
                if (end_fair > 0.0f && total - arc[k] < end_fair) {
                    f32 x = 1.0f - (total - arc[k]) / end_fair;
                    f32 y = fmaxf((x - 0.6f) / 0.4f, 0.0f);
                    f32 scale = 1.0f - 0.4f * y * y * (3.0f - 2.0f * y);
                    d_ds = d_ds * scale - r * 6.0f * y * (1.0f - y) / end_fair;
                    r *= scale;
                    d_da *= scale;
                    f32 w = x * x * (3.0f - 2.0f * x);
                    fvec3 child_tan = fvec3_normalize(end_shift);
                    fvec3 target = fvec3_add(npos(&nodes[count - 1]),
                        fvec3_scale(child_tan, arc[k] + fvec3_length(end_shift) - total));
                    fvec3 delta = fvec3_sub(target, p);
                    shift = fvec3_scale(delta, w);
                    along = fvec3_add(fvec3_add(fvec3_scale(tan, 1.0f - w), fvec3_scale(child_tan, w)),
                        fvec3_scale(delta, 6.0f * x * (1.0f - x) / end_fair));
                }
                /* Cross the angular derivative with the longitudinal one,
                   including the terminal section's drift into its daughter. */
                fvec3 n = fvec3_normalize(fvec3_cross(
                    fvec3_add(fvec3_scale(side, r), fvec3_scale(dir, d_da)),
                    fvec3_add(along, fvec3_scale(dir, d_ds))));
                fvec3 surface = fvec3_add(fvec3_add(p, shift), fvec3_scale(dir, r));
                if (b == 0 && (k == 0 || surface.y < 0.0f)) {
                    f32 height = k == 0 ? fminf(garden_height(surface.x, surface.z) - TREE_FOOT_BURIED_M, -0.03f) : 0.0f;
                    surface = fvec3_add(surface, fvec3_scale(tan, (height - surface.y) / tan.y));
                    surface.y = k == 0 ? fminf(garden_height(surface.x, surface.z) - TREE_FOOT_BURIED_M, -0.03f) : height;
                }
                /* On the trunk u runs by arc length round the ring, which
                   holds a whole number of tiles, and v by distance along the
                   axis at the ring's mean density: the bark's bands lie level
                   round it like hoops, with no seam. */
                f32 uvx = tiles * (b == 0 ? around[j] / around[sides] : (f32)j / (f32)sides);
                f32 uv_y = b == 0 ? trunk_v : uvy;
                put_vertex(&out->vertices[out->vertex_count], surface, n, uvx, uv_y, b, u, &nodes[k]);
                if (b == 0)
                    out->vertices[out->vertex_count].soil = surface.y - garden_height(surface.x, surface.z);
                out->vertex_count++;
            }
        }
        /* The tip: a low cone, one radius beyond the last node. */
        const tree_node_t *last = &nodes[count - 1];
        fvec3 tip = fvec3_add(npos(&nodes[count - 1]), fvec3_scale(tan, last->radius));
        tip = fvec3_add(tip, end_shift);
        u32 tip_index = out->vertex_count;
        put_vertex(&out->vertices[out->vertex_count++], tip, tan, 0.5f * tiles,
                   uvy + tiles * 0.5f / PI_F32, b, 1.0f, last);

        /* Ring j runs from the frame's normal towards tan x normal: a quad
           (a, a+1, a+1+ring, a+ring) is counter-clockwise seen from outside. */
        u32 ring = sides + 1;
        for (u32 k = 0; k + 1 < count; k++) {
            for (u32 j = 0; j < sides; j++) {
                u32 a = ring0 + k * ring + j, c = a + ring;
                u32 *ix = &out->indices[out->index_count];
                ix[0] = a; ix[1] = a + 1; ix[2] = c + 1;
                ix[3] = a; ix[4] = c + 1; ix[5] = c;
                out->index_count += 6;
            }
        }
        u32 last_ring0 = ring0 + (count - 1) * ring;
        for (u32 j = 0; j < sides; j++) {
            u32 *ix = &out->indices[out->index_count];
            ix[0] = last_ring0 + j; ix[1] = last_ring0 + j + 1; ix[2] = tip_index;
            out->index_count += 3;
        }
    }
    /* Scratch fits beside the mesh in its fixed arena and is released before
       returning. Nothing is retained or allocated by the per-frame path. */
    fvec3 *axis = ARENA_NEW_N(arena, fvec3, tree->node_count);
    f32 *radii = ARENA_NEW_N(arena, f32, tree->node_count);
    u32 offset = 0;
    for (u32 b = 0; b < tree->branch_count; b++) {
        const tree_branch_t *br = &tree->branches[b];
        u32 sides = SIDES[br->level];
        for (u32 k = 0; k < br->node_count; k++) {
            u32 i = br->first_node + k, ring = b == 0 ? ring_of[k] : k;
            for (u32 j = 0; j < sides; j++) {
                const f32 *p = out->vertices[offset + ring * (sides + 1) + j].pos;
                axis[i] = fvec3_add(axis[i], (fvec3){ p[0], p[1], p[2] });
            }
            axis[i] = fvec3_scale(axis[i], 1.0f / (f32)sides);
            for (u32 j = 0; j < sides; j++) {
                const f32 *p = out->vertices[offset + ring * (sides + 1) + j].pos;
                radii[i] += fvec3_length(fvec3_sub((fvec3){ p[0], p[1], p[2] }, axis[i])) / (f32)sides;
            }
        }
        offset += (b == 0 ? fine_count : br->node_count) * (sides + 1) + 1;
    }
    for (u32 i = 0; i < out->vertex_count; i++) {
        tree_wood_vertex_t *v = &out->vertices[i];
        u32 b = (u32)v->branch;
        const tree_branch_t *br = &tree->branches[b];
        if (br->level > 2 || v->radius <= 0.025f)
            continue;
        fvec3 p = { v->pos[0], v->pos[1], v->pos[2] }, n = { v->normal[0], v->normal[1], v->normal[2] };
        fvec3 own_normal;
        f32 own_radius = 0.0f;
        f32 own_distance = wood_distance(tree, axis, radii, b, p, &own_normal, &own_radius);
        if (br->parent != TREE_NO_PARENT && v->u * br->length < 5.0f * parent_radius(tree, br))
            n = join_normal(tree, axis, radii, br->parent, p, n, own_distance, own_normal, own_radius);
        for (u32 c = first_child[b]; c; c = next_child[c]) {
            f32 cr = tree->nodes[tree->branches[c].first_node].radius;
            if (cr > 0.025f && fabsf((v->u - tree->branches[c].attach_u) * br->length) < 5.0f * cr)
                n = join_normal(tree, axis, radii, c, p, n, own_distance, own_normal, own_radius);
        }
        v->normal[0] = n.x;
        v->normal[1] = n.y;
        v->normal[2] = n.z;
    }
    arena->used = scratch;
    ASSERT(out->vertex_count == vertex_count && out->index_count == index_count);
}

/* ---- flowers and leaves -------------------------------------------------- */

static void put_element(tree_element_vertex_t *v, fvec3 p, fvec3 n, f32 uvx, f32 uvy) {
    *v = (tree_element_vertex_t){ .pos = { p.x, p.y, p.z }, .normal = { n.x, n.y, n.z }, .uv = { uvx, uvy } };
}

/* Appends triangle (a, b, c), reordered if needed so that it is
   counter-clockwise seen from the side its normals point to. */
static void put_triangle(tree_element_vertex_t *out, u32 *n, const tree_element_vertex_t *a,
                         const tree_element_vertex_t *b, const tree_element_vertex_t *c) {
    fvec3 pa = { a->pos[0], a->pos[1], a->pos[2] }, pb = { b->pos[0], b->pos[1], b->pos[2] },
          pc = { c->pos[0], c->pos[1], c->pos[2] };
    fvec3 normal = { a->normal[0] + b->normal[0] + c->normal[0], a->normal[1] + b->normal[1] + c->normal[1],
                     a->normal[2] + b->normal[2] + c->normal[2] };
    bool  ccw = fvec3_dot(fvec3_cross(fvec3_sub(pb, pa), fvec3_sub(pc, pa)), normal) >= 0.0f;
    out[(*n)++] = *a;
    out[(*n)++] = ccw ? *b : *c;
    out[(*n)++] = ccw ? *c : *b;
}

/* A petal is a quad at unit flower diameter, PETAL_LENGTH from its base and
   PETAL_WIDTH across, that the main view cuts to the petal's outline per
   pixel (tree_petal_outline). */
#define PETAL_LENGTH 0.44f
#define PETAL_WIDTH  0.40f
#define PETAL_BASE_R 0.02f  /* the base's distance from the centre */
#define PETAL_LIFT   0.008f /* each petal sits this much above the one before, so overlaps do not fight */

/* Broadly obovate from a wedge-shaped claw, widest at PETAL_WIDEST, round at
   the tip with a small notch. tree.glsl holds the same curves (petal_cover). */
#define PETAL_WIDEST      0.60f
#define PETAL_NOTCH_DEPTH 0.10f
#define PETAL_NOTCH_HALF  0.20f
/* The outline's share of its quad: a sine arch, a quarter ellipse, less the notch. */
#define PETAL_COVER                                                                                \
    (PETAL_WIDEST * 2.0f / PI_F32 + 0.25f * PI_F32 * (1.0f - PETAL_WIDEST) -                       \
     0.5f * PETAL_NOTCH_HALF * PETAL_NOTCH_DEPTH)

void tree_petal_outline(f32 v, f32 *inner, f32 *outer) {
    if (!(v > 0.0f && v < 1.0f)) {
        *inner = 0.0f;
        *outer = -1.0f;
        return;
    }
    f32 t = (v - PETAL_WIDEST) / (1.0f - PETAL_WIDEST);
    *outer = v < PETAL_WIDEST ? sinf(0.5f * PI_F32 * v / PETAL_WIDEST) : sqrtf(fmaxf(1.0f - t * t, 0.0f));
    *inner = PETAL_NOTCH_HALF * f32_clamp(1.0f - (1.0f - v) / PETAL_NOTCH_DEPTH, 0.0f, 1.0f);
}

/* Project the centreline's chord (0.394967 along x) and the mean bowl
   edge offset (-0.0253094 at |across| = 0.2). The full mesh's half-width
   facets are linear across, hence abs(across), not across squared.
   element.glsl's flower_disc follows these steps with the same numbers. */
f32 tree_flower_disc(f32 x, f32 z, f32 *u, f32 *v) {
    f32 phi = floorf(atan2f(z, x) * (5.0f / (2.0f * PI_F32)) + 0.5f) * (2.0f * PI_F32 / 5.0f);
    f32 c = cosf(phi), s = sinf(phi);
    f32 along = x * c + z * s, across = -x * s + z * c;
    *u = 0.5f + across / PETAL_WIDTH;
    *v = (along + 0.126547f * fabsf(across)) / (0.394967f + PETAL_BASE_R);
    f32 inner, outer;
    tree_petal_outline(*v, &inner, &outer);
    f32 a = fabsf(2.0f * *u - 1.0f);
    return a >= inner && a <= outer ? 1.0f : 0.0f;
}

/* Cupped both ways: the petal's centreline rises at THETA0 at the base,
   curling up to THETA1 at the tip, and across it is a shallow parabolic
   bowl whose sides slope `bowl` at the quad's edges. */
#define PETAL_THETA0 (21.0f * DEG)
#define PETAL_THETA1 (31.0f * DEG)
#define PETAL_BOWL   (30.0f * DEG)

static fvec3 petal_point(u32 petal, f32 along, f32 across, f32 theta0, f32 theta1, f32 bowl, fvec3 *normal) {
    f32   phi = 2.0f * PI_F32 * (f32)petal / 5.0f;
    fvec3 r   = { cosf(phi), 0.0f, sinf(phi) }, w = { -sinf(phi), 0.0f, cosf(phi) }, up = { 0.0f, 1.0f, 0.0f };
    f32   kappa = (theta1 - theta0) / PETAL_LENGTH, theta = theta0 + kappa * along;
    /* The centreline: the integral of (cos theta, sin theta) along it. */
    f32 x, y;
    if (kappa != 0.0f) {
        x = (sinf(theta) - sinf(theta0)) / kappa;
        y = (cosf(theta0) - cosf(theta)) / kappa;
    } else {
        x = along * cosf(theta0);
        y = along * sinf(theta0);
    }
    fvec3 flat = fvec3_add(fvec3_scale(r, -sinf(theta)), fvec3_scale(up, cosf(theta)));
    f32   a = 2.0f * across / PETAL_WIDTH; /* -1..1; the bowl is 0.25 width tan(bowl) a^2 deep */
    *normal = fvec3_normalize(fvec3_sub(flat, fvec3_scale(w, a * tanf(bowl))));
    fvec3 pos = fvec3_add(fvec3_add(fvec3_add(fvec3_scale(r, PETAL_BASE_R + x), fvec3_scale(w, across)),
                               fvec3_scale(up, y + PETAL_LIFT * (f32)petal)),
                     fvec3_scale(flat, 0.25f * PETAL_WIDTH * tanf(bowl) * a * a));
    /* Lower the five claws to their common socket, leaving their tips
       staggered. This displacement is affine in petal v, so the shadow
       triangles and the cheaper outlines follow the same change. */
    f32 claw = 1 - along / PETAL_LENGTH;
    pos = fvec3_sub(pos, fvec3_scale(r, claw * PETAL_BASE_R));
    pos.y -= claw * (-TREE_FLOWER_BASE + PETAL_LIFT * (f32)petal);
    return pos;
}

/* A 3-sided spindle from (y0, radius r0) to (y1, r1) along the local y axis,
   or along z: 6 triangles, uv.x 4..5 round it, uv.y 0 at y0 to 1 at y1. */
void tree_stalk_mesh(tree_element_vertex_t out[TREE_STALK_VERTICES], f32 y0, f32 r0, f32 y1, f32 r1, bool along_z) {
    u32 n = 0;
    tree_element_vertex_t v[4][2];
    for (u32 j = 0; j <= 3; j++) {
        f32   a = 2.0f * PI_F32 * (f32)(j % 3) / 3.0f, c = cosf(a), sn = sinf(a);
        fvec3 d = along_z ? (fvec3){ c, sn, 0.0f } : (fvec3){ c, 0.0f, sn };
        fvec3 axis = along_z ? (fvec3){ 0.0f, 0.0f, 1.0f } : (fvec3){ 0.0f, 1.0f, 0.0f };
        put_element(&v[j][0], fvec3_add(fvec3_scale(d, r0), fvec3_scale(axis, y0)), d, 4.0f + (f32)j / 3.0f, 0.0f);
        put_element(&v[j][1], fvec3_add(fvec3_scale(d, r1), fvec3_scale(axis, y1)), d, 4.0f + (f32)j / 3.0f, 1.0f);
    }
    for (u32 j = 0; j < 3; j++) {
        put_triangle(out, &n, &v[j][0], &v[j + 1][0], &v[j + 1][1]);
        put_triangle(out, &n, &v[j][0], &v[j + 1][1], &v[j][1]);
    }
}

/* Five sepals between the petals. Each facet spans two adjacent sepal tips;
   its interpolated barycentric coordinates cut the V between them. The
   closed cone starts inside the pedicel, which enters its narrow throat. */
static void flower_calyx(tree_element_vertex_t *out, u32 *n) {
    for (u32 j = 0; j < 5; j++) {
        tree_element_vertex_t v[3];
        put_element(v, (fvec3){0, -.097f, 0}, (fvec3){0, -1, 0}, 4.5f, 0);
        for (u32 k = 0; k < 2; k++) {
            f32 a = (2.0f * (f32)((j + k) % 5) + 1.0f) * PI_F32 / 5.0f;
            fvec3 d = {cosf(a), 0, sinf(a)};
            put_element(v + 1 + k, (fvec3){.15f * d.x, .13f, .15f * d.z},
                        fvec3_normalize((fvec3){d.x, -.6f, d.z}), 4.0f + (f32)k, -1);
        }
        put_triangle(out, n, v, v + 1, v + 2);
    }
}

void tree_flower_mesh(tree_element_vertex_t out[TREE_FLOWER_VERTICES]) {
    u32 n = 0;
    for (u32 p = 0; p < 5; p++) {
        tree_element_vertex_t v[3][3]; /* base, middle and tip rows; left, centre and right */
        for (u32 i = 0; i < 3; i++) {
            for (u32 j = 0; j < 3; j++) {
                fvec3 nrm;
                f32   along = 0.5f * (f32)i * PETAL_LENGTH, across = 0.5f * ((f32)j - 1.0f) * PETAL_WIDTH;
                fvec3 pos = petal_point(p, along, across, PETAL_THETA0, PETAL_THETA1, PETAL_BOWL, &nrm);
                put_element(&v[i][j], pos, nrm, 0.5f * (f32)j, 0.5f * (f32)i);
            }
        }
        for (u32 i = 0; i < 2; i++) {
            for (u32 j = 0; j < 2; j++) {
                put_triangle(out, &n, &v[i][j], &v[i][j + 1], &v[i + 1][j + 1]);
                put_triangle(out, &n, &v[i][j], &v[i + 1][j + 1], &v[i + 1][j]);
            }
        }
    }
    ASSERT(n == TREE_FLOWER_PETAL_VERTICES);

    /* Stamens: a cone opening upwards, normals up and inwards (the side
       seen from in front of the flower). */
    for (u32 j = 0; j < 8; j++) {
        f32 a0 = 2.0f * PI_F32 * (f32)j / 8.0f, a1 = 2.0f * PI_F32 * (f32)(j + 1) / 8.0f, am = 0.5f * (a0 + a1);
        tree_element_vertex_t apex, r0, r1;
        put_element(&apex, (fvec3){ 0.0f, 0.02f, 0.0f },
                    fvec3_normalize((fvec3){ -cosf(am), 1.0f, -sinf(am) }), 2.0f + ((f32)j + 0.5f) / 8.0f, 0.0f);
        put_element(&r0, (fvec3){ 0.20f * cosf(a0), 0.22f, 0.20f * sinf(a0) },
                    fvec3_normalize((fvec3){ -cosf(a0), 1.0f, -sinf(a0) }), 2.0f + (f32)j / 8.0f, 1.0f);
        put_element(&r1, (fvec3){ 0.20f * cosf(a1), 0.22f, 0.20f * sinf(a1) },
                    fvec3_normalize((fvec3){ -cosf(a1), 1.0f, -sinf(a1) }), 2.0f + (f32)(j + 1) / 8.0f, 1.0f);
        put_triangle(out, &n, &apex, &r0, &r1);
    }
    ASSERT(n == TREE_FLOWER_PETAL_VERTICES + TREE_FLOWER_STAMEN_VERTICES);
    flower_calyx(out, &n);
    tree_stalk_mesh(out + n, TREE_FLOWER_BASE, .013f, -TREE_FLOWER_STALK, .024f, false);
    n += TREE_STALK_VERTICES;
    ASSERT(n == TREE_FLOWER_VERTICES);
}

/* A 3-sided spike from a ring of radius r0 at y0 to a point at y1 on the
   local y axis: 3 triangles, uv as put_stalk's. */
static void put_spike(tree_element_vertex_t *out, u32 *n, f32 y0, f32 r0, f32 y1) {
    for (u32 j = 0; j < 3; j++) {
        f32 a0 = 2.0f * PI_F32 * (f32)j / 3.0f, a1 = 2.0f * PI_F32 * (f32)(j + 1) / 3.0f, am = 0.5f * (a0 + a1);
        fvec3 d0 = { cosf(a0), 0.0f, sinf(a0) }, d1 = { cosf(a1), 0.0f, sinf(a1) }, dm = { cosf(am), 0.0f, sinf(am) };
        tree_element_vertex_t v0, v1, tip;
        put_element(&v0, fvec3_add(fvec3_scale(d0, r0), (fvec3){ 0.0f, y0, 0.0f }), d0, 4.0f + (f32)j / 3.0f, 1.0f);
        put_element(&v1, fvec3_add(fvec3_scale(d1, r0), (fvec3){ 0.0f, y0, 0.0f }), d1, 4.0f + (f32)(j + 1) / 3.0f, 1.0f);
        put_element(&tip, (fvec3){ 0.0f, y1, 0.0f }, dm, 4.0f + ((f32)j + 0.5f) / 3.0f, 0.0f);
        put_triangle(out, n, &v0, &v1, &tip);
    }
}

/* One flat triangle tapering from the scar to the flower. */
static void put_flat_stalk(tree_element_vertex_t *out, u32 *n, f32 y0, f32 y1) {
    tree_element_vertex_t v[3];
    put_element(v, (fvec3){-.024f, y0, 0}, (fvec3){0, 0, 1}, 4, 1);
    put_element(v + 1, (fvec3){.024f, y0, 0}, (fvec3){0, 0, 1}, 5, 1);
    put_element(v + 2, (fvec3){0, y1, 0}, (fvec3){0, 0, 1}, 4.5f, 0);
    put_triangle(out, n, v, v + 1, v + 2);
}

/* The stamens' fan: 3 triangles from the cone's apex, their rim corners
   at the radius that gives the fan the cone's rim area, uv as the cone's. */
#define STAMEN_FAN_R 0.311f

/* The cheaper levels' tails: the stamens' fan and the same calyx and a
   3-sided spike from the spur, uv as the spindle's. */
static void flower_far_tails(tree_element_vertex_t *out, u32 *n) {
    for (u32 j = 0; j < 3; j++) {
        f32 a0 = 2.0f * PI_F32 * (f32)j / 3.0f, a1 = 2.0f * PI_F32 * (f32)(j + 1) / 3.0f, am = 0.5f * (a0 + a1);
        tree_element_vertex_t apex, r0, r1;
        put_element(&apex, (fvec3){ 0.0f, 0.02f, 0.0f },
                    fvec3_normalize((fvec3){ -cosf(am), 1.0f, -sinf(am) }), 2.0f + ((f32)j + 0.5f) / 3.0f, 0.0f);
        put_element(&r0, (fvec3){ STAMEN_FAN_R * cosf(a0), 0.22f, STAMEN_FAN_R * sinf(a0) },
                    fvec3_normalize((fvec3){ -cosf(a0), 1.0f, -sinf(a0) }), 2.0f + (f32)j / 3.0f, 1.0f);
        put_element(&r1, (fvec3){ STAMEN_FAN_R * cosf(a1), 0.22f, STAMEN_FAN_R * sinf(a1) },
                    fvec3_normalize((fvec3){ -cosf(a1), 1.0f, -sinf(a1) }), 2.0f + (f32)(j + 1) / 3.0f, 1.0f);
        put_triangle(out, n, &apex, &r0, &r1);
    }
    flower_calyx(out, n);
    put_spike(out, n, -TREE_FLOWER_STALK, .024f, TREE_FLOWER_BASE);
}

void tree_flower_shadow_mesh(tree_element_vertex_t out[TREE_FLOWER_SHADOW_VERTICES]) {
    /* A triangle as long as the petal, on its mean plane, of the outline's area. */
    f32 theta = 0.5f * (PETAL_THETA0 + PETAL_THETA1);
    f32 half = PETAL_COVER * PETAL_WIDTH;
    const f32 triangle[3][2] = { { 0.0f, -half }, { PETAL_LENGTH, 0.0f }, { 0.0f, half } };
    u32 n = 0;
    for (u32 p = 0; p < 5; p++) {
        tree_element_vertex_t v[3];
        for (u32 i = 0; i < 3; i++) {
            fvec3 nrm;
            fvec3 pos = petal_point(p, triangle[i][0], triangle[i][1], theta, theta, 0.0f, &nrm);
            put_element(&v[i], pos, nrm, triangle[i][1] / PETAL_WIDTH + 0.5f, triangle[i][0] / PETAL_LENGTH);
        }
        put_triangle(out, &n, &v[0], &v[1], &v[2]);
    }
    ASSERT(n == TREE_FLOWER_SHADOW_VERTICES);
}

/* Bud: an ovoid about +y, BUD_SIDES round, from its base through two rings
   to its tip. A ring: its height, its radius as a share of the half width,
   and how far its normals lean along y. */
#define BUD_WIDTH 0.5f
#define BUD_SIDES 6
static const f32 BUD_RING[2][3] = { { 0.22f, 0.85f, -0.45f }, { 0.58f, 1.0f, 0.25f } };

void tree_bud_mesh(tree_element_vertex_t out[TREE_BUD_VERTICES]) {
    u32 n = 0;
    tree_element_vertex_t base, tip, ring[2][BUD_SIDES + 1];
    put_element(&base, (fvec3){ 0.0f, 0.0f, 0.0f }, (fvec3){ 0.0f, -1.0f, 0.0f }, 0.5f, 0.0f);
    put_element(&tip, (fvec3){ 0.0f, 1.0f, 0.0f }, (fvec3){ 0.0f, 1.0f, 0.0f }, 0.5f, 1.0f);
    for (u32 i = 0; i < 2; i++) {
        for (u32 j = 0; j <= BUD_SIDES; j++) {
            f32 a = 2.0f * PI_F32 * (f32)(j % BUD_SIDES) / (f32)BUD_SIDES, r = 0.5f * BUD_WIDTH * BUD_RING[i][1];
            put_element(&ring[i][j], (fvec3){ r * cosf(a), BUD_RING[i][0], r * sinf(a) },
                        fvec3_normalize((fvec3){ cosf(a), BUD_RING[i][2], sinf(a) }), (f32)j / (f32)BUD_SIDES,
                        BUD_RING[i][0]);
        }
    }
    for (u32 j = 0; j < BUD_SIDES; j++) {
        put_triangle(out, &n, &base, &ring[0][j + 1], &ring[0][j]);
        put_triangle(out, &n, &ring[0][j], &ring[0][j + 1], &ring[1][j + 1]);
        put_triangle(out, &n, &ring[0][j], &ring[1][j + 1], &ring[1][j]);
        put_triangle(out, &n, &ring[1][j], &ring[1][j + 1], &tip);
    }
    ASSERT(n == TREE_BUD_OVOID_VERTICES);
    tree_stalk_mesh(out + n, 0, .029f, -TREE_BUD_STALK, .05f, false);
    n += TREE_STALK_VERTICES;
    ASSERT(n == TREE_BUD_VERTICES);
}

/* The far bud: one square ring at BUD_FAR_RING (height, corner radius,
   normals' lean), its radius giving the ovoid's surface area, so its
   outline averaged over all directions is the ovoid's. */
static const f32 BUD_FAR_RING[3] = { 0.4f, 0.3315f, -0.1f };

void tree_bud_far_mesh(tree_element_vertex_t out[TREE_BUD_FAR_VERTICES]) {
    u32 n = 0;
    tree_element_vertex_t base, tip, ring[5];
    put_element(&base, (fvec3){ 0.0f, 0.0f, 0.0f }, (fvec3){ 0.0f, -1.0f, 0.0f }, 0.5f, 0.0f);
    put_element(&tip, (fvec3){ 0.0f, 1.0f, 0.0f }, (fvec3){ 0.0f, 1.0f, 0.0f }, 0.5f, 1.0f);
    for (u32 j = 0; j <= 4; j++) {
        f32 a = 0.5f * PI_F32 * (f32)(j % 4), r = BUD_FAR_RING[1];
        put_element(&ring[j], (fvec3){ r * cosf(a), BUD_FAR_RING[0], r * sinf(a) },
                    fvec3_normalize((fvec3){ cosf(a), BUD_FAR_RING[2], sinf(a) }), (f32)j / 4.0f, BUD_FAR_RING[0]);
    }
    for (u32 j = 0; j < 4; j++) {
        put_triangle(out, &n, &base, &ring[j + 1], &ring[j]);
        put_triangle(out, &n, &ring[j], &ring[j + 1], &tip);
    }
    put_spike(out, &n, -TREE_BUD_STALK, .05f, 0);
    ASSERT(n == TREE_BUD_FAR_VERTICES);
}

void tree_bud_shadow_mesh(tree_element_vertex_t out[TREE_BUD_SHADOW_VERTICES]) {
    /* A kite of the ovoid's mean outline area seen from the side: the
       outline through the rings' corners, times 3 / pi for the turn of a
       hexagon. Its widest point is at the rings' mean height. */
    f32 half = 0.5f * BUD_WIDTH * (3.0f / PI_F32) *
               (BUD_RING[0][0] * BUD_RING[0][1] + (BUD_RING[1][0] - BUD_RING[0][0]) * (BUD_RING[0][1] + BUD_RING[1][1]) +
                (1.0f - BUD_RING[1][0]) * BUD_RING[1][1]);
    f32 at = 0.5f * (BUD_RING[0][0] + BUD_RING[1][0]);
    u32 n = 0;
    for (u32 plane = 0; plane < 2; plane++) {
        fvec3 nrm = plane == 0 ? (fvec3){ 0.0f, 0.0f, 1.0f } : (fvec3){ 1.0f, 0.0f, 0.0f };
        tree_element_vertex_t base, tip, left, right;
        fvec3 edge = plane == 0 ? (fvec3){ half, at, 0.0f } : (fvec3){ 0.0f, at, half };
        put_element(&base, (fvec3){ 0.0f, 0.0f, 0.0f }, nrm, 0.5f, 0.0f);
        put_element(&tip, (fvec3){ 0.0f, 1.0f, 0.0f }, nrm, 0.5f, 1.0f);
        put_element(&right, edge, nrm, 1.0f, at);
        edge.x = -edge.x;
        edge.z = -edge.z;
        put_element(&left, edge, nrm, 0.0f, at);
        put_triangle(out, &n, &base, &left, &right);
        put_triangle(out, &n, &left, &tip, &right);
    }
    ASSERT(n == TREE_BUD_SHADOW_VERTICES);
}

/* Leaf: a stalk LEAF_STALK long along +z from the twig, then a blade of unit
   length, LEAF_WIDTH across, each half raised LEAF_FOLD from the midrib.
   Like a petal, its two quads are cut to the outline per pixel. */
#define LEAF_WIDTH 0.45f
#define LEAF_FOLD  (12.0f * DEG)
#define LEAF_STALK 0.3f

/* Rounded at the stalk, widest a third along, drawn out to the tip.
   tree.glsl holds the same curve (leaf_cover). */
f32 tree_leaf_half_width(f32 v) {
    if (!(v > 0.0f && v < 1.0f))
        return -1.0f;
    return 1.5f * sqrtf(3.0f * v) * (1.0f - v);
}

void tree_leaf_mesh(tree_element_vertex_t out[TREE_LEAF_VERTICES]) {
    u32 n = 0;
    for (int side = -1; side <= 1; side += 2) {
        fvec3 nrm = { -(f32)side * sinf(LEAF_FOLD), cosf(LEAF_FOLD), 0.0f };
        f32   x = (f32)side * 0.5f * LEAF_WIDTH, y = 0.5f * LEAF_WIDTH * tanf(LEAF_FOLD);
        tree_element_vertex_t v[2][2]; /* stalk end and tip; midrib and edge */
        for (u32 i = 0; i < 2; i++) {
            put_element(&v[i][0], (fvec3){ 0.0f, 0.0f, LEAF_STALK + (f32)i }, nrm, 0.5f, (f32)i);
            put_element(&v[i][1], (fvec3){ x, y, LEAF_STALK + (f32)i }, nrm, 0.5f + 0.5f * (f32)side, (f32)i);
        }
        put_triangle(out, &n, &v[0][0], &v[0][1], &v[1][1]);
        put_triangle(out, &n, &v[0][0], &v[1][1], &v[1][0]);
    }
    tree_stalk_mesh(out + n, LEAF_STALK, 0.012f, 0.0f, 0.016f, true);
    n += TREE_STALK_VERTICES;
    ASSERT(n == TREE_LEAF_VERTICES);
}

void tree_leaf_shadow_mesh(tree_element_vertex_t out[TREE_LEAF_SHADOW_VERTICES]) {
    /* A unit kite's area is its half-width; the blade's, on the local
       y = 0 plane, is the integral of its outline: 2 sqrt(3) / 5 of its quads. */
    f32 half = 0.4f * sqrtf(3.0f) * LEAF_WIDTH;
    fvec3 nrm = { 0.0f, 1.0f, 0.0f };
    tree_element_vertex_t v[4];
    put_element(&v[0], (fvec3){ 0.0f, 0.0f, LEAF_STALK }, nrm, 0.5f, 0.0f);
    put_element(&v[1], (fvec3){ half, 0.0f, LEAF_STALK + 0.5f }, nrm, 1.0f, 0.5f);
    put_element(&v[2], (fvec3){ 0.0f, 0.0f, LEAF_STALK + 1.0f }, nrm, 0.5f, 1.0f);
    put_element(&v[3], (fvec3){ -half, 0.0f, LEAF_STALK + 0.5f }, nrm, 0.0f, 0.5f);
    u32 n = 0;
    put_triangle(out, &n, &v[0], &v[1], &v[2]);
    put_triangle(out, &n, &v[0], &v[2], &v[3]);
    ASSERT(n == TREE_LEAF_SHADOW_VERTICES);
}

/* Each half uses the far petal's centreline and mean edge offset, with
   an affine height correction (+.002 at the base, -.008 at the tip)
   reducing its chord bias while bringing its base closer to both centres. Normals remain affine in uv,
   including outside the quad: midrib normals interpolate base to tip, edge turns interpolate across. Kite uv
   area 0.828096 (two triangles together), single 1.394624, against 1 for the original quad. Their straight
   sides enclose the concave outline: tangents near v .285 and .893 for the kite, .770 for the single; the
   rounded coordinates expand the enclosing triangles. */
static void flower_cheap_petals(tree_element_vertex_t *out, bool single) {
    const f32 kite[4][2] = {{.5f, -.069f}, {.5f, 1.147f}, {.5f - .681f, .640f}, {.5f + .681f, .640f}};
    const f32 flat[3][2] = {{.5f - .9056f, 0}, {.5f + .9056f, 0}, {.5f, 1.54f}};
    u32 n = 0;
    for (u32 p = 0; p < 5; p++) {
        fvec3 nb, nt, ne, mid_normal;
        fvec3 base = petal_point(p, 0, 0, PETAL_THETA0, PETAL_THETA1, PETAL_BOWL, &nb);
        fvec3 tip = petal_point(p, PETAL_LENGTH, 0, PETAL_THETA0, PETAL_THETA1, PETAL_BOWL, &nt);
        fvec3 edge = petal_point(p, .5f * PETAL_LENGTH, .5f * PETAL_WIDTH, PETAL_THETA0, PETAL_THETA1,
                                 PETAL_BOWL, &ne);
        fvec3 mid =
            petal_point(p, .5f * PETAL_LENGTH, 0, PETAL_THETA0, PETAL_THETA1, PETAL_BOWL, &mid_normal);
        fvec3 up = {-sinf(.5f * (PETAL_THETA0 + PETAL_THETA1)) * cosf(2 * PI_F32 * p / 5),
                    cosf(.5f * (PETAL_THETA0 + PETAL_THETA1)),
                    -sinf(.5f * (PETAL_THETA0 + PETAL_THETA1)) * sinf(2 * PI_F32 * p / 5)};
        fvec3 across = {-sinf(2 * PI_F32 * p / 5) * .5f * PETAL_WIDTH, 0,
                        cosf(2 * PI_F32 * p / 5) * .5f * PETAL_WIDTH};
        fvec3 turn = fvec3_scale(across, -tanf(PETAL_BOWL) / (.5f * PETAL_WIDTH) /
                                             sqrtf(1 + tanf(PETAL_BOWL) * tanf(PETAL_BOWL)));
        fvec3 bowl = fvec3_sub(fvec3_sub(edge, mid), across);
        fvec3 normal_fold = fvec3_sub(fvec3_sub(ne, mid_normal), turn);
        tree_element_vertex_t v[4];
        for (u32 k = 0; k < (single ? 3u : 4u); k++) {
            f32 u = single ? flat[k][0] : kite[k][0], t = single ? flat[k][1] : kite[k][1];
            f32 a = 2 * u - 1;
            fvec3 pos = fvec3_add(base, fvec3_scale(fvec3_sub(tip, base), t));
            pos = fvec3_add(pos, fvec3_scale(across, a));
            pos = fvec3_add(
                pos, single ? fvec3_scale(up, .024f)
                            : fvec3_add(fvec3_scale(bowl, fabsf(a)), fvec3_scale(up, .002f - .010f * t)));
            fvec3 normal = fvec3_add(fvec3_add(nb, fvec3_scale(fvec3_sub(nt, nb), t)), fvec3_scale(turn, a));
            normal = fvec3_add(normal, fvec3_scale(normal_fold, single ? .5f : fabsf(a)));
            put_element(&v[k], pos, normal, u, t);
        }
        if (single)
            put_triangle(out, &n, &v[0], &v[1], &v[2]);
        else {
            put_triangle(out, &n, &v[0], &v[2], &v[1]);
            put_triangle(out, &n, &v[0], &v[1], &v[3]);
        }
    }
}

/* Bounds on the new claw, cup and tapered stalk, in diameters. The
   surface-distance test measures both directions independently. A dropped
   part adds the distance from its shrink centre to the retained surface. */
enum {
    FLOWER_KITE_FIRST = TREE_FLOWER_VERTICES,
    FLOWER_KITE_BODY = 30,
    FLOWER_SINGLE_FIRST = FLOWER_KITE_FIRST + 63,
    FLOWER_SINGLE_BODY = 15,
    FLOWER_FLAT_FIRST = FLOWER_SINGLE_FIRST + 48,
    FLOWER_CUP_FIRST = FLOWER_FLAT_FIRST + 42,
    FLOWER_DISC_FIRST = FLOWER_CUP_FIRST + 9
};
const tree_level_t TREE_FLOWER_LEVELS[TREE_FLOWER_LEVEL_COUNT] = {
    {0, TREE_FLOWER_VERTICES, {0, 0, 0}, {0, 0, 0}},
    {FLOWER_KITE_FIRST, 63, {.00782f, .124f, .013f}, {0, 0, 0}},
    {FLOWER_SINGLE_FIRST, 48, {.0336f, .124f, .013f}, {0, 0, 0}},
    {FLOWER_KITE_FIRST, FLOWER_KITE_BODY, {.00782f, .283f, .851f}, {0, .070f, .054f}},
    {FLOWER_FLAT_FIRST, 42, {.0336f, .124f, .0208f}, {0, 0, 0}},
    {FLOWER_SINGLE_FIRST, FLOWER_SINGLE_BODY, {.0336f, .283f, .851f}, {0, .050f, .0335f}},
    {FLOWER_CUP_FIRST, 9, {.114f, .283f, .851f}, {0, .0233f, .0433f}},
    {FLOWER_DISC_FIRST, 3, {.192f, .283f, .851f}, {0, .101f, .121f}},
};

const tree_level_t TREE_BUD_LEVELS[TREE_BUD_LEVEL_COUNT] = {
    {0, TREE_BUD_VERTICES, {0, 0, 0}, {0, 0, 0}},
    {TREE_BUD_VERTICES, TREE_BUD_FAR_VERTICES, {.132f, 0, .0291f}, {0, 0, 0}},
    {TREE_BUD_VERTICES, TREE_BUD_FAR_BODY_VERTICES, {.132f, 0, 1.501f}, {0, 0, 0}},
};

void tree_flower_levels(tree_element_vertex_t out[TREE_FLOWER_LEVEL_VERTICES]) {
    tree_flower_mesh(out);
    flower_cheap_petals(out + FLOWER_KITE_FIRST, false);
    u32 n = FLOWER_KITE_FIRST + FLOWER_KITE_BODY;
    flower_far_tails(out, &n);
    ASSERT(n == FLOWER_SINGLE_FIRST);
    flower_cheap_petals(out + FLOWER_SINGLE_FIRST, true);
    n = FLOWER_SINGLE_FIRST + FLOWER_SINGLE_BODY;
    flower_far_tails(out, &n);
    ASSERT(n == FLOWER_FLAT_FIRST);
    for (u32 i = 0; i < 24; i++) /* the single petals and fan keep their maps */
        out[n++] = out[FLOWER_SINGLE_FIRST + i];
    flower_calyx(out, &n);
    put_flat_stalk(out, &n, -TREE_FLOWER_STALK, TREE_FLOWER_BASE);
    ASSERT(n == FLOWER_CUP_FIRST);
    /* Fitted three-facet bowl; minimum axial inradius .419 > .409.
       The cover and its petal colour coordinates are the disc's. */
    const f32 cup[4][3] = {{0, .043118f, 0},
                          {-0.239653f, 0.269882f, 0.825934f},
                          {-0.599532f, 0.320413f, -0.616573f},
                          {0.828754f, 0.278309f, -0.229711f}};
    /* Normals up less `lean` times the corner's offset across: the
       interpolated normal leans inwards in proportion to the radius, as the
       cupped petals' do (26 degrees, their mean, at a quarter of the
       diameter out); the shader normalizes it. */
    const f32 lean = tanf(0.5f * (PETAL_THETA0 + PETAL_THETA1)) / 0.25f;
    tree_element_vertex_t v[4];
    for (u32 i = 0; i < 4; i++)
        put_element(v + i, (fvec3){cup[i][0], cup[i][1], cup[i][2]},
                    (fvec3){-lean * cup[i][0], 1, -lean * cup[i][2]}, cup[i][0] - 10.0f, cup[i][2]);
    for (u32 i = 0; i < 3; i++)
        put_triangle(out, &n, v, v + i + 1, v + (i + 1) % 3 + 1);
    ASSERT(n == FLOWER_DISC_FIRST);
    /* Inradius .42 encloses the whole axial projection (radius < .409).
       h balances the highest cut petal (.238411) and the dropped stalk's
       shrink centre: .238411 - h ~= sqrt(h*h + .02*.02). */
    const f32 corners[3][2] = {{-.42f, -.728f}, {-.42f, .728f}, {.84f, 0}};
    for (u32 i = 0; i < 3; i++)
        put_element(out + n++, (fvec3){corners[i][0], .1184f, corners[i][1]},
                    (fvec3){-lean * corners[i][0], 1, -lean * corners[i][1]}, corners[i][0] - 10.0f, corners[i][1]);
    ASSERT(n == TREE_FLOWER_LEVEL_VERTICES);
}

void tree_bud_levels(tree_element_vertex_t out[TREE_BUD_LEVEL_VERTICES]) {
    tree_bud_mesh(out);
    tree_bud_far_mesh(out + TREE_BUD_VERTICES);
}

f32 tree_level_error(const tree_level_t *level, f32 distance_m) {
    f32 x = f32_clamp((distance_m - TREE_STAMEN_FADE_START_M) /
                      (TREE_STAMEN_FADE_END_M - TREE_STAMEN_FADE_START_M), 0, 1);
    f32 stamen = 1 - x * x * (3 - 2 * x);
    /* Stalks thin across their width, retaining their entire length until
       they have zero area. Use their full reach throughout that fade. */
    f32 stalk = distance_m < TREE_STALK_FADE_END_M ? 1.0f : 0.0f;
    return fmaxf(level->scaled[0] + level->fixed[0], fmaxf(stamen * level->scaled[1] + level->fixed[1],
                                                           stalk * level->scaled[2] + level->fixed[2]));
}
