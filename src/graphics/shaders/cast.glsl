/* One hard shadow (graphics/shadow.c): the casters projected along the
   direction to one point of the sun onto a receiver plane, counted into the
   receiver's frame count texture. Each caster module (tree.glsl, garden.glsl) has
   its own cast programs: a vertex shader that poses its geometry and calls
   cast_clip, and cast_fs or cast_plain_fs. The uniform block is gfx_cast_t
   (graphics/gfx_internal.h). */

@block cast_vs
layout(binding=0) uniform cast_params {
    vec4 sun_point; /* xyz: unit direction to the sun sample */
    vec4 plane_u;   /* clip x = dot(xyz, g) + w, g the point where the caster's ray meets the plane */
    vec4 plane_v;   /* clip y likewise */
    vec4 plane_n;   /* dot(xyz, p) + w = height of p above the plane */
    vec4 layer;     /* x: this sample's depth layer, y: casters lower than this above the plane cast nothing, m */
    vec4 wind;      /* x: time, y: strength, z: kind (as wind_pose) */
};

/* Projects the world point p onto the plane along the sun sample: g =
   p - d s / (d.n), s its height above the plane. The map is affine, so s,
   passed on less layer.y as `above`, interpolates exactly and cast_fs drops
   what lies below layer.y. Every fragment of this sample has depth
   layer.x, so with LESS a texel is counted at most once per sample,
   whatever casts on it. */
vec4 cast_clip(vec3 p, out float above) {
    vec3 d = sun_point.xyz;
    float s = dot(plane_n.xyz, p) + plane_n.w;
    vec3 g = p - d * (s / dot(d, plane_n.xyz));
    above = s - layer.y;
    return vec4(dot(plane_u.xyz, g) + plane_u.w, dot(plane_v.xyz, g) + plane_v.w, layer.x, 1.0);
}
@end

/* Adds 1.25/255 per covering sample into an RG8 target: after every blend
   the stored value is an exact multiple of 1/255, and n + 1.25 lands on
   n + 1 whether the GPU rounds to nearest or down. R counts every caster;
   the tree's pipelines write G too, the others mask it, so G counts the
   tree alone (it is drawn first in each sample). */
@fs cast_fs
layout(location=0) in float above;
layout(location=0) out vec4 frag;

void main() {
    if (above < 0.0) discard;
    frag = vec4(1.25 / 255.0, 1.25 / 255.0, 0.0, 0.0);
}
@end

/* The garden's casters, drawn once a frame for one of its sun directions
   (graphics/shadow.c), after the tree's samples, with blend MAX into R:
   once.x is (n + 0.25) / 255 for the frame's n samples, so a texel under a
   garden caster ends at exactly n, whatever the tree counted there and
   however many garden triangles cover it, and whether the GPU rounds down
   or to nearest. G, the tree alone, is not written. Below layer.y
   nothing casts, as in cast_fs. */
@fs cast_once_fs
layout(binding=1) uniform cast_once_params {
    vec4 once; /* x: (n + 0.25) / 255 */
};
layout(location=0) in float above;
layout(location=0) out vec4 frag;

void main() {
    if (above < 0.0) discard;
    frag = vec4(once.x, 0.0, 0.0, 0.0);
}
@end

/* cast_fs for the casters that never reach below layer.y (sorted out at
   start, graphics/tree.c): with no discard the GPU can test
   the depth before shading, so all but the first fragment on a texel in a
   sample are dropped unshaded. */
@fs cast_plain_fs
layout(location=0) in float above;
layout(location=0) out vec4 frag;

void main() {
    frag = vec4(1.25 / 255.0, 1.25 / 255.0, 0.0, 0.0);
}
@end
