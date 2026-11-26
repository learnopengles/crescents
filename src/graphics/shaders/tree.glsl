/* The cherry tree (see graphics/tree.c): the wood as one indexed mesh, the
   flowers, buds and leaves as instances of one small mesh each
   (world/tree_mesh.h), posed by the same wind functions as their shadows
   (wind.glsl) from the pose texture the wind_pose pass draws each windy
   frame; its casts onto the shadow receivers (cast.glsl) and into the sun
   map (sun_map.glsl).

   The frame table supplies illuminance in klx. Surfaces write radiance after
   exposure, with zero alpha so a branch in front of the sun blocks its glare. */

@ctype mat4 fmat4
@include fullscreen.glsl
@include wind.glsl
@include sky_common.glsl
@include sun_map.glsl
@include cast.glsl
@include lighting.glsl
@include element.glsl

/* ---- materials and lighting constants (colours linear Rec.2020, each the
   conversion of the linear sRGB value beside it) ------------------------- */

@block tree_constants
/* Sunlight scattered many times inside the crown, reaching a point d metres
   behind the first occluder along the sun: DEEP_GAIN e_sun exp(-DEEP_K d),
   red surviving deepest, times the share of the horizon that is blossom
   (1 - side): nothing scatters round the bare trunk. DEEP_K is per sRGB
   channel, not a colour: deep_light applies it in sRGB primaries. It is
   0.46 per metre of gaps plus 1.4 petals a metre, each passing on R + T of
   the light on it: 0.84, 0.34, 0.43 for the mean petal (the split between
   gaps and petals comes from a fit to a paler petal's 0.66, 1.41, 1.26).
   DEEP_GAIN: what the sunlit petals pass inwards is mostly what they
   transmit, THIN_TRANSMIT c^2 = 0.08 of the light on them for a petal of
   luminous albedo 0.52, seen over about half of an inner point's
   hemisphere, plus a little reflected on from deeper petals. (0.25 lit the
   lee side and the inside nearly as brightly as the sunlit side. The
   crown's cluster-scale contrast at 12 m, std / mean of the luminance
   blurred to 0.1 m, is 0.24: 0.20 with the paler petal and 0.12, 0.22 in
   docs/reference_diorama.webp.) */
const float DEEP_GAIN      = 0.085;
const vec3  DEEP_K         = vec3(0.71, 1.95, 1.65); /* per metre */
/* The cosine-weighted share of a surface's hemisphere that sees the upper
   sky: SKY_SHARE_UP facing up, SKY_SHARE_SIDE facing sideways, 0 facing
   down, linear in n.y between; the rest sees the horizon band and below. */
const float SKY_SHARE_UP   = 0.75;
const float SKY_SHARE_SIDE = 0.195;
const vec3  PETAL_BASE     = vec3(0.504429, 0.198790, 0.285279); /* sRGB 0.700, 0.160, 0.290; at uv.y = 0 */
const vec3  PETAL_TIP      = vec3(0.721326, 0.444880, 0.498635); /* sRGB 0.900, 0.410, 0.500; from uv.y = PETAL_TIP_V */
const float PETAL_TIP_V    = 0.55;
const vec3  PETAL_PALE     = vec3(0.873920, 0.755079, 0.788222); /* sRGB 0.950, 0.740, 0.790; a third of the flowers lean to it */
const float PETAL_PALE_MIX = 0.45;
const float PETAL_LIGHTNESS = 0.08; /* +- per flower */
const float PETAL_VEINS    = 9.0;   /* across a petal */
const float PETAL_VEIN_DARK = 0.06;
const vec3  FLOWER_CENTRE  = vec3(0.342868, 0.078260, 0.114500); /* sRGB 0.515, 0.045, 0.114; at the petal's base, fading out */
const vec2  FLOWER_CENTRE_V = vec2(0.04, 0.24); /* between these uv.y */
const vec3  FILAMENT       = vec3(0.828042, 0.695658, 0.715989); /* sRGB 0.914, 0.679, 0.716 */
const vec3  ANTHER         = vec3(0.644329, 0.525367, 0.112213); /* sRGB 0.753, 0.514, 0.061 */
const vec3  CALYX          = vec3(0.181147, 0.059994, 0.048557); /* sRGB 0.262, 0.045, 0.045 */
const vec3  STALK          = vec3(0.163868, 0.115537, 0.057740); /* sRGB 0.200, 0.110, 0.050 */
const vec3  BUD            = vec3(0.474027, 0.154494, 0.237897); /* sRGB 0.679, 0.114, 0.242 */
const vec3  BUD_TIP        = vec3(0.574652, 0.298061, 0.371322); /* sRGB 0.752, 0.263, 0.375 */
const vec3  LEAF           = vec3(0.233832, 0.207121, 0.062639); /* sRGB 0.262, 0.205, 0.045 */
const float LEAF_MIDRIB    = 0.025; /* the paler midrib's half-width in uv.x */
const float LEAF_MIDRIB_LIGHT = 0.35;
const vec3  TWIG_ALBEDO    = vec3(0.073677, 0.038297, 0.025198); /* sRGB 0.098, 0.034, 0.023 */
const float TWIG_ROUGHNESS = 0.35;
const vec3  MOSS           = vec3(0.081985, 0.103274, 0.030263); /* sRGB 0.30, 0.36, 0.16 */
const float MOSS_M         = 0.10; /* moss on the trunk's foot fades out this far above the ground */
const vec2  BARK_RADIUS_M  = vec2(0.008, 0.03); /* twig colour below, textured bark above */
const float THIN_REFLECT   = 0.70; /* R = THIN_REFLECT c, T = THIN_TRANSMIT c^2 */
const float THIN_TRANSMIT  = 0.30;
const float THIN_ROUGHNESS = 0.45;
const float SPECULAR_F0    = 0.04;
@end

@block tree_vs_uniforms
layout(binding=0) uniform tree_vs_params {
    mat4 view_proj; /* projects positions relative to eye.xyz */
    vec4 wind; /* x: time in seconds, y: strength 0..1, z: kind (as wind_pose) */
    vec4 eye;  /* xyz: the camera */
};
@end

/* The pose texture (see wind.glsl), for every vertex stage in this file. */
@block tree_pose_textures
@image_sample_type pose_tex unfilterable_float
@sampler_type pose_smp nonfiltering
layout(binding=5) uniform texture2D pose_tex;
layout(binding=3) uniform sampler pose_smp;
@end

@vs tree_wood_vs
@include_block tree_pose_textures
@include_block wind_pose
@include_block tree_vs_uniforms

layout(location=0) in vec3 position; /* rest pose */
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 wood;     /* x: branch, y: u, z: sky, w: radius */
layout(location=4) in vec2 wood_side; /* side, soil (tree_mesh.h) */

layout(location=0) out vec3 v_world;
layout(location=1) out vec3 v_normal;
layout(location=2) out vec2 v_uv;
layout(location=3) out vec4 v_sky_radius_side;

void main() {
    float gust;
    vec3 offset = tree_offset(wood.x, wood.y, gust);
    v_world = position + offset;
    v_normal = normal;
    v_uv = uv;
    v_sky_radius_side = vec4(wood.zw, wood_side);
    gl_Position = view_proj * vec4((position - eye.xyz) + offset, 1.0);
}
@end

@vs tree_element_vs
@include_block tree_pose_textures
@include_block wind_pose
@include_block tree_vs_uniforms
@include_block tree_constants
@include_block element_fade

layout(location=0) in vec3 position;     /* unit-size local frame */
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 inst_pos;     /* xyz rest position, w: size */
layout(location=4) in vec4 inst_quat;    /* local to world, xyzw */
layout(location=5) in vec4 inst_data;    /* x: branch, y: attach_u, z: seed, w: sky */
layout(location=6) in float inst_side;

layout(location=0) out vec3 v_world;
layout(location=1) out vec3 v_normal;
layout(location=2) out vec2 v_uv;
layout(location=3) out vec4 v_seed_sky_size_side;

void main() {
    /* A narrowing pedicel keeps both joints in place until it is subpixel. */
    vec3 local = element_faded(position, uv, length(inst_pos.xyz - eye.xyz) * eye.w, wind.z == 1.0);
    tree_pose_t pose = tree_element_pose(inst_data, wind);
    vec3 offset = tree_element_offset(local, inst_pos, inst_quat, pose, wind);
    v_world = (inst_pos.xyz + offset) + pose.offset;
    v_normal = rotate(inst_quat, rotate(pose.flutter, normal));
    v_uv = uv;
    v_seed_sky_size_side = vec4(inst_data.z, inst_data.w, inst_pos.w, inst_side);
    gl_Position = view_proj * vec4(((inst_pos.xyz - eye.xyz) + offset) + pose.offset, 1.0);
}
@end

/* ---- shading ------------------------------------------------------------- */

@block tree_fs_common
layout(binding=1) uniform tree_fs_params {
    mat4 sun_view_proj; /* world to the sun shadow map's clip space */
    vec4 sun;           /* xyz: unit direction to the sun, w: kind (0 flower, 1 leaf, 2 bud) */
    vec4 eye;           /* xyz: the camera */
    vec4 sun_map;       /* see sun_visibility */
    vec4 sun_depth;     /* x: metres per unit of the map's depth, zero without direct light */
};
@image_sample_type sun_map_tex depth
@sampler_type sun_map_smp comparison
@image_sample_type sun_map_raw_tex unfilterable_float
@sampler_type sun_map_raw_smp nonfiltering
layout(binding=0) uniform texture2D frame_tex;   /* sky table 5 */
layout(binding=1) uniform texture2D sun_map_tex;
layout(binding=6) uniform texture2D sun_map_raw_tex; /* the same map, read plainly */
layout(binding=0) uniform sampler frame_smp;
layout(binding=1) uniform sampler sun_map_smp;
layout(binding=4) uniform sampler sun_map_raw_smp;
@include_block sun_map_lookup
@include_block sun_map_depth

@include_block lighting

/* The light scattered through the crown to a point d metres deep; DEEP_K's
   extinction is taken in sRGB primaries, so its colour is as chosen there. */
vec3 deep_light(frame_light f, float d, float side) {
    vec3 through = LINEAR_SRGB_TO_LINEAR_REC2020 * (exp(-DEEP_K * d) * (LINEAR_REC2020_TO_LINEAR_SRGB * f.e_sun));
    return DEEP_GAIN * (1.0 - side) * through;
}

/* Sky and ground light reaching a surface with unit normal n through the
   crown, for albedo c: the upper sky's share of its hemisphere through
   `sky`, the horizon band's and below through `side`. */
vec3 ambient_light(frame_light f, vec3 n, vec3 l, float sky, float side, vec3 c) {
    float top = n.y >= 0.0 ? mix(SKY_SHARE_SIDE, SKY_SHARE_UP, n.y) : SKY_SHARE_SIDE * (1.0 + n.y);
    float v = top * sky + (1.0 - top) * side;
    return sky_light(f, n) * multibounce(v, c) + ground_light(f, n, l) * multibounce(side, c);
}
@end

@fs tree_wood_fs
@include_block sky_view_map
@include_block tree_constants
@include_block wind_constants
@include_block wind_field
@include_block tree_fs_common
layout(binding=2) uniform texture2D bark_diff_tex;
layout(binding=3) uniform texture2D bark_nor_tex;
layout(binding=4) uniform texture2D bark_arm_tex;
layout(binding=2) uniform sampler bark_smp;

layout(location=0) in vec3 v_world;
layout(location=1) in vec3 v_normal;
layout(location=2) in vec2 v_uv;
layout(location=3) in vec4 v_sky_radius_side; /* sky, radius, side, soil */
layout(location=0) out vec4 frag;
layout(location=1) out float sky_mask; /* 0: geometry (the tone map's sky mask) */

void main() {
    /* Every texture and derivative first, in uniform control flow (WGSL). */
    vec3 albedo_map = LINEAR_SRGB_TO_LINEAR_REC2020 * texture(sampler2D(bark_diff_tex, bark_smp), v_uv).rgb;
    vec3 normal_map = texture(sampler2D(bark_nor_tex, bark_smp), v_uv).xyz * 2.0 - 1.0;
    vec3 arm        = texture(sampler2D(bark_arm_tex, bark_smp), v_uv).rgb;
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
    vec3 ng = normalize(v_normal);
    vec3 l = sun.xyz;
    float vis = 0.0, deep = 0.0;
    if (sun_depth.x > 0.0) {
        vec3 map_point = sun_map_point(sun_view_proj, sun_map, v_world, ng);
        vis = sun_visibility_at(map_point, sun_map);
        deep = sun_depth_behind(map_point, sun_map, sun_depth.x);
    }
    frame_light f = frame_table();

    /* The tangent frame from the derivatives (Schueler 2013): T along uv.x
       (round the branch), B along uv.y (along it), as the normal map's x, y. */
    vec3 dp2perp = cross(dp2, ng), dp1perp = cross(ng, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float scale = inversesqrt(max(max(dot(t, t), dot(b, b)), 1.0e-30));
    vec3 mapped = normalize(t * scale * normal_map.x + b * scale * normal_map.y + ng * normal_map.z);

    /* Textured bark on thick wood, smooth glossy twigs below. */
    float bark = smoothstep(BARK_RADIUS_M.x, BARK_RADIUS_M.y, v_sky_radius_side.y);
    vec3 n = normalize(mix(ng, mapped, bark));
    /* The scan as it is: the sunlit trunk reflects 0.09 of the light on it
       (cherry bark 0.09 to 0.13; halved, as it was, 0.065). */
    vec3 albedo = mix(TWIG_ALBEDO, albedo_map, bark);
    /* Moss on the trunk's foot: densest at the ground, in the webs and on
       the roots' upper sides, broken, gone by MOSS_M up. */
    float soil = v_sky_radius_side.w + MOSS_M * 0.5 * (wind_noise(v_world.xz * 23.0 + v_world.y * 9.0) - 0.5);
    float moss = (1.0 - smoothstep(0.0, MOSS_M, soil)) * smoothstep(-0.4, 0.4, n.y + 0.5) *
                 smoothstep(0.30, 0.55, wind_noise(v_world.xz * 11.0 + v_world.y * 5.0));
    albedo = mix(albedo, MOSS * (0.7 + 0.6 * wind_noise(v_world.xz * 40.0)), moss);
    n = normalize(mix(n, ng, moss));
    float roughness = filtered_roughness(mix(mix(TWIG_ROUGHNESS, arm.g, bark), 0.9, moss), dFdx(n), dFdy(n));
    float ao = mix(1.0, arm.r, bark);

    vec3 v = normalize(eye.xyz - v_world);
    vec3 ambient = ambient_light(f, n, l, v_sky_radius_side.x, v_sky_radius_side.z, albedo) * ao;
    vec3 radiance = albedo / SKY_PI * (f.e_sun * max(dot(n, l), 0.0) * vis + ambient + deep_light(f, deep, v_sky_radius_side.z)) +
                    f.e_sun * ggx_lobe(n, v, l, roughness, SPECULAR_F0) * vis;
    frag = vec4(radiance * f.exposure, 0.0);
    sky_mask = 0.0;
}
@end

@fs tree_element_fs
@include_block sky_view_map
@include_block tree_constants
@include_block tree_fs_common
@include_block element_cover

layout(location=0) in vec3 v_world;
layout(location=1) in vec3 v_normal;
layout(location=2) in vec2 v_uv;
layout(location=3) in vec4 v_seed_sky_size_side;
layout(location=0) out vec4 frag;
layout(location=1) out float sky_mask; /* 0: geometry (the tone map's sky mask) */

void main() {
    /* Before any branch or discard: derivatives need uniform control flow. */
    vec3 nd = normalize(v_normal);
    float roughness = filtered_roughness(THIN_ROUGHNESS, dFdx(nd), dFdy(nd));
    vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
    float seed = v_seed_sky_size_side.x, sky = v_seed_sky_size_side.y, size = v_seed_sky_size_side.z;
    float side = v_seed_sky_size_side.w;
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

    vec3 c;
    float covered = 1.0;
    if (uv.x > 3.5) { /* calyx and stalk */
        covered = calyx_cover(uv);
        c = mix(CALYX, STALK, smoothstep(0.05, 0.35, abs(uv.y)));
    } else if (sun.w > 1.5) { /* bud */
        c = mix(CALYX, mix(BUD, BUD_TIP, smoothstep(0.6, 1.0, uv.y)), smoothstep(0.15, 0.4, uv.y)); /* sepals clasp its base */
    } else if (sun.w > 0.5) {
        covered = leaf_cover(uv);
        c = LEAF * (1.0 + LEAF_MIDRIB_LIGHT * step(abs(uv.x - 0.5), LEAF_MIDRIB));
    } else if (uv.x > 1.5) { /* stamens, turned per flower */
        vec2 st = stamens(fract(uv.x - 2.0 + fract(seed * 3.7)), uv.y, size);
        covered = st.x;
        c = mix(FILAMENT, ANTHER, st.y);
    } else { /* petal */
        covered = petal_cover(uv);
        c = mix(PETAL_BASE, PETAL_TIP, smoothstep(0.0, PETAL_TIP_V, uv.y));
        c *= 1.0 - PETAL_VEIN_DARK * pow(1.0 - abs(sin(SKY_PI * PETAL_VEINS * uv.x)), 8.0);
        c = seed < 1.0 / 3.0 ? mix(c, PETAL_PALE, PETAL_PALE_MIX) : c;
        c *= 1.0 + 2.0 * PETAL_LIGHTNESS * (fract(seed * 7.31) - 0.5);
        c = mix(FLOWER_CENTRE, c, smoothstep(FLOWER_CENTRE_V.x, FLOWER_CENTRE_V.y, uv.y));
    }
    if (covered < 0.5) discard; /* before the lighting's lookups */

    vec3 n = nd * (gl_FrontFacing ? 1.0 : -1.0); /* towards the viewer */
    vec3 l = sun.xyz;
    float nl = dot(n, l);
    vec3 n_light = nl >= 0.0 ? n : -n;
    float vis = 0.0, deep = 0.0;
    if (sun_depth.x > 0.0) {
        vec3 map_point = sun_map_point(sun_view_proj, sun_map, v_world, n_light);
        vis = sun_visibility_at(map_point, sun_map);
        deep = sun_depth_behind(map_point, sun_map, sun_depth.x);
    }
    frame_light f = frame_table();
    /* Thin and two-sided: reflects on the side it is seen from, transmits
       from the other, and gathers the sunlight scattered through the crown. */
    vec3 v = normalize(eye.xyz - v_world);
    vec3 front = f.e_sun * max(nl, 0.0) * vis + ambient_light(f, n, l, sky, side, c);
    vec3 back = f.e_sun * max(-nl, 0.0) * vis + ambient_light(f, -n, l, sky, side, c);
    vec3 r = THIN_REFLECT * c, t = THIN_TRANSMIT * c * c;
    vec3 e = r * front + t * back + (r + t) * deep_light(f, deep, side);
    vec3 radiance = e / SKY_PI + f.e_sun * ggx_lobe(n, v, l, roughness, SPECULAR_F0) * vis;
    frag = vec4(radiance * f.exposure, 0.0);
    sky_mask = 0.0;
}
@end

@program tree_wood tree_wood_vs tree_wood_fs
@program tree_element tree_element_vs tree_element_fs

/* ---- casts: onto a shadow receiver (cast.glsl) and into the sun map ------ */

@vs cast_wood_vs
@include_block tree_pose_textures
@include_block wind_pose
@include_block cast_vs

layout(location=0) in vec3 position; /* rest pose */
layout(location=1) in vec4 wood;     /* x: branch, y: u */
layout(location=0) out float above;

void main() {
    gl_Position = cast_clip(tree_wood_world(position, wood), above);
}
@end

@vs cast_element_vs
@include_block tree_pose_textures
@include_block wind_pose
@include_block cast_vs

layout(location=0) in vec3 position;  /* unit-size local frame */
layout(location=1) in vec4 inst_pos;  /* xyz rest position, w: size */
layout(location=2) in vec4 inst_quat; /* local to world, xyzw */
layout(location=3) in vec4 inst_data; /* x: branch, y: attach_u, z: seed */
layout(location=0) out float above;

void main() {
    tree_pose_t pose = tree_element_pose(inst_data, wind);
    gl_Position = cast_clip(tree_element_world(position, inst_pos, inst_quat, pose, wind), above);
}
@end

/* The wood's triangles that stay above the receiver's cut take the plain
   program, the rest cast_fs; every element stays above it (graphics/tree.c). */
@program cast_wood cast_wood_vs cast_fs
@program cast_wood_plain cast_wood_vs cast_plain_fs
@program cast_element cast_element_vs cast_plain_fs

@vs sun_map_wood_vs
@include_block tree_pose_textures
@include_block wind_pose
@include_block sun_map_vs_uniforms

layout(location=0) in vec3 position; /* rest pose */
layout(location=1) in vec4 wood;     /* x: branch, y: u */

void main() {
    gl_Position = sun_view_proj * vec4(tree_wood_world(position, wood), 1.0);
}
@end

@vs sun_map_element_vs
@include_block tree_pose_textures
@include_block wind_pose
@include_block sun_map_vs_uniforms

layout(location=0) in vec3 position;  /* unit-size local frame */
layout(location=1) in vec4 inst_pos;  /* xyz rest position, w: size */
layout(location=2) in vec4 inst_quat; /* local to world, xyzw */
layout(location=3) in vec4 inst_data; /* x: branch, y: attach_u, z: seed */

void main() {
    tree_pose_t pose = tree_element_pose(inst_data, wind);
    gl_Position = sun_view_proj * vec4(tree_element_world(position, inst_pos, inst_quat, pose, wind), 1.0);
}
@end

@program sun_map_wood sun_map_wood_vs sun_map_fs
@program sun_map_element sun_map_element_vs sun_map_fs

/* ---- the wind's pose texture: two texels per branch (see wind.glsl) ------- */

@vs wind_pose_vs
@include_block fullscreen_position
@end

@fs wind_pose_fs
@image_sample_type branch_tex unfilterable_float
@sampler_type branch_smp nonfiltering
layout(binding=0) uniform texture2D branch_tex;
layout(binding=0) uniform sampler branch_smp;
@include_block wind_bend

layout(binding=0) uniform wind_pose_params {
    vec4 wind; /* x: time in seconds, y: strength 0..1 */
};

layout(location=0) out vec4 frag;

/* Texel 0: the base's offset, the sum over its ancestors of each one's tip
   offset times w at the point where the chain attaches to it, and the
   strength times the gust at its base; texel 1: its own tip offset. A twig
   has at most 4 ancestors. */
void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    wind_branch_t br = wind_branch(px.y * WIND_ROW_BRANCHES + (px.x >> 1));
    float t = wind.x, s = wind.y;
    if ((px.x & 1) == 1) {
        frag = vec4(wind_tip(br, t, s), 0.0);
    } else {
        vec3 base = vec3(0.0);
        wind_branch_t child = br;
        for (int i = 0; i < 4; i++) {
            if (child.parent < 0) break;
            wind_branch_t parent = wind_branch(child.parent);
            base += wind_tip(parent, t, s) * wind_w(child.attach_u);
            child = parent;
        }
        frag = vec4(base, s * wind_gust(br.base, t));
    }
}
@end

@program wind_pose wind_pose_vs wind_pose_fs
