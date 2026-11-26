/* Web platform shell: sokol_main, the per-frame loop, the translation of
   browser events into project-owned input, and the functions the page calls.
   This is the only file besides sokol_impl.c and src/graphics that sees
   sokol. */

#include "app/app.h"
#include "core/log.h"
#include "core/math.h"
#include "core/types.h"
#ifdef CRESCENTS_DEBUG
#include "platform/gpu_timer.h"
#endif

#include <math.h>
#include <stdio.h>

#include <emscripten/emscripten.h>
#include <webgpu/webgpu.h>

#define SOKOL_WGPU
#include "sokol_app.h"
#include "sokol_audio.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"

static u8          g_perm_backing[APP_PERM_ARENA_BYTES];
static app_state_t g_app;
static bool        g_sg_setup_called;
static gfx_quality_t g_quality;
static u32         g_init_step;
static bool        g_skip_init_refresh;
static bool        g_mouse_dragging;
static f32         g_display_headroom = 1.0f; /* the page's last platform_set_display */
static bool        g_display_p3;
static bool        g_audio_setup_called;
static bool        g_sound_enabled = true;
static bool        g_music_enabled = true;
static u8          g_audio_backing[128u * 1024u];
static arena_t     g_audio_arena;

/* Names shared with the page (platforms/web/shell.html) are quoted: the
   Closure compiler renames every other property of Module. */
/* Whether the page found a working float display-p3 canvas with extended
   range (before start). */
EM_JS(int, page_float_canvas, (void), { return Module['floatCanvas'] ? 1 : 0; })
/* The quality level the page chose: 1 phone, 0 full. */
EM_JS(int, page_quality_phone, (void), { return Module['quality'] === 'phone' ? 1 : 0; })
/* sokol_audio's Web Audio context, for the page's audio code (resume,
   suspend, its state); renamed together with sokol_audio's own JS. */
EM_JS(void, page_share_audio_context, (int available), {
    Module['audioContext'] = available ? Module._saudio_context : null;
    if (!available && Module._saudio_context)
        Module._saudio_context.close().catch(() => {});
})
/* The first visible refresh spans the time spent in the hidden tab. */
EM_JS(int, page_frame_active, (void), {
    if (document.hidden) return 0;
    if (!Module['skipRefresh']) return 1;
    Module['skipRefresh'] = false;
    return 0;
})
EM_JS(void, page_build_garden, (void), { Module['buildGarden'](); })
EM_JS(void, page_graphics_failed, (int lost), { Module['graphicsFailed'](lost); })
/* Whether the visitor has made a first gesture (click, tap or key). */
EM_JS(int, page_audio_begun, (void), { return Module['musicBegun'] ? 1 : 0; })

static void slog_sink(log_level_t level, const char *category, const char *message) {
    uint32_t lvl = level == LOG_INFO ? 3 : 2;
    char     buf[1200];
    snprintf(buf, sizeof buf, "%s: %s", category, message);
    slog_func("eclipse", lvl, 0, buf, 0, NULL, NULL);
}

/* ---- called by the page (platforms/web/shell.html) ----------------------- */

/* Eclipse slider position from 0 to 1, stretched near totality. */
EMSCRIPTEN_KEEPALIVE void platform_set_eclipse(f32 travel) {
    if (g_app.ready && !isnan(travel))
        app_set_eclipse(&g_app, travel);
}

EMSCRIPTEN_KEEPALIVE void platform_set_path(f32 path) {
    if (!isnan(path))
        app_set_path(&g_app, path);
}

/* A view from the page's address (app_set_place, app_set_ut, app_set_walker).
   platform_set_place returns 0, changing nothing, for a place too far from
   the central line. */
EMSCRIPTEN_KEEPALIVE int platform_set_place(double latitude_deg, double longitude_deg) {
    return g_app.ready && isfinite(latitude_deg) && isfinite(longitude_deg) &&
           app_set_place(&g_app, latitude_deg, longitude_deg);
}

EMSCRIPTEN_KEEPALIVE void platform_set_ut(double ut_s) {
    if (g_app.ready && isfinite(ut_s))
        app_set_ut(&g_app, ut_s);
}

EMSCRIPTEN_KEEPALIVE void platform_set_walker(f32 x, f32 z, f32 yaw_deg, f32 pitch_deg) {
    if (g_app.ready && isfinite(x) && isfinite(z) && isfinite(yaw_deg) && isfinite(pitch_deg))
        app_set_walker(&g_app, x, z, yaw_deg, pitch_deg);
}

/* The walker's pose for the page's address: 0 x, 1 z (metres), 2 yaw and
   3 pitch (degrees, as in platform_set_walker). */
EMSCRIPTEN_KEEPALIVE f32 platform_walker(i32 field) {
    const walker_t *w = &g_app.walker;
    const f64 degrees = 180.0 / PI_F64;
    switch (field) {
        case 0: return w->x;
        case 1: return w->z;
        case 2: return (f32)(w->yaw * degrees);
        default: return (f32)(w->pitch * degrees);
    }
}
/* Page readout: 0 Path, 1 latitude, 2 east longitude, 3 altitude at maximum (degrees);
   4 and 5 are second and third contact in UT seconds on April 8. Returns -1 until app init has completed. */
EMSCRIPTEN_KEEPALIVE double platform_path_info(i32 field) {
    if (!g_app.ready)
        return -1.0f;
    const f32 degrees=180.0f/PI_F32;
    switch(field) {
        case 1: return (f32)g_app.place.latitude*degrees;
        case 2: return (f32)g_app.place.longitude*degrees;
        case 3: return (f32)g_app.place.max_altitude*degrees;
        case 4:
            return g_app.place.c2_ut;
        case 5:
            return g_app.place.c3_ut;
        default: return g_app.path;
    }
}

/* The share of the sun's disc the moon covers, in percent, for the label. */
EMSCRIPTEN_KEEPALIVE f32 platform_eclipse_percent(void) {
    const eclipse_state_t *e = &g_app.eclipse;
    if (e->separation <= e->moon_ratio - 1.0)
        return 100.0f;
    return fminf(100.0f * e->obscuration, nextafterf(100.0f, 0.0f));
}

/* Current Eclipse slider position, including during playback. */
EMSCRIPTEN_KEEPALIVE f32 platform_eclipse_travel(void) {
    return g_app.eclipse_travel;
}

/* The simulated moment, UT seconds on 8 April 2024. */
EMSCRIPTEN_KEEPALIVE double platform_eclipse_ut(void) {
    return g_app.eclipse.ut_s;
}

/* Play: 1 runs the simulated time on, 0 pauses it. It also pauses by itself
   at fourth contact; platform_playing says which. */
EMSCRIPTEN_KEEPALIVE void platform_set_playing(int on) {
    app_set_playing(&g_app, on != 0);
}

EMSCRIPTEN_KEEPALIVE int platform_playing(void) {
    return g_app.playing;
}

/* Simulated seconds per second. */
EMSCRIPTEN_KEEPALIVE void platform_set_play_speed(f32 speed) {
    app_set_play_speed(&g_app, speed);
}

/* The page's Start: leaves the title by the flight, or with cut = 1 (reduced
   motion) straight to the walker; with play = 1 time starts to run. */
EMSCRIPTEN_KEEPALIVE void platform_start(int cut, int play) {
    app_start(&g_app, cut != 0, play != 0);
}

/* The local time at the Path's place (world/timezone.h): its offset from
   UT in minutes, and its name as a C string. */
EMSCRIPTEN_KEEPALIVE i32 platform_local_offset_min(void) {
    return g_app.zone.offset_min;
}

EMSCRIPTEN_KEEPALIVE const char *platform_local_zone(void) {
    return g_app.zone.name;
}

/* 0 the title, 1 the flight, 2 the walker (app_view_t). */
EMSCRIPTEN_KEEPALIVE int platform_view(void) {
    return (int)g_app.view;
}

/* Vertical field of view in degrees, clamped to [0.6, 60]. */
EMSCRIPTEN_KEEPALIVE void platform_set_fov(f32 degrees) {
    if (!isnan(degrees))
        app_set_fov(&g_app, degrees);
}

EMSCRIPTEN_KEEPALIVE f32 platform_fov(void) {
    return g_app.fov_y_rad / (PI_F32 / 180.0f);
}

EMSCRIPTEN_KEEPALIVE void platform_set_solar_filter(int on) {
    g_app.solar_filter = on != 0;
}

EMSCRIPTEN_KEEPALIVE void platform_set_wind(int on) {
    g_app.wind = on != 0;
}

/* ---- the debug page (docs/checks.md); left out of the published build ---- */
#ifdef CRESCENTS_DEBUG
/* The smoothed time between drawn frames, ms. */
EMSCRIPTEN_KEEPALIVE f32 platform_frame_ms(void) {
    return g_app.frame_ms;
}

/* The scene target, for the page's readout: i 0 its width, 1 its height. */
EMSCRIPTEN_KEEPALIVE i32 platform_scene_target(int i) {
    i32 t[2];
    app_scene_target(t);
    return t[i == 1 ? 1 : 0];
}

/* The smoothed time from submitting a frame to the GPU finishing it, ms. */
EMSCRIPTEN_KEEPALIVE f32 platform_gpu_ms(void) {
    return g_app.pacing.gpu_ms;
}

/* Console: a fixed camera for comparison pictures; on = 0 returns to the walker. */
EMSCRIPTEN_KEEPALIVE void platform_set_debug_camera(int on, f32 x, f32 y, f32 z, f32 yaw_deg, f32 pitch_deg) {
    if (on && !(isfinite(x) && isfinite(y) && isfinite(z) && isfinite(yaw_deg) && isfinite(pitch_deg)))
        return;
    app_set_debug_camera(&g_app, on != 0, (fvec3){ x, y, z }, yaw_deg, pitch_deg);
}

/* Shows a shadow receiver's lit fraction (receiver 0 the ground, 1 the bench
   seat; see graphics/gfx.h) over the square of `side` metres in x, z centred
   on (cx, cz) instead of the scene; side 0 turns it off. */
EMSCRIPTEN_KEEPALIVE void platform_set_debug_view(f32 cx, f32 cz, f32 side, int receiver) {
    if (side > 0 && !(isfinite(side) && isfinite(cx) && isfinite(cz)))
        return;
    app_set_debug_view(&g_app, cx, cz, side, receiver > 0 ? (u32)receiver : 0u);
}

/* Show the pinhole card for the shadow comparison in docs/checks.md. */
EMSCRIPTEN_KEEPALIVE void platform_set_card(int on) {
    g_app.card = on != 0;
}

/* Shows sky tables 4 and 5 as log-encoded codes instead of the scene
   (probe_mode 1 luminance, 2-4 R, G, B; 0 off), and/or builds the sky with
   single scattering only. */
EMSCRIPTEN_KEEPALIVE void platform_set_sky_debug(int probe_mode, int single_only) {
    app_set_sky_debug(&g_app, probe_mode > 0 ? (u32)probe_mode : 0u, single_only != 0);
}

/* Samples in the static ground shadow mean, for tools/capture_poster.mjs and
   tools/page_checks.js. */
EMSCRIPTEN_KEEPALIVE u32 platform_shadow_samples(void) {
    return app_shadow_samples(&g_app);
}
#endif

/* The screen the page is on, sent at start and whenever it changes:
   headroom (peak over paper white, 1 for SDR) and Display P3 (0 or 1). */
EMSCRIPTEN_KEEPALIVE f32 platform_set_display(f32 headroom, int p3) {
    g_display_headroom = headroom < 1.0f ? 1.0f : isfinite(headroom) ? headroom : 4.0f;
    g_display_p3       = p3 != 0;
    /* Extended range only on an HDR screen: Safari tone-maps an extended
       canvas down on an SDR screen (third_party/sokol/PATCHES.md). */
    sapp_wgpu_set_extended_range(g_display_headroom > 1.0f);
    if (g_app.ready)
        app_set_display(&g_app, g_display_headroom, g_display_p3);
    return g_display_headroom;
}

/* The page delivers a decoded texture by copying its RGBA8 bytes here, then
   calling platform_texture_ready. NULL until the material slots exist. */
EMSCRIPTEN_KEEPALIVE u8 *platform_texture_staging(void) {
    return app_texture_staging(&g_app);
}

/* The staging buffer's size in bytes: the page skips a texture that would
   not fit before copying it. */
EMSCRIPTEN_KEEPALIVE u32 platform_texture_staging_bytes(void) {
    return GFX_TEXTURE_STAGING_BYTES;
}

/* slot: gfx_texture_t; the staging buffer holds width x height RGBA8 pixels. */
EMSCRIPTEN_KEEPALIVE void platform_texture_ready(int slot, int width, int height) {
    app_texture_ready(&g_app, slot, width, height);
}

EMSCRIPTEN_KEEPALIVE u32 platform_shadow_k(void) {
    return g_app.pacing.k;
}

EMSCRIPTEN_KEEPALIVE void platform_set_sound(int enabled) {
    g_sound_enabled = enabled != 0;
    app_set_sound(&g_app, g_sound_enabled);
}

EMSCRIPTEN_KEEPALIVE void platform_set_music(int enabled) {
    g_music_enabled = enabled != 0;
    app_set_music(&g_app, g_music_enabled);
}

static bool audio_available(void) {
    if (!g_audio_setup_called || !saudio_isvalid())
        return false;
    int rate = saudio_sample_rate();
    return rate >= AUDIO_MIN_RATE && rate <= AUDIO_MAX_RATE;
}

EMSCRIPTEN_KEEPALIVE void platform_share_audio_context(void) {
    page_share_audio_context(audio_available());
}

static void *audio_alloc(size_t bytes, void *user) {
    return arena_alloc((arena_t *)user, bytes, 16);
}

static void audio_free(void *ptr, void *user) {
    (void)ptr;
    (void)user; /* program-lifetime arena */
}

static void pump_audio(void) {
    /* Nothing is rendered or queued before the visitor's first gesture,
       even where the browser lets the context run (autoplay allowed, or
       sokol_audio resuming it on a tab return): the opening and its entry
       fade begin after it. Nor does music advance in a background tab. Pump
       even on refreshes with no GPU draw. */
    if (!audio_available() || !page_audio_begun() || saudio_suspended())
        return;
    int want = saudio_expect();
    while (want > 0) {
        u32 n = (u32)want;
        if (n > APP_AUDIO_RENDER_FRAMES)
            n = APP_AUDIO_RENDER_FRAMES;
        f32 *pcm = app_render_audio(&g_app, n, (u32)saudio_sample_rate());
        saudio_push(pcm, (int)n);
        want -= (int)n;
    }
}

/* ---- input translation --------------------------------------------------- */

static input_key_t map_keycode(sapp_keycode key) {
    switch (key) {
    case SAPP_KEYCODE_W:
        return INPUT_KEY_FORWARD;
    case SAPP_KEYCODE_UP:
        return INPUT_KEY_LOOK_UP;
    case SAPP_KEYCODE_S:
        return INPUT_KEY_BACK;
    case SAPP_KEYCODE_DOWN:
        return INPUT_KEY_LOOK_DOWN;
    case SAPP_KEYCODE_A:
        return INPUT_KEY_LEFT;
    case SAPP_KEYCODE_LEFT:
        return INPUT_KEY_LOOK_LEFT;
    case SAPP_KEYCODE_D:
        return INPUT_KEY_RIGHT;
    case SAPP_KEYCODE_RIGHT:
        return INPUT_KEY_LOOK_RIGHT;
    case SAPP_KEYCODE_LEFT_SHIFT:
    case SAPP_KEYCODE_RIGHT_SHIFT:
        return INPUT_KEY_RUN;
    default:
        return INPUT_KEY_NONE;
    }
}

static void send(input_event_t ev) {
    app_event(&g_app, &ev, (f32)sapp_width(), (f32)sapp_height(), sapp_dpi_scale());
}

/* The page gives the arrow keys back to a focused slider. */
EMSCRIPTEN_KEEPALIVE void platform_release_look_keys(void) {
    f64 now_s = emscripten_get_now() * 0.001;
    for (input_key_t key = INPUT_KEY_LOOK_LEFT; key <= INPUT_KEY_LOOK_DOWN; key++)
        send((input_event_t){ .kind = INPUT_EVENT_KEY_UP, .key = key, .time_s = now_s });
}

static void send_touches(const sapp_event *e, input_event_kind_t kind) {
    for (int i = 0; i < e->num_touches; i++) {
        if (!e->touches[i].changed)
            continue;
        send((input_event_t){ .kind = kind,
                              .id   = (u64)e->touches[i].identifier,
                              .x    = e->touches[i].pos_x,
                              .y    = e->touches[i].pos_y });
    }
}

static void on_event(const sapp_event *e) {
    switch (e->type) {
    case SAPP_EVENTTYPE_KEY_DOWN:
    case SAPP_EVENTTYPE_KEY_UP: {
        input_key_t key = map_keycode(e->key_code);
        if (key != INPUT_KEY_NONE)
            send((input_event_t){ .kind = e->type == SAPP_EVENTTYPE_KEY_DOWN ? INPUT_EVENT_KEY_DOWN
                                                                             : INPUT_EVENT_KEY_UP,
                                  .key  = key, .time_s = emscripten_get_now() * 0.001 });
        break;
    }
    case SAPP_EVENTTYPE_MOUSE_DOWN:
        if (e->mouse_button == SAPP_MOUSEBUTTON_LEFT && app_walking(&g_app)) {
            /* Pointer lock must be requested from inside an input handler.
               If the browser refuses it, holding the button still looks. */
            g_mouse_dragging = true;
            sapp_lock_mouse(true);
        }
        break;
    case SAPP_EVENTTYPE_MOUSE_UP:
        if (e->mouse_button == SAPP_MOUSEBUTTON_LEFT)
            g_mouse_dragging = false;
        break;
    case SAPP_EVENTTYPE_MOUSE_MOVE:
        if (g_mouse_dragging || sapp_mouse_locked()) {
            /* sokol_app reports locked motion in CSS pixels, unlocked in framebuffer pixels. */
            f32 to_fb = sapp_mouse_locked() ? sapp_dpi_scale() : 1.0f;
            send((input_event_t){ .kind = INPUT_EVENT_POINTER_LOOK,
                                  .x    = e->mouse_dx * to_fb,
                                  .y    = e->mouse_dy * to_fb });
        }
        break;
    case SAPP_EVENTTYPE_TOUCHES_BEGAN:
        send_touches(e, INPUT_EVENT_TOUCH_DOWN);
        break;
    case SAPP_EVENTTYPE_TOUCHES_MOVED:
        send_touches(e, INPUT_EVENT_TOUCH_MOVE);
        break;
    case SAPP_EVENTTYPE_TOUCHES_ENDED:
    case SAPP_EVENTTYPE_TOUCHES_CANCELLED:
        send_touches(e, INPUT_EVENT_TOUCH_UP);
        break;
    case SAPP_EVENTTYPE_UNFOCUSED:
        g_mouse_dragging = false;
        send((input_event_t){ .kind = INPUT_EVENT_FOCUS_LOST });
        break;
    default:
        break;
    }
}

/* ---- lifecycle ----------------------------------------------------------- */

static void on_init(void) {
    f64 begin_ms = emscripten_get_now();
    g_quality = page_quality_phone() ? GFX_QUALITY_PHONE : GFX_QUALITY_FULL;
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .shader_pool_size = app_shader_pool_size(),
        .logger.func = slog_func,
    });
    g_sg_setup_called = true;
    log_set_sink(slog_sink);
    log_event("platform_init", "dpi_scale=%.2f", (double)sapp_dpi_scale());
    app_init_begin(&g_app, g_perm_backing, sizeof g_perm_backing, g_quality);
    log_event("startup_step", "name=setup ms=%.2f", emscripten_get_now() - begin_ms);
    page_build_garden();
}

static void init_audio(void) {
    app_set_display(&g_app, g_display_headroom, g_display_p3);
    app_set_sound(&g_app, g_sound_enabled);
    app_set_music(&g_app, g_music_enabled);
    arena_init(&g_audio_arena, g_audio_backing, sizeof g_audio_backing);
    saudio_setup(&(saudio_desc){
        .sample_rate = 48000,
        .num_channels = 2,
        .buffer_frames = 1024,
        .allocator = { .alloc_fn = audio_alloc, .free_fn = audio_free, .user_data = &g_audio_arena },
        .logger.func = slog_func,
    });
    g_audio_setup_called = true;
    log_event("audio_init", "valid=%d rate=%d", saudio_isvalid(), saudio_sample_rate());
}

/* The page groups short steps into tasks. A value of 1 means setup is complete. */
EMSCRIPTEN_KEEPALIVE f64 platform_init_step(void) {
    if (g_app.ready)
        return 1.0;
    f64 begin_ms = emscripten_get_now();
    const char *name = app_init_step(&g_app, g_quality, g_init_step++);
    log_event("startup_step", "name=%s ms=%.2f", name, emscripten_get_now() - begin_ms);
    if (g_app.ready) {
        begin_ms = emscripten_get_now();
        init_audio();
        log_event("startup_step", "name=audio-device ms=%.2f", emscripten_get_now() - begin_ms);
        g_skip_init_refresh = true;
    }
    const u32 total = app_init_step_count() + 2; /* setup and audio device */
    return g_app.ready ? 1.0 : (f64)(g_init_step + 1) / total;
}

/* The GPU's lag: the time from a drawn frame's submission to the GPU
   finishing it, one frame at a time (the next drawn frame is timed when the
   last completes). */
static struct {
    WGPUQueue queue;
    bool      pending;
    f64       submit_ms;
    f32       latest_ms; /* 0 until the first completes */
} g_gpu;

static void on_gpu_done(WGPUQueueWorkDoneStatus status, WGPUStringView message, void *user1, void *user2) {
    (void)message;
    (void)user1;
    (void)user2;
    g_gpu.pending = false;
    if (status == WGPUQueueWorkDoneStatus_Success)
        g_gpu.latest_ms = (f32)(emscripten_get_now() - g_gpu.submit_ms);
}

static void time_gpu(void) {
    if (g_gpu.pending)
        return;
    if (!g_gpu.queue)
        g_gpu.queue = wgpuDeviceGetQueue((WGPUDevice)sg_wgpu_device());
    g_gpu.pending   = true;
    g_gpu.submit_ms = emscripten_get_now();
    wgpuQueueOnSubmittedWorkDone(g_gpu.queue, (WGPUQueueWorkDoneCallbackInfo){
                                                  .mode     = WGPUCallbackMode_AllowSpontaneous,
                                                  .callback = on_gpu_done,
                                              });
}

/* Called on every display refresh. On one that is not drawn it returns
   before any sokol_gfx call: no surface texture is acquired (sokol_app takes
   it only in sglue_swapchain) and on the web sokol_app presents nothing
   itself, so the canvas keeps showing the last drawn frame. */
static void on_frame(void) {
    if (!g_app.ready || !page_frame_active())
        return;
    pump_audio();
    if (g_skip_init_refresh) {
        g_skip_init_refresh = false; /* this interval can contain startup work */
        return;
    }
    if (!app_refresh(&g_app, (f32)sapp_frame_duration(), (f32)sapp_frame_duration_unfiltered(), g_gpu.latest_ms))
        return;
    app_frame(&g_app, sapp_width(), sapp_height(), sapp_dpi_scale(), emscripten_get_now() * 0.001);
    time_gpu(); /* after app_frame's sg_commit submitted the frame */
}

static void on_cleanup(void) {
    if (g_audio_setup_called) {
        saudio_shutdown();
        g_audio_setup_called = false;
    }
    app_cleanup(&g_app);
    if (g_sg_setup_called) {
#ifdef CRESCENTS_DEBUG
        gpu_timer_shutdown();
#endif
        sg_shutdown();
        g_sg_setup_called = false;
    }
}

/* The release build retains log IDs even when sokol omits message text.
   A lost device cannot draw another frame. End the runtime after the page
   has shown the poster and stopped its audio and downloads. */
static void app_log(const char *tag, uint32_t level, uint32_t item, const char *message,
                    uint32_t line, const char *file, void *user) {
    if (item == SAPP_LOGITEM_WGPU_DEVICE_LOST) {
        page_graphics_failed(1);
        level = 0; /* slog_func aborts on panic */
    } else if (item == SAPP_LOGITEM_WGPU_REQUEST_ADAPTER_STATUS_UNAVAILABLE ||
               item == SAPP_LOGITEM_WGPU_REQUEST_ADAPTER_STATUS_ERROR ||
               item == SAPP_LOGITEM_WGPU_REQUEST_ADAPTER_STATUS_UNKNOWN ||
               item == SAPP_LOGITEM_WGPU_REQUEST_DEVICE_STATUS_ERROR ||
               item == SAPP_LOGITEM_WGPU_REQUEST_DEVICE_STATUS_UNKNOWN) {
        page_graphics_failed(0);
    }
    slog_func(tag, level, item, message, line, file, user);
}

sapp_desc sokol_main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    return (sapp_desc){
        .init_cb      = on_init,
        .frame_cb     = on_frame,
        .event_cb     = on_event,
        .cleanup_cb   = on_cleanup,
        .window_title = "Crescents",
        .high_dpi     = true,
        .depth_format = SAPP_PIXELFORMAT_NONE,
        /* Tab, Enter, Esc and the arrows reach the page's controls too
           (a button takes Enter from its keypress). */
        .html5.bubble_key_events  = true,
        .html5.bubble_char_events = true,
        /* rgba16float, display-p3, extended range; the page chooses the canvas format
           at startup. platform_set_display updates the tone mapping mode
           when the screen changes. */
        .hdr          = page_float_canvas() != 0,
        .logger.func  = app_log,
    };
}
