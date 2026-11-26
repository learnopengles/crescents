# Shader guide

The garden’s shaders start as GLSL. The build uses sokol-shdc to combine vertex and fragment stages into programs and translate them to WGSL for WebGPU. An `@program` names a linked pair. Files with shared `@block` or stage definitions are included by those programs and have no pass of their own. [Build script](../tools/regen_shaders.sh) · [Frame order](rendering.md)

Keep uniform-block bindings consecutive from zero **within each program**, across both stages. The pinned sokol WebGPU backend binds a sparse set incorrectly. Vertex outputs must also match the inputs of each fragment stage paired with them. Some filters spell out a fixed number of texture reads. On Apple GPUs, Safari’s loop progress checks can serialize independent reads. Keep those reads independent when editing the filter. [Binding rules](../AGENTS.md) · [Depth filter](../src/graphics/shaders/sun_map.glsl)

**fullscreen.glsl** supplies the vertex positions for passes that cover a render target with one triangle. Glare and the debug views also take texture coordinates from it. [fullscreen.glsl](../src/graphics/shaders/fullscreen.glsl)

## Pose and sky tables

**wind.glsl** supplies a travelling gust field and the bending functions shared by the tree, plants, their shadows and perched animals. On each drawn frame with wind, the tree’s pose pass takes branch attachment data, time and wind strength and computes offsets at the base and tip of each branch. Draw stages use those offsets along the branch. Sharing the same pose keeps a branch attached to its parent in both the scene and its shadow. [wind.glsl](../src/graphics/shaders/wind.glsl)

**plant_pose.glsl** bends a blade or frond from its root and turns a leaf or flower about its attachment. Its inputs are the local mesh point, instance position, orientation, sway and wind. It returns the posed offset or world position. Garden and animal vertices use it so an insect can stay on a moving flower. [plant_pose.glsl](../src/graphics/shaders/plant_pose.glsl)

**sky_common.glsl** defines the atmosphere, intersections with the ground and top of the atmosphere, the visible solar flux lookup, and the mappings between directions and sky texels. Both writers and readers of the tables use those mappings. The file also supplies the light meter and conversions between linear colour spaces for the scene. [sky_common.glsl](../src/graphics/shaders/sky_common.glsl)

**sky.glsl** renders textures with full-screen triangles. Each pixel represents a physical condition or direction. The programs run in dependency order. [sky.glsl](../src/graphics/shaders/sky.glsl)

| Programs | Inputs and result |
|---|---|
| `sky_transmittance`, `sky_multiscatter` | Integrate extinction through the atmosphere, then use the resulting transmittance to estimate daylight scattered more than once. Transmittance is tabulated by altitude and ray direction. The second table is indexed by altitude and sun elevation. Both are built at startup. |
| `sky_gather_parts`, `sky_gather` | For a height and distance from the moon’s shadow axis, integrate incoming light with and without the eclipse. Compute partial sums by direction, then reduce them to a ratio. |
| `sky_view` | March a viewing ray through the atmosphere using local solar flux, transmittance and the two multiple-scattering estimates. Write sky luminance by direction. |
| `sky_rings`, `sky_frame` | Integrate that sky in elevation rings and combine the rings. Add the mean corona to the upper hemisphere and compute direct sunlight and exposure for the frame table. |

## Shadow passes

**sun_map.glsl** supplies the projection uniforms and fragment stage for the depth-only sun shadow maps. Its lookup functions transform a world point to a biased map coordinate. Grouped depth comparisons filter direct-sun visibility. A wider set of raw depth reads estimates the distance behind the first occluder for light inside the crown. Tree and garden programs supply their own vertex stages. [sun_map.glsl](../src/graphics/shaders/sun_map.glsl)

**cast.glsl** projects a posed vertex along the direction to one point on the sun’s uncovered part (a sun sample) to a receiving plane. The two receiving planes are the ground and the bench seat. Each plane has a cutoff, the minimum height at which geometry casts onto it. The fragment stage `cast_fs` discards parts below that height. `cast_plain_fs` counts geometry known to clear it, allowing early depth rejection. `cast_once_fs` marks the garden’s contribution for the frame’s sun samples in one pass. The output is an increment or a maximum in the frame count texture (two eight-bit channels). The tree writes both channels and the garden writes only the all-casters channel. [cast.glsl](../src/graphics/shaders/cast.glsl)

**shadow.glsl** defines `shadow_history`. It reads the frame count texture at the same texel, converts normalized channels back to integers, and can apply a mask of the garden casters at rest. Its output updates the accumulated shadow. With playback paused and the wind at rest it adds integer counts. With wind or playback it updates a moving average. The scene reads the result as an occluded fraction. [shadow.glsl](../src/graphics/shaders/shadow.glsl)

## Scene geometry

**element.glsl** supplies petal, leaf, calyx and stamen coverage shared by the tree and garden scene programs. Local texture coordinates identify the part. Small details shrink with projected size. For distant flowers, one triangle carries the flower outline and the fragment stage evaluates its coverage at each of the four multisample positions. [element.glsl](../src/graphics/shaders/element.glsl)

**lighting.glsl** combines the frame table, sun shadow maps, receiver shadows and material properties. Shared functions compute direct-sun visibility, sky and ground light, diffuse interreflection and the specular highlight from the GGX microfacet model. They return light in the scene’s linear Rec.2020 primaries for tree, garden and animal surfaces. [lighting.glsl](../src/graphics/shaders/lighting.glsl)

The scene uses a **sky mask** to record how much of each pixel shows sky. Opaque surfaces write zero to this mask. The background sky writes one. At an edge, multisampling preserves the fraction that shows sky.

**tree.glsl** uses one tree for four jobs. [tree.glsl](../src/graphics/shaders/tree.glsl)

- `wind_pose` reads branch attachments and wind and writes the pose texture used by the other passes.
- `sun_map_wood` and `sun_map_element` project the posed geometry into the tree sun shadow map.
- `cast_wood`, `cast_wood_plain` and `cast_element` project shadow meshes onto the receiving planes. Only wood that can intersect the cutoff needs the fragment discard.
- `tree_wood` and `tree_element` write scene colour after exposure and clear the sky mask. Wood takes a bark material. Flowers, buds and leaves combine reflected and transmitted light with an estimate of scattering through the crown.

**garden.glsl** draws the rest of the garden into the scene and the two kinds of shadow pass. [garden.glsl](../src/graphics/shaders/garden.glsl)

- `sun_map_static` and `sun_map_plant` write the depth of the bench, boulders and selected plants into the garden sun shadow map.
- `cast_static` and `cast_plant` project selected garden casters into the frame count texture or the stationary garden mask.
- `garden_ground` uses world position, the paving layout and material maps to shade the path, lawn and gravel. `garden_solid` shades the slab edges, bench, boulders and other solid parts from their material and mesh coordinates. `garden_plant` poses and shades repeated plants with light on both sides. The ground and the cut turf take texture gradients before branching by position. All three write scene colour after exposure and clear the sky mask where the geometry is visible.

**life.glsl** defines `life` for the scene pass. Each instance reads a mesh and a pose for an animal or the nest. Part identifiers let the vertex stage move individual wings and attach a resting insect to its host. The fragment stage shades the body with the garden light. A firefly’s lantern changes from a resolved emitting surface to a small light sprite as its image shrinks. Opaque bodies write scene colour after exposure and clear the sky mask. Translucent wings and small flashes blend into the colour alone. [life.glsl](../src/graphics/shaders/life.glsl)

## Sky, glare and display

**scene.glsl** contains the scene background, display and readback programs. [scene.glsl](../src/graphics/shaders/scene.glsl)

- `sky` reconstructs the view ray, reads directional sky luminance and draws the sun, moon, corona and prominences at the far plane. It records solar coverage in alpha for glare and writes one to the sky mask.
- `sources` draws a small Gaussian sprite for each catalogue star or planet above the horizon. It attenuates each source along its own direction and adds its light to the scene.
- `tonemap` combines the resolved scene and glare, adjusts dark tones and uses the sky mask to confine adaptation around the corona to sky pixels. The vertex stage reads the frame table once per vertex. The fragment stage adapts only where the corona changes the gain. It applies the solar filter when selected and converts to the display’s range and primaries.
- `debug` displays the lit fraction on a square of the ground or bench seat. `probe` encodes sky and frame table values into readable pixel bytes. Both replace the normal display pass for [reference checks](checks.md).

**bloom.glsl** builds the glare image. `bloom_prefilter` recovers solar energy above the scene colour clamp from alpha and the frame table. Its vertex stage computes the excess light once per vertex and passes it flat to the fragments. `bloom_down` distributes it over progressively smaller images with a normalized 13-tap filter (Jimenez, 2014, *Call of Duty: Advanced Warfare*). `bloom_up` filters each smaller level back into the next larger one with a tent filter. Four bilinear reads cover the same weights as the nine taps of the tent. The tone map uses a scaled share of the result so glare redistributes light. [bloom.glsl](../src/graphics/shaders/bloom.glsl)
