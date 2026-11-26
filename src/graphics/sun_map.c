#include "core/assert.h"
#include "core/log.h"
#include "world/garden.h"
#include "world/shadow_reach.h"
#include "world/tree.h"

#include <math.h>

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"

/* The sun shadow maps: orthographic depth maps along the direction to the
   sun's centre. The casters draw themselves into them (gfx_tree_cast_map,
   gfx_garden_cast_map).

   The tree sun shadow map: TREE_MAP_SIZE texels a side over 2 TREE_MAP_HALF_M metres
   round the crown's centre, depth over 2 TREE_MAP_DEPTH_M metres. At the phone
   quality level its depth has 16 bits, which halves its memory; a step is
   about 0.24 mm.
   The garden sun shadow map: PROP_MAP_SIZE texels a side over the box from the slab top
   to GARDEN_CAST_TOP_M above it (PROP_MAP_CARD_M with the card), fitted to it
   for each sun direction. */
#define TREE_MAP_SIZE      4096
#define TREE_MAP_HALF_M    4.8f
#define TREE_MAP_DEPTH_M   8.0f
#define TREE_MAP_CENTRE_Y  3.3f  /* above the trunk's base */
#define TREE_MAP_WIDE_M    0.10f /* radius of the wide visibility's disc */
#define PROP_MAP_SIZE      2048
#define PROP_MAP_CARD_M    2.05f /* with the card (world/test_scene.h: 2 m up) */
/* Diagonal of a 12 x 6 x 12 m box, covering the slab, the tree, and the
   farthest reaches of the geometry and the normal-offset bias. */
#define MAP_MAX_RAY_M      18.0

static struct {
    gfx_sun_map_t tree, props;
    sg_image      tree_image, prop_image;
    sg_view       tree_att, prop_att;
    sg_pixel_format tree_format;
    fvec3         tree_sun, prop_sun;
    f64           prop_limit; /* in the garden sun shadow map's own texels and basis */
    bool          drawn;
    bool          windy; /* drawn while the wind blew: draw once more when it settles */
    bool          card;  /* the garden sun shadow map includes the card */
    bool          initialized;
} sm;

static void make_map(gfx_sun_map_t *map, sg_image *image, sg_view *att, i32 size, sg_pixel_format format, const char *label) {
    *image = sg_make_image(&(sg_image_desc){
        .usage        = { .depth_stencil_attachment = true },
        .width        = size,
        .height       = size,
        .pixel_format = format,
        .sample_count = 1,
        .label        = label,
    });
    *att      = sg_make_view(&(sg_view_desc){ .depth_stencil_attachment.image = *image });
    map->view = sg_make_view(&(sg_view_desc){ .texture.image = *image });
}

sg_pipeline sun_map_pipeline(sg_shader shader, sg_vertex_layout_state layout, sg_index_type indices, const char *label, bool tree) {
    ASSERT(sm.initialized);
    return sg_make_pipeline(&(sg_pipeline_desc){
        .shader = shader,
        .layout = layout,
        .index_type = indices,
        .depth = { .pixel_format = tree ? sm.tree_format : SG_PIXELFORMAT_DEPTH,
                   .compare = SG_COMPAREFUNC_LESS_EQUAL, .write_enabled = true },
        .colors[0].pixel_format = SG_PIXELFORMAT_NONE,
        .sample_count = 1,
        .cull_mode = SG_CULLMODE_NONE,
        .label = label,
    });
}

void sun_map_init(bool phone) {
    ASSERT(!sm.initialized);
    sm.drawn = false;
    sm.tree_format = phone ? SG_PIXELFORMAT_DEPTH16 : SG_PIXELFORMAT_DEPTH;
    make_map(&sm.tree, &sm.tree_image, &sm.tree_att, TREE_MAP_SIZE, sm.tree_format, "sun-map-tree");
    make_map(&sm.props, &sm.prop_image, &sm.prop_att, PROP_MAP_SIZE, SG_PIXELFORMAT_DEPTH, "sun-map-props");
    sm.tree.smp = sm.props.smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_LINEAR,
        .mag_filter = SG_FILTER_LINEAR,
        .wrap_u     = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v     = SG_WRAP_CLAMP_TO_EDGE,
        .compare    = SG_COMPAREFUNC_LESS_EQUAL,
        .label      = "sun-map",
    });
    log_event("sun_map_init", "tree=%d props=%d", TREE_MAP_SIZE, PROP_MAP_SIZE);
    sm.initialized = true;
}

/* World to a map's clip space: x, y across the sun's direction (along a, b)
   over +-hx, +-hy round c, depth 0 nearest the sun to 1 over +-hd. */
static fmat4 map_matrix(fvec3 sun, fvec3 a, fvec3 b, fvec3 c, f32 hx, f32 hy, f32 hd) {
    f32   x = 1.0f / hx, y = 1.0f / hy, d = 0.5f / hd;
    fmat4 m = { { 0 } }; /* column-major */
    m.m[0] = a.x * x;    m.m[4] = a.y * x;    m.m[8]  = a.z * x;    m.m[12] = -fvec3_dot(a, c) * x;
    m.m[1] = b.x * y;    m.m[5] = b.y * y;    m.m[9]  = b.z * y;    m.m[13] = -fvec3_dot(b, c) * y;
    m.m[2] = -sun.x * d; m.m[6] = -sun.y * d; m.m[10] = -sun.z * d; m.m[14] = 0.5f + fvec3_dot(sun, c) * d;
    m.m[15] = 1.0f;
    return m;
}

/* sun_visibility's params: one texel (uv); a normal offset of two texels;
   a depth bias of one texel's worth of depth; the wide disc (uv). */
static void map_params(gfx_sun_map_t *map, i32 size, f32 texel_m, f32 hd, f32 wide_m, f32 half_m) {
    map->params[0] = 1.0f / (f32)size;
    map->params[1] = 2.0f * texel_m;
    map->params[2] = texel_m / (2.0f * hd);
    map->params[3] = wide_m / (2.0f * half_m);
    map->depth_m   = 2.0f * hd;
}

static void begin_map(sg_view attachment, const char *label) {
    sg_begin_pass(&(sg_pass){
        .action = { .depth = { .load_action  = SG_LOADACTION_CLEAR,
                               .clear_value  = 1.0f,
                               .store_action = SG_STOREACTION_STORE } },
        .attachments = { .depth_stencil = attachment },
        .label       = label,
    });
}

static void draw_props(fvec3 sun, fvec3 a, fvec3 b, bool card) {
    /* The garden caster box is symmetric about c: each half extent is the sum of
       its half sides along the axis. */
    f32   h = WORLD_SLAB_HALF_SIZE_M, t = 0.5f * (card ? PROP_MAP_CARD_M : GARDEN_CAST_TOP_M);
    fvec3 c = { 0.0f, t, 0.0f };
    f32   hx = h * (fabsf(a.x) + fabsf(a.z)) + t * fabsf(a.y);
    f32   hy = h * (fabsf(b.x) + fabsf(b.z)) + t * fabsf(b.y);
    f32   hd = 1.01f * (h * (fabsf(sun.x) + fabsf(sun.z)) + t * fabsf(sun.y));
    sm.props.view_proj = map_matrix(sun, a, b, c, hx, hy, hd);
    map_params(&sm.props, PROP_MAP_SIZE, 2.0f * fmaxf(hx, hy) / PROP_MAP_SIZE, hd, 0.0f, 1.0f);
    sm.prop_limit = GFX_SHADOW_DRIFT_TEXELS * (2.0 * fminf(hx, hy) / PROP_MAP_SIZE) / MAP_MAX_RAY_M;
    sm.prop_sun = sun;
    sm.card = card;

    /* Use the resting pose for plants in the garden sun shadow map. */
    begin_map(sm.prop_att, "sun-map-props");
    gfx_garden_cast_map(&sm.props.view_proj);
    sg_end_pass();
}

static void draw_tree(fvec3 sun, fvec3 a, fvec3 b, const f32 wind[4]) {
    sm.tree.view_proj = map_matrix(sun, a, b, (fvec3){ TREE_BASE_X, TREE_MAP_CENTRE_Y, TREE_BASE_Z },
                                   TREE_MAP_HALF_M, TREE_MAP_HALF_M, TREE_MAP_DEPTH_M);
    map_params(&sm.tree, TREE_MAP_SIZE, 2.0f * TREE_MAP_HALF_M / TREE_MAP_SIZE, TREE_MAP_DEPTH_M,
               TREE_MAP_WIDE_M, TREE_MAP_HALF_M);
    sm.tree_sun = sun;

    begin_map(sm.tree_att, "sun-map-tree");
    gfx_tree_cast_map(&sm.tree.view_proj, wind);
    sg_end_pass();
}

void sun_map_update(const gfx_frame_t *frame, const f32 wind[4], bool tree_in_view) {
    ASSERT(sm.initialized);
    fvec3 sun = frame->eclipse.sun_dir;
    const f32 *flux = frame->eclipse.direct_flux_rgb;
    bool direct = sun.y > 0.0f && (flux[0] > 0.0f || flux[1] > 0.0f || flux[2] > 0.0f);
    if (!direct)
        sm.tree.depth_m = 0.0f;
    if (sun.y <= 0.0f) {
        sm.drawn = false;
        return;
    }
    bool windy = wind[1] > 0.0f;
    if (windy && !tree_in_view)
        sm.tree.depth_m = 0.0f; /* redraw before the first visible use */
    bool polar = sun.y >= 0.99f; /* keep the basis switch exact */
    f64 tree_limit = GFX_SHADOW_DRIFT_TEXELS * (2.0 * TREE_MAP_HALF_M / TREE_MAP_SIZE) / MAP_MAX_RAY_M;
    bool tree = direct && tree_in_view && (sm.tree.depth_m == 0.0f || windy || sm.windy ||
                           polar != (sm.tree_sun.y >= 0.99f) ||
                           shadow_ray_moved(sm.tree_sun, sun, gfx_shadow_drift_limit(frame, tree_limit), false));
    bool props = !sm.drawn || gfx_frame_card(frame) != sm.card || polar != (sm.prop_sun.y >= 0.99f) ||
                 shadow_ray_moved(sm.prop_sun, sun, gfx_shadow_drift_limit(frame, sm.prop_limit), false);
    if (!tree && !props)
        return;
    fvec3 ref = polar ? (fvec3){ 1.0f, 0.0f, 0.0f } : (fvec3){ 0.0f, 1.0f, 0.0f };
    fvec3 a   = fvec3_normalize(fvec3_cross(ref, sun));
    fvec3 b   = fvec3_cross(sun, a);
    if (props)
        draw_props(sun, a, b, gfx_frame_card(frame));
    if (tree)
        draw_tree(sun, a, b, wind);
    sm.drawn = true;
    sm.windy = windy;
}

const gfx_sun_map_t *sun_map_tree(void) {
    ASSERT(sm.initialized);
    return &sm.tree;
}

const gfx_sun_map_t *sun_map_props(void) {
    ASSERT(sm.initialized);
    return &sm.props;
}

void sun_map_shutdown(void) {
    if (!sm.initialized)
        return;
    sg_destroy_sampler(sm.tree.smp);
    sg_destroy_view(sm.props.view);
    sg_destroy_view(sm.prop_att);
    sg_destroy_image(sm.prop_image);
    sg_destroy_view(sm.tree.view);
    sg_destroy_view(sm.tree_att);
    sg_destroy_image(sm.tree_image);
    sm.initialized = false;
}
