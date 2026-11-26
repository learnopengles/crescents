/* The small instanced elements' shapes (world/tree_mesh.h), shared by the
   tree (tree.glsl) and the garden's plants (garden.glsl): the cut-outs of
   a petal and a leaf blade, the stamens, and how thin parts shrink away
   with distance. */

@block element_fade
const vec2  STAMEN_FADE_M  = vec2(1.5, 2.5); /* the cone shrinks away between these distances */
const vec2  STALK_FADE_M   = vec2(4.0, 5.0);

/* In reference-pixel distance, stamens shrink about their apex. A flower
   or bud stalk narrows across its axis, keeping both attachment points. */
vec3 element_faded(vec3 local, vec2 uv, float dist, bool leaf) {
    if (uv.x > 1.5 && uv.x < 3.5) {
        vec3 apex = vec3(0.0, 0.02, 0.0);
        return apex + (local - apex) * (1.0 - smoothstep(STAMEN_FADE_M.x, STAMEN_FADE_M.y, dist));
    }
    if (uv.x > 3.5) {
        float width = 1.0 - smoothstep(STALK_FADE_M.x, STALK_FADE_M.y, dist);
        return leaf ? local * width : local * vec3(width, 1.0, width);
    }
    return local;
}
@end

@block element_cover
/* In one calyx facet -v is distance up the cup and 2u-9 the difference
   of the two rim barycentrics. The uncut throat closes the petal claws;
   above it the V leaves a pointed sepal at each shared rim corner. */
float calyx_cover(vec2 uv) {
    return step(-uv.y, 0.62 + 0.38 * abs(2.0 * uv.x - 9.0));
}

/* The outlines of tree_petal_outline and tree_leaf_half_width (tree_mesh.c). */
const float PETAL_WIDEST   = 0.60;
const float PETAL_NOTCH_DEPTH = 0.10;
const float PETAL_NOTCH_HALF = 0.20;
const float FILAMENT_WIDTH_M = 0.0005;
const float ANTHER_R       = 0.07;  /* radius fractions of the stamen cone */
const float STAMEN_RIM     = 0.20;  /* the cone's rim radius and slant, flower sizes */
const float STAMEN_SLANT   = 0.283;

/* One stamen at `at` turns round the cone whose length fraction is
   mix(0.6, 1.0, h): x 1 on its filament, y 1 on its anther. */
vec2 stamen(float turns, float rf, float rim, float slant, float at, float h) {
    float len = mix(0.6, 1.0, h);
    float da = fract(turns - at + 0.5) - 0.5;
    float across = abs(da) * 2.0 * SKY_PI * rf * rim;
    float filament = step(across, 0.5 * FILAMENT_WIDTH_M) * step(0.1, rf) * step(rf, len);
    vec2 d = vec2(da * 2.0 * SKY_PI * len * rim, (rf - len) * slant);
    return vec2(filament, step(length(d), ANTHER_R * slant));
}

/* The stamens on the cone at (turns round it, radius fraction): 26 filaments
   of constant width from 0.1 to a hashed length, each ending in an anther.
   x: covered (0 or 1), y: 1 on an anther. Stamen i sits at hash01(2i + 1)
   turns with h = hash01(2i + 2) (lowbias32, uniform in [0, 1)); the values
   are written out, not looped: Safari's WebGPU puts a progress counter in
   every shader loop on Apple GPUs, a cost paid by every visible blossom. */
vec2 stamens(float turns, float rf, float size) {
    float rim = STAMEN_RIM * size, slant = STAMEN_SLANT * size;
    vec2 m = vec2(0.0);
    m = max(m, stamen(turns, rf, rim, slant, 0.40834903717041016, 0.8166981339454651));
    m = max(m, stamen(turns, rf, rim, slant, 0.32791000604629517, 0.8495844602584839));
    m = max(m, stamen(turns, rf, rim, slant, 0.36044055223464966, 0.6558200716972351));
    m = max(m, stamen(turns, rf, rim, slant, 0.5802555680274963, 0.9153346419334412));
    m = max(m, stamen(turns, rf, rim, slant, 0.26025134325027466, 0.7208811044692993));
    m = max(m, stamen(turns, rf, rim, slant, 0.016250193119049072, 0.612738847732544));
    m = max(m, stamen(turns, rf, rim, slant, 0.241208016872406, 0.6777913570404053));
    m = max(m, stamen(turns, rf, rim, slant, 0.9764130115509033, 0.13179457187652588));
    m = max(m, stamen(turns, rf, rim, slant, 0.2993990182876587, 0.03777867555618286));
    m = max(m, stamen(turns, rf, rim, slant, 0.10441869497299194, 0.14062505960464478));
    m = max(m, stamen(turns, rf, rim, slant, 0.286582350730896, 0.5497769117355347));
    m = max(m, stamen(turns, rf, rim, slant, 0.16741621494293213, 0.44165074825286865));
    m = max(m, stamen(turns, rf, rim, slant, 0.01682424545288086, 0.4824160933494568));
    m = max(m, stamen(turns, rf, rim, slant, 0.21771293878555298, 0.5717217326164246));
    m = max(m, stamen(turns, rf, rim, slant, 0.5250372886657715, 0.9528412818908691));
    m = max(m, stamen(turns, rf, rim, slant, 0.25784623622894287, 0.08199179172515869));
    m = max(m, stamen(turns, rf, rim, slant, 0.048765361309051514, 0.5987980961799622));
    m = max(m, stamen(turns, rf, rim, slant, 0.5136048793792725, 0.37667518854141235));
    m = max(m, stamen(turns, rf, rim, slant, 0.21285122632980347, 0.7261300683021545));
    m = max(m, stamen(turns, rf, rim, slant, 0.41928529739379883, 0.9801436066627502));
    m = max(m, stamen(turns, rf, rim, slant, 0.31938081979751587, 0.09044188261032104));
    m = max(m, stamen(turns, rf, rim, slant, 0.4313506484031677, 0.798454761505127));
    m = max(m, stamen(turns, rf, rim, slant, 0.52203768491745, 0.8521230220794678));
    m = max(m, stamen(turns, rf, rim, slant, 0.8128564953804016, 0.09948056936264038));
    m = max(m, stamen(turns, rf, rim, slant, 0.09129267930984497, 0.033648550510406494));
    m = max(m, stamen(turns, rf, rim, slant, 0.10752636194229126, 0.7832435965538025));
    return vec2(max(m.x, m.y), m.y);
}

/* 1 where a petal's quad is petal: inside the outline and outside the notch. */
float petal_cover(vec2 uv) {
    if (!(uv.y > 0.0 && uv.y < 1.0))
        return 0.0;
    float a = abs(2.0 * uv.x - 1.0), t = (uv.y - PETAL_WIDEST) / (1.0 - PETAL_WIDEST);
    float outer = uv.y < PETAL_WIDEST ? sin(0.5 * SKY_PI * uv.y / PETAL_WIDEST) : sqrt(max(1.0 - t * t, 0.0));
    float inner = PETAL_NOTCH_HALF * clamp(1.0 - (1.0 - uv.y) / PETAL_NOTCH_DEPTH, 0.0, 1.0);
    return step(inner, a) * step(a, outer);
}

/* Disc at local xz (uv + vec2(10, 0)): x is coverage, yz is the nearest
   petal's quad uv for colour. Same projection as tree_flower_disc. */
vec3 flower_disc(vec2 xz) {
    float phi = floor(atan(xz.y, xz.x) * (5.0 / (2.0 * SKY_PI)) + 0.5) * (2.0 * SKY_PI / 5.0);
    float c = cos(phi), s = sin(phi);
    float along = xz.x * c + xz.y * s, across = -xz.x * s + xz.y * c;
    vec2 uv = vec2(0.5 + across / 0.40, (along + 0.126547 * abs(across)) / 0.414967);
    return vec3(petal_cover(uv), uv);
}

/* A disc flower's cover of a pixel's four samples (WebGPU's standard 4x
   pattern, offsets from the pixel's centre, y down), from its local xz at
   the centre and that's screen derivatives: as the mesh levels' triangle
   edges do, the cut then covers a pixel sample by sample, not all or none.
   Returns the covered samples' bits; petal: the covering petal's uv, from
   the first covered sample. Written out, not looped (Safari). */
int flower_disc_samples(vec2 xz, vec2 dx, vec2 dy, out vec2 petal) {
    vec3 s0 = flower_disc(xz - 0.125 * dx - 0.375 * dy), s1 = flower_disc(xz + 0.375 * dx - 0.125 * dy);
    vec3 s2 = flower_disc(xz - 0.375 * dx + 0.125 * dy), s3 = flower_disc(xz + 0.125 * dx + 0.375 * dy);
    petal = s0.x > 0.5 ? s0.yz : s1.x > 0.5 ? s1.yz : s2.x > 0.5 ? s2.yz : s3.yz;
    return (s0.x > 0.5 ? 1 : 0) | (s1.x > 0.5 ? 2 : 0) | (s2.x > 0.5 ? 4 : 0) | (s3.x > 0.5 ? 8 : 0);
}

/* 1 where a leaf's quads are blade. */
float leaf_cover(vec2 uv) {
    if (!(uv.y > 0.0 && uv.y < 1.0))
        return 0.0;
    return step(abs(2.0 * uv.x - 1.0), 1.5 * sqrt(3.0 * uv.y) * (1.0 - uv.y));
}
@end
