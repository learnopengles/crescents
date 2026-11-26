/* The garden's animals (graphics/life.c, world/life.h): bumblebee queens,
   spring azures and fireflies, and the bees' nest entrance. One small mesh
   per kind, in the animal's own frame (metres; +z the head, +y the back),
   drawn instanced: instance i takes its pose from poses[7 i .. 7 i + 6],
   the nest the last. One that sits on something the wind moves moves with
   it, posed by the very function its host's own shader uses (wind.glsl,
   plant_pose.glsl). Lit as the garden is (lighting.glsl), so they darken
   with the eclipse; a firefly's lantern adds its own luminance, kcd/m^2.
   Output: radiance times the exposure, alpha 0 (the glare reads alpha).
   Colours are given sRGB-encoded beside where they are used and decoded and
   converted to linear Rec.2020 here, as the garden's instance colours are. */

@ctype mat4 fmat4
@include wind.glsl
@include plant_pose.glsl
@include sky_common.glsl
@include sun_map.glsl
@include lighting.glsl

/* Parts (the mesh's uv.x: part + 0.9 x a parameter in [0, 1]). */
@block life_parts
const float BEE_HEAD = 0.0, BEE_THORAX = 1.0, BEE_ABDOMEN = 2.0, BEE_LEG = 3.0, BEE_ANTENNA = 4.0;
const float BEE_WING = 5.0, BEE_BLUR = 6.0, BEE_THORAX_HAIR = 7.0, BEE_ABDOMEN_HAIR = 8.0, BEE_EYE = 9.0;
const float FLY_BODY = 10.0, FLY_ANTENNA = 11.0, FLY_FOREWING = 12.0, FLY_HINDWING = 13.0, FLY_LEG = 14.0, FLY_HAIR = 15.0;
const float FF_PRONOTUM = 20.0, FF_ELYTRA = 21.0, FF_ABDOMEN = 22.0, FF_HEAD = 23.0, FF_LEG = 24.0, FF_BLUR = 25.0;
const float FF_LANTERN = 26.0, FF_FLASH = 27.0;
const float NEST = 30.0, NEST_GRASS = 31.0;
/* The butterfly's wing hinge, the body's frame: each wing turns about the
   line x = +-HINGE.x, y = HINGE.y along z. */
const vec2 FLY_HINGE = vec2(0.0007, 0.0009);
@end

@vs life_vs
@include_block life_parts
layout(binding=0) uniform life_vs_params {
    mat4 view_proj; /* projects positions relative to eye.xyz */
    vec4 eye;        /* xyz: the camera; w: the point sources' sigma, radians (gfx_internal.h) */
    vec4 lamp_at;    /* xyz: the lantern's centre, the body's frame, m; w: one scene pixel, radians */
    vec4 lamp_radii; /* xyz: its radii, m; w: its luminance at a flash's peak, kcd/m^2 */
    vec4 first;      /* x: this draw's first pose (an instance offset; sokol takes none here) */
    vec4 wind;       /* x: time in seconds, y: strength 0..1 (the garden's and the tree's) */
    /* (world/life.h LIFE_COUNT + 1) x 7: pos + scale, quat, (wings, lantern, seed, displaying), and
       the host (life_host_t): pos_size, quat, data, (kind, its draw's wind.zw, perched) */
    vec4 poses[168];
};
/* The tree's pose texture (wind.glsl), as the tree's own vertex shaders read it. */
@image_sample_type pose_tex unfilterable_float
@sampler_type pose_smp nonfiltering
layout(binding=4) uniform texture2D pose_tex;
layout(binding=3) uniform sampler pose_smp;
@include_block wind_pose
@include_block wind_field
@include_block plant_pose

const float HOST_PLANT = 1.0, HOST_TREE = 2.0, HOST_WOOD = 3.0; /* world/life.h life_host_kind_t */

layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;

layout(location=0) out vec3 v_world;
layout(location=1) out vec3 v_normal;
layout(location=2) out vec3 v_flat;  /* the mesh's own position, metres */
layout(location=3) out vec2 v_uv;
layout(location=4) flat out vec4 v_anim;  /* the pose's; w: the lantern surface's share of a flash */
layout(location=5) flat out vec4 v_point; /* a flash: xyz relative to the eye, w its illuminance, klx */
layout(location=6) flat out float v_part; /* the triangle's part: uv.x is interpolated, and MSAA's
                                             samples outside a subpixel triangle extrapolate it */

vec3 turn(vec4 q, vec3 v) {
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

/* The host's displacement at a point p in its still pose. */
vec3 host_offset(vec3 p, vec4 pos_size, vec4 quat, vec4 data, vec4 host) {
    if (host.x == HOST_WOOD) {
        float gust;
        return tree_offset(data.x, data.y, gust);
    }
    vec3 rest = p - pos_size.xyz;
    vec3 local = rotate(vec4(-quat.xyz, quat.w), rest) / pos_size.w;
    vec4 w = vec4(wind.xy, host.yz);
    if (host.x == HOST_PLANT) {
        vec3 drift;
        vec3 offset = plant_offset(local, vec2(0.0), pos_size, quat, data.xyz, w, drift);
        return (offset - rest) + drift;
    }
    tree_pose_t pose = tree_element_pose(data, w);
    return (tree_element_offset(local, pos_size, quat, pose, w) - rest) + pose.offset;
}

/* Blend the point source into the emitting mesh over one to three scene pixels. */
float lantern_surface_share(float px) {
    return smoothstep(1.0, 3.0, px);
}

void main() {
    int i = 7 * (gl_InstanceIndex + int(first.x));
    vec4 at = poses[i], q = poses[i + 1], anim = poses[i + 2], host = poses[i + 6];
    /* On a host the wind moves: its motion about the body's centre, an
       offset and a turn (its pose is affine in the point), by `perched`. */
    bool held = wind.y > 0.0 && host.w > 0.0;
    vec3 moved = vec3(0.0);
    mat3 turned = mat3(1.0);
    if (held) {
        vec4 pos_size = poses[i + 3], quat = poses[i + 4], data = poses[i + 5];
        const float STEP_M = 0.1;
        vec3 c = host_offset(at.xyz, pos_size, quat, data, host);
        mat3 m = mat3((host_offset(at.xyz + vec3(STEP_M, 0.0, 0.0), pos_size, quat, data, host) - c) / STEP_M,
                      (host_offset(at.xyz + vec3(0.0, STEP_M, 0.0), pos_size, quat, data, host) - c) / STEP_M,
                      (host_offset(at.xyz + vec3(0.0, 0.0, STEP_M), pos_size, quat, data, host) - c) / STEP_M);
        moved = host.w * c;
        turned += host.w * m;
    }
    float part = floor(uv.x);
    vec3 p = position, n = normal;
    if (part == FLY_FOREWING || part == FLY_HINDWING) {
        /* Closing, the wings also sweep back a little about their base, as
           an azure's do at rest. */
        float side = p.x >= 0.0 ? 1.0 : -1.0;
        float closed = smoothstep(0.7, 1.55, anim.x);
        float sweep = 0.38 * closed;
        float camber = 1.0 - 0.80 * closed;
        p.y = FLY_HINGE.y + (p.y - FLY_HINGE.y) * camber;
        n.xz *= camber;
        vec2 sc = vec2(cos(sweep), sin(sweep));
        n.xz = vec2(n.x * sc.x + side * n.z * sc.y, n.z * sc.x - side * n.x * sc.y);

        vec2 b = vec2(p.x - side * FLY_HINGE.x, p.z);
        p.x = side * FLY_HINGE.x + b.x * sc.x + side * b.y * sc.y;
        p.z = -side * b.x * sc.y + b.y * sc.x;
        /* The wing's angle up from the body's horizontal plane, mirrored. */
        float a = anim.x * side;
        vec2 r = vec2(p.x - side * FLY_HINGE.x, p.y - FLY_HINGE.y);
        vec2 cs = vec2(cos(a), sin(a));
        p.xy = vec2(side * mix(FLY_HINGE.x, 0.00022, closed), FLY_HINGE.y) + vec2(r.x * cs.x - r.y * cs.y, r.x * cs.y + r.y * cs.x);
        n.xy = vec2(n.x * cs.x - n.y * cs.y, n.x * cs.y + n.y * cs.x);
    }
    /* A bee's folded wings at rest, their blur in flight; a firefly's blur
       in flight. Collapsed to a point when not shown. */
    float shown = 1.0;
    if (part == BEE_WING) shown = step(anim.x, 0.5);
    if (part == BEE_BLUR || part == FF_BLUR) shown = step(0.5, anim.x);
    float s = at.w * shown;
    vec3 body = turn(q, p * s);
    vec3 offset = held ? moved + turned * body : body;
    vec3 anchor = at.xyz - eye.xyz;
    vec3 relative = anchor + offset;
    v_world = at.xyz + offset;
    v_normal = held ? turned * turn(q, n) : turn(q, n);
    v_flat = position;
    v_uv = uv;
    if (part == FF_LANTERN && anim.w > 0.5)
        v_uv.x = FF_LANTERN; /* the visible lamp has its ventral colour all round */
    v_part = part;
    v_anim = anim;
    v_point = vec4(0.0);
    if (part <= FLY_HAIR)
        v_point = vec4(turned * turn(q, vec3(0.0, 0.0, 1.0)), 0.0); /* body axis for the coat and wing scales */
    if (part == FF_LANTERN || part == FF_FLASH) {
        /* A flash (world/life.h): the lantern's intensity towards the eye,
           its luminance times its outline seen from there, split by its
           size on screen between its surface and a point source. */
        vec3 lamp = turn(q, lamp_at.xyz * at.w);
        vec3 c = anchor + (held ? moved + turned * lamp : lamp);
        vec3 e = -c;
        float d = max(length(e), 1.0e-4);
        vec3 r = lamp_radii.xyz;
        vec3 sight = e / d;
        if (held) {
            /* Project the same affine pose as the mesh: these transformed
               area normals include the slight scale from blending turns. */
            sight = vec3(dot(cross(turned[1], turned[2]), sight),
                         dot(cross(turned[2], turned[0]), sight),
                         dot(cross(turned[0], turned[1]), sight));
        }
        float outline = 3.14159265 * r.x * r.y * r.z * length(turn(vec4(-q.xyz, q.w), sight) / r);
        v_anim.w = lantern_surface_share(sqrt(outline) / d / lamp_at.w);
        v_point = vec4(c, lamp_radii.w * outline / (d * d) * anim.y * (1.0 - v_anim.w));
        if (part == FF_FLASH) {
            /* Facing the eye, five sigmas wide, a few millimetres in front
               of the lantern (clear of its own body), at its depth. */
            vec3 dir = -e / d;
            vec3 ref = abs(dir.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
            vec3 right = normalize(cross(dir, ref)), up = cross(right, dir);
            float ahead = min(0.006, 0.5 * d);
            float span = 5.0 * eye.w * (d - ahead) * step(1.0e-12, v_point.w * at.w);
            relative = c - dir * ahead + span * (position.x * right + position.y * up);
            v_world = relative; /* the flash fragment shader also works from the eye */
        }
    }
    gl_Position = view_proj * vec4(relative, 1.0);
}
@end

@fs life_fs
@include_block sky_view_map
@include_block life_parts
layout(binding=1) uniform life_fs_params {
    mat4 prop_view_proj; /* the garden sun shadow map, see sun_visibility */
    vec4 sun;            /* xyz: unit direction to the sun's centre */
    vec4 prop_map;
    vec4 ground;         /* x: 1 / the ground's side, y: scale from accumulated shadow to occluded fraction (sun_ground) */
    vec4 eye;            /* w: the point sources' sigma, radians */
    vec4 lantern;        /* rgb: a lantern's colour of unit luminance, linear Rec.2020; w: its luminance at a
                            flash's peak, kcd/m^2 */
};
layout(binding=0) uniform texture2D cover_tex;  /* world/garden.h's cover map */
layout(binding=1) uniform texture2D ground_tex; /* the accumulated shadow on the ground */
layout(binding=2) uniform texture2D frame_tex;  /* sky table 5 */
layout(binding=0) uniform sampler history_smp;  /* linear, clamped */
layout(binding=1) uniform sampler frame_smp;
@image_sample_type sun_map_tex depth
@sampler_type sun_map_smp comparison
layout(binding=3) uniform texture2D sun_map_tex; /* the garden sun shadow map */
layout(binding=2) uniform sampler sun_map_smp;
@include_block sun_map_lookup
@include_block lighting
@include_block sun_ground

vec3 srgb(vec3 c) {
    c = max(c, vec3(0.0)); /* pow of a negative base is NaN, and mix keeps it */
    return LINEAR_SRGB_TO_LINEAR_REC2020 * mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

/* v / |v|, and 0 for a zero vector instead of NaN. */
vec3 unit(vec3 v) {
    return v * inversesqrt(max(dot(v, v), 1.0e-30));
}

/* The normal for a sun lobe, turned to face the eye where the interpolated
   one does not (silhouettes, a subpixel body's samples): ggx_lobe clamps
   n.v at 1e-4 and would otherwise mirror the sun from the far side. */
vec3 lobe_normal(vec3 n, vec3 v) {
    float nv = dot(n, v);
    return nv < 0.01 ? unit(n + (0.01 - nv) * v) : n;
}

float hash3(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

/* Smooth value noise, features one unit across: no texture reads. */
float vnoise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash3(i), hash3(i + vec3(1.0, 0.0, 0.0)), f.x),
                   mix(hash3(i + vec3(0.0, 1.0, 0.0)), hash3(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
               mix(mix(hash3(i + vec3(0.0, 0.0, 1.0)), hash3(i + vec3(1.0, 0.0, 1.0)), f.x),
                   mix(hash3(i + vec3(0.0, 1.0, 1.0)), hash3(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);
}

/* Pile lies in curved meridians, parted by coarser locks. Sample along
   those locks on both the skin and its tufts. The unresolved coat tends
   to its mean; px is the local footprint in millimetres. */
float pile_strand(vec3 mm, float centre_z, float px) {
    if (px >= 0.65)
        return 0.5;
    vec2 radial = mm.xy / max(length(mm.xy), 0.4);
    float z = mm.z - centre_z;
    vec3 comb = vec3(radial * (13.0 + 1.1 * sin(0.58 * z + radial.x)), 1.42 * z);
    float locks = (vnoise(comb) - 0.5) * (1.0 - smoothstep(0.18, 0.65, px));
    float fine = (vnoise(vec3(comb.xy * 2.8 + 0.65 * sin(z * 3.8 + radial.yx * 6.0), comb.z * 3.4) + 3.0) - 0.5) *
                 (1.0 - smoothstep(0.045, 0.145, px));
    return 0.5 + 0.50 * locks + 0.50 * fine;
}

vec3 bee_pile(vec3 mm, bool thorax, float strand, float px) {
    float j = strand - 0.5, soft = 0.19 + 0.60 * px;
    float yellow;
    if (thorax) {
        float disc = length(vec2(mm.x, mm.z - 2.3) * vec2(1.0, 0.88));
        yellow = max(smoothstep(1.15 - soft, 1.6 + soft, disc + j), 1.0 - smoothstep(2.3, 3.1, mm.y));
    } else {
        float t1 = smoothstep(-2.5 - soft, -2.5 + soft, mm.z + 1.3 * j);
        float t2 = length(vec2(mm.x * 0.52, (mm.z + 2.7) * 0.55));
        yellow =
            max(t1, (1.0 - smoothstep(0.85 - soft * 0.3, 1.1 + soft * 0.3, t2 + j * 0.35)) * smoothstep(-0.7, 1.0, mm.y));
    }
    vec3 dark = mix(vec3(0.115, 0.095, 0.088), vec3(0.27, 0.235, 0.215), strand);
    if (!thorax) {
        float band = cos(3.65 * (mm.z + 0.09 * mm.x * mm.x));
        dark *= 1.0 - 0.23 * smoothstep(0.5, 0.95, band) * (1.0 - smoothstep(0.32, 0.82, px));
    }
    return mix(dark, mix(vec3(0.64, 0.52, 0.34), vec3(0.98, 0.88, 0.63), strand), yellow);
}

/* Hair's sheen (Kajiya and Kay 1989): light scattered off fibres of
   direction t, strongest where the half vector lies across them, which
   for hairs standing out from a body is towards its outline. */
float hair_sheen(vec3 t, vec3 v, vec3 l) {
    vec3 h = unit(v + l);
    float th = dot(t, h);
    return pow(sqrt(max(1.0 - th * th, 0.0)), 40.0) * max(dot(l, t) * 0.5 + 0.5, 0.0);
}

/* Garden lighting (lighting.glsl, garden.glsl plant_fs): both faces see
   the same shadow sample, biased towards the sun. Share those reads and
   the frame table between reflection, transmission and the sun lobe. */
struct incident_light {
    frame_light f;
    float vis, sky, crown;
};
incident_light incident(vec3 p, vec3 n, bool nest) {
    incident_light k;
    k.f = frame_table();
    vec3 l = sun.xyz;
    /* The butterfly upper-wing colour also uses visibility without the beam. */
    k.vis = l.y > 0.0 ? (1.0 - ground_occlusion(p, l, ground).y) *
                            sun_visibility(prop_view_proj, prop_map, p, nest || dot(n, l) >= 0.0 ? n : -n)
                      : 0.0;
    vec2 uv = (p.xz + 5.0) / 10.0;
    vec4 cover = textureLod(sampler2D(cover_tex, history_smp), uv, 0.0);
    k.crown = cover.a;
    if (nest) {
        k.sky = mix(cover.b, 1.0 - cover.a, smoothstep(0.0, 1.0, p.y));
        return k;
    }
    /* As for a raised plant, use the most open surrounding cover sample. */
    vec2 d = vec2(1.2 / 10.0, 0);
    float sky_x = max(textureLod(sampler2D(cover_tex, history_smp), uv - d.xy, 0.0).b,
                      textureLod(sampler2D(cover_tex, history_smp), uv + d.xy, 0.0).b);
    float sky_z = max(textureLod(sampler2D(cover_tex, history_smp), uv - d.yx, 0.0).b,
                      textureLod(sampler2D(cover_tex, history_smp), uv + d.yx, 0.0).b);
    k.sky = max(sky_x, sky_z);
    return k;
}
vec3 irradiance(incident_light k, vec3 n, vec3 ambient_sky) {
    return k.f.e_sun * max(dot(n, sun.xyz), 0.0) * k.vis + (sky_light(k.f, n) + ground_light(k.f, n, sun.xyz)) * ambient_sky +
           crown_light(k.f, n) * k.crown;
}

/* Bodies, legs, butterfly wings, nest and wing blur. */

layout(location=0) in vec3 v_world;
layout(location=1) in vec3 v_normal;
layout(location=2) in vec3 v_flat;
layout(location=3) in vec2 v_uv;
layout(location=4) flat in vec4 v_anim;
layout(location=5) flat in vec4 v_point;
layout(location=6) flat in float v_part;
layout(location=0) out vec4 frag;
layout(location=1) out float sky_mask;

/* A millimetre-space line with pixel-integrated coverage. Both sides of
   a subpixel stroke contribute, so a thin line fades as it narrows. */
float ink(float distance_to_line, float radius, float px) {
    float h = max(0.018, 0.56 * px);
    return smoothstep(-h, h, radius - distance_to_line) - smoothstep(-h, h, -radius - distance_to_line);
}

float segment(vec2 p, vec2 a, vec2 b) {
    vec2 d = b - a;
    float t = clamp(dot(p - a, d) / dot(d, d), 0.0, 1.0);
    /* Bow gently between the junctions; displacement vanishes at both. */
    return length(p - a - d * t - vec2(-d.y, d.x) * (0.12 * t * (1.0 - t)));
}

/* The long discal cell, its crossvein and the branches fanning out from
   its ends. Positions match the rim landmarks in azure_wing, in mm. */
float azure_veins(vec2 p, bool fore, float px) {
    vec2 root = vec2(0.35, -0.45);
    vec2 a = fore ? vec2(6.9, 0.20) : vec2(4.9, -2.7);
    vec2 b = fore ? vec2(6.3, -1.40) : vec2(4.0, -4.3);
    vec2 fork = fore ? vec2(9.3, -0.5) : vec2(6.7, -4.25);
    float d = min(segment(p, root, a), segment(p, root, b));
    d = min(d, segment(p, a, b));
    d = min(d, segment(p, a, fork));
    d = min(d, segment(p, fork, fore ? vec2(13.1, 1.2) : vec2(9.5, -3.1)));
    d = min(d, segment(p, fork, fore ? vec2(13.15, -0.5) : vec2(9.9, -5.0)));
    d = min(d, segment(p, a, fore ? vec2(12.6, -2.25) : vec2(9.3, -7.0)));
    d = min(d, segment(p, b, fore ? vec2(11.7, -3.9) : vec2(8.1, -8.7)));
    d = min(d, segment(p, b, fore ? vec2(10.5, -5.4) : vec2(6.4, -9.9)));
    d = min(d, segment(p, root, fore ? vec2(8.9, -6.5) : vec2(4.4, -10.4)));
    if (!fore)
        d = min(d, segment(p, root, vec2(2.4, -9.7)));
    return ink(d, mix(0.060, 0.026, smoothstep(3.0, 12.0, length(p))), px);
}

/* sector runs once round the outline, one unit between successive vein
   ends. edge is inward distance in mm. scale and angle change the colour
   of the blue scales, while the pigment on the reverse stays silvery. */
vec3 azure_surface(vec2 p, float sector, float edge, bool fore, bool upper, float angle, float seed, float px,
                   float sector_px) {
    vec3 mean_colour = upper ? mix(vec3(0.36, 0.38, 0.61), vec3(0.43, 0.62, 0.81), angle) : vec3(0.80, 0.79, 0.77);
    if (px >= 1.0)
        return mean_colour;
    float fine = 1.0 - smoothstep(0.034, 0.095, px);
    float grain = (vnoise(vec3(p.x * 8.0, p.y * 13.0, seed * 3.0)) - 0.5) * fine;
    float cloud = (vnoise(vec3(p * 1.4, seed)) - 0.5) * (1.0 - smoothstep(0.25, 0.70, px));
    float vein = azure_veins(p, fore, px);
    float between = abs(fract(sector + 0.5) - 0.5);
    float outer = smoothstep(3.4, 4.2, sector) * (1.0 - smoothstep(9.7, 10.5, sector));
    float resolved = 1.0 - smoothstep(0.35, 1.0, px);
    float fringe_width = mix(0.055, 0.22, outer);
    float fringe = ink(max(0.0, edge + grain * 0.12), fringe_width, px + 0.04);
    float rib = sin(sector * 460.0) * (1.0 - smoothstep(0.23, 0.50, sector_px * (460.0 / (2.0 * SKY_PI))));
    float check = outer * ink(between * 2.1, 0.14, px) * resolved;
    vec3 col;
    if (upper) {
        col = mean_colour;
        vec2 radial = p / max(0.4, length(p));
        float striae = (vnoise(vec3(radial * 25.0, length(p) * 1.4)) - 0.5) *
                       (1.0 - smoothstep(0.38, 0.90, px * 25.0 / max(0.4, length(p))));
        col = mix(vec3(0.32, 0.43, 0.52), col, smoothstep(0.4, 4.6, length(p)));
        col *= 0.98 + 0.09 * cloud + 0.15 * grain + 0.14 * striae;
        col = mix(col, vec3(0.73, 0.77, 0.85), (0.40 + 0.16 * cloud) * vein);
        float width = mix(0.045, fore ? 0.13 : 0.09, outer) + 0.12 * smoothstep(0.64, 0.75, seed) * outer;
        col = mix(col, vec3(0.19, 0.16, 0.20), 0.75 * ink(abs(edge - fringe_width - width * 0.5), width * 0.5, px));
    } else {
        col = mix(vec3(0.62, 0.63, 0.65), vec3(0.83, 0.81, 0.78), smoothstep(0.3, 5.7, length(p)));
        col += vec3(0.09 * cloud + 0.10 * grain + 0.046 * vein);
        /* Broken postmedian dashes, oblique to the margin, with the small
           displaced marks at the hindwing's base. */
        float cell = floor(sector);
        float u = fract(sector) - 0.51;
        float row = (fore ? 2.75 : 2.05) + 0.53 * sin(2.25 * cell + 0.4) + 0.30 * cos(1.3 * cell);
        float mark = length(vec2(u * 1.9, (edge - row - 0.72 * u) * 1.7));
        float dash = ink(mark, 0.24 + 0.05 * sin(cell * 3.1), px + 0.07) * outer;
        vec2 disc = fore ? vec2(6.5, -0.55) : vec2(4.4, -3.6);
        dash = max(dash, ink(segment(p, disc, disc + vec2(-0.23, -0.48)), 0.10, px + 0.06));
        if (!fore) {
            dash = max(dash, ink(segment(p, vec2(2.4, -4.8), vec2(2.2, -5.1)), 0.095, px + 0.06));
            dash = max(dash, 0.8 * ink(segment(p, vec2(3.0, -6.9), vec2(2.8, -7.15)), 0.11, px + 0.06));
            dash = max(dash, 0.7 * ink(segment(p, vec2(5.8, -2.1), vec2(5.65, -2.4)), 0.10, px + 0.06));
        }
        float chevron = ink(abs(edge - 0.72 - 0.64 * between + 0.16 * cloud), 0.115, px + 0.16);
        chevron *= smoothstep(0.02, 0.29, between) * (0.76 + 0.24 * sin(2.35 * cell));
        col = mix(col, vec3(0.54, 0.53, 0.55), 0.53 * outer * chevron * resolved);
        col = mix(col, vec3(0.23, 0.21, 0.23), dash * resolved * (0.87 + 0.18 * cloud));
    }
    col = mix(col, mix(vec3(0.88, 0.86, 0.84), vec3(0.48, 0.44, 0.45), check) + 0.055 * rib, fringe);
    return mix(col, mean_colour, smoothstep(0.55, 1.0, px));
}

/* Folded queen wing in a 3.8 by 11.8 mm chart. A leading spar, a
   pterostigma, the radial and medial forks and their crossveins. */
vec4 bee_membrane(vec2 p, float px) {
    float smoke = smoothstep(4.0, 11.8, p.y);
    vec3 amber = mix(vec3(0.52, 0.34, 0.19), vec3(0.32, 0.24, 0.22), smoke);
    float vein = 0.10; /* mean coverage at a distance */
    if (px < 0.95) {
        vec2 root = vec2(2.25, 0), stigma = vec2(3.44, 6.9), mid = vec2(2.18, 5.4), fork = vec2(1.35, 6.1);
        float d = segment(p, root, stigma);
        d = min(d, segment(p, stigma, vec2(3.10, 10.5)));
        d = min(d, segment(p, root, mid));
        d = min(d, segment(p, mid, vec2(2.62, 7.45)));
        d = min(d, segment(p, vec2(2.62, 7.45), vec2(3.10, 10.5)));
        d = min(d, segment(p, stigma, vec2(2.62, 7.45)));
        d = min(d, segment(p, mid, fork));
        d = min(d, segment(p, root, vec2(1.02, 3.65)));
        d = min(d, segment(p, vec2(1.02, 3.65), fork));
        d = min(d, segment(p, fork, vec2(1.66, 8.25)));
        d = min(d, segment(p, vec2(1.66, 8.25), vec2(2.62, 7.45)));
        d = min(d, segment(p, vec2(1.66, 8.25), vec2(1.9, 11.15)));
        d = min(d, segment(p, vec2(1.02, 3.65), vec2(0.47, 6.7)));
        d = min(d, segment(p, vec2(0.47, 6.7), vec2(1.66, 8.25)));
        float lines = max(ink(d, 0.068, px), ink(segment(p, stigma, stigma + vec2(-0.05, 0.72)), 0.16, px));
        vein = mix(lines, vein, smoothstep(0.45, 0.95, px));
    }
    return vec4(mix(amber, vec3(0.16, 0.10, 0.08), vein), mix(0.35 + 0.23 * smoke, 0.88, vein));
}

/* Premultiplied membrane colour and effective alpha for the blend pass. */
vec4 wing_blur(float part, vec3 n, vec3 v, incident_light k, float px, float rough) {
    float along = fract(v_uv.x) / 0.9, out_r = v_uv.y;
    if (part == BEE_WING) {
        vec4 material = bee_membrane(vec2(3.8 * along, 11.8 * out_r), px);
        vec3 c = srgb(material.rgb), sky = multibounce(k.sky, c);
        vec3 e = irradiance(k, n, sky) + 0.28 * irradiance(k, -n, sky);
        vec3 radiance = c / SKY_PI * e + k.f.e_sun * k.vis * ggx_lobe(n, v, sun.xyz, rough, 0.035);
        return vec4(radiance * k.f.exposure * material.a, material.a);
    }
    /* The blur of a wing beating far faster than a frame (a queen's
       150 to 160 Hz, Billardon 2013): a wing of chord c sweeping an
       arc of length r A covers a point of the swept fan for c / (r A)
       of the time, more near the stroke's turns, where it dwells
       (dwell: the stroke's time density, 1 on average over the fan),
       and stops MEMBRANE of the light where it is. Bee: both wings
       together 4.5 mm at their widest, 13 mm long, 2.05 rad of stroke
       (graphics/life.c); a firefly's hindwing 3.5 mm, 11 mm, 1.8 rad.
       So half way out a fifth covered at mid-stroke (6% of the light
       stopped), two thirds at the turns (20%); near the root at the
       turns, all (30%); soft at the fan's edges and tip. */
    const float MEMBRANE = 0.30; /* a smoky membrane lets most light through */
    float s = clamp(2.0 * along - 1.0, -0.985, 0.985);
    float dwell = 2.0 / (3.14159 * sqrt(1.0 - s * s));
    float u = max(out_r, 0.05);
    float chord = sqrt(clamp(u * (1.1 - u) * 3.3, 0.0, 1.0)); /* of the widest */
    vec3 wing = part == BEE_BLUR ? vec3(4.5, 13.0, 2.05) : vec3(3.5, 11.0, 1.8);
    float cover = min(wing.x * chord / (u * wing.y * wing.z) * dwell, 1.0);
    float edge = smoothstep(1.0, 0.85, out_r) * smoothstep(0.02, 0.15, out_r) * smoothstep(0.985, 0.90, abs(s));
    float alpha = MEMBRANE * cover * edge * clamp(v_anim.x * 2.0 - 1.0, 0.0, 1.0);
    if (alpha <= 0.002)
        discard;
    vec3 c = srgb(vec3(0.25, 0.21, 0.17));
    return vec4(c / SKY_PI * irradiance(k, n, vec3(k.sky)) * k.f.exposure * alpha, alpha);
}

void main() {
    /* Derivatives are evaluated before any material branch or discard. */
    /* The part from the triangle, never from the interpolated uv: a sample
       outside a subpixel triangle extrapolates uv.x, and a body taken for a
       wing or a tuft would write their coverage into the scene's alpha,
       which is the sun's share of the pixel (scene.glsl, bloom.glsl). */
    float part = v_part;
    vec3 mm = v_flat * 1000.0, outward = unit(v_normal);
    vec3 dx = dFdx(mm), dy = dFdy(mm);
    float px = max(length(dx), length(dy));
    vec2 chart = vec2(fract(v_uv.x) / 0.9 * 3.8, v_uv.y * 11.8);
    float chart_px = max(length(dFdx(chart)), length(dFdy(chart)));
    float sector_px = fwidth(v_uv.x) * (12.0 / 0.9);
    vec3 nx = dFdx(outward), ny = dFdy(outward);
    if (part == FF_FLASH) {
        /* As the sky's point sources (scene.glsl sources_fs): an angular
           Gaussian whose integral is the flash's illuminance at the eye,
           times the exposure. Additive: the blend's alpha is 0. */
        vec3 delta = normalize(v_world) - normalize(v_point.xyz);
        float a2 = dot(delta, delta) / (eye.w * eye.w);
        if (a2 > 25.0)
            discard; /* discarded flux < 4e-6 */
        float light = v_point.w / (2.0 * SKY_PI * eye.w * eye.w) * exp(-0.5 * a2);
        frag = vec4(min(lantern.rgb * light * frame_table().exposure, vec3(65504.0)), 0.0);
        sky_mask = 0.0;
        return;
    }
    vec3 v = normalize(eye.xyz - v_world);
    bool upper = dot(outward, v) >= 0.0;
    bool wing = part == FLY_FOREWING || part == FLY_HINDWING;
    bool membrane = part == BEE_WING || part == BEE_BLUR || part == FF_BLUR;
    vec3 n = (wing || membrane) && !upper ? -outward : outward;
    if (part >= NEST)
        n = gl_FrontFacing ? outward : -outward;
    bool tuft = part == BEE_THORAX_HAIR || part == BEE_ABDOMEN_HAIR;
    if (tuft && px >= 1.2)
        discard;
    incident_light k = incident(v_world, n, part >= NEST);
    if (membrane) {
        frag = wing_blur(part, n, v, k, chart_px, filtered_roughness(0.38, nx, ny));
        sky_mask = 0.0;
        return;
    }
    vec3 c = srgb(vec3(0.14, 0.115, 0.105)), emit = vec3(0.0);
    float rough = 0.55, spec = 0.035, transmit = 0.0, hair = 0.0, alpha = 1.0;
    if (part <= BEE_EYE) {
        if (part == BEE_THORAX || part == BEE_ABDOMEN || tuft) {
            bool thorax = part == BEE_THORAX || part == BEE_THORAX_HAIR;
            float strand = pile_strand(mm, thorax ? 2.4 : -5.0, px);
            c = srgb(bee_pile(mm, thorax, strand, px));
            c *= tuft ? mix(0.85, 1.65, v_uv.y) : 0.69 + 0.50 * strand;
            if (tuft)
                alpha = (0.88 - 0.28 * v_uv.y) * (1.0 - smoothstep(0.35, 1.2, px));
            float bare =
                thorax ? (1.0 - smoothstep(0.95, 1.60, length(vec2(mm.x, mm.z - 2.3)))) * smoothstep(2.6, 3.6, mm.y) : 0.0;
            rough = mix(0.83, 0.45, bare);
            spec = mix(0.012, 0.038, bare);
            hair = (tuft ? 0.85 : 0.48) * (1.0 - bare);
        } else if (part == BEE_EYE) {
            float facet = (vnoise(mm * 10.0) - 0.5) * (1.0 - smoothstep(0.045, 0.18, px));
            c = srgb(vec3(0.115, 0.09, 0.073) + vec3(0.07 * facet));
            rough = 0.28 + 0.08 * facet;
        } else if (part == BEE_HEAD || part == BEE_LEG) {
            float strand = pile_strand(mm, part == BEE_HEAD ? 7.2 : 1.0, px);
            c = srgb(mix(vec3(0.12, 0.10, 0.09), vec3(0.34, 0.29, 0.23), strand * strand));
            hair = 0.28;
            if (part == BEE_LEG && v_uv.x > BEE_LEG + 0.31 && v_uv.x < BEE_LEG + 0.61 && mm.z < -0.5) {
                /* The bare, polished face inside the hind tibia's comb. */
                c *= 0.66;
                rough = 0.36;
                hair = 0.07;
            }
        }
    } else if (part <= FLY_HAIR) {
        if (wing) {
            float facing = clamp(dot(n, v), 0.0, 1.0);
            float angle = clamp(0.88 - 0.69 * facing + 0.25 * k.vis * max(dot(n, sun.xyz), 0.0), 0.0, 1.0);
            vec2 p = vec2(abs(mm.x) - 0.7, mm.z);
            c = srgb(azure_surface(p, fract(v_uv.x) * (12.0 / 0.9), v_uv.y, part == FLY_FOREWING, upper, angle, v_anim.z, px,
                                   sector_px));
            rough = upper ? 0.49 : 0.70;
            spec = upper ? 0.045 : 0.019;
            transmit = upper ? 0.21 : 0.32;
        } else if (part == FLY_BODY || part == FLY_HAIR) {
            float strand = pile_strand(mm, 1.2, px);
            vec3 fur = mix(vec3(0.31, 0.40, 0.47), vec3(0.65, 0.72, 0.76), strand);
            fur = mix(fur, vec3(0.76, 0.74, 0.69), 0.68 * (1.0 - smoothstep(-0.8, 0.1, mm.y)));
            c = srgb(fur) * (part == FLY_HAIR ? 1.0 + 0.35 * v_uv.y : 0.80);
            hair = 0.72;
            rough = 0.84;
            spec = 0.015;
            if (mm.z > 3.2 && abs(mm.x) > 0.45 && mm.y > -0.3) {
                c = srgb(vec3(0.12, 0.105, 0.095));
                hair = 0.0;
                rough = 0.29;
                spec = 0.04;
            }
        } else {
            float period = part == FLY_LEG ? 0.69 : 0.50;
            float ring = ink(abs(fract(v_uv.y / period) - 0.5) * period, 0.10, px);
            ring = mix(ring, 0.20 / period, smoothstep(0.32, 0.80, px / period));
            c = mix(srgb(vec3(0.13, 0.115, 0.12)), srgb(vec3(0.83, 0.81, 0.77)), ring);
            if (part == FLY_ANTENNA && mm.z > 10.35)
                c = srgb(mix(vec3(0.19, 0.16, 0.14), vec3(0.70, 0.57, 0.43), smoothstep(10.79, 10.98, mm.z)));
        }
    } else if (part <= FF_LANTERN) {
        float grain = (vnoise(mm * 8.5) - 0.5) * (1.0 - smoothstep(0.045, 0.145, px));
        if (part == FF_PRONOTUM) {
            float u = fract(v_uv.x) / 0.9, t = v_uv.y;
            float black = 0.18 + 0.41 * smoothstep(0.10, 0.76, t) - 0.14 * smoothstep(0.78, 1.0, t);
            float rose = exp(-18.0 * (u - black - 0.13) * (u - black - 0.13) - 4.0 * (t - 0.55) * (t - 0.55));
            vec3 shield = mix(vec3(0.80, 0.66, 0.43), vec3(0.70, 0.31, 0.23), rose);
            shield = mix(shield, vec3(0.20, 0.175, 0.16),
                         (1.0 - smoothstep(black - 0.06, black + 0.06, u + 0.055 * grain)) * smoothstep(0.0, 0.21, t) *
                             (1.0 - 0.18 * smoothstep(0.84, 1.0, t)));
            c = srgb(shield + 0.062 * grain);
            rough = 0.54;
        } else if (part == FF_ELYTRA || part == FF_LANTERN) {
            float u = fract(v_uv.x) / 0.9;
            float margin;
            if (part == FF_LANTERN) {
                /* Continue the colour of the folded cases on the dorsal
                   tip. The display pose exposes the pale lantern. */
                margin = min(abs(mm.x), v_uv.y);
            } else {
                float width = abs(mm.x) / max(u, 0.001);
                margin = min(min(abs(mm.x), width * (1.0 - u)), (3.15 - mm.z));
            }
            float border = ink(margin, 0.095, px + 0.04);
            vec3 shell = mix(vec3(0.215, 0.188, 0.166) + 0.085 * grain, vec3(0.65, 0.48, 0.24), border);
            if (part == FF_LANTERN) {
                shell = mix(vec3(0.88, 0.84, 0.62), shell, smoothstep(-0.57, -0.18, 2.0 * u - 1.0));
                emit = lantern.rgb * lantern.w * v_anim.y * v_anim.w;
            }
            c = srgb(shell);
            rough = 0.54 - 0.10 * grain;
        } else if (part == FF_ABDOMEN) {
            c = srgb(vec3(0.28, 0.22, 0.18));
            rough = 0.64;
        } else {
            c = srgb(vec3(0.235, 0.205, 0.17) + 0.045 * grain);
            rough = 0.48;
        }
    } else {
        if (part == NEST_GRASS) {
            /* As the lawn's blades: green, paler towards the tip. */
            c = srgb(mix(vec3(0.20, 0.32, 0.09), vec3(0.36, 0.50, 0.16), v_uv.y));

        } else {
            /* The nest's mouth: crumbly thrown-out soil, paler and drier on
               the lip; the throat's wall in its own shadow, the throat
               itself black within a few millimetres. */
            float r = length(mm.xz);
            float crumb = hash3(floor(mm * 1.3)), grain = hash3(floor(mm * 3.0) + 5.0);
            vec3 soil = mix(vec3(0.30, 0.23, 0.16), vec3(0.47, 0.37, 0.27), smoothstep(14.0, 8.0, r) * (0.5 + 0.5 * crumb));
            soil *= 0.75 + 0.35 * grain;
            float wall = smoothstep(3.6, 8.5, r); /* the sky the wall sees */
            c = srgb(soil) * wall * wall;
            rough = 0.95;
        }
    }
    if (part >= NEST) {
        float nl = dot(n, sun.xyz);
        if (part == NEST_GRASS)
            nl = (nl + 0.5) / 1.5;
        vec3 e = k.f.e_sun * max(nl, 0.0) * k.vis + sky_light(k.f, n) * k.sky + crown_light(k.f, n) * k.crown +
                 ground_light(k.f, n, sun.xyz);
        vec3 r = c / SKY_PI * e + k.f.e_sun * k.vis * ggx_lobe(lobe_normal(n, v), v, sun.xyz, part == NEST_GRASS ? 0.5 : rough, 0.04);
        frag = vec4(r * k.f.exposure, 0.0);
        sky_mask = 0.0;
        return;
    }
    vec3 ambient_sky = multibounce(k.sky, c);
    vec3 front = irradiance(k, n, ambient_sky);
    vec3 radiance = (1.0 - transmit) * c / SKY_PI * front;
    if (transmit > 0.0) {
        vec3 through = mix(c, srgb(vec3(0.75, 0.74, 0.76)), 0.40);
        radiance += transmit * through / SKY_PI * irradiance(k, -n, ambient_sky);
    }
    if (wing && upper) {
        /* Rows of overlapping blue scales give a broad coloured glint;
           their ridges run out along the span, across the body axis. */
        vec3 along = unit(cross(n, v_point.xyz));
        vec3 h = unit(v + sun.xyz);
        float tilt = dot(h, along);
        float lobe = exp(-5.0 * tilt * tilt) * pow(max(dot(n, h), 0.0), 5.0);
        radiance += c * vec3(0.10, 0.15, 0.21) / SKY_PI * k.f.e_sun * k.vis * max(dot(n, sun.xyz), 0.0) * lobe;
    }
    if (hair > 0.0) {
        vec3 tangent = normalize(n - 0.68 * v_point.xyz);
        float rim = pow(1.0 - clamp(dot(n, v), 0.0, 1.0), 2.0);
        float forward = pow(max(dot(-sun.xyz, v), 0.0), 3.0);
        radiance += hair * (c + 0.048) / SKY_PI *
                    (k.f.e_sun * k.vis * (0.33 * hair_sheen(tangent, v, sun.xyz) + 0.65 * rim * forward) +
                     sky_light(k.f, n) * k.sky * 0.17 * rim);
    }
    radiance += k.f.e_sun * k.vis * ggx_lobe(lobe_normal(n, v), v, sun.xyz, filtered_roughness(rough, nx, ny), spec);
    frag = vec4((radiance + emit) * k.f.exposure * alpha, tuft ? alpha : 0.0);
    sky_mask = 0.0;
}
@end

/* One program for both pipelines (sokol's shader pool is full): the
   opaque one draws the bodies, the blended one the wings' blur. */
@program life life_vs life_fs

