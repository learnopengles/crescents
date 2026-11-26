/* The garden (graphics/garden.c, world/garden.h): the slab's top as lawn,
   path and gravel chosen per pixel from world x, z; the other static parts
   (soil, rock, wood, iron, stems, the card); and the plants, instances of
   small meshes (grass blades and lawn-flower stems, leaves, flowers, fern
   fronds, fallen petals), one program with the kind as a uniform.
   The bench, boulders and selected plants cast onto the shadow receivers (cast.glsl)
   and into the garden sun shadow map (sun_map.glsl).

   The frame table supplies illuminance in klx. Each surface writes its radiance
   after exposure, with zero alpha. Colours are
   linear Rec.2020 (sky_common.glsl): a diffuse map's sample and an instance's
   colour are converted where they are read, and each constant colour is the
   conversion of the linear sRGB value beside it. */

@ctype mat4 fmat4
@include wind.glsl
@include plant_pose.glsl
@include sky_common.glsl
@include sun_map.glsl
@include cast.glsl
@include lighting.glsl
@include element.glsl

/* ---- uniforms -------------------------------------------------------------- */

@block garden_vs_uniforms
layout(binding=0) uniform garden_vs_params {
    mat4 view_proj; /* projects positions relative to eye.xyz */
    vec4 eye;  /* xyz: the camera; w: one scene pixel at the screen centre, radians, for a blade (its
                  least width); for the other plants that times GFX_FADE_PIXELS (graphics/gfx_internal.h),
                  the factor to element_faded's reference distance */
    vec4 wind; /* x: time in seconds, y: strength 0..1, z: kind (garden_kind_t), w: 1 for a
                  lawn flower's head, which rides on its stem */
};
@end

@block garden_fs_uniforms
layout(binding=1) uniform garden_fs_params {
    mat4 prop_view_proj; /* the garden sun shadow map, see sun_visibility */
    vec4 sun;            /* xyz: unit direction to the sun's centre; w: material or kind */
    vec4 prop_map;
    vec4 ground;         /* see sun_share */
    vec4 seat_u;
    vec4 seat_v;
    vec4 seat;
    vec4 eye;            /* xyz: the camera; w: 1 where the plants take the ground's rule */
    vec4 path;           /* x0, x1, the setts' width, the bond's row (world/garden.h) */
    vec4 trunk;          /* xz: the trunk's base */
    vec4 section;        /* depths below the path (world/garden.h): the flags', the setts', the sand bed's
                            bottom, the sub-base's bottom */
    vec4 horizons;       /* depths below the lawn's surface: the turf's, the humus line's and the
                            topsoil's bottoms; w: 0 */
};
@end

/* ---- static parts ---------------------------------------------------------- */

@vs garden_vs
@include_block garden_vs_uniforms

layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec2 sky_param; /* garden_vertex_t's sky and param */

layout(location=0) out vec3 v_world;
layout(location=1) out vec3 v_normal;
layout(location=2) out vec2 v_uv;
layout(location=3) out vec2 v_sky_param;

void main() {
    v_world = position;
    v_normal = normal;
    v_uv = uv;
    v_sky_param = sky_param;
    gl_Position = view_proj * vec4(position - eye.xyz, 1.0);
}
@end

/* The textures, by one binding for every shader in this file. */
@block garden_ground_textures
layout(binding=3)  uniform texture2D lawn_diff_tex;
layout(binding=4)  uniform texture2D lawn_nor_tex;
layout(binding=5)  uniform texture2D lawn_arm_tex;
layout(binding=6)  uniform texture2D stone_diff_tex;
layout(binding=7)  uniform texture2D stone_nor_tex;
layout(binding=8)  uniform texture2D stone_arm_tex;
layout(binding=9)  uniform texture2D gravel_diff_tex;
layout(binding=10) uniform texture2D gravel_nor_tex;
layout(binding=11) uniform texture2D gravel_arm_tex;
@end

@block garden_light_textures
layout(binding=12) uniform texture2D cover_tex;  /* world/garden.h's cover map */
layout(binding=13) uniform texture2D ground_tex; /* the accumulated shadow on the ground (graphics/shadow.h) */
layout(binding=14) uniform texture2D frame_tex;  /* sky table 5 */
layout(binding=1) uniform sampler history_smp;   /* linear, clamped */
layout(binding=2) uniform sampler frame_smp;
@end

@block garden_raised_textures
@image_sample_type sun_map_tex depth
@sampler_type sun_map_smp comparison
layout(binding=15) uniform texture2D seat_tex;    /* the accumulated shadow on the seat */
layout(binding=16) uniform texture2D sun_map_tex; /* the garden sun shadow map */
layout(binding=3) uniform sampler sun_map_smp;
@end

@block garden_shading
/* sRGB-encoded to linear sRGB. */
vec3 srgb_decode(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

/* The luminance of a Rec.2020 colour. */
float luma(vec3 c) {
    return dot(c, REC2020_LUMINANCE);
}

/* A lying point's height above the plane the ground's shadow is cast onto,
   less the trunk's mound (world/garden.c: it fades out within MOUND_FADE_M
   of the trunk): on the mound a point reads the accumulated shadow straight below. */
const vec2 MOUND_FADE_M = vec2(0.45, 0.85);
float flat_height(vec3 p) {
    return p.y * smoothstep(MOUND_FADE_M.x, MOUND_FADE_M.y, length(p.xz - trunk.xy));
}

/* The cover map at world p: r gravel, g grass, b the ground's sky share,
   a the crown's share of it. */
vec4 cover_at(vec3 p) {
    return textureLod(sampler2D(cover_tex, history_smp), (p.xz + 5.0) / 10.0, 0.0);
}

/* The sky share round a raised thing at p, past its own object: the cover
   map's b is the ground's, which under a shrub, a boulder or the bench sees
   that thing itself (its own sky share counts it already). The most open of
   four points AROUND_M away keeps what the tree's crown and the neighbours
   take, which change slowly. */
const float AROUND_M = 1.2;
float sky_around(vec3 p) {
    vec2 uv = (p.xz + 5.0) / 10.0, d = vec2(AROUND_M / 10.0, 0.0);
    float a = textureLod(sampler2D(cover_tex, history_smp), uv + d.xy, 0.0).b;
    float b = textureLod(sampler2D(cover_tex, history_smp), uv - d.xy, 0.0).b;
    float c = textureLod(sampler2D(cover_tex, history_smp), uv + d.yx, 0.0).b;
    float e = textureLod(sampler2D(cover_tex, history_smp), uv - d.yx, 0.0).b;
    return max(max(a, b), max(c, e));
}

/* A tangent-space normal (OpenGL convention: green towards the image's
   top, which is texture v decreasing) on a surface with normal n whose
   texture u and v run along tu and tv. */
vec3 mapped_normal(vec3 nm, vec3 n, vec3 tu, vec3 tv) {
    return normalize(tu * nm.x - tv * nm.y + n * max(nm.z, 0.05));
}

/* An opaque surface: albedo c, normal n, roughness, ambient occlusion ao,
   sun share lit, sky share sky, the crown's share crown; radiance after exposure. */
vec3 opaque(frame_light f, vec3 p, vec3 n, vec3 c, float roughness, float ao, float lit, float sky, float crown) {
    vec3 l = sun.xyz, v = normalize(eye.xyz - p);
    vec3 e = f.e_sun * max(dot(n, l), 0.0) * lit + (sky_light(f, n) * sky + crown_light(f, n) * crown + ground_light(f, n, l)) * ao;
    vec3 radiance = c / SKY_PI * e + f.e_sun * ggx_lobe(n, v, l, roughness, 0.04) * lit;
    return radiance * f.exposure;
}
@end

/* ---- the path's stones, for its top and for its cut ends ------------------ */

@block path_stones
/* Stones (world/garden.h's path). */
const float STONE_REPEAT_M  = 1.6;
const float SETT_M          = 0.19;  /* setts along z: 0.19 +- 0.05 m */
const float SETT_JITTER_M   = 0.025;
const vec2  JOINT_M         = vec2(0.008, 0.012);
const float WOBBLE_M        = 0.003;
const float BEVEL_M         = 0.006; /* a stone's rounded arris */
const float FLAG_ALBEDO     = 0.40; /* the flags' base, linear: stains, bevels and the relief take the face's mean to 0.30 */
const float SETT_DARKER     = 0.82;
const float STONE_TEX_MEAN  = 0.125; /* the stone texture's mean luminance, linear */
const float STONE_SATURATION = 0.35;

float hash1(float k, int seed) {
    return wind_hash(ivec2(int(k), seed));
}

/* The run [x, y) of a jittered 1D lattice that holds t, and its index z:
   boundary k lies within jitter (< cell / 2) of k cell, so t lies between
   the boundaries either side of the nearest lattice point. */
vec3 lattice_run(float t, float cell, float jitter, int seed) {
    float k = floor(t / cell + 0.5);
    float b = k * cell + jitter * (2.0 * hash1(k, seed) - 1.0);
    if (t < b)
        return vec3((k - 1.0) * cell + jitter * (2.0 * hash1(k - 1.0, seed) - 1.0), b, k - 1.0);
    return vec3(b, (k + 1.0) * cell + jitter * (2.0 * hash1(k + 1.0, seed) - 1.0), k);
}

/* The flags' bond (world/garden.h's GARDEN_BOND): r + 256 g of texel
   (col, row). */
layout(binding=17) uniform texture2D bond_tex;

/* The stone under p (x, z) on the path: its rectangle lo..hi, an id, and 1
   for a sett. Setts in one row along each edge; flags in the bond between. */
struct stone_t { vec2 lo, hi; float id, sett; };

stone_t stone_at(vec2 p) {
    stone_t s;
    float x0 = path.x, x1 = path.y, w = path.z;
    if (p.x < x0 + w || p.x > x1 - w) {
        bool left = p.x < x0 + w;
        vec3 r = lattice_run(p.y, SETT_M, SETT_JITTER_M, left ? 11 : 13);
        s.lo = vec2(left ? x0 : x1 - w, r.x);
        s.hi = vec2(left ? x0 + w : x1, r.y);
        s.id = r.z * 2.0 + (left ? 0.0 : 1.0);
        s.sett = 1.0;
        return s;
    }
    ivec2 size = textureSize(sampler2D(bond_tex, history_smp), 0);
    float a = x0 + w, col_m = (x1 - w - a) / float(size.x), row_m = path.w, z0 = -0.5 * float(size.y) * row_m;
    int col = clamp(int(floor((p.x - a) / col_m)), 0, size.x - 1);
    int row = clamp(int(floor((p.y - z0) / row_m)), 0, size.y - 1);
    vec2 e = round(texelFetch(sampler2D(bond_tex, history_smp), ivec2(col, row), 0).rg * 255.0);
    int v = int(e.x) + 256 * int(e.y);
    int c0 = v % 10, dr = (v / 10) % 6, sw = (v / 60) % 5 + 2, sh = v / 300 + 2;
    int r0 = row - dr;
    s.lo = vec2(a + float(c0) * col_m, z0 + float(r0) * row_m);
    s.hi = s.lo + vec2(float(sw) * col_m, float(sh) * row_m);
    s.id = 1000.0 + float(r0 * size.x + c0);
    s.sett = 0.0;
    return s;
}

/* Where the layout is read for the point xz: moved by a few millimetres, so
   no joint is ruled straight. */
vec2 stone_point(vec2 xz) {
    return xz + WOBBLE_M * (vec2(wind_noise(xz * 4.0 + 7.0), wind_noise(xz * 4.0 + 29.0)) * 2.0 - 1.0);
}

/* A stone's albedo from the stone scan's sample sc: pale warm grey, the
   scan's own light and dark, little of its colour; h2 and h3 its own
   hashes (103, 104). */
vec3 stone_albedo(vec3 sc, stone_t s, float h2, float h3) {
    /* Each flag its own: lighter or darker by up to 8%, about the same mean. */
    float lightness = 1.0 + 0.16 * (h2 - 0.5);
    /* sRGB 1.015, 1.0, 0.975 and 0.985, 1.0, 1.015 */
    vec3 cast_tint = mix(vec3(1.008328, 1.000752, 0.977856), vec3(0.991239, 0.999134, 1.013188), h3);
    /* One stone in four darker and browner. */
    cast_tint *= wind_hash(ivec2(int(s.id * 2.0), 105)) < 0.25 ? vec3(0.892497, 0.872082, 0.816920) /* sRGB 0.91, 0.87, 0.81 */
                                                               : vec3(1.0);
    return mix(vec3(luma(sc)), sc, STONE_SATURATION) / STONE_TEX_MEAN * FLAG_ALBEDO *
           lightness * cast_tint * vec3(1.010382, 1.000814, 0.955548) /* sRGB 1.02, 1.0, 0.95 */ *
           (s.sett > 0.5 ? SETT_DARKER : 1.0);
}
@end

/* Shared material lighting and stage interface for ground and solid geometry. */
@block garden_surface_fragment
layout(binding=0) uniform sampler material_smp;  /* linear, mipmapped, repeating */
@include_block garden_light_textures
@include_block garden_raised_textures
@include_block sun_map_lookup
@include_block lighting
@include_block sun_share
@include_block garden_shading
@include_block wind_constants
@include_block wind_field
@include_block path_stones

layout(location=0) in vec3 v_world;
layout(location=1) in vec3 v_normal;
layout(location=2) in vec2 v_uv;
layout(location=3) in vec2 v_sky_param;
layout(location=0) out vec4 frag;
layout(location=1) out float sky_mask;
@end

/* ---- the ground: lawn floor, path and gravel, per pixel --------------------- */

@fs garden_ground_fs
@include_block sky_view_map
@include_block garden_fs_uniforms
@include_block garden_ground_textures
@include_block garden_surface_fragment

/* Texture repeats, metres. */
const float LAWN_REPEAT_M   = 2.2;
const float GRAVEL_REPEAT_M = 0.9;
const float CORNER_M        = 0.015;
const float GRASS_SHADE     = 0.45; /* the floor's share of light under grass 1 */

const float PEBBLE_CELL_M = 0.008; /* the gravel's lattice: stones 6 to 10 mm, packed */

/* Gravel stones round jittered points of a lattice, each its own size and
   squash and present with probability `keep`: d1 the nearest stone's
   distance from its centre in its own radii (< 1 on it, the larger stone
   wins an overlap), its cell, and the offset to it in radii. */
struct pebble_hit { float d1; vec2 cell, off; };
void pebble_cell(vec2 q, vec2 c, float keep, inout pebble_hit h) {
    ivec2 k = ivec2(c);
    if (wind_hash(k + ivec2(5, 131)) >= keep)
        return;
    vec2 d = q - c - vec2(wind_hash(k + ivec2(3, 71)), wind_hash(k + ivec2(57, 11)));
    float turn = 6.2831853 * wind_hash(k + ivec2(19, 23));
    vec2 r = vec2(cos(turn) * d.x + sin(turn) * d.y, cos(turn) * d.y - sin(turn) * d.x);
    float radius = mix(0.38, 0.66, wind_hash(k + ivec2(91, 5)));
    vec2 rs = r * vec2(1.0, mix(1.0, 1.6, wind_hash(k + ivec2(7, 43))));
    /* Some rounded, some angular. */
    float m = mix(length(rs), 1.12 * max(abs(rs.x), abs(rs.y)), 0.7 * wind_hash(k + ivec2(29, 97))) / radius;
    if (m < h.d1) {
        h.d1 = m;
        h.cell = c;
        h.off = d / radius;
    }
}
pebble_hit pebbles(vec2 q, float keep) {
    vec2 i = floor(q);
    pebble_hit h = pebble_hit(9.0, i, vec2(0.0));
    pebble_cell(q, i + vec2(-1.0, -1.0), keep, h);
    pebble_cell(q, i + vec2(0.0, -1.0), keep, h);
    pebble_cell(q, i + vec2(1.0, -1.0), keep, h);
    pebble_cell(q, i + vec2(-1.0, 0.0), keep, h);
    pebble_cell(q, i, keep, h);
    pebble_cell(q, i + vec2(1.0, 0.0), keep, h);
    pebble_cell(q, i + vec2(-1.0, 1.0), keep, h);
    pebble_cell(q, i + vec2(0.0, 1.0), keep, h);
    pebble_cell(q, i + vec2(1.0, 1.0), keep, h);
    return h;
}

/* uv's derivatives for textureGrad from the world's, under the 2x2 map m. */
vec4 grads(mat2 m, vec2 dx, vec2 dy) {
    return vec4(m * dx, m * dy);
}

void main() {
    /* Derivatives first, in uniform control flow (WGSL); every texture read
       below uses them through textureGrad, so it may sit in any branch and
       a stone's own texture offset makes no seam. */
    vec2 xz = v_world.xz;
    vec2 dx = dFdx(xz), dy = dFdy(xz);
    vec3 up = normalize(v_normal);
    vec4 cover = cover_at(v_world);
    vec3 tx = vec3(1.0, 0.0, 0.0), tz = vec3(0.0, 0.0, 1.0);

    /* The lawn's floor: two scales and turns of the texture. */
    mat2 lm1 = mat2(1.0 / LAWN_REPEAT_M, 0.0, 0.0, 1.0 / LAWN_REPEAT_M);
    mat2 lm2 = mat2(0.6, 0.8, -0.8, 0.6) * (1.0 / (1.7 * LAWN_REPEAT_M));
    vec4 lg1 = grads(lm1, dx, dy), lg2 = grads(lm2, dx, dy);
    vec2 luv1 = lm1 * xz, luv2 = lm2 * xz + vec2(0.31, 0.77);
    vec3 lawn = LINEAR_SRGB_TO_LINEAR_REC2020 *
                mix(textureGrad(sampler2D(lawn_diff_tex, material_smp), luv1, lg1.xy, lg1.zw).rgb,
                    textureGrad(sampler2D(lawn_diff_tex, material_smp), luv2, lg2.xy, lg2.zw).rgb, 0.45);
    vec3 lawn_arm = mix(textureGrad(sampler2D(lawn_arm_tex, material_smp), luv1, lg1.xy, lg1.zw).rgb,
                        textureGrad(sampler2D(lawn_arm_tex, material_smp), luv2, lg2.xy, lg2.zw).rgb, 0.45);
    vec3 lawn_nm = textureGrad(sampler2D(lawn_nor_tex, material_smp), luv1, lg1.xy, lg1.zw).xyz * 2.0 - 1.0;

    float n_fine = wind_noise(xz * 30.0), n_mid = wind_noise(xz * 6.0 + 13.0);
    /* The trunk's foot: mossier and barer. */
    float foot = 1.0 - smoothstep(0.40, 0.68, length(xz - trunk.xy)); /* plants.c's moss ring, 0.6 m */
    vec3 moss = lawn * vec3(0.644454, 0.824726, 0.486844); /* sRGB 0.55, 0.85, 0.45 */
    /* Under grass the floor is thatch and the blades' own shade: darker and
       greener than the bare scan. */
    /* Between the blades: dark earth and moss, never the scan's pale tan. */
    /* Moss and thatch where the lawn grows, olive to yellow-green and
       darker than the blades; bare earth only where the grass gives out and
       the sky is shut off (under the shrubs). */
    /* sRGB 0.16, 0.26, 0.10 and 0.21, 0.30, 0.09 */
    vec3 thatch = lawn * mix(vec3(0.190330, 0.251272, 0.115066), vec3(0.234438, 0.291395, 0.110450), smoothstep(0.35, 0.65, n_mid));
    float bare = (1.0 - smoothstep(0.15, 0.45, cover.g)) * (1.0 - smoothstep(0.25, 0.55, cover.b));
    thatch = mix(thatch, lawn * vec3(0.210382, 0.200814, 0.155548), bare); /* sRGB 0.22, 0.20, 0.15 */
    /* sRGB 0.20, 0.33, 0.11 and 0.26, 0.28, 0.17 */
    vec3 foot_moss = lawn * mix(vec3(0.238909, 0.318518, 0.130838), vec3(0.262687, 0.277368, 0.181157), 0.5 * n_mid);
    vec3 floor_c = mix(thatch, foot_moss, foot * 0.9);
    vec3 albedo = floor_c;
    vec3 n = mapped_normal(lawn_nm, up, tx, tz);
    /* No ambient occlusion from the scan: its shading is the occlusion by its
       own blades, which under_grass counts for the blades drawn here. */
    float roughness = lawn_arm.g, ao = 1.0;
    /* The moss ring at the trunk's foot covers its floor as grass does. */
    float under_grass = mix(1.0, GRASS_SHADE, max(cover.g, foot));

    /* Gravel, 4 to 9 mm stones over fines, thinning into the grass over
       some 12 cm (cover.r) with a few stones strayed out; packed and paler
       where feet stop before the seat. Far off, where a stone is under two
       pixels, the scan stands for it. */
    float gravel_edge = cover.r;
    float gravel = smoothstep(0.25, 0.75, gravel_edge + 0.5 * (n_fine - 0.5) + 0.2 * (n_mid - 0.5));
    if (gravel_edge > 0.0) {
        /* Before the seat: trodden. */
        float seat_z = 0.5 * (seat.z + seat.w), seat_half = 0.5 * (seat.w - seat.z);
        float trodden = (1.0 - smoothstep(seat_half * 0.6, seat_half + 0.2, abs(xz.y - seat_z))) *
                        (1.0 - smoothstep(0.15, 0.6, abs(xz.x - (seat.x - 0.35)))) * (0.6 + 0.4 * n_mid);
        float far = smoothstep(0.0025, 0.0055, max(length(dx), length(dy)));
        vec3 near_c = albedo, near_n = n;
        float near_ao = ao, on_stone = 0.0;
        if (far < 1.0) {
            float keep = clamp(1.25 * smoothstep(0.1, 0.8, gravel_edge), 0.0, 1.0) * (1.0 - 0.45 * trodden);
            keep = max(keep, 0.06 * step(0.01, gravel_edge));
            pebble_hit h = pebbles(xz / PEBBLE_CELL_M, keep);
            ivec2 id = ivec2(h.cell);
            float k0 = wind_hash(id + ivec2(301, 17)), k1 = wind_hash(id + ivec2(23, 307));
            /* sRGB grey 0.30, 0.29, 0.27; buff 0.38, 0.32, 0.24; dark 0.15, 0.145, 0.135; rust 0.31, 0.22, 0.15 */
            vec3 stone = k0 < 0.45 ? vec3(0.295408, 0.290464, 0.272252) : k0 < 0.75 ? vec3(0.354179, 0.323237, 0.249336) : k0 < 0.9 ? vec3(0.147704, 0.145232, 0.136126) : vec3(0.273434, 0.225423, 0.158784);
            stone *= 0.65 + 0.7 * k1;
            on_stone = 1.0 - smoothstep(0.8, 1.0, h.d1);
            /* Fines between: grit and earth (sRGB 0.20, 0.185, 0.155), paler and
               packed where trodden (0.30, 0.27, 0.22); the lawn's floor at the edge. */
            vec3 fines = mix(vec3(0.193112, 0.185696, 0.158378) * (0.8 + 0.4 * n_fine), vec3(0.286656, 0.271505, 0.225712), trodden * 0.6);
            fines = mix(albedo, fines, gravel);
            near_c = mix(fines, stone, on_stone);
            /* A domed stone, shading its own rim and the fines round it. */
            vec3 dome = normalize(up + 1.3 * vec3(h.off.x, 0.0, h.off.y) * smoothstep(0.1, 1.0, h.d1));
            near_n = normalize(mix(n, dome, on_stone));
            near_ao = mix(mix(0.45, 1.0, smoothstep(1.0, 1.6, h.d1)), mix(1.0, 0.65, smoothstep(0.55, 1.0, h.d1)), on_stone);
        }
        vec3 far_c = near_c, far_n = near_n;
        float far_roughness = roughness, far_ao = near_ao;
        if (far > 0.0) {
            mat2 gm1 = mat2(1.0 / GRAVEL_REPEAT_M, 0.0, 0.0, 1.0 / GRAVEL_REPEAT_M);
            mat2 gm2 = mat2(0.79, 0.61, -0.61, 0.79) * (1.0 / (1.6 * GRAVEL_REPEAT_M));
            vec4 gg1 = grads(gm1, dx, dy), gg2 = grads(gm2, dx, dy);
            vec2 guv1 = gm1 * xz, guv2 = gm2 * xz + vec2(0.53, 0.19);
            vec3 gc = LINEAR_SRGB_TO_LINEAR_REC2020 *
                      mix(textureGrad(sampler2D(gravel_diff_tex, material_smp), guv1, gg1.xy, gg1.zw).rgb,
                          textureGrad(sampler2D(gravel_diff_tex, material_smp), guv2, gg2.xy, gg2.zw).rgb, 0.5);
            vec3 ga = mix(textureGrad(sampler2D(gravel_arm_tex, material_smp), guv1, gg1.xy, gg1.zw).rgb,
                          textureGrad(sampler2D(gravel_arm_tex, material_smp), guv2, gg2.xy, gg2.zw).rgb, 0.5);
            vec3 gn = textureGrad(sampler2D(gravel_nor_tex, material_smp), guv1, gg1.xy, gg1.zw).xyz * 2.0 - 1.0;
            /* Warm grey-brown: the scan's grey with earth fines in patches. */
            gc *= vec3(1.027492, 0.966246, 0.800760) * 0.9; /* sRGB 1.08, 0.96, 0.78 */
            gc = mix(gc, gc * vec3(0.748358, 0.686474, 0.538672), smoothstep(0.4, 0.75, n_mid) * 0.7); /* sRGB 0.80, 0.68, 0.52 */
            far_c = mix(albedo, gc, gravel);
            far_n = normalize(mix(n, mapped_normal(gn, up, tx, tz), gravel));
            far_roughness = mix(roughness, ga.g, gravel);
            far_ao = mix(ao, ga.r, gravel);
        }
        albedo = mix(near_c, far_c, far);
        n = normalize(mix(near_n, far_n, far));
        roughness = mix(mix(roughness, 0.75, max(on_stone, gravel)), far_roughness, far);
        ao = mix(near_ao, far_ao, far);
        under_grass = mix(under_grass, 1.0, max(gravel, on_stone * (1.0 - far)));
    }
    float hard = gravel;

    /* The path: setts and flags with recessed mossy joints. Its edge with
       the lawn is ragged: the lawn's floor reaches a few centimetres onto it. */
    float inside = min(xz.x - path.x, path.y - xz.x);
    float ragged = 0.035 * wind_noise(vec2(xz.y * 14.0, 3.0)) + 0.01 * n_fine;
    if (inside > ragged - 0.01) {
        vec2 p = stone_point(xz);
        stone_t s = stone_at(p);
        float h0 = wind_hash(ivec2(int(s.id * 2.0), 101)), h1 = wind_hash(ivec2(int(s.id * 2.0), 102));
        float h2 = wind_hash(ivec2(int(s.id * 2.0), 103)), h3 = wind_hash(ivec2(int(s.id * 2.0), 104));
        float joint = mix(JOINT_M.x, JOINT_M.y, h0);
        vec2 centre = 0.5 * (s.lo + s.hi), half_size = 0.5 * (s.hi - s.lo) - 0.5 * joint;
        vec2 d = p - centre;
        float corner = CORNER_M * mix(0.4, 1.2, h3);
        vec2 q = abs(d) - (half_size - corner);
        /* < 0 on the stone's face; its edge chipped by a few millimetres. */
        float sd = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - corner +
                   0.004 * (wind_noise(p * 28.0 + h0 * 50.0) - 0.5) + 0.003 * smoothstep(0.7, 0.9, wind_noise(p * 9.0 + h1 * 40.0));
        vec2 outward = q.x > q.y ? vec2(sign(d.x), 0.0) : vec2(0.0, sign(d.y));
        outward = max(q.x, q.y) > 0.0 && min(q.x, q.y) > 0.0 ? normalize(max(q, 0.0) * sign(d)) : outward;

        /* The stone's own turn and offset into the texture. */
        float turns = floor(h1 * 4.0);
        vec2 rot = turns < 0.5 ? vec2(1.0, 0.0) : turns < 1.5 ? vec2(0.0, 1.0) : turns < 2.5 ? vec2(-1.0, 0.0) : vec2(0.0, -1.0);
        mat2 sm = mat2(rot.x, rot.y, -rot.y, rot.x) * (1.0 / STONE_REPEAT_M);
        vec4 sg = grads(sm, dx, dy);
        vec2 suv = sm * d + vec2(h2, h3) * 7.31;
        vec3 sc = LINEAR_SRGB_TO_LINEAR_REC2020 * textureGrad(sampler2D(stone_diff_tex, material_smp), suv, sg.xy, sg.zw).rgb;
        vec3 sa = textureGrad(sampler2D(stone_arm_tex, material_smp), suv, sg.xy, sg.zw).rgb;
        vec3 sn = textureGrad(sampler2D(stone_nor_tex, material_smp), suv, sg.xy, sg.zw).xyz * 2.0 - 1.0;
        vec3 su = vec3(sm[0][0], 0.0, sm[1][0]) * STONE_REPEAT_M, sv = vec3(sm[0][1], 0.0, sm[1][1]) * STONE_REPEAT_M;
        vec3 stone_c = stone_albedo(sc, s, h2, h3);
        /* Use: the path's middle is walked, and the way across it onto the
           gravel before the seat; the rest is sheltered where the lawn's
           edge, the crown or a low sky keeps it damp. */
        float mid = 0.5 * (path.x + path.y);
        float seat_z = 0.5 * (seat.z + seat.w), seat_half = 0.5 * (seat.w - seat.z);
        float to_seat = (1.0 - smoothstep(seat_half * 0.5, seat_half + 0.3, abs(xz.y - seat_z))) * smoothstep(mid - 0.3, path.y, xz.x);
        float walked = max(1.0 - smoothstep(0.25, 0.6, abs(xz.x - mid)), to_seat) * (0.75 + 0.25 * n_mid);
        float shelter = clamp(max(1.0 - smoothstep(0.04, 0.35, inside), max(cover.a * 2.2, (0.82 - cover.b) * 3.0)), 0.0, 1.0) *
                        (1.0 - 0.85 * walked);
        /* Weathering at the scale of the stone: darker stained patches, fewer
           where feet keep it clean. */
        float stain = smoothstep(0.55, 0.85, wind_noise(p * 2.7 + vec2(h2, h3) * 19.0)) * (1.0 - 0.6 * walked);
        /* sRGB 1.0, 0.99, 1.0 unstained to 1.0, 0.99, 0.96 stained */
        stone_c *= mix(1.0, 0.78, stain) * mix(vec3(0.996707, 0.990805, 0.999120), vec3(0.994975, 0.990350, 0.963296), stain);
        /* Each laid a little out of level, its relief its own; worn smoother
           where walked. */
        float relief = mix(0.6, 1.4, h0) * (1.0 - 0.45 * walked);
        vec3 stone_n = mapped_normal(sn * vec3(relief, relief, 1.0), normalize(up + 0.035 * vec3(h0 - 0.5, 0.0, h3 - 0.5)), su, sv);
        /* The last BEVEL_M before a joint falls away. */
        float bevel = 1.0 - smoothstep(0.0, BEVEL_M, -sd);
        stone_n = normalize(stone_n + vec3(outward.x, 0.0, outward.y) * 0.9 * bevel);
        stone_c *= 1.0 - 0.22 * bevel;
        /* Moss: a centimetre or two onto the stone from its joints where the
           sky is low and along the lawn's edge, patchy. */
        float reach = (0.004 + 0.022 * n_mid) * shelter;
        float mossy = (1.0 - smoothstep(reach * 0.5, reach + 0.002, -sd)) * smoothstep(0.35, 0.75, wind_noise(p * 40.0));
        stone_c = mix(stone_c, moss, mossy * step(0.0001, reach));
        /* The joint: recessed; moss where sheltered, swept grit where walked,
           dark earth between. */
        float in_joint = smoothstep(-0.0008, 0.0008, sd);
        float joint_moss = smoothstep(0.35, 0.7, shelter + 0.5 * (wind_noise(p * 5.0 + 3.0) - 0.5));
        /* sRGB 0.22, 0.20, 0.16 and 0.30, 0.42, 0.18; grit sRGB 0.30, 0.27, 0.22 */
        vec3 joint_c = mix(lawn * vec3(0.210816, 0.200927, 0.164504), lawn * vec3(0.334316, 0.408981, 0.203090), joint_moss);
        joint_c = mix(joint_c, vec3(0.286656, 0.271505, 0.225712), smoothstep(0.4, 0.8, walked) * (1.0 - joint_moss)) *
                  (0.8 + 0.4 * n_fine);
        vec3 path_c = mix(stone_c, joint_c, in_joint);
        vec3 path_n = normalize(mix(stone_n, up, in_joint));
        /* A walked stone is a little polished. */
        float path_r = mix(sa.g * (1.0 - 0.25 * walked), 0.95, in_joint), path_ao = mix(sa.r, 0.45, in_joint);
        float on_path = smoothstep(ragged - 0.01, ragged, inside);
        albedo = mix(albedo, path_c, on_path);
        n = normalize(mix(n, path_n, on_path));
        roughness = mix(roughness, path_r, on_path);
        ao = mix(ao, path_ao, on_path);
        under_grass = mix(under_grass, 1.0, on_path);
        hard = max(hard, on_path);
    }

    frame_light f = frame_table();
    float lit = has_direct_sun(f) ? sun_share(v_world, up, true, hard, flat_height(v_world), sun.xyz, ground,
                                             seat_u, seat_v, seat, prop_view_proj, prop_map) : 0.0;
    float open = v_sky_param.x * mix(1.0, under_grass, 0.6);
    frag = vec4(opaque(f, v_world, n, albedo, roughness, ao, lit * under_grass, cover.b * open, cover.a * open), 0.0);
    /* Under a shrub, a boulder or the bench the sky they hide is their own
       shaded underside, lit through and between their leaves. */
    frag.rgb += albedo / SKY_PI * UNDER_FILL * f.e_sun * clamp(1.0 - cover.b - cover.a, 0.0, 1.0) * open * ao *
                f.exposure;
    sky_mask = 0.0;
}
@end

@program garden_ground garden_vs garden_ground_fs

/* ---- the other static materials --------------------------------------------- */

@fs garden_solid_fs
@include_block sky_view_map
@include_block garden_fs_uniforms
layout(binding=0) uniform texture2D mat_diff_tex; /* the part's material (graphics/garden.c) */
layout(binding=1) uniform texture2D mat_nor_tex;
layout(binding=2) uniform texture2D mat_arm_tex;
layout(binding=3) uniform texture2D lawn_diff_tex;
@include_block garden_surface_fragment

const float MAT_SOIL = 1.0, MAT_ROCK = 2.0, MAT_WOOD = 3.0, MAT_IRON = 4.0, MAT_STEM = 5.0, MAT_FOLIAGE = 7.0,
            MAT_CUT_STONE = 8.0; /* garden_material_t */
const float SOIL_REPEAT_M = 1.2;
const float SOIL_TEX_MEAN = 0.088; /* the soil scan's mean luminance, linear */
/* The section's layers, their albedos. */
const vec3  TURF_TINT = vec3(0.242011, 0.292427, 0.137482); /* sRGB 0.22, 0.30, 0.12, times the lawn scan */
const vec3  ROOT_MAT  = vec3(0.045009, 0.038693, 0.027450); /* sRGB 0.050, 0.038, 0.026: the turf's matted roots */
const vec3  CRUMB     = vec3(0.151501, 0.127655, 0.089914); /* sRGB 0.17, 0.125, 0.085: dry crumbs at the top */
const vec3  HUMUS     = vec3(0.036257, 0.031520, 0.023087); /* sRGB 0.040, 0.031, 0.022 */
const vec3  TOPSOIL   = vec3(0.075564, 0.063362, 0.044465); /* sRGB 0.085, 0.062, 0.042 */
const vec3  SUBSOIL   = vec3(0.138147, 0.117253, 0.075354); /* sRGB 0.155, 0.115, 0.070 */
const vec3  SAND      = vec3(0.373529, 0.343066, 0.255902); /* sRGB 0.40, 0.34, 0.245: sharp sand */
const vec3  CHIP      = vec3(0.261249, 0.251041, 0.223460); /* sRGB 0.27, 0.25, 0.22: crushed limestone */
const vec3  FINES     = vec3(0.183328, 0.175752, 0.152856); /* sRGB 0.19, 0.175, 0.15: its dusty fines */
const vec3  ROOT      = vec3(0.117523, 0.101732, 0.073624); /* sRGB 0.13, 0.10, 0.07 */
const vec3  PEBBLE    = vec3(0.141249, 0.131041, 0.103460); /* sRGB 0.15, 0.13, 0.10 */
const float CHIP_M    = 0.018; /* the sub-base's pieces: mostly 1 to 2 cm, a few to 4 */
const float HAUNCH_M  = 0.035; /* the sub-base reaches this far past the setts at its top */
const float ROCK_REPEAT_M = 1.5;
const float ROCK_TEX_MEAN = 0.156; /* the rock scan's mean luminance, linear */
const float WOOD_REPEAT_M = 0.9;  /* along the grain */
const float BARK_REPEAT_M = 0.35;
/* Warm wood albedo for the bench slats. */
const vec3  WOOD_ALBEDO   = vec3(0.241174, 0.177212, 0.086885);
const vec3  WOOD_TEX_MEAN = vec3(0.299346, 0.219115, 0.113943); /* sRGB 0.36, 0.21, 0.10 */
const vec3  IRON_ALBEDO   = vec3(0.03);

/* The inner foliage's leaves (a Voronoi pattern, its cells stretched
   along their own direction): distances to the nearest and the second
   leaf point, in cells, and the nearest one's cell. */
const float LEAF_CELL_M = 0.016;
struct leaf_hit { float d1, d2; vec2 cell; };
void leaf_cell(vec2 q, vec2 c, inout leaf_hit h) {
    ivec2 k = ivec2(c);
    float turn = 6.2831853 * wind_hash(k + ivec2(311, 17));
    vec2 d = q - c - vec2(wind_hash(k + ivec2(71, 5)), wind_hash(k + ivec2(13, 97)));
    float r = length(vec2(cos(turn) * d.x + sin(turn) * d.y, 1.7 * (cos(turn) * d.y - sin(turn) * d.x)));
    if (r < h.d1) {
        h.d2 = h.d1;
        h.d1 = r;
        h.cell = c;
    } else {
        h.d2 = min(h.d2, r);
    }
}
leaf_hit leaf_pattern(vec2 q) {
    vec2 i = floor(q);
    leaf_hit h = leaf_hit(9.0, 9.0, i);
    leaf_cell(q, i + vec2(-1.0, -1.0), h);
    leaf_cell(q, i + vec2(0.0, -1.0), h);
    leaf_cell(q, i + vec2(1.0, -1.0), h);
    leaf_cell(q, i + vec2(-1.0, 0.0), h);
    leaf_cell(q, i, h);
    leaf_cell(q, i + vec2(1.0, 0.0), h);
    leaf_cell(q, i + vec2(-1.0, 1.0), h);
    leaf_cell(q, i + vec2(0.0, 1.0), h);
    leaf_cell(q, i + vec2(1.0, 1.0), h);
    return h;
}

/* The sub-base's crushed stone in section: angular pieces round jittered
   points of a unit lattice, each turned and sized its own way (a weighted
   Voronoi pattern); distances to the nearest and the second piece, in
   cells, and the nearest one's cell. */
void chip_cell(vec2 q, vec2 c, inout leaf_hit h) {
    ivec2 k = ivec2(c);
    if (wind_hash(k + ivec2(7, 307)) < 0.2)
        return; /* fines only */
    float turn = 6.2831853 * wind_hash(k + ivec2(131, 7));
    vec2 d = q - c - vec2(wind_hash(k + ivec2(41, 3)), wind_hash(k + ivec2(9, 77)));
    vec2 r = vec2(cos(turn) * d.x + sin(turn) * d.y, cos(turn) * d.y - sin(turn) * d.x);
    /* A box's norm, squashed its own way: split, angular outlines. */
    float m = max(abs(r.x), abs(r.y) / mix(0.55, 1.0, wind_hash(k + ivec2(61, 5)))) / mix(0.5, 1.0, wind_hash(k + ivec2(5, 211))) / (wind_hash(k + ivec2(83, 19)) < 0.1 ? 1.8 : 1.0);
    if (m < h.d1) {
        h.d2 = h.d1;
        h.d1 = m;
        h.cell = c;
    } else {
        h.d2 = min(h.d2, m);
    }
}
leaf_hit chip_pattern(vec2 q) {
    vec2 i = floor(q);
    leaf_hit h = leaf_hit(9.0, 9.0, i);
    chip_cell(q, i + vec2(-1.0, -1.0), h);
    chip_cell(q, i + vec2(0.0, -1.0), h);
    chip_cell(q, i + vec2(1.0, -1.0), h);
    chip_cell(q, i + vec2(-1.0, 0.0), h);
    chip_cell(q, i, h);
    chip_cell(q, i + vec2(1.0, 0.0), h);
    chip_cell(q, i + vec2(-1.0, 1.0), h);
    chip_cell(q, i + vec2(0.0, 1.0), h);
    chip_cell(q, i + vec2(1.0, 1.0), h);
    return h;
}

/* Triplanar weights for unit normal n. */
vec3 tri_weights(vec3 n) {
    vec3 w = pow(abs(n), vec3(4.0));
    return w / (w.x + w.y + w.z);
}

void main() {
    vec3 ng = normalize(v_normal);
    vec3 p = v_world;
    float material = sun.w, param = v_sky_param.y;
    vec3 albedo = vec3(0.8), n = ng;
    float roughness = 0.8, ao = 1.0, fleck = 1.0;
    float sky = v_sky_param.x, crown = v_sky_param.x * cover_at(p).a;
    if (material != MAT_SOIL)
        sky *= sky_around(p);

    if (material == MAT_SOIL || material == MAT_ROCK) {
        /* Triplanar, with whiteout-blended normals (Golus 2017). */
        float repeat = material == MAT_SOIL ? SOIL_REPEAT_M : ROCK_REPEAT_M;
        vec3 q = p / repeat + (material == MAT_SOIL ? 0.0 : param * 7.7);
        vec3 w = tri_weights(ng);
        /* The soil scan's streaks run down its image: turned, they lie along the cut. */
        bool turned = material == MAT_SOIL;
        vec2 ux = turned ? q.yz : q.zy, uz = turned ? q.yx : q.xy;
        vec3 cx = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(mat_diff_tex, material_smp), ux).rgb;
        vec3 cy = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(mat_diff_tex, material_smp), q.xz).rgb;
        vec3 cz = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(mat_diff_tex, material_smp), uz).rgb;
        vec3 ax = texture(sampler2D(mat_arm_tex, material_smp), ux).rgb;
        vec3 ay = texture(sampler2D(mat_arm_tex, material_smp), q.xz).rgb;
        vec3 az = texture(sampler2D(mat_arm_tex, material_smp), uz).rgb;
        vec3 tnx = texture(sampler2D(mat_nor_tex, material_smp), ux).xyz * 2.0 - 1.0;
        vec3 tny = texture(sampler2D(mat_nor_tex, material_smp), q.xz).xyz * 2.0 - 1.0;
        vec3 tnz = texture(sampler2D(mat_nor_tex, material_smp), uz).xyz * 2.0 - 1.0;
        tnx = vec3(tnx.xy + ng.zy, abs(tnx.z) * ng.x);
        tny = vec3(tny.xy + ng.xz, abs(tny.z) * ng.y);
        tnz = vec3(tnz.xy + ng.xy, abs(tnz.z) * ng.z);
        n = normalize(tnx.zyx * w.x + tny.xzy * w.y + tnz.xyz * w.z);
        albedo = cx * w.x + cy * w.y + cz * w.z;
        vec3 arm = ax * w.x + ay * w.y + az * w.z;
        roughness = arm.g;
        ao = arm.r;
        if (material == MAT_SOIL) {
            /* A section (world/garden.h), the same all round, its boundaries
               wavy: along the lawn the turf's edge, crumbs under it, a dark
               humus line, topsoil in bands with a few pebbles and, near a
               plant (param), fine roots, then paler subsoil; under the path
               the sand bed and the crushed-stone sub-base in their trench,
               which reaches a little past the setts. The scan gives each its
               light and dark. */
            float grain = mix(1.0, luma(albedo) / SOIL_TEX_MEAN, 0.45);
            /* A cut face: the scan's relief softened, crumbly at a few millimetres. */
            vec2 g2 = vec2(p.x + p.z, p.y) * 260.0;
            float crumb_a = wind_noise(g2), crumb_b = wind_noise(g2 + 17.0);
            n = normalize(mix(ng, n, 0.2) + 0.25 * (vec3(-ng.z, 0.0, ng.x) * (crumb_a - 0.5) + vec3(0.0, 1.0, 0.0) * (crumb_b - 0.5)));
            grain *= 0.85 + 0.3 * crumb_a;
            float depth = v_uv.x - p.y, along = p.x + p.z;
            vec2 turf_uv = vec2(along, depth) / 0.6;
            vec2 turf_dx = dFdx(turf_uv), turf_dy = dFdy(turf_uv);
            vec3 up = vec3(0.0, 1.0, 0.0), across = abs(ng.x) > 0.5 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
            float n1 = wind_noise(vec2(along * 3.0, 1.0)), n2 = wind_noise(vec2(along * 1.3, 4.0));
            float n3 = wind_noise(vec2(along * 9.0, 7.0));
            float n4 = wind_noise(vec2(along * 25.0, -p.y * 25.0));
            float humus_end = horizons.y + 0.015 * (n1 - 0.5) + 0.010 * (n3 - 0.5) + 0.008 * (n4 - 0.5);
            /* The topsoil's foot wanders and tongues down into the subsoil. */
            float topsoil_end = horizons.z + 0.06 * (n2 - 0.5) + 0.02 * (n3 - 0.5) + 0.03 * (n4 - 0.5);
            /* Lighter and darker bands, horizontal and wavy. */
            float band = wind_noise(vec2(along * 1.2, -p.y * 28.0 + 3.0 * n2));
            float fine = wind_noise(vec2(along * 5.0, -p.y * 85.0 + 2.0 * n1));
            float strata = 0.75 + 0.40 * band + 0.25 * (fine - 0.5);
            vec3 c = mix(TOPSOIL * strata, SUBSOIL * strata, smoothstep(-0.02, 0.02, depth - topsoil_end + 0.02 * (fine - 0.5)));
            c = mix(HUMUS * (0.85 + 0.3 * fine), c, smoothstep(-0.006, 0.006, depth - humus_end)) * grain;
            /* Pebbles in topsoil and subsoil. */
            float pebble = smoothstep(0.905, 0.925, wind_noise(vec2(along, -p.y) * 45.0 + 31.0)) * step(humus_end, depth);
            /* Each sits in the face: lit on top, a crescent of shadow under it. */
            float below = smoothstep(0.905, 0.925, wind_noise(vec2(along, -p.y - 0.004) * 45.0 + 31.0)) * (1.0 - pebble);
            c = mix(c * (1.0 - 0.5 * below), PEBBLE * (0.6 + 0.5 * wind_noise(vec2(along, -p.y) * 150.0)), pebble);
            n = normalize(n + 0.3 * pebble * vec3(0.0, 1.0, 0.0) * (1.0 - smoothstep(0.905, 0.925, wind_noise(vec2(along, -p.y + 0.004) * 45.0 + 31.0))));
            /* Fine roots: the turf's in the humus, a plant's deeper. */
            float reach = humus_end + 0.03 + 0.10 * param;
            float root = (1.0 - smoothstep(0.006, 0.014, abs(wind_noise(vec2(along * 22.0, depth * 6.0)) - 0.5))) *
                         (1.0 - smoothstep(reach - 0.03, reach, depth)) * smoothstep(0.3, 0.5, wind_noise(vec2(along * 4.0, 13.0)) + 0.3 * param);
            c = mix(c, ROOT * (0.8 + 0.4 * fine), root * 0.7);
            /* Dry crumbs along the top of the cut, catching the light. */
            float lip = horizons.x + 0.012 + 0.016 * wind_noise(vec2(along * 6.0, 21.0));
            float crumbs = (1.0 - smoothstep(lip - 0.004, lip, depth)) *
                           smoothstep(0.45, 0.65, wind_noise(vec2(along * 35.0, depth * 90.0)));
            c = mix(c, CRUMB * (0.75 + 0.5 * crumb_a), crumbs);
            n = normalize(n + up * 0.6 * crumbs);
            /* Damper towards the bottom. */
            c *= mix(1.0, 0.82, smoothstep(-0.30, -0.40, p.y));

            /* Under the path: the trench, from the setts' bottom down to the
               sub-base's, a little wider at its top. */
            float outside = max(path.x - p.x, p.x - path.y);
            float trench_bottom = section.w + 0.008 * (n3 - 0.5);
            float haunch = HAUNCH_M * clamp((p.y + trench_bottom) / (trench_bottom - section.y), 0.0, 1.0) *
                           (0.6 + 0.4 * wind_noise(vec2(p.y * 40.0, along * 3.0)));
            bool trench = abs(p.z) > 4.9 && p.y > -trench_bottom && (outside < 0.0 || (p.y < -section.y && outside < haunch));
            if (trench) {
                vec2 f = vec2(along, -p.y);
                if (p.y > -section.z + 0.012 * (wind_noise(vec2(along * 30.0, 2.0)) - 0.5) + 0.006 * (n4 - 0.5)) {
                    /* Sharp sand, fine and even. */
                    /* Grains: a few darker and lighter among the pale. */
                    float sg = wind_noise(f * 300.0);
                    c = SAND * (0.85 + 0.3 * wind_noise(f * 110.0)) * (0.95 + 0.1 * wind_noise(f * vec2(8.0, 30.0))) *
                        (1.0 - 0.35 * smoothstep(0.7, 0.85, sg) + 0.2 * smoothstep(0.25, 0.1, sg));
                    n = normalize(ng + 0.15 * (across * (wind_noise(f * 90.0 + 5.0) - 0.5)));
                    roughness = 0.95;
                    ao = 1.0;
                } else {
                    /* Crushed stone in a little fines. */
                    leaf_hit h = chip_pattern(f / CHIP_M);
                    ivec2 id = ivec2(h.cell);
                    float h0 = wind_hash(id + ivec2(17, 501)), h1 = wind_hash(id + ivec2(503, 19)), h2 = wind_hash(id + ivec2(29, 37));
                    float on_chip = smoothstep(0.02, 0.06, h.d2 - h.d1) * (1.0 - smoothstep(0.44, 0.52, h.d1));
                    vec3 fines = FINES * (0.75 + 0.5 * smoothstep(0.5, 0.8, wind_noise(f * 115.0))) *
                                 (0.9 + 0.2 * wind_noise(f * 30.0));
                    /* sRGB 1.04, 1.0, 0.94 to 0.96, 1.0, 1.04 */
                    vec3 chip = CHIP * mix(0.8, 1.1, h0) * (0.85 + 0.3 * wind_noise(f * 160.0 + h0 * 17.0)) * mix(vec3(1.022497, 1.002082, 0.946920), vec3(0.976636, 0.997691, 1.035168), h1);
                    c = mix(fines, chip, on_chip);
                    /* Each piece a facet: lit on its upper edge, shaded under. */
                    float rim = 1.0 - smoothstep(0.02, 0.1, h.d2 - h.d1);
                    n = normalize(mix(ng, ng + 0.6 * (across * (h1 - 0.5) + up * (h2 - 0.3)), on_chip));
                    c *= 1.0 - 0.25 * rim * on_chip;
                    roughness = 0.8;
                    ao = mix(0.7, 1.0, on_chip);
                }
            } else if (depth < horizons.x + 0.02 || (ng.y < -0.5 && depth < 0.05)) {
                /* The turf's edge: moss and grass over matted roots, hanging
                   in tufts a little way over the crumbs; dark beneath. */
                float hang = 0.02 * smoothstep(0.4, 0.8, wind_noise(vec2(along * 25.0, 3.0)));
                float green = 1.0 - smoothstep(horizons.x - 0.008, horizons.x + hang, depth);
                vec3 lawn = LINEAR_SRGB_TO_LINEAR_REC2020 * textureGrad(sampler2D(lawn_diff_tex, material_smp), turf_uv, turf_dx, turf_dy).rgb;
                vec3 turf = mix(ROOT_MAT * (0.8 + 0.4 * fine), lawn * TURF_TINT * (0.75 + 0.5 * n3), green);
                c = mix(c, turf, ng.y < -0.5 ? 1.0 : green);
                n = normalize(ng + 0.35 * (across * (wind_noise(vec2(along, depth) * 160.0) - 0.5)));
            }
            albedo = c;
        } else {
            /* Weathered fieldstone, 0.20 to 0.30: the scan's light and dark at
               a third of its colour, warm grey; crusts of lichen on the faces
               that look up, pale grey-green with dark spots; moss low down on
               the shaded side and round the foot; a fracture face (uv.x)
               paler and bare. */
            float fresh = v_uv.x;
            vec3 stone = mix(vec3(luma(albedo)), albedo, 0.35) / ROCK_TEX_MEAN * 0.21 * vec3(1.033313, 1.003010, 0.911424); /* sRGB 1.06, 1.0, 0.90 */
            stone *= 0.85 + 0.3 * wind_noise(p.xz * 3.0 + p.y * 2.0 + param * 17.0);
            stone = mix(stone, stone * 1.15, fresh);
            float facing_up = smoothstep(0.05, 0.6, ng.y) * (1.0 - fresh);
            float crust = smoothstep(0.5, 0.7, wind_noise(p.xz * 6.0 + p.y * 3.0 + param * 13.0) +
                                           0.35 * (wind_noise(vec2(p.x + p.y, p.z) * 25.0) - 0.5));
            albedo = mix(stone, vec3(0.304853, 0.317936, 0.265936) * (0.85 + 0.3 * wind_noise(p.xz * 60.0)), crust * facing_up * 0.8); /* sRGB 0.30, 0.32, 0.26 */
            float spots = smoothstep(0.8, 0.9, wind_noise(vec2(p.x - p.y, p.z) * 140.0 + param * 7.0)) * facing_up * crust;
            albedo = mix(albedo, vec3(0.079567, 0.079886, 0.071044), spots * 0.6); /* sRGB 0.08, 0.08, 0.07 */
            float low = 1.0 - smoothstep(0.03, 0.25, p.y);
            float shaded = smoothstep(0.3, -0.3, dot(ng, sun.xyz));
            float mossy = max(low * (0.5 + 0.5 * shaded), shaded * facing_up * 0.6) * (1.0 - fresh) *
                          smoothstep(0.35, 0.65, wind_noise(p.xz * 9.0 + p.y * 4.0 + param * 31.0));
            vec3 moss = vec3(0.053839, 0.072314, 0.026146) * (0.8 + 0.4 * wind_noise(p.xz * 50.0)); /* sRGB 0.045, 0.075, 0.021 */
            albedo = mix(albedo, moss, mossy);
            roughness = mix(0.85, 0.95, mossy);
        }
    } else if (material == MAT_CUT_STONE) {
        /* The stone the side cuts, found where its top finds it (path_stones),
           so its joints run on down the face, the same scan and colour; a
           split face, rough in facets a few centimetres across. */
        vec3 up = vec3(0.0, 1.0, 0.0);
        bool on_end = abs(ng.x) > 0.5, on_under = ng.y < -0.5;
        vec2 q = stone_point(vec2(p.x - 0.002 * ng.x, clamp(p.z, -4.999, 4.999)));
        stone_t s = stone_at(q);
        float h0 = wind_hash(ivec2(int(s.id * 2.0), 101)), h1 = wind_hash(ivec2(int(s.id * 2.0), 102));
        float h2 = wind_hash(ivec2(int(s.id * 2.0), 103)), h3 = wind_hash(ivec2(int(s.id * 2.0), 104));
        vec3 across = on_end ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec2 f = on_under ? p.xz : vec2(dot(p, across), -p.y);
        float turns = floor(h1 * 4.0);
        vec2 rot = turns < 0.5 ? vec2(1.0, 0.0) : turns < 1.5 ? vec2(0.0, 1.0) : turns < 2.5 ? vec2(-1.0, 0.0) : vec2(0.0, -1.0);
        vec2 suv = mat2(rot.x, rot.y, -rot.y, rot.x) * f / STONE_REPEAT_M + vec2(h2, h3) * 7.31 + 0.37;
        vec3 sc = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(mat_diff_tex, material_smp), suv).rgb;
        vec3 sa = texture(sampler2D(mat_arm_tex, material_smp), suv).rgb;
        vec3 sn = texture(sampler2D(mat_nor_tex, material_smp), suv).xyz * 2.0 - 1.0;
        albedo = stone_albedo(sc, s, h2, h3);
        roughness = mix(sa.g, 0.9, 0.5);
        ao = sa.r;
        vec3 tu = on_under ? vec3(1.0, 0.0, 0.0) : across, tv = on_under ? vec3(0.0, 0.0, 1.0) : -up;
        n = mapped_normal(sn * vec3(1.4, 1.4, 1.0), ng, tu, tv);
        /* The split's facets and its pits. */
        float fa = wind_noise(f * 16.0 + h0 * 40.0), fb = wind_noise(f * 16.0 + 23.0 + h1 * 40.0);
        n = normalize(n + 0.3 * (tu * (fa - 0.5) - tv * (fb - 0.5)));
        float pit = smoothstep(0.7, 0.85, wind_noise(f * 45.0 + h2 * 30.0));
        albedo *= 1.0 - 0.15 * pit;
        ao *= 1.0 - 0.25 * pit;
        float depth = s.sett > 0.5 ? section.y : section.x;
        if (on_under) {
            albedo *= 0.8;
        } else {
            /* Damper and darker low down, where it stands in the soil's breath. */
            albedo *= mix(1.0, 0.85, smoothstep(0.4, 1.0, -p.y / depth));
            /* Its arrises rounded off: the top's, the bottom's. */
            float top_arris = 1.0 - smoothstep(0.0, BEVEL_M, -p.y), bottom_arris = 1.0 - smoothstep(0.0, BEVEL_M, depth + p.y);
            n = normalize(n + up * 0.9 * top_arris - up * 0.9 * bottom_arris);
            albedo *= 1.0 - 0.15 * bottom_arris;
        }
        /* On a side with joints, f is (p.x, -p.y). Use that chart for the
           whole derivative quad before selecting the side and the joint. */
        vec2 joint_uv = vec2(p.x, -p.y) / 0.6;
        vec2 joint_dx = dFdx(joint_uv), joint_dy = dFdy(joint_uv);
        if (!on_end && !on_under) {
            /* The joint to the next stone, chipped as on the top and recessed:
               dark, with moss in its top as there. */
            float joint = mix(JOINT_M.x, JOINT_M.y, h0);
            /* Only between stones: the path's outer ends meet the lawn. */
            float left = s.lo.x > path.x + 0.001 ? q.x - s.lo.x : 1.0, right = s.hi.x < path.y - 0.001 ? s.hi.x - q.x : 1.0;
            vec2 chip = vec2(q.x, q.y - p.y);
            float sd = 0.5 * joint - min(left, right) + 0.004 * (wind_noise(chip * 28.0 + h0 * 50.0) - 0.5) +
                       0.003 * smoothstep(0.7, 0.9, wind_noise(chip * 9.0 + h1 * 40.0));
            float bevel = 1.0 - smoothstep(0.0, BEVEL_M, -sd);
            n = normalize(n + across * (left < right ? -1.0 : 1.0) * 0.9 * bevel);
            albedo *= 1.0 - 0.22 * bevel;
            float in_joint = smoothstep(-0.0008, 0.0008, sd);
            vec3 lawn = LINEAR_SRGB_TO_LINEAR_REC2020 * textureGrad(sampler2D(lawn_diff_tex, material_smp), joint_uv, joint_dx, joint_dy).rgb;
            float mossy = (1.0 - smoothstep(0.008, 0.025, -p.y + 0.01 * wind_noise(vec2(q.x * 40.0, 1.0)))) *
                          smoothstep(0.3, 0.6, wind_noise(q * 5.0 + 3.0));
            /* sRGB 0.22, 0.20, 0.16 and 0.30, 0.42, 0.18, as the top's joints */
            vec3 joint_c = mix(lawn * vec3(0.210816, 0.200927, 0.164504), lawn * vec3(0.334316, 0.408981, 0.203090), mossy);
            albedo = mix(albedo, joint_c, in_joint);
            n = normalize(mix(n, ng, in_joint));
            ao = mix(ao, mix(0.55, 0.85, mossy), in_joint);
            roughness = mix(roughness, 0.95, in_joint);
        }
        sky = v_sky_param.x;
    } else if (material == MAT_WOOD) {
        /* Oiled oak, u along the grain; each slat its own; end grain darker. */
        vec2 uv = vec2(v_uv.y, v_uv.x) / WOOD_REPEAT_M + vec2(param * 3.1, param * 7.3);
        vec3 tex = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(mat_diff_tex, material_smp), uv).rgb;
        vec3 arm = texture(sampler2D(mat_arm_tex, material_smp), uv).rgb;
        vec3 nm = texture(sampler2D(mat_nor_tex, material_smp), uv).xyz * 2.0 - 1.0;
        /* Weathered: the scan's grain at two thirds of its contrast. */
        albedo = mix(vec3(1.0), tex / WOOD_TEX_MEAN, 0.65) * WOOD_ALBEDO * (0.9 + 0.2 * param);
        roughness = 0.5 + 0.1 * (arm.g - 0.5);
        vec3 grain = abs(ng.z) > 0.7 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);
        vec3 across = normalize(cross(ng, grain));
        n = normalize(ng + 0.4 * (across * nm.x - grain * nm.y));
        albedo *= abs(ng.z) > 0.7 ? 0.55 : 1.0;
    } else if (material == MAT_IRON) {
        /* Black satin paint, a faint orange peel, dust where it faces up. */
        vec3 peel = vec3(wind_noise(p.xy * 900.0), wind_noise(p.yz * 900.0 + 3.0), wind_noise(p.zx * 900.0 + 7.0)) - 0.5;
        n = normalize(ng + 0.04 * peel);
        albedo = mix(IRON_ALBEDO, vec3(0.151249, 0.141041, 0.113460), smoothstep(0.6, 1.0, ng.y) * 0.35); /* sRGB 0.16, 0.14, 0.11 */
        roughness = 0.35;
    } else if (material == MAT_FOLIAGE) {
        /* The inner foliage, seen through the openings: the kind's own leaf
           colour (plants.c), as leaves LEAF_CELL_M across on the plane the
           surface faces most, each lit its own way, dark gaps between. */
        /* sRGB 0.095, 0.189, 0.054 and 0.108, 0.216, 0.06 */
        vec3 leaf = param < 1.0 / 3.0 ? vec3(0.124177, 0.180971, 0.066554) : vec3(0.141484, 0.206765, 0.074517);
        vec3 a = abs(ng);
        bool on_x = a.x > max(a.y, a.z), on_y = !on_x && a.y > a.z;
        vec3 t1 = on_x ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0), t2 = on_y ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        /* The viburnum's leaves are three times the box's and the azalea's. */
        float cell = param > 1.0 / 3.0 && param < 2.0 / 3.0 ? 3.0 * LEAF_CELL_M : LEAF_CELL_M;
        leaf_hit h = leaf_pattern(vec2(dot(p, t1), dot(p, t2)) / cell + param * 37.0);
        ivec2 id = ivec2(h.cell);
        float h0 = wind_hash(id + ivec2(401, 7)), h1 = wind_hash(id + ivec2(23, 409)), h2 = wind_hash(id + ivec2(811, 3));
        /* A leaf: an ellipse round its point, cut where it meets the next. */
        float on_leaf = smoothstep(0.03, 0.08, h.d2 - h.d1) * (1.0 - smoothstep(0.50, 0.58, h.d1));
        /* One leaf in five lies deeper, in the shade of the others. */
        float deep = h2 < 0.2 ? 0.3 : 1.0;
        /* Some leaves in a fleck of sun; none in the gaps, which are depth. */
        fleck = mix(0.1, 1.0, step(0.5, wind_hash(id + ivec2(5, 613)))) * on_leaf;
        sky *= mix(0.3, 1.0, on_leaf);
        crown *= mix(0.3, 1.0, on_leaf);
        albedo = leaf * mix(0.10, (0.6 + 0.5 * h0) * (1.0 - 0.5 * h.d1) * deep, on_leaf);
        n = normalize(ng + 0.8 * (t1 * (h0 - 0.5) + t2 * (h1 - 0.5)));
        roughness = 0.7;
    } else if (material == MAT_STEM) {
        vec2 uv = v_uv / BARK_REPEAT_M + param * 5.0;
        albedo = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(mat_diff_tex, material_smp), uv).rgb * 0.45;
        roughness = texture(sampler2D(mat_arm_tex, material_smp), uv).g;
    }

    frame_light f = frame_table();
    vec3 n_light = dot(ng, sun.xyz) >= 0.0 ? ng : -ng;
    float lit = has_direct_sun(f) ? sun_share(p, n_light, false, 0.0, p.y, sun.xyz, ground, seat_u, seat_v, seat,
                                             prop_view_proj, prop_map) : 0.0;
    if (material == MAT_FOLIAGE)
        lit *= fleck; /* the sun stopped by the leaves above, or not */
    frag = vec4(opaque(f, p, n, albedo, roughness, ao, lit, sky, crown), 0.0);
    if (material == MAT_FOLIAGE) { /* inside the shrub, as its deep leaves */
        frag.rgb += albedo / SKY_PI * SHRUB_INNER * f.e_sun * f.exposure;
    }
    sky_mask = 0.0;
}
@end

@program garden_solid garden_vs garden_solid_fs

/* ---- plants ------------------------------------------------------------------ */

@vs garden_plant_vs
@include_block garden_vs_uniforms
@include_block wind_constants
@include_block wind
@include_block wind_field
@include_block plant_pose
@include_block element_fade

layout(location=0) in vec3 position;  /* unit-size local frame */
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 inst_pos;  /* xyz rest position, w: size */
layout(location=4) in vec4 inst_quat;
layout(location=5) in vec3 inst_data; /* seed, sky, sway */
layout(location=6) in vec4 inst_color; /* sRGB-encoded albedo */

layout(location=0) out vec3 v_world;
layout(location=1) out vec3 v_normal;
layout(location=2) out vec2 v_uv;
layout(location=3) out vec3 v_color;
layout(location=4) out vec4 v_data; /* seed, sky, size, wide_or_floret */

const float BLADE_WIDEST = 0.034;   /* the blade mesh's widest, in lengths (garden_blade_mesh) */
const float BLADE_MIN_PX = 1.2;

void main() {
    float dist = length(inst_pos.xyz - eye.xyz);
    vec3 local = wind.z == KIND_SHOOT ? position : element_faded(position, uv, dist * eye.w, wind.z == KIND_LEAF);
    /* A blade: the share of it drawn wider than itself; a petal: 1 on a floret. */
    float wide_or_floret = 0.0;
    if (wind.z == KIND_BLADE) {
        /* Its own width (garden_instance_t's colour a); no thinner than
           BLADE_MIN_PX pixels; the wider it has to be drawn, the more its
           normal turns to the ground's, so a far lawn is calm. */
        float own = inst_color.a * 3.0;
        float widen = max(1.0, BLADE_MIN_PX * eye.w * dist / (BLADE_WIDEST * own * inst_pos.w));
        local.x *= own * widen;
        wide_or_floret = 1.0 - 1.0 / widen;
    }
    if (wind.z == KIND_LEAF && inst_color.a < 0.99) /* a broader leaf: its breadth over the mesh's, colour a times 2 */
        local.x *= 2.0 * inst_color.a;
    vec3 drift;
    vec3 offset = plant_offset(local, uv, inst_pos, inst_quat, inst_data, wind, drift);
    v_world = (inst_pos.xyz + offset) + drift;
    v_normal = rotate(inst_quat, normal);
    v_uv = uv;
    v_color = inst_color.rgb;
    if (wind.z == KIND_PETAL) /* a viburnum's floret (world/garden.h): colour a GARDEN_FLORET_ALPHA */
        wide_or_floret = inst_color.a < 0.75 ? 1.0 : 0.0;
    v_data = vec4(inst_data.x, inst_data.y, inst_pos.w, wide_or_floret);
    gl_Position = view_proj * vec4(((inst_pos.xyz - eye.xyz) + offset) + drift, 1.0);
}
@end

@fs garden_plant_fs
@include_block sky_view_map
@include_block garden_fs_uniforms
@include_block garden_light_textures
@include_block garden_raised_textures
@include_block sun_map_lookup
@include_block lighting
@include_block sun_share
@include_block garden_shading
@include_block element_cover

layout(location=0) in vec3 v_world;
layout(location=1) in vec3 v_normal;
layout(location=2) in vec2 v_uv;
layout(location=3) in vec3 v_color;
layout(location=4) in vec4 v_data;
layout(location=0) out vec4 frag;
layout(location=1) out float sky_mask;

const float KIND_BLADE = 0.0, KIND_LEAF = 1.0, KIND_FLOWER = 2.0, KIND_FROND = 3.0; /* garden_kind_t */
const float LAWN_COVER = 0.55;
const vec3  FLOWER_CENTRE = vec3(0.467769, 0.537977, 0.145343); /* sRGB 0.45, 0.55, 0.10; yellow-green, fading out */
const vec3  FILAMENT      = vec3(0.827128, 0.819005, 0.578681); /* sRGB 0.85, 0.82, 0.55 */
const vec3  ANTHER        = vec3(0.739614, 0.629416, 0.113281); /* sRGB 0.85, 0.62, 0.05 */
const vec3  CALYX         = vec3(0.143311, 0.192768, 0.064349); /* sRGB 0.12, 0.20, 0.05 */
const vec3  STALK         = vec3(0.162878, 0.212654, 0.075393); /* sRGB 0.14, 0.22, 0.06 */

/* garden_frond_cover (world/plants.c), step for step: 1 on the frond. The
   two must change together. */
float frond_cover(vec2 uv) {
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return 0.0;
    float a = abs(2.0 * uv.x - 1.0), envelope = pow(4.0 * uv.y * (1.0 - uv.y), 0.4);
    if (a <= 0.018) return 1.0;
    if (a >= envelope) return 0.0;
    float t = a / envelope, phase = 32.0 * uv.y - 0.65 * t;
    /* Each pinna lobed along its length: seven rounded teeth. */
    return abs(phase - floor(phase) - 0.5) < 0.40 * sin(SKY_PI * t) * (0.72 + 0.28 * abs(sin(7.0 * SKY_PI * t))) ? 1.0 : 0.0;
}

void main() {
    /* Before any branch or discard: derivatives need uniform control flow. */
    vec3 nd = normalize(v_normal);
    vec3 dndx = dFdx(nd), dndy = dFdy(nd);
    /* The surface's frame along uv (Schueler 2013), for a leaf's curvature. */
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
    vec3 dp2perp = cross(dp2, nd), dp1perp = cross(nd, dp1);
    vec3 tu = dp2perp * duv1.x + dp1perp * duv2.x, tv = dp2perp * duv1.y + dp1perp * duv2.y;
    float frame_scale = inversesqrt(max(max(dot(tu, tu), dot(tv, tv)), 1.0e-30));
    float kind = sun.w;
    vec2 uv = v_uv;
    /* A disc flower (one triangle, uv its local xz less 10 along x,
       world/tree_mesh.h): from here on the covering petal's uv, or none;
       only its covered samples are kept (flower_disc_samples). */
    gl_SampleMask[0] = -1;
    if (uv.x < -5.0) {
        vec2 petal;
        int samples = flower_disc_samples(uv + vec2(10.0, 0.0), duv1, duv2, petal);
        gl_SampleMask[0] = samples;
        uv = samples != 0 ? petal : vec2(-1.0);
    }
    float t = clamp(uv.y, 0.0, 1.0);
    vec3 c = LINEAR_SRGB_TO_LINEAR_REC2020 * srgb_decode(v_color);
    float seed = v_data.x;
    float covered = 1.0, refl = 0.65, trans = 0.35, rough = 0.45, sky_root = 1.0, sun_root = 1.0;
    float back_light = 1.0, curl = 0.0;
    if (kind == KIND_BLADE) {
        /* Paler and yellower at the root, its own colour from a third up, a
           lighter tip; the blades around shade its lower part. */
        /* Moss-short blades (the trunk's foot) are an even green, without the
           lighter tip. */
        float tall = smoothstep(0.05, 0.10, v_data.z);
        /* sRGB 1.05, 1.05, 0.85 and 1.10, 1.25, 0.85 */
        c = mix(c * vec3(1.041337, 1.047728, 0.870881), c, smoothstep(0.0, 0.33, t)) *
            mix(vec3(1.0), vec3(1.138564, 1.235090, 0.889303), smoothstep(0.6, 1.0, t) * tall);
        refl = 0.50; trans = 0.65; rough = 0.60;
        sky_root = mix(0.4, 1.0, t);
        sun_root = mix(0.5, 1.0, smoothstep(0.0, 0.8, t));
    } else if (kind == KIND_LEAF) {
        if (uv.x > 3.5) {
            c = STALK;
        } else {
            covered = leaf_cover(uv);
            c *= 1.0 + 0.30 * step(abs(uv.x - 0.5), 0.025);
        }
        refl = 0.60; trans = 0.45; rough = 0.42; curl = 1.4; /* broad highlights on shrub leaves */
        back_light = 1.15; /* the underside is lighter */
    } else if (kind == KIND_FLOWER) {
        if (uv.x > 3.5) {
            covered = calyx_cover(uv);
            c = mix(CALYX, STALK, smoothstep(0.05, 0.35, abs(uv.y)));
        } else if (uv.x > 1.5) {
            vec2 st = stamens(fract(uv.x - 2.0 + fract(seed * 3.7)), uv.y, v_data.z);
            covered = st.x;
            c = mix(FILAMENT, ANTHER, st.y);
        } else {
            covered = petal_cover(uv);
            c = mix(FLOWER_CENTRE, c, smoothstep(0.04, 0.22, uv.y));
        }
        refl = 0.70; trans = 0.30;
    } else if (kind == KIND_FROND) {
        covered = frond_cover(uv);
        c *= abs(2.0 * uv.x - 1.0) <= 0.018 ? 0.55 : 1.0; /* the rachis */
        refl = 0.60; trans = 0.35; rough = 0.40; curl = 0.6;
    } else if (kind == 6.0) { /* florets over a pale green receptacle */
        c = uv.x > 3.5 ? STALK : mix(mix(CALYX, c, 0.4), c, uv.y);
        refl = 0.7; trans = 0.3; rough = 0.6;
    } else if (kind == 5.0) { /* a shrub shoot, in its own bark colour */
        refl = 0.9; trans = 0.02; rough = 0.7;
    } else if (v_data.w > 0.5) {
        /* A viburnum's floret: the quad cut to a five-lobed corolla round
           its middle, with a pale yellow eye. */
        const vec3 FLORET_EYE = vec3(0.789943, 0.749771, 0.315557); /* sRGB 0.93, 0.88, 0.55 */
        vec2 q = vec2(2.0 * uv.x - 1.0, 2.2 * uv.y - 1.1);
        float r = length(q), lobes = 0.50 + 0.50 * pow(abs(cos(2.5 * atan(q.y, q.x))), 0.6);
        covered = step(r, 0.95 * lobes);
        c = mix(FLORET_EYE, c, smoothstep(0.16, 0.26, r));
        refl = 0.70; trans = 0.30; rough = 0.6;
    } else {
        covered = petal_cover(uv);
        refl = 0.70; trans = 0.30; rough = 0.6;
        back_light = 1.1; /* the underside paler */
    }
    if (covered < 0.5) discard;

    /* A leaf or a pinna is not flat: it rounds off across and arches along. */
    vec3 curved = normalize(nd + frame_scale * curl * ((uv.x - 0.5) * tu * 1.2 + (uv.y - 0.55) * tv * 0.4));
    vec3 n = gl_FrontFacing ? curved : -curved; /* towards the viewer */
    /* A blade's two halves are not hard facets: soften them towards the
       ground's normal, fully where it is drawn wider than itself. */
    if (kind == KIND_BLADE)
        n = normalize(mix(n, vec3(0.0, 1.0, 0.0), max(v_data.w, 0.35)));
    float roughness = filtered_roughness(rough, dndx, dndy);
    vec3 l = sun.xyz;
    float nl = dot(n, l);
    bool lying = eye.w > 0.5;
    vec3 n_share = lying ? vec3(0.0, 1.0, 0.0) : (nl >= 0.0 ? n : -n);
    vec4 cover = cover_at(v_world);
    /* A petal on the path or the gravel takes the hard ground's rule. */
    float hard = kind == 4.0 && lying ? max(step(path.x, v_world.x) * step(v_world.x, path.y),
                                   smoothstep(0.4, 0.6, cover.r)) : 0.0;
    frame_light f = frame_table();
    float vis = has_direct_sun(f) ? sun_share(v_world, n_share, lying, hard, flat_height(v_world), l, ground,
                                             seat_u, seat_v, seat, prop_view_proj, prop_map) * sun_root : 0.0;
    float sky = v_data.y * (lying ? cover.b : sky_around(v_world)) * sky_root, crown = v_data.y * cover.a * sky_root;
    vec3 v = normalize(eye.xyz - v_world);
    /* Thin and two-sided: reflects on the side it is seen from, transmits
       from the other. Seen from below, a leaf or a petal shows its paler side. */
    vec3 cs = gl_FrontFacing ? c : c * back_light;
    /* Light bouncing between leaves and blades lifts the shaded ones. */
    vec3 ambient_sky = multibounce(sky, cs);
    /* Inside a shrub (its own sky share below one), a direction its foliage
       blocks sees sunlit leaves, not black. */
    vec3 inner = kind == KIND_LEAF || kind == KIND_FLOWER ? SHRUB_INNER * f.e_sun * (1.0 - v_data.y) : vec3(0.0);
    if (lying) /* blades and petals under a shrub, as the ground there */
        inner += UNDER_FILL * f.e_sun * clamp(1.0 - cover.b - cover.a, 0.0, 1.0) * sky_root;
    vec3 front = f.e_sun * max(nl, 0.0) * vis + (sky_light(f, n) + ground_light(f, n, l)) * ambient_sky + crown_light(f, n) * crown + inner;
    vec3 back = f.e_sun * max(-nl, 0.0) * vis + (sky_light(f, -n) + ground_light(f, -n, l)) * ambient_sky + crown_light(f, -n) * crown + inner;
    /* Light through a thin green blade or leaf comes out more saturated
       than light off it (it crosses the chlorophyll twice as far). */
    vec3 cs_through = kind < 1.5 || kind == 3.0 ? cs * vec3(0.873051, 1.115544, 0.606086) /* sRGB 0.75, 1.15, 0.55 */ : cs;
    vec3 e = refl * cs * front + trans * cs_through * back;
    /* A soft, broad sheen only: no white half-leaves or chalky blades. */
    float sheen = kind == KIND_FLOWER || kind == 4.0 ? 1.0 : 0.4;
    vec3 radiance = e / SKY_PI + f.e_sun * ggx_lobe(n, v, l, max(roughness, 0.5), 0.04) * vis * sheen;
    /* A blade drawn wider than itself stands for the blades and the gaps
       round it: give it their mean, which near views show at about
       LAWN_COVER of an open, sun-facing blade (measured, 0.08 against 0.15). */
    if (kind == KIND_BLADE)
        radiance *= mix(1.0, LAWN_COVER, v_data.w);
    frag = vec4(radiance * f.exposure, 0.0);
    sky_mask = 0.0;
}
@end

@program garden_plant garden_plant_vs garden_plant_fs

/* ---- casts: onto a shadow receiver and into the garden sun shadow map --------------------- */

@vs cast_static_vs
@include_block cast_vs
layout(location=0) in vec3 position;
layout(location=0) out float above;

void main() {
    gl_Position = cast_clip(position, above);
}
@end

@vs cast_plant_vs
@include_block cast_vs
@include_block wind_constants
@include_block wind
@include_block wind_field
@include_block plant_pose
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 inst_pos;
layout(location=3) in vec4 inst_quat;
layout(location=4) in vec3 inst_data;
layout(location=0) out float above;

void main() {
    gl_Position = cast_clip(plant_world(position, uv, inst_pos, inst_quat, inst_data, wind), above);
}
@end

@program cast_static cast_static_vs cast_once_fs
@program cast_plant cast_plant_vs cast_once_fs

@vs sun_map_static_vs
@include_block sun_map_vs_uniforms
layout(location=0) in vec3 position;

void main() {
    gl_Position = sun_view_proj * vec4(position, 1.0);
}
@end

@vs sun_map_plant_vs
@include_block sun_map_vs_uniforms
@include_block wind_constants
@include_block wind
@include_block wind_field
@include_block plant_pose
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 inst_pos;
layout(location=3) in vec4 inst_quat;
layout(location=4) in vec3 inst_data;

void main() {
    gl_Position = sun_view_proj * vec4(plant_world(position, uv, inst_pos, inst_quat, inst_data, wind), 1.0);
}
@end

@program sun_map_static sun_map_static_vs sun_map_fs
@program sun_map_plant sun_map_plant_vs sun_map_fs
