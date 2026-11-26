#include "graphics/shadow.h"
#include "graphics/shadow_average.h"
#include "core/random.h"
#include "core/assert.h"
#include "core/log.h"
#include "world/eclipse.h"
#include "world/garden.h"
#include "world/shadow_reach.h"

#include <math.h>
#include <stddef.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"
#include "graphics/shader_shadow.h"

/* Each receiver is a horizontal rectangle with three textures over it,
   texture uv = (dot(p, u.xyz) + u.w, dot(p, v.xyz) + v.w):

   count   (RG8):   this frame's number of blocked sun samples per texel, n <= 16;
                    R by any caster, G by the tree
   layers  (DEPTH): makes each texel count at most once per sample
   history (RG16F): the accumulated shadow, either counts out of
                    history_weight or occluded fractions.

   The ground spans the slab top at y = 0. The seat spans the bench seat's
   top (world/garden.h) grown by SEAT_MARGIN_M, its 1024 texels along z. */
#define SEAT_MARGIN_M      0.02f
#define SEAT_FLOOR_M       0.005f /* the seat's own slats and anything lower cast nothing onto it */

typedef struct {
    gfx_receiver_t pub;
    i32            width, height;
    f32            plane_y;
    sg_image       count, layers, history;
    sg_view        count_att, count_tex, layers_att, history_att;
    sg_image       mask; /* garden_still: R8, the garden at rest, 1 where it casts */
    sg_view        mask_att, mask_tex;
} receiver_t;

static struct {
    receiver_t  rx[GFX_RECEIVER_COUNT];
    gfx_seat_query_t seat_query;
    bool            garden_still; /* the masks exist (shadow_init) */
    bool            mask_valid;   /* they were drawn for mask_eclipse */
    eclipse_state_t mask_eclipse;
    fvec3           mask_dir;
    f64             mask_limit; /* horizontal displacement per metre of caster height */
    fvec3           seat_tree_sun, seat_garden_sun;
    sg_sampler  nearest_smp;
    sg_shader   history_shd;
    sg_pipeline history_pip;

    /* Accumulation state, shared by the receivers. */
    u32             cursor;         /* next index of the disc sequence */
    u32             jitter_seq;     /* samples drawn so far, seeds the sub-texel jitter */
    u32             static_samples;  /* fresh samples cast in the current static run */
    f32             history_weight;  /* total for counts, effective sample weight for fractions */
    bool            history_counts;
    bool            wind_full;
    bool            static_mode;
    bool            playing;
    bool            have_eclipse;
    bool            restart_pending; /* until a frame replaces the accumulated shadow */
    eclipse_state_t eclipse;       /* the state the accumulation belongs to */
    bool            card;          /* and whether the card was in it */
    bool            initialized;
} sh;

/* Uniform in [-1/texels, +1/texels] clip units: half a texel. */
static f32 jitter(u32 h, i32 texels) {
    f32 u = random_fraction(h);
    return (2.0f * u - 1.0f) / (f32)texels;
}

static void receiver_init(receiver_t *r, const char *const labels[3]) {
    r->count = sg_make_image(&(sg_image_desc){
        .usage        = { .color_attachment = true },
        .width        = r->width,
        .height       = r->height,
        .pixel_format = SG_PIXELFORMAT_RG8,
        .sample_count = 1,
        .label        = labels[0],
    });
    r->layers = gfx_transient_image((sg_image_desc){
        .usage        = { .depth_stencil_attachment = true },
        .width        = r->width,
        .height       = r->height,
        .pixel_format = SG_PIXELFORMAT_DEPTH16,
        .sample_count = 1,
        .label        = labels[1],
    });
    r->history = sg_make_image(&(sg_image_desc){
        .usage        = { .color_attachment = true },
        .width        = r->width,
        .height       = r->height,
        .pixel_format = SG_PIXELFORMAT_RG16F,
        .sample_count = 1,
        .label        = labels[2],
    });
    r->count_att   = sg_make_view(&(sg_view_desc){ .color_attachment.image = r->count });
    r->count_tex   = sg_make_view(&(sg_view_desc){ .texture.image = r->count });
    r->layers_att  = sg_make_view(&(sg_view_desc){ .depth_stencil_attachment.image = r->layers });
    r->history_att = sg_make_view(&(sg_view_desc){ .color_attachment.image = r->history });
    r->pub.history = sg_make_view(&(sg_view_desc){ .texture.image = r->history });

    /* Fully lit until the first frame accumulates (recorded now, submitted
       with the first frame). */
    sg_begin_pass(&(sg_pass){
        .action = {
            .colors[0] = { .load_action  = SG_LOADACTION_CLEAR,
                           .store_action = SG_STOREACTION_STORE,
                           .clear_value  = { 0.0f, 0.0f, 0.0f, 0.0f } },
        },
        .attachments = { .colors[0] = r->history_att },
        .label       = "shadow-clear",
    });
    sg_end_pass();
}

void shadow_init(i32 ground_side, bool garden_still) {
    ASSERT(!sh.initialized && ground_side > 0);
    f32 h = WORLD_SLAB_HALF_SIZE_M;
    sh.rx[GFX_RECEIVER_GROUND] = (receiver_t){
        .pub    = { .u = { 0.5f / h, 0.0f, 0.0f, 0.5f }, .v = { 0.0f, 0.0f, 0.5f / h, 0.5f } },
        .width  = ground_side,
        .height = ground_side,
    };
    f32 x0 = GARDEN_SEAT_X0 - SEAT_MARGIN_M, x1 = GARDEN_SEAT_X1 + SEAT_MARGIN_M;
    f32 z0 = GARDEN_BENCH_Z - 0.5f * GARDEN_BENCH_LENGTH_M - SEAT_MARGIN_M;
    f32 z1 = GARDEN_BENCH_Z + 0.5f * GARDEN_BENCH_LENGTH_M + SEAT_MARGIN_M;
    sh.rx[GFX_RECEIVER_SEAT] = (receiver_t){
        .pub     = { .u = { 0.0f, 0.0f, 1.0f / (z1 - z0), -z0 / (z1 - z0) },
                     .v = { 1.0f / (x1 - x0), 0.0f, 0.0f, -x0 / (x1 - x0) } },
        .width   = 1024,
        .height  = 512,
        .plane_y = GARDEN_SEAT_Y,
    };
    /* Axis orientation: seat u is z (width), v is x (height). Grow by
       half a texel in world units for every possible sub-texel jitter. */
    f32 dx = 0.5f * (x1-x0) / (f32)sh.rx[GFX_RECEIVER_SEAT].height;
    f32 dz = 0.5f * (z1-z0) / (f32)sh.rx[GFX_RECEIVER_SEAT].width;
    sh.seat_query = (gfx_seat_query_t){
        .lo = { x0-dx, GARDEN_SEAT_Y, z0-dz },
        .hi = { x1+dx, GARDEN_SEAT_Y, z1+dz },
    };
    u32 cells[4];
    gfx_tree_seat_counts(cells);
    log_event("seat_culling", "tree_cells flowers=%u leaves=%u buds=%u wood_chunks=%u plant_cells=%u",
              cells[0], cells[1], cells[2], cells[3], gfx_garden_seat_cells());
    static const char *const labels[GFX_RECEIVER_COUNT][3] = {
        { "ground-shadow-count", "ground-shadow-layers", "ground-shadow-history" },
        { "seat-shadow-count", "seat-shadow-layers", "seat-shadow-history" },
    };
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++)
        receiver_init(&sh.rx[r], labels[r]);
    sh.garden_still = garden_still;
    static const char *const mask_labels[GFX_RECEIVER_COUNT] = { "ground-garden-mask", "seat-garden-mask" };
    for (u32 r = 0; garden_still && r < GFX_RECEIVER_COUNT; r++) {
        receiver_t *rx = &sh.rx[r];
        rx->mask     = sg_make_image(&(sg_image_desc){ .usage = { .color_attachment = true }, .width = rx->width,
                                                       .height = rx->height, .pixel_format = SG_PIXELFORMAT_R8,
                                                       .sample_count = 1, .label = mask_labels[r] });
        rx->mask_att = sg_make_view(&(sg_view_desc){ .color_attachment.image = rx->mask });
        rx->mask_tex = sg_make_view(&(sg_view_desc){ .texture.image = rx->mask });
        f64 across_u = (rx->pub.u[0] + rx->pub.u[2]) * (f64)rx->width;
        f64 across_v = (rx->pub.v[0] + rx->pub.v[2]) * (f64)rx->height;
        f64 limit = GFX_SHADOW_DRIFT_TEXELS / (fmax(across_u, across_v) * (GARDEN_CAST_TOP_M - rx->plane_y));
        sh.mask_limit = r == 0 ? limit : fmin(sh.mask_limit, limit);
    }

    /* Pass B reads the count with texelFetch; the binding still wants a sampler. */
    sh.nearest_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_NEAREST,
        .mag_filter = SG_FILTER_NEAREST,
        .wrap_u     = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v     = SG_WRAP_CLAMP_TO_EDGE,
    });
    /* Pass B: history = count * gain + (1 - keep) * history, one blend. */
    sh.history_shd = sg_make_shader(shadow_history_shader_desc(SG_BACKEND_WGPU));
    sh.history_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader    = sh.history_shd,
        .depth     = { .pixel_format = SG_PIXELFORMAT_NONE },
        .colors[0] = { .pixel_format = SG_PIXELFORMAT_RG16F,
                       .blend = { .enabled = true, .src_factor_rgb = SG_BLENDFACTOR_ONE,
                                  .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA } },
        .sample_count = 1,
        .label     = "shadow-history",
    });
    log_event("shadow_init", "ground=%dx%d seat=%dx%d", sh.rx[0].width, sh.rx[0].height, sh.rx[1].width,
              sh.rx[1].height);
    sh.initialized = true;
}

/* How far above a receiver's plane a caster must be to cast onto it (the
   casts' layer.y). The tree's wood below the mound round its foot is
   buried: it casts nothing onto the lawn's ground. */
static f32 floor_m(u32 receiver, bool tree) {
    if (receiver == GFX_RECEIVER_SEAT)
        return SEAT_FLOOR_M;
    return tree ? GARDEN_TRUNK_FOOT_Y_M : 0.0f;
}

f32 shadow_cut_y(u32 receiver, bool tree) {
    return (receiver == GFX_RECEIVER_SEAT ? GARDEN_SEAT_Y : 0.0f) + floor_m(receiver, tree);
}

const gfx_receiver_t *shadow_receiver(u32 receiver) {
    ASSERT(sh.initialized && receiver < GFX_RECEIVER_COUNT);
    return &sh.rx[receiver].pub;
}

u32 shadow_static_samples(void) {
    return sh.static_mode ? sh.static_samples : 0;
}

f32 shadow_history_scale(void) {
    if (sh.history_counts || sh.static_mode)
        return sh.history_weight > 0.0f ? 1.0f / sh.history_weight : 0.0f;
    return 1.0f;
}

/* The mean can move as the crescent changes, even at the same sun centre.
   Compute it exactly, including changes in the accepted sample indices. */
static fvec3 mask_direction(const eclipse_state_t *e) {
    eclipse_sun_sample_t s[64];
    u32 cursor = 0, m = eclipse_sun_samples(e, &cursor, s, 64);
    double x = 0, y = 0;
    for (u32 i = 0; i < m; i++)
        x += s[i].x, y += s[i].y;
    return eclipse_disc_direction(e, m ? x / m : 0, m ? y / m : 0);
}

static void prepare_seat(fvec3 sun, bool garden) {
    fvec3 *last = garden ? &sh.seat_garden_sun : &sh.seat_tree_sun;
    if (!shadow_ray_moved(*last, sun, 0, false))
        return;
    *last = sun;
    sh.seat_query.cone = shadow_cone(sun, atanf(ECLIPSE_SUN_TAN_RADIUS) + 1e-5f);
    if (garden)
        gfx_garden_seat_prepare(&sh.seat_query);
    else
        gfx_tree_seat_prepare(&sh.seat_query);
}

/* The garden at rest for the mean of the first 64 visible samples, no jitter. */
static void draw_masks(const eclipse_state_t *e, fvec3 d, const f32 wind[4]) {
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++) {
        const receiver_t *rx = &sh.rx[r];
        const f32 *u = rx->pub.u, *v = rx->pub.v;
        if (r == GFX_RECEIVER_SEAT)
            prepare_seat(e->sun_dir, true);
        sg_begin_pass(&(sg_pass){
            .action      = { .colors[0] = { .load_action = SG_LOADACTION_CLEAR, .store_action = SG_STOREACTION_STORE,
                                            .clear_value = { 0.0f, 0.0f, 0.0f, 0.0f } } },
            .attachments = { .colors[0] = rx->mask_att },
            .label       = "shadow-garden-mask",
        });
        gfx_garden_cast_mask(&(gfx_cast_t){
            .sun_point = { d.x, d.y, d.z, 0.0f },
            .plane_u   = { 2.0f * u[0], 2.0f * u[1], 2.0f * u[2], 2.0f * u[3] - 1.0f },
            .plane_v   = { -2.0f * v[0], -2.0f * v[1], -2.0f * v[2], 1.0f - 2.0f * v[3] },
            .plane_n   = { 0.0f, 1.0f, 0.0f, -rx->plane_y },
            .layer     = { 0.5f, floor_m(r, false), 0.0f, 0.0f },
            .wind      = { wind[0], 0.0f, 0.0f, 0.0f }, /* at rest */
        }, r);
        sg_end_pass();
    }
    sh.mask_eclipse = *e;
    sh.mask_dir     = d;
    sh.mask_valid   = true;
}

static bool eclipse_moved(const eclipse_state_t *e, const eclipse_state_t *before) {
    return e->moon_ratio != before->moon_ratio || e->moon_x != before->moon_x ||
           e->moon_y != before->moon_y || shadow_ray_moved(before->sun_dir, e->sun_dir, 0, false);
}

static void shadow_no_sun(void) {
    sh.static_samples = sh.cursor = 0;
    sh.history_weight = 0.0f;
    sh.restart_pending = true;
    sh.mask_valid = false;
}

void shadow_update(const gfx_frame_t *frame, const f32 wind[4]) {
    ASSERT(sh.initialized);
    const eclipse_state_t *e = &frame->eclipse;
    bool windy    = wind[1] != 0.0f;
    bool is_static = !windy && !frame->playing;
    bool moved     = eclipse_moved(e, &sh.eclipse);
    if (e->moon_ratio != sh.eclipse.moon_ratio) {
        sh.mask_valid = false;
        sh.restart_pending = true;
    }
    /* A restart: the first frame, the card in or out, or the eclipse moved,
       except by play (gfx_frame_t). */
    sh.restart_pending |= !sh.have_eclipse || gfx_frame_card(frame) != sh.card || frame->eclipse_set ||
                          (moved && !frame->playing && !sh.playing);
    /* A calm pause keeps its counts and starts a fresh disc sequence.
       Entering rest from windy fractions starts an exact count. */
    if (sh.restart_pending || (is_static && !sh.static_mode && !sh.history_counts))
        sh.history_weight = 0.0f;
    if (is_static && (!sh.static_mode || sh.restart_pending))
        sh.static_samples = sh.cursor = 0;
    sh.static_mode  = is_static;
    sh.playing      = frame->playing;
    sh.eclipse      = *e;
    sh.card         = gfx_frame_card(frame);
    sh.have_eclipse = true;
    if (is_static || gfx_frame_card(frame))
        sh.mask_valid = false; /* neither reads the masks */

    if (e->sun_dir.y <= 0.0f) {
        shadow_no_sun();
        return; /* no direct sun, no shadow GPU work; reset before it rises */
    }

    u32 want = frame->shadow_k;
    if (want < 1)
        want = 1;
    if (want > SHADOW_MAX_K)
        want = SHADOW_MAX_K;
    if (is_static)
        want = shadow_static_batch(sh.static_samples, want);
    if (want == 0)
        return; /* converged: the passes cost nothing any more */

    eclipse_sun_sample_t samples[SHADOW_MAX_K];
    u32 n = eclipse_sun_samples(e, &sh.cursor, samples, want);
    if (n == 0) {
        shadow_no_sun();
        return; /* totality: nothing of the sun to cast from */
    }
    fvec3 directions[SHADOW_MAX_K];
    for (u32 i = 0; i < n; i++)
        directions[i] = eclipse_disc_direction(e, samples[i].x, samples[i].y);

    /* history = c * gain + (1 - keep) * history, c = blocked samples this frame. */
    f32 window = windy || is_static ? 0.0f : shadow_calm_window(shadow_calm_tau_s(frame->play_speed), frame->dt_s, n);
    shadow_average_t mix = windy ? shadow_wind_step(sh.history_weight, n, frame->dt_s, sh.history_counts, sh.wind_full)
                                 : shadow_count_step(sh.history_weight, n, window, sh.history_counts);
    sh.history_weight = mix.weight;
    sh.history_counts = !windy;
    sh.wind_full = mix.wind_full;
    if (is_static)
        sh.static_samples += n;

    /* Pause refinement casts the garden directly. Hand changes and pauses
       remove the drift allowance. A covered mask texel contributes all n
       blocked samples to this frame, independently of the old history. */
    bool use_mask = sh.garden_still && !is_static && !gfx_frame_card(frame);
    f64 mask_limit = gfx_shadow_drift_limit(frame, sh.mask_limit);
    if (use_mask && (!sh.mask_valid || ((moved || mask_limit == 0) && eclipse_moved(e, &sh.mask_eclipse)))) {
        fvec3 d = mask_direction(e);
        if (!sh.mask_valid || mask_limit == 0 || shadow_ray_moved(sh.mask_dir, d, mask_limit, true))
            draw_masks(e, d, wind);
    }

    gfx_tree_ground_prepare(e->sun_dir, sh.rx[GFX_RECEIVER_GROUND].width);
    shadow_history_fs_params_t hist = { .mix_params = { mix.gain, mix.keep, use_mask ? (f32)n : 0.0f, 0.0f } };
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++) {
        const receiver_t *rx = &sh.rx[r];
        const f32 *u = rx->pub.u, *v = rx->pub.v;
        if (r == GFX_RECEIVER_SEAT) {
            prepare_seat(e->sun_dir, false);
            if (!use_mask)
                prepare_seat(e->sun_dir, true);
        }
        sg_begin_pass(&(sg_pass){
            .action = {
                .colors[0] = { .load_action  = SG_LOADACTION_CLEAR,
                               .store_action = SG_STOREACTION_STORE,
                               .clear_value  = { 0.0f, 0.0f, 0.0f, 0.0f } },
                .depth     = { .load_action  = SG_LOADACTION_CLEAR,
                               .clear_value  = 1.0f,
                               .store_action = SG_STOREACTION_DONTCARE },
            },
            .attachments = { .colors[0] = rx->count_att, .depth_stencil = rx->layers_att },
            .label       = "shadow-count",
        });
        /* Every caster of a sample is drawn before the next sample: the
           samples' layers fall in depth, so an earlier sample cannot mask a
           later one. Clip x = 2u - 1, y = 1 - 2v, plus the jitter. The
           tree casts for every sample; the garden once, after them, for the
           first (gfx_garden_cast). */
        gfx_cast_t first = { 0 };
        for (u32 i = 0; i < n; i++) {
            fvec3 d   = directions[i];
            u32   seq = sh.jitter_seq + i;
            gfx_cast_t cast = {
                .sun_point = { d.x, d.y, d.z, 0.0f },
                .plane_u   = { 2.0f * u[0], 2.0f * u[1], 2.0f * u[2],
                               2.0f * u[3] - 1.0f + jitter(lowbias32(2u * seq), rx->width) },
                .plane_v   = { -2.0f * v[0], -2.0f * v[1], -2.0f * v[2],
                               1.0f - 2.0f * v[3] + jitter(lowbias32(2u * seq + 1u), rx->height) },
                .plane_n   = { 0.0f, 1.0f, 0.0f, -rx->plane_y },
                .layer     = { 1.0f - (f32)(i + 1) / (f32)(n + 2), floor_m(r, false), 0.0f, 0.0f },
                .wind      = { wind[0], wind[1], 0.0f, 0.0f },
            };
            gfx_cast_t tree_cast = cast;
            tree_cast.layer[1]   = floor_m(r, true);
            gfx_tree_cast(&tree_cast, r);
            if (i == 0)
                first = cast;
        }
        if (!use_mask)
            gfx_garden_cast(&first, r, n);
        sg_end_pass();
        sg_begin_pass(&(sg_pass){
            .action = { .colors[0] = {
                .load_action = mix.keep == 1.0f ? SG_LOADACTION_CLEAR : SG_LOADACTION_LOAD,
                .clear_value = { 0.0f, 0.0f, 0.0f, 0.0f },
                .store_action = SG_STOREACTION_STORE,
            } },
            .attachments = { .colors[0] = rx->history_att },
            .label       = "shadow-history",
        });
        sg_apply_pipeline(sh.history_pip);
        sg_apply_bindings(&(sg_bindings){ .views = { [VIEW_count_tex] = rx->count_tex,
                                                     [VIEW_mask_tex]  = use_mask ? rx->mask_tex : rx->count_tex },
                                          .samplers[SMP_count_smp] = sh.nearest_smp });
        sg_apply_uniforms(UB_shadow_history_fs_params, &SG_RANGE(hist));
        sg_draw(0, 3, 1);
        sg_end_pass();
    }
    sh.restart_pending = false;
    sh.jitter_seq += n;
}

void shadow_shutdown(void) {
    if (!sh.initialized)
        return;
    sg_destroy_pipeline(sh.history_pip);
    sg_destroy_shader(sh.history_shd);
    sg_destroy_sampler(sh.nearest_smp);
    for (u32 r = 0; r < GFX_RECEIVER_COUNT; r++) {
        receiver_t *rx = &sh.rx[r];
        sg_destroy_view(rx->mask_tex); /* invalid handles (no masks) are ignored */
        sg_destroy_view(rx->mask_att);
        sg_destroy_image(rx->mask);
        sg_destroy_view(rx->pub.history);
        sg_destroy_view(rx->history_att);
        sg_destroy_view(rx->layers_att);
        sg_destroy_view(rx->count_tex);
        sg_destroy_view(rx->count_att);
        sg_destroy_image(rx->history);
        sg_destroy_image(rx->layers);
        sg_destroy_image(rx->count);
    }
    sh.initialized = false;
}
