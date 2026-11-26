#include "app/app.h"
#include "core/assert.h"
#include "core/math.h"

#include <math.h>

void app_set_fov(app_state_t *s, f32 degrees) {
    ASSERT(s != NULL);
    s->fov_y_rad = f32_clamp(degrees, APP_FOV_MIN_DEG, APP_FOV_MAX_DEG) * (PI_F32 / 180.0f);
}

void app_magnify(app_state_t *s, f32 zoom, f32 anchor_x, f32 anchor_y) {
    if (zoom == 1.0f)
        return;
    f32 old_fov = s->fov_y_rad;
    f64 t0 = tan(0.5 * old_fov);
    app_set_fov(s, (f32)(2.0 * atan(t0 / zoom) / (PI_F32 / 180.0f)));
    if (s->fov_y_rad == old_fov || s->fb_aspect <= 0.0f || (anchor_x == 0.0f && anchor_y == 0.0f))
        return;

    /* As in camera_projection, the eye-space ray is (x, y, -1).
       Match its unit world Y first, since yaw cannot change it. */
    f64 t1 = tan(0.5 * s->fov_y_rad);
    f64 u = (f64)anchor_x * s->fb_aspect;
    f64 x0 = u * t0, y0 = anchor_y * t0;
    f64 x1 = u * t1, y1 = anchor_y * t1;
    f64 p0 = s->walker.pitch;
    f64 sp = sin(p0), cp = cos(p0);
    f64 forward0 = cp - y0 * sp;
    f64 world_y = (sp + y0 * cp) / sqrt(1.0 + x0 * x0 + y0 * y0);
    /* sin(pitch + atan(y1)) gives the new ray's height in its pitch
       plane. An off-axis ray may have a smaller elevation range. */
    f64 height = world_y * sqrt(1.0 + x1 * x1 + y1 * y1) / hypot(1.0, y1);
    f64 angle = asin(fmax(-1.0, fmin(1.0, height)));
    /* Keep the continuous pitch solution when the anchor ray points
       across the vertical. The other solution can flip the yaw. */
    if (forward0 < 0.0)
        angle = PI_F64 - angle;
    f64 p1 = remainder(angle - atan(y1), 2.0 * PI_F64);
    f64 limit = WALKER_MAX_PITCH_RAD;
    p1 = fmax(-limit, fmin(limit, p1));

    /* With elevation set, match the horizontal bearing by adding the
       change in the ray's rightward angle from the walker's yaw. */
    f64 bearing0 = atan2(x0, forward0);
    f64 bearing1 = atan2(x1, cos(p1) - y1 * sin(p1));
    s->walker.yaw += remainder(bearing1 - bearing0, 2.0 * PI_F64);
    s->walker.pitch = p1;
}
