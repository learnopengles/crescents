/* The physical sky (graphics/sky.h) with the eclipsed sun, its corona,
   prominences and the point-source sky, the tone map, and the debug views. Colours in the scene
   target are stored after exposure: kcd/m^2 scaled by the exposure encoded in frame texel 3,
   in linear Rec.2020 primaries (sky_common.glsl). Its alpha is the sun's
   share of the pixel (see sky_fs) and 0 elsewhere. */

@ctype mat4 fmat4
@include fullscreen.glsl
@include sky_common.glsl

/* ---- the mean corona: shared by the sky and the tone map's adaptation ---- */

@block corona_mean
const float CORONA_END_R = 12.0; /* solar radii; the corona's fade reaches 0 here */

/* Baumbach's corona, in units of corona_unit; r >= 1. F: sunlight scattered
   by dust, smooth. K: scattered by electrons, carries the structure.
   sky_corona_beam_share integrates the same powers for the light on the ground. */
float corona_f(float r) {
    return corona_coeff.x * pow(r, -2.5);
}

float corona_k(float r) {
    return corona_coeff.y * pow(r, -7.0) + corona_coeff.z * pow(r, -17.0);
}

float baumbach(float r) {
    return corona_f(r) + corona_k(r);
}

float corona_fade(float r) {
    return 1.0 - smoothstep(3.0, CORONA_END_R, r);
}

@end

@block corona_scale
/* 1e-6 of the mean over the channels of the disc-centre luminance seen
   through the air (kcd/m^2): photosphere above the atmosphere times T_sun. */
float corona_unit(vec3 photosphere_rgb, vec3 t_sun) {
    return dot(photosphere_rgb * t_sun, vec3(1.0 / 3.0)) * 1.0e-6;
}
@end

/* ---- sky: one full-screen triangle at the far plane ---------------------- */

@block camera_ray
vec3 view_ray(vec2 xy) {
    return normalize((xy.x * ray_x.xyz + xy.y * ray_y.xyz) + ray_forward.xyz);
}
@end

@block sun_disc
vec2 sun_disc_xy(vec3 dir, float fwd) {
    return vec2(dot(dir, sun_right.xyz), dot(dir, sun_up.xyz)) / (max(fwd, 1.0e-6) * sun.w);
}
@end

@vs sky_vs
layout(location=0) out vec2 clip_xy;

void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2)) * 2.0 - 1.0;
    clip_xy = p;
    gl_Position = vec4(p, 1.0, 1.0);
}
@end

@fs sky_fs
@include_block sky_view_map
@include_block colour_spaces

layout(binding=0) uniform sky_fs_params {
    vec4 ray_x, ray_y, ray_forward;
    vec4 sun;         /* xyz: unit direction to the sun's centre, w: tan(sun radius) */
    vec4 sun_right;   /* xyz: disc +x direction, w: px, one scene pixel in disc units */
    vec4 sun_up;      /* xyz: disc +y direction, w: SUN_CLAMP */
    vec4 moon;        /* xy: moon centre (disc units), z: moon/sun radius ratio k */
    vec4 limb_u;      /* rgb: limb darkening U per channel */
    vec4 limb_v;      /* rgb: limb darkening V per channel */
    vec4 photosphere; /* rgb: disc-centre luminance above the atmosphere, kcd/m^2 */
    vec4 corona_coeff; /* Baumbach coefficients from world/sky.h */
};
@include_block corona_mean
@include_block corona_scale
@include_block camera_ray
@include_block sun_disc
layout(binding=0) uniform texture2D sky_view_tex; /* table 4 */
layout(binding=1) uniform texture2D frame_tex;    /* table 5 */
layout(binding=0) uniform sampler sky_view_smp;
@include_block sky_view_lookup

layout(location=0) in vec2 clip_xy;
layout(location=0) out vec4 frag;
layout(location=1) out float sky_mask; /* 1 on sky, 0 on geometry: the tone map's sky mask */

const vec3 REC709 = vec3(0.2126, 0.7152, 0.0722); /* luminance of a linear sRGB colour: the sky model's */
const vec3 CHROMOSPHERE_RGB = vec3(1.0, 0.22, 0.30) / dot(vec3(1.0, 0.22, 0.30), REC709);
const float PROMINENCE_END_R = 1.1;  /* above the tallest prominence */
/* Prominence luminance, in units of the inner corona; chosen so they show pink beside the corona (real ones are of the order of its brightness). */
const float PROMINENCE_GAIN = 0.6;

/* THE MOON'S LIMB. Its radius at angle theta around its centre is k (1 + h):
   five octaves of smooth periodic value noise (64 to 1024 cells per turn,
   relative amplitudes RELIEF_AMPS), shifted to zero mean and scaled to an
   RMS of 7.3e-4 (0.7 arc seconds of mountains and valleys on a 960 arc
   second radius). Valleys are 1 to 3 degrees wide, the size that splits the
   last sliver of sun into beads. A statistical limb, not the real lunar
   profile. RELIEF_MEAN and RELIEF_SCALE were measured from this exact hash
   over 200,000 angles; the extremes of h are -2.53e-3 and +2.10e-3. */
const float RELIEF_AMPS[5] = float[5](0.6, 1.0, 0.8, 0.5, 0.3);
const float RELIEF_MEAN  = -0.064652;
const float RELIEF_SCALE = 9.67211e-4;
const float RELIEF_REACH = 3.0e-3; /* above k |h| = 2.67e-3 */

float relief_value(uint n) {
    uint h = n * 0x9e3779b9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return float(h >> 8) * (2.0 / 16777216.0) - 1.0;
}

/* Smooth value noise round a circle: `cells` per turn, hash values
   base .. base + cells - 1, periodic in turns 0..1. */
float ring_value(float turns, uint cells, uint base) {
    float t = turns * float(cells);
    float i = floor(t), f = t - i;
    uint i0 = uint(i) % cells;
    return mix(relief_value(base + i0), relief_value(base + (i0 + 1u) % cells), f * f * (3.0 - 2.0 * f));
}

/* h at the angle of `from_moon`, a disc offset from the moon's centre. */
float moon_relief(vec2 from_moon) {
    float turns = fract(atan(from_moon.y, from_moon.x) / (2.0 * SKY_PI));
    /* Octave o has 64 << o cells after the cells of the octaves before it;
       written out, not looped (Safari: see sun_map.glsl). */
    float sum = 0.0;
    sum += ring_value(turns, 64u, 0u) * RELIEF_AMPS[0];
    sum += ring_value(turns, 128u, 64u) * RELIEF_AMPS[1];
    sum += ring_value(turns, 256u, 192u) * RELIEF_AMPS[2];
    sum += ring_value(turns, 512u, 448u) * RELIEF_AMPS[3];
    sum += ring_value(turns, 1024u, 960u) * RELIEF_AMPS[4];
    return (sum - RELIEF_MEAN) * RELIEF_SCALE;
}

/* THE DISC'S SHARE OF A PIXEL. The pixel is cut into strips that run along
   one pixel axis, the one that crosses the edge more steeply. On a strip's
   line p + a s (a: one pixel step in disc units, s from -0.5 to 0.5) the sun
   and the moon are exact intervals of s, and the moon's relief is taken where
   the line crosses the limb. So pixels that share a line agree on where the
   edge is, and the sum over the screen is the true area wherever the pixel
   grid falls: a sliver far thinner than a pixel keeps its light while the
   camera moves. */
const float RELIEF_STRIPS = 326.0; /* per radian of limb: two per cell of the finest octave */

/* The part of the line p + a s inside a circle: s from x to y. Both are far
   beyond the pixel when the line misses the circle. */
vec2 chord(vec2 p, vec2 a, vec2 centre, float radius) {
    vec2 f = p - centre;
    float aa = dot(a, a), b = dot(f, a);
    float disc = b * b - aa * (dot(f, f) - radius * radius);
    if (disc < 0.0) return vec2(1.0e9);
    float d = sqrt(disc);
    return vec2(-b - d, -b + d) / aa;
}

/* The photosphere on the strip from s = lo to hi, per channel: its length
   times the limb darkening at its middle (not at the pixel's centre, which
   may lie far from a thin sliver). */
vec3 sun_piece(vec2 p, vec2 a, float lo, float hi) {
    vec2 q = p + a * (0.5 * (lo + hi));
    float mu = sqrt(max(1.0 - dot(q, q), 0.0));
    return max(hi - lo, 0.0) * (1.0 - limb_u.rgb * (1.0 - mu) - limb_v.rgb * (1.0 - mu * mu));
}

/* Helmet streamers near solar maximum, irregular round the limb: close pairs
   at 15/36, 166/182 and 323/343 degrees, coronal holes from 36 to 95 and
   from 262 to 323 degrees. Base: x position angle (rad), y half-width at the
   base, z half-width of the stalk, w cusp height (solar radii). */
const vec4 STREAMER_BASE[11] = vec4[](
    vec4(0.261799, 0.45, 0.09, 2.2), vec4(0.628319, 0.45, 0.08, 1.8), vec4(1.658063, 0.50, 0.14, 2.5),
    vec4(2.234021, 0.35, 0.08, 2.0), vec4(2.897247, 0.30, 0.07, 1.7), vec4(3.176499, 0.40, 0.14, 2.4),
    vec4(3.874631, 0.32, 0.09, 1.9), vec4(4.241150, 0.27, 0.07, 1.6), vec4(4.572763, 0.40, 0.12, 2.6),
    vec4(5.637413, 0.45, 0.14, 2.1), vec4(5.986479, 0.30, 0.07, 1.7));
/* x lean (rad, reached far out), y strength, z power of the radial gain
   min(r, 4)^z. Unequal: strong at 95, 182 and 323 degrees, weak at 15, 36,
   166 and 343. The strong ones stand about 2 times above the holes at the
   base and 2.4 times in total light at r = 2; all fade into F by r = 4. */
const vec3 STREAMER_RISE[11] = vec3[](
    vec3(0.05, 0.30, 0.40), vec3(0.15, 0.25, 0.30), vec3(0.12, 0.80, 0.20),
    vec3(-0.08, 0.55, 0.40), vec3(-0.15, 0.30, 0.30), vec3(0.10, 0.80, 0.20),
    vec3(0.12, 0.50, 0.40), vec3(-0.05, 0.45, 0.25), vec3(0.20, 0.60, 0.45),
    vec3(-0.15, 0.80, 0.20), vec3(0.08, 0.25, 0.20));
const float CORONA_GAP = 0.25; /* the mean level between the streamers */
/* Rays all round the limb, between the streamers too: value noise of 90 and
   220 cells per turn (amplitudes 1, 0.6), minus its exact mean over the turn
   and scaled to about -1..1, along angles bent by a 5-cell lean of up to
   0.12 rad that grows with height. */
const uint  RAYS_SEED     = 0x40000000u;
const float RAYS_MEAN     = -0.042802;
const float RAYS_SCALE    = 0.66;
const float RAYS_CONTRAST = 0.30;
const float RAYS_LEAN     = 0.12;
/* Threads: value noise per foot-point radian, three octaves; the amplitudes
   1, 0.6, 0.35 scaled by 0.6 so the noise spans about -1..1. */
const vec3 THREAD_CELLS = vec3(25.0, 60.0, 140.0);
const vec3 THREAD_AMPS  = vec3(0.6, 0.36, 0.21);
const float THREAD_CONTRAST = 0.35;

/* Octave o of streamer `seed`'s threads at foot-point u (rad). */
float thread_octave(float u, uint seed, uint o, float cells) {
    float t = u * cells;
    float i = floor(t), f = t - i;
    uint n = uint(int(i) + 65536) + (seed * 3u + o) * 131072u;
    return mix(relief_value(n), relief_value(n + 1u), f * f * (3.0 - 2.0 * f));
}

/* Fine rays of streamer `seed` at foot-point u (rad); zero mean. The octaves
   are written out, not looped (Safari: see sun_map.glsl). */
float thread_noise(float u, uint seed) {
    float sum = 0.0;
    sum += THREAD_AMPS[0] * thread_octave(u, seed, 0u, THREAD_CELLS[0]);
    sum += THREAD_AMPS[1] * thread_octave(u, seed, 1u, THREAD_CELLS[1]);
    sum += THREAD_AMPS[2] * thread_octave(u, seed, 2u, THREAD_CELLS[2]);
    return sum;
}

/* S(theta, r), the structure of K: the rayed gap level plus the streamers,
   divided by its exact angular mean without rays and threads (1.772454 =
   sqrt(pi) is the integral of exp(-x^2)), so S averages 1 over theta at
   every r (measured: within 0.8% with them). A streamer narrows from its
   base to a stalk at the cusp and leans; its threads keep their foot-point
   u = x * base width, so they converge into the stalk. */
/* Streamer i's terms of corona_structure's numerator (x) and denominator (y). */
vec2 streamer(int i, float theta, float r, float lift) {
    vec4 b = STREAMER_BASE[i];
    vec3 s = STREAMER_RISE[i];
    float q = 1.0 - smoothstep(1.0, b.w, r);
    float w = b.z + (b.y - b.z) * q * sqrt(q);
    float arc = theta - b.x - s.x * lift;
    arc -= 2.0 * SKY_PI * floor(arc / (2.0 * SKY_PI) + 0.5);
    float x = arc / w;
    float gain = s.y * pow(min(r, 4.0), s.z);
    return vec2(gain * exp(-x * x) * (1.0 + THREAD_CONTRAST * thread_noise(x * b.y, uint(i))),
                gain * w * (1.772454 / (2.0 * SKY_PI)));
}

float corona_structure(float theta, float r) {
    float lift = 1.0 - exp(-(r - 1.0) / 0.8);
    float turns = fract(theta / (2.0 * SKY_PI));
    float bent = fract(turns - RAYS_LEAN / (2.0 * SKY_PI) * lift * ring_value(turns, 5u, RAYS_SEED));
    float rays = (ring_value(bent, 90u, RAYS_SEED + 5u) + 0.6 * ring_value(bent, 220u, RAYS_SEED + 95u) -
                  RAYS_MEAN) * RAYS_SCALE;
    /* The 11 streamers are written out, not looped (Safari: see sun_map.glsl). */
    vec2 nd = vec2(CORONA_GAP * (1.0 + RAYS_CONTRAST * rays), CORONA_GAP);
    nd += streamer(0, theta, r, lift);
    nd += streamer(1, theta, r, lift);
    nd += streamer(2, theta, r, lift);
    nd += streamer(3, theta, r, lift);
    nd += streamer(4, theta, r, lift);
    nd += streamer(5, theta, r, lift);
    nd += streamer(6, theta, r, lift);
    nd += streamer(7, theta, r, lift);
    nd += streamer(8, theta, r, lift);
    nd += streamer(9, theta, r, lift);
    nd += streamer(10, theta, r, lift);
    return nd.x / nd.y;
}

/* Prominences: x anchor angle on the limb (rad, +x towards +y), y height,
   z width (solar radii), w 0 flame, 1 loop. */
const vec4 PROMINENCES[5] = vec4[](
    vec4(-1.658063, 0.090, 0.060, 0.0), vec4(-0.698132, 0.035, 0.030, 0.0),
    vec4(0.349066, 0.050, 0.080, 1.0), vec4(2.268928, 0.025, 0.040, 0.0),
    vec4(3.490659, 0.060, 0.050, 0.0));

/* Prominence q's share of the luminance at angle theta (rad), height z
   (solar radii) above the limb. */
float prominence(float theta, float z, vec4 q) {
    float arc = theta - q.x;
    arc -= 2.0 * SKY_PI * floor(arc / (2.0 * SKY_PI) + 0.5);
    vec2 u = vec2(arc / (0.5 * q.z), z / q.y); /* across -1..1, up 0..1 */
    float shape;
    if (q.w < 0.5) { /* a flame that narrows and leans as it rises */
        float x = abs(u.x - 0.3 * u.y * u.y * sin(5.0 * q.x)) / max(1.0 - 0.8 * u.y, 0.05);
        shape = (1.0 - smoothstep(0.5, 1.0, x)) * (1.0 - smoothstep(0.7, 1.0, u.y));
    } else { /* an arch of radius 0.8 */
        shape = 1.0 - smoothstep(0.1, 0.2, abs(length(u) - 0.8));
    }
    float strands = 0.6 + 0.4 * sin(11.0 * u.x + 7.0 * u.y + 5.0 * q.x) * sin(5.0 * u.y - 9.0 * u.x + 3.0 * q.x);
    return shape * strands * smoothstep(-0.3, 0.0, u.y);
}

/* Share 0..1 of the prominences' luminance at disc point p; written out,
   not looped (Safari: see sun_map.glsl). */
float prominences(vec2 p) {
    float theta = atan(p.y, p.x), z = length(p) - 1.0, sum = 0.0;
    sum += prominence(theta, z, PROMINENCES[0]);
    sum += prominence(theta, z, PROMINENCES[1]);
    sum += prominence(theta, z, PROMINENCES[2]);
    sum += prominence(theta, z, PROMINENCES[3]);
    sum += prominence(theta, z, PROMINENCES[4]);
    return min(sum, 1.0);
}

void main() {
    vec3 dir = view_ray(clip_xy);
    vec4 frame = texelFetch(sampler2D(frame_tex, sky_view_smp), ivec2(3, 0), 0);
    float exposure = exp2(frame.x);
    float px = sun_right.w;
    vec3 c = sky_view_luminance(dir, sun.xyz) * exposure;

    float sun_alpha = 0.0;
    float fwd = dot(dir, sun.xyz);
    vec2 xy = sun_disc_xy(dir, fwd);
    float r = length(xy);
    vec2 step_x = dFdx(xy), step_y = dFdy(xy); /* one pixel step in disc units */
    float horizon = clamp(dir.y / max(fwidth(dir.y), 1.0e-6) + 0.5, 0.0, 1.0);
    if (fwd > 0.0 && r < CORONA_END_R && horizon > 0.0) {
        /* Strips: one inside the disc or the sky, 4 on an edge, and enough
           to resolve the relief where the moon's rough edge can matter. */
        vec2 from_moon = xy - moon.xy;
        bool at_moon = abs(length(from_moon) - moon.z) < RELIEF_REACH + 2.0 * px;
        bool rough = at_moon && r < PROMINENCE_END_R + 2.0 * px;
        vec2 normal = at_moon ? from_moon : xy;
        bool along_x = abs(dot(normal, step_x)) > abs(dot(normal, step_y));
        vec2 a = along_x ? step_x : step_y, b = along_x ? step_y : step_x;
        int strips = at_moon || abs(r - 1.0) < 2.0 * px ? 4 : 1;
        if (rough) strips = clamp(int(ceil(length(b) / moon.z * RELIEF_STRIPS)), 4, 128);
        vec3 sun_cover = vec3(0.0); /* visible photosphere times limb darkening */
        float sky_cover = 0.0;      /* outside the moon */
        for (int j = 0; j < strips; j++) {
            vec2 p = xy + b * ((float(j) + 0.5) / float(strips) - 0.5);
            vec2 m = chord(p, a, moon.xy, moon.z);
            if (rough) { /* twice: the rough limb crosses the line at a slightly different angle */
                vec2 q = p + a * (abs(m.x) < abs(m.y) ? m.x : m.y);
                m = chord(p, a, moon.xy, moon.z * (1.0 + moon_relief(q - moon.xy)));
                q = p + a * (abs(m.x) < abs(m.y) ? m.x : m.y);
                m = chord(p, a, moon.xy, moon.z * (1.0 + moon_relief(q - moon.xy)));
            }
            vec2 s = chord(p, a, vec2(0.0), 1.0);
            float lo = max(s.x, -0.5), hi = min(s.y, 0.5);
            /* Clip each photosphere strip against the level horizon in disc
               coordinates, so even a subpixel rising/setting limb keeps its area. */
            float hy = sun.y + sun.w * (p.x * sun_right.y + p.y * sun_up.y);
            float dy = sun.w * (a.x * sun_right.y + a.y * sun_up.y);
            if (abs(dy) > 1.0e-12) {
                float edge = -hy / dy;
                if (dy > 0.0) lo = max(lo, edge); else hi = min(hi, edge);
            } else if (hy <= 0.0) hi = lo;
            sun_cover += sun_piece(p, a, lo, min(hi, m.x)) + sun_piece(p, a, max(lo, m.y), hi);
            sky_cover += 1.0 - max(min(m.y, 0.5) - max(m.x, -0.5), 0.0);
        }
        sun_cover /= float(strips);
        sky_cover /= float(strips);

        /* Photosphere, clamped; the rest of its energy goes to alpha for the
           glare (bloom.glsl). */
        vec3 lc = photosphere.rgb * frame.yzw;
        c += sun_cover * min(lc * exposure, vec3(sun_up.w));
        sun_alpha = sun_cover.g;

        if (sky_cover > 0.0) {
            /* Corona, chromosphere and prominences, in 1e-6 of the mean of the
               channels' disc-centre luminance; only outside the moon. */
            float unit = corona_unit(photosphere.rgb, frame.yzw);
            float rc = max(r, 1.0);
            vec3 light = vec3(unit * corona_fade(r) *
                              (corona_f(rc) + corona_k(rc) * corona_structure(atan(xy.y, xy.x), rc)));
            if (r < PROMINENCE_END_R + px) {
                float ring = max(0.0, clamp((r - 1.0) / px + 0.5, 0.0, 1.0) +
                                      clamp((1.005 - r) / px + 0.5, 0.0, 1.0) - 1.0);
                float flames = 0.0;
                flames += 0.25 * prominences(xy + vec2(-0.5, -0.5) * 0.5 * px);
                flames += 0.25 * prominences(xy + vec2( 0.5, -0.5) * 0.5 * px);
                flames += 0.25 * prominences(xy + vec2(-0.5,  0.5) * 0.5 * px);
                flames += 0.25 * prominences(xy + vec2( 0.5,  0.5) * 0.5 * px);
                light += CHROMOSPHERE_RGB * (unit * baumbach(1.0)) * (16.0 * ring + PROMINENCE_GAIN * flames);
            }
            /* The air reddens the corona as it does the disc: unit carries the
               channels' mean transmittance, so this changes colour only. */
            light *= frame.yzw / max(dot(frame.yzw, vec3(1.0 / 3.0)), 1.0e-30);
            c += light * sky_cover * exposure * horizon;
        }
    }
    /* All of the above is the sky model's, in sRGB primaries. */
    frag = vec4(LINEAR_SRGB_TO_LINEAR_REC2020 * c, sun_alpha);
    sky_mask = 1.0;
}
@end

@program sky sky_vs sky_fs

/* ---- point sources: a small instanced angular billboard per source --------
   O(sources * sprite area), rather than O(sources * screen pixels).
   No vertex buffers or geometry uploads; only the CPU-rotated uniform table.
   No texture reads in loops (including on Safari). */
@vs sources_vs
layout(binding=0) uniform sources_vs_params {
    mat4 view_proj;
    vec4 source_shape; /* x: angular Gaussian sigma */
    vec4 directions[52]; /* xyz: world unit direction; w: airless illuminance, klx */
    vec4 colours[52];    /* linear sRGB of unit luminance */
};
layout(location=0) out vec3 ray;
layout(location=1) flat out vec4 point;
layout(location=2) flat out vec3 colour;
void main() {
    point = directions[gl_InstanceIndex];
    colour = colours[gl_InstanceIndex].rgb;
    vec3 ref = abs(point.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 right = normalize(cross(point.xyz, ref));
    vec3 up = cross(right, point.xyz);
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1)) * 2.0 - 1.0;
    ray = point.xyz + 5.0 * source_shape.x * (corner.x * right + corner.y * up);
    vec4 clip = view_proj * vec4(ray, 0.0);
    /* Keep sprites at the sky depth; reject centres below the horizon and
       behind the camera before their fragments can cost anything. */
    gl_Position = point.y > 0.0 && clip.w > 0.0 ? vec4(clip.xy, clip.w, clip.w) : vec4(2.0, 2.0, 1.0, 1.0);
}
@end

@fs sources_fs
@include_block sky_view_map
@include_block sky_table_sizes
@include_block colour_spaces
layout(binding=1) uniform sources_fs_params {
    vec4 atmosphere; /* ground radius, top radius, observer height (km), sigma */
};
layout(binding=0) uniform texture2D source_transmittance_tex;
layout(binding=1) uniform texture2D source_frame_tex;
layout(binding=0) uniform sampler source_smp;
layout(location=0) in vec3 ray;
layout(location=1) flat in vec4 point;
layout(location=2) flat in vec3 colour;
layout(location=0) out vec4 frag;
void main() {
    vec3 dir = normalize(ray);
    vec3 delta = dir - point.xyz;
    float a2 = dot(delta, delta) / (atmosphere.w * atmosphere.w);
    if (dir.y <= 0.0 || a2 > 25.0) discard; /* discarded flux < 4e-6 */
    /* Bruneton table 1, same map as sky_transmittance_uv, evaluated along
       THIS source's direction. No reuse of the sun's RGB transmittance. */
    float r = atmosphere.x + atmosphere.z;
    float big_h = sqrt(atmosphere.y * atmosphere.y - atmosphere.x * atmosphere.x);
    float rho = sqrt((r - atmosphere.x) * (r + atmosphere.x));
    float d = -r * point.y + sqrt(r*r*(point.y*point.y - 1.0) + atmosphere.y*atmosphere.y);
    vec2 unit = vec2((d - (atmosphere.y-r)) / (rho+big_h-(atmosphere.y-r)), rho/big_h);
    vec2 uv = (0.5 + unit * (SKY_TRANSMITTANCE_SIZE - 1.0)) / SKY_TRANSMITTANCE_SIZE;
    vec3 t = textureLod(sampler2D(source_transmittance_tex, source_smp), uv, 0.0).rgb;
    float exposure = exp2(texelFetch(sampler2D(source_frame_tex, source_smp), ivec2(3, 0), 0).x);
    float light = point.w / (2.0 * SKY_PI * atmosphere.w * atmosphere.w) * exp(-0.5 * a2);
    /* Saturate only at the RGBA16F storage limit, so a bright source at
       high zoom cannot write infinity into the tone map. */
    frag = vec4(min(LINEAR_SRGB_TO_LINEAR_REC2020 * (colour * t * light * exposure), vec3(65504.0)), 0.0);
}
@end
@program sources sources_vs sources_fs

/* ---- tone map: resolved HDR scene after exposure plus glare to the swapchain ---- */

@vs tonemap_vs
@include_block sky_view_map
@include_block meter
@include_block corona_scale
layout(binding=0) uniform tonemap_vs_params {
    vec4 photosphere; /* rgb: disc-centre luminance, w: canvas headroom */
    vec4 filter_mode; /* x: the solar filter's strength, 0 off to 1 on */
};
layout(binding=1) uniform texture2D tone_frame_tex;
layout(binding=1) uniform sampler tone_frame_smp;
layout(location=0) out vec2 uv;
layout(location=1) flat out vec4 tone_frame;

/* Preserve the display transform's frame inputs from the half-float table. */
void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    uv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);

    vec4 frame = texelFetch(sampler2D(tone_frame_tex, tone_frame_smp), ivec2(3, 0), 0);
    float unit = corona_unit(photosphere.rgb, frame.yzw);
    float fade = 0.0;
    if (filter_mode.x < 1.0) {
        float e = meter_light(texelFetch(sampler2D(tone_frame_tex, tone_frame_smp), ivec2(0, 0), 0).rgb);
        fade = (1.0 - filter_mode.x) *
               smoothstep(0.0, 1.0, log2(LIFT_START_KLX / e) / log2(LIFT_START_KLX / LIFT_FULL_KLX));
    }
    tone_frame = vec4(unit, exp2(frame.x), fade, log2(photosphere.w));
}
@end

@fs tonemap_fs
@include_block colour_spaces

layout(binding=1) uniform tonemap_fs_params {
    vec4 ray_x, ray_y, ray_forward; /* as the sky program's */
    vec4 sun;           /* xyz: unit direction to the sun's centre, w: tan(sun radius) */
    vec4 sun_right, sun_up; /* xyz: disc axes */
    vec4 moon;          /* xy: moon centre in disc units, z: moon/sun radius ratio */
    vec4 glare;         /* x: 1 - g, y: g / levels * the glare chain's scale */
    vec4 display;       /* x: 1 on the float display-p3 canvas, else 0 (8-bit sRGB);
                           y: the solar filter's strength, 0 off to 1 on;
                           z: 1 if the screen shows Display P3;
                           w: 1 to adapt only inside the moon's disc (HDR) */
    vec4 corona_coeff; /* Baumbach coefficients from world/sky.h */
};
@include_block corona_mean
@include_block camera_ray
@include_block sun_disc
layout(binding=0) uniform texture2D scene_tex;
layout(binding=2) uniform texture2D glare_tex; /* bloom.glsl's level 0 */
layout(binding=3) uniform texture2D sky_tex;   /* the scene's sky mask, 0..1 */
layout(binding=0) uniform sampler scene_smp;

layout(location=0) in vec2 uv;
layout(location=1) flat in vec4 tone_frame;
layout(location=0) out vec4 frag;

/* Troy Sobotka's AgX display transform using the matrices and contrast
   polynomial from three.js AgXToneMapping (MIT, see platforms/web/assets/NOTICES.txt).
   The input is linear Rec.2020. GLSL mat3 constructors take columns.
   Row sums of one preserve neutral colours. */
/* Exact, from the primaries (D65); rows sum to one. The float canvas is
   tagged display-p3, so everything written to it is in P3 primaries. */
const mat3 LINEAR_REC2020_TO_LINEAR_P3 = mat3(
    vec3( 1.343578252584, -0.065297452789,  0.002821787262),
    vec3(-0.282179670526,  1.075787915849, -0.019598494524),
    vec3(-0.061398582058, -0.010490463059,  1.016776707263));
const mat3 LINEAR_SRGB_TO_LINEAR_P3 = mat3(
    vec3(0.822461968714, 0.033194198851, 0.017082630721),
    vec3(0.177538031286, 0.966805801149, 0.072397440664),
    vec3(0.0,            0.0,            0.910519928615));
const mat3 AGX_INSET = mat3(
    vec3(0.856627153315983,  0.137318972929847,  0.11189821299995),
    vec3(0.0951212405381588, 0.761241990602591,  0.0767994186031903),
    vec3(0.0482516061458583, 0.101439036467562,  0.811302368396859));
const mat3 AGX_OUTSET = mat3(
    vec3( 1.1271005818144368,  -0.1413297634984383,  -0.14132976349843826),
    vec3(-0.11060664309660323,  1.157823702216272,   -0.11060664309660294),
    vec3(-0.016493938717834573, -0.016493938717834257, 1.2519364065950405));

/* log2 window around 0.18 middle grey: -10 to +6.5 stops. */
const float AGX_MIN_EV = -12.47393;
const float AGX_MAX_EV = 4.026069;

vec3 agx_contrast(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 +
           0.1191 * x - 0.00232;
}

/* AgX's formed image: display-linear in Rec.2020 primaries, not yet clamped. */
vec3 agx_formed(vec3 color) {
    color = AGX_INSET * color;
    color = clamp((log2(max(color, 1e-10)) - AGX_MIN_EV) / (AGX_MAX_EV - AGX_MIN_EV), 0.0, 1.0);
    color = AGX_OUTSET * agx_contrast(color);
    return pow(max(color, vec3(0.0)), vec3(2.2));
}

/* SDR: display-linear sRGB in [0, 1]. */
vec3 agx(vec3 color) {
    return clamp(LINEAR_REC2020_TO_LINEAR_SRGB * agx_formed(color), 0.0, 1.0);
}

/* The float canvas: display-linear P3, paper white 1, up to `headroom`.
   The formed image is clamped to the screen's gamut (P3, or sRGB on an sRGB
   screen, so that one shows what the 8-bit canvas would), then scaled by a
   gain that depends only on the brightest inset channel, so each pixel keeps
   AgX's colour, including its path to white. The gain is exactly 1 at or
   below scene value 1 (display 0.59, 2.5 stops over middle grey) and rises
   smoothly in log2 to the full headroom at AGX_MAX_EV + 2 log2(headroom),
   where AgX alone has long reached white; the curve's log-log slope stays
   near its value at the knee, so the highlights gain no extra contrast. At
   headroom 1 this is the SDR curve. */
vec3 agx_extended(vec3 color, float stops, bool p3) {
    vec3 formed = agx_formed(color);
    vec3 c = p3 ? clamp(LINEAR_REC2020_TO_LINEAR_P3 * formed, 0.0, 1.0)
                : LINEAR_SRGB_TO_LINEAR_P3 * clamp(LINEAR_REC2020_TO_LINEAR_SRGB * formed, 0.0, 1.0);
    vec3 inset = AGX_INSET * color;
    float u = log2(max(max(inset.r, inset.g), max(inset.b, 1e-10)));
    return c * exp2(stops * smoothstep(0.0, AGX_MAX_EV + 2.0 * stops, u));
}

/* The dark-end lift. AgX's contrast (d log display / d log scene) grows in
   the dark: 0.99 one stop under middle grey (0.18), 1.44 three stops under,
   1.86 five under. In daylight that is the look it is built for; at totality
   it crushes the ground against the sky: the stone path, 5.6 stops under,
   is 0.22 times the sky 30 degrees up (3.4 under) in the scene but 0.07
   times on screen. The eye adapted to that dim light does not see it so. So
   in dim light a pixel's distance below middle grey, in stops, shrinks by
   LIFT, its colour ratios kept: at 0.2 the path is 0.15 times the sky on
   screen and four times as bright, the sky twice, and the horizon's glow,
   near middle grey, the same. LIFT_KNEE stops under middle grey the lift
   eases in, quadratic in stops, so value and slope are continuous there;
   further down it is the plain power law, 3.5% (LIFT_KNEE / 2 times LIFT
   stops) less. Middle grey and everything above are left exactly as they
   were. The returned factor scales a pixel of luminance y; `dim` is LIFT
   times the fade-in (sky_common.glsl, meter). */
const float LIFT      = 0.2;
const float LIFT_KNEE = 0.5;

float dark_lift(float y, float dim) {
    float s = min(log2(max(y, 1.0e-10) / 0.18), 0.0);
    float k = s > -LIFT_KNEE ? s * s / (2.0 * LIFT_KNEE) : -s - 0.5 * LIFT_KNEE;
    return exp2(dim * k);
}

/* The sRGB transfer curve; values above 1 (the float canvas's headroom)
   continue on its power segment, as CSS Color 4 extends it. */
vec3 srgb_encode(vec3 linear) {
    vec3 low  = linear * 12.92;
    vec3 high = 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055;
    return mix(low, high, step(vec3(0.0031308), linear));
}

/* Uniform in [0, 1) from the pixel coordinate (lowbias32 of a packed key). */
float pixel_noise(vec2 pixel) {
    uvec2 p = uvec2(pixel);
    uint h = p.x * 0x8da6b343u ^ p.y * 0xd8163841u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return float(h >> 8) * (1.0 / 16777216.0);
}

void main() {
    vec3 scene = texture(sampler2D(scene_tex, scene_smp), uv).rgb;
    vec3 glow  = texture(sampler2D(glare_tex, scene_smp), uv).rgb;
    /* Over the moon, the gain darkens its disc. On SDR it also compresses the
       bright inner corona, to 4 times paper white before the tone curve.
       Only the sky receives this gain. */
    const float CORONA_ADAPT_WHITE = 4.0;
    vec3 dir = view_ray(vec2(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y));
    float fwd = dot(dir, sun.xyz);
    vec2 xy = sun_disc_xy(dir, fwd);
    float outside = 0.0;
    if (display.w > 0.5) {
        /* Evaluate the limb derivative before testing individual pixels. */
        float r_moon = length(xy - moon.xy) / moon.z;
        outside = clamp((r_moon - 1.0) / max(fwidth(r_moon), 1.0e-6) + 0.5, 0.0, 1.0);
    }
    float gain = 1.0;
    float r = length(xy);
    if (fwd > 0.0 && dir.y > 0.0 && r < CORONA_END_R && outside < 1.0) {
        float sky_cover = textureLod(sampler2D(sky_tex, scene_smp), uv, 0.0).r;
        if (sky_cover > 0.0) {
            float corona = tone_frame.x * baumbach(max(r, 1.0)) * corona_fade(r);
            float lit = corona * tone_frame.y;
            float gain_moon = 1.0 / (1.0 + lit / CORONA_ADAPT_WHITE);
            float gain_corona = display.w > 0.5 ? 1.0 : gain_moon;
            gain = mix(1.0, gain_moon + (gain_corona - gain_moon) * outside, sky_cover);
        }
    }

    vec3 exposed = scene * glare.x + glow * glare.y;
    float dim = LIFT * tone_frame.z;
    float lift = dim > 0.0 ? dark_lift(dot(exposed, REC2020_LUMINANCE), dim) : 1.0;
    exposed *= lift * gain;
    /* The filter's colour is per sRGB channel: applied there, it filters
       exactly as it was chosen. */
    vec3 tint = mix(vec3(1.0), vec3(1.0, 0.55, 0.12), display.y);
    exposed = LINEAR_SRGB_TO_LINEAR_REC2020 * (tint.rgb * (LINEAR_REC2020_TO_LINEAR_SRGB * exposed));
    vec3 c;
    if (display.x > 0.5) {
        c = srgb_encode(agx_extended(exposed, tone_frame.w, display.z > 0.5));
    } else {
        c = srgb_encode(agx(exposed));
    }
    /* One 8-bit step of dither on both canvases: some compositors (Android)
       still take the float canvas through 8 bits. */
    frag = vec4(c + (pixel_noise(gl_FragCoord.xy) - 0.5) / 255.0, 1.0);
}
@end

@program tonemap tonemap_vs tonemap_fs

/* ---- debug view: a receiver's shadow as linear grey, for numeric checks -- */

@vs debug_vs
@include_block fullscreen_uv
@end

@fs debug_fs
layout(binding=0) uniform texture2D shadow_tex;
layout(binding=0) uniform sampler shadow_smp;

layout(binding=0) uniform debug_fs_params {
    vec4 view;   /* xy: framebuffer size in pixels, w: scale from accumulated shadow to occluded fraction */
    vec4 square; /* xy: centre (x, z), z: side shown */
    vec4 map_u;  /* the receiver's texture uv = (dot(p, u.xyz) + u.w, dot(p, v.xyz) + v.w) */
    vec4 map_v;
};

layout(location=0) in vec2 uv;
layout(location=0) out vec4 frag;

/* The centred square of side min(w, h) pixels (left/top edge at
   floor((w - side) / 2), floor((h - side) / 2)) shows the receiver's R
   (every caster) over the square in x, z of
   side square.z around square.xy: column 0 is the smallest x, the top row
   the smallest z, and pixel (c, r) samples the point
   (cx - side/2 + (c + 0.5) * side / n, cz - side/2 + (r + 0.5) * side / n).
   Black outside. No exposure, no sRGB encode. */
void main() {
    float side_px = min(view.x, view.y);
    /* Pixel position inside the square; pixel centres land on k + 0.5. */
    vec2 px = uv * view.xy - floor(0.5 * (view.xy - side_px));
    vec2 xz = square.xy + (px / side_px - 0.5) * square.z;
    vec3 p = vec3(xz.x, 0.0, xz.y); /* the receivers' maps do not depend on y */
    vec2 at = vec2(dot(p, map_u.xyz) + map_u.w, dot(p, map_v.xyz) + map_v.w);
    float history = texture(sampler2D(shadow_tex, shadow_smp), at).r;
    float lit = 1.0 - clamp(history * view.w, 0.0, 1.0);
    bool inside = all(greaterThanEqual(px, vec2(0.0))) && all(lessThan(px, vec2(side_px)));
    frag = vec4(vec3(inside ? lit : 0.0), 1.0);
}
@end

@program debug debug_vs debug_fs

/* ---- sky probe: table 4 and table 5 as 24-bit log codes, for numeric checks */

@fs probe_fs
@include_block sky_view_map

layout(binding=0) uniform probe_fs_params {
    vec4 view; /* xy: framebuffer size in pixels, z: mode (1 luminance Y, 2 R, 3 G, 4 B) */
    vec4 sun;  /* xyz: unit direction to the sun's centre */
};
layout(binding=0) uniform texture2D sky_view_tex; /* table 4 */
layout(binding=1) uniform texture2D frame_tex;    /* table 5 */
layout(binding=0) uniform sampler sky_view_smp;
@include_block sky_view_lookup

layout(location=0) in vec2 uv;
layout(location=0) out vec4 frag;

/* Pixel (i, j), j from the top, of a W x H framebuffer:
   i < 8 and j < 8: the calibration code 0x123456;
   j >= H - 16:     frame texel floor(4 i / W) in base units (texels 0-2 lux,
                    texel 3 the exposure for cd/m^2, in every mode);
   otherwise:       sky luminance in cd/m^2 towards az = 2 pi (i + 0.5) / W,
                    el = pi / 2 - pi (j + 0.5) / H.
   Code n = round(clamp((log2(q) + 24) / 48, 0, 1) * (2^24 - 1)), as the
   bytes (n >> 16, n >> 8 & 255, n & 255). No exposure, sRGB or dither. */
void main() {
    vec2 px = floor(uv * view.xy);
    float n;
    if (px.x < 8.0 && px.y < 8.0) {
        n = float(0x123456);
    } else {
        vec3 q;
        bool exposure = false;
        if (px.y >= view.y - 16.0) {
            int texel = int(floor(4.0 * px.x / view.x));
            vec4 f = texelFetch(sampler2D(frame_tex, sky_view_smp), ivec2(texel, 0), 0);
            exposure = texel == 3;
            q = exposure ? vec3(exp2(f.x) / 1000.0) : f.rgb * 1000.0;
        } else {
            float az = 2.0 * SKY_PI * (px.x + 0.5) / view.x;
            float el = 0.5 * SKY_PI - SKY_PI * (px.y + 0.5) / view.y;
            q = sky_view_luminance(vec3(cos(el) * sin(az), sin(el), cos(el) * cos(az)), sun.xyz) * 1000.0;
        }
        float mode = view.z;
        float value = exposure || mode == 2.0 ? q.r : mode == 1.0 ? dot(q, vec3(0.2126, 0.7152, 0.0722)) :
                      mode == 3.0 ? q.g : q.b;
        float x = clamp((log2(max(value, 1.0e-30)) + 24.0) / 48.0, 0.0, 1.0);
        n = floor(x * 16777215.0 + 0.5);
    }
    frag = vec4(floor(n / 65536.0), mod(floor(n / 256.0), 256.0), mod(n, 256.0), 255.0) / 255.0;
}
@end

@program probe debug_vs probe_fs
