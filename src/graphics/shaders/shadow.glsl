/* Shadow accumulation (see graphics/shadow.c). Pass A, per receiver plane,
   counts in RG8 how many of this frame's sun samples are blocked: one hard
   shadow per sample, drawn by each caster module with its cast programs
   (cast.glsl); R by any caster, G by the tree. Pass B, here, folds those
   exact integer counts into the accumulated shadow (RG16F) in one blend. */

/* ---- pass B: history = count * gain + (1 - keep) * history ---------------- */

@include fullscreen.glsl
@vs shadow_history_vs
@include_block fullscreen_position
@end

@fs shadow_history_fs
@image_sample_type count_tex unfilterable_float
@sampler_type count_smp nonfiltering
@image_sample_type mask_tex unfilterable_float
layout(binding=0) uniform texture2D count_tex;
layout(binding=1) uniform texture2D mask_tex; /* the garden at rest, 1 where it casts (graphics/shadow.c garden_still) */
layout(binding=0) uniform sampler count_smp;

layout(binding=0) uniform shadow_history_fs_params {
    vec4 mix_params; /* x: gain, y: keep (the blend's source alpha), z: n where the mask is set, 0 for no mask */
};

layout(location=0) out vec4 frag;

void main() {
    vec2 c = round(texelFetch(sampler2D(count_tex, count_smp), ivec2(gl_FragCoord.xy), 0).rg * 255.0);
    /* Under the garden at rest every one of this frame's n samples is blocked (R only; G is the tree's). */
    if (mix_params.z > 0.0 && texelFetch(sampler2D(mask_tex, count_smp), ivec2(gl_FragCoord.xy), 0).r > 0.5)
        c.r = mix_params.z;
    frag = vec4(c * mix_params.x, 0.0, mix_params.y);
}
@end

@program shadow_history shadow_history_vs shadow_history_fs
