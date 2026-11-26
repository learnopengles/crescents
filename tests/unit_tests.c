#include "tap.h"
#include "ground_tests.h"
#include "props_tests.h"
#include "shadow_average_tests.h"
#include "mips_tests.h"

#include "app/app.h"
#include "core/arena.h"
#include "core/math.h"
#include "core/pacing.h"
#include "input/input.h"
#include "world/walker.h"
#include "world/eclipse.h"
#include "world/sky.h"
#include "world/shadow_reach.h"
#include "world/cells.h"
#include "world/test_scene.h"
#include "world/tree.h"
#include "world/tree_mesh.h"
#include "world/timezone.h"
#include "world/view.h"

#include <math.h>
#include <string.h>

static bool near(f32 a, f32 b, f32 tol) {
    return fabsf(a - b) <= tol;
}

static void test_arena(void) {
    tap_begin("arena");
    static u8 backing[1024];
    arena_t   a;
    arena_init(&a, backing, sizeof backing);
    void *p1 = arena_alloc(&a, 100, 8);
    void *p2 = arena_alloc(&a, 200, 16);
    (void)p1;
    TAP_OK(((uintptr_t)p2 & 15) == 0, "second allocation is 16-byte aligned");
}

static void test_math(void) {
    tap_begin("math");
    fvec3 f = fvec3_from_yaw_pitch(0.0f, 0.0f);
    TAP_OK(near(f.x, 0.0f, 1e-6f) && near(f.y, 0.0f, 1e-6f) && near(f.z, -1.0f, 1e-6f),
           "yaw 0, pitch 0 looks along -Z");
    fvec3 left = fvec3_from_yaw_pitch(PI_F32 * 0.5f, 0.0f);
    TAP_OK(near(left.x, -1.0f, 1e-6f), "positive yaw turns left, towards -X");
    fvec3 up = fvec3_from_yaw_pitch(0.3f, PI_F32 * 0.5f);
    TAP_OK(near(up.y, 1.0f, 1e-6f), "pitch +90 degrees looks straight up");
}

static const f64 CAMERA_PIXEL = 2.0 / 763.0;

/* Rotate about X and then about Y, separately from the projected basis. */
static void camera_to_world(f64 yaw, f64 pitch, f64 x, f64 y, f64 z, f64 out[3]) {
    f64 vertical = y * cos(pitch) - z * sin(pitch);
    f64 horizontal = y * sin(pitch) + z * cos(pitch);
    out[0] = x * cos(yaw) + horizontal * sin(yaw);
    out[1] = vertical;
    out[2] = horizontal * cos(yaw) - x * sin(yaw);
}

static void test_camera(void) {
    tap_begin("camera rays and projection");
    const fvec3 eyes[] = { { 0, 0, 0 }, { -1, 1.65f, 4 }, { 4.6f, 1.65f, -4.6f },
                           { 9, 12, -16 }, { -5, 7, 22 } };
    const f32 aspect = 1400.0f / 763, near_z = 0.05f, far_z = 300;
    const f32 clip[][2] = { { 0, 0 }, { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
    const f64 distances[] = { 0.05, 0.1, 0.5, 1, 5, 100, 300 };
    for (int zoom = 0; zoom < 2; zoom++) {
        f32 fov = (f32)((zoom == 0 ? 0.6 : 60.0) * PI_F64 / 180);
        f64 scale = tan(0.5 * fov), ray_px = 0, vertex_px = 0, posed_px = 0, source_px = 0, depth_err = 0;
        for (u32 e = 0; e < sizeof eyes / sizeof eyes[0]; e++) {
            fvec3 eye = eyes[e];
            for (int yi = -12; yi <= 12; yi++) {
                f32 yaw = (f32)(yi * 0.47);
                for (int pi = -8; pi <= 8; pi++) {
                    f32 pitch = (f32)(pi * 0.193);
                    camera_projection_t camera = camera_projection(yaw, pitch, fov, aspect, near_z, far_z);
                    f64 forward[3], right[3], up[3];
                    camera_to_world(yaw, pitch, 0, 0, -1, forward);
                    camera_to_world(yaw, pitch, 1, 0, 0, right);
                    camera_to_world(yaw, pitch, 0, 1, 0, up);
                    for (u32 i = 0; i < sizeof clip / sizeof clip[0]; i++) {
                        f32 x = clip[i][0], y = clip[i][1];
                        f64 exact[3];
                        camera_to_world(yaw, pitch, x * scale * aspect, y * scale, -1, exact);
                        f64 len = sqrt(exact[0] * exact[0] + exact[1] * exact[1] + exact[2] * exact[2]);
                        /* scene.glsl's view_ray, rounded to f32 at each operation. */
                        fvec3 ray = fvec3_normalize(fvec3_add(
                            fvec3_add(fvec3_scale(camera.ray_x, x), fvec3_scale(camera.ray_y, y)),
                            camera.ray_forward));
                        f64 ray_error = hypot(hypot(ray.x - exact[0] / len, ray.y - exact[1] / len),
                                          ray.z - exact[2] / len) / (CAMERA_PIXEL * scale);
                        ray_px = fmax(ray_px, ray_error);
                        const u32 depths = sizeof distances / sizeof distances[0];
                        for (u32 d = 0; d < depths + 2; d++) {
                            bool source = d == depths, posed = d == depths + 1;
                            f64 distance = source ? 1 : posed ? near_z : distances[d];
                            fvec3 point = { (f32)(distance * exact[0]), (f32)(distance * exact[1]),
                                            (f32)(distance * exact[2]) };
                            fvec3 local = posed ? (fvec3){ 0.21f, 0.35f, -0.49f } : (fvec3){ 0 };
                            fvec3 drift = posed ? (fvec3){ -0.07f, 0.01f, 0.11f } : (fvec3){ 0 };
                            fvec3 anchor = fvec3_sub(fvec3_sub(fvec3_add(eye, point), local), drift);
                            f64 offset[3] = { (f64)anchor.x - eye.x + local.x + drift.x,
                                              (f64)anchor.y - eye.y + local.y + drift.y,
                                              (f64)anchor.z - eye.z + local.z + drift.z };
                            if (source) {
                                offset[0] = point.x;
                                offset[1] = point.y;
                                offset[2] = point.z;
                            }
                            f64 cx = 0, cy = 0, cz = 0;
                            for (int k = 0; k < 3; k++) {
                                cx += offset[k] * right[k];
                                cy += offset[k] * up[k];
                                cz += offset[k] * forward[k];
                            }
                            fvec3 relative = source ? point : fvec3_add(
                                fvec3_add(fvec3_sub(anchor, eye), local), drift);
                            const f32 *a = camera.relative_proj.m;
                            f32 q[4];
                            for (int row = 0; row < 4; row++)
                                q[row] = a[row] * relative.x + a[4 + row] * relative.y +
                                         a[8 + row] * relative.z + a[12 + row];
                            f64 error = hypot((q[0] / q[3] - cx / (cz * scale * aspect)) * aspect,
                                              q[1] / q[3] - cy / (cz * scale)) / CAMERA_PIXEL;
                            if (source)
                                source_px = fmax(source_px, error);
                            else if (posed)
                                posed_px = fmax(posed_px, error);
                            else
                                vertex_px = fmax(vertex_px, error);
                            if (d == 0 || d == depths - 1) {
                                f64 exact_depth = (cz - near_z) / cz * (far_z / ((f64)far_z - near_z));
                                depth_err = fmax(depth_err, fabs(q[2] / q[3] - exact_depth));
                            }
                        }
                    }
                }
            }
        }
        printf("# %.1f deg: ray %.6f px, solid %.6f px, posed %.6f px, source %.6f px, depth error %.8g\n",
               zoom == 0 ? 0.6 : 60.0, ray_px, vertex_px, posed_px, source_px, depth_err);
        TAP_OK(ray_px <= 0.05, "centre and corner rays within 0.05 px");
        TAP_OK(vertex_px <= 0.05 && posed_px <= 0.05 && source_px <= 0.05,
               "solid and posed vertices and point sources within 0.05 px");
        if (zoom == 0)
            TAP_OK(depth_err < 1e-6, "perspective depth agrees with the near and far plane formula");
    }
}

static void test_walker(void) {
    tap_begin("walker");
    walker_t w;
    walker_init(&w);
    w = (walker_t){ .x = 0.0f, .z = 0.0f, .yaw = 0.0f };
    walker_input_t forward = { .move_y = 1.0f };
    for (int i = 0; i < 60; i++)
        walker_step(&w, &forward, 1.0f / 60.0f);
    TAP_OK(near(w.z, -WALKER_WALK_SPEED_M_S, 1e-3f) && near(w.x, 0.0f, 1e-4f),
           "one second forward at yaw 0 moves the walk speed along -Z");

    w = (walker_t){ .yaw = PI_F32 * 0.5f };
    for (int i = 0; i < 60; i++)
        walker_step(&w, &forward, 1.0f / 60.0f);
    TAP_OK(near(w.x, -WALKER_WALK_SPEED_M_S, 1e-3f), "forward follows the yaw");

    w = (walker_t){ .z = 2.0f };
    walker_input_t strafe = { .move_x = 1.0f };
    for (int i = 0; i < 60; i++)
        walker_step(&w, &strafe, 1.0f / 60.0f);
    TAP_OK(near(w.x, WALKER_WALK_SPEED_M_S, 1e-3f), "strafe right at yaw 0 moves along +X");

    walker_input_t run = { .move_y = 1.0f, .run = true };
    for (int i = 0; i < 6000; i++)
        walker_step(&w, &run, 1.0f / 60.0f);
    f32 limit = WORLD_SLAB_HALF_SIZE_M - WALKER_EDGE_MARGIN_M;
    TAP_OK(near(w.z, -limit, 1e-4f), "the walker cannot leave the slab");

    walker_input_t look_up = { .turn_pitch = 10.0f };
    walker_step(&w, &look_up, 1.0f / 60.0f);
    TAP_OK(near(w.pitch, WALKER_MAX_PITCH_RAD, 1e-6f), "pitch stops short of straight up");
}

/* Independent view basis, with double-precision dot products. */
static void sun_camera_direction(f64 yaw, f64 pitch, fvec3 sun, double out[3]) {
    double sy = sin(yaw), cy = cos(yaw), sp = sin(pitch), cp = cos(pitch);
    double right[3] = { cy, 0, -sy };
    double up[3] = { sy * sp, cp, cy * sp };
    double back[3] = { sy * cp, -sp, cy * cp };
    out[0] = right[0] * sun.x + right[1] * sun.y + right[2] * sun.z;
    out[1] = up[0] * sun.x + up[1] * sun.y + up[2] * sun.z;
    out[2] = back[0] * sun.x + back[1] * sun.y + back[2] * sun.z;
}

static void replay_sun(const eclipse_place_t *place, f32 start, int speed, int frames, f64 tolerance) {
    const f64 scale = tan(0.3 * PI_F64 / 180) * CAMERA_PIXEL;
    eclipse_state_t old = eclipse_state_for_place(start, place);
    struct {
        f64 yaw, pitch, x, y, worst;
    } views[2] = { 0 };
    /* Place the initial rays at the centre and 150 px away in both axes.
       Elevation fixes pitch first, then horizontal bearing fixes yaw. */
    f64 horizontal = hypot(old.sun_dir.x, old.sun_dir.z);
    f64 elevation = old.sun_dir.y / hypot(horizontal, old.sun_dir.y);
    for (int v = 0; v < 2; v++) {
        f64 offset = v * 150 * scale;
        f64 pitch = asin(elevation * sqrt((1 + 2 * offset * offset) / (1 + offset * offset))) - atan(offset);
        f64 yaw = atan2(-old.sun_dir.x, -old.sun_dir.z) + atan2(offset, cos(pitch) - offset * sin(pitch));
        f64 before[3];
        sun_camera_direction(yaw, pitch, old.sun_dir, before);
        views[v].yaw = yaw;
        views[v].pitch = pitch;
        views[v].x = before[0] / before[2];
        views[v].y = before[1] / before[2];
    }

    f64 ut = old.ut_s;
    int calls = 0;
    while (calls < frames && ut < place->c4_ut) {
        ut = fmin(ut + (f64)(1.0f / 60.0f) * speed, place->c4_ut);
        eclipse_state_t next = eclipse_state_for_place(eclipse_travel_for_ut(ut, place), place);
        for (int v = 0; v < 2; v++) {
            f64 after[3];
            walker_follow_direction(&views[v].yaw, &views[v].pitch, old.sun_dir, next.sun_dir);
            sun_camera_direction(views[v].yaw, views[v].pitch, next.sun_dir, after);
            f64 error = hypot(after[0] / after[2] - views[v].x, after[1] / after[2] - views[v].y) / scale;
            views[v].worst = fmax(views[v].worst, error);
        }
        calls++;
        old = next;
    }
    printf("# start %.2f, %2dx, %4d calls: centre %.3g px, offset %.3g px\n",
           (f64)start, speed, calls, views[0].worst, views[1].worst);
    TAP_OK(views[0].worst <= tolerance && views[1].worst <= tolerance,
           "centred and off-centre sun stay at their starting pixels");
}

static void test_walker_sun_follow(void) {
    tap_begin("walker sun follow");
    const eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    replay_sun(&place, 0.30f, 1, 3600, 0.3);
    replay_sun(&place, 0.45f, 60, 3600, 0.3);
    replay_sun(&place, 0, 60, 20000, 1.0); /* stops at fourth contact */

    f64 yaw = 0.0, pitch = 0.0;
    walker_follow_direction(&yaw, &pitch, (fvec3){ sqrtf(0.75f), 0.5f, 0.0f },
                            (fvec3){ 0.0f, 1.0f, 0.0f });
    TAP_OK(yaw == 0.0f && pitch == 0.0f, "an unreachable elevation leaves the camera unchanged");
    walker_follow_direction(&yaw, &pitch, (fvec3){ 0.0f, 0.0f, -1.0f },
                            (fvec3){ 0.0f, 1.0f, 0.0f });
    TAP_OK(yaw == 0.0f && pitch == 0.0f, "a solution beyond the pitch limit leaves the camera unchanged");
}

/* The title view against a projection by an independent camera basis, and
   the flight from it against the slab and the tree's crown (the reach and
   height bounded in "tree envelope"). */
static void test_view(void) {
    tap_begin("title view and flight");
    const f32 aspects[4] = { 390.0f / 844.0f, 1.0f, 1400.0f / 900.0f, 844.0f / 390.0f };
    bool inside = true, fills = true;
    for (int a = 0; a < 4; a++) {
        view_pose_t v = view_title(aspects[a]);
        double t = tan(0.5 * v.fov_y_rad), widest = 0;
        for (int i = 0; i < 8; i++) {
            fvec3 corner = { (i & 1) ? 5.0f : -5.0f, (i & 2) ? 0.0f : -0.4f, (i & 4) ? 5.0f : -5.0f };
            double c[3];
            sun_camera_direction(v.yaw, v.pitch, fvec3_sub(corner, v.eye), c);
            double x = c[0] / (-c[2] * t * aspects[a]), y = c[1] / (-c[2] * t);
            inside = inside && fabs(x) <= 1 - VIEW_TITLE_MARGIN + 1e-4 && fabs(y) <= 1 - VIEW_TITLE_MARGIN + 1e-4;
            widest = fmax(widest, fmax(fabs(x), fabs(y)));
        }
        fills = fills && widest > 0.6;
    }
    TAP_OK(inside, "the slab is inside the title's frame with its margin, portrait to wide");
    TAP_OK(fills, "and fills most of it");

    walker_t w;
    walker_init(&w);
    view_pose_t to = { walker_eye(&w), w.yaw, w.pitch, 60.0f * PI_F32 / 180.0f };
    view_pose_t start = view_flight(1.5f, &to, 0.0f), title = view_title(1.5f);
    view_pose_t end = view_flight(1.5f, &to, 1.0f);
    TAP_OK(near(start.eye.x, title.eye.x, 1e-3f) && near(start.eye.y, title.eye.y, 1e-3f) &&
               near(start.eye.z, title.eye.z, 1e-3f) && near(start.fov_y_rad, title.fov_y_rad, 1e-5f) &&
               end.eye.x == to.eye.x && end.yaw == to.yaw && end.fov_y_rad == to.fov_y_rad,
           "the flight starts at the title view and ends at the walker's");
    f32 lowest = 1e9f, crown = 1e9f;
    for (int a = 0; a < 4; a++)
        for (int i = 0; i <= 1000; i++) {
            fvec3 e = view_flight(aspects[a], &to, (f32)i / 1000.0f).eye;
            lowest  = fminf(lowest, e.y);
            if (e.y < 5.3f)
                crown = fminf(crown, hypotf(e.x - TREE_BASE_X, e.z - TREE_BASE_Z));
        }
    TAP_OK(lowest >= 0.3f && crown > 4.2f, "the flight stays above the ground and clear of the crown");
}

static void test_input(void) {
    tap_begin("input");
    input_state_t s        = { 0 };
    const f32     fb_width = 1000.0f;

    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_KEY_DOWN, .key = INPUT_KEY_FORWARD }, fb_width, 600.0f, 1.0f);
    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_KEY_DOWN, .key = INPUT_KEY_RIGHT }, fb_width, 600.0f, 1.0f);
    input_frame_t f = input_take_frame(&s, 1.0f, 1.0f, 0.0);
    TAP_OK(near(sqrtf(f.move_x * f.move_x + f.move_y * f.move_y), 1.0f, 1e-5f),
           "a diagonal is no faster than straight ahead");

    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_FOCUS_LOST }, fb_width, 600.0f, 1.0f);
    f = input_take_frame(&s, 1.0f, 1.0f, 0.0);
    TAP_OK(f.move_x == 0.0f && f.move_y == 0.0f, "losing focus releases held keys");

    for (int hz = 30; hz <= 120; hz *= 4) {
        input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_KEY_DOWN, .key = INPUT_KEY_LOOK_LEFT }, fb_width, 600.0f, 1.0f);
        input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_KEY_DOWN, .key = INPUT_KEY_LOOK_UP }, fb_width, 600.0f, 1.0f);
        walker_t w = { 0 };
        for (int i = 0; i < hz; i++) {
            f = input_take_frame(&s, 2.0f, 1.0f, (i + 1.0) / hz);
            walker_step(&w, &(walker_input_t){ .move_x = f.move_x, .move_y = f.move_y,
                                               .turn_yaw = f.turn_yaw, .turn_pitch = f.turn_pitch }, 1.0f / hz);
        }
        TAP_OK(near(w.yaw, 1.5707963f, 1e-6f) && near(w.pitch, 1.5533430f, 1e-6f) && w.x == 0 && w.z == 0,
               "a one-second hold turns left 90 degrees in place and tilts up to 89 degrees");
        input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_FOCUS_LOST }, fb_width, 600.0f, 1.0f);
    }

    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_KEY_DOWN, .key = INPUT_KEY_LOOK_RIGHT, .time_s = 3.0 }, fb_width, 600.0f, 1.0f);
    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_KEY_UP, .key = INPUT_KEY_LOOK_RIGHT, .time_s = 3.02 }, fb_width, 600.0f, 1.0f);
    f = input_take_frame(&s, 1.0f, 0.01f, 3.1);
    TAP_OK(near(f.turn_yaw, -0.0003141593f, 1e-8f), "at 100x a 20 ms tap between draws turns right 0.018 degrees");
}

static void test_touch_corner(void) {
    tap_begin("walk corner");
    /* Hand-computed right and top edges in framebuffer pixels. The first two
       sizes hit the CSS caps. The smaller portrait and landscape hit half size. */
    const struct {
        f32 width, height, dpi, right, top;
    } cases[] = {
        { 1400, 1800, 2, 640, 1040 },
        { 2800, 2400, 3, 960, 1260 },
        { 900, 1400, 2, 450, 700 },
        { 1800, 900, 3, 900, 450 },
    };
    for (u32 i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        for (u32 edge = 0; edge < 3; edge++) {
            input_state_t s = { 0 };
            f32 x = cases[i].right - (edge != 1);
            f32 y = cases[i].top + (edge != 2);
            f32 dpi = cases[i].dpi;
            input_event_t down = { .kind = INPUT_EVENT_TOUCH_DOWN, .id = 1, .x = x, .y = y };
            input_event_t move = { .kind = INPUT_EVENT_TOUCH_MOVE, .id = 1, .x = x, .y = y - 35 * dpi };
            input_apply(&s, &down, cases[i].width, cases[i].height, dpi);
            input_apply(&s, &move, cases[i].width, cases[i].height, dpi);
            input_frame_t f = input_take_frame(&s, dpi, 1.0f, 0.0);
            if (edge == 0) {
                TAP_OK(near(f.move_y, 0.5f, 1e-6f) && f.turn_pitch == 0.0f,
                       "just inside both edges, a 35 CSS px drag walks at half speed");
            } else {
                TAP_OK(f.move_y == 0.0f && near(f.turn_pitch, 0.0875f, 1e-6f),
                       "on either edge, a 35 CSS px drag looks up by 0.0875 radians");
            }
        }
    }
}

/* For the gesture tests, this framebuffer and dpi give a corner of x < 320, y > 300. */
static void send_touch(input_state_t *s, input_event_kind_t kind, u64 id, f32 x, f32 y) {
    input_apply(s, &(input_event_t){ .kind = kind, .id = id, .x = x, .y = y }, 1000, 600, 1);
}

static void test_touch_gestures(void) {
    tap_begin("touch gestures");
    input_state_t s = { 0 };
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 7, 100, 500);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 7, 100, 465);
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 9, 200, 250);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 9, 230, 240);
    input_frame_t f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(near(f.move_y, 0.5f, 1e-6f) && near(f.turn_yaw, -0.075f, 1e-6f) &&
           near(f.turn_pitch, 0.025f, 1e-6f) && f.zoom == 1,
           "the corner stick walks while an upper-left drag looks");

    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 11, 230, 340);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.turn_yaw == 0 && f.turn_pitch == 0 && f.zoom == 1, "starting a pinch does not snap the view");
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 13, 150, 510);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 13, 600, 400);
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 15, 600, 200);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 15, 150, 350);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 11, 230, 390);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 9, 230, 190);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(near(f.zoom, 2, 1e-6f) && f.turn_yaw == 0 && f.turn_pitch == 0 && near(f.move_y, 0.5f, 1e-6f),
           "100 to 150 to 200 px multiplies zoom by two, with walking and no turn; extra fingers are ignored");
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.zoom == 1, "pinch magnification is reported once");

    send_touch(&s, INPUT_EVENT_TOUCH_UP, 9, 230, 190);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.turn_yaw == 0 && f.turn_pitch == 0 && f.zoom == 1, "lifting a pinch finger does not snap the view");
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 11, 250, 380);
    send_touch(&s, INPUT_EVENT_TOUCH_UP, 7, 100, 465);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.move_y == 0 && near(f.turn_yaw, -0.05f, 1e-6f) && near(f.turn_pitch, 0.025f, 1e-6f) && f.zoom == 1,
           "the remaining finger looks from its last position and lifting the stick stops walking");

    s = (input_state_t){ 0 };
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 7, 100, 500);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 7, 150, 500);
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 9, 250, 500);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.move_x == 0 && f.zoom == 1, "a second corner finger stops the stick without a zoom jump");
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 7, 50, 500);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.move_x == 0 && f.turn_yaw == 0 && near(f.zoom, 2, 1e-6f),
           "two corner fingers pinch from the stick finger's current position");

    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 11, 100, 550);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 11, 100, 515);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 7, 150, 500);
    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_FOCUS_LOST }, 1000, 600, 1);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 7, 50, 500);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 9, 275, 500);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 11, 100, 500);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.move_x == 0 && f.move_y == 0 && f.turn_yaw == 0 && f.turn_pitch == 0 && f.zoom == 1,
           "focus loss releases the stick and both free fingers and discards the pending pinch");
}

static void test_pinch_threshold(void) {
    tap_begin("pinch minimum distance");
    input_state_t s = { 0 };
    input_apply(&s, &(input_event_t){ .kind = INPUT_EVENT_TOUCH_DOWN, .id = 1, .x = 800, .y = 200 }, 1000, 600, 2);
    input_event_t finger = { .kind = INPUT_EVENT_TOUCH_DOWN, .id = 2, .x = 832, .y = 200 };
    input_apply(&s, &finger, 1000, 600, 2);
    finger.kind = INPUT_EVENT_TOUCH_MOVE;
    finger.x = 820;
    input_apply(&s, &finger, 1000, 600, 2);
    input_frame_t f = input_take_frame(&s, 2, 1, 0);
    TAP_OK(f.zoom == 1 && f.turn_yaw == 0, "32 to 20 px skips the ratio at dpi 2");
    finger.x = 850;
    input_apply(&s, &finger, 1000, 600, 2);
    f = input_take_frame(&s, 2, 1, 0);
    TAP_OK(f.zoom == 1 && f.turn_yaw == 0, "20 to 50 px also skips the ratio");
    finger.x = 832;
    input_apply(&s, &finger, 1000, 600, 2);
    f = input_take_frame(&s, 2, 1, 0);
    TAP_OK(near(f.zoom, 0.64f, 1e-6f), "50 to 32 px counts at exactly 16 CSS px");
}

static void test_pinch_midpoint(void) {
    tap_begin("pinch midpoint");
    input_state_t s = { 0 };
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 1, 500, 150);
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 2, 600, 150);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 2, 700, 150);
    send_touch(&s, INPUT_EVENT_TOUCH_UP, 2, 700, 150);
    send_touch(&s, INPUT_EVENT_TOUCH_DOWN, 3, 500, 250);
    input_frame_t f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(near(f.zoom, 2, 1e-6f) && near(f.zoom_x, 0.2f, 1e-6f) && near(f.zoom_y, 0.5f, 1e-6f),
           "the 600,150 midpoint belongs to the pinch that changed distance, even if a finger is replaced before draw");
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 3, 500, 350);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(near(f.zoom, 2, 1e-6f) && near(f.zoom_x, 0, 1e-6f) && near(f.zoom_y, 1.0f / 6.0f, 1e-6f),
           "the replacement finger gives the new midpoint 500,250");
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 1, 530, 150);
    send_touch(&s, INPUT_EVENT_TOUCH_MOVE, 3, 530, 350);
    f = input_take_frame(&s, 1, 1, 0);
    TAP_OK(f.zoom == 1 && f.turn_yaw == 0 && f.turn_pitch == 0, "translating both fingers by 30 px gives no zoom or turn");
}

/* Construct each ray by forward rotation of a point on the camera's image
   plane, then compare the two rays by cross and dot products. */
static void pinch_ray(const app_state_t *app, f32 x, f32 y, f64 ray[3]) {
    f64 t = tan(0.5 * app->fov_y_rad);
    camera_to_world((f32)app->walker.yaw, (f32)app->walker.pitch, x * t * app->fb_aspect, y * t, -1, ray);
}

static f64 ray_separation(const f64 a[3], const f64 b[3]) {
    f64 cx = a[1] * b[2] - a[2] * b[1];
    f64 cy = a[2] * b[0] - a[0] * b[2];
    f64 cz = a[0] * b[1] - a[1] * b[0];
    return atan2(sqrt(cx * cx + cy * cy + cz * cz), a[0] * b[0] + a[1] * b[1] + a[2] * b[2]);
}

static void test_app_zoom(void) {
    tap_begin("anchored pinch zoom");
    const struct {
        f32 x, y, aspect;
    } anchors[] = {
        { 0, 0, 390.0f / 844.0f },
        { -0.85f, 0.92f, 390.0f / 844.0f },
        { 0.99f, -0.28f, 844.0f / 390.0f },
    };
    const f32 factors[] = { 2, 0.5f, 2, 3, 5 };
    for (u32 a = 0; a < sizeof anchors / sizeof anchors[0]; a++) {
        for (int pitch = 0; pitch <= 40; pitch += 40) {
            app_state_t app = { .fb_aspect = anchors[a].aspect, .walker = { .yaw = -0.87, .pitch = pitch * PI_F64 / 180 } };
            app_set_fov(&app, 60);
            bool anchored = true;
            f64 worst = 0;
            for (u32 i = 0; i < sizeof factors / sizeof factors[0]; i++) {
                f64 before[3], after[3];
                pinch_ray(&app, anchors[a].x, anchors[a].y, before);
                app_magnify(&app, factors[i], anchors[a].x, anchors[a].y);
                pinch_ray(&app, anchors[a].x, anchors[a].y, after);
                f64 error = ray_separation(before, after);
                anchored &= error < 1e-4;
                worst = fmax(worst, error);
            }
            printf("# anchor %g,%g at %d degrees pitch, worst ray error %.3g rad\n",
                   (f64)anchors[a].x, (f64)anchors[a].y, pitch, worst);
            TAP_OK(anchored, "zoom in, out and to 30x in steps keeps the anchor ray");
            f64 expected = 2.0 * atan(tan(PI_F64 / 6.0) / 30.0);
            TAP_OK(near(app.fov_y_rad, (f32)expected, 1e-6f), "30x projection magnification gives the expected field of view");
        }
    }

    app_state_t app = { .fb_aspect = 2, .walker = { .yaw = -0.87, .pitch = PI_F64 / 4.0 } };
    app_set_fov(&app, 60);
    const f64 yaw = app.walker.yaw, pitch = app.walker.pitch;
    app_magnify(&app, 2, 0, 0);
    f32 expected = (f32)(2.0 * atan(tan(PI_F64 / 6.0) / 2.0));
    TAP_OK(app.walker.yaw == yaw && app.walker.pitch == pitch && near(app.fov_y_rad, expected, 1e-6f),
           "a centred 2x pinch gives a 32.2 degree FOV with no turn");

    f64 before[3], after[3];
    pinch_ray(&app, 0.9f, -0.2f, before);
    app_magnify(&app, 1000, 0.9f, -0.2f);
    pinch_ray(&app, 0.9f, -0.2f, after);
    TAP_OK(near(app.fov_y_rad, (f32)(0.6 * PI_F64 / 180.0), 1e-7f) && ray_separation(before, after) < 1e-4,
           "the last step to 0.6 degrees anchors using the clamped FOV");
    for (int i = 0; i < 2; i++) {
        app_set_fov(&app, i == 0 ? 0.6f : 60.0f);
        f64 from_yaw = app.walker.yaw, from_pitch = app.walker.pitch;
        f32 from_fov = app.fov_y_rad;
        app_magnify(&app, i == 0 ? 2 : 0.5f, 0.7f, -0.8f);
        TAP_OK(app.fov_y_rad == from_fov && app.walker.yaw == from_yaw && app.walker.pitch == from_pitch,
               "pinching past the existing FOV limit changes neither FOV nor aim");
    }
    for (int sign = -1; sign <= 1; sign += 2) {
        app_set_fov(&app, 60);
        app.walker.pitch = sign * 88.0 * PI_F64 / 180.0;
        /* At x = 0 the elevation is pitch plus the anchor's vertical
           offset. Here the offset drops from 1.65 to 0.055 degrees. */
        app_magnify(&app, 30, 0, sign * 0.05f);
        TAP_OK(near((f32)app.walker.pitch, (f32)(sign * 89.0 * PI_F64 / 180.0), 1e-6f),
               "when preserving the ray would turn beyond 89 degrees, pitch stops at the limit");
    }

    app_set_fov(&app, 60);
    app.walker.yaw = yaw;
    app.walker.pitch = 69.0 * PI_F64 / 180.0;
    /* This ray starts 99 degrees up from the horizon in the pitch plane.
       It can stay past the zenith by pitching up about 14 degrees. */
    pinch_ray(&app, 0, 1, before);
    app_magnify(&app, 2, 0, 1);
    pinch_ray(&app, 0, 1, after);
    TAP_OK(app.walker.yaw == yaw && ray_separation(before, after) < 1e-4,
           "an anchor beyond the zenith stays on its ray without turning the view around");

    app_set_fov(&app, 5);
    app.walker.pitch = 80.0 * PI_F64 / 180.0;
    /* At the right edge of the 60 degree view, even a vertical optical
       axis would put this ray below 41 degrees of elevation. */
    app_magnify(&app, 0.05f, 1, 0);
    TAP_OK(near((f32)app.walker.pitch, (f32)(89.0 * PI_F64 / 180.0), 1e-6f) && isfinite(app.walker.yaw),
           "zooming out to an unreachable edge elevation saturates the pitch");
}

/* Independent double-precision oracles: no production visibility, intensity,
   sequence mapping or direction helpers are used to generate expectations. */
static double oracle_intensity(double r2) {
    double mu = sqrt(fmax(0.0, 1.0 - r2));
    return 1 - ECLIPSE_LIMB_U * (1 - mu) - ECLIPSE_LIMB_V * (1 - mu * mu);
}

static bool oracle_visible(const eclipse_state_t *s, double x, double y) {
    double dx = x - s->moon_x, dy = y - s->moon_y, k = s->moon_ratio;
    return x * x + y * y <= 1 && dx * dx + dy * dy > k * k;
}

static double oracle_visible_area(const eclipse_state_t *s, int size) {
    double total = 0, visible = 0;
    for (int j = 0; j < size; j++) {
        double y = -1 + (j + 0.5) * 2 / size;
        for (int i = 0; i < size; i++) {
            double x = -1 + (i + 0.5) * 2 / size, r2 = x * x + y * y;
            if (r2 > 1)
                continue;
            total += 1;
            if (oracle_visible(s, x, y))
                visible += 1;
        }
    }
    return visible / total;
}

static void test_eclipse_geometry(void) {
    const eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    tap_begin("eclipse geometry");
    double pi = acos(-1.0);
    TAP_OK(near(eclipse_obscuration(1, 1), 2.0 / 3 - sqrt(3) / (2 * pi), 1e-5f),
           "equal circles at unit distance match the closed-form lens");
    TAP_OK(eclipse_obscuration(2, 1) == 0 && eclipse_obscuration(3, 1) == 0,
           "external contact and separated discs cover no area");
    TAP_OK(eclipse_obscuration(0.25f, 1.25f) == 1 && eclipse_obscuration(0.1f, 1.25f) == 1,
           "larger moon contains the sun at and inside internal contact");
    TAP_OK(near(eclipse_obscuration(0.2f, 0.5f), 0.25f, 1e-7f),
           "contained smaller moon covers its squared radius");
    bool decreasing = true;
    float previous = 1;
    for (int i = 1; i <= 20; i++) {
        float value = eclipse_obscuration(2.0f * i / 20, 1);
        decreasing &= value < previous;
        previous = value;
    }
    TAP_OK(decreasing, "lens area strictly decreases across twenty separations");
    const float distances[] = { 0.3f, 0.8f, 1.5f };
    for (int i = 0; i < 3; i++) {
        eclipse_state_t s = { .moon_x = distances[i], .moon_ratio = place.moon_ratio };
        TAP_OK(fabs(eclipse_obscuration(distances[i], place.moon_ratio) -
                    (1 - oracle_visible_area(&s, 1024))) < 0.002,
               "lens agrees with independent million-point area count");
    }
    const float sliders[] = { 0.1f, 0.5f, 0.9f, 0.99f };
    for (int i = 0; i < 4; i++) {
        eclipse_state_t s = eclipse_state_from_slider_at_place(sliders[i], &place);
        TAP_OK(near(s.obscuration, sliders[i], 1e-4f), "partial slider equals obscuration");
    }
    eclipse_state_t start = eclipse_state_from_slider_at_place(0, &place), end = eclipse_state_from_slider_at_place(1, &place);
    TAP_OK(start.separation == 1 + place.moon_ratio && start.visible_flux_rgb[1] == 1,
           "slider zero is exact external contact with full flux");
    TAP_OK(end.separation == 0 && end.obscuration == 1 && end.visible_flux_rgb[1] == 0,
           "slider one is centred totality with zero flux");
    TAP_OK(eclipse_state_from_slider_at_place(0.99f, &place).visible_flux_rgb[1] > 0,
           "last partial slider position still has visible flux");
    bool total_before_end = false, monotone = true;
    previous = start.separation;
    for (int i = 1; i <= 200; i++) {
        eclipse_state_t s = eclipse_state_from_slider_at_place(i / 200.0f, &place);
        monotone &= s.separation <= previous;
        previous = s.separation;
    }
    for (int i = 1; i < 100; i++)
        total_before_end |= eclipse_state_from_slider_at_place(0.99f + i * 0.0001f, &place).obscuration == 1;
    TAP_OK(monotone && total_before_end, "separation never increases and totality starts before slider one");
    eclipse_state_t low = eclipse_state_from_slider_at_place(-1, &place), high = eclipse_state_from_slider_at_place(2, &place);
    TAP_OK(low.separation == start.separation && high.separation == end.separation,
           "slider clamps both endpoints");
}

static void test_eclipse_travel(void) {
    const eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    tap_begin("eclipse slider travel");
    const double k = place.moon_ratio;
    TAP_OK(fabs(eclipse_state_for_place(0.40f, &place).obscuration - 0.99) < 1e-4 &&
           fabs(eclipse_state_for_place(0.60f, &place).obscuration - 0.99) < 1e-4,
           "travel 0.40 and 0.60 are 99% obscuration");
    TAP_OK(eclipse_state_for_place(0.5f, &place).separation == 0, "travel 0.5 is mid-totality");
    TAP_OK(fabs(eclipse_state_for_place(0.0f, &place).separation - (1 + k)) < 1e-6 &&
           fabs(eclipse_state_for_place(1.0f, &place).separation - (1 + k)) < 1e-6,
           "travel 0 and 1 are first and fourth contact");

    /* NASA central-path durations at the tangent limits, 18:10, 18:42,
       19:15:41 (interpolated), and 19:32 UT. The individual UTC contacts
       are independent fundamental-plane inner-cone roots at those observers.
       https://eclipse.gsfc.nasa.gov/SEpath/SEpath2001/SE2024Apr08Tpath.html */
    const struct {
        double max_ut, c2, c3, duration;
    } observed[] = {
        { 0, 59935.212, 60061.495, 126.3 },     { 65400, 65266.618, 65533.734, 267.2 },
        { 67320, 67188.668, 67451.297, 262.7 }, { 69341, 69224.797, 69456.838, 232.1 },
        { 70320, 70217.185, 70422.391, 205.2 }, { 86400, 71604.970, 71729.046, 124.2 },
    };
    bool times = true, aperture_ok = true;
    for (u32 i = 0; i < sizeof observed / sizeof observed[0]; i++) {
        eclipse_place_t p = eclipse_place_from_path(eclipse_path_from_ut(observed[i].max_ut));
        times &= fabs(p.c2_ut - observed[i].c2) < 0.5 && fabs(p.c3_ut - observed[i].c3) < 0.5 &&
                 fabs(p.c3_ut - p.c2_ut - observed[i].duration) < 0.5;
        const f32 travels[] = { nextafterf(.475f, 0), .475f, nextafterf(.475f, 1), .5f,
                                nextafterf(.525f, 0), .525f, nextafterf(.525f, 1) };
        for (u32 j = 0; j < sizeof travels / sizeof travels[0]; j++) {
            eclipse_state_t      e       = eclipse_state_for_place(travels[j], &p);
            bool                 partial = j == 0 || j == 6;
            bool                 lit     = partial && !(i == 0 && j == 0) && !(i == 5 && j == 6);
            eclipse_sun_sample_t rays[4];
            u32                  cursor = 0, n = eclipse_sun_samples(&e, &cursor, rays, 4);
            aperture_ok &= eclipse_travel_for_ut(e.ut_s, &p) == travels[j] && n == (lit ? 4u : 0u);
            for (int c = 0; c < 3; c++)
                aperture_ok &= (e.visible_flux_rgb[c] > 0) == partial &&
                               (e.direct_flux_rgb[c] > 0) == lit && e.visible_flux_rgb[c] >= 0 &&
                               e.direct_flux_rgb[c] >= 0;
            for (u32 r = 0; r < n; r++)
                aperture_ok &= oracle_visible(&e, rays[r].x, rays[r].y) &&
                               e.sun_dir.y + ECLIPSE_SUN_TAN_RADIUS * e.sun_up.y * rays[r].y > 0;
        }
    }
    TAP_OK(times,
           "inner contacts agree with independent UT roots and six NASA durations within 0.5 s");
    TAP_OK(aperture_ok, "contact round trips preserve exact darkness and the first exposed solar "
                        "rays at both limbs");
    /* eclipse_travel_for_ut against bisection on the forward map's UT, at three
       places along the path: across the partial phases, the thin crescent and
       the middle of totality, before and after maximum. */
    const f32 paths[3] = { 0.12f, eclipse_reference_path(), 0.9f };
    const double offsets_s[] = { -4000, -2500, -900, -200, -100, -40, -5, 0, 7, 60, 130, 1500, 3800 };
    double worst_travel = 0, worst_ut = 0;
    bool   outside_ok = true;
    for (int p = 0; p < 3; p++) {
        eclipse_place_t at = eclipse_place_from_path(paths[p]);
        for (size_t i = 0; i < sizeof offsets_s / sizeof offsets_s[0]; i++) {
            double ut = at.max_ut + offsets_s[i];
            if (ut <= at.c1_ut || ut >= at.c4_ut)
                continue;
            double lo = 0, hi = 1;
            for (int it = 0; it < 40; it++) {
                double mid = 0.5 * (lo + hi);
                if (eclipse_state_for_place((f32)mid, &at).ut_s < ut)
                    lo = mid;
                else
                    hi = mid;
            }
            f32 travel   = eclipse_travel_for_ut(ut, &at);
            worst_travel = fmax(worst_travel, fabs(travel - 0.5 * (lo + hi)));
            worst_ut     = fmax(worst_ut, fabs(eclipse_state_for_place(travel, &at).ut_s - ut));
        }
        outside_ok = outside_ok && eclipse_travel_for_ut(at.c1_ut - 1, &at) == 0.0f &&
                     eclipse_travel_for_ut(at.c4_ut + 1, &at) == 1.0f;
    }
    TAP_OK(outside_ok, "before first contact the travel is 0, after fourth 1");
    TAP_OK(worst_travel < 2e-6, "travel for a UT matches bisection on the forward map");
    TAP_OK(worst_ut < 0.005, "and gives back that UT within 5 ms");
}

/* Timeanddate.com, Total Solar Eclipse of 8 April 2024, local circumstances
   pages for the coordinates below (latitude and longitude, north and east
   positive). The check computes each site's maximum UT, then looks up the
   zone at the central-line point with that maximum UT. These pages were
   independent of the boundary lookup. The computed maxima run 1 to 2.5 s early.
   https://www.timeanddate.com/eclipse/solar/2024-april-8 */
static void test_timezone(void) {
    tap_begin("local time along the central line");
    static const struct {
        double lat, lon;
        int    h, m, s;
        const char *zone;
    } places[] = {
        { 23.220, -106.420, 11, 9, 35, "MST" },
        { 24.020, -104.662, 12, 14, 1, "CST" },
        { 25.543, -103.409, 12, 19, 2, "CST" },
        { 28.700, -100.524, 13, 29, 40, "CDT" },
        { 32.781, -96.799, 13, 42, 39, "CDT" },
        { 37.975, -87.556, 14, 4, 9, "CDT" },
        { 38.677, -87.529, 15, 4, 54, "EDT" },
        { 39.769, -86.158, 15, 7, 59, "EDT" },
        { 44.476, -73.214, 15, 27, 45, "EDT" },
        { 46.126, -67.840, 15, 33, 45, "EDT" },
        { 45.964, -66.646, 16, 34, 57, "ADT" },
        { 47.377, -61.870, 16, 39, 9, "ADT" },
        { 48.954, -54.610, 17, 14, 6, "NDT" },
    };
    double worst = 0;
    bool   names = true;
    for (size_t i = 0; i < sizeof places / sizeof places[0]; i++) {
        double     max_ut = eclipse_local_circumstances(places[i].lat, places[i].lon).max_ut;
        timezone_t zone   = timezone_on_central_line(eclipse_central_at_ut(max_ut).longitude);
        double     local  = max_ut + 60.0 * zone.offset_min;
        worst = fmax(worst, fabs(local - (3600.0 * places[i].h + 60.0 * places[i].m + places[i].s)));
        names = names && strcmp(zone.name, places[i].zone) == 0;
    }
    TAP_OK(names && worst <= 3.0, "zones and local times of maximum match published ones within 3 s");
    /* At sea: 130 W is 8.67 hours west, nautical zone UTC-9; 40 W is 2.67, UTC-3. */
    timezone_t west = timezone_on_central_line(-130.0 * PI_F32 / 180.0);
    timezone_t east = timezone_on_central_line(-40.0 * PI_F32 / 180.0);
    TAP_OK(west.offset_min == -9 * 60 && strcmp(west.name, "UTC−9") == 0 &&
               east.offset_min == -3 * 60 && strcmp(east.name, "UTC−3") == 0,
           "the open ocean keeps nautical time");
}

/* Independent oracle: project all three vertices in double precision, then
   use the separating axes of the exact 2D triangle and receiver rectangle.
   Production instead intersects finite 3D rays with padded bounding boxes. */
static bool exact_shadow_hits(const f32 vertices[3][3], fvec3 sun, const f32 lo[3], const f32 hi[3]) {
    double p[3][2];
    for (int i = 0; i < 3; i++) {
        double t = ((double)vertices[i][1] - lo[1]) / sun.y;
        p[i][0] = vertices[i][0] - t * sun.x;
        p[i][1] = vertices[i][2] - t * sun.z;
    }
    for (int axis = 0; axis < 5; axis++) {
        double x = axis == 0 ? 1 : 0, z = axis == 1 ? 1 : 0;
        if (axis >= 2) {
            int a = axis - 2, b = (a + 1) % 3;
            x = p[b][1] - p[a][1];
            z = p[a][0] - p[b][0];
        }
        double mn = 1e100, mx = -1e100;
        for (int j = 0; j < 3; j++) {
            double q = p[j][0] * x + p[j][1] * z;
            mn = fmin(mn, q); mx = fmax(mx, q);
        }
        double centre = (lo[0] + hi[0]) * 0.5 * x + (lo[2] + hi[2]) * 0.5 * z;
        double radius = (hi[0] - lo[0]) * 0.5 * fabs(x) + (hi[2] - lo[2]) * 0.5 * fabs(z);
        if (mx < centre - radius || mn > centre + radius)
            return false;
    }
    return true;
}

static void test_shadow_selection(const eclipse_sun_sweep_t *sweep) {
    tap_begin("caster selection against exact triangle shadows");
    /* A repeatable mesh cloud, independent of the sweep and tested suns:
       triangles cross the slab edges, with heights just above the seat up
       through the crown. Near-horizontal triangles also exercise shadows
       crossing a receiver even when all projected vertices are outside. */
    enum { TRIANGLES = 320, RECEIVERS = 3 };
    static f32 vertices[TRIANGLES][3][3];
    static bool selected[TRIANGLES][RECEIVERS];
    f32 rlo[RECEIVERS][3] = {
        { GARDEN_PATH_X0, 0, -WORLD_SLAB_HALF_SIZE_M },
        { GARDEN_SEAT_X0, GARDEN_SEAT_Y, GARDEN_BENCH_Z - GARDEN_BENCH_LENGTH_M / 2 },
        { 0 },
    };
    f32 rhi[RECEIVERS][3] = {
        { GARDEN_PATH_X1, 0, WORLD_SLAB_HALF_SIZE_M },
        { GARDEN_SEAT_X1, GARDEN_SEAT_Y, GARDEN_BENCH_Z + GARDEN_BENCH_LENGTH_M / 2 },
        { 0 },
    };
    f32 gravel_lo[2], gravel_hi[2];
    garden_gravel_bounds(gravel_lo, gravel_hi);
    rlo[2][0] = gravel_lo[0]; rlo[2][2] = gravel_lo[1];
    rhi[2][0] = gravel_hi[0]; rhi[2][2] = gravel_hi[1];
    u32 random = 591;
    for (u32 t = 0; t < TRIANGLES; t++) {
        f32 centre[3];
        for (int c = 0; c < 3; c++) {
            random = random * 1664525u + 1013904223u;
            f32 u = (random >> 8) / 16777216.0f;
            centre[c] = c == 1 ? 0.46f + 4.5f * u : -6 + 12 * u;
        }
        f32 lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        for (int v = 0; v < 3; v++)
            for (int c = 0; c < 3; c++) {
                random = random * 1664525u + 1013904223u;
                f32 q = centre[c] + ((random >> 8) / 16777216.0f - 0.5f) * (c == 1 ? 0.02f : 0.4f);
                vertices[t][v][c] = q;
                lo[c] = fminf(lo[c], q); hi[c] = fmaxf(hi[c], q);
            }
        for (int r = 0; r < RECEIVERS; r++)
            selected[t][r] = shadow_sweep_reaches(sweep, lo, hi, rlo[r], rhi[r], NULL);
    }
    const f32 paths[] = { 0, 0.00001f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 0.99999f, 1 };
    const f32 travels[] = { 0, 0.1f, 0.4f, 0.49999f, 0.5f, 0.50001f, 0.6f, 0.9f, 1 };
    const f32 disc[5][2] = { { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    u32 hits = 0, missing = 0;
    for (u32 p = 0; p < sizeof paths / sizeof paths[0]; p++) {
        eclipse_place_t place = eclipse_place_from_path(paths[p]);
        for (u32 t = 0; t < sizeof travels / sizeof travels[0]; t++) {
            eclipse_state_t state = eclipse_state_for_place(travels[t], &place);
            if (state.sun_dir.y <= 0)
                continue;
            for (int d = 0; d < 5; d++) {
                fvec3 sun = eclipse_disc_direction(&state, disc[d][0], disc[d][1]);
                if (sun.y <= 0)
                    continue;
                for (u32 i = 0; i < TRIANGLES; i++)
                    for (int r = 0; r < RECEIVERS; r++)
                        if (exact_shadow_hits(vertices[i], sun, rlo[r], rhi[r])) {
                            hits++;
                            missing += !selected[i][r];
                        }
            }
        }
    }
    printf("# exact projected triangle/receiver hits=%u missing=%u\n", hits, missing);
    TAP_OK(hits > 0 && missing == 0,
           "every exact triangle shadow hitting path, gravel bounds or seat is selected across Path/travel/disc");
}

/* Independent exhaustive oracle: the original slab arithmetic, with no
   cone or cell lookup. Direction order cannot affect this any-hit result. */
static bool brute_sweep_reaches(const eclipse_sun_sweep_t *sweep, const f32 lo[3], const f32 hi[3],
                          const f32 receiver_lo[3], const f32 receiver_hi[3]) {
    if (hi[1] <= receiver_lo[1])
        return false;
    f32 lower[3], upper[3], length2 = 0;
    for (int c = 0; c < 3; c++) {
        lower[c] = lo[c] - receiver_hi[c];
        upper[c] = hi[c] - receiver_lo[c];
        f32 extent = fmaxf(fabsf(lower[c]), fabsf(upper[c]));
        length2 += extent * extent;
    }
    /* The longest segment joining these boxes bounds every useful ray:
       after the shadow leaves the slab there are no more receivers. This
       avoids unbounded d.x/d.y and d.z/d.y near sunrise/sunset. Expand the
       displacement box by the cover's angular error at that finite length. */
    f32 length = sqrtf(length2), margin = length * sweep->angular_margin + 1e-5f;
    for (int c = 0; c < 3; c++) {
        lower[c] -= margin;
        upper[c] += margin;
    }
    for (u32 i = 0; i < sweep->count; i++) {
        fvec3 d = sweep->directions[i];
        f32 near = 0, far = length;
        for (int c = 0; c < 3; c += 2) {
            f32 v = c == 0 ? d.x : d.z;
            if (fabsf(v) < 1e-8f) {
                if (lower[c] > 0 || upper[c] < 0)
                    far = -1;
            } else {
                f32 t0 = lower[c] / v, t1 = upper[c] / v;
                near = fmaxf(near, fminf(t0, t1));
                far = fminf(far, fmaxf(t0, t1));
            }
        }
        /* Clip x/z first; test the bounded height interval by multiplying.
           In particular, never divide by a near-zero sun height. */
        if (near <= far && d.y * far >= lower[1] && d.y * near <= upper[1])
            return true;
    }
    return false;
}

static void test_shadow_sweep_index(const eclipse_sun_sweep_t *sweep) {
    tap_begin("indexed caster selection against exhaustive sweep");
    f32 rlo[3][3] = {
        { GARDEN_PATH_X0, 0, -WORLD_SLAB_HALF_SIZE_M },
        { GARDEN_SEAT_X0, GARDEN_SEAT_Y, GARDEN_BENCH_Z - GARDEN_BENCH_LENGTH_M / 2 },
        { 0 },
    };
    f32 rhi[3][3] = {
        { GARDEN_PATH_X1, 0, WORLD_SLAB_HALF_SIZE_M },
        { GARDEN_SEAT_X1, GARDEN_SEAT_Y, GARDEN_BENCH_Z + GARDEN_BENCH_LENGTH_M / 2 },
        { 0 },
    };
    f32 gravel_lo[2], gravel_hi[2];
    garden_gravel_bounds(gravel_lo, gravel_hi);
    rlo[2][0] = gravel_lo[0]; rlo[2][2] = gravel_lo[1];
    rhi[2][0] = gravel_hi[0]; rhi[2][2] = gravel_hi[1];
    u32 random = 591, mismatches = 0, seat_hits = 0, seat_misses = 0;
    u32 recent = sweep->count;
    for (u32 i = 0; i < 1536; i++) {
        f32 u[6];
        for (int c = 0; c < 6; c++) {
            random = random * 1664525u + 1013904223u;
            u[c] = (random >> 8) / 16777216.0f;
        }
        for (int r = 0; r < 3; r++) {
            f32 lo[3], hi[3];
            for (int c = 0; c < 3; c++) {
                f32 centre, radius = 0.02f;
                if (i % 8 < 4) {
                    /* Crown boxes: 4 cm across, within 3.5 m of the trunk. */
                    f32 distance = 3.5f * sqrtf(u[0]), angle = 2 * PI_F32 * u[2];
                    centre = c == 0 ? TREE_BASE_X + distance * cosf(angle) :
                             c == 1 ? 1.5f + 3.5f * u[1] : TREE_BASE_Z + distance * sinf(angle);
                } else if (i % 8 == 4) {
                    centre = c == 1 ? 6 * u[c] : -8 + 16 * u[c];
                    radius = 0.001f + 0.4f * u[c + 3];
                } else if (i % 8 == 5) {
                    /* Beside receiver edges, including barely above its plane. */
                    centre = c == 1 ? rlo[r][c] + 0.3f * u[c] :
                             rlo[r][c] - 1 + (rhi[r][c] - rlo[r][c] + 2) * u[c];
                    radius = 0.001f;
                } else if (i % 8 == 6) {
                    centre = rlo[r][c] + (rhi[r][c] - rlo[r][c]) * u[c];
                    radius = 0.01f + 0.5f * u[c + 3];
                } else {
                    centre = c == 1 ? -0.5f : -20 + 40 * u[c];
                }
                lo[c] = centre - radius;
                hi[c] = centre + radius;
            }
            bool expected = brute_sweep_reaches(sweep, lo, hi, rlo[r], rhi[r]);
            bool actual = shadow_sweep_reaches(sweep, lo, hi, rlo[r], rhi[r], &recent);
            mismatches += expected != actual;
            if (r == 1) {
                seat_hits += expected;
                seat_misses += !expected;
            }
        }
    }
    char message[160];
    snprintf(message, sizeof message,
             "4608 box/receiver queries match brute force (seat hits=%u misses=%u; mismatches=%u)",
             seat_hits, seat_misses, mismatches);
    TAP_OK(mismatches == 0 && seat_hits > 300 && seat_misses > 300, message);
}

static double altitude(fvec3 d) {
    return asin(d.y) * 180 / acos(-1.0);
}
static double azimuth(fvec3 d) {
    double az = atan2(-d.x, d.z) * 180 / acos(-1.0);
    return az < 0 ? az + 360 : az;
}
static void test_sun_path(void) {
    tap_begin("Besselian local circumstances and central line");
    /* Fred Espenak, NASA/GSFC JavaScript Solar Eclipse Explorer, published
       circumstances for 41.505 N, 81.686 W on 8 April 2024. EDT + 4 h = UT.
       https://eclipse.gsfc.nasa.gov/JSEX/JSEX-USA.html */
    eclipse_place_t benchmark = eclipse_local_circumstances(41.505, -81.686);
    TAP_OK(fabs(benchmark.c1_ut - (17 * 3600 + 59 * 60 + 23)) < 5 &&
               fabs(benchmark.max_ut - (19 * 3600 + 15 * 60 + 41)) < 5 &&
               fabs(benchmark.c4_ut - (20 * 3600 + 29 * 60)) < 5,
           "C1, maximum and C4 at 41.505 N, 81.686 W match published times within 5 seconds");
    eclipse_place_t partial = eclipse_local_circumstances(41.88, -87.63);
    eclipse_place_t pole = eclipse_local_circumstances(-90, 0);
    TAP_OK(partial.c1_ut < partial.max_ut && partial.c4_ut > partial.max_ut &&
               isnan(partial.c2_ut) && isnan(partial.c3_ut) &&
               isnan(pole.c1_ut) && isnan(pole.c4_ut),
           "41.88 N, 87.63 W has only partial contacts and 90 S has none");
    eclipse_place_t central = eclipse_central_at_ut(benchmark.max_ut);
    eclipse_state_t mid = eclipse_state_for_place(0.5f, &central);
    TAP_OK(fabs(altitude(mid.sun_dir) - 48.6) < 0.2 && fabs(azimuth(mid.sun_dir) - 222.6) < 0.3,
           "central line near 19:15:41 UT: altitude 48.6, azimuth 222.6 degrees");
    /* NASA table, central line at stated UT (degrees/minutes, altitude rounded
       to a degree; greatest eclipse has altitude to a tenth):
       https://eclipse.gsfc.nasa.gov/SEpath/SEpath2001/SE2024Apr08Tpath.html */
    const double rows[][5] = {
        { 17 * 3600, 1 + 42.7 / 60, -(129 + 41.2 / 60), 35, 0.5 },
        { 18 * 3600 + 17 * 60 + 18.3, 25 + 17.2 / 60, -(104 + 8.3 / 60), 69.8, 0.05 },
        { 19 * 3600 + 30 * 60, 45 + 22.4 / 60, -(71 + 19.7 / 60), 38, 0.5 }
    };
    for (int i = 0; i < 3; i++) {
        eclipse_place_t p = eclipse_place_from_path(eclipse_path_from_ut(rows[i][0]));
        TAP_OK(
            fabs(p.latitude * 180 / acos(-1.0) - rows[i][1]) < 0.1 / 60 &&
                fabs(p.longitude * 180 / acos(-1.0) - rows[i][2]) < 0.1 / 60 &&
                fabs(p.max_altitude * 180 / acos(-1.0) - rows[i][3]) < rows[i][4],
            "central-line coordinates and sun altitude agree within one NASA table rounding unit");
    }
    /* NASA greatest eclipse: umbral lunar radius 0.272281 Earth radii,
       diameter ratio 1.0566, solar/lunar horizontal parallaxes 8.8"/3656.6".
       One solar radius in the shadow plane is Rmoon / ratio / (1 - Dmoon/Dsun).
       Allow 2 km for the umbral vs mean limb and geocentric distance ratio.
       https://eclipse.gsfc.nasa.gov/SEbeselm/SEbeselm2001/SE2024Apr08Tbeselm.html */
    eclipse_place_t greatest = eclipse_central_at_ut(18 * 3600 + 17 * 60 + 18.3);
    eclipse_state_t ge = eclipse_state_for_place(0.5f, &greatest);
    double expected_km = 6378.137 * 0.272281 / 1.0566 / (1 - 8.8 / 3656.6);
    TAP_OK(fabs(ge.km_per_disc_unit - expected_km) < 2,
           "sky shadow scale matches lunar parallax and radius");
    const double limits[][2] = { { -(7 + 49.5 / 60), -(158 + 31.9 / 60) },
                                 { 47 + 37.0 / 60, -(19 + 47.2 / 60) } };
    for (int i = 0; i < 2; i++) {
        eclipse_place_t p = eclipse_place_from_path((f32)i);
        TAP_OK(fabs(p.latitude * 180 / acos(-1.0) - limits[i][0]) < 0.1 / 60 &&
                   fabs(p.longitude * 180 / acos(-1.0) - limits[i][1]) < 0.1 / 60 &&
                   fabs(p.max_altitude) < 1e-5,
               "tangent endpoint matches NASA sunrise/sunset central-line limit");
    }
}
/* The central-line place nearest a place: NASA's tabulated central-line
   coordinates give back their UT, and places off the line agree with a
   brute-force scan of the line by haversine distance. The scan's spacing
   overstates its distances by at most 0.2 km at these places.
   https://eclipse.gsfc.nasa.gov/SEpath/SEpath2001/SE2024Apr08Tpath.html */
static double haversine_km(double lat0, double lon0, double lat1, double lon1) {
    double r = acos(-1.0) / 180, a = sin((lat1 - lat0) * r / 2), b = sin((lon1 - lon0) * r / 2);
    return 2 * ECLIPSE_EARTH_EQUATORIAL_KM * asin(sqrt(a * a + cos(lat0 * r) * cos(lat1 * r) * b * b));
}
static void test_path_nearest(void) {
    tap_begin("nearest central-line place");
    const double rows[][3] = { { 17 * 3600, 1 + 42.7 / 60, -(129 + 41.2 / 60) },
                               { 18 * 3600 + 17 * 60 + 18.3, 25 + 17.2 / 60, -(104 + 8.3 / 60) },
                               { 19 * 3600 + 30 * 60, 45 + 22.4 / 60, -(71 + 19.7 / 60) } };
    bool on_line = true;
    for (int i = 0; i < 3; i++) {
        double km;
        f32    path = eclipse_path_nearest(rows[i][1], rows[i][2], &km);
        on_line &= km < 0.3 && fabs(eclipse_place_from_path(path).max_ut - rows[i][0]) < 1;
    }
    TAP_OK(on_line, "NASA central-line points lie on the line at their tabulated UT within 1 s");
    /* Austin (inside the path), Honolulu (past the sunrise end), London
       (past the sunset end) and Sydney (across the antimeridian). */
    const double places[][2] = { { 30.267, -97.743 }, { 21.307, -157.858 }, { 51.507, -0.128 },
                                 { -33.868, 151.209 } };
    enum { SCAN = 4000 };
    double worst_km = 0, worst_path = 0;
    for (int i = 0; i < 4; i++) {
        double best = INFINITY, best_path = 0, km;
        for (int j = 0; j <= SCAN; j++) {
            eclipse_place_t c = eclipse_place_from_path((f32)j / SCAN);
            double d = haversine_km(places[i][0], places[i][1], c.latitude * 180 / acos(-1.0),
                                    c.longitude * 180 / acos(-1.0));
            if (d < best) {
                best      = d;
                best_path = (double)j / SCAN;
            }
        }
        f32 path   = eclipse_path_nearest(places[i][0], places[i][1], &km);
        worst_km   = fmax(worst_km, fmax(km - best - 1e-3, best - km - 0.2));
        worst_path = fmax(worst_path, fabs(path - best_path));
    }
    TAP_OK(worst_km <= 0 && worst_path <= 1.0 / SCAN,
           "places off the line match a brute-force scan in distance and Path");
}
/* Independent Cartesian midpoint sum. Rotate the moon onto +x; its overlap
   chord bounds the visible region even at thin internal-contact slivers.
   The grid grows as the separation shrinks, so thin slivers stay resolved. */
static void cartesian_rgb_flux(double k, double d, double out[3]) {
    const double u[3] = ECLIPSE_LIMB_U_RGB, v[3] = ECLIPSE_LIMB_V_RGB;
    const double pi     = acos(-1.0);
    const int n = (int)ceil(1024.0 / sqrt(fmin(d, 1.0)));
    double chord = (1.0 + d * d - k * k) / (2.0 * d);
    double width = 1.0 + chord;
    double ymax = chord < 0 ? sqrt(1.0 - chord * chord) : 1.0;
    double sum[3] = { 0 };
    for (int j = 0; j < n; j++) {
        double y = -ymax + (j + 0.5) * (2.0 * ymax / n);
        for (int i = 0; i < n; i++) {
            double x = -1.0 + (i + 0.5) * (width / n), r2 = x * x + y * y;
            if (r2 > 1.0 || (x - d) * (x - d) + y * y <= k * k)
                continue;
            double mu = sqrt(1.0 - r2);
            for (int c = 0; c < 3; c++)
                sum[c] += 1.0 - u[c] * (1.0 - mu) - v[c] * r2;
        }
    }
    for (int c = 0; c < 3; c++)
        out[c] = sum[c] * width * 2.0 * ymax / ((double)n * n) /
                 (pi * (1.0 - u[c] / 3.0 - v[c] / 2.0));
}

/* Reproduce only the documented shader indexing, independently of table creation. */
static double table_lookup(f32 k, f32 table[ECLIPSE_FLUX_TABLE_SIZE][4], double d, int c) {
    double u     = fmin(1, sqrt(fmax(d - (k - 1.0), 0.0) / 2.0));
    double index = u * (ECLIPSE_FLUX_TABLE_SIZE - 1);
    int lo = (int)index, hi = lo + 1 < ECLIPSE_FLUX_TABLE_SIZE ? lo + 1 : lo;
    return u * u * u * (table[lo][c] + (index - lo) * (table[hi][c] - table[lo][c]));
}

static void test_eclipse_flux(void) {
    const eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    tap_begin("exact RGB flux and lookup table");
    const f32 u[3] = ECLIPSE_LIMB_U_RGB, v[3] = ECLIPSE_LIMB_V_RGB;
    bool uniform = true;
    for (int i = 0; i < 200; i++) {
        f32 d = 2.2f * i / 199;
        uniform &= fabs(eclipse_visible_flux(d, place.moon_ratio, 0, 0) -
                        (1.0 - eclipse_obscuration(d, place.moon_ratio))) < 2e-5;
    }
    TAP_OK(uniform, "uniform-brightness flux matches closed-form circle overlap at 200 distances");
    /* A fat crescent, a thin one, and a sliver just outside totality. */
    const f32 distances[] = { 1.0f, 0.2f, 0.06f };
    for (int i = 0; i < 3; i++) {
        double expected[3];
        cartesian_rgb_flux(place.moon_ratio, distances[i], expected);
        bool agrees = true;
        for (int c = 0; c < 3; c++)
            agrees &= fabs(eclipse_visible_flux(distances[i], place.moon_ratio, u[c], v[c]) /
                               expected[c] -
                           1) < 2e-3;
        TAP_OK(agrees, "RGB flux agrees with an independent clipped Cartesian sum");
    }
    f32 table[ECLIPSE_FLUX_TABLE_SIZE][4];
    eclipse_flux_table(place.moon_ratio, table);
    for (int c = 0; c < 3; c++) {
        bool monotone = true, lookup = true, dark = true;
        f32 previous = 0;
        for (int i = 0; i < 2000; i++) {
            f32 d = 2.2f * i / 1999;
            f32 flux  = eclipse_visible_flux(d, place.moon_ratio, u[c], v[c]);
            monotone &= flux >= previous && flux >= 0 && flux <= 1;
            previous = flux;
            double error = fabs(table_lookup(place.moon_ratio, table, d, c) - flux);
            lookup &= error <= 0.002 * flux && error < 0.001;
            if (d <= place.moon_ratio - 1.0f)
                dark &= table_lookup(place.moon_ratio, table, d, c) == 0;
        }
        TAP_OK(
            eclipse_visible_flux(0, place.moon_ratio, u[c], v[c]) == 0 &&
                eclipse_visible_flux(place.moon_ratio - 1.0f, place.moon_ratio, u[c], v[c]) == 0 &&
                eclipse_visible_flux(1.0f + place.moon_ratio, place.moon_ratio, u[c], v[c]) == 1 &&
                eclipse_visible_flux(3, place.moon_ratio, u[c], v[c]) == 1,
            "RGB flux has exact contact endpoints");
        TAP_OK(monotone, "RGB flux is non-decreasing over 2000 separations");
        f32 first = nextafterf(place.moon_ratio - 1, INFINITY);
        double first_flux = eclipse_visible_flux(first, place.moon_ratio, u[c], v[c]);
        TAP_OK(lookup && dark && table_lookup(place.moon_ratio, table, place.moon_ratio - 1, c) == 0 &&
                   fabs(table_lookup(place.moon_ratio, table, first, c) / first_flux - 1) < .002,
               "shader table is dark through contact and within 0.2% from the first exposed float");
    }
    eclipse_state_t start = eclipse_state_from_slider_at_place(0, &place), half = eclipse_state_from_slider_at_place(0.5f, &place);
    eclipse_state_t end = eclipse_state_from_slider_at_place(1, &place);
    bool endpoints = true, near_half = true;
    for (int c = 0; c < 3; c++) {
        endpoints &= start.visible_flux_rgb[c] == 1 && end.visible_flux_rgb[c] == 0;
        near_half &= fabs(half.visible_flux_rgb[c] - 0.5) < 0.06;
    }
    TAP_OK(endpoints, "all state channels have exact slider endpoints");
    TAP_OK(near_half && half.visible_flux_rgb[0] > half.visible_flux_rgb[1] &&
           half.visible_flux_rgb[1] > half.visible_flux_rgb[2], "half eclipse flux is near half, with red > green > blue");
}

static void test_sky(void) {
    tap_begin("shared apparent sky frame and horizon");
    /* JPL Horizons, Sun (10), 500@399, quantity 2, airless apparent of date,
       2024-04-08 18:00 UT. Independently fetched, not inferred from mu.
       https://ssd.jpl.nasa.gov/api/horizons.api */
    double worst = 0;
    for (int i = 0; i <= 10; i++) {
        eclipse_place_t p     = eclipse_place_from_path(i / 10.0f);
        p.max_ut              = 18 * 3600; /* compare both methods at the Horizons timestamp */
        eclipse_state_t e     = eclipse_state_for_place(0.5f, &p);
        fvec3           h     = eclipse_equatorial_direction(&e, 17.892655249, 7.587018001);
        fvec3           cross = fvec3_cross(e.sun_dir, h);
        worst = fmax(worst, atan2(sqrt(fvec3_dot(cross, cross)), fvec3_dot(e.sun_dir, h)) * 180 /
                                acos(-1.0));
    }
    TAP_OK(worst < 0.05,
           "Horizons Sun RA/Dec and Besselian sun agree within 0.05 degrees along the whole path");
    /* Meeus, Astronomical Algorithms, Example 13.b: Venus at
       USNO, 1987-04-10 19:21 UT, latitude 38d55m17s N,
       longitude 5h08m15.7s W. Published apparent GAST 8h34m56.853s,
       RA 23h09m16.641s, Dec -6d43m11.61s; h=15.1249, A=68.0337 from south.
       This exercises the renderer's actual point-source rotation against a
       published horizontal position, independently of the 2024 Sun test. */
    const double radians=acos(-1.0)/180;
    eclipse_state_t observer={ .latitude=(38+55.0/60+17.0/3600)*radians,
        .local_sidereal=((8+34.0/60+56.853/3600)-(5+8.0/60+15.7/3600))*15*radians };
    fvec3 venus=eclipse_equatorial_direction(&observer,(23+9.0/60+16.641/3600)*15,
                                              -(6+43.0/60+11.61/3600));
    TAP_OK(fabs(altitude(venus)-15.1249)<0.0001 && fabs(azimuth(venus)-248.0337)<0.0001,
           "Venus altitude/azimuth match Meeus's Example 13.b within 0.0001 degrees");
    /* At the published sunrise limit, C1 is still night; at the sunset limit,
       C4 is night. No direct light or shadow rays can arrive from there. */
    bool dark = true;
    for (int i = 0; i < 2; i++) {
        eclipse_place_t      p = eclipse_place_from_path((f32)i);
        eclipse_state_t      e = eclipse_state_for_place((f32)i, &p);
        eclipse_sun_sample_t samples[4];
        u32                  cursor = 0;
        dark &= e.sun_dir.y < 0 && eclipse_sun_samples(&e, &cursor, samples, 4) == 0;
        for (int c = 0; c < 3; c++)
            dark &= e.direct_flux_rgb[c] == 0;
    }
    TAP_OK(dark, "no direct flux or sun samples at below-horizon contacts at the path limits");
    /* A rising, uneclipsed disc: independent closed integrals of 1, mu and
       mu^2 over y > -h. This catches horizon clipping without a sampled oracle. */
    eclipse_place_t rise=eclipse_place_from_path(0);
    rise.c1_ut=rise.max_ut+30;
    eclipse_state_t e=eclipse_state_from_slider_at_place(0,&rise);
    double h=e.sun_dir.y/(ECLIPSE_SUN_TAN_RADIUS*e.sun_up.y), root=sqrt(1-h*h);
    double area=acos(-1.0)/2+asin(h)+h*root;
    double mu=acos(-1.0)/2*(2.0/3+h-h*h*h/3);
    double mu2=acos(-1.0)/4+(h*root*(5-2*h*h)+3*asin(h))/6;
    const f32 u[3]=ECLIPSE_LIMB_U_RGB,v[3]=ECLIPSE_LIMB_V_RGB;
    bool clipped=h>0 && h<1;
    for(int c=0;c<3;c++) {
        double expected=((1-u[c]-v[c])*area+u[c]*mu+v[c]*mu2)/
            (acos(-1.0)*(1-u[c]/3-v[c]/2));
        clipped &= fabs(e.direct_flux_rgb[c]-expected)<2e-4;
    }
    TAP_OK(clipped,"rising-disc RGB flux matches closed-form horizon-clipped limb darkening");
    /* At these adjacent Path values near sunrise the horizon passes the
       very tip of the crescent. On y=-h the uncovered edge reaches its extreme at the
       opposite end of the solar chord from the Moon's centre. */
    bool grazing = true;
    for (int i = 0; i < 2; i++) {
        f32                  path  = i ? 0x1.70576ep-16f : 0x1.70576cp-16f;
        eclipse_place_t      place = eclipse_place_from_path(path);
        eclipse_state_t      edge  = eclipse_state_for_place(nextafterf(.475f, 0), &place);
        double               horizon  = edge.sun_dir.y / ((double)ECLIPSE_SUN_TAN_RADIUS * edge.sun_up.y);
        double               dx = sqrt(1 - horizon * horizon) + fabs(edge.moon_x), dy = horizon + edge.moon_y;
        bool                 open   = dx * dx + dy * dy > (double)edge.moon_ratio * edge.moon_ratio;
        u32                  cursor = 0;
        eclipse_sun_sample_t rays[4];
        u32                  count = eclipse_sun_samples(&edge, &cursor, rays, 4);
        grazing &=
            open == (i == 1) && (edge.direct_flux_rgb[1] > 0) == open && count == (open ? 4u : 0u);
        for (u32 r = 0; r < count; r++)
            grazing &= oracle_visible(&edge, rays[r].x, rays[r].y) && rays[r].y > -horizon &&
                       eclipse_disc_direction(&edge, rays[r].x, rays[r].y).y > 0;
    }
    TAP_OK(grazing, "a positive-area horizon sliver yields flux and rays even when the rejection "
                    "sector misses it");
}
static void test_eclipse_samples(void) {
    const eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    tap_begin("disc samples and directions");
    bool inside = true, blocks = true;
    const double radii[4] = { 0.3, 0.5, 0.8, 0.95 };
    int inner[4] = { 0 };
    static eclipse_sun_sample_t whole[4096];
    eclipse_state_t s = eclipse_state_from_slider_at_place(0, &place);
    u32 cursor = 0;
    bool all = eclipse_sun_samples(&s, &cursor, whole, 4096) == 4096 && cursor == 4096;
    for (u32 i = 0; i < 4096; i++) {
        double r2 = (double)whole[i].x * whole[i].x + (double)whole[i].y * whole[i].y;
        inside &= r2 <= 1;
        for (int k = 0; k < 4; k++)
            inner[k] += r2 < radii[k] * radii[k];
    }
    /* Closed form: share of the limb-darkened light inside radius r0 is
       (G(1) - G(sqrt(1 - r0^2))) / G(1), G(mu) = c mu^2/2 + U mu^3/3 + V mu^4/4. */
    bool flux_density = true;
    for (int k = 0; k < 4; k++) {
        double u = ECLIPSE_LIMB_U, v = ECLIPSE_LIMB_V, c = 1 - u - v;
        double mu = sqrt(1 - radii[k] * radii[k]);
        double g1 = c / 2 + u / 3 + v / 4;
        double gm = c * mu * mu / 2 + u * mu * mu * mu / 3 + v * mu * mu * mu * mu / 4;
        flux_density &= fabs(inner[k] / 4096.0 - (g1 - gm) / g1) < 0.01;
    }
    for (u32 start = 0; start + 64 <= 1024; start++) {
        double bx = 0, by = 0;
        for (u32 i = start; i < start + 64; i++) {
            bx += whole[i].x;
            by += whole[i].y;
        }
        blocks &= hypot(bx / 64, by / 64) < 0.2;
    }
    TAP_OK(all && inside, "the uneclipsed sun accepts every index, and every point lies on the disc");
    TAP_OK(flux_density, "share of points inside r = 0.3, 0.5, 0.8, 0.95 matches the limb-darkened light share");
    TAP_OK(blocks, "each consecutive block of 64 has a centred distribution");
    eclipse_sun_sample_t samples[256];
    s = eclipse_state_from_slider_at_place(0.5f, &place);
    cursor = 17;
    u32 count = eclipse_sun_samples(&s, &cursor, samples, 256);
    bool valid = count == 256 && cursor >= 17 + count;
    for (u32 i = 0; i < count; i++) {
        double x = samples[i].x, y = samples[i].y;
        valid &= oracle_visible(&s, x, y);
    }
    TAP_OK(valid, "a partial eclipse advances the cursor and returns only visible points");

    /* The last sliver before totality, 0.02% to 0.04% of the disc: samples
       must still come at once, and spread as its light does. The oracle
       sums the limb-darkened light over a fine polar grid of the rim. */
    f32 slider = ECLIPSE_SLIDER_PARTIAL_END;
    do {
        slider += 1e-5f;
        s = eclipse_state_from_slider_at_place(slider, &place);
    } while (s.obscuration < 0.9997f);
    cursor = 0;
    count = eclipse_sun_samples(&s, &cursor, samples, 256);
    double light = 0, lx = 0, ly = 0, lxx = 0, sx = 0, sy = 0, sxx = 0;
    for (int i = 0; i < 1000; i++) {
        double r = 0.9 + (i + 0.5) * 1e-4, w = oracle_intensity(r * r) * r;
        for (int j = 0; j < 4000; j++) {
            double a = (j + 0.5) * (2 * 3.14159265358979 / 4000), x = r * cos(a), y = r * sin(a);
            if (!oracle_visible(&s, x, y))
                continue;
            light += w; lx += w * x; ly += w * y; lxx += w * (x * x + y * y);
        }
    }
    valid = count == 256 && light > 0;
    for (u32 i = 0; i < count; i++) {
        double x = samples[i].x, y = samples[i].y;
        valid &= oracle_visible(&s, x, y);
        sx += x / count; sy += y / count; sxx += (x * x + y * y) / count;
    }
    /* Spread: the variance about the centroid, which for a thin arc is set by its angular extent. */
    double oracle_var = lxx / light - pow(lx / light, 2) - pow(ly / light, 2), sample_var = sxx - sx * sx - sy * sy;
    TAP_OK(s.obscuration < 1 && valid && cursor <= 1024,
           "a 0.03% sliver yields all 256 visible samples within 1,024 indices");
    TAP_OK(valid && hypot(sx - lx / light, sy - ly / light) < 0.01 && fabs(sample_var / oracle_var - 1) < 0.1,
           "and they are centred and spread as the sliver's light is (grid oracle)");
    s = eclipse_state_from_slider_at_place(0.5f, &place);
    fvec3 f = s.sun_dir, edge = eclipse_disc_direction(&s, 1, 0);
    /* atan2 of cross length and dot avoids acos precision loss at small angles. */
    fvec3 cross = fvec3_cross(f, edge);
    double angle = atan2(sqrt(fvec3_dot(cross, cross)), fvec3_dot(f, edge));
    TAP_OK(fabs(angle - atan(ECLIPSE_SUN_TAN_RADIUS)) < 1e-6,
           "disc edge subtends the specified angular radius");
    TAP_OK(eclipse_disc_direction(&s, 0, 1).y > f.y, "disc up increases elevation");
}

static bool card_passes(const test_card_t *c, double x, double z) {
    if (fabs(x - c->centre_x) > c->half_size || fabs(z - c->centre_z) > c->half_size)
        return true;
    for (int i = 0; i < TEST_CARD_HOLE_COUNT; i++) {
        if (fabs(x - c->holes[i].x) < c->holes[i].half &&
            fabs(z - c->holes[i].z) < c->holes[i].half)
            return true;
    }
    return false;
}

static void test_scene(void) {
    tap_begin("test scene data");
    static scene_box_t a[TEST_SCENE_MAX_BOXES];
    u32 n = test_scene_build(a, TEST_SCENE_MAX_BOXES);
    test_card_t card;
    test_scene_card(&card);
    bool coverage = true;
    u32 rng = 1234567;
    for (int p = 0; p < 4000; p++) {
        rng = rng * 1664525u + 1013904223u;
        double x = card.centre_x + ((double)rng / 4294967296.0 - 0.5) * 0.6;
        rng = rng * 1664525u + 1013904223u;
        double z = card.centre_z + ((double)rng / 4294967296.0 - 0.5) * 0.6;
        bool covered = false;
        for (u32 i = 0; i < n; i++) {
            if (a[i].size[1] == card.thickness)
                covered |= fabs(x - a[i].centre[0]) <= a[i].size[0] / 2 &&
                           fabs(z - a[i].centre[2]) <= a[i].size[2] / 2;
        }
        coverage &= covered == !card_passes(&card, x, z);
    }
    TAP_OK(coverage, "4000 independent sheet points match the union of card boxes minus holes");
}

/* Store height-plane ray offsets, avoiding millions of repeated trig calls. */
typedef struct { double dx, dz, weight; } oracle_ray_t;

/* Independent ray-plane integral uses the tested sky direction as input;
   its quadrature and pinhole projection do not use the production samplers. */
typedef struct {
    double f[3], r[3], u[3];
} oracle_frame_t;
static oracle_frame_t oracle_frame(const eclipse_state_t *state) {
    oracle_frame_t o = { .f = { state->sun_dir.x, state->sun_dir.y, state->sun_dir.z } };
    double         n = hypot(o.f[0], o.f[2]);
    o.r[0]           = -o.f[2] / n;
    o.r[1]           = 0;
    o.r[2]           = o.f[0] / n;
    o.u[0]           = -o.r[2] * o.f[1];
    o.u[1]           = o.r[2] * o.f[0] - o.r[0] * o.f[2];
    o.u[2]           = o.r[0] * o.f[1];
    return o;
}
static oracle_ray_t oracle_ray(const oracle_frame_t *o, double x, double y, double weight, double height) {
    double t = ECLIPSE_SUN_TAN_RADIUS;
    double dy = o->f[1] + t * (x * o->r[1] + y * o->u[1]);
    return (oracle_ray_t){ height * (o->f[0] + t * (x * o->r[0] + y * o->u[0])) / dy,
                           height * (o->f[2] + t * (x * o->r[2] + y * o->u[2])) / dy, weight };
}

static double pinhole_fraction(const test_card_t *card, double x, double z,
                                const oracle_ray_t *rays, int count) {
    double lit = 0, total = 0;
    for (int i = 0; i < count; i++) {
        total += rays[i].weight;
        if (card_passes(card, x + rays[i].dx, z + rays[i].dz))
            lit += rays[i].weight;
    }
    return total > 0 ? lit / total : 0;
}

static void test_pinhole(void) {
    const eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    tap_begin("independent pinhole oracle");
    test_card_t card;
    test_scene_card(&card);
    test_card_hole_t hole = card.holes[2]; /* half side 0.003 m */
    const float sliders[] = { 0, 0.5f, 0.9f };
    static oracle_ray_t reference[128 * 128], estimate[1024];
    for (int s = 0; s < 3; s++) {
        eclipse_state_t state = eclipse_state_from_slider_at_place(sliders[s], &place);
        oracle_frame_t o = oracle_frame(&state);
        double fy = o.f[1], rx = o.r[0], rz = o.r[2];
        double cx = hole.x - card.height * o.f[0] / fy;
        double cz = hole.z - card.height * o.f[2] / fy;
        double radius = ECLIPSE_SUN_TAN_RADIUS * card.height / fy;
        int nr = 0;
        for (int j = 0; j < 128; j++) {
            double y = -1 + (j + 0.5) / 64;
            for (int i = 0; i < 128; i++) {
                double x = -1 + (i + 0.5) / 64;
                if (!oracle_visible(&state, x, y))
                    continue;
                double w = oracle_intensity(x * x + y * y);
                reference[nr++] = oracle_ray(&o, x, y, w, card.height);
            }
        }
        eclipse_sun_sample_t samples[1024];
        u32 cursor = 0, ns = eclipse_sun_samples(&state, &cursor, samples, 1024);
        for (u32 i = 0; i < ns; i++) {
            fvec3 d = eclipse_disc_direction(&state, samples[i].x, samples[i].y);
            /* Equal-light samples: the plain mean of passes. */
            estimate[i] = (oracle_ray_t){ card.height * (double)d.x / d.y,
                                          card.height * (double)d.z / d.y, 1.0 };
        }
        double profile[41], maximum = 0, max_error = 0;
        for (int i = 0; i < 41; i++) {
            double offset = (i - 20) * radius / 10;
            double x = cx + offset * rx, z = cz + offset * rz;
            profile[i] = pinhole_fraction(&card, x, z, reference, nr);
            maximum = fmax(maximum, profile[i]);
            double est = pinhole_fraction(&card, x, z, estimate, (int)ns);
            max_error = fmax(max_error, fabs(est - profile[i]));
        }
        TAP_OK(ns == 1024 && max_error <= 0.04, "1024 production samples match the 128-square oracle at all 41 line points");

    }
}

/* A display and a renderer for the pacing tests. The display refreshes
   every `period` ms; the frame callback fires on a refresh when fewer than
   two drawn frames are still on the GPU (the browser's queue is two frames
   deep). A drawn frame costs scale * (a + b K) ms of GPU, which runs the
   frames one after another. As in the page, one frame at a time is timed
   from submission to completion. Over each run the sim counts drawn frames
   and those that came exactly n periods after the one before (n read after
   the draw), and keeps the range of K, of n and of the intervals between
   drawn frames, and counts the changes of n. */
typedef struct {
    f64  period, a, b, scale;
    f64  t, last_callback, last_draw, gpu_free, done[2];
    bool timing;
    f64  timed_submit, timed_done;
    f32  latest_gpu;
    u32  drawn, even, k_lo, k_hi, n_lo, n_hi, rate_changes;
    f64  gap_lo, gap_hi;
} pace_sim_t;

static pace_sim_t pace_sim(f64 period, f64 a, f64 b) {
    return (pace_sim_t){ .period = period, .a = a, .b = b, .scale = 1.0, .t = period };
}

static void pace_run(pace_sim_t *s, pacing_t *p, f64 ms) {
    s->drawn = s->even = s->k_hi = s->n_hi = s->rate_changes = 0;
    s->k_lo = s->n_lo = 99;
    s->gap_lo = 1e9;
    s->gap_hi = 0.0;
    for (f64 end = s->t + ms; s->t < end; s->t += s->period) {
        if (s->timing && s->timed_done <= s->t) {
            s->latest_gpu = (f32)(s->timed_done - s->timed_submit);
            s->timing     = false;
        }
        if (s->done[0] > s->t && s->done[1] > s->t)
            continue;
        f32 dt           = (f32)(s->t - s->last_callback);
        s->last_callback = s->t;
        u32 n_before     = p->n;
        if (!pacing_refresh(p, dt, s->latest_gpu))
            continue;
        f64 start   = s->gpu_free > s->t ? s->gpu_free : s->t;
        s->gpu_free = start + s->scale * (s->a + s->b * p->k);
        s->done[0]  = s->done[1];
        s->done[1]  = s->gpu_free;
        if (!s->timing) {
            s->timing       = true;
            s->timed_submit = s->t;
            s->timed_done   = s->gpu_free;
        }
        f64 interval = s->t - s->last_draw;
        s->last_draw = s->t;
        s->drawn++;
        s->even += fabs(interval - p->n * s->period) < 0.01 ? 1 : 0;
        s->gap_lo = interval < s->gap_lo ? interval : s->gap_lo;
        s->gap_hi = interval > s->gap_hi ? interval : s->gap_hi;
        s->rate_changes += p->n != n_before ? 1 : 0;
        s->k_lo = p->k < s->k_lo ? p->k : s->k_lo;
        s->k_hi = p->k > s->k_hi ? p->k : s->k_hi;
        s->n_lo = p->n < s->n_lo ? p->n : s->n_lo;
        s->n_hi = p->n > s->n_hi ? p->n : s->n_hi;
    }
}

/* Over the last run: one divisor and one K throughout, and every drawn
   frame n periods after the one before. */
static bool pace_settled(const pace_sim_t *s, u32 n, u32 k_min) {
    return s->n_lo == n && s->n_hi == n && s->k_lo >= k_min && s->k_lo == s->k_hi && s->even == s->drawn &&
           s->drawn > 200;
}

static void test_pacing(void) {
    tap_begin("frame pacing");
    const f64 hz120 = 1000.0 / 120.0, hz60 = 1000.0 / 60.0;
    pacing_t  p;

    /* 120 Hz, 2 + 0.3 K: 6.8 ms at K 16 would fit even 8.3 ms, yet over
       2 minutes every drawn frame comes two refreshes after the last. */
    pace_sim_t s = pace_sim(hz120, 2.0, 0.3);
    pacing_init(&p, 2, 16, 2);
    pace_run(&s, &p, 30000.0);
    pace_run(&s, &p, 120000.0);
    TAP_OK(pace_settled(&s, 2, 16) && s.gap_lo > 16.6 && s.gap_hi < 16.7,
           "120 Hz, 2 + 0.3 K: an even 60 per second at K 16, never 120");

    s = pace_sim(hz60, 9.0, 0.4);
    pacing_init(&p, 2, 16, 2);
    pace_run(&s, &p, 20000.0);
    pace_run(&s, &p, 5000.0);
    TAP_OK(pace_settled(&s, 1, 16), "60 Hz, 9 + 0.4 K: an even 60 per second at K 16");

    /* The cost doubles for two seconds. 6 + 0.3 K doubled fits 16.7 ms
       up to K 7: K gives way and the rate holds. */
    s = pace_sim(hz60, 6.0, 0.3);
    pacing_init(&p, 2, 16, 2);
    pace_run(&s, &p, 20000.0);
    s.scale = 2.0;
    pace_run(&s, &p, 2000.0);
    TAP_OK(s.n_hi == 1 && s.k_lo >= 6 && s.k_lo < 16,
           "a 2 s doubling that K can absorb: K gives way, to within one drop of 7, and the rate holds");
    s.scale = 1.0;
    pace_run(&s, &p, 20000.0);
    pace_run(&s, &p, 5000.0);
    TAP_OK(pace_settled(&s, 1, 16), "after it: an even 60 per second at K 16 again");

    /* 120 Hz, 9 + K: 60 per second fits up to K 7 (16 ms of 16.7). */
    s = pace_sim(hz120, 9.0, 1.0);
    pacing_init(&p, 2, 16, 2);
    pace_run(&s, &p, 20000.0);
    pace_run(&s, &p, 10000.0);
    TAP_OK(s.n_lo == 2 && s.n_hi == 2 && s.k_lo >= 5 && s.k_hi <= 8 && s.even == s.drawn,
           "120 Hz, 9 + K: an even 60 per second with K 5 to 8, never 30");
    /* Three times the cost (33 ms at K 2) for 8 s: K falls to its floor,
       the divisor never changes, and K climbs again after. */
    s.scale = 3.0;
    pace_run(&s, &p, 3000.0);
    pace_run(&s, &p, 5000.0);
    bool floor_only = s.k_hi == 2 && s.n_lo == 2 && s.n_hi == 2;
    s.scale         = 1.0;
    pace_run(&s, &p, 30000.0);
    TAP_OK(floor_only && s.n_lo == 2 && s.n_hi == 2 && p.k >= 5,
           "9 + K, 8 s at three times the cost: K at its floor, the divisor unchanged; K climbs again after");

    /* 60 Hz, 20 + K: 22 ms at K 2, so 60 cannot be held. K stays at its
       floor and the page draws as fast as the GPU allows, 1000 / 22 =
       45.5 per second; the divisor and the period stay those of 60 Hz,
       with no rate change in 5 minutes. */
    s = pace_sim(hz60, 20.0, 1.0);
    pacing_init(&p, 2, 16, 2);
    pace_run(&s, &p, 60000.0);
    pace_run(&s, &p, 240000.0);
    f64 per_s = s.drawn / 240.0;
    TAP_OK(s.k_hi == 2 && s.n_lo == 1 && s.n_hi == 1 && s.rate_changes == 0 && fabsf(p.period_ms - 16.667f) < 0.1f &&
           per_s > 44.5 && per_s < 46.5,
           "60 Hz, 20 + K: K at its floor, about 45 per second, divisor 1 and period 16.7 ms for 5 minutes");
    /* The machine gets faster: 6 + 0.5 K, 14 ms at K 16. 60 per second at
       once, and K climbs to 16. */
    s.a = 6.0;
    s.b = 0.5;
    pace_run(&s, &p, 1000.0);
    u32 first = s.drawn;
    pace_run(&s, &p, 30000.0);
    pace_run(&s, &p, 5000.0);
    TAP_OK(first >= 58 && pace_settled(&s, 1, 16), "20 + K becomes 6 + 0.5 K: 60 per second at once, then K 16");

    /* 30 + K, 32 ms at K 2: two refreshes a frame or more, 1000 / 32 = 31
       per second, so the shortest interval often does not recur, and the
       33 ms one must still not pass for a 30 Hz screen: the period stays
       16.7 ms and K stays governed against it. */
    pace_sim_t slow = pace_sim(hz60, 30.0, 1.0);
    pacing_init(&p, 2, 16, 2);
    pace_run(&slow, &p, 10000.0);
    bool sixty = true;
    for (int i = 0; i < 50; i++) {
        pace_run(&slow, &p, 1000.0);
        sixty &= p.n == 1 && fabsf(p.period_ms - 16.667f) < 0.1f && slow.k_hi == 2;
    }
    TAP_OK(sixty, "60 Hz, 30 + K: the page behind still sees a 60 Hz screen, K at its floor");

    /* The window moves to a 60 Hz screen and back, the cost unchanged. */
    s = pace_sim(hz120, 9.0, 0.4);
    pacing_init(&p, 2, 16, 2);
    pace_run(&s, &p, 30000.0);
    s.period = hz60;
    pace_run(&s, &p, 3000.0);
    TAP_OK(s.k_lo == 16 && s.gap_hi < 17.0, "120 to 60 Hz: K and the rate do not pay for the change");
    pace_run(&s, &p, 5000.0);
    TAP_OK(pace_settled(&s, 1, 16), "120 to 60 Hz: then an even 60 per second at K 16");
    s.period = hz120;
    pace_run(&s, &p, 3000.0);
    TAP_OK(s.gap_lo > 16.0 && s.gap_hi < 17.0, "60 to 120 Hz: 60 per second on the move, not 120");
    pace_run(&s, &p, 5000.0);
    TAP_OK(pace_settled(&s, 2, 16), "back at 120 Hz: an even 60 per second at K 16");

    /* One stray short interval among steady 60 Hz ones is not believed. */
    pacing_init(&p, 2, 16, 2);
    bool believed = false;
    for (int i = 0; i < 600; i++) {
        pacing_refresh(&p, i == 300 ? 2.0f : 16.667f, 10.0f);
        believed |= fabsf(p.period_ms - 16.667f) > 0.1f || p.n != 1;
    }
    TAP_OK(!believed, "a stray 2 ms interval does not change the period");

    /* The phone level's floor of 1 (gfx.c GFX_QUALITY): dropping by two
       from K 2 must reach 1 without unsigned underflow. An independent
       serial GPU costs 20 + K ms: at the floor its sustained rate is
       1000 / 21 frames per second. */
    s = pace_sim(hz60, 20.0, 1.0);
    pacing_init(&p, 1, 16, 2);
    pace_run(&s, &p, 10000.0);
    pace_run(&s, &p, 5000.0);
    TAP_OK(s.k_lo == 1 && s.k_hi == 1 && s.n_lo == 1 && s.n_hi == 1 && fabs(s.drawn / 5.0 - 1000.0 / 21.0) < 1.0,
           "K floor 1: a drop from 2 reaches 1 and sustains the independent 21 ms GPU rate");
}

/* The cherry tree, built once and shared by the three tree tests. */
static const tree_t *the_tree(void) {
    static u8     backing[TREE_ARENA_BYTES];
    static tree_t tree;
    static bool   built = false;
    if (!built) {
        arena_t arena;
        arena_init(&arena, backing, sizeof backing);
        tree_build(&tree, &arena);
        built = true;
    }
    return &tree;
}

static double node_gap(const tree_node_t *a, const tree_node_t *b) {
    return sqrt(pow(b->pos[0] - a->pos[0], 2) + pow(b->pos[1] - a->pos[1], 2) + pow(b->pos[2] - a->pos[2], 2));
}

/* Independent arc-length walk: the point of branch b at fraction u of its
   polyline's length, measured here from the nodes, and the radius there. */
static void walk_branch(const tree_t *t, u32 b, double u, double out[3], double *radius) {
    const tree_branch_t *br = &t->branches[b];
    const tree_node_t   *n  = &t->nodes[br->first_node];
    double total = 0;
    for (u32 k = 1; k < br->node_count; k++)
        total += node_gap(&n[k - 1], &n[k]);
    double left = u * total;
    for (u32 k = 1; k < br->node_count; k++) {
        double seg = node_gap(&n[k - 1], &n[k]);
        if (left <= seg || k + 1 == br->node_count) {
            double f = seg > 0 ? fmin(left / seg, 1.0) : 0.0;
            for (int i = 0; i < 3; i++)
                out[i] = n[k - 1].pos[i] + (n[k].pos[i] - n[k - 1].pos[i]) * f;
            if (radius)
                *radius = n[k - 1].radius + (n[k].radius - n[k - 1].radius) * f;
            return;
        }
        left -= seg;
    }
}

static double dist3(const double a[3], const f32 b[3]) {
    return sqrt(pow(a[0] - b[0], 2) + pow(a[1] - b[1], 2) + pow(a[2] - b[2], 2));
}

static void test_tree_attachment(void) {
    tap_begin("tree: branches attach to their parents");
    const tree_t *t = the_tree();
    bool order = t->branch_count > 0 && t->branches[0].parent == TREE_NO_PARENT, inside = true;
    for (u32 b = 1; b < t->branch_count && order; b++) {
        const tree_branch_t *br = &t->branches[b];
        order &= br->parent < b && br->level == t->branches[br->parent].level + 1 && br->node_count >= 2;
        if (!order)
            break;
        double p[3], r;
        walk_branch(t, br->parent, br->attach_u, p, &r);
        inside &= dist3(p, t->nodes[br->first_node].pos) <= r + 0.001;
    }
    TAP_OK(order, "every branch's parent comes first and is one level up");
    TAP_OK(inside, "every branch starts inside its parent's wood at attach_u");
}

/* v turned by the unit quaternion q (xyzw). */
static void quat_turn(const f32 q[4], const double v[3], double out[3]) {
    double x = q[0], y = q[1], z = q[2], w = q[3];
    double tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    out[0] = v[0] + w * tx + (y * tz - z * ty);
    out[1] = v[1] + w * ty + (z * tx - x * tz);
    out[2] = v[2] + w * tz + (x * ty - y * tx);
}

/* Each instance's stalk, `stalk` sizes long back along its local y (0: the
   instance itself), must end in the wood of its branch at attach_u. */
static bool instances_ok(const tree_t *t, const tree_instance_t *in, u32 n, double stalk, f32 lo, f32 hi) {
    bool ok = n > 0;
    for (u32 i = 0; i < n && ok; i++) {
        double p[3], radius, back[3] = { 0, -stalk * in[i].size, 0 }, w[3];
        walk_branch(t, (u32)in[i].branch, in[i].attach_u, p, &radius);
        quat_turn(in[i].quat, back, w);
        f32    end[3] = { in[i].pos[0] + (f32)w[0], in[i].pos[1] + (f32)w[1], in[i].pos[2] + (f32)w[2] };
        double q = sqrt(pow(in[i].quat[0], 2) + pow(in[i].quat[1], 2) + pow(in[i].quat[2], 2) +
                        pow(in[i].quat[3], 2));
        ok &= dist3(p, end) <= radius + 1e-4 && fabs(q - 1.0) <= 1e-4 && in[i].size >= lo && in[i].size <= hi;
    }
    return ok;
}

/* How far below the origin a mesh's stalk reaches (unit size). */
static double stalk_length(const tree_element_vertex_t *v, u32 n) {
    double low = 0;
    for (u32 i = 0; i < n; i++)
        low = fmin(low, v[i].pos[1]);
    return -low;
}

static void test_tree_instances(void) {
    tap_begin("tree: flowers, buds and leaves");
    const tree_t *t = the_tree();
    static tree_element_vertex_t flower[TREE_FLOWER_VERTICES], bud[TREE_BUD_VERTICES];
    tree_flower_mesh(flower);
    tree_bud_mesh(bud);
    TAP_OK(instances_ok(t, t->blossoms, t->blossom_count, stalk_length(flower, TREE_FLOWER_VERTICES), 0.030f, 0.038f),
           "flowers: the drawn stalk ends in the wood at attach_u, unit quat, 3.0 to 3.8 cm across");
    TAP_OK(instances_ok(t, t->buds, t->bud_count, stalk_length(bud, TREE_BUD_VERTICES), 0.010f, 0.014f) &&
               t->bud_count >= 20000 && t->bud_count < TREE_MAX_BUDS,
           "buds: the drawn stalk ends in the wood at attach_u, unit quat, 1.0 to 1.4 cm long, 20,000 or more, below the cap");
    TAP_OK(instances_ok(t, t->leaves, t->leaf_count, 0.0, 0.025f, 0.04f),
           "leaves: the stalk starts in the wood at attach_u, unit quat, 2.5 to 4 cm long");
}

/* The petals of one flower in the world, from the mesh the page draws. */
enum { PETAL_VERTICES = TREE_FLOWER_PETAL_VERTICES / 5 };
typedef struct {
    double pos[TREE_FLOWER_PETAL_VERTICES][3];
    double middle[5][3], radius[5]; /* a ball round each petal */
} corolla_t;

static void corolla_world(const tree_element_vertex_t *mesh, const tree_instance_t *f, corolla_t *out) {
    for (u32 i = 0; i < TREE_FLOWER_PETAL_VERTICES; i++) {
        double v[3] = { mesh[i].pos[0] * f->size, mesh[i].pos[1] * f->size, mesh[i].pos[2] * f->size }, w[3];
        quat_turn(f->quat, v, w);
        for (int k = 0; k < 3; k++)
            out->pos[i][k] = f->pos[k] + w[k];
    }
    for (u32 p = 0; p < 5; p++) {
        const double (*v)[3] = out->pos + p * PETAL_VERTICES;
        out->radius[p] = 0;
        for (int k = 0; k < 3; k++) {
            out->middle[p][k] = 0;
            for (u32 i = 0; i < PETAL_VERTICES; i++)
                out->middle[p][k] += v[i][k] / PETAL_VERTICES;
        }
        for (u32 i = 0; i < PETAL_VERTICES; i++)
            out->radius[p] = fmax(out->radius[p], sqrt(pow(v[i][0] - out->middle[p][0], 2) + pow(v[i][1] - out->middle[p][1], 2) +
                                                       pow(v[i][2] - out->middle[p][2], 2)));
    }
}

/* Whether the point of triangle `tri` with weights 1 - b1 - b2, b1, b2 is petal (inside the outline). */
static bool on_petal(const tree_element_vertex_t *tri, double b1, double b2) {
    double b0 = 1 - b1 - b2;
    double uvx = b0 * tri[0].uv[0] + b1 * tri[1].uv[0] + b2 * tri[2].uv[0];
    double uvy = b0 * tri[0].uv[1] + b1 * tri[1].uv[1] + b2 * tri[2].uv[1];
    f32    inner, outer;
    tree_petal_outline((f32)uvy, &inner, &outer);
    return fabs(2 * uvx - 1) >= inner && fabs(2 * uvx - 1) <= outer;
}

/* Moeller-Trumbore: whether the segment p to q passes through triangle abc;
   s is the fraction along the segment, b1 and b2 the weights of b and c. */
static bool segment_cuts_triangle(const double p[3], const double q[3], const double a[3], const double b[3],
                                  const double c[3], double *s, double *b1, double *b2) {
    double d[3], e1[3], e2[3], h[3], o[3], g[3];
    for (int k = 0; k < 3; k++) {
        d[k] = q[k] - p[k];
        e1[k] = b[k] - a[k];
        e2[k] = c[k] - a[k];
        o[k] = p[k] - a[k];
    }
    h[0] = d[1] * e2[2] - d[2] * e2[1];
    h[1] = d[2] * e2[0] - d[0] * e2[2];
    h[2] = d[0] * e2[1] - d[1] * e2[0];
    double det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
    if (fabs(det) < 1e-18)
        return false;
    *b1 = (o[0] * h[0] + o[1] * h[1] + o[2] * h[2]) / det;
    if (*b1 < 0 || *b1 > 1)
        return false;
    g[0] = o[1] * e1[2] - o[2] * e1[1];
    g[1] = o[2] * e1[0] - o[0] * e1[2];
    g[2] = o[0] * e1[1] - o[1] * e1[0];
    *b2 = (d[0] * g[0] + d[1] * g[1] + d[2] * g[2]) / det;
    if (*b2 < 0 || *b1 + *b2 > 1)
        return false;
    *s = (e2[0] * g[0] + e2[1] * g[1] + e2[2] * g[2]) / det;
    return *s >= 0 && *s <= 1;
}

/* Whether an edge of a's petals passes through one of b's petals. */
static bool corolla_cuts(const tree_element_vertex_t *mesh, const corolla_t *a, const corolla_t *b) {
    for (u32 ta = 0; ta < TREE_FLOWER_PETAL_VERTICES; ta += 3) {
        for (u32 e = 0; e < 3; e++) {
            u32 i0 = ta + e, i1 = ta + (e + 1) % 3;
            for (u32 tb = 0; tb < TREE_FLOWER_PETAL_VERTICES; tb += 3) {
                double s, b1, b2;
                u32    pa = ta / PETAL_VERTICES, pb = tb / PETAL_VERTICES;
                double apart = sqrt(pow(a->middle[pa][0] - b->middle[pb][0], 2) + pow(a->middle[pa][1] - b->middle[pb][1], 2) +
                                    pow(a->middle[pa][2] - b->middle[pb][2], 2));
                if (apart > a->radius[pa] + b->radius[pb]) { /* these two petals cannot meet */
                    tb += PETAL_VERTICES - 3 - tb % PETAL_VERTICES;
                    continue;
                }
                if (!segment_cuts_triangle(a->pos[i0], a->pos[i1], b->pos[tb], b->pos[tb + 1], b->pos[tb + 2], &s, &b1, &b2))
                    continue;
                /* On a's triangle the hit has weight 1 - s at i0 and s at i1. */
                double w[3] = { 0, 0, 0 };
                w[e] = 1 - s;
                w[(e + 1) % 3] = s;
                if (on_petal(mesh + ta, w[1], w[2]) && on_petal(mesh + tb, b1, b2))
                    return true;
            }
        }
    }
    return false;
}

static const tree_t *by_x_tree;
static int by_x(const void *a, const void *b) {
    f32 x = by_x_tree->blossoms[*(const u32 *)a].pos[0], y = by_x_tree->blossoms[*(const u32 *)b].pos[0];
    return (x > y) - (x < y);
}

/* Every 96th flower, by the drawn mesh: its petals against the petals of
   every flower near it, and points along its petals' edges against all the
   wood. The generator keeps them apart by bounding balls and rods instead. */
static void test_tree_nothing_cuts(void) {
    tap_begin("tree: nothing passes through anything else");
    const tree_t *t = the_tree();
    static tree_element_vertex_t mesh[TREE_FLOWER_VERTICES];
    tree_flower_mesh(mesh);
    double reach = 0; /* the petals' farthest point from the flower's centre, unit size */
    for (u32 i = 0; i < TREE_FLOWER_PETAL_VERTICES; i++)
        reach = fmax(reach, sqrt(pow(mesh[i].pos[0], 2) + pow(mesh[i].pos[1], 2) + pow(mesh[i].pos[2], 2)));

    static u32 order[TREE_MAX_BLOSSOMS];
    for (u32 i = 0; i < t->blossom_count; i++)
        order[i] = i;
    by_x_tree = t;
    qsort(order, t->blossom_count, sizeof order[0], by_x);

    /* Wood segments (the node that ends each) chained by the 0.1 m cell of their middle. */
    enum { CELLS = 1 << 16 };
    static i32 head[CELLS], next[TREE_MAX_NODES];
    #define WOOD_CELL(x, y, z)                                                                     \
        ((((u32)(i32)floor((x) / 0.1)) * 73856093u ^ ((u32)(i32)floor((y) / 0.1)) * 19349663u ^   \
          ((u32)(i32)floor((z) / 0.1)) * 83492791u) & (CELLS - 1))
    for (u32 i = 0; i < CELLS; i++)
        head[i] = -1;
    for (u32 b = 0; b < t->branch_count; b++) {
        for (u32 k = 1; k < t->branches[b].node_count; k++) {
            u32        i = t->branches[b].first_node + k;
            const f32 *p = t->nodes[i].pos, *q = t->nodes[i - 1].pos;
            u32        c = WOOD_CELL(0.5 * (p[0] + q[0]), 0.5 * (p[1] + q[1]), 0.5 * (p[2] + q[2]));
            next[i] = head[c];
            head[c] = (i32)i;
        }
    }

    u32 pairs = 0, cut = 0, points = 0, in_wood = 0;
    static corolla_t a, b;
    for (u32 k = 0; k < t->blossom_count; k += 96) {
        const tree_instance_t *fa = &t->blossoms[order[k]];
        corolla_world(mesh, fa, &a);
        for (i32 dir = -1; dir <= 1; dir += 2) {
            for (i64 j = (i64)k + dir; j >= 0 && j < (i64)t->blossom_count; j += dir) {
                const tree_instance_t *fb = &t->blossoms[order[j]];
                if (fabsf(fb->pos[0] - fa->pos[0]) > 2 * reach * 0.038)
                    break;
                double d = sqrt(pow(fa->pos[0] - fb->pos[0], 2) + pow(fa->pos[1] - fb->pos[1], 2) +
                                pow(fa->pos[2] - fb->pos[2], 2));
                if (d > reach * (fa->size + fb->size))
                    continue;
                corolla_world(mesh, fb, &b);
                pairs++;
                cut += corolla_cuts(mesh, &a, &b) || corolla_cuts(mesh, &b, &a);
            }
        }
        for (u32 ta = 0; ta < TREE_FLOWER_PETAL_VERTICES; ta += 3) {
            for (u32 e = 0; e < 3; e++) { /* the midpoint of each edge */
                u32    i0 = ta + e, i1 = ta + (e + 1) % 3;
                double s = 0.5, w[3] = { 0, 0, 0 }, p[3];
                w[e] = 1 - s;
                w[(e + 1) % 3] = s;
                if (!on_petal(mesh + ta, w[1], w[2]))
                    continue;
                for (int c = 0; c < 3; c++)
                    p[c] = a.pos[i0][c] + (a.pos[i1][c] - a.pos[i0][c]) * s;
                points++;
                bool inside = false;
                for (int cell = 0; cell < 27 && !inside; cell++) {
                    for (i32 i = head[WOOD_CELL(p[0] + 0.1 * (cell % 3 - 1), p[1] + 0.1 * (cell / 3 % 3 - 1),
                                                p[2] + 0.1 * (cell / 9 - 1))];
                         i >= 0 && !inside; i = next[i]) {
                        const tree_node_t *n0 = &t->nodes[i - 1], *n1 = &t->nodes[i];
                        double ab[3], ap[3], l2 = 0, dot = 0, d2 = 0;
                        for (int c = 0; c < 3; c++) {
                            ab[c] = n1->pos[c] - n0->pos[c];
                            ap[c] = p[c] - n0->pos[c];
                            l2 += ab[c] * ab[c];
                            dot += ab[c] * ap[c];
                        }
                        double u = fmin(fmax(dot / l2, 0), 1);
                        for (int c = 0; c < 3; c++)
                            d2 += pow(ap[c] - ab[c] * u, 2);
                        inside = sqrt(d2) < n0->radius + (n1->radius - n0->radius) * u;
                    }
                }
                in_wood += inside;
            }
        }
    }
    #undef WOOD_CELL
    printf("# %u pairs, %u cut; %u points, %u in wood\n", pairs, cut, points, in_wood);
    TAP_OK(pairs > 1000 && cut == 0, "no petal of a sampled flower passes through a petal of a flower near it");
    TAP_OK(points > 33000 && in_wood == 0, "no point along a sampled flower's petal edges lies inside any wood");
}

static void test_tree_envelope(void) {
    tap_begin("tree: envelope");
    const tree_t *t = the_tree();
    double top = 0, reach = 0, lo[3] = { 1e9, 1e9, 1e9 }, hi[3] = { -1e9, -1e9, -1e9 };
    bool   clear = true;
    double sectors[16] = { 0 };
    for (int set = 0; set < 4; set++) {
        u32 n = set == 0 ? t->node_count : set == 1 ? t->blossom_count : set == 2 ? t->bud_count : t->leaf_count;
        for (u32 i = 0; i < n; i++) {
            const f32 *p = set == 0 ? t->nodes[i].pos : set == 1 ? t->blossoms[i].pos : set == 2 ? t->buds[i].pos : t->leaves[i].pos;
            top   = fmax(top, p[1]);
            double rho = hypot(p[0] - TREE_BASE_X, p[2] - TREE_BASE_Z);
            reach = fmax(reach, rho);
            double az = atan2(p[2] - TREE_BASE_Z, p[0] - TREE_BASE_X);
            if (az < 0) az += 2.0 * PI_F32;
            u32 sector = (u32)(az * 16.0 / (2.0 * PI_F32)) % 16u;
            sectors[sector] = fmax(sectors[sector], rho);
            for (int k = 0; k < 3; k++) {
                lo[k] = fmin(lo[k], p[k]);
                hi[k] = fmax(hi[k], p[k]);
            }
            /* Head room over the path; elsewhere the crown may hang lower. */
            if (p[0] >= GARDEN_PATH_X0 && p[0] <= GARDEN_PATH_X1)
                clear &= p[1] >= 2.0f;
            if (set > 0)
                clear &= p[1] >= 1.3f;
        }
    }
    /* Low wood stays beside the trunk: nothing under 1.3 m further out than
       0.9 m. Include the tube radius so the limit applies to wood. */
    for (u32 i = 0; i < t->node_count; i++) {
        const tree_node_t *n = &t->nodes[i];
        if (n->pos[1] - n->radius < 1.3f)
            clear &= hypot(n->pos[0] - TREE_BASE_X, n->pos[2] - TREE_BASE_Z) + n->radius <= 0.9;
    }
    double shortest = sectors[0];
    for (int k = 1; k < 16; k++)
        shortest = fmin(shortest, sectors[k]);
    /* A Sargent cherry, wider than it is tall (grafted, 25 ft by 30 ft in
       twenty years: Bean, via Trees and Shrubs Online): a low dome about 6.5 m
       across, inspired by docs/reference_diorama.webp, 1.2 to 1.5 times as wide
       as the tree is tall. The
       spread is the extent of the flowers across every direction. */
    double widest = 0, narrowest = 1e9;
    for (int k = 0; k < 36; k++) {
        double c = cos(k * PI_F32 / 36), s = sin(k * PI_F32 / 36), a = 1e9, b = -1e9;
        for (u32 i = 0; i < t->blossom_count; i++) {
            double d = (t->blossoms[i].pos[0] - TREE_BASE_X) * c + (t->blossoms[i].pos[2] - TREE_BASE_Z) * s;
            a = fmin(a, d);
            b = fmax(b, d);
        }
        widest = fmax(widest, b - a);
        narrowest = fmin(narrowest, b - a);
    }
    printf("# crown: spread %.2f to %.2f m, height %.2f m\n", narrowest, widest, top);
    TAP_OK(narrowest >= 5.8 && widest <= 6.9 && narrowest >= 1.15 * top && top >= 4.8 && top <= 5.05,
           "the crown spreads 5.8 to 6.9 m, at least 1.15 times the tree's height of 4.8 to 5 m");
    TAP_OK(reach >= 3.5 && reach <= 3.9 && shortest >= 2.1 && shortest <= 2.9 &&
               hi[0] - lo[0] >= 5.8 && hi[0] - lo[0] <= 7.4 &&
               hi[2] - lo[2] >= 5.8 && hi[2] - lo[2] <= 7.4,
           "crown spans 5.8 to 7.4 m in x and z; longest reach 3.5 to 3.9 m, shortest sector 2.1 to 2.9 m");
    TAP_OK(clear, "2 m of head room over the path; elsewhere nothing below 1.3 m beyond 0.9 m from the base");
    TAP_OK(t->blossom_count >= 75000 && t->blossom_count < TREE_MAX_BLOSSOMS, "75,000 flowers or more, below the cap");
    TAP_OK(t->leaf_count >= 3000 && t->leaf_count <= 5000, "3,000 to 5,000 leaves");
}

/* The wood mesh of the shared tree, built once. */
static const tree_wood_mesh_t *the_wood(void) {
    static u8               backing[16u << 20];
    static tree_wood_mesh_t mesh;
    static bool             built = false;
    if (!built) {
        arena_t arena;
        arena_init(&arena, backing, sizeof backing);
        tree_wood_mesh_build(the_tree(), &mesh, &arena);
        built = true;
    }
    return &mesh;
}

#define WOOD_SAMPLE_EVERY 7 /* vertices and triangles; keeps the walks under 0.1 s */

static void test_tree_wood_surface(void) {
    tap_begin("tree: wood mesh");
    const tree_t           *t = the_tree();
    const tree_wood_mesh_t *m = the_wood();
    u32 end_child[TREE_MAX_BRANCHES] = { 0 };
    for (u32 c = 1; c < t->branch_count; c++) {
        const tree_branch_t *child = &t->branches[c];
        if (child->attach_u > 0.999f &&
            (!end_child[child->parent] || t->nodes[child->first_node].radius >
                t->nodes[t->branches[end_child[child->parent]].first_node].radius))
            end_child[child->parent] = c;
    }
    bool on_surface = m->vertex_count > 0, outward = true;
    for (u32 i = 0; i < m->vertex_count; i += WOOD_SAMPLE_EVERY) {
        const tree_wood_vertex_t *v = &m->vertices[i];
        double axis[3], r;
        walk_branch(t, (u32)v->branch, v->u, axis, &r);
        double surface[3] = { v->pos[0], v->pos[1], v->pos[2] };
        /* Undo only the tangent slide at the level ground cut, then check
           its original radial surface and outward normal as before. */
        if (v->branch == 0 && (v->u == 0 || v->pos[1] == 0.0f)) {
            u32 k = (u32)lround(v->u * (t->branches[0].node_count - 1));
            const tree_node_t *n = &t->nodes[t->branches[0].first_node + k];
            double tangent[3], along = 0, length2 = 0;
            for (int j = 0; j < 3; j++) {
                tangent[j] = 0.0;
                if (k > 0)
                    tangent[j] += (n[0].pos[j] - n[-1].pos[j]) / node_gap(n - 1, n);
                if (k + 1 < t->branches[0].node_count)
                    tangent[j] += (n[1].pos[j] - n[0].pos[j]) / node_gap(n, n + 1);
                along += (surface[j] - axis[j]) * tangent[j];
                length2 += tangent[j] * tangent[j];
            }
            on_surface &= v->u == 0 || fabs(surface[1]) < 1e-7;
            for (int j = 0; j < 3; j++)
                surface[j] -= tangent[j] * along / length2;
        }
        const tree_branch_t *br = &t->branches[(u32)v->branch];
        double end_scale = 1.0;
        /* Only a terminal fork changes the mesh axis and shrinks its last
           rings. Use that shifted axis; all other radial bounds stay tight. */
        if (end_child[(u32)v->branch]) {
            const tree_branch_t *child = &t->branches[end_child[(u32)v->branch]];
            const tree_node_t *n = &t->nodes[child->first_node];
            double end_r = t->nodes[br->first_node + br->node_count - 1].radius;
            double x = fmax(0.0, 1.0 - (1.0 - v->u) * br->length / (3.0 * end_r));
            double w = x * x * (3.0 - 2.0 * x);
            for (int j = 0; j < 3; j++) {
                double target = n[0].pos[j] + (n[1].pos[j] - n[0].pos[j]) / node_gap(n, n + 1) *
                    ((v->u - 1.0) * br->length + 1.5 * end_r);
                axis[j] += w * (target - axis[j]);
            }
            double y = fmax((x - 0.6) / 0.4, 0.0);
            end_scale = 1.0 - 0.4 * y * y * (3.0 - 2.0 * y);
            if (v->u == 1.0f)
                end_scale = 0.6; /* includes the hidden tip cone */
        }
        double off[3] = { surface[0] - axis[0], surface[1] - axis[1], surface[2] - axis[2] };
        /* The trunk and the limbs are fluted. Below 0.62 m the trunk spreads
           into its buttress roots, never beyond the longest root's length. */
        double flute = br->level >= 2 ? 0.0 : TREE_FLUTE_MAX, reach = 0.0;
        for (u32 q = 0; q < GARDEN_ROOT_COUNT; q++)
            reach = fmax(reach, GARDEN_ROOTS[q].length);
        double outer = br->level == 0 && axis[1] < 0.62 ? fmax(reach, (1.0 + flute) * r) : (1.0 + flute) * r;
        double distance = sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]), tolerance = 0.0005 + 0.01 * r;
        on_surface &= distance >= end_scale * (1.0 - flute) * r - tolerance && distance <= outer + tolerance;
        outward &= off[0] * v->normal[0] + off[1] * v->normal[1] + off[2] * v->normal[2] > 0;
    }
    TAP_OK(on_surface, "every 7th vertex lies at the branch radius from the axis at its u (0.5 mm + 1%, the foot within its roots, "
                       "plus fluting, level ground cut and buried terminal fork section)");
    TAP_OK(outward, "and its normal points away from the axis");

    bool ccw = m->index_count > 0 && m->index_count % 3 == 0;
    for (u32 k = 0; k < m->index_count / 3; k += WOOD_SAMPLE_EVERY) {
        const tree_wood_vertex_t *v[3];
        for (int j = 0; j < 3; j++)
            v[j] = &m->vertices[m->indices[3 * k + j]];
        if (v[0]->u == 1.0f && v[1]->u == 1.0f && v[2]->u == 1.0f)
            continue; /* closes a tip */
        double e1[3], e2[3], c[3], axis[3];
        for (int j = 0; j < 3; j++) {
            e1[j] = v[1]->pos[j] - v[0]->pos[j];
            e2[j] = v[2]->pos[j] - v[0]->pos[j];
            c[j]  = (v[0]->pos[j] + v[1]->pos[j] + v[2]->pos[j]) / 3;
        }
        double n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
        walk_branch(t, (u32)v[0]->branch, (v[0]->u + v[1]->u + v[2]->u) / 3, axis, NULL);
        ccw &= n[0] * (c[0] - axis[0]) + n[1] * (c[1] - axis[1]) + n[2] * (c[2] - axis[2]) > 0;
    }
    TAP_OK(ccw, "every 7th triangle is counter-clockwise seen from outside");

    /* No lower edge of bark can show: the trunk's lowest ring lies 8 cm
       under the ground where it is. */
    bool buried = true;
    u32  trunk_base = 0;
    for (u32 i = 0; i < m->vertex_count; i++) {
        const tree_wood_vertex_t *v = &m->vertices[i];
        if (v->branch == 0 && v->u == 0) {
            buried &= v->pos[1] <= garden_height(v->pos[0], v->pos[2]) - 0.08f + 1e-4f;
            trunk_base++;
        }
    }
    TAP_OK(buried && trunk_base > 0, "the trunk's lowest ring lies 8 cm under the ground");
}

/* Area of a triangle list projected onto the local y = 0 plane. */
static double projected_area(const tree_element_vertex_t *v, u32 n) {
    double a = 0;
    for (u32 i = 0; i < n; i += 3) {
        const f32 *p = v[i].pos, *q = v[i + 1].pos, *r = v[i + 2].pos;
        a += 0.5 * fabs((double)(q[2] - p[2]) * (r[0] - p[0]) - (double)(q[0] - p[0]) * (r[2] - p[2]));
    }
    return a;
}

/* The same for a petal or leaf blade's quads, but only the part its outline
   covers: each triangle is sampled on a grid of 48 x 48 smaller ones.
   *radius receives the furthest covered sample's distance from the origin. */
static double covered_area(const tree_element_vertex_t *v, u32 n, bool petal, double *radius) {
    enum { N = 48 };
    double a = 0;
    *radius = 0;
    for (u32 t = 0; t < n; t += 3) {
        double cell = projected_area(v + t, 3) / (N * N);
        for (u32 i = 0; i < N; i++) {
            for (u32 j = 0; i + j < N; j++) {
                for (u32 half = 0; half < (i + j + 1 < N ? 2u : 1u); half++) {
                    double b1 = (i + (half ? 2.0 : 1.0) / 3) / N, b2 = (j + (half ? 2.0 : 1.0) / 3) / N, b0 = 1 - b1 - b2;
                    double uvx = b0 * v[t].uv[0] + b1 * v[t + 1].uv[0] + b2 * v[t + 2].uv[0];
                    double uvy = b0 * v[t].uv[1] + b1 * v[t + 1].uv[1] + b2 * v[t + 2].uv[1];
                    f32 inner = 0, outer = 0;
                    if (petal)
                        tree_petal_outline((f32)uvy, &inner, &outer);
                    else
                        outer = tree_leaf_half_width((f32)uvy);
                    double across = fabs(2 * uvx - 1);
                    if (across < inner || across > outer)
                        continue;
                    a += cell;
                    double r = 0;
                    for (u32 k = 0; k < 3; k++) {
                        double c = b0 * v[t].pos[k] + b1 * v[t + 1].pos[k] + b2 * v[t + 2].pos[k];
                        r += c * c;
                    }
                    *radius = fmax(*radius, sqrt(r));
                }
            }
        }
    }
    return a;
}

static void test_tree_flower_meshes(void) {
    tap_begin("tree: flower meshes");
    static tree_element_vertex_t main_mesh[TREE_FLOWER_VERTICES], shadow[TREE_FLOWER_SHADOW_VERTICES];
    tree_flower_mesh(main_mesh);
    tree_flower_shadow_mesh(shadow);
    /* The actual five petal claws meet the centre of the end ring of the
       drawn stalk. Inspect the geometry in its rigid instance frame. */
    double tip[3] = {0}, root[3] = {0};
    u32 ends[2] = {0};
    for (u32 i = TREE_FLOWER_VERTICES - TREE_STALK_VERTICES; i < TREE_FLOWER_VERTICES; i++) {
        const tree_element_vertex_t *v = &main_mesh[i];
        u32 end = v->uv[1] > .5f;
        ends[end]++;
        for (u32 j = 0; j < 3; j++)
            (end ? root : tip)[j] += v->pos[j];
    }
    for (u32 j = 0; j < 3; j++) {
        tip[j] /= ends[0];
        root[j] /= ends[1];
    }
    bool joined = hypot(tip[0] - root[0], tip[2] - root[2]) <
                  (tip[1] - root[1]) * tan(2.0 * PI_F32 / 180);
    for (u32 p = 0; p < 5; p++) {
        double gap = INFINITY;
        for (u32 i = p * PETAL_VERTICES; i < (p + 1) * PETAL_VERTICES; i++)
            if (main_mesh[i].uv[0] == .5f && main_mesh[i].uv[1] == 0)
                gap = fmin(gap, dist3(tip, main_mesh[i].pos));
        joined &= gap * .038 < .0002;
    }
    TAP_OK(joined, "at maximum blossom size all five petal claws meet the pedicel within 0.2 mm and 2 degrees");

    /* Rays across a 2 mm-wide throat of a 3 cm flower, viewed up its
       stalk. Only the opaque interior of the cup can stop a ray. */
    bool closed = true;
    for (u32 ring = 0; ring <= 3; ring++) {
        for (u32 j = 0; j < 23; j++) {
            double phi = 2 * PI_F32 * (j + .37) / 23, r = .033 * ring / 3;
            double a[3] = {r * cos(phi), -.2, r * sin(phi)}, b[3] = {a[0], .2, a[2]};
            bool hit = false;
            for (u32 i = TREE_FLOWER_PETAL_VERTICES + TREE_FLOWER_STAMEN_VERTICES; i < TREE_FLOWER_VERTICES; i += 3) {
                double v[3][3], t, u, w;
                for (u32 k = 0; k < 3; k++)
                    for (u32 c = 0; c < 3; c++)
                        v[k][c] = main_mesh[i + k].pos[c];
                if (segment_cuts_triangle(a, b, v[0], v[1], v[2], &t, &u, &w)) {
                    double y = (1 - u - w) * main_mesh[i].uv[1] + u * main_mesh[i + 1].uv[1] + w * main_mesh[i + 2].uv[1];
                    hit |= y <= 0 && y > -.62; /* inside the uncut throat */
                }
            }
            closed &= hit;
        }
    }
    TAP_OK(closed, "the calyx blocks every axial sightline sampled across the flower throat");
    double radius;
    double a_main = covered_area(main_mesh, TREE_FLOWER_PETAL_VERTICES, true, &radius);
    bool inside = radius <= 0.5;
    for (u32 i = 0; i < TREE_FLOWER_SHADOW_VERTICES; i++) {
        const f32 *p = shadow[i].pos;
        inside &= sqrt((double)p[0] * p[0] + (double)p[1] * p[1] + (double)p[2] * p[2]) <= 0.5;
    }
    TAP_OK(inside, "both flowers' petals lie within radius 0.5 of the centre (unit diameter)");
    double a_shadow = projected_area(shadow, TREE_FLOWER_SHADOW_VERTICES);
    TAP_OK(a_main > 0 && fabs(a_shadow / a_main - 1) <= 0.03,
           "the shadow flower's area on the flower's plane is within 3% of the main flower's cut petals'");
}

static void test_tree_leaf_bud_shadows(void) {
    tap_begin("tree: leaf and bud shadow meshes");
    tree_element_vertex_t leaf[TREE_LEAF_VERTICES], shadow[TREE_LEAF_SHADOW_VERTICES], bud[TREE_BUD_VERTICES],
        bud_shadow[TREE_BUD_SHADOW_VERTICES];
    tree_leaf_mesh(leaf);
    tree_leaf_shadow_mesh(shadow);
    tree_bud_mesh(bud);
    tree_bud_shadow_mesh(bud_shadow);
    double radius;
    double main_area = covered_area(leaf, TREE_LEAF_BLADE_VERTICES, false, &radius);
    double shadow_area = projected_area(shadow, TREE_LEAF_SHADOW_VERTICES);
    TAP_OK(main_area > 0 && fabs(shadow_area / main_area - 1) <= 0.03,
           "leaf shadow area is within 3% of the cut blade's");

    /* The ovoid is convex and closed, so its outline seen along a
       horizontal direction d is half the sum of its triangles' areas
       projected along d. Mean over the turn of one side; a kite is flat, so
       its own area is its outline seen square on. */
    double outline = 0, kite[2] = { 0, 0 };
    enum { TURNS = 60 };
    for (u32 k = 0; k < TURNS; k++) {
        double a = (k + 0.5) / TURNS * (3.14159265358979 / 3), d[3] = { cos(a), 0, sin(a) };
        for (u32 i = 0; i < TREE_BUD_OVOID_VERTICES; i += 3) {
            const f32 *p = bud[i].pos, *q = bud[i + 1].pos, *r = bud[i + 2].pos;
            double     u[3] = { q[0] - p[0], q[1] - p[1], q[2] - p[2] }, v[3] = { r[0] - p[0], r[1] - p[1], r[2] - p[2] };
            double     c[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
            outline += 0.25 * fabs(c[0] * d[0] + c[1] * d[1] + c[2] * d[2]) / TURNS;
        }
    }
    for (u32 i = 0; i < TREE_BUD_SHADOW_VERTICES; i += 3) {
        const f32 *p = bud_shadow[i].pos, *q = bud_shadow[i + 1].pos, *r = bud_shadow[i + 2].pos;
        double     u[3] = { q[0] - p[0], q[1] - p[1], q[2] - p[2] }, v[3] = { r[0] - p[0], r[1] - p[1], r[2] - p[2] };
        double     c[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
        kite[i / 6] += 0.5 * sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    }
    TAP_OK(outline > 0 && fabs(kite[0] / outline - 1) <= 0.03 && fabs(kite[1] / outline - 1) <= 0.03,
           "each bud shadow kite's area is within 3% of the ovoid's mean outline from the side");
}

/* RGB to XYZ from the primaries' and the white's CIE xy: the primaries'
   XYZ at Y = 1 as columns, each scaled so that they sum to the white. */
static void rgb_to_xyz(const double xy[4][2], double m[3][3]) {
    double p[3][3], w[3] = { xy[3][0] / xy[3][1], 1.0, (1.0 - xy[3][0] - xy[3][1]) / xy[3][1] };
    for (int c = 0; c < 3; c++) {
        p[0][c] = xy[c][0] / xy[c][1];
        p[1][c] = 1.0;
        p[2][c] = (1.0 - xy[c][0] - xy[c][1]) / xy[c][1];
    }
    /* Cramer's rule for the scales s: p s = w. */
    double det = p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) - p[0][1] * (p[1][0] * p[2][2] - p[1][2] * p[2][0]) +
                 p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
    for (int c = 0; c < 3; c++) {
        double q[3][3];
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++) q[r][k] = k == c ? w[r] : p[r][k];
        double s = (q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) - q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) +
                    q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0])) / det;
        for (int r = 0; r < 3; r++) m[r][c] = p[r][c] * s;
    }
}

static void invert3(const double a[3][3], double out[3][3]) {
    double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                 a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            int r1 = (c + 1) % 3, r2 = (c + 2) % 3, c1 = (r + 1) % 3, c2 = (r + 2) % 3;
            out[r][c] = (a[r1][c1] * a[r2][c2] - a[r1][c2] * a[r2][c1]) / det;
        }
}

/* to_xyz^-1 from_xyz, the conversion from one space to the other. */
static void conversion(const double from[4][2], const double to[4][2], double m[3][3]) {
    double f[3][3], t[3][3], ti[3][3];
    rgb_to_xyz(from, f);
    rgb_to_xyz(to, t);
    invert3(t, ti);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) m[r][c] = ti[r][0] * f[0][c] + ti[r][1] * f[1][c] + ti[r][2] * f[2][c];
}

/* The largest difference between `want` and the shader's `const mat3 name =
   mat3(vec3(...), ...)` in file (columns); 1 if it cannot be read. */
static double shader_matrix_error(const char *file, const char *name, const double want[3][3]) {
    static char text[65536];
    char path[512], key[128];
    snprintf(path, sizeof path, "%s%s", SHADER_DIR, file);
    snprintf(key, sizeof key, "const mat3 %s = mat3(", name);
    FILE *fp = fopen(path, "rb");
    if (!fp) return 1.0;
    size_t n = fread(text, 1, sizeof text - 1, fp);
    fclose(fp);
    text[n] = '\0';
    const char *s = strstr(text, key);
    if (!s) return 1.0;
    s += strlen(key);
    double worst = 0.0;
    for (int c = 0; c < 3; c++) {
        s = strstr(s, "vec3(");
        if (!s) return 1.0;
        s += 5;
        for (int r = 0; r < 3; r++) {
            char *end;
            double v = strtod(s, &end);
            if (end == s) return 1.0;
            worst = fmax(worst, fabs(v - want[r][c]));
            s = end + strspn(end, " ,\n");
        }
    }
    return worst;
}

/* The colour matrices in the shaders against their construction from the
   primaries' CIE xy and D65's (ITU-R BT.709, BT.2020, SMPTE EG 432-1). */
static void test_colour_matrices(void) {
    tap_begin("colour matrices");
    const double srgb[4][2] = { { 0.64, 0.33 }, { 0.30, 0.60 }, { 0.15, 0.06 }, { 0.3127, 0.3290 } };
    const double rec2020[4][2] = { { 0.708, 0.292 }, { 0.170, 0.797 }, { 0.131, 0.046 }, { 0.3127, 0.3290 } };
    const double p3[4][2] = { { 0.680, 0.320 }, { 0.265, 0.690 }, { 0.150, 0.060 }, { 0.3127, 0.3290 } };
    double m[3][3];
    conversion(srgb, rec2020, m);
    TAP_OK(shader_matrix_error("sky_common.glsl", "LINEAR_SRGB_TO_LINEAR_REC2020", m) < 1e-6,
           "LINEAR_SRGB_TO_LINEAR_REC2020 is the conversion from the primaries, to 1e-6");
    conversion(rec2020, srgb, m);
    TAP_OK(shader_matrix_error("sky_common.glsl", "LINEAR_REC2020_TO_LINEAR_SRGB", m) < 1e-6,
           "LINEAR_REC2020_TO_LINEAR_SRGB is the conversion from the primaries, to 1e-6");
    conversion(rec2020, p3, m);
    TAP_OK(shader_matrix_error("scene.glsl", "LINEAR_REC2020_TO_LINEAR_P3", m) < 1e-6,
           "LINEAR_REC2020_TO_LINEAR_P3 is the conversion from the primaries, to 1e-6");
}

/* Instances sorted into cells, against the grid worked out per instance:
   random positions on both sides of the origin, some exactly on cell
   faces, each instance tagged with its index. */
static void test_cells(void) {
    tap_begin("cells");
    enum { N = 5000, MAX = 4096 };
    static f32    items[N][5]; /* position, size, tag */
    static cell_t cells[MAX];
    static u8     backing[1 << 16];
    arena_t scratch;
    arena_init(&scratch, backing, sizeof backing);
    const f32 cell_m = 0.75f;
    u32 rng = 12345u;
    for (u32 i = 0; i < N; i++) {
        for (int c = 0; c < 3; c++) {
            rng = rng * 1664525u + 1013904223u;
            items[i][c] = (i % 7 == 0) ? cell_m * (f32)((i32)(rng >> 28) - 8) : ((f32)(rng >> 8) / 16777216.0f - 0.5f) * 6.0f;
        }
        items[i][3] = 0.01f + 0.001f * (f32)(i % 13);
        items[i][4] = (f32)i;
    }
    u32 count = cells_sort(items, N, sizeof items[0], cell_m, cells, MAX, &scratch);

    static u8 seen[N];
    bool tiled = count > 0 && cells[0].first == 0, inside = true, one_cell = true, ordered = true, sized = true;
    i32  prev[3] = { 0, 0, 0 };
    for (u32 c = 0; c < count; c++) {
        tiled &= cells[c].count > 0 && (c + 1 == count ? cells[c].first + cells[c].count == N
                                                       : cells[c].first + cells[c].count == cells[c + 1].first);
        i32 k[3];
        for (int a = 0; a < 3; a++)
            k[a] = (i32)floor((double)items[cells[c].first][a] / cell_m);
        if (c > 0) /* the next cell in order of z, then y, then x */
            ordered &= k[2] > prev[2] || (k[2] == prev[2] && (k[1] > prev[1] || (k[1] == prev[1] && k[0] > prev[0])));
        memcpy(prev, k, sizeof prev);
        f32 biggest = 0;
        for (u32 i = cells[c].first; i < cells[c].first + cells[c].count && i < N; i++) {
            u32 tag = (u32)items[i][4];
            if (tag < N) seen[tag]++;
            if (i > cells[c].first) /* kept in their order */
                ordered &= items[i][4] > items[i - 1][4];
            for (int a = 0; a < 3; a++) {
                one_cell &= (i32)floor((double)items[i][a] / cell_m) == k[a];
                inside &= items[i][a] >= cells[c].lo[a] && items[i][a] <= cells[c].hi[a];
            }
            biggest = fmaxf(biggest, items[i][3]);
        }
        sized &= cells[c].size == biggest;
    }
    bool once = true;
    for (u32 i = 0; i < N; i++) once &= seen[i] == 1;
    TAP_OK(tiled && once, "every instance is in exactly one range; the ranges tile the array");
    TAP_OK(one_cell && ordered, "a range is one grid cell's instances, in their order; cells in z, y, x order");
    TAP_OK(inside && sized, "every instance lies in its range's box; the range's size is its largest");
}

/* Independent double-precision surface oracle: source points on a dense UV
   lattice AND its boundary; exact point-to-triangle targets for whole
   triangles. For clipped targets, accept the closest triangle point only
   if covered, otherwise search a dense boundary cloud (kd partition only
   accelerates this exhaustive nearest-point query). No uncut petal corners
   are admitted. EDGE/GRID can be increased for convergence measurements. */
#ifndef LEVEL_GRID
#define LEVEL_GRID 16
#endif
#ifndef LEVEL_EDGE
#define LEVEL_EDGE 128
#endif
typedef struct {
    double x[3];
} level_point_t;
typedef struct {
    level_point_t a, e, f;
    double ee, ef, ff, det;
    double uv[3][2];
} level_triangle_t;
typedef struct {
    const tree_element_vertex_t *v;
    u32 n;
    int cut; /* 0 whole triangles, 1 five petals, 2 corolla, 3 one petal, 4 disc */
} level_surface_t;

static level_point_t lp_sub(level_point_t a, level_point_t b) {
    return (level_point_t){{a.x[0] - b.x[0], a.x[1] - b.x[1], a.x[2] - b.x[2]}};
}
static double lp_dot(level_point_t a, level_point_t b) {
    return a.x[0] * b.x[0] + a.x[1] * b.x[1] + a.x[2] * b.x[2];
}
static level_point_t lp_mix(const level_triangle_t *t, double b, double c) {
    level_point_t p;
    for (u32 j = 0; j < 3; j++)
        p.x[j] = t->a.x[j] + b * t->e.x[j] + c * t->f.x[j];
    return p;
}
static level_triangle_t level_triangle(const tree_element_vertex_t *v) {
    level_triangle_t t = {0};
    for (u32 j = 0; j < 3; j++) {
        t.a.x[j] = v[0].pos[j];
        t.e.x[j] = v[1].pos[j] - (double)v[0].pos[j];
        t.f.x[j] = v[2].pos[j] - (double)v[0].pos[j];
        for (u32 k = 0; k < 2; k++)
            t.uv[j][k] = v[j].uv[k];
    }
    t.ee = lp_dot(t.e, t.e);
    t.ef = lp_dot(t.e, t.f);
    t.ff = lp_dot(t.f, t.f);
    t.det = t.ee * t.ff - t.ef * t.ef;
    return t;
}
static bool level_uv(const tree_element_vertex_t *v, u32 n, double u, double w, level_point_t *p) {
    for (u32 i = 0; i < n; i += 3) {
        const tree_element_vertex_t *a = v + i;
        double x = a[1].uv[0] - (double)a[0].uv[0], y = a[1].uv[1] - (double)a[0].uv[1];
        double z = a[2].uv[0] - (double)a[0].uv[0], t = a[2].uv[1] - (double)a[0].uv[1];
        double b = ((u - a[0].uv[0]) * t - (w - a[0].uv[1]) * z) / (x * t - y * z);
        double c = ((w - a[0].uv[1]) * x - (u - a[0].uv[0]) * y) / (x * t - y * z);
        if (b < -1e-7 || c < -1e-7 || b + c > 1 + 1e-7)
            continue;
        level_triangle_t tri = level_triangle(a);
        *p = lp_mix(&tri, b, c);
        return true;
    }
    return false;
}
/* The analytic outlines in double precision, independent of their C
   implementations; endpoints denote limits of the open seen surface. */
static void level_petal_width(double v, double *inner, double *outer) {
    *outer = v < .6 ? sin(3.141592653589793 * v / 1.2) : sqrt(fmax(0, 1 - pow((v - .6) / .4, 2)));
    *inner = .2 * fmax(0, 1 - (1 - v) / .1);
}
/* Uniform below the widest row, angular along the upper ellipse, ending
   at the notch/outer intersection. Avoids sparse samples at the round tip. */
static double level_petal_v(u32 j, u32 n) {
    if (j <= n / 2)
        return fmax(1e-7, 1.2 * j / n);
    double end = (2.352 + sqrt(2.352 * 2.352 - 4 * 1.64 * .7184)) / (2 * 1.64);
    double angle = asin((end - .6) / .4);
    return .6 + .4 * sin(angle * (2.0 * j / n - 1));
}
static bool level_covered(int cut, double u, double v) {
    if (!cut)
        return true;
    if (cut == 4) {
        f32 pu, pv;
        return tree_flower_disc((f32)(u + 10), (f32)v, &pu, &pv) > 0;
    }
    if (cut == 2) {
        double x = 2 * u - 1, y = 2.2 * v - 1.1;
        return hypot(x, y) <= .95 * (.5 + .5 * pow(fabs(cos(2.5 * atan2(y, x))), .6)) + 1e-9;
    }
    if (v < 0 || v > 1)
        return false;
    double inner, outer;
    level_petal_width(v, &inner, &outer);
    return fabs(2 * u - 1) >= inner - 1e-9 && fabs(2 * u - 1) <= outer + 1e-9;
}

static int level_axis;
static int level_point_cmp(const void *a, const void *b) {
    double x = ((const level_point_t *)a)->x[level_axis], y = ((const level_point_t *)b)->x[level_axis];
    return (x > y) - (x < y);
}
static void level_kd_build(level_point_t *p, u32 n, u32 axis) {
    if (n < 2)
        return;
    level_axis = (int)axis;
    qsort(p, n, sizeof *p, level_point_cmp);
    u32 m = n / 2;
    level_kd_build(p, m, (axis + 1) % 3);
    level_kd_build(p + m + 1, n - m - 1, (axis + 1) % 3);
}
static double level_nearest(const level_point_t *p, u32 n, u32 axis, level_point_t q, double best) {
    if (!n)
        return best;
    u32 m = n / 2;
    level_point_t d = lp_sub(q, p[m]);
    best = fmin(best, lp_dot(d, d));
    bool left = d.x[axis] < 0;
    best = level_nearest(left ? p : p + m + 1, left ? m : n - m - 1, (axis + 1) % 3, q, best);
    if (d.x[axis] * d.x[axis] < best)
        best = level_nearest(left ? p + m + 1 : p, left ? n - m - 1 : m, (axis + 1) % 3, q, best);
    return best;
}
static bool level_cut_at(const level_triangle_t *t, double b, double c, int cut) {
    double u = t->uv[0][0] + b * (t->uv[1][0] - t->uv[0][0]) + c * (t->uv[2][0] - t->uv[0][0]);
    double v = t->uv[0][1] + b * (t->uv[1][1] - t->uv[0][1]) + c * (t->uv[2][1] - t->uv[0][1]);
    return level_covered(cut, u, v);
}
static double level_closest(const level_triangle_t *t, level_point_t p, int cut) {
    level_point_t d = lp_sub(p, t->a);
    double de = lp_dot(d, t->e), df = lp_dot(d, t->f);
    double b = (de * t->ff - df * t->ef) / t->det, c = (df * t->ee - de * t->ef) / t->det;
    if (b < 0 || c < 0 || b + c > 1) {
        double best = 1e30, wb = 0, wc = 0;
        for (u32 e = 0; e < 3; e++) {
            double b0 = e == 1, c0 = e == 2, b1 = e == 0, c1 = e == 1;
            level_point_t a = lp_mix(t, b0, c0), z = lp_sub(lp_mix(t, b1, c1), a), w = lp_sub(p, a);
            double h = fmax(0, fmin(1, lp_dot(w, z) / lp_dot(z, z)));
            level_point_t diff = lp_sub(p, lp_mix(t, b0 + h * (b1 - b0), c0 + h * (c1 - c0)));
            double r = lp_dot(diff, diff);
            if (r < best) {
                best = r;
                wb = b0 + h * (b1 - b0);
                wc = c0 + h * (c1 - c0);
            }
        }
        b = wb;
        c = wc;
    }
    if (!level_cut_at(t, b, c, cut))
        return 1e30;
    d = lp_sub(p, lp_mix(t, b, c));
    return lp_dot(d, d);
}

typedef struct {
    level_triangle_t triangles[54];
    level_point_t boundary[5 * 4 * (LEVEL_EDGE + 1)];
    u32 nt, nb;
    int cut;
    const tree_element_vertex_t *vertices;
} level_target_t;
/* Locate the actual C cover's contour on an independent axial lattice,
   bisecting crossings. Cache x/z once: every disc-cut mesh uses this same
   cover, but maps the contour onto its own facets. */
static level_point_t level_disc_edge(double x, double z, double dx, double dz, bool inside) {
    double lo = 0, hi = 1;
    for (u32 k = 0; k < 8; k++) {
        double mid = .5 * (lo + hi);
        if (level_covered(4, x + mid * dx - 10, z + mid * dz) == inside)
            lo = mid;
        else
            hi = mid;
    }
    double f = inside ? lo : hi;
    return (level_point_t){{x + f * dx, 0, z + f * dz}};
}
static void level_disc_boundary(level_target_t *out, level_surface_t s) {
    static level_point_t contour[5 * 4 * (LEVEL_EDGE + 1)];
    static u32 count;
    if (!count) {
        bool row[LEVEL_EDGE + 1];
        double step = .84 / LEVEL_EDGE; /* contains the full axial radius (< .409) */
        for (u32 i = 0; i <= LEVEL_EDGE; i++) {
            bool left = false;
            for (u32 j = 0; j <= LEVEL_EDGE; j++) {
                double x = -.42 + i * step, z = -.42 + j * step;
                bool covered = level_covered(4, x - 10, z);
                if (j && covered != left) {
                    ASSERT(count < sizeof contour / sizeof contour[0]);
                    contour[count++] = level_disc_edge(x, z, 0, -step, covered);
                }
                if (i && covered != row[j]) {
                    ASSERT(count < sizeof contour / sizeof contour[0]);
                    contour[count++] = level_disc_edge(x, z, -step, 0, covered);
                }
                left = row[j] = covered;
            }
        }
    }
    for (u32 i = 0; i < count; i++) {
        bool enclosed = level_uv(s.v, s.n, contour[i].x[0] - 10, contour[i].x[2], out->boundary + out->nb);
        ASSERT(enclosed);
        out->nb++;
    }
}
static void level_target(level_target_t *out, level_surface_t s) {
    out->nt = s.n / 3;
    out->nb = 0;
    out->cut = s.cut;
    out->vertices = s.v;
    for (u32 i = 0; i < out->nt; i++)
        out->triangles[i] = level_triangle(s.v + 3 * i);
    if (s.cut == 1 || s.cut == 3) {
        u32 petals = s.cut == 1 ? 5 : 1, per = s.n / petals;
        for (u32 p = 0; p < petals; p++)
            for (u32 j = 0; j <= LEVEL_EDGE; j++) {
                double v = level_petal_v(j, LEVEL_EDGE), in, ex;
                level_petal_width(v, &in, &ex);
                if (in > ex)
                    continue;
                for (u32 k = 0; k < 4; k++) {
                    double a = (k & 1 ? 1 : -1) * (k < 2 ? in : ex);
                    level_point_t point;
                    if (level_uv(s.v + p * per, per, .5 + .5 * a, v, &point))
                        out->boundary[out->nb++] = point;
                }
            }
    } else if (s.cut == 4) {
        level_disc_boundary(out, s);
    } else if (s.cut == 2) {
        for (u32 j = 0; j < LEVEL_EDGE * 4; j++) {
            double a = 2 * 3.141592653589793 * j / (LEVEL_EDGE * 4);
            double r = .95 * (.5 + .5 * pow(fabs(cos(2.5 * a)), .6));
            level_point_t p;
            if (level_uv(s.v, s.n, .5 + .5 * r * cos(a), .5 + r * sin(a) / 2.2, &p))
                out->boundary[out->nb++] = p;
        }
    }
    level_kd_build(out->boundary, out->nb, 0);
}
static double level_distance(const level_target_t *target, level_point_t p) {
    double best = 1e30;
    for (u32 t = 0; t < target->nt; t++)
        best = fmin(best, level_closest(target->triangles + t, p, target->cut));
    return level_nearest(target->boundary, target->nb, 0, p, best);
}
static double level_directed(level_surface_t s, const level_target_t *target) {
    double max2 = 0;
    if (!s.cut || s.cut == 4) {
        for (u32 t = 0; t < s.n; t += 3) {
            level_triangle_t tri = level_triangle(s.v + t);
            for (u32 i = 0; i <= LEVEL_GRID; i++)
                for (u32 j = 0; j <= LEVEL_GRID - i; j++) {
                    if (s.cut && !level_cut_at(&tri, (double)i / LEVEL_GRID, (double)j / LEVEL_GRID, s.cut))
                        continue;
                    level_point_t p = lp_mix(&tri, (double)i / LEVEL_GRID, (double)j / LEVEL_GRID);
                    max2 = fmax(max2, level_distance(target, p));
                }
        }
        if (s.cut == 4) {
            static level_target_t source;
            level_target(&source, s);
            for (u32 i = 0; i < source.nb; i++)
                max2 = fmax(max2, level_distance(target, source.boundary[i]));
        }
    } else if (s.cut == 1 || s.cut == 3) {
        u32 petals = s.cut == 1 ? 5 : 1, per = s.n / petals;
        for (u32 p = 0; p < petals; p++)
            for (u32 j = 0; j <= LEVEL_GRID; j++) {
                double v = level_petal_v(j, LEVEL_GRID), in, ex;
                level_petal_width(v, &in, &ex);
                if (in > ex)
                    continue;
                for (u32 k = 0; k <= LEVEL_GRID / 2; k++)
                    for (u32 side = 0; side < 2; side++) {
                        double a = (side ? 1 : -1) * (in + (ex - in) * k / (LEVEL_GRID / 2));
                        level_point_t point;
                        if (!level_uv(s.v + p * per, per, .5 + .5 * a, v, &point))
                            return 1e10;
                        /* Disc-cut levels must enclose the full axial
                           projection in the union of their triangles. */
                        if (target->cut == 4) {
                            level_point_t projected;
                            if (!level_uv(target->vertices, 3 * target->nt, point.x[0] - 10, point.x[2], &projected))
                                return 1e10;
                        }
                        max2 = fmax(max2, level_distance(target, point));
                    }
            }
    } else {
        for (u32 i = 0; i < LEVEL_GRID * 4; i++) {
            double a = 2 * 3.141592653589793 * i / (LEVEL_GRID * 4);
            double r = .95 * (.5 + .5 * pow(fabs(cos(2.5 * a)), .6));
            for (u32 j = 0; j <= LEVEL_GRID / 2; j++) {
                double f = (double)j / (LEVEL_GRID / 2);
                level_point_t p;
                if (!level_uv(s.v, s.n, .5 + .5 * f * r * cos(a), .5 + f * r * sin(a) / 2.2, &p))
                    return 1e10;
                max2 = fmax(max2, level_distance(target, p));
            }
        }
    }
    return sqrt(max2);
}
static double level_hausdorff(level_surface_t a, level_surface_t b) {
    static level_target_t target;
    level_target(&target, b);
    double ab = level_directed(a, &target);
    level_target(&target, a);
    return fmax(ab, level_directed(b, &target));
}
static level_surface_t level_part(const tree_element_vertex_t *v, u32 n, u32 part, bool flower) {
    u32 begin = 0, end = 0;
    while (begin < n && (v[begin].uv[0] > 3.5f ? 2u : v[begin].uv[0] > 1.5f ? 1u : 0u) != part)
        begin += 3;
    end = begin;
    while (end < n && (v[end].uv[0] > 3.5f ? 2u : v[end].uv[0] > 1.5f ? 1u : 0u) == part)
        end += 3;
    int cut = part == 0 && flower ? (begin < n && v[begin].uv[0] < -5 ? 4 : 1) : 0;
    return (level_surface_t){v + begin, end - begin, cut};
}
static bool level_tight(double bound, double measured) {
    return measured <= bound + 1e-7 && bound <= measured * 1.15 + 1e-7;
}
static void test_tree_levels(void) {
    tap_begin("tree: level surface bounds");
    static tree_element_vertex_t flowers[TREE_FLOWER_LEVEL_VERTICES], buds[TREE_BUD_LEVEL_VERTICES];
    static tree_element_vertex_t full_flower[TREE_FLOWER_VERTICES], full_bud[TREE_BUD_VERTICES];
    tree_flower_mesh(full_flower);
    tree_bud_mesh(full_bud);
    tree_flower_levels(flowers);
    tree_bud_levels(buds);
    /* Cache identical parts shared by with/without-tail levels. */
    level_surface_t cached[24];
    double errors[24];
    u32 nc = 0;
    for (u32 kind = 0; kind < 2; kind++) {
        const tree_level_t *levels = kind ? TREE_BUD_LEVELS : TREE_FLOWER_LEVELS;
        const tree_element_vertex_t *all = kind ? buds : flowers;
        const tree_element_vertex_t *original = kind ? full_bud : full_flower;
        u32 original_n = kind ? TREE_BUD_VERTICES : TREE_FLOWER_VERTICES;
        u32 count = kind ? TREE_BUD_LEVEL_COUNT : TREE_FLOWER_LEVEL_COUNT;
        for (u32 l = 1; l < count; l++) {
            const tree_level_t *row = levels + l;
            bool ok = true;
            printf("# %s level %u: %u triangles", kind ? "bud" : "flower", l, row->count / 3);
            for (u32 part = 0; part < 3; part++) {
                level_surface_t full = level_part(original, original_n, part, !kind);
                level_surface_t low = level_part(all + row->first, row->count, part, !kind);
                double scaled = 0, fixed = 0;
                if (full.n && low.n &&
                    !(full.n == low.n && memcmp(full.v, low.v, full.n * sizeof *full.v) == 0)) {
                    u32 c = 0;
                    while (c < nc && !(cached[c].n == low.n && cached[c].cut == low.cut &&
                                       memcmp(cached[c].v, low.v, low.n * sizeof *low.v) == 0))
                        c++;
                    if (c == nc) {
                        cached[nc] = low;
                        errors[nc++] = level_hausdorff(full, low);
                    }
                    scaled = errors[c];
                } else if (full.n && !low.n) {
                    level_point_t centre = {{0, part == 1 ? .02 : 0, 0}};
                    for (u32 j = 0; j < full.n; j++) {
                        level_point_t p = {{full.v[j].pos[0], full.v[j].pos[1], full.v[j].pos[2]}};
                        level_point_t d = lp_sub(p, centre);
                        scaled = fmax(scaled, sqrt(lp_dot(d, d)));
                    }
                    static level_target_t target;
                    /* A dropped part's fixed term is distance to ALL kept
                       seen parts, not just to their vertices or their plane. */
                    fixed = 1e30;
                    for (u32 p = 0; p < 3; p++) {
                        level_surface_t kept = level_part(all + row->first, row->count, p, !kind);
                        if (!kept.n)
                            continue;
                        level_target(&target, kept);
                        fixed = fmin(fixed, sqrt(level_distance(&target, centre)));
                    }
                }
                printf(" [%g,%g]", scaled, fixed);
                /* The disc's body bound is raised above its outline error on purpose (tree_mesh.c). */
                bool raised = !kind && part == 0 && row->count == 3;
                ok &= (raised ? row->scaled[part] >= scaled : level_tight(row->scaled[part], scaled)) &&
                      level_tight(row->fixed[part], fixed);
            }
            printf("\n");
            TAP_OK(ok, "level's six bounds enclose brute-force surface errors within 15 percent");
        }
    }
}

#include "shadow_cone_tests.h"
#include "plants_tests.h"
#include "life_tests.h"

static void test_shadow_ray_drift(void) {
    tap_begin("shadow reuse error bounds");
    /* At 30 degrees elevation, a 1 m caster projects sqrt(3) m from
       its foot. At 45 degrees it projects 1 m. Test oblique azimuth too. */
    f32 diagonal = sqrtf(0.5f);
    f32 horizontal = sqrtf(0.75f) * diagonal;
    fvec3 low = { horizontal, 0.5f, horizontal };
    fvec3 high = { 0.5f, diagonal, 0.5f };
    f64 flat_shift = sqrt(3.0) - 1.0;
    TAP_OK(shadow_ray_moved(low, high, flat_shift - 1e-6, true) &&
           !shadow_ray_moved(low, high, flat_shift + 1e-6, true),
           "flat receiver drift matches closed-form oblique edge displacement");

    /* A caster 10 m along the new ray misses its old ray by 10*sin(a).
       At this angle the chord's excess is below 1 nm over that segment. */
    f64 angle = 0.0001;
    fvec3 above = { 0, 1, 0 }, rotated = { (f32)sin(angle), (f32)cos(angle), 0 };
    f64 transverse = sin(angle);
    TAP_OK(shadow_ray_moved(above, rotated, transverse - 1e-8, false) &&
           !shadow_ray_moved(above, rotated, transverse + 1e-8, false),
           "map drift brackets the transverse miss over a 10 m ray");
}

int main(void) {
    test_arena();
    test_math();
    test_camera();
    test_walker();
    test_walker_sun_follow();
    test_ground();
    test_props();
    test_plants();
    test_plant_cheap_meshes();
    test_view();
    test_input();
    test_touch_corner();
    test_touch_gestures();
    test_pinch_threshold();
    test_pinch_midpoint();
    test_app_zoom();
    test_eclipse_geometry();
    test_eclipse_travel();
    test_timezone();
    test_sun_path();
    test_path_nearest();
    static u8 backing[1024 * 1024];
    arena_t arena;
    arena_init(&arena, backing, sizeof backing);
    eclipse_sun_sweep_t sweep = eclipse_sun_sweep(&arena);
    test_shadow_selection(&sweep);
    test_shadow_sweep_index(&sweep);
    test_shadow_cone();
    test_shadow_ray_drift();
    test_shadow_average();
    test_mips();
    test_eclipse_flux();
    test_sky();
    test_eclipse_samples();
    test_scene();
    test_pinhole();
    test_pacing();
    test_tree_attachment();
    test_tree_instances();
    test_tree_nothing_cuts();
    test_tree_envelope();
    test_tree_wood_surface();
    test_tree_flower_meshes();
    test_tree_leaf_bud_shadows();
    test_tree_levels();
    test_cells();
    test_colour_matrices();
    test_life_light();
    test_life_lantern();
    test_life_behaviour();
    test_life_thresholds();
    test_life_generated_returns(the_plants(), the_tree(), the_wood());
    tap_end();
    return 0;
}
