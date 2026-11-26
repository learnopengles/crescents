#include "core/assert.h"
#include "core/log.h"
#include "graphics/shadow.h"
#include "world/garden.h"
#include "world/life.h"

#include <math.h>
#include <string.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"
#include "graphics/shader_life.h"

/* The garden's animals (world/life.h): meshes built here
   once in the animal's own frame (metres; +z the head, +y the back), and
   the bees' nest entrance; all in one vertex and one u16 index buffer. Each
   frame the poses go up as uniforms (shaders/life.glsl), with the wind and
   the tree's pose texture for those sitting on what it moves. The bodies are drawn
   instanced and opaque, then the wing blur and pile are blended, then the
   fireflies' flashes as point sources. They cast no shadows. */

#define MAX_VERTICES 12000
#define MAX_INDICES  30000
#define MM           0.001f

/* Parts, as shaders/life.glsl's life_parts. */
enum {
    BEE_HEAD = 0, BEE_THORAX = 1, BEE_ABDOMEN = 2, BEE_LEG = 3, BEE_ANTENNA = 4, BEE_WING = 5, BEE_BLUR = 6, BEE_THORAX_HAIR = 7, BEE_ABDOMEN_HAIR = 8, BEE_EYE = 9,
    FLY_BODY = 10, FLY_ANTENNA = 11, FLY_FOREWING = 12, FLY_HINDWING = 13, FLY_LEG = 14, FLY_HAIR = 15,
    FF_PRONOTUM = 20, FF_ELYTRA = 21, FF_ABDOMEN = 22, FF_HEAD = 23, FF_LEG = 24, FF_BLUR = 25, FF_LANTERN = 26, FF_FLASH = 27,
    NEST = 30, NEST_GRASS = 31,
};
/* The butterfly's wing hinge (life.glsl FLY_HINGE). */
#define FLY_HINGE_X (0.7f * MM)
#define FLY_HINGE_Y (0.9f * MM)

/* What each draw takes from the index buffer. */
enum { RANGE_BEE, RANGE_BEE_WINGS, RANGE_FLY, RANGE_FIREFLY, RANGE_ABDOMEN, RANGE_DISPLAY, RANGE_FIREFLY_WINGS, RANGE_FLASH, RANGE_NEST, RANGE_COUNT };

typedef struct {
    tree_element_vertex_t *v;
    u16                   *i;
    u32                    nv, ni;
} mesh_t;

static struct {
    life_sites_t sites;
    sg_buffer    vbo, ibo;
    u32          first[RANGE_COUNT], count[RANGE_COUNT];
    sg_shader    shd;
    sg_pipeline  pip, wing_pip;
    f32          lantern_luminance; /* cd/m^2 at a flash's peak (world/life.h) */
    f32          lantern_mesh_luminance;
    f32          lantern_rgb[3]; /* linear Rec.2020 of unit luminance */
    life_vs_params_t vs;         /* persistent: over the web stack budget */
    bool         initialized;
} lf;

/* ---- mesh building -------------------------------------------------------------- */

static u16 vertex(mesh_t *m, fvec3 p, fvec3 n, u32 part, f32 a, f32 b) {
    ASSERT(m->nv < MAX_VERTICES);
    m->v[m->nv] = (tree_element_vertex_t){ { p.x, p.y, p.z }, { n.x, n.y, n.z }, { (f32)part + 0.9f * a, b } };
    return (u16)m->nv++;
}

static void triangle(mesh_t *m, u16 a, u16 b, u16 c) {
    ASSERT(m->ni + 3 <= MAX_INDICES);
    m->i[m->ni++] = a;
    m->i[m->ni++] = b;
    m->i[m->ni++] = c;
}

/* The left and right surfaces need opposite triangle winding. */
static void mirrored_quad(mesh_t *m, u16 a, u16 b, f32 side) {
    if (side > 0) {
        triangle(m, a, a + 1, b + 1);
        triangle(m, a, b + 1, b);
    } else {
        triangle(m, a, b + 1, a + 1);
        triangle(m, a, b, b + 1);
    }
}

static fvec3 mm3(f32 x, f32 y, f32 z) {
    return (fvec3){ x * MM, y * MM, z * MM };
}

/* Turns v about +x by `pitch` radians (+: the +z end up). */
static fvec3 pitch_x(fvec3 v, f32 pitch) {
    f32 c = cosf(pitch), s = sinf(pitch);
    return (fvec3){ v.x, v.y * c + v.z * s, -v.y * s + v.z * c };
}

/* An ellipsoid of radii r (along x, y, z) about c, its long axis along z
   pitched by `pitch`; rings run from its front (+z) to its back. */
static void ellipsoid(mesh_t *m, fvec3 c, fvec3 r, f32 pitch, u32 part, u32 rings, u32 segments) {
    u16 first = (u16)m->nv;
    for (u32 i = 0; i <= rings; i++) {
        f32 t = PI_F32 * (f32)i / (f32)rings;
        for (u32 j = 0; j < segments; j++) {
            f32 f = 2.0f * PI_F32 * (f32)j / (f32)segments;
            fvec3 u = {sinf(t) * cosf(f), sinf(t) * sinf(f), cosf(t)};
            fvec3 p = {r.x * u.x, r.y * u.y, r.z * u.z};
            fvec3 n = fvec3_normalize((fvec3){u.x / r.x, u.y / r.y, u.z / r.z});
            f32 dorsal = 0.0f, edge = 0.0f;
            if (part == FF_ELYTRA || part == FF_PRONOTUM) {
                dorsal = fabsf(cosf(f));
                edge = (1 - u.z) * 0.5f;
            }
            vertex(m, fvec3_add(c, pitch_x(p, pitch)), pitch_x(n, pitch), part, dorsal, edge);
        }
    }
    for (u32 i = 0; i < rings; i++)
        for (u32 j = 0; j < segments; j++) {
            u16 a = (u16)(first + i * segments + j), b = (u16)(first + i * segments + (j + 1) % segments);
            if (i > 0)
                triangle(m, a, (u16)(b + segments), b);
            if (i + 1 < rings)
                triangle(m, a, (u16)(a + segments), (u16)(b + segments));
        }
}

/* A tube along the polyline p[0..n), radius in mm at each joint, `sides` round. */
static void tube(mesh_t *m, const fvec3 *p, u32 n, const f32 *radius, u32 sides, u32 part) {
    u16 first = (u16)m->nv;
    fvec3 axis = fvec3_normalize(fvec3_sub(p[n - 1], p[0]));
    fvec3 ref = fabsf(axis.y) < 0.85f ? (fvec3){0, 1, 0} : (fvec3){1, 0, 0};
    f32 distance_mm = 0.0f;
    for (u32 i = 0; i < n; i++) {
        fvec3 d = fvec3_normalize(fvec3_sub(p[i + 1 < n ? i + 1 : i], p[i > 0 ? i - 1 : i]));
        fvec3 a = fvec3_normalize(fvec3_cross(d, ref));
        fvec3 b = fvec3_cross(d, a);
        f32 r = radius[i] * MM;
        if (i > 0) {
            fvec3 segment = fvec3_sub(p[i], p[i - 1]);
            distance_mm += fvec3_length(segment) / MM;
        }
        for (u32 s = 0; s < sides; s++) {
            f32 f = 2.0f * PI_F32 * (f32)s / (f32)sides;
            fvec3 o = fvec3_add(fvec3_scale(a, cosf(f)), fvec3_scale(b, sinf(f)));
            vertex(m, fvec3_add(p[i], fvec3_scale(o, r)), o, part, (f32)i / (f32)(n - 1), distance_mm);
        }
    }
    for (u32 i = 0; i + 1 < n; i++)
        for (u32 s = 0; s < sides; s++) {
            u16 a = (u16)(first + i * sides + s), b = (u16)(first + i * sides + (s + 1) % sides);
            triangle(m, a, b, (u16)(b + sides)); /* counter-clockwise from outside */
            triangle(m, a, (u16)(b + sides), (u16)(a + sides));
        }
}

/* A thin, cambered azure wing. Landmarks go clockwise from the root around
   vein ends in plan (span, forward in mm). A periodic cubic passes through
   them. The shallow hollows between vein ends soften the outer margin.
   uv carries the perimeter coordinate and the distance inside its tangent. */
static void azure_wing(mesh_t *m, f32 side, bool fore) {
    enum { LANDMARKS = 12, STEPS = 4, AROUND = LANDMARKS * STEPS, RINGS = 5 };
    static const f32 outline[2][LANDMARKS][2] = {
        { /* Hindwing */
            {0.1f,-0.8f}, {2.4f,-0.3f}, {5.5f,-0.5f}, {8.0f,-1.3f}, {9.5f,-3.1f}, {9.9f,-5.0f},
            {9.3f,-7.0f}, {8.1f,-8.7f}, {6.4f,-9.9f}, {4.4f,-10.4f}, {2.4f,-9.7f}, {1.0f,-7.0f}
        },
        { /* Forewing */
            {0.1f,0.1f}, {3.0f,0.9f}, {7.4f,1.5f}, {11.4f,1.7f}, {13.1f,1.2f}, {13.15f,-0.5f},
            {12.6f,-2.25f}, {11.7f,-3.9f}, {10.5f,-5.4f}, {8.9f,-6.5f}, {6.1f,-5.0f}, {2.8f,-2.8f}
        }
    };
    const f32 (*rim)[2] = outline[fore];
    f32 cx = fore ? 5.6f : 4.3f, cz = fore ? -1.6f : -4.5f;
    u16 first = (u16)m->nv;
    for (u32 j = 0; j <= AROUND; j++) {
        u32 k = j / STEPS % LANDMARKS;
        f32 t = (f32)(j % STEPS) / STEPS, pos[2], tangent[2];
        for (u32 d = 0; d < 2; d++) {
            f32 a = rim[(k + LANDMARKS - 1) % LANDMARKS][d], b = rim[k][d];
            f32 c = rim[(k + 1) % LANDMARKS][d], e = rim[(k + 2) % LANDMARKS][d];
            f32 v = (c - a) * 0.5f, u = (e - b) * 0.5f, q = 3 * (c - b) - 2 * v - u, r = 2 * (b - c) + v + u;
            pos[d] = b + t * (v + t * (q + t * r));
            tangent[d] = v + t * (2 * q + 3 * t * r);
        }
        fvec3 out = fvec3_normalize((fvec3){-tangent[1], 0, tangent[0]});
        f32 scallop = k >= 4 && k <= 9 ? (fore ? 0.07f : 0.12f) * sinf(PI_F32 * t) * sinf(PI_F32 * t) : 0;
        f32 dx = pos[0] - cx - out.x * scallop, dz = pos[1] - cz - out.z * scallop;
        for (u32 i = 0; i <= RINGS; i++) {
            f32 u = (f32)i / RINGS, x = cx + u * dx, z = cz + u * dz;
            /* Both wings follow the same curved sheet through the overlap. */
            f32 h = 0.12f * x - 0.009f * x * x - 0.012f * z * z + (fore ? 0.08f : -0.08f);
            fvec3 n = fvec3_normalize((fvec3){side * (0.018f * x - 0.12f), 1, 0.024f * z});
            vertex(m, mm3(side * (FLY_HINGE_X / MM + x), FLY_HINGE_Y / MM + h, z), n, fore ? FLY_FOREWING : FLY_HINDWING,
                   (f32)j / AROUND, (1 - u) * (dx * out.x + dz * out.z));
        }
    }
    for (u32 j = 0; j < AROUND; j++)
        for (u32 i = 0; i < RINGS; i++) {
            u16 a = (u16)(first + j * (RINGS + 1) + i), b = (u16)(a + RINGS + 1);
            if (side > 0) {
                triangle(m, a, a + 1, b + 1);
                if (i)
                    triangle(m, a, b + 1, b);
            } else {
                triangle(m, a, b + 1, a + 1);
                if (i)
                    triangle(m, a, b, b + 1);
            }
        }
}

/* Short tapered guard hairs in pairs. The golden-angle distribution covers
   the ellipsoid without latitude bands. Each tip is swept aft. */
static void coat(mesh_t *m, fvec3 c, fvec3 r, f32 pitch, f32 length_mm, u32 groups, u32 part) {
    for (u32 i = 0; i < groups; i++) {
        f32 z = 1.0f - 2.0f * ((f32)i + 0.5f) / groups, xy = sqrtf(1.0f - z * z);
        f32 phi = (f32)i * 2.39996323f + 0.19f * sinf((f32)i * 7.1f);
        fvec3 u = {xy * cosf(phi), xy * sinf(phi), z};
        fvec3 root = fvec3_add(c, pitch_x((fvec3){r.x * u.x, r.y * u.y, r.z * u.z}, pitch));
        if (part == BEE_THORAX_HAIR && root.y > 2.8f * MM && hypotf(root.x, root.z - 2.3f * MM) < 1.55f * MM)
            continue;
        fvec3 n = pitch_x(fvec3_normalize((fvec3){u.x / r.x, u.y / r.y, u.z / r.z}), pitch);
        fvec3 side = {-sinf(phi), cosf(phi), 0};
        fvec3 axis = fvec3_add(fvec3_scale(n, 0.87f), (fvec3){0, 0, -0.53f});
        axis = fvec3_add(axis, fvec3_scale(side, 0.19f * sinf(1.7f * i)));
        f32 len = length_mm * MM * (0.76f + 0.24f * cosf((f32)i * 5.3f));
        for (int j = -1; j <= 1; j += 2) {
            fvec3 base = fvec3_add(root, fvec3_scale(side, j * 0.080f * len));
            fvec3 width = fvec3_scale(side, 0.085f * len);
            fvec3 tip = fvec3_add(base, fvec3_scale(fvec3_add(axis, fvec3_scale(side, j * 0.22f)), len));
            /* v_uv.y: root to tip. Normals follow the coat envelope. */
            u16 a = vertex(m, fvec3_sub(base, width), n, part, 0, 0);
            vertex(m, fvec3_add(base, width), n, part, 0, 0);
            vertex(m, tip, n, part, 0, 1);
            triangle(m, a, a + 1, a + 2);
        }
    }
}

/* A wing's blur: the sector it sweeps, from `back` to `front` radians about
   its base (0 straight out to the side), in the plane through the side
   axis and `forward`; uv: share of the stroke and of the span. */
static void blur_fan(mesh_t *m, fvec3 base, f32 side, fvec3 forward, f32 radius, f32 back, f32 front, u32 part) {
    enum { STEPS = 14, RINGS = 4 };
    fvec3 out = { side, 0, 0 }, n = fvec3_normalize(fvec3_cross(forward, out));
    u16 first = (u16)m->nv;
    for (u32 i = 0; i <= STEPS; i++)
        for (u32 k = 0; k <= RINGS; k++) {
            f32 a = back + (front - back) * (f32)i / STEPS, r = radius * (f32)k / RINGS;
            fvec3 d = fvec3_add(fvec3_scale(out, cosf(a)), fvec3_scale(forward, sinf(a)));
            vertex(m, fvec3_add(base, fvec3_scale(d, r)), n, part, (f32)i / STEPS * 0.999f, (f32)k / RINGS);
        }
    for (u32 i = 0; i < STEPS; i++)
        for (u32 k = 0; k < RINGS; k++) {
            u16 a = (u16)(first + i * (RINGS + 1) + k), b = (u16)(a + RINGS + 1);
            triangle(m, a, b, (u16)(b + 1));
            triangle(m, a, (u16)(b + 1), (u16)(a + 1));
        }
}

/* A bee's folded forewing over its back: a strip from the base back along
   the abdomen; uv: across it, along it. */
static void folded_wing(mesh_t *m, f32 side) {
    /* A slightly tented membrane, narrow at the hinge, broadest towards
       the stigma. Its outer edge drops away around the abdomen. */
    enum { ROWS = 14, ACROSS = 4 };
    u16 first = (u16)m->nv;
    for (u32 i = 0; i <= ROWS; i++) {
        f32 t = 0.5f - 0.5f * cosf(PI_F32 * (f32)i / ROWS);
        f32 half_width = 0.05f + 1.92f * sqrtf(fmaxf(0, sinf(PI_F32 * t))) * (0.66f + 0.50f * t);
        for (u32 j = 0; j <= ACROSS; j++) {
            f32 u = (f32)j / ACROSS, w = 2 * u - 1;
            f32 x = 2.30f - 2.0f * t + half_width * w;
            f32 y = 4.38f - 1.85f * t - 0.38f * w * half_width - 0.16f * w * w * half_width + side * 0.09f * t;
            fvec3 n = fvec3_normalize((fvec3){side * (0.38f + 0.32f * w), 1, -0.15f});
            vertex(m, mm3(side * x, y, 1.0f - 11.8f * t), n, BEE_WING, u, t);
        }
    }
    for (u32 i = 0; i < ROWS; i++)
        for (u32 j = 0; j < ACROSS; j++) {
            u16 a = (u16)(first + i * (ACROSS + 1) + j), b = (u16)(a + ACROSS + 1);
            mirrored_quad(m, a, b, side);
        }
}

static void bee(mesh_t *m) {
    /* A queen, 19 mm: head, thorax, abdomen (life.c). */
    ellipsoid(m, mm3(0, -1.1f, 7.2f), mm3(2.3f, 2.5f, 1.7f), -0.45f, BEE_HEAD, 8, 12);
    ellipsoid(m, mm3(0, 0.3f, 2.4f), mm3(4.3f, 4.0f, 4.0f), 0.0f, BEE_THORAX, 10, 14);
    ellipsoid(m, mm3(0, -0.9f, -5.0f), mm3(4.2f, 3.7f, 5.3f), 0.12f, BEE_ABDOMEN, 12, 14);
    for (int s = -1; s <= 1; s += 2) {
        f32 x = (f32)s;
        ellipsoid(m, mm3(x * 1.68f, -0.55f, 7.65f), mm3(0.87f, 1.6f, 0.93f), -0.40f, BEE_EYE, 9, 12);
        for (int l = 0; l < 3; l++) {
            f32 z = 3.65f - 1.60f * l, back = (f32)l - 1, reach = 1.0f + 0.11f * l;
            fvec3 hip = mm3(x * 1.45f, -2.2f, z), knee = mm3(x * 3.55f * reach, -3.15f, z + 0.35f - 1.25f * back);
            fvec3 ankle = mm3(x * 3.75f * reach, -5.1f, z - 0.2f - 2.5f * back);
            fvec3 toe = mm3(x * 4.5f * reach, -5.65f, z + 0.65f - 3.3f * back);
            fvec3 p[7] = {hip,   fvec3_scale(fvec3_add(hip, knee), 0.5f),
                          knee,  fvec3_add(knee, fvec3_scale(fvec3_sub(ankle, knee), 0.74f)),
                          ankle, fvec3_scale(fvec3_add(ankle, toe), 0.5f),
                          toe};
            u16 first = (u16)m->nv;
            tube(m, p, 7, (f32[]){0.23f, 0.42f, 0.21f, l == 2 ? 0.66f : 0.32f, 0.19f, 0.16f, 0.065f}, 6, BEE_LEG);
            if (l == 2) {
                for (u32 j = 0; j < 6; j++) {
                    tree_element_vertex_t *broad = &m->v[first + 3 * 6 + j];
                    broad->pos[0] = p[3].x + (broad->pos[0] - p[3].x) * 0.58f;
                    broad->normal[0] /= 0.58f;
                }
            }
            /* Setae line the tibia; the hind pair have a long comb on
               both lips of the otherwise bare pollen basket. */
            u32 teeth = l == 2 ? 10 : 4;
            for (u32 j = 0; j < teeth; j++) {
                f32 t = (j + 0.5f) / teeth;
                fvec3 centre = fvec3_add(knee, fvec3_scale(fvec3_sub(ankle, knee), t));
                fvec3 d = fvec3_normalize(fvec3_sub(ankle, knee)), normal = {x, 0, 0};
                fvec3 across = fvec3_normalize(fvec3_cross(d, normal));
                f32 r = (l == 2 ? 0.58f : 0.28f) * MM * sinf(PI_F32 * t);
                for (int sign = -1; sign <= 1; sign += 2) {
                    fvec3 base = fvec3_add(centre, fvec3_scale(across, sign * r));
                    fvec3 tip = fvec3_add(base, fvec3_add(fvec3_scale(across, sign * (l == 2 ? 0.55f : 0.27f) * MM),
                                                          fvec3_scale(d, 0.42f * MM)));
                    u16 v = vertex(m, fvec3_sub(base, fvec3_scale(d, 0.055f * MM)), normal, BEE_LEG, 0, 0);
                    vertex(m, fvec3_add(base, fvec3_scale(d, 0.055f * MM)), normal, BEE_LEG, 0, 0);
                    vertex(m, tip, normal, BEE_LEG, 0, 0);
                    triangle(m, v, v + 1, v + 2);
                }
            }
        }
        fvec3 a[4] = {mm3(x * 0.7f, 0.0f, 8.6f), mm3(x * 1.0f, 1.6f, 9.4f), mm3(x * 2.0f, 2.0f, 11.0f),
                      mm3(x * 2.7f, 1.3f, 12.2f)};
        tube(m, a, 4, (f32[]){0.20f, 0.16f, 0.17f, 0.10f}, 5, BEE_ANTENNA);
    }
}

static void bee_wings(mesh_t *m) {
    coat(m, mm3(0, 0.3f, 2.4f), mm3(4.3f, 4.0f, 4.0f), 0, 1.08f, 370, BEE_THORAX_HAIR);
    coat(m, mm3(0, -0.9f, -5.0f), mm3(4.2f, 3.7f, 5.3f), 0.12f, 0.84f, 300, BEE_ABDOMEN_HAIR);
    folded_wing(m, 1.0f);
    folded_wing(m, -1.0f);
    /* Stroke plane level when the body leans head-up by 35 degrees. */
    fvec3 forward = {0.0f, -sinf(0.61f), cosf(0.61f)};
    for (int s = -1; s <= 1; s += 2)
        blur_fan(m, mm3((f32)s * 1.6f, 2.9f, 1.6f), (f32)s, forward, 13.0f * MM, -0.95f, 1.10f, BEE_BLUR);
}

static void butterfly(mesh_t *m) {
    ellipsoid(m, mm3(0, 0, 1.2f), mm3(1.1f, 1.2f, 2.1f), 0.0f, FLY_BODY, 8, 10);
    ellipsoid(m, mm3(0, 0.15f, 3.7f), mm3(0.9f, 0.9f, 0.85f), 0.0f, FLY_BODY, 6, 8);
    ellipsoid(m, mm3(0, -0.35f, -3.4f), mm3(0.8f, 0.85f, 3.6f), 0.08f, FLY_BODY, 10, 8);
    coat(m, mm3(0, 0, 1.2f), mm3(1.1f, 1.2f, 2.1f), 0, 0.64f, 124, FLY_HAIR);
    coat(m, mm3(0, -0.35f, -3.4f), mm3(0.8f, 0.85f, 3.6f), 0.08f, 0.36f, 76, FLY_HAIR);
    for (int s = -1; s <= 1; s += 2) {
        f32 x = (f32)s;
        fvec3 a[3] = {mm3(x * 0.35f, 0.7f, 4.2f), mm3(x * 1.4f, 1.6f, 8.0f), mm3(x * 2.0f, 2.1f, 10.4f)};
        tube(m, a, 3, (f32[]){0.13f, 0.11f, 0.10f}, 5, FLY_ANTENNA);
        fvec3 club[3] = {a[2], mm3(x * 2.08f, 2.16f, 10.76f), mm3(x * 2.12f, 2.2f, 11.0f)};
        tube(m, club, 3, (f32[]){0.13f, 0.23f, 0.07f}, 6, FLY_ANTENNA);
        for (int l = 0; l < 3; l++) {
            f32 z = 2.2f - 1.2f * (f32)l, back = (f32)l - 1.0f;
            fvec3 p[3] = {mm3(x * 0.6f, -0.9f, z), mm3(x * 2.4f, -1.8f, z + 0.8f - 1.0f * back),
                          mm3(x * 2.9f, -3.6f, z + 0.4f - 2.2f * back)};
            tube(m, p, 3, (f32[]){0.15f, 0.13f, 0.06f}, 5, FLY_LEG);
        }
        azure_wing(m, x, false);
        azure_wing(m, x, true);
    }
}

/* Dorsal plates. Width varies along the elytra, with square shoulders
   and rounded tips. Each half has its own curved surface at the suture.
   The shield flares aft and arches over the head. Coordinates in mm. */
static void firefly_plate(mesh_t *m, bool shield, f32 side) {
    enum { ACROSS = 7 };
    u32 rows = shield ? 10 : 16;
    const f32 at[3] = LIFE_LANTERN_AT_MM, r[3] = LIFE_LANTERN_RADII_MM;
    u16 first = (u16)m->nv;
    for (u32 i = 0; i <= rows; i++) {
        f32 t = (f32)i / rows, z = shield ? 6.22f - 3.75f * t : 3.15f + (at[2] - 3.15f) * t;
        f32 width = shield ? 2.35f * (0.26f + 0.74f * sqrtf(t * (2 - t))) * (1 - 0.13f * t * t * t * t)
                           : 1.82f + 0.58f * sinf(PI_F32 * powf(t, 0.66f));
        f32 join = shield ? 0.0f : fmaxf(0, (t - 0.82f) / 0.18f);
        f32 q = (z - at[2]) / r[2], section = sqrtf(fmaxf(0, 1 - q * q));
        width += join * (r[0] - width);
        for (u32 j = 0; j <= ACROSS; j++) {
            f32 u = (f32)j / ACROSS, x = side * width * u;
            f32 dome = 1 - u * u, hump = shield ? 0 : 0.30f * sinf(PI_F32 * u);
            f32 y = -0.24f + (shield ? 0.35f + 0.12f * t : 0.15f) * (1 - u) +
                    ((shield ? 1.16f : 1.48f) * dome + hump) * width / 2.4f;
            y += join * (at[1] + r[1] * section * sqrtf(dome) - y);
            vertex(m, mm3(x, y, z), (fvec3){0, 1, 0}, shield ? FF_PRONOTUM : FF_ELYTRA, u, t);
        }
    }
    for (u32 i = 0; i <= rows; i++)
        for (u32 j = 0; j <= ACROSS; j++) {
            u16 a = (u16)(first + i * (ACROSS + 1) + j), b = (u16)(a + ACROSS + 1);
            tree_element_vertex_t *v = &m->v[a];
            const f32 *left = m->v[a - (j > 0)].pos, *right = m->v[a + (j < ACROSS)].pos;
            const f32 *front = m->v[a - (i > 0) * (ACROSS + 1)].pos, *back = m->v[a + (i < rows) * (ACROSS + 1)].pos;
            fvec3 across = {right[0] - left[0], right[1] - left[1], right[2] - left[2]};
            fvec3 along = {back[0] - front[0], back[1] - front[1], back[2] - front[2]};
            fvec3 n = fvec3_scale(fvec3_normalize(fvec3_cross(across, along)), side);
            v->normal[0] = n.x;
            v->normal[1] = n.y;
            v->normal[2] = n.z;
            if (i == rows || j == ACROSS)
                continue;
            mirrored_quad(m, a, b, side);
        }
}

static void firefly_legs(mesh_t *m, f32 x, bool displaying) {
    for (int l = 0; l < 3; l++) {
        f32 z = 3.4f - 1.6f * (f32)l, back = (f32)l - 1.0f;
        fvec3 p[3] = {mm3(x * 1.0f, -1.1f, z), mm3(x * 3.1f, -1.4f, z + 0.6f - 1.0f * back),
                      mm3(x * 3.6f, -2.4f, z + 0.2f - 2.0f * back)};
        if (displaying)
            tube(m, p, 3, (f32[]){0.20f, 0.17f, 0.14f}, 3, FF_LEG);
        else
            tube(m, p, 3, (f32[]){0.32f, 0.24f, 0.09f}, 6, FF_LEG);
    }
}

static void firefly(mesh_t *m) {
    /* Pyractomena borealis, 14 mm, a third as wide (photographs). */
    ellipsoid(m, mm3(0, -0.05f, 6.05f), mm3(1.02f, 0.77f, 0.85f), 0, FF_HEAD, 7, 10);
    for (int s = -1; s <= 1; s += 2) {
        f32 x = (f32)s;
        firefly_plate(m, true, x);
        firefly_plate(m, false, x);
        /* Each flagellomere widens before its narrow articulation. */
        fvec3 feeler[17];
        f32 radius[17];
        for (u32 i = 0; i < 17; i++) {
            f32 t = (f32)i / 16;
            feeler[i] = mm3(x * (0.55f + 1.15f * t + 0.90f * t * t), 0.05f + 0.66f * sinf(PI_F32 * t), 6.5f + 3.9f * t);
            radius[i] = (i % 2 ? 0.22f : 0.14f) * (1 - 0.60f * t);
        }
        tube(m, feeler, 17, radius, 5, FF_LEG);
        firefly_legs(m, x, false);
    }
}

static void firefly_abdomen(mesh_t *m) {
    ellipsoid(m, mm3(0, -0.45f, -2.0f), mm3(2.0f, 1.1f, 4.6f), 0, FF_ABDOMEN, 9, 10);
    /* The lantern (world/life.h): up close it carries the flash. */
    const f32 at[3] = LIFE_LANTERN_AT_MM, r[3] = LIFE_LANTERN_RADII_MM;
    fvec3 center = mm3(at[0], at[1], at[2]), radii = mm3(r[0], r[1], r[2]);
    u16 first = (u16)m->nv;
    for (u32 i = 0; i < LIFE_LANTERN_VERTICES; i++) {
        fvec3 p = life_lantern_vertex(i), d = fvec3_sub(p, center);
        fvec3 u = { d.x / radii.x, d.y / radii.y, d.z / radii.z };
        fvec3 n = fvec3_normalize((fvec3){ u.x / radii.x, u.y / radii.y, u.z / radii.z });
        f32 edge = r[0] * (sqrtf(u.x * u.x + u.y * u.y) - fabsf(u.x));
        vertex(m, p, n, FF_LANTERN, 0.5f + 0.5f * u.y, edge);
    }
    for (u32 i = 0; i < LIFE_LANTERN_TRIANGLES; i++) {
        u16 tri[3];
        life_lantern_triangle(i, tri);
        triangle(m, (u16)(first + tri[0]), (u16)(first + tri[1]), (u16)(first + tri[2]));
    }
}

/* The original body that exposes the calibrated emitter during display.
   Even an additional millimetre of closed wing case occludes its surface
   at close range. The resting and display draws share the lantern indices. */
static void displaying_firefly(mesh_t *m) {
    ellipsoid(m, mm3(0, 0.45f, -1.2f), mm3(2.45f, 1.35f, 5.6f), 0, FF_ELYTRA, 9, 10);
    ellipsoid(m, mm3(0, 0.35f, 4.3f), mm3(2.5f, 1.0f, 2.4f), 0, FF_PRONOTUM, 6, 10);
    ellipsoid(m, mm3(0, -0.55f, 5.4f), mm3(0.95f, 0.85f, 1.0f), 0, FF_HEAD, 4, 6);
    for (int s = -1; s <= 1; s += 2) {
        f32 x = (f32)s;
        fvec3 a[3] = {mm3(x * 0.5f, -0.3f, 6.2f), mm3(x * 1.6f, 0.2f, 8.6f), mm3(x * 2.4f, 0.1f, 10.4f)};
        tube(m, a, 3, (f32[]){0.16f, 0.14f, 0.12f}, 3, FF_LEG);
        firefly_legs(m, x, true);
    }
}

static void firefly_wings(mesh_t *m) {
    fvec3 forward = { 0.0f, -sinf(0.5f), cosf(0.5f) };
    for (int s = -1; s <= 1; s += 2)
        blur_fan(m, mm3((f32)s * 1.4f, 1.6f, 1.6f), (f32)s, forward, 11.0f * MM, -0.9f, 0.9f, FF_BLUR);
}

/* A flash as a point source: a quad the vertex shader turns to face the
   eye and sizes to the sources' Gaussian (shaders/life.glsl). */
static void flash(mesh_t *m) {
    fvec3 n = { 0, 0, 1 };
    u16 a = vertex(m, (fvec3){ -1, -1, 0 }, n, FF_FLASH, 0, 0), b = vertex(m, (fvec3){ 1, -1, 0 }, n, FF_FLASH, 0, 0);
    u16 c = vertex(m, (fvec3){ 1, 1, 0 }, n, FF_FLASH, 0, 0), d = vertex(m, (fvec3){ -1, 1, 0 }, n, FF_FLASH, 0, 0);
    triangle(m, a, b, c);
    triangle(m, a, c, d);
}

/* The mouth of the bees' burrow, local +y up: a lip of thrown-out soil
   round a throat that goes dark within its first centimetre, and a few
   blades of grass over it. The garden's ground runs on under it (its mesh
   has no hole): the throat is laid just above it, and a bee that goes in
   passes below the ground's surface. */
static void nest(mesh_t *m) {
    /* Profile out from the middle (mm): the throat, its wall up to the lip
       of thrown-out soil, the lip's outer slope, the apron. */
    enum { RING = 8, AROUND = 24 };
    const f32 radius[RING] = { 0.0f, 3.5f, 5.0f, 7.0f, 9.0f, 12.0f, 17.0f, 24.0f };
    const f32 height[RING] = { 0.3f, 0.5f, 1.4f, 3.2f, 4.0f, 3.0f, 1.2f, -0.4f };
    u16 first = (u16)m->nv;
    for (u32 i = 0; i < RING; i++)
        for (u32 j = 0; j < AROUND; j++) {
            f32 a = 2.0f * PI_F32 * (f32)j / AROUND, wobble = 1.0f + 0.12f * sinf(3.0f * a + 1.3f) * (f32)(i > 2);
            fvec3 p = mm3(radius[i] * wobble * cosf(a), height[i], radius[i] * wobble * sinf(a));
            /* The normal from the profile's slope. */
            u32 lo = i > 0 ? i - 1 : 0, hi = i + 1 < RING ? i + 1 : i;
            f32 dr = radius[hi] - radius[lo], dh = height[hi] - height[lo];
            fvec3 n = fvec3_normalize((fvec3){ -dh * cosf(a), dr, -dh * sinf(a) });
            vertex(m, p, n, NEST, 0.0f, 0.0f);
        }
    for (u32 i = 0; i + 1 < RING; i++)
        for (u32 j = 0; j < AROUND; j++) {
            u16 a = (u16)(first + i * AROUND + j), b = (u16)(first + i * AROUND + (j + 1) % AROUND);
            triangle(m, a, (u16)(b + AROUND), b);
            triangle(m, a, (u16)(a + AROUND), (u16)(b + AROUND));
        }
    /* A few blades of the lawn leaning in over the mouth. */
    const f32 blade[4][4] = { /* root angle, root radius, length, lean */
        { 0.4f, 21.0f, 34.0f, 0.9f }, { 2.3f, 19.0f, 30.0f, 1.0f }, { 3.9f, 23.0f, 38.0f, 0.8f }, { 5.2f, 18.0f, 26.0f, 1.1f } };
    for (u32 k = 0; k < 4; k++) {
        f32 a = blade[k][0], r = blade[k][1], len = blade[k][2], lean = blade[k][3];
        fvec3 root = mm3(r * cosf(a), -0.5f, r * sinf(a)), in = { -cosf(a), 0.0f, -sinf(a) }, side = { -sinf(a), 0.0f, cosf(a) };
        u16 base = (u16)m->nv;
        for (u32 t = 0; t <= 3; t++) {
            f32 u = (f32)t / 3.0f, w = 0.9f * (1.0f - u) * MM, bend = lean * u;
            fvec3 axis = fvec3_add(fvec3_scale(in, sinf(bend)), (fvec3){ 0.0f, cosf(bend), 0.0f });
            fvec3 c = fvec3_add(root, fvec3_scale(fvec3_add(fvec3_scale(in, 1.0f - cosf(bend)), (fvec3){ 0.0f, sinf(bend), 0.0f }),
                                                  len * MM / fmaxf(lean, 0.1f)));
            fvec3 n = fvec3_normalize(fvec3_cross(side, axis));
            vertex(m, fvec3_sub(c, fvec3_scale(side, w)), n, NEST_GRASS, 0.0f, u);
            vertex(m, fvec3_add(c, fvec3_scale(side, w)), n, NEST_GRASS, 0.999f, u);
        }
        for (u32 t = 0; t < 3; t++) {
            u16 i0 = (u16)(base + 2 * t);
            triangle(m, i0, (u16)(i0 + 1), (u16)(i0 + 3));
            triangle(m, i0, (u16)(i0 + 3), (u16)(i0 + 2));
        }
    }
}

/* ---- lifecycle ------------------------------------------------------------------ */

size_t gfx_life_init(arena_t *scratch, const garden_t *g, const tree_t *tree) {
    ASSERT(!lf.initialized);
    size_t peak = life_sites_build(&lf.sites, g, tree, scratch);
    size_t mark = scratch->used;
    mesh_t m = { ARENA_NEW_N(scratch, tree_element_vertex_t, MAX_VERTICES), ARENA_NEW_N(scratch, u16, MAX_INDICES), 0, 0 };
    void (*build[RANGE_COUNT])(mesh_t *) = { bee, bee_wings, butterfly, firefly, firefly_abdomen, displaying_firefly, firefly_wings, flash, nest };
    for (u32 r = 0; r < RANGE_COUNT; r++) {
        lf.first[r] = m.ni;
        build[r](&m);
        lf.count[r] = m.ni - lf.first[r];
    }
    /* The shared abdomen and lantern lie between the two body ranges. */
    lf.count[RANGE_FIREFLY] += lf.count[RANGE_ABDOMEN];
    lf.first[RANGE_DISPLAY] = lf.first[RANGE_ABDOMEN];
    lf.count[RANGE_DISPLAY] += lf.count[RANGE_ABDOMEN];
    lf.lantern_luminance = life_lantern_luminance();
    lf.lantern_mesh_luminance = life_lantern_mesh_luminance();
    life_lantern_colour(lf.lantern_rgb);
    lf.vbo = gfx_buffer(m.v, m.nv * sizeof *m.v, false, "life-vertices");
    lf.ibo = gfx_buffer(m.i, m.ni * sizeof *m.i, true, "life-indices");
    log_event("life_init", "vertices=%u triangles bee=%u+%u butterfly=%u firefly_rest=%u display=%u wings=%u nest=%u lantern_cd_m2=%.0f "
              "flowers=%u perches=%u roosts=%u rests=%u wood=%u",
              m.nv, lf.count[RANGE_BEE] / 3, lf.count[RANGE_BEE_WINGS] / 3, lf.count[RANGE_FLY] / 3,
              lf.count[RANGE_FIREFLY] / 3, lf.count[RANGE_DISPLAY] / 3, lf.count[RANGE_FIREFLY_WINGS] / 3, lf.count[RANGE_NEST] / 3,
              (double)lf.lantern_luminance, lf.sites.flower_count, lf.sites.perch_count, lf.sites.roost_count,
              lf.sites.rest_count, lf.sites.wood_count);
    if (scratch->used > peak)
        peak = scratch->used;
    scratch->used = mark;

    sg_vertex_layout_state layout = { .buffers[0] = { .stride = sizeof(tree_element_vertex_t) } };
    layout.attrs[ATTR_life_position] = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3,
                                                               .offset = offsetof(tree_element_vertex_t, pos) };
    layout.attrs[ATTR_life_normal]   = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT3,
                                                               .offset = offsetof(tree_element_vertex_t, normal) };
    layout.attrs[ATTR_life_uv]       = (sg_vertex_attr_state){ .format = SG_VERTEXFORMAT_FLOAT2,
                                                               .offset = offsetof(tree_element_vertex_t, uv) };
    lf.shd = sg_make_shader(life_shader_desc(SG_BACKEND_WGPU));
    lf.pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader       = lf.shd,
        .layout       = layout,
        .index_type   = SG_INDEXTYPE_UINT16,
        .depth        = { .pixel_format = SG_PIXELFORMAT_DEPTH, .compare = SG_COMPAREFUNC_LESS_EQUAL,
                          .write_enabled = true },
        .color_count  = 2,
        .colors       = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
                          [1] = { .pixel_format = SG_PIXELFORMAT_R8 } },
        .sample_count = GFX_SCENE_SAMPLES,
        .cull_mode    = SG_CULLMODE_NONE, /* the wings are two-sided */
        .face_winding = SG_FACEWINDING_CCW,
        .label        = "life",
    });
    lf.wing_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader       = lf.shd,
        .layout       = layout,
        .index_type   = SG_INDEXTYPE_UINT16,
        .depth        = { .pixel_format = SG_PIXELFORMAT_DEPTH, .compare = SG_COMPAREFUNC_LESS_EQUAL },
        .color_count  = 2,
        /* Premultiplied over the scene; the scene's alpha (the glare's) and
           the sky mask untouched. */
        .colors       = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F,
                                  .write_mask   = SG_COLORMASK_RGB,
                                  .blend        = { .enabled        = true,
                                                    .src_factor_rgb = SG_BLENDFACTOR_ONE,
                                                    .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA } },
                          [1] = { .pixel_format = SG_PIXELFORMAT_R8, .write_mask = SG_COLORMASK_NONE } },
        .sample_count = GFX_SCENE_SAMPLES,
        .cull_mode    = SG_CULLMODE_NONE,
        .face_winding = SG_FACEWINDING_CCW,
        .label        = "life-wings",
    });
    lf.initialized = true;
    return peak;
}

const life_sites_t *gfx_life_sites(void) {
    ASSERT(lf.initialized);
    return &lf.sites;
}

static void pose_uniforms(u32 slot, const life_pose_t *p) {
    memcpy(lf.vs.poses[slot * (sizeof *p / sizeof lf.vs.poses[0])], p, sizeof *p);
}

/* One mesh range for `count` animals from pose `first` (the pipeline and
   bindings applied). */
static void draw_range(u32 range, u32 first, u32 count) {
    lf.vs.first[0] = (f32)first;
    sg_apply_uniforms(UB_life_vs_params, &SG_RANGE(lf.vs));
    sg_draw((int)lf.first[range], (int)lf.count[range], (int)count);
}

/* Pack in the same order as the body draws. The vertex shader collapses
   folded blur wings and dark flash quads to a point. */
static void draw_firefly_effect(u32 range, const life_pose_t *poses, const u8 order[LIFE_FIREFLIES]) {
    u32 count = 0;
    for (u32 i = 0; i < LIFE_FIREFLIES; i++) {
        const life_pose_t *p = &poses[order[i]];
        bool shown = range == RANGE_FLASH ? p->lantern > 0.0f : p->wings >= 0.5f;
        if (shown && p->scale != 0.0f)
            pose_uniforms(count++, p);
    }
    if (count)
        draw_range(range, 0, count);
}

void gfx_life_draw(const gfx_view_t *view, const life_pose_t *poses) {
    ASSERT(lf.initialized);
    if (poses == NULL)
        return;
    STATIC_ASSERT(sizeof lf.vs.poses == (LIFE_COUNT + 1) * sizeof(life_pose_t), "life.glsl's poses hold every animal and the nest");
    lf.vs.view_proj = view->view_proj;
    memcpy(lf.vs.wind, view->wind, sizeof lf.vs.wind);
    const u32 fireflies = LIFE_BEES + LIFE_BUTTERFLIES;
    u32 bees = 0;
    for (u32 i = 0; i < LIFE_BEES; i++) {
        if (poses[i].scale != 0.0f) /* in the nest the whole bee collapses to a point */
            pose_uniforms(bees++, &poses[i]);
    }
    for (u32 i = LIFE_BEES; i < fireflies; i++)
        pose_uniforms(i, &poses[i]);
    /* Pack the already computed poses by body shape. The blur and flash
       draws use this same order, so every pose keeps its own lantern. */
    u8 order[LIFE_FIREFLIES];
    u32 resting = 0, display = LIFE_FIREFLIES;
    for (u32 i = fireflies; i < LIFE_COUNT; i++) {
        u32 slot = poses[i].displaying != 0 ? --display : resting++;
        order[slot] = (u8)i;
        pose_uniforms(fireflies + slot, &poses[i]);
    }
    /* The nest: level on the ground, its mouth facing out. */
    const life_sites_t *s = &lf.sites;
    fvec3 out = s->nest_out, up = { 0, 1, 0 }, side = fvec3_cross(up, out);
    life_pose_t nest_pose = { .pos = { s->nest.x, s->nest.y, s->nest.z }, .scale = 1.0f };
    life_basis_quat(side, up, out, nest_pose.quat);
    pose_uniforms(LIFE_COUNT, &nest_pose);

    /* The lantern for the shader's flash: its frame and radii (metres), the
       scene's pixel and the sources' sigma (radians), its luminance at a
       flash's peak (kcd/m^2) and colour of unit luminance. */
    const f32 at[3] = LIFE_LANTERN_AT_MM, r[3] = LIFE_LANTERN_RADII_MM;
    f32 sigma = GFX_SOURCE_SIGMA_PX * view->pixel_rad;
    memcpy(lf.vs.eye, (f32[4]){ view->eye.x, view->eye.y, view->eye.z, sigma }, sizeof lf.vs.eye);
    memcpy(lf.vs.lamp_at, (f32[4]){ at[0] * MM, at[1] * MM, at[2] * MM, view->pixel_rad }, sizeof lf.vs.lamp_at);
    memcpy(lf.vs.lamp_radii, (f32[4]){ r[0] * MM, r[1] * MM, r[2] * MM, lf.lantern_luminance / 1000.0f },
           sizeof lf.vs.lamp_radii);
    const gfx_sun_map_t  *props  = sun_map_props();
    const gfx_receiver_t *ground = shadow_receiver(GFX_RECEIVER_GROUND);
    life_fs_params_t fs = {
        .prop_view_proj = props->view_proj,
        .sun            = { view->sun.x, view->sun.y, view->sun.z, 0.0f },
        .prop_map       = { props->params[0], props->params[1], props->params[2], props->params[3] },
        .ground         = { ground->u[0], shadow_history_scale(), 0.0f, 0.0f },
        .eye            = { view->eye.x, view->eye.y, view->eye.z, sigma },
        .lantern        = { lf.lantern_rgb[0], lf.lantern_rgb[1], lf.lantern_rgb[2], lf.lantern_mesh_luminance / 1000.0f },
    };
    sg_bindings b = {
        .vertex_buffers[0] = lf.vbo,
        .index_buffer      = lf.ibo,
        .views    = { [VIEW_cover_tex] = gfx_garden_cover(), [VIEW_ground_tex] = ground->history, [VIEW_frame_tex] = view->frame_tex,
                      [VIEW_sun_map_tex] = props->view },
        .samplers = { [SMP_history_smp] = view->linear_smp, [SMP_frame_smp] = view->linear_smp, [SMP_sun_map_smp] = props->smp },
    };
    gfx_tree_pose(&b.views[VIEW_pose_tex], &b.samplers[SMP_pose_smp]);
    sg_apply_pipeline(lf.pip);
    sg_apply_bindings(&b);
    sg_apply_uniforms(UB_life_fs_params, &SG_RANGE(fs));
    if (bees)
        draw_range(RANGE_BEE, 0, bees);
    draw_range(RANGE_FLY, LIFE_BEES, LIFE_BUTTERFLIES);
    if (resting)
        draw_range(RANGE_FIREFLY, fireflies, resting);
    if (display < LIFE_FIREFLIES)
        draw_range(RANGE_DISPLAY, fireflies + display, LIFE_FIREFLIES - display);
    draw_range(RANGE_NEST, LIFE_COUNT, 1);
    sg_apply_pipeline(lf.wing_pip);
    sg_apply_bindings(&b);
    sg_apply_uniforms(UB_life_fs_params, &SG_RANGE(fs));
    if (bees)
        draw_range(RANGE_BEE_WINGS, 0, bees);
    draw_firefly_effect(RANGE_FIREFLY_WINGS, poses, order);
    /* Flashes too small to resolve: additive (alpha 0 in this blend), tested
       against the scene's depth, the sky mask untouched, as the sky's point
       sources are drawn. */
    draw_firefly_effect(RANGE_FLASH, poses, order);
}

void gfx_life_shutdown(void) {
    if (!lf.initialized)
        return;
    sg_destroy_pipeline(lf.wing_pip);
    sg_destroy_pipeline(lf.pip);
    sg_destroy_shader(lf.shd);
    sg_destroy_buffer(lf.ibo);
    sg_destroy_buffer(lf.vbo);
    lf.initialized = false;
}
