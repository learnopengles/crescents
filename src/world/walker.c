#include "world/walker.h"
#include "world/garden.h"
#include "core/assert.h"

#include <math.h>

void walker_init(walker_t *w) {
    ASSERT(w != NULL);
    /* Start at the near edge of the path, looking across the slab. */
    *w = (walker_t){ .x = -1.0f, .z = 4.0f, .yaw = -0.35f, .pitch = 0.0f };
}

/* Keeps the pose within the limits of walking and looking. */
static void constrain(walker_t *w) {
    w->yaw   = fmod(w->yaw, 2.0 * PI_F64);
    w->pitch = fmax(-WALKER_MAX_PITCH_RAD, fmin(WALKER_MAX_PITCH_RAD, w->pitch));
    f32 limit = WORLD_SLAB_HALF_SIZE_M - WALKER_EDGE_MARGIN_M;
    w->x      = f32_clamp(w->x, -limit, limit);
    w->z      = f32_clamp(w->z, -limit, limit);
    garden_collide(&w->x, &w->z, WALKER_RADIUS_M);
}

void walker_step(walker_t *w, const walker_input_t *in, f32 dt_s) {
    ASSERT(w != NULL && in != NULL);
    w->yaw += in->turn_yaw;
    w->yaw   = fmod(w->yaw, 2.0 * PI_F64);
    w->pitch = fmax(-WALKER_MAX_PITCH_RAD, fmin(WALKER_MAX_PITCH_RAD, w->pitch + in->turn_pitch));

    f32 speed = (in->run ? WALKER_RUN_SPEED_M_S : WALKER_WALK_SPEED_M_S) * dt_s;
    f32 sy = sinf(w->yaw), cy = cosf(w->yaw);
    /* forward = (-sin yaw, -cos yaw); right = (cos yaw, -sin yaw) in (x, z). */
    w->x += (-sy * in->move_y + cy * in->move_x) * speed;
    w->z += (-cy * in->move_y - sy * in->move_x) * speed;
    constrain(w);
}

void walker_place(walker_t *w, f32 x, f32 z, f64 yaw, f64 pitch) {
    ASSERT(w != NULL);
    *w = (walker_t){ .x = x, .z = z, .yaw = yaw, .pitch = pitch };
    constrain(w);
}

fvec3 walker_eye(const walker_t *w) {
    ASSERT(w != NULL);
    return (fvec3){ w->x, WALKER_EYE_HEIGHT_M, w->z };
}

void walker_follow_direction(f64 *yaw, f64 *pitch, fvec3 old_dir, fvec3 new_dir) {
    ASSERT(yaw != NULL && pitch != NULL);
    f64 sy = sin(*yaw), cy = cos(*yaw);
    f64 sp = sin(*pitch), cp = cos(*pitch);
    /* Inverse of camera = Ry(yaw) * Rx(pitch). Camera forward is -Z. */
    f64 x = cy * old_dir.x - sy * old_dir.z;
    f64 z = sy * old_dir.x + cy * old_dir.z;
    f64 a = cp * old_dir.y + sp * z;
    f64 b = sp * old_dir.y - cp * z;
    /* The stored f32 directions can have different lengths. Match the new
       elevation at the old length to preserve the angle, including off-axis. */
    f64 y = new_dir.y * (sqrt(x * x + a * a + b * b) /
                        sqrt((f64)new_dir.x * new_dir.x + (f64)new_dir.y * new_dir.y + (f64)new_dir.z * new_dir.z));
    /* Yaw cannot change world Y: a*cos(pitch) + b*sin(pitch) = y. */
    f64 radius = hypot(a, b);
    if (fabs(y) > radius)
        return;
    f64 p = *pitch;
    if (radius > 0.0) {
        f64 phase = atan2(b, a);
        f64 angle = acos(y / radius);
        f64 p1 = *pitch + remainder(phase + angle - *pitch, 2.0 * PI_F64);
        f64 p2 = *pitch + remainder(phase - angle - *pitch, 2.0 * PI_F64);
        p = fabs(p1 - *pitch) <= fabs(p2 - *pitch) ? p1 : p2;
    }
    if (fabs(p) > WALKER_MAX_PITCH_RAD)
        return;
    z = a * sin(p) - b * cos(p);
    f64 new_yaw = atan2(new_dir.x, new_dir.z) - atan2(x, z);
    *yaw += remainder(new_yaw - *yaw, 2.0 * PI_F64);
    *pitch = p;
}
