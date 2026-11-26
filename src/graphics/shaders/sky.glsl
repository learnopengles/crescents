/* The sky tables (see graphics/sky.h), one full-screen triangle per pass. The five tables
   use RGBA16F. The direction and ring sums use RGBA32F. Every table read uses textureLod or texelFetch: WGSL
   forbids implicit-derivative sampling in loops. */

@include fullscreen.glsl
@include sky_common.glsl

@vs sky_table_vs
@include_block fullscreen_position
@end

/* ---- table 1: transmittance to the top of the atmosphere ------------------ */

@fs sky_transmittance_fs
@include_block sky_view_map
@include_block sky_uniforms
@include_block sky_atmosphere

layout(location=0) out vec4 frag;

const int STEPS = 128;

void main() {
    float r, mu;
    sky_transmittance_params(gl_FragCoord.xy / SKY_TRANSMITTANCE_SIZE, r, mu);
    vec3 origin = vec3(0.0, r, 0.0);
    vec3 dir    = vec3(sqrt(max(0.0, 1.0 - mu * mu)), mu, 0.0);
    float dt    = max(sky_ray_sphere(origin, dir, planet.y).y, 0.0) / float(STEPS);
    vec3 depth  = vec3(0.0);
    for (int i = 0; i < STEPS; i++) {
        vec3 rayleigh_s, mie_s, extinction;
        sky_medium(length(origin + (float(i) + 0.5) * dt * dir) - planet.x, rayleigh_s, mie_s, extinction);
        depth += extinction * dt;
    }
    frag = vec4(exp(-depth), 1.0);
}
@end

@program sky_transmittance sky_table_vs sky_transmittance_fs

/* ---- table 2: multiple scattering Psi(h, mu_s), per unit E0 ---------------- */

/* Hillaire 2020, section 5.5: the second-order light L2 and the transfer F
   seen from a point, averaged over directions, Psi = L2 / (1 - F). */
@fs sky_multiscatter_fs
@include_block sky_view_map
@include_block sky_uniforms
@include_block sky_atmosphere
layout(binding=0) uniform texture2D transmittance_tex;
layout(binding=0) uniform sampler table_smp;
@include_block sky_transmittance_lookup

layout(location=0) out vec4 frag;

const int STEPS = 32;

void main() {
    vec2 uv  = gl_FragCoord.xy / SKY_MULTISCATTER_SIZE;
    float a  = 2.0 * sky_uv_to_unit(uv.x, SKY_MULTISCATTER_SIZE) - 1.0;
    float mu_s = sign(a) * a * a;
    float h  = sky_uv_to_unit(uv.y, SKY_MULTISCATTER_SIZE) * (planet.y - planet.x);
    vec3 p   = vec3(0.0, planet.x + h, 0.0);
    vec3 s   = vec3(sqrt(max(0.0, 1.0 - mu_s * mu_s)), mu_s, 0.0);
    vec3 l2  = vec3(0.0), f = vec3(0.0);
    for (int w = 0; w < SKY_SPHERE_DIRECTIONS; w++) {
        vec3 dir = sky_sphere_direction(w);
        bool ground;
        float dt = sky_exit(p, dir, ground) / float(STEPS);
        vec3 t   = vec3(1.0);
        for (int i = 0; i < STEPS; i++) {
            vec3 q = p + (float(i) + 0.5) * dt * dir;
            float r = length(q);
            vec3 rayleigh_s, mie_s, extinction, step_t;
            sky_medium(r - planet.x, rayleigh_s, mie_s, extinction);
            vec3 seg = t * (rayleigh_s + mie_s) * sky_step_integral(extinction, dt, step_t);
            l2 += seg * sky_transmittance(r, dot(q, s) / r) / (4.0 * SKY_PI);
            f  += seg;
            t  *= step_t;
        }
        if (ground) {
            vec3 n = normalize(p + dt * float(STEPS) * dir);
            float cos_s = dot(n, s);
            l2 += t * (solar.w / SKY_PI) * max(cos_s, 0.0) * sky_transmittance(planet.x, cos_s);
        }
    }
    float n = float(SKY_SPHERE_DIRECTIONS);
    frag = vec4((l2 / n) / (1.0 - f / n), 1.0);
}
@end

@program sky_multiscatter sky_table_vs sky_multiscatter_fs

/* ---- table 3: gather ratio R(rho, h) ---------------------------------------- */

/* R = a / b: b is the light a point at altitude h collects from its
   surroundings, summed over SKY_SPHERE_DIRECTIONS directions, a the same with
   each sample weighted by the eclipse's flux there. Each direction's share is
   a fragment of its own (one fragment summing them all would leave the GPU
   idle): texel (column, h + SKY_GATHER_SIZE.y direction) of an RGBA32F
   target holds a for the rho of that column, and the extra last column b. */
@fs sky_gather_parts_fs
@include_block sky_view_map
@include_block sky_uniforms
@include_block sky_atmosphere
layout(binding=0) uniform texture2D transmittance_tex;
layout(binding=0) uniform sampler table_smp;
@include_block sky_transmittance_lookup

layout(location=0) out vec4 frag;

const int STEPS = 32;

/* The eclipse's visible flux at `offset` km from p, p being rho km from the
   shadow's axis along `right`; 1 in the last column. A 1.5x longer
   displacement represents the spread of paths with additional bounces.
   Only their illumination footprint changes; extinction uses the real path. */
vec3 gather_flux(vec3 offset, float rho, bool unweighted) {
    return unweighted ? vec3(1.0) :
           sky_flux(length(vec2(rho, 0.0) + 1.5 * vec2(dot(offset, sun_right.xyz), dot(offset, sun_up.xyz))) / sun.w);
}

void main() {
    ivec2 at  = ivec2(gl_FragCoord.xy);
    int   rows = int(SKY_GATHER_SIZE.y);
    bool  unweighted = at.x == int(SKY_GATHER_SIZE.x);
    float x   = sky_uv_to_unit(gl_FragCoord.x / SKY_GATHER_SIZE.x, SKY_GATHER_SIZE.x);
    float y   = sky_uv_to_unit((float(at.y % rows) + 0.5) / SKY_GATHER_SIZE.y, SKY_GATHER_SIZE.y);
    float rho = SKY_GATHER_MAX_RHO_KM * x * x;
    float h   = SKY_GATHER_MAX_H_KM * y * y;
    vec3 p    = vec3(0.0, planet.x + h, 0.0);
    vec3 s    = sun.xyz;
    vec3 a    = vec3(0.0);
    vec3 dir  = sky_sphere_direction(at.y / rows);
    bool ground;
    float dt = sky_exit(p, dir, ground) / float(STEPS);
    vec3 t   = vec3(1.0);
    for (int i = 0; i < STEPS; i++) {
        vec3 offset = (float(i) + 0.5) * dt * dir;
        vec3 q  = p + offset;
        float r = length(q);
        vec3 rayleigh_s, mie_s, extinction, step_t;
        sky_medium(r - planet.x, rayleigh_s, mie_s, extinction);
        vec3 seg = t * (rayleigh_s + mie_s) * sky_step_integral(extinction, dt, step_t) *
                   sky_transmittance(r, dot(q, s) / r) / (4.0 * SKY_PI);
        a += seg * gather_flux(offset, rho, unweighted);
        t *= step_t;
    }
    if (ground) {
        vec3 offset = dt * float(STEPS) * dir;
        vec3 n = normalize(p + offset);
        float cos_s = dot(n, s);
        vec3 seg = t * (solar.w / SKY_PI) * max(cos_s, 0.0) * sky_transmittance(planet.x, cos_s);
        a += seg * gather_flux(offset, rho, unweighted);
    }
    frag = vec4(a, 1.0);
}
@end

@program sky_gather_parts sky_table_vs sky_gather_parts_fs

/* Table 3 itself: the directions' shares summed. */
@fs sky_gather_fs
@include_block sky_table_sizes
@image_sample_type parts_tex unfilterable_float
@sampler_type fetch_smp nonfiltering
layout(binding=4) uniform texture2D parts_tex;
layout(binding=2) uniform sampler fetch_smp;

layout(location=0) out vec4 frag;

void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    int rows = int(SKY_GATHER_SIZE.y), last = int(SKY_GATHER_SIZE.x);
    vec3 a = vec3(0.0), b = vec3(0.0);
    for (int w = 0; w < SKY_SPHERE_DIRECTIONS; w++) {
        a += texelFetch(sampler2D(parts_tex, fetch_smp), ivec2(at.x, at.y + w * rows), 0).rgb;
        b += texelFetch(sampler2D(parts_tex, fetch_smp), ivec2(last, at.y + w * rows), 0).rgb;
    }
    frag = vec4(mix(vec3(1.0), a / max(b, vec3(1.0e-30)), greaterThan(b, vec3(0.0))), 1.0);
}
@end

@program sky_gather sky_table_vs sky_gather_fs

/* ---- table 4: sky view, kcd/m^2 ------------------------------------------- */

@fs sky_view_fs
@include_block sky_view_map
@include_block sky_uniforms
@include_block sky_atmosphere
layout(binding=0) uniform texture2D transmittance_tex;
layout(binding=1) uniform texture2D multiscatter_tex;
layout(binding=2) uniform texture2D gather_tex;
layout(binding=0) uniform sampler table_smp;
@include_block sky_transmittance_lookup

layout(location=0) out vec4 frag;

/* t = L ((i + 0.5) / STEPS)^2: on a host emulation of this table (float, half
   storage, bilinear reads) 64 steps stay within 0.8% of tests/sky_reference
   single at sliders 0-0.9 and 3.6% at 1; even spacing misses 5%. */
const int STEPS = 64;

/* Table 2: mu_s on the signed-square axis, altitude linear. */
vec3 multiscatter(float h, float mu_s) {
    float a = 0.5 * (1.0 + sign(mu_s) * sqrt(abs(mu_s)));
    vec2 uv = vec2(sky_unit_to_uv(a, SKY_MULTISCATTER_SIZE),
                   sky_unit_to_uv(clamp(h / (planet.y - planet.x), 0.0, 1.0), SKY_MULTISCATTER_SIZE));
    return textureLod(sampler2D(multiscatter_tex, table_smp), uv, 0.0).rgb;
}

/* Table 3, clamped to its edges. */
vec3 gather_ratio(float rho, float h) {
    vec2 uv = vec2(sky_unit_to_uv(clamp(sqrt(rho / SKY_GATHER_MAX_RHO_KM), 0.0, 1.0), SKY_GATHER_SIZE.x),
                   sky_unit_to_uv(clamp(sqrt(max(h, 0.0) / SKY_GATHER_MAX_H_KM), 0.0, 1.0), SKY_GATHER_SIZE.y));
    return textureLod(sampler2D(gather_tex, table_smp), uv, 0.0).rgb;
}

void main() {
    vec3 s   = sun.xyz;
    vec3 dir = sky_view_dir(gl_FragCoord.xy / SKY_VIEW_SIZE, s);
    vec3 o   = vec3(0.0, planet.x + planet.z, 0.0);
    bool ground;
    float len = sky_exit(o, dir, ground);
    float c   = dot(s, dir);
    float phase_r = sky_rayleigh_phase(c), phase_m = sky_mie_phase(c);
    /* Angular moments fitted to all-orders transport at the reference place in daylight,
       at C1, 90%, 99%, 99.9%, C2 and maximum. The low-Sun terms below use
       C2 and maximum along both halves of the central line, including its ends.
       Check the fit with sky_reference all and checkSkyAll (docs/checks.md).
       Nearby paths see local flux. Long paths bring in an
       increasingly blue field concentrated towards the horizontal, with a
       quadrupole about the projected sun. All weights are nonnegative. */
    float rr = 4.0 * SKY_PI * phase_r;
    float horizontal = dot(dir.xz, dir.xz), along = dot(dir.xz, s.xz);
    float quadrupole = 1.0 + horizontal * dot(s.xz, s.xz) - 2.0 * along * along;
    vec3 local_phase = vec3(0.57, 0.31, 0.0) * rr;
    vec3 wide_phase = 0.285 * horizontal + vec3(0.10, 0.08, 0.14) * quadrupole;
    vec3 wide_mie = vec3(0.72, 0.85, 0.73) / (1.0 + 16.0 * dir.y * dir.y) + vec3(0.12, 0.41, 1.73) * rr;
    /* The first forward flight shifts the centre of the broad kernel in
       the viewing direction. Express it in disc units once per ray. */
    vec3 forward = vec3(dir.x, 0.0, dir.z) * (0.75 * rayleigh.w / sun.w);
    vec2 shift = vec2(dot(forward, sun_right.xyz), dot(forward, sun_up.xyz));
    vec2 parallax = vec2(dot(dir, sun_right.xyz), dot(dir, sun_up.xyz)) / sun.w;
    /* At low Sun the umbra cuts an elongated footprint on the ground.
       The horizon towards its axis receives less multiply scattered light.
       The sunward edge term scales with the Sun's height above the ground.
       Its weight fits the two coastal C2 references with the cubic flux lookup. */
    vec2 axis = vec2(max(s.y, 0.0) * moon.x, -moon.y);
    float edge = sun_right.w - 1.0, q = length(moon.xy) / edge;
    float az = along / length(s.xz), side = dot(dir.xz, sun_right.xz);
    float align = length(axis) > 0.0 ? max(dot(vec2(side, az), axis) / length(axis), 0.0) : 0.0;
    float mu = max(dir.y, 0.0), vertical = clamp(moon.y / edge, -1.0, 1.0);
    float in_shadow = 1.0 - smoothstep(1.0, 3.0, q);
    float low = (1.0 - smoothstep(0.44, 0.75, s.y)) * in_shadow;
    vec3 angular = 1.0 + low * (vertical * (vec3(0.057, 0.026, -0.044) + az * vec3(0.046, 0.012, -0.031))
        - mu * (1.0 - mu) * vec3(0.13, 0.07, 0.15) - az * az * vec3(-0.018, 0.052, 0.024)
        + min(q, 1.0) * (0.067 * max(s.y, 0.0) * max(az, 0.0) - pow(align, 6.0) * vec3(0.153, 0.093, 0.169)));
    float ms  = sun_up.w;
    /* At sunrise or sunset successive forward aerosol scatters retain a
       beam-like angular component. Transfer some broad-field weight to
       that component. The sunward and shaded faces of the umbra differ. */
    float grazing = clamp(1.0 - s.y / 0.44, 0.0, 1.0) * in_shadow;
    vec3 raised = vec3(0.136, 0.004, -0.066) +
                  az * (vec3(-0.044, 0.003, -0.004) + max(s.y, 0.0) * vec3(0.568, 0.004, -0.368));
    angular *= 1.0 + grazing * (vec3(-0.254, -0.261, -0.321) + mu * vec3(0.136, 0.134, 0.164)
               + max(-vertical, 0.0) * vec3(0.209, 0.180, 0.200) + max(vertical, 0.0) * raised);
    vec3 beam_weight = 1.0 + ms * grazing * vec3(0.277, 0.081, 0.273);
    vec3 l = vec3(0.0), t = vec3(1.0);
    for (int i = 0; i < STEPS; i++) {
        float f  = (float(i) + 0.5) / float(STEPS);
        float dt = len * (2.0 * float(i) + 1.0) / float(STEPS * STEPS);
        vec3 offset = len * f * f * dir;
        vec3 x   = o + offset;
        float r  = length(x);
        float h  = r - planet.x;
        float mu_s = dot(x, s) / r;
        vec2 shadow_offset = moon.xy - len * f * f * parallax;
        vec3 local = sky_flux(length(shadow_offset));
        vec3 rayleigh_s, mie_s, extinction, step_t;
        sky_medium(h, rayleigh_s, mie_s, extinction);
        vec3 single = (rayleigh_s * phase_r + mie_s * phase_m) * sky_transmittance(r, mu_s) * local;
        /* The broad field collects from denser air and ground below x. */
        vec2 wide_offset = shadow_offset - shift + vec2(0.0, h * sun_up.y / sun.w);
        vec3 wide = gather_ratio(length(wide_offset) * sun.w, h);
        float high = 1.0 - rayleigh_s.g / rayleigh.g;
        vec3 near_r = local_phase + vec3(0.22, 0.52, 0.80) * high;
        vec3 far_r = wide_phase + vec3(0.43, 0.47, 0.42) * high;
        vec3 multi = ms * angular * multiscatter(h, mu_s) *
                     (rayleigh_s * (near_r * local + far_r * wide) + mie_s * wide_mie * wide);
        l += t * (beam_weight * single + multi) * sky_step_integral(extinction, dt, step_t);
        t *= step_t;
    }
    if (ground) {
        /* The haze floor: a Lambert ground lit by the sun and the sky. */
        vec3 offset = len * dir;
        vec3 n      = normalize(o + offset);
        float cos_s = dot(n, s);
        float sep   = sky_separation(offset);
        l += t * (solar.w / SKY_PI) *
             (sky_transmittance(planet.x, cos_s) * max(cos_s, 0.0) * sky_flux(sep) +
              ms * SKY_PI * multiscatter(0.0, cos_s) * gather_ratio(sep * sun.w, 0.0));
    }
    frag = vec4(l * solar.rgb, 1.0);
}
@end

@program sky_view sky_table_vs sky_view_fs

/* ---- table 5: the frame's light and exposure, 4x1 -------------------------- */

/* Its sky illuminance, in parts the GPU can spread: texel (j, 0) sums ring j
   of SKY_FRAME_RINGS over the sky above (RGBA32F), (j, 1) below, each over
   SKY_FRAME_AZIMUTHS directions. Stratify the cosine uniformly so the bright horizon is resolved;
   its projected solid-angle weight is twice that cosine. */
@fs sky_rings_fs
@include_block sky_view_map
@include_block sky_uniforms
@include_block sky_table_sizes
layout(binding=3) uniform texture2D sky_view_tex;
layout(binding=1) uniform sampler sky_view_smp;
@include_block sky_view_lookup

layout(location=0) out vec4 frag;

void main() {
    int j        = int(gl_FragCoord.x);
    float side   = gl_FragCoord.y < 1.0 ? 1.0 : -1.0;
    float cos_n  = (float(j) + 0.5) / float(SKY_FRAME_RINGS);
    float sin_n  = sqrt(1.0 - cos_n * cos_n);
    vec3 sum     = vec3(0.0);
    for (int i = 0; i < SKY_FRAME_AZIMUTHS; i++) {
        float az = 2.0 * SKY_PI * (float(i) + 0.5) / float(SKY_FRAME_AZIMUTHS);
        sum += sky_view_luminance(vec3(sin_n * sin(az), side * cos_n, sin_n * cos(az)), sun.xyz);
    }
    frag = vec4((2.0 * cos_n) * sum, 1.0);
}
@end

@program sky_rings sky_table_vs sky_rings_fs

@fs sky_frame_fs
@include_block sky_view_map
@include_block sky_uniforms
@include_block sky_atmosphere
@include_block meter
layout(binding=0) uniform texture2D transmittance_tex;
layout(binding=0) uniform sampler table_smp;
@include_block sky_transmittance_lookup
@image_sample_type rings_tex unfilterable_float
layout(binding=5) uniform texture2D rings_tex;
layout(binding=2) uniform sampler fetch_smp;

layout(location=0) out vec4 frag;

/* The exposure brings a white card in 100 klx of daylight to METER_KEY in the
   scene's units. At 1 a sunlit scene fills only two thirds of an SDR
   display's range (the tone map shows 1 at 79% and 2 at 88%), so the key is
   one stop above it. The exposure then follows METER_FOLLOW of any change in
   the light, so the darkening can be felt: two thirds. From 100 klx to mid-totality
   (0.0341 klx) the meter falls 11.5 stops and exposure gains 7.7. */
const float METER_KEY    = 2.0;
const float METER_FOLLOW = 0.668;

/* Illuminance (klx) on a surface facing up (row 0) or down (row 1),
   E = pi * mean L over the rings. */
vec3 sky_illuminance(int row) {
    vec3 sum = vec3(0.0);
    for (int j = 0; j < SKY_FRAME_RINGS; j++)
        sum += texelFetch(sampler2D(rings_tex, fetch_smp), ivec2(j, row), 0).rgb;
    return SKY_PI * sum / float(SKY_FRAME_AZIMUTHS * SKY_FRAME_RINGS);
}

void main() {
    int texel = int(gl_FragCoord.x);
    vec3 o = vec3(0.0, planet.x + planet.z, 0.0);
    vec3 t_sun = sky_transmittance(o.y, max(sun.y, 0.0));
    /* Disc extinction remains finite at sunset; direct_flux is already zero
       for a sun below the horizon. Scattered sky still uses the actual sun. */
    vec3 e_sun = solar.rgb * t_sun * visible_flux.rgb;
    /* Disc-integrated corona as upper-hemisphere fill, including it in
       horizontal illuminance and in the same meter the tone map reads. */
    float corona = moon.z * dot(solar.rgb * t_sun, vec3(1.0 / 3.0)) * max(sun.y, 0.0) * sun_up.w;
    if (texel == 0) {
        frag = vec4(sky_illuminance(0) + corona, 1.0);
    } else if (texel == 1) {
        frag = vec4(sky_illuminance(1), 1.0);
    } else if (texel == 2) {
        frag = vec4(e_sun, 1.0);
    } else {
        /* Metered on the sky's light alone (sky_common.glsl, meter).
           Metering on the ground's light itself would lose the direct sun at
           second contact and brighten the sky on screen as it goes dark. */
        float e = meter_light(sky_illuminance(0) + corona);
        /* Toward the solar filter's fixed exposure, linearly: the garden
           fades evenly to dark, and the sun resolves at the end. */
        float exposure = mix(SKY_PI / 100.0 * METER_KEY * pow(100.0 / e, METER_FOLLOW),
                             visible_flux.w / max(t_sun.g, 1.0e-6), moon.w);
        frag = vec4(log2(exposure), t_sun);
    }
}
@end

@program sky_frame sky_table_vs sky_frame_fs
