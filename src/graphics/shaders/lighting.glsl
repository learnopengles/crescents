/* The lighting model every surface shares (tree.glsl, garden.glsl, life.glsl). Light is
   in the sky's frame table units (E in klx, see graphics/sky.h), in linear
   Rec.2020 primaries, as are the surfaces' colours (sky_common.glsl). */

/* ---- the frame table, sky and ground light, BRDF pieces --------------------
   The including shader declares frame_tex (sky table 5) and frame_smp before
   @include_block lighting. */

@block lighting
@include_block colour_spaces
/* The light the ground bounces up: the lawn's mean albedo (its blades'
   colours in world/plants.c, weighted by how many of each, linear). */
const vec3  GROUND_ALBEDO  = vec3(0.117591, 0.154604, 0.060501); /* linear sRGB 0.10, 0.16, 0.05 */
const float GROUND_BOUNCE  = 0.6;

/* The tree's crown seen from below: its mean radiance over e_sun / pi, per
   channel. A direction the crown blocks sees its sunlit, translucent
   underside, not black. Measured in the page at 0%, wind off, from the
   trunk looking up (camera at 2.0, 1.4, -1.6, yaw 30, pitch 70): the
   crown's pixels (sky and the limbs left out), 0.131, 0.046, 0.065 in
   linear sRGB, converted. */
const vec3  CROWN_UNDERSIDE = vec3(0.100152, 0.052089, 0.064410);
/* Inside a sunlit shrub a direction its foliage blocks sees leaves lit
   through and from outside: about (R + T) of a leaf (0.6 + 0.45 of its
   colour, 0.17 luminous) times the sunlit share round it (about 0.7) of
   e_sun, so the deep leaves read a fifth to a third as bright as the lit
   outer ones. Times (1 - the leaf's own sky share). */
const float SHRUB_INNER = 0.12;
/* Under a shrub (or a boulder, or the bench) the sky it hides is its shaded
   underside: half SHRUB_INNER, for the share of the sky it hides. */
const float UNDER_FILL = 0.06;

/* The frame table: x e_up, y e_down, z e_sun (klx), w the exposure. The
   table is the sky model's, in sRGB primaries; its light is converted here. */
struct frame_light { vec3 e_up, e_down, e_sun; float exposure; };

frame_light frame_table() {
    frame_light f;
    f.e_up     = LINEAR_SRGB_TO_LINEAR_REC2020 * texelFetch(sampler2D(frame_tex, frame_smp), ivec2(0, 0), 0).rgb;
    f.e_down   = LINEAR_SRGB_TO_LINEAR_REC2020 * texelFetch(sampler2D(frame_tex, frame_smp), ivec2(1, 0), 0).rgb;
    f.e_sun    = LINEAR_SRGB_TO_LINEAR_REC2020 * texelFetch(sampler2D(frame_tex, frame_smp), ivec2(2, 0), 0).rgb;
    f.exposure = exp2(texelFetch(sampler2D(frame_tex, frame_smp), ivec2(3, 0), 0).x);
    return f;
}

/* Use the actual half-float beam read from the frame table. */
bool has_direct_sun(frame_light f) {
    return any(notEqual(f.e_sun, vec3(0.0)));
}

/* Sky and ground light on a surface with unit normal n, klx. */
vec3 sky_light(frame_light f, vec3 n) {
    return mix(f.e_down, f.e_up, 0.5 + 0.5 * n.y);
}

/* The crown's underside on a surface with unit normal n, for the whole of
   its sky hidden by the crown, klx; it dims with the sun. */
vec3 crown_light(frame_light f, vec3 n) {
    return CROWN_UNDERSIDE * f.e_sun * (0.5 + 0.5 * n.y);
}

vec3 ground_light(frame_light f, vec3 n, vec3 l) {
    return GROUND_ALBEDO * (f.e_sun * max(l.y, 0.0) * 0.5 + f.e_up) * 0.5 * (1.0 - n.y) * GROUND_BOUNCE;
}

/* Ambient occlusion with interreflections (Jimenez et al. 2016): the
   visibility `sky` raised by light bouncing off surfaces of albedo c. */
vec3 multibounce(float sky, vec3 c) {
    vec3 a = 2.0404 * c - 0.3324;
    vec3 b = -4.7951 * c + 0.6417;
    vec3 d = 2.7552 * c + 0.6903;
    return max(vec3(sky), ((sky * a + b) * sky + d) * sky);
}

/* GGX sun lobe: the specular BRDF times n.l, with Smith-Schlick masking
   and Schlick's Fresnel. */
float ggx_lobe(vec3 n, vec3 v, vec3 l, float roughness, float f0) {
    float nl = dot(n, l), nv = max(dot(n, v), 1.0e-4);
    if (nl <= 0.0) return 0.0;
    vec3 h = normalize(v + l);
    float a = roughness * roughness, a2 = a * a;
    float nh = max(dot(n, h), 0.0);
    float q = nh * nh * (a2 - 1.0) + 1.0;
    float dist = a2 / (SKY_PI * q * q);
    float k = 0.5 * a;
    float g = nl / (nl * (1.0 - k) + k) * nv / (nv * (1.0 - k) + k);
    /* Rounding can put v.h just above 1; pow of a negative base is NaN in D3D's HLSL
       (Windows), and the glare spreads one such pixel into a black square. */
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - clamp(dot(v, h), 0.0, 1.0), 5.0);
    return dist * g * fresnel / (4.0 * nv);
}

/* The GGX roughness widened by how fast the normal n turns across the pixel
   (Tokuyoshi and Kaplanyan 2021, isotropic NDF filtering, their sigma^2 =
   1 / 2pi and kappa = 0.18). On twigs and stalks thinner than a pixel the
   sun's highlight otherwise lands on a few pixels along each one, as broken
   dashes that sparkle as they move. dndx, dndy: dFdx(n), dFdy(n), taken in
   uniform control flow (WGSL). */
float filtered_roughness(float roughness, vec3 dndx, vec3 dndy) {
    float a2 = roughness * roughness * roughness * roughness;
    float kernel = min(2.0 * 0.15915494 * (dot(dndx, dndx) + dot(dndy, dndy)), 0.18);
    return sqrt(sqrt(min(a2 + kernel, 1.0)));
}
@end

/* ---- the sun's share on everything but the tree ----------------------------
   Each receiver stores the accumulated shadow in two channels: R for all
   casters, G for the tree alone (graphics/shadow.c). The garden sun shadow
   map records the other casters (graphics/sun_map.c). Explicit textureLod
   permits these reads in non-uniform control flow.
   sun_ground needs ground_tex and history_smp. sun_share also needs seat_tex,
   sun_map_tex, sun_map_smp and the block sun_map_lookup. */

@block sun_ground
/* Occluded share at the point where p's ray to the sun's centre sun_c meets
   the ground: x by every caster, y by the tree alone; 0 off the slab.
   ground: x 1 / ground side (uv = xz x + 0.5), y scale from accumulated shadow to occluded fraction. */
vec2 ground_occlusion(vec3 p, vec3 sun_c, vec4 ground) {
    if (sun_c.y <= 0.0) return vec2(0.0);
    vec2 uv = (p.xz - sun_c.xz * (p.y / sun_c.y)) * ground.x + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
        return vec2(0.0);
    vec2 h = textureLod(sampler2D(ground_tex, history_smp), uv, 0.0).rg;
    return clamp(h * ground.y, 0.0, 1.0);
}
@end

@block sun_share
@include_block sun_ground
const float SHARE_FLAT_M = 0.3;   /* a non-caster this close to the ground reads the accumulated shadow on the ground */
const float SHARE_SEAT_M = 0.002; /* a face up this close to the seat's top reads the seat's R */

/* The sun's share 0..1 at p, unit normal n (the side facing the sun for a
   two-sided surface), outside the tree. lying: the surface casts no shadow
   itself (ground, grass, fallen petals); hard: 1 on the path and the gravel,
   0 on the lawn, where the garden's plants do not cast into the ground's
   accumulated shadow (graphics/garden.c): there the tree comes from its G and the
   rest from the garden sun shadow map. ground: as for ground_occlusion, z the seat
   top's height. seat_u, seat_v: the seat texture's
   uv = (dot(p, u.xyz) + u.w, dot(p, v.xyz) + v.w); seat: its top, x0, x1,
   z0, z1. prop_m, prop_params: the garden sun shadow map, as sun_visibility's. flat_y:
   for a lying point, its height above the plane the casters were cast onto,
   less any mound it stands on (the accumulated shadow on the ground is for a flat plane:
   a point on a mound would read the shadow of what stands on the mound). */
float sun_share(vec3 p, vec3 n, bool lying, float hard, float flat_y, vec3 sun_c, vec4 ground, vec4 seat_u, vec4 seat_v,
                vec4 seat, mat4 prop_m, vec4 prop_params) {
    if (sun_c.y <= 0.0) return 0.0; /* no shadow reads or horizon division */
    if (lying && p.y < SHARE_FLAT_M) {
        vec2 occ = ground_occlusion(vec3(p.x, flat_y, p.z), sun_c, ground);
        if (hard >= 1.0)
            return 1.0 - occ.x;
        float lawn = (1.0 - occ.y) * sun_visibility(prop_m, prop_params, p, vec3(0.0, 1.0, 0.0));
        return mix(lawn, 1.0 - occ.x, hard);
    }
    if (n.y > 0.9 && abs(p.y - ground.z) < SHARE_SEAT_M && p.x >= seat.x && p.x <= seat.y &&
        p.z >= seat.z && p.z <= seat.w) {
        vec2 uv = vec2(dot(p, seat_u.xyz) + seat_u.w, dot(p, seat_v.xyz) + seat_v.w);
        return 1.0 - clamp(textureLod(sampler2D(seat_tex, history_smp), uv, 0.0).r * ground.y, 0.0, 1.0);
    }
    return (1.0 - ground_occlusion(p, sun_c, ground).y) * sun_visibility(prop_m, prop_params, p, n);
}
@end
