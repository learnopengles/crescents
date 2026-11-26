/* Poses shared by the main view (tree.glsl, garden.glsl) and the casts
   (the cast and sun map programs of the same files), so that a caster and
   its shadows always move together.

   The wind: a gust field travels downwind over the crown, under a slow,
   irregular lull-and-gust envelope that travels with it. Each branch bends
   as a cantilever: its tip leans downwind with the gust and sways slowly
   about that lean, at a rate set by its level and in step with the gusts'
   travel. On each drawn frame with wind, wind_pose computes the offsets once per
   branch. A calm first frame or the first frame after the wind stops clears
   the pose texture (graphics/tree.c). It holds two texels per branch: texel 0 the offset of
   the branch's base (what its ancestors do where the chain attaches) and the
   gust there times the strength, texel 1 its own tip offset. A point at arc
   fraction u of a branch then moves by base + tip w(u); flowers, buds and
   leaves move rigidly with their point and flutter about their stalk base.
   At strength 0 the texture holds zeros and every pose is the rest pose. */

/* ---- tuning ---------------------------------------------------------------- */

@block wind_constants
const vec3  WIND_DIR            = vec3(0.0, 0.0, -1.0); /* unit, horizontal: the way the wind blows */
const float WIND_GUST_SPEED_M_S = 1.5;   /* the gust field travels downwind, m/s */
const float WIND_GUST_SIZE_M    = 4.0;   /* its features, m across */
const float WIND_GUST_FLOOR     = 0.3;   /* share of a gust felt where the field is calmest */
/* The lull-and-gust envelope: two octaves of smooth noise travelling with
   the gust field, features passing a point in about these times, s; their
   weights; the blend eases from calm at ENVELOPE_LULL to full gust at
   ENVELOPE_FULL (about 40% of the time near calm). */
const vec2  WIND_ENVELOPE_S     = vec2(7.0, 17.0);
const vec2  WIND_ENVELOPE_W     = vec2(0.6, 0.4);
const float WIND_ENVELOPE_LULL  = 0.39;
const float WIND_ENVELOPE_FULL  = 0.71;
const float WIND_CALM           = 0.12;  /* the gust factor never falls below this */
const float WIND_LEAN           = 0.6;   /* share of a full gust's tip travel held as a steady lean */
const float WIND_SWAY           = 0.4;   /* share swaying about the lean */
const float WIND_ACROSS         = 0.4;   /* across-wind sway, share of the along-wind sway */
const float WIND_SWAY_RATIO     = 1.618; /* second sine's frequency over the first's */
/* By branch level, 0 trunk to 4 twigs: sway frequency, Hz; tip travel in a
   full gust, m, for a branch of the typical length, m (the travel scales
   with length / typical). The limbs and their arms carry the motion, slowly;
   the fine wood only trembles on top of it. The sway runs on the time the
   gust field brings to each branch, so a branch does what its upwind
   neighbours did a moment before and the motion crosses the crown as a
   wave; WIND_OWN_PHASE is the share of a cycle a branch keeps to itself. */
const float WIND_SWAY_HZ[5]       = float[](0.2, 0.3, 0.45, 0.7, 1.0);
const float WIND_FLEX_M[5]        = float[](0.003, 0.07, 0.035, 0.010, 0.003);
const float WIND_FLEX_LENGTH_M[5] = float[](1.64, 3.9, 1.4, 0.63, 0.18);
const float WIND_OWN_PHASE[5]     = float[](1.0, 1.0, 0.5, 0.15, 0.1);
/* Flutter by kind, x flower, y leaf, z bud (graphics/tree.c): peak
   angle in a full gust, radians (2, 7, 2 degrees: a flower nods about a
   millimetre), and the stalk base it turns about, local y in sizes
   (world/tree.h); rate range, Hz. */
const vec3  WIND_FLUTTER_RAD      = vec3(0.035, 0.12, 0.035);
const vec3  WIND_FLUTTER_PIVOT    = vec3(-0.85, 0.0, -1.5);
const vec2  WIND_FLUTTER_HZ       = vec2(0.8, 1.6);
const int   WIND_ROW_BRANCHES     = 64; /* branches per row of the branch textures (graphics/tree.c) */
const float WIND_TAU              = 6.28318531;
@end

/* ---- rigid poses and the cantilever --------------------------------------- */

@block wind
/* What rotating v by the unit quaternion q adds to it: exactly zero when
   q.xyz is zero. */
vec3 rotate_delta(vec4 q, vec3 v) {
    return 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

vec3 rotate(vec4 q, vec3 v) {
    return v + rotate_delta(q, v);
}

/* Along a branch the offset grows as a cantilever's, (3 u^2 - u^3) / 2: 0 at
   the base, 1 at the tip. */
float wind_w(float u) {
    return u * u * (1.5 - 0.5 * u);
}
@end

/* ---- the gust field, for anything the wind moves ------------------------------ */

@block wind_field
/* Uniform in [0, 1) per lattice cell (lowbias32). */
float wind_hash(ivec2 c) {
    uint x = uint(c.x) * 0x8da6b343u ^ uint(c.y) * 0xd8163841u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x >> 8) * (1.0 / 16777216.0);
}

/* Smooth value noise, features one cell across. */
float wind_noise(vec2 q) {
    vec2 i = floor(q), f = q - i;
    f = f * f * (3.0 - 2.0 * f);
    ivec2 c = ivec2(i);
    float a = wind_hash(c), b = wind_hash(c + ivec2(1, 0));
    float d = wind_hash(c + ivec2(0, 1)), e = wind_hash(c + ivec2(1, 1));
    return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);
}

/* The gust at world point p and time t, WIND_CALM..1: the gust field under
   the envelope, both carried downwind, so gusts sweep across the crown. */
float wind_gust(vec3 p, float t) {
    vec2 x = p.xz - WIND_DIR.xz * (WIND_GUST_SPEED_M_S * t);
    float field = mix(WIND_GUST_FLOOR, 1.0, smoothstep(0.2, 0.8, wind_noise(x / WIND_GUST_SIZE_M)));
    vec2 octaves = vec2(wind_noise(x / (WIND_GUST_SPEED_M_S * WIND_ENVELOPE_S.x) + vec2(17.3, 41.7)),
                        wind_noise(x / (WIND_GUST_SPEED_M_S * WIND_ENVELOPE_S.y) + vec2(-29.1, 7.9)));
    float envelope = smoothstep(WIND_ENVELOPE_LULL, WIND_ENVELOPE_FULL, dot(WIND_ENVELOPE_W, octaves));
    return mix(WIND_CALM, 1.0, envelope * field);
}
@end

/* ---- the bend, for the pose pass ---------------------------------------------
   The including shader declares branch_tex (RGBA32F, @image_sample_type
   unfilterable_float) and branch_smp (@sampler_type nonfiltering) before
   @include_block wind_bend: three texels per branch, see graphics/tree.c. */

@block wind_bend
@include_block wind_constants
@include_block wind
@include_block wind_field

struct wind_branch_t {
    vec3  base;     /* rest position of its first node */
    float len;      /* arc length, m */
    vec3  chord;    /* unit, base to tip */
    float attach_u; /* where on its parent it starts */
    int   parent;   /* -1 for the trunk */
    int   level;
    float phase;    /* [0, 1) */
};

wind_branch_t wind_branch(int b) {
    ivec2 at = ivec2((b % WIND_ROW_BRANCHES) * 3, b / WIND_ROW_BRANCHES);
    vec4 t0 = texelFetch(sampler2D(branch_tex, branch_smp), at, 0);
    vec4 t1 = texelFetch(sampler2D(branch_tex, branch_smp), at + ivec2(1, 0), 0);
    vec4 t2 = texelFetch(sampler2D(branch_tex, branch_smp), at + ivec2(2, 0), 0);
    wind_branch_t r;
    r.base = t0.xyz;
    r.len = t0.w;
    r.chord = t1.xyz;
    r.attach_u = t1.w;
    r.parent = int(t2.x);
    r.level = clamp(int(t2.y), 0, 4);
    r.phase = t2.z;
    return r;
}

/* A branch's tip offset at time t and strength s, perpendicular to its chord. */
vec3 wind_tip(wind_branch_t br, float t, float s) {
    float g = wind_gust(br.base, t);
    float travel = s * WIND_FLEX_M[br.level] * br.len / WIND_FLEX_LENGTH_M[br.level];
    float w = WIND_TAU * WIND_SWAY_HZ[br.level] * (t - dot(br.base.xz, WIND_DIR.xz) / WIND_GUST_SPEED_M_S);
    float ph = WIND_TAU * br.phase * WIND_OWN_PHASE[br.level];
    float along = 0.5 * (sin(w + ph) + sin(WIND_SWAY_RATIO * w + 2.0 * ph + 0.7));
    float across = 0.5 * (sin(1.27 * w + 3.0 * ph + 1.9) + sin(1.27 * WIND_SWAY_RATIO * w + 5.0 * ph + 4.1));
    vec3 side = vec3(-WIND_DIR.z, 0.0, WIND_DIR.x);
    vec3 v = travel * g * ((WIND_LEAN + WIND_SWAY * along) * WIND_DIR + WIND_SWAY * WIND_ACROSS * across * side);
    return v - br.chord * dot(v, br.chord);
}
@end

/* ---- posing the tree from the pose texture -----------------------------------
   The including shader declares pose_tex (RGBA16F, @image_sample_type
   unfilterable_float) and pose_smp (@sampler_type nonfiltering) before
   @include_block wind_pose. wind: x time in seconds, y strength 0..1, z the
   kind of instance being drawn (0 flower, 1 leaf, 2 bud). */

@block wind_pose
@include_block wind_constants
@include_block wind

/* v's component for the kind being drawn (a uniform, so no array in memory). */
float wind_kind(vec3 v, float kind) {
    return kind < 0.5 ? v.x : (kind < 1.5 ? v.y : v.z);
}

/* The offset of the point at arc fraction u of branch `branch`; `gust`: the
   gust at the branch's base times the strength. */
vec3 tree_offset(float branch, float u, out float gust) {
    int b = int(branch);
    ivec2 at = ivec2((b % WIND_ROW_BRANCHES) * 2, b / WIND_ROW_BRANCHES);
    vec4 base = texelFetch(sampler2D(pose_tex, pose_smp), at, 0);
    vec3 tip = texelFetch(sampler2D(pose_tex, pose_smp), at + ivec2(1, 0), 0).xyz;
    gust = base.w;
    return base.xyz + tip * wind_w(u);
}

/* Wood: wood.x the branch, wood.y the arc fraction (tree_wood_vertex_t). */
vec3 tree_wood_world(vec3 rest, vec4 wood) {
    float gust;
    return rest + tree_offset(wood.x, wood.y, gust);
}

/* A flower, bud or leaf's pose (see world/tree.h tree_instance_t): data x
   the branch, y attach_u, z seed. offset: rigid, the twig's at attach_u;
   flutter: a small turn of the local frame about local x and z, a quaternion
   whose xyz is exactly zero in still air. */
struct tree_pose_t {
    vec3 offset;
    vec4 flutter;
};

tree_pose_t tree_element_pose(vec4 data, vec4 wind) {
    tree_pose_t p;
    float gust;
    p.offset = tree_offset(data.x, data.y, gust);
    float seed = data.z;
    float amp = wind_kind(WIND_FLUTTER_RAD, wind.z) * gust;
    float rx = mix(WIND_FLUTTER_HZ.x, WIND_FLUTTER_HZ.y, seed);
    float rz = mix(WIND_FLUTTER_HZ.x, WIND_FLUTTER_HZ.y, fract(seed * 7.31 + 0.37));
    vec2 half_angle = 0.5 * amp * sin(WIND_TAU * (vec2(rx, rz) * wind.x + vec2(fract(seed * 3.17), fract(seed * 5.53))));
    p.flutter = vec4(half_angle.x, 0.0, half_angle.y, sqrt(1.0 - dot(half_angle, half_angle)));
    return p;
}

/* The instance's turned local point in world axes, before branch motion
   and translation. pos_size.w is its size; quat maps local to world. */
vec3 tree_element_offset(vec3 local, vec4 pos_size, vec4 quat, tree_pose_t pose, vec4 wind) {
    vec3 pivot = vec3(0.0, wind_kind(WIND_FLUTTER_PIVOT, wind.z), 0.0);
    vec3 turned = local + rotate_delta(pose.flutter, local - pivot);
    return rotate(quat, turned * pos_size.w);
}

vec3 tree_element_world(vec3 local, vec4 pos_size, vec4 quat, tree_pose_t pose, vec4 wind) {
    return pos_size.xyz + tree_element_offset(local, pos_size, quat, pose, wind) + pose.offset;
}
@end
