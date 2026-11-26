/* The sun shadow maps (graphics/sun_map.c): orthographic depth maps along
   the sun. The tree sun shadow map covers the crown (tree.glsl). The garden
   sun shadow map covers other casters (sun_share in lighting.glsl). Each caster module draws
   itself into them with its own vertex shader, sun_map_vs_uniforms and
   sun_map_fs. A reader declares sun_map_tex (with @image_sample_type depth)
   and sun_map_smp (with @sampler_type comparison) before
   @include_block sun_map_lookup; for sun_map_depth also sun_map_raw_tex
   (the same map, @image_sample_type unfilterable_float) and sun_map_raw_smp
   (@sampler_type nonfiltering). */

@block sun_map_vs_uniforms
layout(binding=0) uniform sun_map_vs_params {
    mat4 sun_view_proj;
    vec4 wind; /* x: time in seconds, y: strength 0..1, z: kind (as wind_pose) */
};
@end

/* Never runs: the map's pipelines have no colour target. */
@fs sun_map_fs
layout(location=0) out vec4 frag;

void main() {
    frag = vec4(0.0);
}
@end

@block sun_map_lookup
/* Where p falls in the map: xy its uv, z its depth less the bias. n_light:
   the unit surface normal on the side facing the sun, for the normal-offset
   bias. m: world to the map's clip space; params: x one texel (uv), y the
   normal offset (metres), z the depth bias, w the wide disc's radius (uv). */
vec3 sun_map_point(mat4 m, vec4 params, vec3 p, vec3 n_light) {
    vec4 c = m * vec4(p + n_light * params.y, 1.0);
    return vec3(0.5 + 0.5 * c.x, 0.5 - 0.5 * c.y, min(c.z - params.z, 1.0));
}

float sun_map_inside(vec2 uv) {
    return step(0.0, uv.x) * step(uv.x, 1.0) * step(0.0, uv.y) * step(uv.y, 1.0);
}

/* The depth tests of one 2x2 gather (x: texel (i, j + 1), y: (i + 1, j + 1),
   z: (i + 1, j), w: (i, j)), weighted by wx along i, i + 1 and wy along
   j, j + 1. */
float sun_map_weighted(vec4 g, vec2 wx, vec2 wy) {
    return dot(g, vec4(wx.x * wy.y, wx.y * wy.y, wx.y * wy.x, wx.x * wy.x));
}

/* The sun's visibility at world point p: 3x3 linear-filtered taps one texel
   apart, which weight the 4x4 texels b - 1 .. b + 2 around p by
   (1 - f, 1, 1, f) / 3 along each axis (b: the texel whose centre is the
   nearest below p, f: p's fraction past it). Read as four 2x2 gathers, centred
   on the texel corners b and b + 2: 16 texels instead of the taps' 36, which
   matters where the reads are scattered (in Safari they bound the blossoms).
   Outside the map: lit. */
float sun_visibility_at(vec3 q, vec4 params) {
    if (sun_map_inside(q.xy) == 0.0)
        return 1.0;
    vec2 t = q.xy / params.x - 0.5;
    vec2 b = floor(t), f = t - b;
    vec2 lo = b * params.x, hi = (b + 2.0) * params.x;
    vec2 wlx = vec2(1.0 - f.x, 1.0), whx = vec2(1.0, f.x);
    vec2 wly = vec2(1.0 - f.y, 1.0), why = vec2(1.0, f.y);
    float s = sun_map_weighted(textureGather(sampler2DShadow(sun_map_tex, sun_map_smp), vec2(lo.x, lo.y), q.z), wlx, wly) +
              sun_map_weighted(textureGather(sampler2DShadow(sun_map_tex, sun_map_smp), vec2(hi.x, lo.y), q.z), whx, wly) +
              sun_map_weighted(textureGather(sampler2DShadow(sun_map_tex, sun_map_smp), vec2(lo.x, hi.y), q.z), wlx, why) +
              sun_map_weighted(textureGather(sampler2DShadow(sun_map_tex, sun_map_smp), vec2(hi.x, hi.y), q.z), whx, why);
    return s / 9.0;
}

float sun_visibility(mat4 m, vec4 params, vec3 p, vec3 n_light) {
    return sun_visibility_at(sun_map_point(m, params, p, n_light), params);
}
@end

@block sun_map_depth
/* How far the map point q lies behind the first occluder at offset o (uv)
   from it; 0 where lit. last: the map's last texel index. */
float sun_depth_tap(vec3 q, vec4 params, int last, vec2 o) {
    ivec2 texel = clamp(ivec2(floor((q.xy + o) / params.x)), ivec2(0), ivec2(last));
    float occluder = texelFetch(sampler2D(sun_map_raw_tex, sun_map_raw_smp), texel, 0).r;
    return max(q.z - occluder, 0.0);
}

/* How far p lies behind the first occluder along the sun's direction,
   metres, averaged over a fixed disc of 8 taps of radius params.w (tap i at
   radius sqrt((i + 0.5) / 8), i golden angles round); 0 where lit and
   outside the map. metres: the map's depth range (its depth is linear).
   The taps are written out, not
   looped: Safari's WebGPU puts a progress counter in every shader loop on
   Apple GPUs, which can keep independent texture reads from overlapping. */
float sun_depth_behind(vec3 q, vec4 params, float metres) {
    if (sun_map_inside(q.xy) == 0.0)
        return 0.0;
    int last = int(1.0 / params.x) - 1;
    float r = params.w;
    float d = sun_depth_tap(q, params, last, vec2( 0.2500,  0.0000) * r) +
              sun_depth_tap(q, params, last, vec2(-0.3193,  0.2925) * r) +
              sun_depth_tap(q, params, last, vec2( 0.0489, -0.5569) * r) +
              sun_depth_tap(q, params, last, vec2( 0.4024,  0.5249) * r) +
              sun_depth_tap(q, params, last, vec2(-0.7385, -0.1306) * r) +
              sun_depth_tap(q, params, last, vec2( 0.6996, -0.4450) * r) +
              sun_depth_tap(q, params, last, vec2(-0.2340,  0.8705) * r) +
              sun_depth_tap(q, params, last, vec2(-0.4463, -0.8593) * r);
    return d / 8.0 * metres;
}
@end
