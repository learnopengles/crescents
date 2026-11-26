/* The plants' pose in the wind, shared by the garden's plants, their casts
   and their sun map (garden.glsl) and by the animals that sit on them
   (life.glsl), so that a flower or a leaf and an insect on it always move
   together. The including shader first includes wind.glsl's wind_constants,
   wind and wind_field. */

@block plant_pose
const float KIND_BLADE  = 0.0; /* garden_kind_t */
const float KIND_LEAF   = 1.0;
const float KIND_FLOWER = 2.0;
const float KIND_FROND  = 3.0;
const float KIND_PETAL  = 4.0;
const float KIND_SHOOT  = 5.0;
const float PLANT_FLUTTER     = 0.25;  /* sideways flutter, share of the downwind travel */
const vec2  PLANT_FLUTTER_HZ  = vec2(0.7, 1.5);
const float PLANT_TURN_RAD    = 0.06;  /* a leaf's or flower's flutter, full gust */
/* plants.c gives a lawn flower's stem sway = LAWN_STEM_SWAY * its length,
   and its head the stem's sway and seed, its centre 0.85 head sizes out
   from the stem's tip along its local +y. */
const float LAWN_STEM_SWAY    = 0.30;
/* garden_blade_tip: a blade's tip in its local frame, at unit length. */
const vec3  BLADE_TIP         = vec3(0.0, 0.877822, 0.409335);

/* Where the wind takes a plant rooted at `at`: sway * gust downwind and a
   sideways flutter by seed. Exactly zero at strength 0. */
vec3 plant_drift(vec3 at, float seed, float sway, vec4 wind) {
    float g = wind.y * wind_gust(at, wind.x);
    float hz = mix(PLANT_FLUTTER_HZ.x, PLANT_FLUTTER_HZ.y, seed);
    float flutter = sin(WIND_TAU * (hz * wind.x + fract(seed * 7.13)));
    vec3 side = vec3(-WIND_DIR.z, 0.0, WIND_DIR.x);
    return sway * g * (WIND_DIR + PLANT_FLUTTER * flutter * side);
}

/* The offset of the point at fraction t along a blade or a frond of length
   len whose tip drifts by d: d t^2 across, and the drop that keeps its
   length (to second order), the same whatever the blade's lean, so a lawn
   flower's head can follow its stem's tip. */
vec3 bent(vec3 d, float t, float len) {
    float t2 = t * t;
    return d * t2 - vec3(0.0, dot(d, d) * t2 * t2 / (2.0 * len), 0.0);
}

/* Instance-relative offset and wind drift of the local point `local` (unit-size frame, uv as the
   mesh's) of a plant instance: pos_size xyz the rest position, w the size;
   quat local to world; data x seed, z sway. A blade or a frond bends from
   its root: its point at fraction uv.y along it moves by the drift times
   uv.y^2, its length kept (bent). A leaf or a flower moves as a whole and
   turns a little about its base; a lawn flower's head follows the tip of
   its stem. Fallen petals lie still; florets move with their cyme. */
vec3 plant_offset(vec3 local, vec2 uv, vec4 pos_size, vec4 quat, vec3 data, vec4 wind, out vec3 drift) {
    drift = vec3(0.0);
    vec3 rest = rotate(quat, local * pos_size.w);
    float kind = wind.z;
    if (wind.y <= 0.0 || kind == KIND_SHOOT)
        return rest;
    if (data.z < 0.0) {
        /* The cyme and its florets turn together about the shoot tip's
           horizontal x-axis. Sample the travelling gust at their common z. */
        vec2 pivot = vec2(-data.z, data.x);
        float a = 0.16 * wind.y * wind_gust(vec3(0.0, 0.0, pivot.y), wind.x);
        vec2 arm = pos_size.yz - pivot;
        mat2 turn = mat2(cos(a), -sin(a), sin(a), cos(a));
        drift.yz = turn * arm - arm;
        return vec3(rest.x, turn * rest.yz);
    }
    if (kind == KIND_PETAL || (kind == KIND_LEAF && data.z == 0.0))
        return rest;
    if (kind == KIND_BLADE || kind == KIND_FROND) {
        /* A blade feels the gust a length under its tip, where a lawn
           flower's head finds it too. */
        vec3 at = kind == KIND_BLADE ? pos_size.xyz + rotate(quat, BLADE_TIP * pos_size.w) - vec3(0.0, pos_size.w, 0.0)
                                     : pos_size.xyz;
        drift = bent(plant_drift(at, data.x, data.z, wind), uv.y, pos_size.w);
        return rest;
    }
    if (wind.w > 0.5) {
        /* The stem's tip moves as bent(d, 1, length), its d taken a length
           under the tip. */
        float len = data.z / LAWN_STEM_SWAY;
        vec3 tip = rotate(quat, vec3(0.0, -0.85, 0.0)) * pos_size.w;
        vec3 d = plant_drift(pos_size.xyz + tip - vec3(0.0, len, 0.0), data.x, data.z, wind);
        drift = bent(d, 1.0, len);
        vec3 axis = rotate(quat, vec3(0.0, 1.0, 0.0));
        vec3 end_axis = normalize(axis * (0.0999683 * len) + drift - bent(d, 0.9, len));
        vec4 bend = normalize(vec4(cross(axis, end_axis), 1.0 + dot(axis, end_axis)));
        return rest + rotate_delta(bend, rest - tip);
    }
    float g = wind.y * wind_gust(pos_size.xyz, wind.x);
    vec2 half_angle = 0.5 * PLANT_TURN_RAD * g *
                      sin(WIND_TAU * (vec2(1.1, 1.37) * wind.x + vec2(fract(data.x * 3.17), fract(data.x * 5.53))));
    vec4 turn = vec4(half_angle.x, 0.0, half_angle.y, sqrt(1.0 - dot(half_angle, half_angle)));
    vec3 pivot = vec3(0.0, kind == KIND_FLOWER ? -0.85 : 0.0, 0.0);
    drift = plant_drift(pos_size.xyz, data.x, data.z, wind);
    return rotate(quat, (local + rotate_delta(turn, local - pivot)) * pos_size.w);
}
vec3 plant_world(vec3 local, vec2 uv, vec4 pos_size, vec4 quat, vec3 data, vec4 wind) {
    vec3 drift;
    vec3 offset = plant_offset(local, uv, pos_size, quat, data, wind, drift);
    return (pos_size.xyz + offset) + drift;
}
@end
