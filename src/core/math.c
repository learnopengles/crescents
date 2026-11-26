#include "core/math.h"

#include <math.h>

f32 fvec3_length(fvec3 a) {
    return sqrtf(fvec3_dot(a, a));
}

fvec3 fvec3_perpendicular(fvec3 v) {
    fvec3 axis = fabsf(v.y) < 0.9f ? (fvec3){ 0, 1, 0 } : (fvec3){ 1, 0, 0 };
    return fvec3_normalize(fvec3_cross(v, axis));
}

fvec3 fvec3_rotate(fvec3 v, fvec3 axis, f32 angle) {
    f32 c = cosf(angle), s = sinf(angle);
    return fvec3_add(fvec3_add(fvec3_scale(v, c), fvec3_scale(fvec3_cross(axis, v), s)),
                     fvec3_scale(axis, fvec3_dot(axis, v) * (1.0f - c)));
}

fvec3 fvec3_normalize(fvec3 a) {
    f32 len = fvec3_length(a);
    return len > 0.0f ? fvec3_scale(a, 1.0f / len) : a;
}

fvec3 fvec3_from_yaw_pitch(f32 yaw, f32 pitch) {
    f32 cp = cosf(pitch);
    return (fvec3){ -sinf(yaw) * cp, sinf(pitch), -cosf(yaw) * cp };
}

camera_projection_t camera_projection(f64 yaw, f64 pitch, f64 fov_y, f64 aspect, f64 near_z, f64 far_z) {
    f64 sy = sin(yaw), cy = cos(yaw), sp = sin(pitch), cp = cos(pitch);
    /* Match the level horizon of look-direction cameras, including
       debug views whose pitch can pass the vertical. */
    f64 side = cp < 0.0 ? -1.0 : 1.0;
    f64 right[3] = { side * cy, 0.0, -side * sy };
    f64 up[3] = { side * sy * sp, fabs(cp), side * cy * sp };
    f64 forward[3] = { -sy * cp, sp, -cy * cp };
    f64 half_y = tan(0.5 * fov_y), half_x = half_y * aspect;
    f64 depth = far_z / (far_z - near_z);
    camera_projection_t camera = {
        .ray_x = { (f32)(right[0] * half_x), 0.0f, (f32)(right[2] * half_x) },
        .ray_y = { (f32)(up[0] * half_y), (f32)(up[1] * half_y), (f32)(up[2] * half_y) },
        .ray_forward = { (f32)forward[0], (f32)forward[1], (f32)forward[2] },
    };
    for (int i = 0; i < 3; i++) {
        camera.relative_proj.m[i * 4]     = (f32)(right[i] / half_x);
        camera.relative_proj.m[i * 4 + 1] = (f32)(up[i] / half_y);
        camera.relative_proj.m[i * 4 + 2] = (f32)(depth * forward[i]);
        camera.relative_proj.m[i * 4 + 3] = (f32)forward[i];
    }
    camera.relative_proj.m[14] = (f32)(-near_z * depth);
    return camera;
}
