#include "graphics/gfx.h"
#include "core/assert.h"
#include "core/log.h"
#include "world/eclipse.h"
#include "world/sky.h"
#include "world/tree.h"
#include "graphics/shadow.h"
#include "graphics/sky.h"

#include <math.h>
#include <string.h>

#include <emscripten/emscripten.h>
#include <webgpu/webgpu.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"
#include "sokol_glue.h"

#include "graphics/gfx_internal.h"
#include "graphics/shader_bloom.h"
#include "graphics/shader_program_count.h"
#include "graphics/shader_scene.h"

/* The scene renders into a multisampled HDR target of at most the level's
   scene_pixels, then the tone map scales it to the swapchain. A phone with a
   3x display would otherwise shade nine times the pixels it can show detail
   in. */
#define GFX_MAX_SCENE_PIXELS (2560 * 1440)
#define GFX_RESIZE_SETTLE_FRAMES 12
#define GFX_Z_NEAR_M         0.05f
#define GFX_Z_FAR_M          300.0f
#define GFX_WIND_EASE_S      1.0f /* wind strength 0 <-> 1 */
/* The photosphere's colour after exposure is clamped here; alpha carries the rest
   to the glare (shaders/scene.glsl sky_fs, shaders/bloom.glsl). */
#define GFX_SUN_CLAMP        4096.0f
/* The glare: a chain of GFX_GLARE_LEVELS levels at 1/2 ... 1/128 of the scene
   target, holding the light divided by GFX_GLARE_SCALE (half-float range).
   Each level carries the same share of the energy, which approximates a
   glare falling off as 1 / angle^2; GFX_GLARE_FRACTION of the light goes there. */
#define GFX_GLARE_LEVELS     7
#define GFX_GLARE_SCALE      4096.0f
#define GFX_GLARE_FRACTION   0.035f
const gfx_quality_settings_t GFX_QUALITY[GFX_QUALITY_COUNT] = {
    [GFX_QUALITY_FULL]  = { .scene_pixels = (f32)GFX_MAX_SCENE_PIXELS, .ground_side = 4096, .garden_still = false,
                            .min_k = SHADOW_MIN_K, .max_k = SHADOW_MAX_K },
    [GFX_QUALITY_PHONE] = { .scene_pixels = 1.0e6f, .ground_side = 2048, .garden_still = true,
                            .min_k = 1, .max_k = SHADOW_PHONE_MAX_K },
};
STATIC_ASSERT(SHADOW_PHONE_MAX_K <= SHADOW_MAX_K, "shadow.c's sample array holds any level's most");

static struct {
    sg_pipeline sources_pip, sky_pip, tonemap_pip;
    sg_shader   sources_shd, sky_shd, tonemap_shd;
#ifdef CRESCENTS_DEBUG
    sg_pipeline debug_pip, probe_pip;
    sg_shader   debug_shd, probe_shd;
#endif
    sg_pipeline prefilter_pip, down_pip, up_pip;
    sg_shader   prefilter_shd, down_shd, up_shd;
    sg_sampler  linear_smp;

    sg_image scene_msaa, scene_resolve, scene_depth;
    sg_view  scene_msaa_view, scene_resolve_view, scene_depth_view, scene_tex_view;
    /* The scene's sky mask (1 sky, 0 geometry), so the tone map's corona
       gain falls on the sky only (shaders/scene.glsl tonemap_fs). */
    sg_image sky_msaa, sky_resolve;
    sg_view  sky_msaa_view, sky_resolve_view, sky_tex_view;
    struct {
        sg_image image;
        sg_view  att, tex;
    } glare[GFX_GLARE_LEVELS]; /* created and destroyed with the scene target */
    f32      max_pixels; /* the scene target's cap, the level's */
    i32      scene_w, scene_h;
    i32      wanted_w, wanted_h, wanted_frames; /* resize debounce */

    sources_vs_params_t sources; /* persistent: the catalogue exceeds the web stack budget */
    double source_sidereal, source_latitude;
    bool   source_directions_valid;

    f32 wind_ramp; /* 0..1, eased into the strength */
    f32 wind_time; /* seconds; advances only while the strength is above 0 */
    /* sokol's hdr flag (platform.c) makes the swapchain an rgba16float
       canvas tagged display-p3 with extended range. */
    bool float_canvas;
    bool initialized;
} g;

/* ---- shared helpers ------------------------------------------------------ */

EM_JS(int, transient_available, (void), {
    return typeof GPUTextureUsage !== 'undefined' && typeof GPUTextureUsage['TRANSIENT_ATTACHMENT'] === 'number';
})

sg_image gfx_transient_image(sg_image_desc desc) {
    if (!transient_available())
        return sg_make_image(&desc);
    WGPUTextureFormat format;
    switch (desc.pixel_format) {
    case SG_PIXELFORMAT_RGBA16F: format = WGPUTextureFormat_RGBA16Float; break;
    case SG_PIXELFORMAT_R8:      format = WGPUTextureFormat_R8Unorm; break;
    case SG_PIXELFORMAT_DEPTH:   format = WGPUTextureFormat_Depth32Float; break;
    case SG_PIXELFORMAT_DEPTH16: format = WGPUTextureFormat_Depth16Unorm; break;
    default: return sg_make_image(&desc);
    }
    /* Sokol takes a reference to the supplied texture. Its default usage
       also allows sampling and upload, which a transient texture cannot do. */
    WGPUTexture texture = wgpuDeviceCreateTexture((WGPUDevice)sg_wgpu_device(), &(WGPUTextureDescriptor){
        .label = { desc.label, WGPU_STRLEN },
        .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TransientAttachment,
        .dimension = WGPUTextureDimension_2D,
        .size = { (u32)desc.width, (u32)desc.height, 1 },
        .format = format,
        .mipLevelCount = 1,
        .sampleCount = (u32)desc.sample_count,
    });
    desc.wgpu_texture = texture;
    sg_image image = sg_make_image(&desc);
    wgpuTextureRelease(texture);
    return image;
}

sg_buffer gfx_buffer(const void *ptr, size_t size, bool index, const char *label) {
    return sg_make_buffer(&(sg_buffer_desc){
        .usage = { .vertex_buffer = !index, .index_buffer = index },
        .data  = { .ptr = ptr, .size = size },
        .label = label,
    });
}

void gfx_welded(arena_t *scratch, const tree_element_vertex_t *list, u32 count, const char *label, sg_buffer *vbo,
                sg_buffer *ibo) {
    size_t mark = scratch->used;
    tree_element_vertex_t *unique = ARENA_NEW_N(scratch, tree_element_vertex_t, count);
    u16 *indices = ARENA_NEW_N(scratch, u16, count);
    u32  n = 0;
    for (u32 i = 0; i < count; i++) {
        u32 k = 0;
        while (k < n && memcmp(&unique[k], &list[i], sizeof list[i]) != 0)
            k++;
        if (k == n)
            unique[n++] = list[i];
        indices[i] = (u16)k;
    }
    *vbo = gfx_buffer(unique, n * sizeof *unique, false, label);
    *ibo = gfx_buffer(indices, count * sizeof *indices, true, label);
    scratch->used = mark;
}

bool gfx_box_outside(const fmat4 *m, const f32 lo[3], const f32 hi[3], f32 *near_w) {
    u32 out[5] = { 0 };
    f32 nearest = 1.0e30f;
    for (u32 c = 0; c < 8; c++) {
        f32 p[3] = { c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2] }, q[4];
        for (int r = 0; r < 4; r++)
            q[r] = m->m[r] * p[0] + m->m[4 + r] * p[1] + m->m[8 + r] * p[2] + m->m[12 + r];
        out[0] += q[0] < -q[3];
        out[1] += q[0] > q[3];
        out[2] += q[1] < -q[3];
        out[3] += q[1] > q[3];
        out[4] += q[3] <= 0.0f;
        nearest = fminf(nearest, q[3]);
    }
    if (near_w)
        *near_w = nearest;
    for (int k = 0; k < 5; k++)
        if (out[k] == 8)
            return true;
    return false;
}

int gfx_level(const tree_level_t *levels, int count, f32 px, f32 distance_m) {
    for (int l = count - 1; l > 0; l--)
        if (px * tree_level_error(&levels[l], distance_m) < GFX_LEVEL_PX)
            return l;
    return 0;
}

/* ---- render targets ------------------------------------------------------ */

static void destroy_scene_target(void) {
    if (g.scene_w == 0)
        return;
    for (int i = 0; i < GFX_GLARE_LEVELS; i++) {
        sg_destroy_view(g.glare[i].tex);
        sg_destroy_view(g.glare[i].att);
        sg_destroy_image(g.glare[i].image);
    }
    sg_destroy_view(g.sky_tex_view);
    sg_destroy_view(g.sky_resolve_view);
    sg_destroy_view(g.sky_msaa_view);
    sg_destroy_image(g.sky_resolve);
    sg_destroy_image(g.sky_msaa);
    sg_destroy_view(g.scene_tex_view);
    sg_destroy_view(g.scene_depth_view);
    sg_destroy_view(g.scene_resolve_view);
    sg_destroy_view(g.scene_msaa_view);
    sg_destroy_image(g.scene_depth);
    sg_destroy_image(g.scene_resolve);
    sg_destroy_image(g.scene_msaa);
    g.scene_w = g.scene_h = 0;
}

static void ensure_scene_target(i32 fb_w, i32 fb_h) {
    f32 scale = sqrtf(g.max_pixels / ((f32)fb_w * (f32)fb_h));
    if (scale > 1.0f)
        scale = 1.0f;
    i32 w = (i32)((f32)fb_w * scale + 0.5f);
    i32 h = (i32)((f32)fb_h * scale + 0.5f);
    if (w < 1)
        w = 1;
    if (h < 1)
        h = 1;
    if (w == g.scene_w && h == g.scene_h)
        return;
    /* A window drag or a phone toolbar sliding away resizes every frame.
       Keep drawing into the old target (the tone map stretches it) and
       rebuild only once the size has held still. */
    if (w != g.wanted_w || h != g.wanted_h) {
        g.wanted_w      = w;
        g.wanted_h      = h;
        g.wanted_frames = 0;
    }
    if (g.scene_w != 0 && ++g.wanted_frames < GFX_RESIZE_SETTLE_FRAMES)
        return;
    destroy_scene_target();

    g.scene_msaa = gfx_transient_image((sg_image_desc){
        .usage        = { .color_attachment = true },
        .width        = w,
        .height       = h,
        .pixel_format = SG_PIXELFORMAT_RGBA16F,
        .sample_count = GFX_SCENE_SAMPLES,
        .label        = "scene-msaa",
    });
    g.scene_resolve = sg_make_image(&(sg_image_desc){
        .usage        = { .resolve_attachment = true },
        .width        = w,
        .height       = h,
        .pixel_format = SG_PIXELFORMAT_RGBA16F,
        .sample_count = 1,
        .label        = "scene-resolve",
    });
    g.scene_depth = gfx_transient_image((sg_image_desc){
        .usage        = { .depth_stencil_attachment = true },
        .width        = w,
        .height       = h,
        .pixel_format = SG_PIXELFORMAT_DEPTH,
        .sample_count = GFX_SCENE_SAMPLES,
        .label        = "scene-depth",
    });
    g.scene_msaa_view    = sg_make_view(&(sg_view_desc){ .color_attachment.image = g.scene_msaa });
    g.scene_resolve_view = sg_make_view(&(sg_view_desc){ .resolve_attachment.image = g.scene_resolve });
    g.scene_depth_view =
        sg_make_view(&(sg_view_desc){ .depth_stencil_attachment.image = g.scene_depth });
    g.scene_tex_view = sg_make_view(&(sg_view_desc){ .texture.image = g.scene_resolve });
    g.sky_msaa = gfx_transient_image((sg_image_desc){
        .usage        = { .color_attachment = true },
        .width        = w,
        .height       = h,
        .pixel_format = SG_PIXELFORMAT_R8,
        .sample_count = GFX_SCENE_SAMPLES,
        .label        = "sky-mask-msaa",
    });
    g.sky_resolve = sg_make_image(&(sg_image_desc){
        .usage        = { .resolve_attachment = true },
        .width        = w,
        .height       = h,
        .pixel_format = SG_PIXELFORMAT_R8,
        .sample_count = 1,
        .label        = "sky-mask",
    });
    g.sky_msaa_view    = sg_make_view(&(sg_view_desc){ .color_attachment.image = g.sky_msaa });
    g.sky_resolve_view = sg_make_view(&(sg_view_desc){ .resolve_attachment.image = g.sky_resolve });
    g.sky_tex_view     = sg_make_view(&(sg_view_desc){ .texture.image = g.sky_resolve });
    for (int i = 0; i < GFX_GLARE_LEVELS; i++) {
        g.glare[i].image = sg_make_image(&(sg_image_desc){
            .usage        = { .color_attachment = true },
            .width        = w >> (i + 1) > 0 ? w >> (i + 1) : 1,
            .height       = h >> (i + 1) > 0 ? h >> (i + 1) : 1,
            .pixel_format = SG_PIXELFORMAT_RGBA16F,
            .sample_count = 1,
            .label        = "glare",
        });
        g.glare[i].att = sg_make_view(&(sg_view_desc){ .color_attachment.image = g.glare[i].image });
        g.glare[i].tex = sg_make_view(&(sg_view_desc){ .texture.image = g.glare[i].image });
    }
    g.scene_w        = w;
    g.scene_h        = h;
    log_event("scene_target", "width=%d height=%d samples=%d", w, h, GFX_SCENE_SAMPLES);
}

/* ---- lifecycle ----------------------------------------------------------- */

void gfx_scene_target(i32 out[2]) {
    out[0] = g.scene_w;
    out[1] = g.scene_h;
}

i32 gfx_shader_pool_size(void) {
    return GFX_SHADER_PROGRAM_COUNT;
}

static void init_scene(gfx_quality_t quality) {
    ASSERT(!g.initialized && quality < GFX_QUALITY_COUNT);
    g.max_pixels = GFX_QUALITY[quality].scene_pixels;
    ASSERT(sg_isvalid());
    ASSERT(sg_query_backend() == SG_BACKEND_WGPU);
    log_event("backend_selected", "name=wgpu");

    g.linear_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_LINEAR,
        .mag_filter = SG_FILTER_LINEAR,
        .wrap_u     = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v     = SG_WRAP_CLAMP_TO_EDGE,
    });

    g.sky_shd = sg_make_shader(sky_shader_desc(SG_BACKEND_WGPU));
    g.sky_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader       = g.sky_shd,
        .depth        = { .pixel_format = SG_PIXELFORMAT_DEPTH, .compare = SG_COMPAREFUNC_LESS_EQUAL },
        .color_count  = 2,
        .colors       = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
                          [1] = { .pixel_format = SG_PIXELFORMAT_R8 } },
        .sample_count = GFX_SCENE_SAMPLES,
        .label        = "sky",
    });

    _Static_assert(sizeof g.sources.directions / sizeof g.sources.directions[0] == SKY_SOURCE_COUNT,
                   "source uniform table must hold the catalogue");
    for (u32 i = 0; i < SKY_SOURCE_COUNT; i++) {
        g.sources.directions[i][3] = sky_source_illuminance(sky_catalogue[i].magnitude) / 1000.0f;
        for (int c = 0; c < 3; c++)
            g.sources.colours[i][c] = sky_catalogue[i].rgb[c];
    }
    g.sources_shd = sg_make_shader(sources_shader_desc(SG_BACKEND_WGPU));
    g.sources_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader         = g.sources_shd,
        .primitive_type = SG_PRIMITIVETYPE_TRIANGLE_STRIP,
        .depth          = { .pixel_format = SG_PIXELFORMAT_DEPTH, .compare = SG_COMPAREFUNC_LESS_EQUAL },
        .color_count    = 2,
        .colors = { [0] = { .pixel_format = SG_PIXELFORMAT_RGBA16F,
                            .write_mask   = SG_COLORMASK_RGB,
                            .blend        = { .enabled        = true,
                                              .src_factor_rgb = SG_BLENDFACTOR_ONE,
                                              .dst_factor_rgb = SG_BLENDFACTOR_ONE } },
                    [1] = { .pixel_format = SG_PIXELFORMAT_R8, .write_mask = SG_COLORMASK_NONE } },
        .sample_count = GFX_SCENE_SAMPLES,
        .label        = "sky-sources",
    });
}

static void init_glare(void) {
    sg_pipeline_desc glare = {
        .depth        = { .pixel_format = SG_PIXELFORMAT_NONE },
        .colors[0]    = { .pixel_format = SG_PIXELFORMAT_RGBA16F },
        .sample_count = 1,
    };
    g.prefilter_shd = sg_make_shader(bloom_prefilter_shader_desc(SG_BACKEND_WGPU));
    glare.shader    = g.prefilter_shd;
    glare.label     = "glare-prefilter";
    g.prefilter_pip = sg_make_pipeline(&glare);
    g.down_shd      = sg_make_shader(bloom_down_shader_desc(SG_BACKEND_WGPU));
    glare.shader    = g.down_shd;
    glare.label     = "glare-down";
    g.down_pip      = sg_make_pipeline(&glare);
    g.up_shd        = sg_make_shader(bloom_up_shader_desc(SG_BACKEND_WGPU));
    glare.shader    = g.up_shd;
    glare.label     = "glare-up";
    glare.colors[0].blend = (sg_blend_state){ .enabled          = true,
                                              .src_factor_rgb   = SG_BLENDFACTOR_ONE,
                                              .dst_factor_rgb   = SG_BLENDFACTOR_ONE,
                                              .src_factor_alpha = SG_BLENDFACTOR_ONE,
                                              .dst_factor_alpha = SG_BLENDFACTOR_ONE };
    g.up_pip = sg_make_pipeline(&glare);

}

static void init_display(void) {
    /* Swapchain formats and sample count come from sg_setup's environment. */
    g.tonemap_shd = sg_make_shader(tonemap_shader_desc(SG_BACKEND_WGPU));
    g.tonemap_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = g.tonemap_shd,
        .depth  = { .pixel_format = SG_PIXELFORMAT_NONE },
        .label  = "tonemap",
    });
#ifdef CRESCENTS_DEBUG
    g.debug_shd = sg_make_shader(debug_shader_desc(SG_BACKEND_WGPU));
    g.debug_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = g.debug_shd,
        .depth  = { .pixel_format = SG_PIXELFORMAT_NONE },
        .label  = "shadow-debug",
    });
    g.probe_shd = sg_make_shader(probe_shader_desc(SG_BACKEND_WGPU));
    g.probe_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = g.probe_shd,
        .depth  = { .pixel_format = SG_PIXELFORMAT_NONE },
        .label  = "sky-probe",
    });
#endif

    g.float_canvas = sg_query_desc().environment.defaults.color_format == SG_PIXELFORMAT_RGBA16F;
}

enum {
    INIT_SCENE, INIT_GLARE, INIT_DISPLAY, INIT_BRANCHES,
    INIT_BLOOM, INIT_STALKS = INIT_BLOOM + TREE_BLOOM_STEPS,
    INIT_CROWN_LIGHT, INIT_MATERIALS, INIT_TREE_UPLOAD, INIT_TREE_PIPELINES,
    INIT_GROUND, INIT_LAWN, INIT_BEDS, INIT_GARDEN_UPLOAD, INIT_GARDEN_PIPELINES,
    INIT_SHADOWS, INIT_SKY, INIT_COUNT,
};

u32 gfx_init_step_count(void) {
    return INIT_COUNT;
}

const char *gfx_init_step(arena_t *perm, gfx_quality_t quality, u32 step) {
    static tree_growth_t growth;
    static gfx_garden_build_t garden;
    STATIC_ASSERT(TREE_BLOOM_STEPS == 4, "one case per blossom batch");
    switch (step) {
    case INIT_SCENE:
        init_scene(quality);
        return "scene-pipelines";
    case INIT_GLARE:
        init_glare();
        return "glare-pipelines";
    case INIT_DISPLAY:
        init_display();
        return "display-pipelines";
    case INIT_BRANCHES: {
        tree_t *tree = ARENA_NEW(perm, tree_t);
        tree_grow_begin(&growth, tree, perm);
        return "tree-branches";
    }
    case INIT_BLOOM:
    case INIT_BLOOM + 1:
    case INIT_BLOOM + 2:
    case INIT_BLOOM + 3:
        tree_grow_bloom(&growth);
        return "tree-blossoms";
    case INIT_STALKS:
        tree_grow_finish(&growth, perm);
        return "tree-stalks";
    case INIT_CROWN_LIGHT:
        tree_light(growth.tree, perm);
        return "tree-light";
    case INIT_MATERIALS:
        gfx_textures_init();
        sun_map_init(quality == GFX_QUALITY_PHONE);
        return "material-placeholders-and-sun-maps";
    case INIT_TREE_UPLOAD:
        gfx_tree_upload(perm, growth.tree);
        return "tree-meshes";
    case INIT_TREE_PIPELINES:
        gfx_tree_pipelines();
        return "tree-pipelines";
    case INIT_GROUND:
        garden = gfx_garden_begin(perm, growth.tree);
        return "garden-ground-and-props";
    case INIT_LAWN:
        garden_lawn_build(garden.garden, perm);
        return "garden-lawn";
    case INIT_BEDS:
        garden_beds_build(garden.garden, growth.tree, perm);
        return "garden-beds";
    case INIT_GARDEN_UPLOAD:
        gfx_garden_upload(perm, growth.tree, garden);
        return "garden-meshes-and-animals";
    case INIT_GARDEN_PIPELINES:
        gfx_garden_pipelines();
        return "garden-pipelines";
    case INIT_SHADOWS: {
        const gfx_quality_settings_t *q = &GFX_QUALITY[quality];
        shadow_init(q->ground_side, q->garden_still);
        return "shadow-pipelines";
    }
    case INIT_SKY:
        sky_init(g.linear_smp);
        g.initialized = true;
        return "sky-tables";
    default:
        ASSERT(false);
        return NULL;
    }
}

void gfx_shutdown(void) {
    if (!g.initialized)
        return;
    sky_shutdown();
    sun_map_shutdown();
    shadow_shutdown();
    gfx_garden_shutdown();
    gfx_tree_shutdown();
    gfx_textures_shutdown();
    destroy_scene_target();
    sg_destroy_pipeline(g.up_pip);
    sg_destroy_pipeline(g.down_pip);
    sg_destroy_pipeline(g.prefilter_pip);
    sg_destroy_shader(g.up_shd);
    sg_destroy_shader(g.down_shd);
    sg_destroy_shader(g.prefilter_shd);
#ifdef CRESCENTS_DEBUG
    sg_destroy_pipeline(g.probe_pip);
    sg_destroy_pipeline(g.debug_pip);
    sg_destroy_shader(g.probe_shd);
    sg_destroy_shader(g.debug_shd);
#endif
    sg_destroy_pipeline(g.tonemap_pip);
    sg_destroy_pipeline(g.sky_pip);
    sg_destroy_pipeline(g.sources_pip);
    sg_destroy_shader(g.tonemap_shd);
    sg_destroy_shader(g.sky_shd);
    sg_destroy_shader(g.sources_shd);
    sg_destroy_sampler(g.linear_smp);
    g.initialized = false;
}

/* ---- frame --------------------------------------------------------------- */

/* The glare chain: prefilter and downsample into every level, then add each
   level, upsampled, into the next larger one. */
static void draw_glare(const sky_sun_t *sun) {
    bloom_prefilter_params_t params = {
        .photosphere = { sun->centre_luminance[0], sun->centre_luminance[1], sun->centre_luminance[2],
                         GFX_SUN_CLAMP },
        .scale       = { 1.0f / GFX_GLARE_SCALE, 0.0f, 0.0f, 0.0f },
    };
    for (int i = 0; i < GFX_GLARE_LEVELS; i++) {
        sg_begin_pass(&(sg_pass){
            .action      = { .colors[0] = { .load_action  = SG_LOADACTION_DONTCARE,
                                            .store_action = SG_STOREACTION_STORE } },
            .attachments = { .colors[0] = g.glare[i].att },
            .label       = "glare-down",
        });
        if (i == 0) {
            sg_apply_pipeline(g.prefilter_pip);
            sg_apply_bindings(&(sg_bindings){ .views    = { [VIEW_src_tex]   = g.scene_tex_view,
                                                            [VIEW_frame_tex] = sky_frame_texture_view() },
                                              .samplers = { [SMP_src_smp] = g.linear_smp,
                                                            [SMP_frame_smp] = g.linear_smp } });
            sg_apply_uniforms(UB_bloom_prefilter_params, &SG_RANGE(params));
        } else {
            sg_apply_pipeline(g.down_pip);
            sg_apply_bindings(&(sg_bindings){ .views[VIEW_src_tex]   = g.glare[i - 1].tex,
                                              .samplers[SMP_src_smp] = g.linear_smp });
        }
        sg_draw(0, 3, 1);
        sg_end_pass();
    }
    for (int i = GFX_GLARE_LEVELS - 2; i >= 0; i--) {
        sg_begin_pass(&(sg_pass){
            .action      = { .colors[0] = { .load_action  = SG_LOADACTION_LOAD,
                                            .store_action = SG_STOREACTION_STORE } },
            .attachments = { .colors[0] = g.glare[i].att },
            .label       = "glare-up",
        });
        sg_apply_pipeline(g.up_pip);
        sg_apply_bindings(&(sg_bindings){ .views[VIEW_src_tex]   = g.glare[i + 1].tex,
                                          .samplers[SMP_src_smp] = g.linear_smp });
        sg_draw(0, 3, 1);
        sg_end_pass();
    }
}

void gfx_draw(const gfx_frame_t *frame) {
    ASSERT(g.initialized);
    ASSERT(frame != NULL);
    if (frame->fb_width <= 0 || frame->fb_height <= 0)
        return;
    ensure_scene_target(frame->fb_width, frame->fb_height);

    /* The window's aspect stays authoritative while the target resizes. */
    const camera_projection_t camera = camera_projection(frame->yaw, frame->pitch, frame->fov_y_rad,
        (f64)frame->fb_width / frame->fb_height, GFX_Z_NEAR_M, GFX_Z_FAR_M);

    f32 ease     = frame->dt_s / GFX_WIND_EASE_S;
    g.wind_ramp  =f32_clamp(g.wind_ramp + (frame->wind ? ease : -ease), 0.0f, 1.0f);
    f32 strength = g.wind_ramp * g.wind_ramp * (3.0f - 2.0f * g.wind_ramp);
    if (strength > 0.0f)
        g.wind_time += frame->dt_s;
    f32 wind[4] = { g.wind_time, strength, 0.0f, 0.0f };

    gfx_tree_pose_update(wind);
#ifdef CRESCENTS_DEBUG
    gfx_garden_set_card(frame->card);
#endif
    sky_update(frame);

    sky_sun_t sun     = sky_sun();
    fvec3     sun_dir = sun.dir;
    bool tree_in_view = wind[1] == 0.0f || gfx_tree_in_view(&camera.relative_proj, frame->eye);
    sun_map_update(frame, wind, tree_in_view);
    shadow_update(frame, wind);
    /* One scene-target pixel at the screen centre, in disc units. */
    f32 px = 2.0f * tanf(0.5f * frame->fov_y_rad) / (f32)g.scene_h / ECLIPSE_SUN_TAN_RADIUS;
    const f32 limb_u[3] = ECLIPSE_LIMB_U_RGB, limb_v[3] = ECLIPSE_LIMB_V_RGB;

    sg_begin_pass(&(sg_pass){
        .action = {
            .colors[0] = { .load_action = SG_LOADACTION_CLEAR, .store_action = SG_STOREACTION_DONTCARE },
            .colors[1] = { .load_action = SG_LOADACTION_CLEAR, .store_action = SG_STOREACTION_DONTCARE },
            .depth     = { .load_action  = SG_LOADACTION_CLEAR,
                           .clear_value  = 1.0f,
                           .store_action = SG_STOREACTION_DONTCARE },
        },
        .attachments = { .colors        = { g.scene_msaa_view, g.sky_msaa_view },
                         .resolves      = { g.scene_resolve_view, g.sky_resolve_view },
                         .depth_stencil = g.scene_depth_view },
        .label = "scene",
    });

    const gfx_view_t scene = { .view_proj  = camera.relative_proj,
                               .eye        = frame->eye,
                               .sun        = sun_dir,
                               .wind       = { wind[0], wind[1], wind[2], wind[3] },
                               .pixel_rad  = 2.0f * tanf(0.5f * frame->fov_y_rad) / (f32)g.scene_h,
                               .frame_tex  = sky_frame_texture_view(),
                               .linear_smp = g.linear_smp };
    /* Depth first, the costly full-screen shaders last: the opaque wood and
       parts of the garden, then the cut-out elements and plants, then the ground's top,
       then the sky and its sources at the far plane (depth LESS_EQUAL), so
       each costly fragment shader runs only where nothing nearer is. */
    gfx_tree_draw(&scene, sun_map_tree(), false);
    gfx_garden_draw(&scene, GFX_GARDEN_SOLIDS);
    gfx_tree_draw(&scene, sun_map_tree(), true);
    gfx_garden_draw(&scene, GFX_GARDEN_PLANTS);
    gfx_garden_draw(&scene, GFX_GARDEN_GROUND);
    /* The sky needs only the spatial columns of the inverse perspective
       transform, with its origin at the eye and at unit forward depth. */
    const f32 ray_x[4] = { camera.ray_x.x, camera.ray_x.y, camera.ray_x.z, 0.0f };
    const f32 ray_y[4] = { camera.ray_y.x, camera.ray_y.y, camera.ray_y.z, 0.0f };
    const f32 ray_forward[4] = { camera.ray_forward.x, camera.ray_forward.y, camera.ray_forward.z, 0.0f };
    sky_fs_params_t sky = {
        .corona_coeff   = SKY_CORONA_COEFFICIENTS,
        .sun           = { sun_dir.x, sun_dir.y, sun_dir.z, ECLIPSE_SUN_TAN_RADIUS },
        .sun_right     = { sun.right.x, sun.right.y, sun.right.z, px },
        .sun_up        = { sun.up.x, sun.up.y, sun.up.z, GFX_SUN_CLAMP },
        .moon          = { frame->eclipse.moon_x, frame->eclipse.moon_y, frame->eclipse.moon_ratio, 0.0f },
        .limb_u        = { limb_u[0], limb_u[1], limb_u[2], 0.0f },
        .limb_v        = { limb_v[0], limb_v[1], limb_v[2], 0.0f },
        .photosphere   = { sun.centre_luminance[0], sun.centre_luminance[1], sun.centre_luminance[2], 0.0f },
    };
    sg_apply_pipeline(g.sky_pip);
    sg_apply_bindings(&(sg_bindings){ .views    = { [VIEW_sky_view_tex] = sky_view_texture_view(),
                                                    [VIEW_frame_tex]    = sky_frame_texture_view() },
                                      .samplers = { [SMP_sky_view_smp] = sky_view_sampler() } });
    memcpy(sky.ray_x, ray_x, sizeof ray_x);
    memcpy(sky.ray_y, ray_y, sizeof ray_y);
    memcpy(sky.ray_forward, ray_forward, sizeof ray_forward);
    sg_apply_uniforms(UB_sky_fs_params, &SG_RANGE(sky));
    sg_draw(0, 3, 1);

    g.sources.view_proj = camera.relative_proj;
    const f32 sigma = GFX_SOURCE_SIGMA_PX * px * ECLIPSE_SUN_TAN_RADIUS;
    g.sources.source_shape[0] = sigma;
    if (!g.source_directions_valid || g.source_sidereal != frame->eclipse.local_sidereal ||
        g.source_latitude != frame->eclipse.latitude) {
        for (u32 i = 0; i < SKY_SOURCE_COUNT; i++) {
            fvec3 d = eclipse_equatorial_direction(&frame->eclipse, sky_catalogue[i].ra_deg,
                                                   sky_catalogue[i].dec_deg);
            g.sources.directions[i][0] = d.x;
            g.sources.directions[i][1] = d.y;
            g.sources.directions[i][2] = d.z;
        }
        g.source_sidereal = frame->eclipse.local_sidereal;
        g.source_latitude = frame->eclipse.latitude;
        g.source_directions_valid = true;
    }
    sources_fs_params_t sources_fs = { .atmosphere = { SKY_GROUND_RADIUS_KM, SKY_TOP_RADIUS_KM,
                                                       SKY_OBSERVER_ALTITUDE_KM,
                                                       sigma } };
    sg_apply_pipeline(g.sources_pip);
    sg_apply_bindings(&(sg_bindings){
        .views    = { [VIEW_source_transmittance_tex] = sky_transmittance_texture_view(),
                      [VIEW_source_frame_tex]         = sky_frame_texture_view() },
        .samplers = { [SMP_source_smp] = g.linear_smp } });
    sg_apply_uniforms(UB_sources_vs_params, &SG_RANGE(g.sources));
    sg_apply_uniforms(UB_sources_fs_params, &SG_RANGE(sources_fs));
    sg_draw(0, 4, SKY_SOURCE_COUNT);
    gfx_life_draw(&scene, frame->life);
    sg_end_pass();
    draw_glare(&sun);

    sg_begin_pass(&(sg_pass){
        .action    = { .colors[0] = { .load_action = SG_LOADACTION_DONTCARE } },
        .swapchain = sglue_swapchain(),
        .label     = "display",
    });
#ifdef CRESCENTS_DEBUG
    if (frame->debug_side > 0.0f) {
        const gfx_receiver_t *r = shadow_receiver(frame->debug_receiver < GFX_RECEIVER_COUNT ? frame->debug_receiver : 0);
        debug_fs_params_t debug = {
            .view   = { (f32)frame->fb_width, (f32)frame->fb_height, 0.0f, shadow_history_scale() },
            .square = { frame->debug_cx, frame->debug_cz, frame->debug_side, 0.0f },
            .map_u  = { r->u[0], r->u[1], r->u[2], r->u[3] },
            .map_v  = { r->v[0], r->v[1], r->v[2], r->v[3] },
        };
        sg_apply_pipeline(g.debug_pip);
        sg_apply_bindings(&(sg_bindings){ .views[VIEW_shadow_tex]   = r->history,
                                          .samplers[SMP_shadow_smp] = g.linear_smp });
        sg_apply_uniforms(UB_debug_fs_params, &SG_RANGE(debug));
    } else if (frame->sky_probe != 0) {
        probe_fs_params_t probe = {
            .view = { (f32)frame->fb_width, (f32)frame->fb_height, (f32)frame->sky_probe, 0.0f },
            .sun  = { sun_dir.x, sun_dir.y, sun_dir.z, 0.0f },
        };
        sg_apply_pipeline(g.probe_pip);
        sg_apply_bindings(&(sg_bindings){ .views    = { [VIEW_sky_view_tex] = sky_view_texture_view(),
                                                        [VIEW_frame_tex]    = sky_frame_texture_view() },
                                          .samplers = { [SMP_sky_view_smp] = sky_view_sampler() } });
        sg_apply_uniforms(UB_probe_fs_params, &SG_RANGE(probe));
    } else
#endif
    {
        const f32 headroom = g.float_canvas ? frame->display_headroom : 1.0f;
        tonemap_vs_params_t tone_frame = {
            .photosphere = { sun.centre_luminance[0], sun.centre_luminance[1], sun.centre_luminance[2], headroom },
            .filter_mode = { frame->solar_filter },
        };
        tonemap_fs_params_t tonemap = {
            .corona_coeff   = SKY_CORONA_COEFFICIENTS,
            .sun           = { sun_dir.x, sun_dir.y, sun_dir.z, ECLIPSE_SUN_TAN_RADIUS },
            .sun_right     = { sun.right.x, sun.right.y, sun.right.z, 0.0f },
            .sun_up        = { sun.up.x, sun.up.y, sun.up.z, 0.0f },
            .moon          = { frame->eclipse.moon_x, frame->eclipse.moon_y, frame->eclipse.moon_ratio, 0.0f },
            .glare = { 1.0f - GFX_GLARE_FRACTION, GFX_GLARE_FRACTION / GFX_GLARE_LEVELS * GFX_GLARE_SCALE,
                       0.0f, 0.0f },
            .display = { g.float_canvas ? 1.0f : 0.0f, frame->solar_filter,
                         frame->display_p3 ? 1.0f : 0.0f, headroom > 1.0f ? 1.0f : 0.0f },
        };
        sg_apply_pipeline(g.tonemap_pip);
        sg_apply_bindings(&(sg_bindings){ .views    = { [VIEW_scene_tex] = g.scene_tex_view,
                                                        [VIEW_tone_frame_tex] = sky_frame_texture_view(),
                                                        [VIEW_glare_tex] = g.glare[0].tex,
                                                        [VIEW_sky_tex]   = g.sky_tex_view },
                                          .samplers = { [SMP_scene_smp] = g.linear_smp,
                                                        [SMP_tone_frame_smp] = g.linear_smp } });
        memcpy(tonemap.ray_x, ray_x, sizeof ray_x);
        memcpy(tonemap.ray_y, ray_y, sizeof ray_y);
        memcpy(tonemap.ray_forward, ray_forward, sizeof ray_forward);
        sg_apply_uniforms(UB_tonemap_vs_params, &SG_RANGE(tone_frame));
        sg_apply_uniforms(UB_tonemap_fs_params, &SG_RANGE(tonemap));
    }
    sg_draw(0, 3, 1);
    sg_end_pass();
    sg_commit();
}
