#include "graphics/sky.h"
#include "core/assert.h"
#include "core/log.h"
#include "world/eclipse.h"
#include "world/sky.h"

#include <string.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"
#include "graphics/shader_sky.h"

/* Table sizes; shaders/sky_common.glsl and sky.glsl repeat them. */
#define SKY_TRANSMITTANCE_W 256
#define SKY_TRANSMITTANCE_H 64
#define SKY_MULTISCATTER_N  32
#define SKY_GATHER_W        64
#define SKY_GATHER_H        16
#define SKY_VIEW_W          256
#define SKY_VIEW_H          128
#define SKY_FRAME_W         4
#define SKY_SPHERE_DIRECTIONS 64
#define SKY_FRAME_RINGS     32

/* Through the solar filter the exposure is fixed: the uneclipsed disc
   centre's green, seen through the air, maps to this scene-linear value. */
#define SKY_FILTER_DISC_CENTRE 1.5f

_Static_assert(sizeof(((sky_params_t *)0)->flux) == sizeof(f32[ECLIPSE_FLUX_TABLE_SIZE][4]),
               "sky_common.glsl's flux[] must hold the eclipse flux table");

typedef struct {
    sg_image    image;
    sg_view     att, tex;
    sg_shader   shd;
    sg_pipeline pip;
} sky_table_t;

static struct {
    sky_table_t  transmittance, multiscatter, gather, view, frame;
    sky_table_t  gather_parts, rings; /* RGBA32F partial sums of tables 3 and 5 */
    sg_sampler   table_smp; /* borrowed from gfx.c */
    sg_sampler   view_smp;
    sg_sampler   fetch_smp; /* for texelFetch: nearest */
    sky_params_t params;
    sky_sun_t    sun;
    bool         have_state; /* tables 4 and 5 belong to the state below */
    double       moon_x, moon_y;
    bool         single_only;
    f32          solar_filter;
    bool         initialized;
} sk;

static sky_table_t make_table(int w, int h, sg_pixel_format format, const sg_shader_desc *desc,
                              const char *label) {
    sky_table_t t;
    t.image = sg_make_image(&(sg_image_desc){
        .usage        = { .color_attachment = true },
        .width        = w,
        .height       = h,
        .pixel_format = format,
        .sample_count = 1,
        .label        = label,
    });
    t.att = sg_make_view(&(sg_view_desc){ .color_attachment.image = t.image });
    t.tex = sg_make_view(&(sg_view_desc){ .texture.image = t.image });
    t.shd = sg_make_shader(desc);
    t.pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader       = t.shd,
        .depth        = { .pixel_format = SG_PIXELFORMAT_NONE },
        .colors[0]    = { .pixel_format = format },
        .sample_count = 1,
        .label        = label,
    });
    return t;
}

static void destroy_table(sky_table_t *t) {
    sg_destroy_pipeline(t->pip);
    sg_destroy_shader(t->shd);
    sg_destroy_view(t->tex);
    sg_destroy_view(t->att);
    sg_destroy_image(t->image);
}

/* `params`: whether the table's shader reads sky_params. */
static void draw_table(const sky_table_t *t, const sg_bindings *bindings, bool params, const char *label) {
    sg_begin_pass(&(sg_pass){
        .action      = { .colors[0] = { .load_action  = SG_LOADACTION_DONTCARE,
                                        .store_action = SG_STOREACTION_STORE } },
        .attachments = { .colors[0] = t->att },
        .label       = label,
    });
    sg_apply_pipeline(t->pip);
    if (bindings != NULL)
        sg_apply_bindings(bindings);
    if (params)
        sg_apply_uniforms(UB_sky_params, &SG_RANGE(sk.params));
    sg_draw(0, 3, 1);
    sg_end_pass();
}

static void set3(float out[4], const f32 in[3], f32 w) {
    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
    out[3] = w;
}

static void fill_constants(sky_params_t *p, sky_sun_t *sun) {
    const f32 rayleigh[3] = SKY_RAYLEIGH_SCATTERING_PER_KM;
    const f32 mie_s[3]    = SKY_MIE_SCATTERING_PER_KM;
    const f32 mie_e[3]    = SKY_MIE_EXTINCTION_PER_KM;
    const f32 ozone[3]    = SKY_OZONE_ABSORPTION_PER_KM;
    const f32 white[3]    = SKY_SOLAR_WHITE;
    const f32 limb_u[3]   = ECLIPSE_LIMB_U_RGB;
    const f32 limb_v[3]   = ECLIPSE_LIMB_V_RGB;
    const f32 disc_sr     = PI_F32 * ECLIPSE_SUN_TAN_RADIUS * ECLIPSE_SUN_TAN_RADIUS;
    f32 e0[3];
    for (int c = 0; c < 3; c++) {
        e0[c] = SKY_SOLAR_ILLUMINANCE_LUX / 1000.0f * white[c];
        sun->centre_luminance[c] = e0[c] / disc_sr / (1.0f - limb_u[c] / 3.0f - limb_v[c] / 2.0f);
    }
    set3(p->rayleigh, rayleigh, SKY_RAYLEIGH_SCALE_HEIGHT_KM);
    set3(p->mie_scattering, mie_s, SKY_MIE_SCALE_HEIGHT_KM);
    set3(p->mie_extinction, mie_e, SKY_MIE_PHASE_G);
    set3(p->ozone, ozone, SKY_OZONE_CENTRE_KM);
    set3(p->planet, (f32[3]){ SKY_GROUND_RADIUS_KM, SKY_TOP_RADIUS_KM, SKY_OBSERVER_ALTITUDE_KM },
         SKY_OZONE_HALF_WIDTH_KM);
    set3(p->solar, e0, SKY_FLOOR_ALBEDO);
}

void sky_init(sg_sampler table_smp) {
    ASSERT(!sk.initialized);
    sk.table_smp = table_smp;
    sk.view_smp  = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_LINEAR,
        .mag_filter = SG_FILTER_LINEAR,
        .wrap_u     = SG_WRAP_REPEAT,
        .wrap_v     = SG_WRAP_CLAMP_TO_EDGE,
    });
    sk.fetch_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_NEAREST,
        .mag_filter = SG_FILTER_NEAREST,
        .wrap_u     = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v     = SG_WRAP_CLAMP_TO_EDGE,
    });
    const sg_pixel_format half = SG_PIXELFORMAT_RGBA16F, full = SG_PIXELFORMAT_RGBA32F;
    sk.transmittance = make_table(SKY_TRANSMITTANCE_W, SKY_TRANSMITTANCE_H, half,
                                  sky_transmittance_shader_desc(SG_BACKEND_WGPU), "sky-transmittance");
    sk.multiscatter  = make_table(SKY_MULTISCATTER_N, SKY_MULTISCATTER_N, half,
                                  sky_multiscatter_shader_desc(SG_BACKEND_WGPU), "sky-multiscatter");
    sk.gather_parts  = make_table(SKY_GATHER_W + 1, SKY_GATHER_H * SKY_SPHERE_DIRECTIONS, full,
                                  sky_gather_parts_shader_desc(SG_BACKEND_WGPU), "sky-gather-parts");
    sk.gather        = make_table(SKY_GATHER_W, SKY_GATHER_H, half,
                                  sky_gather_shader_desc(SG_BACKEND_WGPU), "sky-gather");
    sk.view          = make_table(SKY_VIEW_W, SKY_VIEW_H, half,
                                  sky_view_shader_desc(SG_BACKEND_WGPU), "sky-view");
    sk.rings         = make_table(SKY_FRAME_RINGS, 2, full, sky_rings_shader_desc(SG_BACKEND_WGPU), "sky-rings");
    sk.frame         = make_table(SKY_FRAME_W, 1, half, sky_frame_shader_desc(SG_BACKEND_WGPU), "sky-frame");

    fill_constants(&sk.params, &sk.sun);
    draw_table(&sk.transmittance, NULL, true, "sky-transmittance");
    draw_table(&sk.multiscatter,
               &(sg_bindings){ .views    = { [VIEW_transmittance_tex] = sk.transmittance.tex },
                               .samplers = { [SMP_table_smp] = sk.table_smp } },
               true, "sky-multiscatter");

    log_event("sky_init", "view=%dx%d", SKY_VIEW_W, SKY_VIEW_H);
    sk.initialized = true;
}

void sky_update(const gfx_frame_t *frame) {
    ASSERT(sk.initialized);
    const eclipse_state_t *e = &frame->eclipse;
    /* The gather is centred on the shadow axis. The view also needs the
       observer's offset from that axis, and only the frame uses the filter. */
    bool gather_changed = !sk.have_state || sk.params.sun_right[3] != e->moon_ratio ||
                          sk.params.sun[3] != e->km_per_disc_unit ||
                          memcmp(&sk.sun.dir, &e->sun_dir, sizeof sk.sun.dir) != 0 ||
                          memcmp(&sk.sun.right, &e->sun_right, sizeof sk.sun.right) != 0 ||
                          memcmp(&sk.sun.up, &e->sun_up, sizeof sk.sun.up) != 0;
    bool view_changed = gather_changed || e->moon_x != sk.moon_x || e->moon_y != sk.moon_y ||
                        gfx_frame_sky_single_only(frame) != sk.single_only;
    if (!view_changed && frame->solar_filter == sk.solar_filter &&
        memcmp(sk.params.visible_flux, e->direct_flux_rgb, sizeof e->direct_flux_rgb) == 0)
        return;
    if (sk.params.sun_right[3] != e->moon_ratio) {
        eclipse_flux_table(e->moon_ratio, sk.params.flux);
        sk.params.moon[2] = sky_corona_beam_share(e->moon_ratio);
    }
    sk.have_state   = true;
    sk.moon_x       = e->moon_x;
    sk.moon_y       = e->moon_y;
    sk.single_only  = gfx_frame_sky_single_only(frame);
    sk.solar_filter = frame->solar_filter;

    sk.sun.dir   = e->sun_dir;
    sk.sun.right = e->sun_right;
    sk.sun.up    = e->sun_up;
    set3(sk.params.sun, (f32[3]){ e->sun_dir.x, e->sun_dir.y, e->sun_dir.z }, e->km_per_disc_unit);
    set3(sk.params.sun_right, (f32[3]){ e->sun_right.x, e->sun_right.y, e->sun_right.z },
         e->moon_ratio);
    sk.params.sun_up[0] = e->sun_up.x;
    sk.params.sun_up[1] = e->sun_up.y;
    sk.params.sun_up[2] = e->sun_up.z;
    sk.params.moon[0]  = e->moon_x;
    sk.params.moon[1]  = e->moon_y;
    sk.params.sun_up[3] = gfx_frame_sky_single_only(frame) ? 0.0f : 1.0f;
    set3(sk.params.visible_flux, e->direct_flux_rgb, SKY_FILTER_DISC_CENTRE / sk.sun.centre_luminance[1]);
    sk.params.moon[3] = frame->solar_filter;

    if (gather_changed) {
        draw_table(&sk.gather_parts,
                   &(sg_bindings){ .views    = { [VIEW_transmittance_tex] = sk.transmittance.tex },
                                   .samplers = { [SMP_table_smp] = sk.table_smp } },
                   true, "sky-gather-parts");
        draw_table(&sk.gather,
                   &(sg_bindings){ .views    = { [VIEW_parts_tex] = sk.gather_parts.tex },
                                   .samplers = { [SMP_fetch_smp] = sk.fetch_smp } },
                   false, "sky-gather");
    }
    if (view_changed) {
        draw_table(&sk.view,
                   &(sg_bindings){ .views    = { [VIEW_transmittance_tex] = sk.transmittance.tex,
                                                 [VIEW_multiscatter_tex]  = sk.multiscatter.tex,
                                                 [VIEW_gather_tex]        = sk.gather.tex },
                                   .samplers = { [SMP_table_smp] = sk.table_smp } },
                   true, "sky-view");
        draw_table(&sk.rings,
                   &(sg_bindings){ .views    = { [VIEW_sky_view_tex] = sk.view.tex },
                                   .samplers = { [SMP_sky_view_smp] = sk.view_smp } },
                   true, "sky-rings");
    }
    draw_table(&sk.frame,
               &(sg_bindings){ .views    = { [VIEW_transmittance_tex] = sk.transmittance.tex,
                                             [VIEW_rings_tex]         = sk.rings.tex },
                               .samplers = { [SMP_table_smp] = sk.table_smp,
                                             [SMP_fetch_smp] = sk.fetch_smp } },
               true, "sky-frame");
}

sg_view sky_view_texture_view(void) {
    ASSERT(sk.initialized);
    return sk.view.tex;
}

sg_sampler sky_view_sampler(void) {
    ASSERT(sk.initialized);
    return sk.view_smp;
}

sg_view sky_transmittance_texture_view(void) {
    ASSERT(sk.initialized);
    return sk.transmittance.tex;
}

sg_view sky_frame_texture_view(void) {
    ASSERT(sk.initialized);
    return sk.frame.tex;
}

sky_sun_t sky_sun(void) {
    ASSERT(sk.initialized);
    return sk.sun;
}

void sky_shutdown(void) {
    if (!sk.initialized)
        return;
    destroy_table(&sk.frame);
    destroy_table(&sk.rings);
    destroy_table(&sk.view);
    destroy_table(&sk.gather);
    destroy_table(&sk.gather_parts);
    destroy_table(&sk.multiscatter);
    destroy_table(&sk.transmittance);
    sg_destroy_sampler(sk.fetch_smp);
    sg_destroy_sampler(sk.view_smp);
    sk.have_state  = false;
    sk.initialized = false;
}
