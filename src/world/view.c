#include "world/view.h"
#include "world/tree.h"
#include "world/garden.h"

#include <math.h>

/* What the title must show: the slab with its sides and what stands near
   its edges (to 1.0 m), and the tree's crown, a cylinder round its base as
   wide as the crown's longest reach and as tall as the tree (both bounded
   in tests/unit_tests.c, "tree envelope"). */
#define VIEW_SLAB_TOP_M     1.0f
#define VIEW_CROWN_REACH_M  3.9f
#define VIEW_CROWN_LOW_M    1.3f
#define VIEW_CROWN_TOP_M    5.1f
#define VIEW_CROWN_POINTS   16
#define VIEW_BOUND_POINTS   (8 + 2 * VIEW_CROWN_POINTS)

static void bound_points(fvec3 out[VIEW_BOUND_POINTS]) {
    const f32 h = WORLD_SLAB_HALF_SIZE_M;
    u32 n = 0;
    for (u32 i = 0; i < 8; i++)
        out[n++] = (fvec3){ (i & 1) ? h : -h, (i & 2) ? VIEW_SLAB_TOP_M : -0.4f, (i & 4) ? h : -h };
    for (u32 i = 0; i < VIEW_CROWN_POINTS; i++) {
        f32 a = (f32)i * (2.0f * PI_F32 / VIEW_CROWN_POINTS);
        f32 x = TREE_BASE_X + VIEW_CROWN_REACH_M * cosf(a), z = TREE_BASE_Z + VIEW_CROWN_REACH_M * sinf(a);
        out[n++] = (fvec3){ x, VIEW_CROWN_LOW_M, z };
        out[n++] = (fvec3){ x, VIEW_CROWN_TOP_M, z };
    }
}

/* The title's pivot (centred on what it shows) and tan(fov / 2). */
static fvec3 title_pivot(f32 aspect, f32 *tan_half) {
    fvec3 f = fvec3_from_yaw_pitch(VIEW_TITLE_YAW_RAD, VIEW_TITLE_PITCH_RAD);
    fvec3 r = fvec3_normalize(fvec3_cross(f, (fvec3){ 0.0f, 1.0f, 0.0f }));
    fvec3 u = fvec3_cross(r, f);
    fvec3 p[VIEW_BOUND_POINTS];
    bound_points(p);
    f32 x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (u32 i = 0; i < VIEW_BOUND_POINTS; i++) {
        x0 = fminf(x0, fvec3_dot(p[i], r)), x1 = fmaxf(x1, fvec3_dot(p[i], r));
        y0 = fminf(y0, fvec3_dot(p[i], u)), y1 = fmaxf(y1, fvec3_dot(p[i], u));
    }
    fvec3 pivot = fvec3_add(fvec3_scale(r, 0.5f * (x0 + x1)), fvec3_scale(u, 0.5f * (y0 + y1)));
    /* A point at (x, y, z) from the pivot, z along the view, is in the frame
       when |y| <= (D + z) tan and |x| <= (D + z) tan aspect. */
    f32 t = 0.0f;
    for (u32 i = 0; i < VIEW_BOUND_POINTS; i++) {
        fvec3 q = fvec3_sub(p[i], pivot);
        f32 depth = VIEW_TITLE_DISTANCE_M + fvec3_dot(q, f);
        t = fmaxf(t, fabsf(fvec3_dot(q, u)) / depth);
        t = fmaxf(t, fabsf(fvec3_dot(q, r)) / (depth * aspect));
    }
    *tan_half = t / (1.0f - VIEW_TITLE_MARGIN);
    return pivot;
}

view_pose_t view_title(f32 aspect) {
    f32 t;
    fvec3 pivot = title_pivot(aspect, &t);
    fvec3 f = fvec3_from_yaw_pitch(VIEW_TITLE_YAW_RAD, VIEW_TITLE_PITCH_RAD);
    return (view_pose_t){ .eye       = fvec3_sub(pivot, fvec3_scale(f, VIEW_TITLE_DISTANCE_M)),
                          .yaw       = VIEW_TITLE_YAW_RAD,
                          .pitch     = VIEW_TITLE_PITCH_RAD,
                          .fov_y_rad = 2.0f * atanf(t) };
}

view_pose_t view_flight(f32 aspect, const view_pose_t *to, f32 t) {
    f32 s = f32_clamp(t, 0.0f, 1.0f);
    s     = s * s * (3.0f - 2.0f * s);
    f32 tan0;
    fvec3 p0 = title_pivot(aspect, &tan0);
    fvec3 f1 = fvec3_from_yaw_pitch(to->yaw, to->pitch);
    f32 d0 = VIEW_TITLE_DISTANCE_M, d1 = fmaxf(1.0f, fvec3_dot(fvec3_sub(p0, to->eye), f1));
    fvec3 p1 = fvec3_add(to->eye, fvec3_scale(f1, d1));
    f32 tan1 = tanf(0.5f * to->fov_y_rad);

    view_pose_t v = {
        .yaw   = VIEW_TITLE_YAW_RAD + s * remainderf(to->yaw - VIEW_TITLE_YAW_RAD, 2.0f * PI_F32),
        .pitch = VIEW_TITLE_PITCH_RAD + s * (to->pitch - VIEW_TITLE_PITCH_RAD),
        .fov_y_rad = 2.0f * atanf(tan0 * powf(tan1 / tan0, s)),
    };
    fvec3 pivot = fvec3_add(p0, fvec3_scale(fvec3_sub(p1, p0), s));
    f32 d = d0 * powf(d1 / d0, s);
    v.eye = fvec3_sub(pivot, fvec3_scale(fvec3_from_yaw_pitch(v.yaw, v.pitch), d));
    if (s >= 1.0f)
        v = *to; /* exactly the walker's pose, whatever the rounding */
    return v;
}
