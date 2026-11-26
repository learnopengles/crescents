#include "app/app.h"
#include "core/assert.h"
#include "core/log.h"
#include "core/math.h"
#include "graphics/gfx.h"
#ifdef CRESCENTS_DEBUG
#include "graphics/shadow.h"
#endif
#include "world/sky.h"
#include "world/view.h"

#include <math.h>
#include <string.h>

#define APP_SUN_FOLLOW_FOV_DEG   30.0f /* strictly more than 2x magnification */
#define APP_FRAME_MS_SMOOTHING   0.05f /* the debug page's readout */
#define APP_MAX_DT_S             0.1f /* a background tab or a long hitch must not teleport the walker */
#define APP_MAX_PLAY_DT_S        0.5f /* nor jump the eclipse on after one */
#define APP_PLACE_REACH_KM       100.0 /* about half the width of the path of totality */

/* How dark it is for the crickets (audio_set_ambience), from the light on
   open ground (sky_ground_lux): 0 at 1,000 lux and above,
   1 at 10 lux and below, linear in log illuminance between. */
static f32 app_night(f32 lux) {
    return f32_clamp(0.5f * (3.0f - log10f(lux)), 0.0f, 1.0f);
}

static void set_eclipse_state(app_state_t *s, eclipse_state_t e) {
    s->eclipse    = e;
    s->ground_lux = sky_ground_lux(&e);
}

void app_init_begin(app_state_t *s, void *perm_backing, size_t perm_bytes, gfx_quality_t quality) {
    ASSERT(s != NULL);
    memset(s, 0, sizeof *s);
    arena_init(&s->perm, perm_backing, perm_bytes);
    log_event("app_init", "perm_kb=%zu", perm_bytes / 1024);
    walker_init(&s->walker);
    s->path = eclipse_start_path();
    s->place = eclipse_place_from_path(s->path);
    s->zone  = timezone_on_central_line(s->place.longitude);
    set_eclipse_state(s, eclipse_state_for_place(0.0f, &s->place));
    app_set_fov(s, APP_FOV_MAX_DEG);
    s->play_speed = 1.0f;
    s->play_ut_s  = s->eclipse.ut_s;
    s->view       = APP_VIEW_TITLE;
    s->wind     = true;
    s->display_headroom = 1.0f;
    /* From the level's least K: lets the governor learn a fast display's period first. */
    const gfx_quality_settings_t *q = &GFX_QUALITY[quality];
    pacing_init(&s->pacing, q->min_k, q->max_k, q->min_k);
    s->texture_staging = ARENA_NEW_N(&s->perm, u8, GFX_TEXTURE_STAGING_BYTES);
}

u32 app_init_step_count(void) {
    return gfx_init_step_count() + 1;
}

const char *app_init_step(app_state_t *s, gfx_quality_t quality, u32 step) {
    ASSERT(!s->ready && step < app_init_step_count());
    if (step < gfx_init_step_count())
        return gfx_init_step(&s->perm, quality, step);

    s->audio = audio_create(&s->perm);
    s->stereo = ARENA_NEW_N(&s->perm, f32, APP_AUDIO_RENDER_FRAMES * 2);
    s->life = ARENA_NEW(&s->perm, life_t);
    life_init(s->life, gfx_life_sites(), &s->perm);
    log_event("app_ready", "perm_used_kb=%zu", s->perm.used / 1024);
    s->ready = true;
    return "life-and-sound";
}

void app_init(app_state_t *s, void *perm_backing, size_t perm_bytes, gfx_quality_t quality) {
    app_init_begin(s, perm_backing, perm_bytes, quality);
    for (u32 step = 0; step < app_init_step_count(); step++)
        app_init_step(s, quality, step);
}

i32 app_shader_pool_size(void) {
    return gfx_shader_pool_size();
}

void app_event(app_state_t *s, const input_event_t *ev, f32 fb_width, f32 fb_height, f32 dpi_scale) {
    ASSERT(s != NULL && ev != NULL);
    /* The title and the flight ignore walking and looking. */
    if (s->ready && (s->view == APP_VIEW_WALK || ev->kind == INPUT_EVENT_FOCUS_LOST))
        input_apply(&s->input, ev, fb_width, fb_height, dpi_scale);
}

/* Moves the eclipse to this travel, by hand or by play. */
static bool set_travel(app_state_t *s, f32 travel) {
    f32 t = f32_clamp(travel, 0.0f, 1.0f);
    if (t == s->eclipse_travel)
        return false;
    f64 *yaw = &s->walker.yaw, *pitch = &s->walker.pitch;
#ifdef CRESCENTS_DEBUG
    if (s->debug_camera) {
        yaw   = &s->debug_yaw;
        pitch = &s->debug_pitch;
    }
#endif
    eclipse_state_t next = eclipse_state_for_place(t, &s->place);
    if (s->fov_y_rad < APP_SUN_FOLLOW_FOV_DEG * (PI_F32 / 180.0f) && s->fb_aspect > 0.0f) {
        fvec3 forward = fvec3_from_yaw_pitch((f32)*yaw, (f32)*pitch);
        fvec3 right = fvec3_normalize(fvec3_cross(forward, (fvec3){ 0.0f, 1.0f, 0.0f }));
        fvec3 up = fvec3_cross(right, forward);
        f32 depth = fvec3_dot(s->eclipse.sun_dir, forward);
        f32 half_height = depth * tanf(0.5f * s->fov_y_rad);
        if (depth > 0.0f &&
            fabsf(fvec3_dot(s->eclipse.sun_dir, right)) <= half_height * s->fb_aspect &&
            fabsf(fvec3_dot(s->eclipse.sun_dir, up)) <= half_height)
            walker_follow_direction(yaw, pitch, s->eclipse.sun_dir, next.sun_dir);
    }
    s->eclipse_travel = t;
    set_eclipse_state(s, next);
    return true;
}

void app_set_eclipse(app_state_t *s, f32 travel) {
    ASSERT(s != NULL);
    if (!set_travel(s, travel))
        return;
    s->eclipse_set = true;
    s->play_ut_s   = s->eclipse.ut_s; /* playing goes on from here */
}

void app_set_path(app_state_t *s, f32 path) {
    ASSERT(s != NULL);
    f32 p = f32_clamp(path, 0.0f, 1.0f);
    if (p == s->path)
        return;
    s->path        = p;
    s->place       = eclipse_place_from_path(p);
    s->zone        = timezone_on_central_line(s->place.longitude);
    set_eclipse_state(s, eclipse_state_for_place(s->eclipse_travel, &s->place));
    s->eclipse_set = true;
    s->play_ut_s   = s->eclipse.ut_s;
}

bool app_set_place(app_state_t *s, double latitude_deg, double longitude_deg) {
    ASSERT(s != NULL);
    double km;
    f32    path = eclipse_path_nearest(latitude_deg, longitude_deg, &km);
    if (!(km <= APP_PLACE_REACH_KM))
        return false;
    app_set_path(s, path);
    return true;
}

void app_set_ut(app_state_t *s, double ut_s) {
    ASSERT(s != NULL);
    app_set_eclipse(s, eclipse_travel_for_ut(ut_s, &s->place));
}

void app_set_walker(app_state_t *s, f32 x, f32 z, f32 yaw_deg, f32 pitch_deg) {
    ASSERT(s != NULL);
    const f64 radians = PI_F64 / 180.0;
    walker_place(&s->walker, x, z, yaw_deg * radians, pitch_deg * radians);
}

void app_set_playing(app_state_t *s, bool on) {
    ASSERT(s != NULL);
    if (on && !s->playing && s->eclipse_travel >= 1.0f)
        app_set_eclipse(s, 0.0f);
    s->playing   = on;
    s->play_ut_s = s->eclipse.ut_s;
}

void app_set_play_speed(app_state_t *s, f32 speed) {
    ASSERT(s != NULL);
    s->play_speed = speed > 0.0f ? speed : 1.0f;
}

void app_start(app_state_t *s, bool cut, bool play) {
    ASSERT(s != NULL);
    if (s->view != APP_VIEW_TITLE)
        return;
    s->view     = cut ? APP_VIEW_WALK : APP_VIEW_FLIGHT;
    s->flight_s = 0.0f;
    app_set_playing(s, play);
}

bool app_walking(const app_state_t *s) {
    return s->ready && s->view == APP_VIEW_WALK;
}

#ifdef CRESCENTS_DEBUG
void app_set_debug_view(app_state_t *s, f32 cx, f32 cz, f32 side, u32 receiver) {
    ASSERT(s != NULL);
    s->debug_cx       = cx;
    s->debug_cz       = cz;
    s->debug_side     = side > 0.0f ? side : 0.0f;
    s->debug_receiver = receiver;
}

void app_set_debug_camera(app_state_t *s, bool on, fvec3 eye, f32 yaw_deg, f32 pitch_deg) {
    ASSERT(s != NULL);
    s->debug_camera = on;
    s->debug_eye    = eye;
    s->debug_yaw    = yaw_deg * (PI_F32 / 180.0f);
    s->debug_pitch  = pitch_deg * (PI_F32 / 180.0f);
}

void app_set_sky_debug(app_state_t *s, u32 probe_mode, bool single_only) {
    ASSERT(s != NULL);
    s->sky_probe       = probe_mode <= 4 ? probe_mode : 0;
    s->sky_single_only = single_only;
}

void app_scene_target(i32 out[2]) {
    gfx_scene_target(out);
}

u32 app_shadow_samples(const app_state_t *s) {
    ASSERT(s != NULL);
    return s->ready ? shadow_static_samples() : 0;
}
#endif

void app_set_display(app_state_t *s, f32 headroom, bool p3) {
    ASSERT(s != NULL);
    s->display_headroom = headroom;
    s->display_p3       = p3;
}

u8 *app_texture_staging(app_state_t *s) {
    return gfx_textures_available() ? s->texture_staging : NULL;
}

void app_texture_ready(app_state_t *s, i32 slot, i32 width, i32 height) {
    ASSERT(s != NULL);
    u8 *staging = app_texture_staging(s);
    if (staging)
        gfx_texture_ready(slot, staging, width, height);
}

bool app_refresh(app_state_t *s, f32 dt_s, f32 raw_dt_s, f32 gpu_ms) {
    ASSERT(s != NULL);
    if (!s->ready)
        return false;
    s->undrawn_s += dt_s;
    s->undrawn_raw_s += raw_dt_s;
    return pacing_refresh(&s->pacing, raw_dt_s * 1000.0f, gpu_ms);
}

/* The solar filter's strength: none over the title; on a flight to a walker
   with the filter on (a shared view), it fades in over the flight's second
   half; on at once when switched while walking. */
static f32 filter_strength(const app_state_t *s) {
    if (!s->solar_filter || s->view == APP_VIEW_TITLE)
        return 0.0f;
    if (s->view == APP_VIEW_WALK)
        return 1.0f;
    f32 t = f32_clamp(2.0f * s->flight_s / VIEW_FLIGHT_S - 1.0f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

void app_frame(app_state_t *s, i32 fb_width, i32 fb_height, f32 dpi_scale, f64 now_s) {
    ASSERT(s != NULL && s->ready);
    s->fb_aspect = fb_width > 0 && fb_height > 0 ? (f32)fb_width / (f32)fb_height : 0.0f;
    f32 dt_s     = s->undrawn_s < APP_MAX_DT_S ? s->undrawn_s : APP_MAX_DT_S;
    s->undrawn_s = 0.0f;
    /* Play keeps real time: the smoothed duration drops the odd long refresh. */
    f32 play_dt_s    = s->undrawn_raw_s < APP_MAX_PLAY_DT_S ? s->undrawn_raw_s : APP_MAX_PLAY_DT_S;
    s->undrawn_raw_s = 0.0f;

    f32 fov_scale = s->fov_y_rad / (APP_FOV_MAX_DEG * (PI_F32 / 180.0f));
    input_frame_t in = input_take_frame(&s->input, dpi_scale, fov_scale, now_s);
    walker_input_t step = { .move_x     = in.move_x,
                            .move_y     = in.move_y,
                            .turn_yaw   = in.turn_yaw,
                            .turn_pitch = in.turn_pitch,
                            .run        = in.run };
    if (s->view == APP_VIEW_WALK) {
        walker_step(&s->walker, &step, dt_s);
        app_magnify(s, in.zoom, in.zoom_x, in.zoom_y);
    }

    if (s->playing) {
        s->play_ut_s += (double)play_dt_s * s->play_speed;
        if (s->play_ut_s >= s->place.c4_ut) {
            s->play_ut_s = s->place.c4_ut;
            s->playing   = false;
        }
        set_travel(s, eclipse_travel_for_ut(s->play_ut_s, &s->place));
    }
    f32 lux = s->ground_lux;
    audio_set_ambience(s->audio, app_night(lux), s->wind);

    view_pose_t walker = { walker_eye(&s->walker), (f32)s->walker.yaw, (f32)s->walker.pitch, s->fov_y_rad };
    view_pose_t camera = walker;
    f32 aspect = s->fb_aspect > 0.0f ? s->fb_aspect : 1.0f;
    if (s->view == APP_VIEW_TITLE)
        camera = view_title(aspect);
    if (s->view == APP_VIEW_FLIGHT) {
        s->flight_s += dt_s;
        camera = view_flight(aspect, &walker, s->flight_s / VIEW_FLIGHT_S);
        if (s->flight_s >= VIEW_FLIGHT_S)
            s->view = APP_VIEW_WALK;
    }
#ifdef CRESCENTS_DEBUG
    if (s->debug_camera)
        camera = (view_pose_t){ s->debug_eye, (f32)s->debug_yaw, (f32)s->debug_pitch, s->fov_y_rad };
#endif
    life_step(s->life, lux, camera.eye, dt_s);

    gfx_frame_t frame = { .eye        = camera.eye,
                          .yaw        = camera.yaw,
                          .pitch      = camera.pitch,
                          .fov_y_rad  = camera.fov_y_rad,
                          .solar_filter = filter_strength(s),
                          .eclipse    = s->eclipse,
                          .playing     = s->playing,
                          .play_speed  = s->play_speed,
                          .eclipse_set = s->eclipse_set,
                          .wind       = s->wind,
                          .shadow_k   = s->pacing.k,
                          .dt_s       = dt_s,
#ifdef CRESCENTS_DEBUG
                          .debug_cx   = s->debug_cx,
                          .debug_cz   = s->debug_cz,
                          .debug_side = s->debug_side,
                          .debug_receiver = s->debug_receiver,
                          .sky_probe       = s->sky_probe,
                          .sky_single_only = s->sky_single_only,
                          .card            = s->card,
#endif
                          .display_headroom = s->display_headroom,
                          .display_p3       = s->display_p3,
                          .life       = s->life->poses,
                          .fb_width   = fb_width,
                          .fb_height  = fb_height };
    gfx_draw(&frame);
    s->eclipse_set = false;

#ifdef CRESCENTS_DEBUG
    f32 ms      = dt_s * 1000.0f;
    s->frame_ms = s->frames_drawn == 0 ? ms : s->frame_ms + (ms - s->frame_ms) * APP_FRAME_MS_SMOOTHING;
#endif
    s->frames_drawn++;
}

void app_cleanup(app_state_t *s) {
    if (!s->ready)
        return;
    gfx_shutdown();
    log_event("app_cleanup", "frames=%llu", (unsigned long long)s->frames_drawn);
    s->ready = false;
}

void app_set_sound(app_state_t *s, bool enabled) {
    if (s->ready)
        audio_set_sound(s->audio, enabled);
}

void app_set_music(app_state_t *s, bool enabled) {
    if (s->ready)
        audio_set_music(s->audio, enabled);
}

f32 *app_render_audio(app_state_t *s, u32 frames, u32 device_rate) {
    ASSERT(frames <= APP_AUDIO_RENDER_FRAMES);
    if (!s->ready)
        return NULL;
    audio_render(s->audio, s->stereo, frames, device_rate);
    return s->stereo;
}
