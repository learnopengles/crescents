#ifndef ECLIPSE_CORE_MATH_H
#define ECLIPSE_CORE_MATH_H

#include "core/types.h"

#define PI_F64 3.14159265358979323846
#define PI_F32 ((f32)PI_F64)

/* Right-handed world, +Y up, metres. Matrices are column-major (m[col*4+row])
   and multiply column vectors. Clip space is WebGPU's: z in [0, 1]. */

typedef struct {
    f32 x, y, z;
} fvec3;

typedef struct {
    f32 m[16];
} fmat4;

static inline fvec3 fvec3_add(fvec3 a, fvec3 b) {
    fvec3 result = { a.x + b.x, a.y + b.y, a.z + b.z };
    return result;
}
static inline fvec3 fvec3_sub(fvec3 a, fvec3 b) {
    fvec3 result = { a.x - b.x, a.y - b.y, a.z - b.z };
    return result;
}
static inline fvec3 fvec3_scale(fvec3 a, f32 s) {
    fvec3 result = { a.x * s, a.y * s, a.z * s };
    return result;
}
static inline f32 fvec3_dot(fvec3 a, fvec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
static inline fvec3 fvec3_cross(fvec3 a, fvec3 b) {
    fvec3 result = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    return result;
}
static inline f32 f32_clamp(f32 v, f32 lo, f32 hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline fvec3 fvec3_lerp(fvec3 a, fvec3 b, f32 t) {
    return fvec3_add(a, fvec3_scale(fvec3_sub(b, a), t));
}

f32 fvec3_length(fvec3 a);
fvec3 fvec3_normalize(fvec3 a);
fvec3 fvec3_perpendicular(fvec3 v);
/* Rotate v about a unit axis by angle radians. */
fvec3 fvec3_rotate(fvec3 v, fvec3 axis, f32 angle);

/* Unit view direction for a yaw about +Y and a pitch above the horizon.
   Yaw 0 looks along -Z; positive yaw turns left (towards -X). */
fvec3 fvec3_from_yaw_pitch(f32 yaw, f32 pitch);

typedef struct {
    fmat4 relative_proj; /* projection of a world-space offset from the eye */
    fvec3 ray_x, ray_y, ray_forward; /* direction = normalize(x * ray_x + y * ray_y + ray_forward) */
} camera_projection_t;

/* Camera transforms evaluated in double, then rounded once for the GPU. */
camera_projection_t camera_projection(f64 yaw, f64 pitch, f64 fov_y, f64 aspect, f64 near_z, f64 far_z);

#endif
