/* Glare: an energy-conserving bloom chain of RGBA16F levels at 1/2 to 1/128
   of the scene target. The prefilter rebuilds the sun's energy above the
   clamp from the scene's alpha (see scene.glsl, sky_fs) and divides by the
   chain's scale so the sun stays inside half-float range; downsamples use
   the 13-tap filter of Jimenez (2014, "Call of Duty: Advanced Warfare");
   upsamples add a 3x3 tent of the smaller level into the larger one, so
   level 0 ends as the sum of every blurred level. Colours are the scene
   target's, linear Rec.2020 (sky_common.glsl). */

@include fullscreen.glsl
@include sky_common.glsl

@vs bloom_vs
@include_block fullscreen_uv
@end

/* The including shader declares src_tex and src_smp (linear, clamped). */
@block downsample13
vec4 downsample13(vec2 uv) {
    vec2 t = 1.0 / vec2(textureSize(sampler2D(src_tex, src_smp), 0));
    vec4 a = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(-2.0, 2.0), 0.0);
    vec4 b = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(0.0, 2.0), 0.0);
    vec4 c = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(2.0, 2.0), 0.0);
    vec4 d = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(-2.0, 0.0), 0.0);
    vec4 e = textureLod(sampler2D(src_tex, src_smp), uv, 0.0);
    vec4 f = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(2.0, 0.0), 0.0);
    vec4 g = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(-2.0, -2.0), 0.0);
    vec4 h = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(0.0, -2.0), 0.0);
    vec4 i = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(2.0, -2.0), 0.0);
    vec4 j = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(-1.0, 1.0), 0.0);
    vec4 k = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(1.0, 1.0), 0.0);
    vec4 l = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(-1.0, -1.0), 0.0);
    vec4 m = textureLod(sampler2D(src_tex, src_smp), uv + t * vec2(1.0, -1.0), 0.0);
    /* Weights sum to one. */
    return 0.125 * e + 0.03125 * (a + c + g + i) + 0.0625 * (b + d + f + h) + 0.125 * (j + k + l + m);
}
@end

/* ---- prefilter: scene resolve -> level 0 ---------------------------------- */

@vs bloom_prefilter_vs
layout(binding=0) uniform bloom_prefilter_params {
    vec4 photosphere; /* rgb: disc-centre luminance above the atmosphere, kcd/m^2; w: SUN_CLAMP */
    vec4 scale;       /* x: 1 / the chain's scale */
};
layout(binding=1) uniform texture2D frame_tex; /* sky table 5 */
layout(binding=1) uniform sampler frame_smp;
@include_block colour_spaces

layout(location=0) out vec2 uv;
layout(location=1) flat out vec4 recovery;

void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    uv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    /* As in sky_fs, clamp in sRGB primaries. The excess is constant over
       the frame, so alpha can restore its share after filtering. */
    vec4 frame = texelFetch(sampler2D(frame_tex, frame_smp), ivec2(3, 0), 0);
    vec3 excess = max(photosphere.rgb * frame.yzw * exp2(frame.x) - photosphere.w, 0.0);
    recovery = vec4(LINEAR_SRGB_TO_LINEAR_REC2020 * excess, scale.x);
}
@end

@fs bloom_prefilter_fs
layout(binding=0) uniform texture2D src_tex;
layout(binding=0) uniform sampler src_smp;
@include_block downsample13

layout(location=0) in vec2 uv;
layout(location=1) flat in vec4 recovery;
layout(location=0) out vec4 frag;

void main() {
    vec4 s = downsample13(uv);
    frag = vec4((s.rgb + s.a * recovery.rgb) * recovery.w, 0.0);
}
@end

@program bloom_prefilter bloom_prefilter_vs bloom_prefilter_fs

/* ---- downsample: level i - 1 -> level i ----------------------------------- */

@fs bloom_down_fs
layout(binding=0) uniform texture2D src_tex;
layout(binding=0) uniform sampler src_smp;
@include_block downsample13

layout(location=0) in vec2 uv;
layout(location=0) out vec4 frag;

void main() {
    frag = vec4(downsample13(uv).rgb, 0.0);
}
@end

@program bloom_down bloom_vs bloom_down_fs

/* ---- upsample: level i += tent(level i + 1), additive blend --------------- */

@fs bloom_up_fs
layout(binding=0) uniform texture2D src_tex;
layout(binding=0) uniform sampler src_smp;

layout(location=0) in vec2 uv;
layout(location=0) out vec4 frag;

/* A 1:2:1 tent over linear taps gives four source texel weights along
   each axis. Pair adjacent weights into one bilinear lookup per pair. */
void main() {
    vec2 size = vec2(textureSize(sampler2D(src_tex, src_smp), 0));
    vec2 pos = uv * size - 0.5, base = floor(pos), f = pos - base;
    vec2 near_weight = 3.0 - 2.0 * f, far_weight = 1.0 + 2.0 * f;
    vec2 lo = (base - 0.5 + (2.0 - f) / near_weight) / size;
    vec2 hi = (base + 1.5 + f / far_weight) / size;
    vec3 a = textureLod(sampler2D(src_tex, src_smp), lo, 0.0).rgb;
    vec3 b = textureLod(sampler2D(src_tex, src_smp), vec2(hi.x, lo.y), 0.0).rgb;
    vec3 c = textureLod(sampler2D(src_tex, src_smp), vec2(lo.x, hi.y), 0.0).rgb;
    vec3 d = textureLod(sampler2D(src_tex, src_smp), hi, 0.0).rgb;
    vec3 top = near_weight.x * a + far_weight.x * b;
    vec3 bottom = near_weight.x * c + far_weight.x * d;
    frag = vec4((near_weight.y * top + far_weight.y * bottom) / 16.0, 0.0);
}
@end

@program bloom_up bloom_vs bloom_up_fs
