#include "core/assert.h"
#include "core/log.h"
#include "graphics/gfx.h"

#define SOKOL_WGPU
#include "sokol_gfx.h"

#include "graphics/gfx_internal.h"
#include "graphics/mips.h"

/* The scanned materials (gfx.h): one image per slot, a 1x1 stand-in of a
   plausible colour until the page delivers the file, then the file with its
   mip chain. One sampler for them all: linear, mipmapped, repeating. */

/* Stand-ins: diffuse (sRGB), a flat normal, and (ao 1, roughness, metal 0). */
static const u8 FALLBACK_DIFFUSE[GFX_MATERIAL_COUNT][3] = {
    { 90, 76, 66 },    /* bark */
    { 112, 120, 70 },  /* lawn */
    { 150, 144, 132 }, /* stone */
    { 170, 166, 155 }, /* gravel */
    { 110, 108, 92 },  /* rock */
    { 100, 70, 45 },   /* soil */
    { 150, 105, 66 },  /* wood */
};
static const u8 FALLBACK_ROUGHNESS[GFX_MATERIAL_COUNT] = { 204, 235, 215, 170, 205, 245, 140 };

static struct {
    sg_image   image[GFX_TEXTURE_COUNT];
    sg_view    view[GFX_TEXTURE_COUNT];
    sg_sampler smp;
    bool       initialized;
} tx;

static void make(i32 slot, const sg_image_data *data, i32 side, i32 mips) {
    static const char *labels[GFX_MAP_COUNT] = { "material-diffuse", "material-normal", "material-arm" };
    i32 map = slot % GFX_MAP_COUNT;
    sg_pixel_format format = map == GFX_MAP_DIFFUSE ? SG_PIXELFORMAT_SRGB8A8 :
                             map == GFX_MAP_ARM ? SG_PIXELFORMAT_RG8 : SG_PIXELFORMAT_RGBA8;
    tx.image[slot] = sg_make_image(&(sg_image_desc){
        .width        = side,
        .height       = side,
        .num_mipmaps  = mips,
        .pixel_format = format,
        .data         = *data,
        .label        = labels[map],
    });
    tx.view[slot] = sg_make_view(&(sg_view_desc){ .texture.image = tx.image[slot] });
}

void gfx_textures_init(void) {
    ASSERT(!tx.initialized);
    for (i32 m = 0; m < GFX_MATERIAL_COUNT; m++) {
        const u8 texels[GFX_MAP_COUNT][4] = {
            { FALLBACK_DIFFUSE[m][0], FALLBACK_DIFFUSE[m][1], FALLBACK_DIFFUSE[m][2], 255 },
            { 128, 128, 255, 255 },
            { 255, FALLBACK_ROUGHNESS[m], 0, 255 },
        };
        for (i32 map = 0; map < GFX_MAP_COUNT; map++)
            make(m * GFX_MAP_COUNT + map,
                 &(sg_image_data){ .mip_levels[0] = { texels[map], map == GFX_MAP_ARM ? 2 : 4 } }, 1, 1);
    }
    tx.smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter     = SG_FILTER_LINEAR,
        .mag_filter     = SG_FILTER_LINEAR,
        .mipmap_filter  = SG_FILTER_LINEAR,
        .wrap_u         = SG_WRAP_REPEAT,
        .wrap_v         = SG_WRAP_REPEAT,
        .max_anisotropy = 8,
        .label          = "materials",
    });
    tx.initialized = true;
}

bool gfx_textures_available(void) {
    return tx.initialized;
}

sg_view gfx_texture(gfx_material_t material, gfx_map_t map) {
    ASSERT(tx.initialized && material < GFX_MATERIAL_COUNT && map < GFX_MAP_COUNT);
    return tx.view[material * GFX_MAP_COUNT + map];
}

sg_sampler gfx_texture_sampler(void) {
    ASSERT(tx.initialized);
    return tx.smp;
}

void gfx_texture_ready(i32 slot, u8 *staging, i32 width, i32 height) {
    if (!tx.initialized || slot < 0 || slot >= GFX_TEXTURE_COUNT || width < 1 || width != height ||
        width > GFX_TEXTURE_MAX_SIDE || (width & (width - 1)) != 0) {
        log_warn("texture_rejected", "slot=%d width=%d height=%d", slot, width, height);
        return;
    }
    i32 channels = 4;
    if (slot % GFX_MAP_COUNT == GFX_MAP_ARM) {
        /* The shaders only read occlusion and roughness. Pack them in place. */
        channels = 2;
        for (i32 i = 0; i < width * height; i++) {
            staging[2 * i]     = staging[4 * i];
            staging[2 * i + 1] = staging[4 * i + 1];
        }
    }
    /* The mip chain, each level after the one before in the staging buffer. */
    i32 mips = mips_build(staging, width, channels, slot % GFX_MAP_COUNT == GFX_MAP_DIFFUSE);
    sg_image_data data = { 0 };
    size_t offset = 0;
    for (i32 level = 0, side = width; level < mips; level++, side /= 2) {
        size_t bytes = (size_t)side * (size_t)side * (size_t)channels;
        data.mip_levels[level] = (sg_range){ staging + offset, bytes };
        offset += bytes;
    }
    ASSERT(offset <= GFX_TEXTURE_STAGING_BYTES);
    sg_destroy_view(tx.view[slot]);
    sg_destroy_image(tx.image[slot]);
    make(slot, &data, width, mips);
    log_event("texture_ready", "slot=%d side=%d mips=%d", slot, width, mips);
}

void gfx_textures_shutdown(void) {
    if (!tx.initialized)
        return;
    sg_destroy_sampler(tx.smp);
    for (i32 slot = 0; slot < GFX_TEXTURE_COUNT; slot++) {
        sg_destroy_view(tx.view[slot]);
        sg_destroy_image(tx.image[slot]);
    }
    tx.initialized = false;
}
