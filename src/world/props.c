#include "world/garden.h"
#include "core/random.h"
#ifdef CRESCENTS_DEBUG
#include "world/test_scene.h"
#endif
#include "core/math.h"

#include <math.h>
#include <string.h>

/* Dimensions are metres. The cross-section of a slat or a casting is a
   rounded rectangle; its flat faces meet the arcs with identical normals. */
#define SEAT_SLATS          4u
#define SEAT_WIDTH_M        0.095f
#define SEAT_THICK_M        0.028f
#define SLAT_GAP_M          0.020f
#define BACK_SLATS          4u
#define BACK_HEIGHT_M       0.09662295f /* rounded wood edges at y = 0.465 and 0.86 */
#define BACK_THICK_M        0.022f
#define BACK_GAP_M          0.006f
#define BACK_LOW_LEAN_RAD   (17.0f * PI_F32 / 180.0f)
#define BACK_TOP_LEAN_RAD   (11.0f * PI_F32 / 180.0f)
#define BACK_CURVATURE      ((BACK_TOP_LEAN_RAD - BACK_LOW_LEAN_RAD) / \
                            ((BACK_SLATS - 1) * (BACK_HEIGHT_M + BACK_GAP_M)))
#define BACK_FRONT_GAP_M    0.020f
#define WOOD_ROUND_M        0.006f
#define WOOD_U_OFFSET_M     1.5f
#define FRAME_INSET_M       0.012f
#define BAR_WIDTH_M         0.040f
#define CAST_ROUND_FRACTION 0.35f
#define CURVE_ERROR_M       0.00015f /* reserve half of the 0.3 mm chord budget */
#define BOLT_RADIUS_M       0.005f /* a coach bolt's dome head, 10 mm across */
#define BOLT_HEIGHT_M       0.0035f
#define PAD_LENGTH_M        0.13f  /* a stone pad under each cast foot, along x */
#define PAD_WIDTH_M         0.09f
#define PAD_TOP_M           0.006f /* proud of the gravel */
#define PAD_DEPTH_M         0.035f /* set into it */
/* A boulder is weathered fieldstone: a rounded mass, lumpy at three scales
   (shares of its size), its sides upright where it meets the ground so it
   sits in the ground rather than on it, with one or two fracture faces. */
#define ROCK_ROUND          0.06f /* a fracture face's edge, rounded, share of the size */
#define ROCK_FOOT_SHADE_M   0.120f
#define ROCK_LUMP_A         0.17f /* 30 to 50 cm */
#define ROCK_KNOB_A         0.08f /* 10 to 20 cm */
#define ROCK_GRAIN_A        0.03f /* 3 to 8 cm */

enum { ROUND_SEGMENTS = 3, SECTION_POINTS = 4 * (ROUND_SEGMENTS + 1),
       CAST_SEGMENTS = 5, CAST_POINTS = 4 * (CAST_SEGMENTS + 1), CAP_RINGS = 3,
       CURVE_POINTS = 512, ICO_VERTICES = 10242, ICO_INDICES = 61440,
       MIDPOINT_SLOTS = 16384 };

typedef struct { f32 x, y, nx, ny, v; } section_t;
typedef struct { fvec3 centre, a, b; f32 hx, hy; } slat_box_t;
typedef struct { slat_box_t slats[SEAT_SLATS + BACK_SLATS]; u32 count; } bench_t;
typedef struct { fvec3 p, tangent; f32 depth, left_limit, right_limit; } curve_point_t;
typedef struct { u32 a, b, index; } midpoint_t;

static f32 random01(u32 *seed) {
    *seed += 0x9e3779b9u;
    return random_fraction(lowbias32(*seed));
}

static fvec3 position(const garden_vertex_t *v) {
    return (fvec3){ v->pos[0], v->pos[1], v->pos[2] };
}

static fvec3 section_position(fvec3 centre, fvec3 a, fvec3 b, section_t s) {
    return fvec3_add(centre, fvec3_add(fvec3_scale(a, s.x), fvec3_scale(b, s.y)));
}

static void rounded_section(section_t *out, f32 width, f32 height, f32 radius, u32 segments) {
    u32 count = 4 * (segments + 1);
    f32 hx = width * 0.5f, hy = height * 0.5f, distance = 0.0f;
    for (u32 corner = 0; corner < 4; corner++) {
        f32 cx = (corner == 0 || corner == 1) ? hx - radius : radius - hx;
        f32 cy = (corner == 0 || corner == 3) ? radius - hy : hy - radius;
        for (u32 j = 0; j <= segments; j++) {
            f32 angle = ((f32)corner - 1.0f + (f32)j / segments) * (PI_F32 * 0.5f);
            f32 nx = cosf(angle), ny = sinf(angle);
            /* Exact tangencies keep the receiver's flat top exactly flat. */
            if (j == 0 || j == segments) {
                int axis = ((int)corner + (j == segments ? 0 : 3)) % 4;
                nx = axis == 0 ? 1.0f : (axis == 2 ? -1.0f : 0.0f);
                ny = axis == 1 ? 1.0f : (axis == 3 ? -1.0f : 0.0f);
            }
            if (j > 0)
                distance += radius * PI_F32 * 0.5f / segments;
            else if (corner > 0)
                distance += (corner % 2 ? height : width) - 2.0f * radius;
            out[corner * (segments + 1) + j] =
                (section_t){ cx + radius * nx, cy + radius * ny, nx, ny, distance };
        }
    }
    out[count] = out[0];
    out[count].v = distance + width - 2.0f * radius;
}

/* Rays start just off the surface. The eight boxes are an inexpensive,
   conservative occluder for the rounded slats, including the leaning back. */
static bool slat_hit(const slat_box_t *box, fvec3 p, fvec3 ray) {
    fvec3 q = fvec3_sub(p, box->centre);
    f32 origin[3] = { fvec3_dot(q, box->a), fvec3_dot(q, box->b), q.z };
    f32 dir[3] = { fvec3_dot(ray, box->a), fvec3_dot(ray, box->b), ray.z };
    f32 half[3] = { box->hx, box->hy, GARDEN_BENCH_LENGTH_M * 0.5f };
    f32 near = 0.0f, far = 4.0f;
    for (u32 k = 0; k < 3; k++) {
        if (fabsf(dir[k]) < 1e-6f) {
            if (fabsf(origin[k]) > half[k]) return false;
        } else {
            f32 a = (-half[k] - origin[k]) / dir[k], b = (half[k] - origin[k]) / dir[k];
            near = fmaxf(near, fminf(a, b));
            far = fminf(far, fmaxf(a, b));
        }
    }
    return far > near;
}

static f32 bench_sky(const bench_t *bench, fvec3 p, fvec3 n) {
    static const fvec3 rays[] = { {0,1,0}, {0.707107f,0.707107f,0},
        {-0.707107f,0.707107f,0}, {0,0.707107f,0.707107f}, {0,0.707107f,-0.707107f} };
    p = fvec3_add(p, fvec3_scale(n, 0.0005f));
    u32 visible = 0;
    for (u32 r = 0; r < 5; r++) {
        bool hit = false;
        for (u32 s = 0; s < bench->count && !hit; s++)
            hit = slat_hit(&bench->slats[s], p, rays[r]);
        visible += !hit;
    }
    return 0.35f + 0.65f * sqrtf(f32_clamp(0.5f + 0.5f * n.y, 0, 1)) * ((f32)visible / 5.0f);
}

static u32 bench_vertex(garden_t *g, const bench_t *bench, fvec3 p, fvec3 n,
                        f32 u, f32 v, f32 param) {
    return garden_vertex(g, (garden_vertex_t){ .pos = { p.x, p.y, p.z },
        .normal = { n.x, n.y, n.z }, .uv = { u, v },
        .sky = bench_sky(bench, p, n), .param = param });
}

static void join_rings(garden_t *g, u32 a, u32 b, u32 count) {
    for (u32 j = 0; j < count; j++) {
        garden_triangle(g, a + j, a + j + 1, b + j + 1);
        garden_triangle(g, a + j, b + j + 1, b + j);
    }
}

/* Caps duplicate the rim for flat end normals, but use exactly its positions.
   In particular, attribute seams do not leave geometric cracks. */
static void cap(garden_t *g, const bench_t *bench, u32 ring, fvec3 centre,
                fvec3 normal, f32 param, bool reverse, bool wood) {
    u32 first = g->vertex_count;
    for (u32 j = 0; j < SECTION_POINTS; j++) {
        garden_vertex_t v = g->vertices[ring + j];
        v.normal[0] = normal.x; v.normal[1] = normal.y; v.normal[2] = normal.z;
        v.sky = bench_sky(bench, position(&v), normal);
        garden_vertex(g, v);
    }
    u32 middle = bench_vertex(g, bench, centre, normal,
                              wood ? g->vertices[ring].uv[0] : 0, 0, param);
    for (u32 j = 0; j < SECTION_POINTS; j++) {
        u32 next = (j + 1) % SECTION_POINTS;
        if (reverse) garden_triangle(g, middle, first + next, first + j);
        else         garden_triangle(g, middle, first + j, first + next);
    }
}

static void rounded_box(garden_t *g, const bench_t *bench, slat_box_t box,
                        f32 length, f32 radius, f32 offset, f32 param, bool wood) {
    section_t section[SECTION_POINTS + 1];
    rounded_section(section, box.hx * 2, box.hy * 2, radius, ROUND_SEGMENTS);
    u32 first = g->vertex_count;
    for (u32 end = 0; end < 2; end++) {
        fvec3 c = box.centre;
        c.z += ((f32)end - 0.5f) * length;
        for (u32 j = 0; j <= SECTION_POINTS; j++) {
            section_t s = section[j];
            fvec3 n = fvec3_add(fvec3_scale(box.a, s.nx), fvec3_scale(box.b, s.ny));
            bench_vertex(g, bench, section_position(c, box.a, box.b, s), n,
                         wood ? offset + (f32)end * length : 0, wood ? s.v : 0, param);
        }
    }
    join_rings(g, first, first + SECTION_POINTS + 1, SECTION_POINTS);
    fvec3 c0 = box.centre, c1 = box.centre;
    c0.z -= length * 0.5f; c1.z += length * 0.5f;
    cap(g, bench, first, c0, (fvec3){0,0,-1}, param, true, wood);
    cap(g, bench, first + SECTION_POINTS + 1, c1, (fvec3){0,0,1}, param, false, wood);
}

/* A dome-headed coach bolt on the surface point p with outward normal n:
   a squashed half sphere on a disc just under the surface, closed. */
static void bolt(garden_t *g, const bench_t *bench, fvec3 p, fvec3 n) {
    enum { RINGS = 4, AROUND = 12 };
    fvec3 t1 = fvec3_normalize(fvec3_cross(n, fabsf(n.z) < 0.9f ? (fvec3){ 0, 0, 1 } : (fvec3){ 1, 0, 0 }));
    fvec3 t2 = fvec3_cross(n, t1);
    p = fvec3_sub(p, fvec3_scale(n, 0.0005f));
    u32 first = g->vertex_count;
    for (u32 k = 1; k <= RINGS; k++) {
        f32 theta = PI_F32 * 0.5f * (f32)k / RINGS, st = sinf(theta), ct = cosf(theta);
        for (u32 j = 0; j < AROUND; j++) {
            f32 phi = 2 * PI_F32 * (f32)j / AROUND;
            fvec3 radial = fvec3_add(fvec3_scale(t1, cosf(phi)), fvec3_scale(t2, sinf(phi)));
            fvec3 at = fvec3_add(p, fvec3_add(fvec3_scale(n, (BOLT_HEIGHT_M + 0.0005f) * ct),
                                              fvec3_scale(radial, BOLT_RADIUS_M * st)));
            fvec3 normal = fvec3_normalize(fvec3_add(fvec3_scale(radial, st / BOLT_RADIUS_M),
                                                     fvec3_scale(n, ct / (BOLT_HEIGHT_M + 0.0005f))));
            bench_vertex(g, bench, at, normal, 0, 0, 0.5f);
        }
    }
    u32 pole = bench_vertex(g, bench, fvec3_add(p, fvec3_scale(n, BOLT_HEIGHT_M + 0.0005f)), n, 0, 0, 0.5f);
    for (u32 j = 0; j < AROUND; j++)
        garden_triangle(g, pole, first + j, first + (j + 1) % AROUND);
    for (u32 k = 1; k < RINGS; k++)
        for (u32 j = 0; j < AROUND; j++) {
            u32 a = first + (k - 1) * AROUND + j, b = first + (k - 1) * AROUND + (j + 1) % AROUND;
            garden_triangle(g, a, a + AROUND, b + AROUND);
            garden_triangle(g, a, b + AROUND, b);
        }
    /* The base: the last ring again, facing in, round a centre. */
    u32 base = g->vertex_count, rim = first + (RINGS - 1) * AROUND;
    for (u32 j = 0; j < AROUND; j++) {
        garden_vertex_t v = g->vertices[rim + j];
        v.normal[0] = -n.x; v.normal[1] = -n.y; v.normal[2] = -n.z;
        garden_vertex(g, v);
    }
    u32 centre = bench_vertex(g, bench, p, fvec3_scale(n, -1), 0, 0, 0.5f);
    for (u32 j = 0; j < AROUND; j++)
        garden_triangle(g, centre, base + (j + 1) % AROUND, base + j);
}

static void bench_layout(bench_t *bench) {
    *bench = (bench_t){ .count = SEAT_SLATS + BACK_SLATS };
    for (u32 i = 0; i < SEAT_SLATS; i++)
        bench->slats[i] = (slat_box_t){
            .centre = { GARDEN_SEAT_X0 + SEAT_WIDTH_M * 0.5f + (f32)i * (SEAT_WIDTH_M + SLAT_GAP_M),
                        GARDEN_SEAT_Y - SEAT_THICK_M * 0.5f, GARDEN_BENCH_Z },
            .a = {1,0,0}, .b = {0,1,0}, .hx = SEAT_WIDTH_M * 0.5f, .hy = SEAT_THICK_M * 0.5f };
    /* Slat centres lie on a circular arc; each plank is tangent to it.
       Four flat planks therefore lean progressively from 17 to 11 degrees. */
    for (u32 i = 0; i < BACK_SLATS; i++) {
        f32 angle = BACK_LOW_LEAN_RAD + (BACK_TOP_LEAN_RAD - BACK_LOW_LEAN_RAD) *
                    (f32)i / (BACK_SLATS - 1);
        fvec3 a = {cosf(angle), -sinf(angle), 0}, b = {-a.y, a.x, 0};
        bench->slats[SEAT_SLATS+i] = (slat_box_t){
            .centre = {(cosf(BACK_LOW_LEAN_RAD)-cosf(angle))/BACK_CURVATURE,
                       (sinf(angle)-sinf(BACK_LOW_LEAN_RAD))/BACK_CURVATURE, GARDEN_BENCH_Z},
            .a = a, .b = b, .hx = BACK_THICK_M*0.5f, .hy = BACK_HEIGHT_M*0.5f};
    }
    section_t section[SECTION_POINTS + 1];
    rounded_section(section, BACK_THICK_M, BACK_HEIGHT_M, WOOD_ROUND_M, ROUND_SEGMENTS);
    const slat_box_t *last = &bench->slats[SEAT_SLATS+BACK_SLATS-1];
    f32 top = 0;
    for (u32 j = 0; j < SECTION_POINTS; j++)
        top = fmaxf(top, last->a.y*section[j].x + last->b.y*section[j].y);
    f32 dy = GARDEN_BENCH_BACK_Y - last->centre.y - top;
    /* The lowest plank's nominal front/bottom corner is 2 cm behind the
       receiver. The named back height determines its vertical clearance. */
    f32 dx = GARDEN_SEAT_X1 + BACK_FRONT_GAP_M +
             BACK_THICK_M*0.5f*cosf(BACK_LOW_LEAN_RAD) +
             BACK_HEIGHT_M*0.5f*sinf(BACK_LOW_LEAN_RAD);
    for (u32 i = SEAT_SLATS; i < bench->count; i++) {
        bench->slats[i].centre.x += dx;
        bench->slats[i].centre.y += dy;
    }
}

/* Cast-iron end frame knots in metres: x from the seat front, y, in-plane depth.
   Each row is one complete stroke; the end knots are doubled by catmull. */
static const struct { u32 count; fvec3 knots[27]; } frame_strokes[] = {
    { 5, { /* rail */
        {-0.030000f, 0.386000f, 0.036000f},
        {0.000000f, 0.391000f, 0.040000f},
        {0.100000f, 0.392000f, 0.040000f},
        {0.250000f, 0.392000f, 0.040000f},
        {0.455000f, 0.392000f, 0.040000f},
    } },
    { 7, { /* front_leg */
        {0.030000f, 0.385000f, 0.050000f},
        {0.028000f, 0.300000f, 0.050000f},
        {0.045000f, 0.190000f, 0.044000f},
        {0.045000f, 0.100000f, 0.038000f},
        {0.015000f, 0.040000f, 0.036000f},
        {-0.035000f, 0.015000f, 0.028000f},
        {-0.070000f, 0.011000f, 0.022000f},
    } },
    { 27, { /* back_leg_upright_arm */
        {0.570000f, 0.011000f, 0.022000f},
        {0.535000f, 0.015000f, 0.028000f},
        {0.485000f, 0.040000f, 0.036000f},
        {0.455000f, 0.100000f, 0.038000f},
        {0.450000f, 0.190000f, 0.044000f},
        {0.455000f, 0.300000f, 0.050000f},
        {0.460000f, 0.390000f, 0.050000f},
        {0.487000f, 0.500000f, 0.040000f},
        {0.523000f, 0.640000f, 0.036000f},
        {0.560000f, 0.790000f, 0.034000f},
        {0.572000f, 0.855000f, 0.034000f},
        {0.562000f, 0.892000f, 0.034000f},
        {0.535000f, 0.895000f, 0.036000f},
        {0.508000f, 0.860000f, 0.038000f},
        {0.478000f, 0.790000f, 0.038000f},
        {0.435000f, 0.720000f, 0.037000f},
        {0.360000f, 0.675000f, 0.035000f},
        {0.260000f, 0.658000f, 0.034000f},
        {0.140000f, 0.655000f, 0.034000f},
        {0.060000f, 0.650000f, 0.034000f},
        {0.005000f, 0.628000f, 0.034000f},
        {-0.022000f, 0.585000f, 0.034000f},
        {-0.012000f, 0.540000f, 0.034000f},
        {0.028000f, 0.514000f, 0.033000f},
        {0.068000f, 0.524000f, 0.030000f},
        {0.088000f, 0.553000f, 0.026000f},
        {0.084000f, 0.578000f, 0.024000f},
    } },
    { 4, { /* front_support */
        {0.040000f, 0.400000f, 0.040000f},
        {0.047000f, 0.440000f, 0.037000f},
        {0.045000f, 0.480000f, 0.034000f},
        {0.034000f, 0.512000f, 0.034000f},
    } },
    { 7, { /* brace */
        {0.045000f, 0.140000f, 0.026000f},
        {0.090000f, 0.200000f, 0.026000f},
        {0.160000f, 0.245000f, 0.026000f},
        {0.240000f, 0.260000f, 0.026000f},
        {0.320000f, 0.245000f, 0.026000f},
        {0.400000f, 0.200000f, 0.026000f},
        {0.450000f, 0.140000f, 0.026000f},
    } },
};

/* Centripetal Catmull–Rom knot spacing (depth is interpolated but
   does not affect knot times). The equivalent cubic Hermite derivatives
   avoid subtracting nearly equal recursive interpolants at doubled ends. */
static f32 knot_interval(fvec3 a, fvec3 b) {
    return sqrtf(fmaxf(hypotf(b.x-a.x,b.y-a.y),1e-6f));
}

static void curve_append(curve_point_t *points, u32 *count, fvec3 p, fvec3 tangent) {
    ASSERT(*count < CURVE_POINTS);
    points[(*count)++] = (curve_point_t){ .p = {p.x+GARDEN_SEAT_X0,p.y,0}, .depth = p.z,
        .tangent = fvec3_normalize((fvec3){tangent.x,tangent.y,0}) };
}

static f32 line_distance(fvec3 p, fvec3 a, fvec3 b) {
    fvec3 d = fvec3_sub(b,a), q = fvec3_sub(p,a);
    f32 t = f32_clamp(fvec3_dot(q,d)/fvec3_dot(d,d),0,1);
    fvec3 delta = fvec3_sub(q,fvec3_scale(d,t));
    return sqrtf(fvec3_dot(delta,delta));
}

/* The cubic's control hull bounds chord error in x, y AND depth.
   Subdivision preserves the curve and its depth profile. */
static void curve_steps(curve_point_t *points, u32 *count,
                        fvec3 a, fvec3 b, fvec3 c, fvec3 d, f32 error) {
    if (fmaxf(line_distance(b,a,d),line_distance(c,a,d)) <= error) {
        curve_append(points,count,d,fvec3_sub(d,c));
        return;
    }
    fvec3 ab = fvec3_lerp(a,b,0.5f), bc = fvec3_lerp(b,c,0.5f), cd = fvec3_lerp(c,d,0.5f);
    fvec3 abc = fvec3_lerp(ab,bc,0.5f), bcd = fvec3_lerp(bc,cd,0.5f), mid = fvec3_lerp(abc,bcd,0.5f);
    curve_steps(points,count,a,ab,abc,mid,error);
    curve_steps(points,count,mid,bcd,cd,d,error);
}

static u32 catmull(curve_point_t *points, const fvec3 *knots, u32 count) {
    u32 n = 0;
    for (u32 i = 0; i+1 < count; i++) {
        fvec3 p0 = knots[i ? i-1 : i], p1 = knots[i], p2 = knots[i+1];
        fvec3 p3 = knots[i+2 < count ? i+2 : i+1];
        f32 a = knot_interval(p0,p1), b = knot_interval(p1,p2), c = knot_interval(p2,p3);
        fvec3 m1 = fvec3_scale(fvec3_add(fvec3_sub(fvec3_scale(fvec3_sub(p1,p0),1/a),
            fvec3_scale(fvec3_sub(p2,p0),1/(a+b))),fvec3_scale(fvec3_sub(p2,p1),1/b)),b);
        fvec3 m2 = fvec3_scale(fvec3_add(fvec3_sub(fvec3_scale(fvec3_sub(p2,p1),1/b),
            fvec3_scale(fvec3_sub(p3,p1),1/(b+c))),fvec3_scale(fvec3_sub(p3,p2),1/c)),b);
        if (!i) curve_append(points,&n,p1,m1);
        curve_steps(points,&n,p1,fvec3_add(p1,fvec3_scale(m1,1.0f/3)),
                    fvec3_sub(p2,fvec3_scale(m2,1.0f/3)),p2,
                    /* The crest's inside radius approaches half the bar depth. */
                    knots == frame_strokes[2].knots && i >= 10 && i <= 12 ? CURVE_ERROR_M/6 : CURVE_ERROR_M);
    }
    points[0].tangent = fvec3_normalize(fvec3_sub(points[1].p,points[0].p));
    points[n-1].tangent = fvec3_normalize(fvec3_sub(points[n-1].p,points[n-2].p));
    /* An inner offset may consume at most 98% of an edge's length.
       Clamp only that half of the section at the tight crest; the outside
       outline and the authored centre/depth stay untouched. */
    for (u32 i = 0; i < n; i++)
        points[i].left_limit = points[i].right_limit = points[i].depth*0.5f;
    for (u32 i = 0; i+1 < n; i++) {
        fvec3 delta = fvec3_sub(points[i+1].p,points[i].p);
        f32 length = sqrtf(fvec3_dot(delta,delta));
        fvec3 turn = fvec3_sub(points[i+1].tangent,points[i].tangent);
        f32 bend = (turn.y*delta.x-turn.x*delta.y)/length;
        if (bend > 0) {
            f32 limit = 0.98f*length/bend;
            points[i].left_limit = fminf(points[i].left_limit,limit);
            points[i+1].left_limit = fminf(points[i+1].left_limit,limit);
        } else if (bend < 0) {
            f32 limit = -0.98f*length/bend;
            points[i].right_limit = fminf(points[i].right_limit,limit);
            points[i+1].right_limit = fminf(points[i+1].right_limit,limit);
        }
    }
    /* Limit how quickly the inside compression changes between rings.
       This also keeps neighbouring quads smooth at a curvature maximum. */
    for (u32 pass = 0; pass < 2; pass++) for (u32 k = 1; k < n; k++) {
        u32 i = pass ? n-1-k : k, j = pass ? i+1 : i-1;
        fvec3 delta = fvec3_sub(points[i].p,points[j].p);
        f32 change = 0.75f*sqrtf(fvec3_dot(delta,delta));
        points[i].left_limit = fminf(points[i].left_limit,points[j].left_limit+change);
        points[i].right_limit = fminf(points[i].right_limit,points[j].right_limit+change);
    }
    return n;
}

/* Every stroke has the same 40 mm width and five-segment corner arcs. */
static section_t cast_section(section_t s, u32 j, curve_point_t p) {
    u32 corner = (j % CAST_POINTS)/(CAST_SEGMENTS+1);
    f32 r = CAST_ROUND_FRACTION*fminf(p.depth,BAR_WIDTH_M);
    s.x = (corner < 2 ? 1 : -1)*(p.depth*0.5f-r) + r*s.nx;
    s.y = (corner == 0 || corner == 3 ? -1 : 1)*(BAR_WIDTH_M*0.5f-r) + r*s.ny;
    s.x *= (s.x > 0 ? p.left_limit : p.right_limit)/(p.depth*0.5f);
    return s;
}

static fvec3 cast_position(curve_point_t p, section_t s, u32 j, f32 z) {
    p.p.z = z;
    fvec3 a = {-p.tangent.y,p.tangent.x,0};
    fvec3 v = section_position(p.p,a,(fvec3){0,0,1},cast_section(s,j,p));
    /* The tapered toe grazes the ground between its last knots.
       Trim its sub-millimetre underside to the ground plane. */
    v.y = fmaxf(v.y,0);
    return v;
}

/* Half-ellipsoid ends soften the toes, rail nose and hook terminal without
   tapering the hook into a horn. The pole is a fan, not a collapsed ring. */
static void cast_end(garden_t *g, const bench_t *bench, const section_t *section,
                     curve_point_t point, u32 ring, f32 z, f32 param, bool reverse) {
    fvec3 a = {-point.tangent.y,point.tangent.x,0};
    fvec3 direction = fvec3_scale(point.tangent,reverse ? -1 : 1);
    point.p.z = z;
    f32 reach = point.depth*0.5f;
    for (u32 k = 1; k <= CAP_RINGS; k++) {
        f32 angle = PI_F32*0.5f*(f32)k/(CAP_RINGS+1);
        f32 c = cosf(angle), s = sinf(angle);
        u32 next = g->vertex_count;
        for (u32 j = 0; j <= CAST_POINTS; j++) {
            section_t v = cast_section(section[j],j,point);
            fvec3 radial = fvec3_add(fvec3_scale(a,v.x),(fvec3){0,0,v.y});
            fvec3 normal = fvec3_add(fvec3_scale(a,v.nx),(fvec3){0,0,v.ny});
            fvec3 p = fvec3_add(point.p,fvec3_add(fvec3_scale(radial,c),
                                                fvec3_scale(direction,reach*s)));
            p.y = fmaxf(p.y,0);
            normal = fvec3_add(fvec3_scale(normal,reach*c),
                               fvec3_scale(direction,(v.x*v.nx+v.y*v.ny)*s));
            bench_vertex(g,bench,p,fvec3_normalize(normal),0,0,param);
        }
        join_rings(g,reverse ? next : ring,reverse ? ring : next,CAST_POINTS);
        ring = next;
    }
    u32 pole = bench_vertex(g,bench,fvec3_add(point.p,fvec3_scale(direction,reach)),
                            direction,0,0,param);
    for (u32 j = 0; j < CAST_POINTS; j++) {
        if (reverse) garden_triangle(g,pole,ring+j+1,ring+j);
        else         garden_triangle(g,pole,ring+j,ring+j+1);
    }
}

static void swept_bar(garden_t *g, const bench_t *bench, const curve_point_t *points,
                      u32 count, f32 z, f32 param) {
    section_t section[CAST_POINTS + 1];
    rounded_section(section, BAR_WIDTH_M, BAR_WIDTH_M,
                    CAST_ROUND_FRACTION*BAR_WIDTH_M, CAST_SEGMENTS);
    u32 first = g->vertex_count;
    for (u32 i = 0; i < count; i++) {
        fvec3 a = {-points[i].tangent.y,points[i].tangent.x,0};
        for (u32 j = 0; j <= CAST_POINTS; j++) {
            section_t s = section[j];
            fvec3 p = cast_position(points[i],s,j,z);
            fvec3 along = fvec3_sub(cast_position(points[i+1 < count ? i+1 : i],s,j,z),
                                    cast_position(points[i ? i-1 : i],s,j,z));
            f32 scale = (s.x > 0 ? points[i].left_limit : points[i].right_limit)/(points[i].depth*0.5f);
            fvec3 around = fvec3_add(fvec3_scale(a,-s.ny*scale),(fvec3){0,0,s.nx});
            bench_vertex(g,bench,p,fvec3_normalize(fvec3_cross(around,along)),0,0,param);
        }
        if (i) join_rings(g,first+(i-1)*(CAST_POINTS+1),first+i*(CAST_POINTS+1),CAST_POINTS);
    }
    cast_end(g,bench,section,points[0],first,z,param,true);
    cast_end(g,bench,section,points[count-1],first+(count-1)*(CAST_POINTS+1),z,param,false);
}

static void end_frame(garden_t *g, const bench_t *bench, curve_point_t *points, f32 z, f32 param) {
    for (u32 i = 0; i < sizeof frame_strokes/sizeof frame_strokes[0]; i++) {
        u32 count = catmull(points,frame_strokes[i].knots,frame_strokes[i].count);
        swept_bar(g,bench,points,count,z,param);
    }
}

static u32 midpoint(fvec3 *vertices, u32 *count, midpoint_t *table, u32 a, u32 b) {
    if (a > b) { u32 swap = a; a = b; b = swap; }
    u32 slot = lowbias32(a ^ lowbias32(b)) & (MIDPOINT_SLOTS-1);
    while (table[slot].index && (table[slot].a != a || table[slot].b != b))
        slot = (slot+1) & (MIDPOINT_SLOTS-1);
    if (!table[slot].index) {
        ASSERT(*count < ICO_VERTICES);
        u32 index = (*count)++;
        vertices[index] = fvec3_normalize(fvec3_add(vertices[a],vertices[b]));
        table[slot] = (midpoint_t){a,b,index};
    }
    return table[slot].index;
}

static void icosphere(fvec3 *vertices, u32 *indices, u32 *next, midpoint_t *table) {
    const f32 phi = 1.61803398875f;
    const fvec3 initial[12] = {{-1,phi,0},{1,phi,0},{-1,-phi,0},{1,-phi,0},
        {0,-1,phi},{0,1,phi},{0,-1,-phi},{0,1,-phi},{phi,0,-1},{phi,0,1},{-phi,0,-1},{-phi,0,1}};
    const u32 faces[60] = {0,11,5, 0,5,1, 0,1,7, 0,7,10, 0,10,11,
        1,5,9, 5,11,4, 11,10,2, 10,7,6, 7,1,8, 3,9,4, 3,4,2, 3,2,6, 3,6,8, 3,8,9,
        4,9,5, 2,4,11, 6,2,10, 8,6,7, 9,8,1};
    for (u32 i = 0; i < 12; i++) vertices[i] = fvec3_normalize(initial[i]);
    memcpy(indices,faces,sizeof faces);
    u32 count = 12, triangles = 20;
    for (u32 level = 0; level < 5; level++) {
        memset(table,0,sizeof(*table)*MIDPOINT_SLOTS);
        for (u32 i = 0; i < triangles; i++) {
            u32 a = indices[i*3], b = indices[i*3+1], c = indices[i*3+2];
            u32 ab = midpoint(vertices,&count,table,a,b), bc = midpoint(vertices,&count,table,b,c);
            u32 ca = midpoint(vertices,&count,table,c,a);
            u32 *o = &next[i*12];
            o[0]=a; o[1]=ab; o[2]=ca; o[3]=b; o[4]=bc; o[5]=ab;
            o[6]=c; o[7]=ca; o[8]=bc; o[9]=ab; o[10]=bc; o[11]=ca;
        }
        triangles *= 4;
        memcpy(indices,next,triangles*3*sizeof(*indices));
    }
    ASSERT(count == ICO_VERTICES && triangles*3 == ICO_INDICES);
}

/* Quintic 3-D value noise: first and second derivatives agree across cells,
   and neither a pole nor a seam is special. Grain belongs in the normal map. */
static f32 rock_noise(fvec3 p, u32 seed) {
    i32 ix = (i32)floorf(p.x), iy = (i32)floorf(p.y), iz = (i32)floorf(p.z);
    f32 x = p.x-(f32)ix, y = p.y-(f32)iy, z = p.z-(f32)iz;
    x = x*x*x*(x*(6*x-15)+10);
    y = y*y*y*(y*(6*y-15)+10);
    z = z*z*z*(z*(6*z-15)+10);
    f32 sum = 0;
    for (u32 k = 0; k < 8; k++) {
        u32 h = seed ^ (u32)(ix+(i32)(k&1))*0x8da6b343u ^
                (u32)(iy+(i32)((k>>1)&1))*0xd8163841u ^ (u32)(iz+(i32)(k>>2))*0xcb1ab31fu;
        f32 v = (f32)(lowbias32(h)>>8)*(2.0f/16777216.0f)-1.0f;
        sum += v * (k&1 ? x : 1-x) * (k&2 ? y : 1-y) * (k&4 ? z : 1-z);
    }
    return sum;
}

static f32 smooth_min(f32 a, f32 b, f32 k) {
    f32 h = fmaxf(k-fabsf(a-b),0) / k;
    return fminf(a,b) - k*h*h*0.25f;
}

static void boulder(garden_t *g, const garden_boulder_t *b, const fvec3 *directions,
                    const u32 *indices, u32 seed) {
    /* The shape in the stone's own frame, scaled to unit half extents: one
       or two fracture planes cutting its sides, leaning back 15 to 45
       degrees, 110 to 180 degrees apart; a lean that puts its crown off
       centre. */
    u32 fractures = 1+lowbias32(seed)%2;
    fvec3 normal[2];
    f32 reach[2], az = random01(&seed)*2*PI_F32;
    for (u32 i = 0; i < fractures; i++) {
        az += i ? (110+70*random01(&seed))*PI_F32/180 : 0;
        f32 lean = (15+30*random01(&seed))*PI_F32/180;
        normal[i] = (fvec3){cosf(lean)*cosf(az),sinf(lean),cosf(lean)*sinf(az)};
        reach[i] = 0.70f+0.12f*random01(&seed);
    }
    f32 tilt = random01(&seed)*2*PI_F32;
    fvec3 crown = {0.10f*cosf(tilt),0,0.10f*sinf(tilt)};
    f32 param = random01(&seed), cy = cosf(b->yaw), sy = sinf(b->yaw);
    f32 base = garden_height(b->x,b->z), centre_y = base+b->half[1]*(1-2*GARDEN_BOULDER_BURIED);
    u32 first = g->vertex_count;
    garden_part_begin(g,GARDEN_MAT_ROCK);
    for (u32 i = 0; i < ICO_VERTICES; i++) {
        fvec3 d = directions[i];
        /* A sphere above its middle; below it rho^2 + y^4 = 1, so its sides
           stand nearly upright where they meet the ground. */
        f32 across = d.x*d.x+d.z*d.z, y4 = d.y*d.y*d.y*d.y;
        f32 radius = d.y >= 0 ? 1 : sqrtf(y4 > 1e-8f ? (sqrtf(across*across+4*y4)-across)/(2*y4) : 1/across);
        radius *= 1+ROCK_LUMP_A*rock_noise(fvec3_scale(d,1.3f),seed) +
                  ROCK_KNOB_A*rock_noise(fvec3_scale(d,3.2f),seed^0x316abcdu) +
                  ROCK_GRAIN_A*rock_noise(fvec3_scale(d,8.0f),seed^0x5a17e3u) + fvec3_dot(d,crown);
        f32 whole = radius;
        for (u32 k = 0; k < fractures; k++) {
            f32 dot = fvec3_dot(d,normal[k]);
            if (dot > 0) /* a fracture is rough too, at the grain's scale */
                radius = smooth_min(radius,reach[k]/dot*(1+0.4f*ROCK_GRAIN_A*rock_noise(fvec3_scale(d,9.0f),seed^0x77u)),
                                    ROCK_ROUND);
        }
        f32 cavity = f32_clamp((whole-radius)*4,0,1);
        fvec3 p = {d.x*radius*b->half[0],d.y*radius*b->half[1],d.z*radius*b->half[2]};
        f32 foot = f32_clamp((centre_y+p.y-base)/ROCK_FOOT_SHADE_M,0,1);
        foot = foot*foot*(3-2*foot);
        /* uv.x: 1 on a fracture face, fresher than the weathered skin */
        garden_vertex(g,(garden_vertex_t){ .pos = {b->x+cy*p.x+sy*p.z,centre_y+p.y,b->z-sy*p.x+cy*p.z},
            .uv = {cavity,0}, .sky = 0.3f+0.7f*foot, .param = param });
    }
    for (u32 i = 0; i < ICO_INDICES; i += 3) {
        u32 a = first+indices[i], b0 = first+indices[i+1], c = first+indices[i+2];
        garden_triangle(g,a,b0,c);
        fvec3 p = position(&g->vertices[a]), q = position(&g->vertices[b0]), r = position(&g->vertices[c]);
        fvec3 n = fvec3_cross(fvec3_sub(q,p),fvec3_sub(r,p));
        for (u32 j = 0; j < 3; j++) {
            garden_vertex_t *v = &g->vertices[first+indices[i+j]];
            v->normal[0] += n.x; v->normal[1] += n.y; v->normal[2] += n.z;
        }
    }
    for (u32 i = first; i < g->vertex_count; i++) {
        garden_vertex_t *v = &g->vertices[i];
        fvec3 n = fvec3_normalize((fvec3){v->normal[0],v->normal[1],v->normal[2]});
        v->normal[0]=n.x; v->normal[1]=n.y; v->normal[2]=n.z;
    }
    garden_part_end(g);
}

#ifdef CRESCENTS_DEBUG
/* The pinhole card of docs/checks.md, in the debug build only. */
static void card(garden_t *g, arena_t *arena) {
    scene_box_t *boxes = ARENA_NEW_N(arena,scene_box_t,TEST_SCENE_MAX_BOXES);
    u32 count = test_scene_build(boxes,TEST_SCENE_MAX_BOXES);
    garden_part_begin(g,GARDEN_MAT_CARD);
    for (u32 i = 0; i < count; i++) {
        const scene_box_t *box = &boxes[i];
        /* test_scene_build's card strips are axis-aligned. Each face has
           its own four vertices so all twelve triangles have flat normals. */
        for (u32 axis = 0; axis < 3; axis++) {
            u32 u = (axis+1)%3, v = (axis+2)%3;
            for (int side = -1; side <= 1; side += 2) {
                u32 first = g->vertex_count;
                for (u32 k = 0; k < 4; k++) {
                    garden_vertex_t out = {.sky=1};
                    memcpy(out.pos,box->centre,sizeof out.pos);
                    out.pos[axis] += (f32)side*box->size[axis]*0.5f;
                    out.pos[u] += (k==0 || k==3 ? -0.5f : 0.5f)*box->size[u];
                    out.pos[v] += (k<2 ? -0.5f : 0.5f)*box->size[v];
                    out.normal[axis] = (f32)side;
                    garden_vertex(g,out);
                }
                if (side > 0) {
                    garden_triangle(g,first,first+1,first+2); garden_triangle(g,first,first+2,first+3);
                } else {
                    garden_triangle(g,first,first+2,first+1); garden_triangle(g,first,first+3,first+2);
                }
            }
        }
    }
    garden_part_end(g);
}
#endif

void garden_props_build(garden_t *g, arena_t *arena) {
    ASSERT(g != NULL && arena != NULL);
    size_t mark = arena->used;
    bench_t bench;
    bench_layout(&bench);
    u32 seed = 0x8137abcdu;
    garden_part_begin(g,GARDEN_MAT_WOOD);
    for (u32 i = 0; i < bench.count; i++) {
        f32 offset = random01(&seed)*WOOD_U_OFFSET_M, param = random01(&seed);
        rounded_box(g,&bench,bench.slats[i],GARDEN_BENCH_LENGTH_M,WOOD_ROUND_M,offset,param,true);
    }
    garden_part_end(g);
    curve_point_t *points = ARENA_NEW_N(arena,curve_point_t,CURVE_POINTS);
    garden_part_begin(g,GARDEN_MAT_IRON);
    for (u32 i = 0; i < 2; i++)
        end_frame(g,&bench,points,GARDEN_BENCH_Z + (i ? 1 : -1)*
                  (GARDEN_BENCH_LENGTH_M*0.5f-FRAME_INSET_M),random01(&seed));
    garden_part_end(g);
    /* The fixings: a coach bolt where each slat crosses each end frame, on
       the seat slats' tops and the back slats' fronts. */
    garden_part_begin(g,GARDEN_MAT_IRON);
    for (u32 i = 0; i < 2; i++) {
        f32 z = GARDEN_BENCH_Z + (i ? 1 : -1)*(GARDEN_BENCH_LENGTH_M*0.5f-FRAME_INSET_M);
        for (u32 k = 0; k < bench.count; k++) {
            const slat_box_t *s = &bench.slats[k];
            fvec3 n = k < SEAT_SLATS ? s->b : fvec3_scale(s->a,-1);
            fvec3 p = fvec3_add(s->centre,fvec3_scale(n,k < SEAT_SLATS ? s->hy : s->hx));
            p.z = z;
            bolt(g,&bench,p,n);
        }
    }
    garden_part_end(g);
    arena->used = mark;
    fvec3 *directions = ARENA_NEW_N(arena,fvec3,ICO_VERTICES);
    u32 *indices = ARENA_NEW_N(arena,u32,ICO_INDICES), *next = ARENA_NEW_N(arena,u32,ICO_INDICES);
    midpoint_t *table = ARENA_NEW_N(arena,midpoint_t,MIDPOINT_SLOTS);
    icosphere(directions,indices,next,table);
    for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++)
        boulder(g,&GARDEN_BOULDERS[i],directions,indices,lowbias32(0x38167u+i*0x9e3779b9u));
    arena->used = mark;
    /* A stone pad under each cast foot (the toes' bearing, frame_strokes),
       set into the gravel. */
    garden_part_begin(g,GARDEN_MAT_ROCK);
    for (u32 i = 0; i < 4; i++) {
        f32 x = GARDEN_SEAT_X0 + (i & 1 ? 0.545f : -0.045f);
        f32 z = GARDEN_BENCH_Z + (i & 2 ? 1 : -1)*(GARDEN_BENCH_LENGTH_M*0.5f-FRAME_INSET_M);
        slat_box_t pad = { .centre = { x, (PAD_TOP_M-PAD_DEPTH_M)*0.5f, z }, .a = {1,0,0}, .b = {0,1,0},
                           .hx = PAD_LENGTH_M*0.5f, .hy = (PAD_TOP_M+PAD_DEPTH_M)*0.5f };
        rounded_box(g,&bench,pad,PAD_WIDTH_M,0.008f,0,random01(&seed),false);
    }
    garden_part_end(g);
#ifdef CRESCENTS_DEBUG
    card(g,arena);
#endif
    arena->used = mark;
}
