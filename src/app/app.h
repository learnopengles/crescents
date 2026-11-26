#ifndef ECLIPSE_APP_APP_H
#define ECLIPSE_APP_APP_H

#include "audio/audio.h"
#include "core/arena.h"
#include "core/pacing.h"
#include "core/types.h"
#include "graphics/gfx.h"
#include "input/input.h"
#include "world/eclipse.h"
#include "world/life.h"
#include "world/timezone.h"
#include "world/walker.h"

/* The arena must hold garden construction scratch alongside the tree and
   texture staging buffer. The animals and synthesizer reuse the scratch
   space after construction. 88 MiB: the 81,043 KiB peak (garden_init's perm_peak_kb) + 11%. */
#define APP_PERM_ARENA_BYTES (88u * 1024u * 1024u)
enum { APP_AUDIO_RENDER_FRAMES = 1024 };

#define APP_FOV_MIN_DEG 0.6f
#define APP_FOV_MAX_DEG 60.0f /* the default; look speed is set for it */

/* What the camera shows: the title's long view of the whole diorama, the
   flight from it down to the walker (world/view.h), then the walker. */
typedef enum { APP_VIEW_TITLE, APP_VIEW_FLIGHT, APP_VIEW_WALK } app_view_t;

typedef struct {
    arena_t         perm;
    audio_t        *audio;
    f32            *stereo; /* APP_AUDIO_RENDER_FRAMES, interleaved */
    input_state_t   input;
    walker_t        walker;
    f32             eclipse_travel; /* 0..1, the page's slider */
    f32             path;
    eclipse_place_t place;          /* contact times cached for this Path */
    timezone_t      zone;           /* the legal time there */
    eclipse_state_t eclipse;        /* recomputed when the travel changes */
    f32             ground_lux;     /* light from the same eclipse state */
    bool            playing;        /* the eclipse runs on in time by itself */
    f32             play_speed;     /* simulated seconds per second */
    double          play_ut_s;      /* the simulated UT while playing; the travel follows it */
    bool            eclipse_set;    /* set by hand since the last frame (gfx_frame_t) */
    app_view_t      view;
    f32             flight_s;       /* time into the flight */
    f32             fov_y_rad;      /* the page's zoom */
    f32             fb_aspect;      /* latest frame; zero until a valid framebuffer */
    bool            solar_filter;
    bool            wind;
    pacing_t        pacing;         /* picks the refreshes drawn and the shadow's sun samples */
    f32             undrawn_s;      /* time since the last drawn frame */
    f32             undrawn_raw_s;  /* the same unsmoothed, for play's clock */
#ifdef CRESCENTS_DEBUG
    f32             debug_cx, debug_cz, debug_side; /* shadow debug view; side 0 = off */
    u32             debug_receiver;                 /* 0 the ground, 1 the bench seat */
    bool            debug_camera;    /* the view comes from debug_eye, not the walker */
    fvec3           debug_eye;
    f64             debug_yaw, debug_pitch;
    u32             sky_probe;       /* 0 off, 1-4: see gfx_frame_t */
    bool            sky_single_only; /* the sky without multiple scattering */
    bool            card;            /* the pinhole card is in the garden */
    f32             frame_ms; /* smoothed time between drawn frames, for the page's readout */
#endif
    f32             display_headroom; /* see gfx_frame_t */
    bool            display_p3;
    u8             *texture_staging; /* GFX_TEXTURE_STAGING_BYTES; the page copies textures here */
    life_t         *life;           /* the garden's animals */
    u64           frames_drawn;
    bool          ready;
} app_state_t;

/* quality: the page's level (gfx.h), fixed from here on. */
void app_init(app_state_t *s, void *perm_backing, size_t perm_bytes, gfx_quality_t quality);
/* The platform can run the same initialization one step at a time.
   Begin once, then call each step in order, using the same quality. */
void app_init_begin(app_state_t *s, void *perm_backing, size_t perm_bytes, gfx_quality_t quality);
u32 app_init_step_count(void);
const char *app_init_step(app_state_t *s, gfx_quality_t quality, u32 step);
i32 app_shader_pool_size(void);
void app_event(app_state_t *s, const input_event_t *ev, f32 fb_width, f32 fb_height, f32 dpi_scale);
/* travel: the page's eclipse slider, 0..1 (see eclipse_state_for_place). */
void app_set_eclipse(app_state_t *s, f32 travel);
void app_set_path(app_state_t *s, f32 path);
/* A view from the page's address: the Path of the central-line place
   nearest (latitude, longitude) in degrees, or false and no change when the
   place is too far from the line; the eclipse at a UT, clamped to first and
   fourth contact at the current place; the walker at a pose, in degrees,
   kept within the limits of walking. */
bool app_set_place(app_state_t *s, double latitude_deg, double longitude_deg);
void app_set_ut(app_state_t *s, double ut_s);
void app_set_walker(app_state_t *s, f32 x, f32 z, f32 yaw_deg, f32 pitch_deg);
/* Play: the simulated time runs on at `play_speed` from the eclipse's
   present moment and stops at fourth contact. Playing from fourth contact
   starts again at first contact. */
void app_set_playing(app_state_t *s, bool on);
void app_set_play_speed(app_state_t *s, f32 speed);
/* Leaves the title: the flight to the walker, or with cut a cut straight to
   it; with play, time starts to run. */
void app_start(app_state_t *s, bool cut, bool play);
/* The walker has the controls (not the title or the flight). */
bool app_walking(const app_state_t *s);
/* Vertical field of view, clamped to [0.6, 60] degrees; look speed follows it. */
void app_set_fov(app_state_t *s, f32 degrees);
/* Scales the view around a pinch midpoint in screen coordinates (-1..1,
   y up), turning the walker as far as the pitch limit permits. */
void app_magnify(app_state_t *s, f32 zoom, f32 anchor_x, f32 anchor_y);
#ifdef CRESCENTS_DEBUG
/* The debug page's views and readouts (docs/checks.md). */
void app_set_debug_view(app_state_t *s, f32 cx, f32 cz, f32 side, u32 receiver);
/* A fixed camera for repeatable comparison pictures, anywhere in the world;
   yaw and pitch as the walker's, in degrees. on = false returns to the walker. */
void app_set_debug_camera(app_state_t *s, bool on, fvec3 eye, f32 yaw_deg, f32 pitch_deg);
/* probe_mode 0 off, 1-4 (out of range is off); single_only drops multiple scattering. */
void app_set_sky_debug(app_state_t *s, u32 probe_mode, bool single_only);
/* The scene target's width and height (gfx_scene_target). */
void app_scene_target(i32 out[2]);
/* Samples in the static (wind off) ground shadow mean; 0 while the wind blows. */
u32  app_shadow_samples(const app_state_t *s);
#endif
/* The screen the page is on: headroom (peak over paper white, 1 for SDR)
   and whether it shows Display P3. Used only on the float canvas. */
void app_set_display(app_state_t *s, f32 headroom, bool p3);
/* The page can deliver textures once the staging buffer and the material
   placeholders exist. Copy RGBA8 into the buffer and call app_texture_ready. */
u8 *app_texture_staging(app_state_t *s);
void app_texture_ready(app_state_t *s, i32 slot, i32 width, i32 height);
/* Call on every display refresh. dt_s: its smoothed duration, for motion;
   raw_dt_s: its own, for pacing. gpu_ms: the latest time from submitting a
   drawn frame to the GPU finishing it, 0 when none is known. Returns true
   when this refresh is drawn: app_frame follows. On false nothing is drawn,
   and its time and input wait for the next drawn frame. */
bool app_refresh(app_state_t *s, f32 dt_s, f32 raw_dt_s, f32 gpu_ms);
/* Draws a frame, advancing everything by the time since the last one.
   dpi_scale: framebuffer pixels per CSS pixel, so look speed and the touch
   stick feel the same on every display. */
void app_frame(app_state_t *s, i32 fb_width, i32 fb_height, f32 dpi_scale, f64 now_s);
void app_cleanup(app_state_t *s);
void app_set_sound(app_state_t *s, bool enabled);
void app_set_music(app_state_t *s, bool enabled);
f32 *app_render_audio(app_state_t *s, u32 frames, u32 device_rate);

#endif
