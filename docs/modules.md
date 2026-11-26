# Code guide

The page owns the controls. C owns the clock, garden, renderer and synthesizer. Browser events travel inward as ordinary data. On each drawn frame the app sends a camera, an eclipse state and animal poses to the renderer. After the first user gesture, each refresh while the tab is visible can refill the browser’s stereo audio queue. Sound can continue between draws.

## Page and platform

[The page shell](../platforms/web/shell.html) holds the title, controls and loading and failure states. It probes display support and fetches the runtime and Wasm program together. The compiler reads the program as a stream. The build supplies file sizes for the loading bar and its download count. The page fetches the material images and passes each decoded image to C through a shared staging buffer. It also handles user gestures and tab visibility for Web Audio.

The Share button in Settings makes a link whose part after `#` holds the view, so it never reaches the server. It stores the place as latitude and longitude, the moment in UT, the walker’s position and direction, the zoom and the solar filter. These are physical values rather than slider positions, so a link stays valid when a later build changes how the sliders map to places and times. The camera field carries a layout number, so a build with a different garden can ignore an old camera. When the page opens a link, it hands each value to C, which moves it to the nearest state the controls reach: the nearest point on the central line, a time between first and fourth contact, and a walker pose inside the garden’s walls. The page then sets the sliders from C. It never rewrites the address, so copying the address bar gives what was opened.

Once WebGPU is ready, the page runs build steps in short groups. It gives the browser a chance to paint and handle downloads between groups. The app builds the tree and garden in order and keeps temporary data in its arena until each upload. A host caller can run all of the same steps in one call to `app_init`. Decoded images wait for the staging buffer and the material slots. The page queues their uploads between build tasks.

[platform.c](../src/platform/platform.c) translates mouse, touch and key events. It exposes the C functions the controls call and returns values for their labels. Its refresh callback asks whether a frame is due and how many audio samples the device needs. [gpu_timer.c](../src/platform/gpu_timer.c) samples GPU pass timestamps and reads them back for the debug page. [sokol_impl.c](../src/platform/sokol_impl.c) compiles the vendored sokol implementations once for WebGPU. The [patch inventory](../third_party/sokol/PATCHES.md) explains the local differences from upstream.

## Input, app and core

[Input](../src/input/input.c) turns events into held keys, look motion, pinch magnification and the pinch midpoint. A drag from the lower left corner walks. One free finger looks and two pinch. Focus loss clears held input and pending motion and zoom. [The app](../src/app/app.c) consumes that state, advances the camera and eclipse clock, steps the animals and assembles a frame. [zoom.c](../src/app/zoom.c) sets the field of view. A pinch turns the camera to keep the same view direction under the fingers as zoom changes. The pitch limit still applies. The pinch, Zoom slider and mouse wheel use the same field of view limits. After a pinch, the page reads the field of view back to update the Zoom slider. The app also translates ground light and the Wind setting into controls for the synthesizer.

The [core directory](../src/core/) contains the pieces shared across layers. `types.h` defines numeric types. `assert.h` handles assertions at compile time and at run time. `arena` serves aligned allocations from fixed backing storage. `log` routes messages to a platform sink. `random.h` advances the separate random sequences for the garden, animals and sound. `math` supplies vectors, camera projection and the matching sky rays. `pacing` estimates the refresh period and adjusts how often to draw and how many directions across the sun to sample for shadows.

## World

The world layer builds ordinary data that the host tests can inspect without a graphics device. Most modules have a source file and a header. The builders in `ground.c`, `props.c` and `plants.c` share `garden.h`.

| Module | What it supplies |
|---|---|
| [eclipse](../src/world/eclipse.c) | Finds a place on the central line (the track of the moon’s shadow axis) and the times the solar and lunar discs touch there. Computes the sun and moon directions, the remaining sunlight and the sun samples used to cast shadows. Also bounds the sun directions that can occur anywhere along the path. |
| [timezone](../src/world/timezone.c) | Maps places along this central line to civil time on eclipse day and nautical time on the open sea. |
| [sky](../src/world/sky.h) | Defines the atmosphere and solar calibration. [sky.c](../src/world/sky.c) holds the star and planet catalogue and estimates open-ground light for the animals and sound. |
| [view](../src/world/view.c) and [walker](../src/world/walker.c) | Fit the whole garden into the title view and fly to the starting point. The walker takes over for first-person travel and look direction. |
| [tree](../src/world/tree.c) and [tree_mesh](../src/world/tree_mesh.c) | Grow a repeatable branching structure and place flowers, buds and leaves on it. The web build runs the stalk clearance search in Node.js. The page replays the saved choices of the search before it calculates light through the crown. The mesh builder gives the wood its surface and makes shapes for close views, distant views and shadows. |
| [garden](../src/world/garden.c) | Shares the layout, ground height, surface regions and obstacle boundaries between the walker and the builders. [garden.h](../src/world/garden.h) defines their common geometry and instance formats. |
| [ground](../src/world/ground.c), [props](../src/world/props.c) and [plants](../src/world/plants.c) | The ground builder shapes the slab and fills the cover map using two ray grids. The web build computes the grids in Node.js. The cover map records grass and gravel coverage, the share of sky visible from the ground and the share hidden by the crown alone. The bench and boulders come from `props.c`, and in the debug page also the pinhole card. The beds and lawn come from `plants.c`. |
| [cells](../src/world/cells.c) | Groups nearby instances in storage so the renderer can cull a group or choose its level of detail in one decision. |
| [shadow_reach](../src/world/shadow_reach.c) | Determines which casters can reach a receiving plane and how far a cached shadow can move as the sun changes direction. |
| [life](../src/world/life.c) | Finds flowers, perches, hiding places and obstacles in the generated garden. Moves the insects between them in response to ground light and the observer, and supplies wing and lantern poses. [Species and light thresholds](../src/world/life.h) |
| [test_scene](../src/world/test_scene.c) | Defines a card with known holes. The debug page's renderer and the independent shadow calculation can use the same physical object. |

## Graphics and audio

The graphics layer accepts project data through [gfx.h](../src/graphics/gfx.h). [gfx.c](../src/graphics/gfx.c) manages scene targets, frame passes, glare and display output. [gfx_internal.h](../src/graphics/gfx_internal.h) shares GPU handles and draw data inside the layer. [Rendering the eclipse](rendering.md) explains how the passes work together.

| Graphics module | Responsibility |
|---|---|
| [tree](../src/graphics/tree.c) | Uploads the tree, computes the wind pose, selects visible meshes and draws the tree into the scene and its shadows. |
| [garden](../src/graphics/garden.c) | Groups the ground, bench, boulders and plants for drawing. Selects what to draw in the scene and what can cast onto each receiving plane. |
| [life](../src/graphics/life.c) | Builds the animal and nest meshes once and draws them from the poses supplied each frame. |
| [textures](../src/graphics/textures.c) | Supplies a stand-in for each material map. When a file arrives, it builds the smaller mip levels and replaces the stand-in. The packed material maps keep occlusion and roughness. |
| [mips](../src/graphics/mips.c) | Builds the smaller mip levels of a material map. It averages colour in linear light and keeps 16 bits between levels, so distant levels do not become darker or drift with rounding. It uses no GPU calls, so the host tests check it against a float calculation. |
| [sky](../src/graphics/sky.c) | Schedules the atmospheric calculations and shares the sky tables with scene and display passes. |
| [sun_map](../src/graphics/sun_map.c) | Fits and updates the tree sun shadow map and the garden sun shadow map. Each stores depth as seen from the sun. |
| [shadow](../src/graphics/shadow.c) | Projects casters onto the ground and seat, counts blocked sun samples and accumulates their shadow. |
| [shadow_average](../src/graphics/shadow_average.c) | Chooses how each frame’s counts enter the accumulated shadow: whole counts with halving during calm playback, a half-second average in wind and a fixed number of fresh samples during a pause. It uses no GPU calls, so the host tests check it directly. |

[The synthesizer](../src/audio/audio.c) renders at the device’s sample rate. Bowls and a drone feed a reverberant room. Filtered noise makes wind, and cricket calls enter as the garden grows dark. Music and Sound have separate clocks and fades so switching one layer leaves the other playing.

## Build, tests and tools

- [The web Makefile](../platforms/web/Makefile) compiles, links and packages the page. It calls [regen_shaders.sh](../tools/regen_shaders.sh) to compile the shader programs and [minify_wgsl.py](../tools/minify_wgsl.py) to shorten their WGSL source inside the generated headers. The build counts those programs to size the shader pool. [share_tags.py](../tools/share_tags.py) writes the public share addresses into the distribution copy. [shell_page.py](../tools/shell_page.py) writes the page from its shell and leaves the debug blocks out of the published build. `DEBUG=1` builds the debug page instead ([Checks](checks.md)). [serve.py](../tools/serve.py) serves the local build with caching disabled.
- Before it links the page, the web Makefile compiles [bake_stalks.c](../tools/bake_stalks.c), [bake_seat.c](../tools/bake_seat.c) and [bake_cover.c](../tools/bake_cover.c) to WebAssembly and runs them in Node.js. They do the stalk clearance, seat caster and ground cover searches with the same arithmetic as the page, and the page’s WebAssembly holds their results.
- [The test Makefile](../tests/Makefile) runs [unit_tests.c](../tests/unit_tests.c) for geometry, input, the camera, light and pacing. The checks for the ground, bench and boulders, plants, shadow reach, shadow averaging, mip levels and animals are in `ground_tests.h`, `props_tests.h`, `plants_tests.h`, `shadow_cone_tests.h`, `shadow_average_tests.h`, `mips_tests.h` and `life_tests.h`. [plant_fixture.c](../tests/plant_fixture.c) compiles the plant generator with a hook so the plant checks can see each shrub’s foliage before the leaves that collide with flowers are removed. [music_tests.c](../tests/music_tests.c) checks pitch, ambience and fades in rendered samples. Both executables report failures through [tap.h](../tests/tap.h).
- The test Makefile also runs [lint_layers.py](../tools/lint_layers.py) against [layers.yaml](../tools/layers.yaml), [lint_no_malloc.py](../tools/lint_no_malloc.py) for the allocation boundary and [lint_sokol_patches.py](../tools/lint_sokol_patches.py) for the vendored headers and their patches.
- For a shadow change, [shadow_reference.c](../tests/shadow_reference.c) computes independent shadow images and exports geometry. [blender_reference.py](../tools/blender_reference.py) renders the card in Cycles and [compare_pgm.py](../tools/compare_pgm.py) compares the two images. [blender_tree.py](../tools/blender_tree.py) renders the exported tree for visual inspection.
- For a sky change, [sky_reference.c](../tests/sky_reference.c) independently integrates light transport. [sky_host.py](../tools/sky_host.py) exposes the page’s sky shader functions to [sky_tables.cpp](../tests/sky_tables.cpp), the host sky sampler that evaluates the tables and generates the ground-light table. The Python tool checks that the committed ground-light table still matches its inputs. [page_checks.js](../tools/page_checks.js) reads actual canvas pixels for both sky and shadow comparisons.
- To update committed images, use [prepare_textures.py](../tools/prepare_textures.py) for material maps, [capture_poster.mjs](../tools/capture_poster.mjs) for the title view and [make_icons.py](../tools/make_icons.py) for the home-screen icons. [Commands and prerequisites](checks.md)
