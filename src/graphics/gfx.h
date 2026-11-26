#ifndef ECLIPSE_GRAPHICS_GFX_H
#define ECLIPSE_GRAPHICS_GFX_H

#include "core/arena.h"
#include "core/math.h"
#include "core/types.h"
#include "world/eclipse.h"
#include "world/life.h"

/* sokol-free public surface; sokol stays in the .c files. */

typedef struct {
    fvec3           eye;
    f32             yaw, pitch;
    f32             fov_y_rad;    /* the page's zoom */
    f32             solar_filter; /* 0..1: fixed exposure and the filter's tint, as through eclipse
                                     glasses; between, the exposure blends linearly */
    eclipse_state_t eclipse;
    /* The eclipse runs on in time by itself (the page's play). A change it
       makes is no restart of the shadow's average, and with the wind still
       the shadow keeps the moving average instead of the static mean, which
       would smear across the moving sun. */
    bool            playing;
    f32             play_speed; /* simulated seconds per real second */
    /* The eclipse or the Path was set by hand since the last frame: the
       shadow's average restarts, playing or not. */
    bool            eclipse_set;
    bool            wind;     /* the wind eases in or out over about a second */
    u32             shadow_k; /* sun samples per frame for the computed shadow */
    f32             dt_s;
#ifdef CRESCENTS_DEBUG
    /* Debug view of a shadow receiver's lit fraction (0 the ground, 1 the
       bench seat): the square of this side (metres) centred on
       (debug_cx, debug_cz). Side 0 = off. */
    f32             debug_cx, debug_cz, debug_side;
    u32             debug_receiver;
    /* Sky probe (graphics/sky.h tables 4 and 5 as log codes, see
       shaders/scene.glsl): 0 off, 1 luminance, 2-4 R, G, B. The ground
       shadow debug view wins when both are on. */
    u32             sky_probe;
    bool            card; /* the pinhole card (world/test_scene.h) is in the garden */
    bool            sky_single_only; /* the sky without multiple scattering */
#endif
    /* The screen the page is on (used only on the float display-p3 canvas):
       its headroom, peak over paper white (>= 1; 1 on an SDR screen), and whether
       it shows Display P3. */
    f32             display_headroom;
    bool            display_p3;
    const life_pose_t *life; /* the garden's animals, LIFE_COUNT (world/life.h); NULL draws none */
    i32             fb_width, fb_height;
} gfx_frame_t;

/* The debug-only switches that the drawing code reads. Outside a
   CRESCENTS_DEBUG build they are always off. */
static inline bool gfx_frame_card(const gfx_frame_t *frame) {
#ifdef CRESCENTS_DEBUG
    return frame->card;
#else
    (void)frame;
    return false;
#endif
}

static inline bool gfx_frame_sky_single_only(const gfx_frame_t *frame) {
#ifdef CRESCENTS_DEBUG
    return frame->sky_single_only;
#else
    (void)frame;
    return false;
#endif
}

/* Textures the page delivers after start (see platforms/web/shell.html), each
   created once, when its file arrives; until then a 1x1 stand-in. Three maps
   per material, texture slot = material * GFX_MAP_COUNT + map. */
typedef enum {
    GFX_MATERIAL_BARK,   /* the tree's wood, shrub stems */
    GFX_MATERIAL_LAWN,   /* the floor under the grass, moss */
    GFX_MATERIAL_STONE,  /* the path's flags and setts */
    GFX_MATERIAL_GRAVEL,
    GFX_MATERIAL_ROCK,   /* the boulders */
    GFX_MATERIAL_SOIL,   /* the slab's cut sides */
    GFX_MATERIAL_WOOD,   /* the bench's slats */
    GFX_MATERIAL_COUNT
} gfx_material_t;
typedef enum {
    GFX_MAP_DIFFUSE, /* sRGB colour */
    GFX_MAP_NORMAL,  /* tangent-space normal, OpenGL convention */
    GFX_MAP_ARM,     /* r: ambient occlusion, g: roughness, b: metal */
    GFX_MAP_COUNT
} gfx_map_t;
#define GFX_TEXTURE_COUNT (GFX_MATERIAL_COUNT * GFX_MAP_COUNT)
/* Square power-of-two textures up to this side. */
#define GFX_TEXTURE_MAX_SIDE 2048
/* RGBA8 of the largest texture plus its mip chain (a third more). */
#define GFX_TEXTURE_STAGING_BYTES (GFX_TEXTURE_MAX_SIDE * GFX_TEXTURE_MAX_SIDE * 16u / 3u + 16u)
/* The material slots hold placeholders and can accept their files. */
bool gfx_textures_available(void);
/* `staging` holds texture `slot`, width x height RGBA8, and the room after it
   for the mip chain, which is built there. Invalid slots and sizes are
   logged and ignored. */
void gfx_texture_ready(i32 slot, u8 *staging, i32 width, i32 height);

/* The quality level, fixed at start (the page chooses it, see
   platforms/web/shell.html), and what each sets. */
typedef enum { GFX_QUALITY_FULL, GFX_QUALITY_PHONE, GFX_QUALITY_COUNT } gfx_quality_t;
typedef struct {
    f32  scene_pixels; /* the scene target's cap */
    i32  ground_side;  /* the ground receiver's shadow textures, texels a side */
    bool garden_still; /* allow a mask of the garden at rest during wind or playback (shadow.c) */
    u32  min_k, max_k; /* sun samples per frame, the governor's range */
} gfx_quality_settings_t;
extern const gfx_quality_settings_t GFX_QUALITY[GFX_QUALITY_COUNT];

/* Room for one shader per generated program. */
i32 gfx_shader_pool_size(void);

/* Every buffer is created here, once; `perm` backs the CPU-side build data. */
u32 gfx_init_step_count(void);
const char *gfx_init_step(arena_t *perm, gfx_quality_t quality, u32 step);
/* The scene target's width and height, for the debug page's readout. */
void gfx_scene_target(i32 out[2]);
void gfx_draw(const gfx_frame_t *frame);
void gfx_shutdown(void);
/* Where the garden's animals feed, nest and roost (world/life.h), found as
   gfx_init built the garden. */
const life_sites_t *gfx_life_sites(void);

#endif
