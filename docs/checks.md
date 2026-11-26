# Checks and generated data

The web build regenerates and checks the saved stalk search choices, seat caster selections and cover ray grids from their sources. To run those checks on their own, use `make -C platforms/web check-stalks check-seat check-cover`. The host tests run the stalk and cover searches directly.

Run shell commands from the repository root. The host tests exercise the C model. The reference tools compare that model with independent calculations and compare actual canvas pixels with the predicted light.

The page checks use the **debug page**. `make -C platforms/web DEBUG=1` builds it in `platforms/web/build/debug/`. It adds the pinhole card, the shadow debug view, the sky probe, the fixed camera, the pass timings, the `?debug=1` readout and the startup log to the published page. With the card hidden it draws the same garden. The published build in `platforms/web/build/` leaves all of these out.

## Start here

```sh
make -C tests check
make -C tests reference
make -C platforms/web DEBUG=1
```

Expect both host test executables, the three source lints and the ground-light table input check to pass. The second command builds `tests/build/shadow_reference` and `tests/build/sky_reference`. It also needs Clang++ with short-vector and half-float support. The third creates the debug page and its assets in `platforms/web/build/debug/`. [Build prerequisites](../README.md#build-and-run)

## Shadow on the path

The pinhole card has square holes of known size and position. The host reference tests rays against the holes in the card’s mid-plane and weights them by the sun’s brightness. The output is a 16-bit greyscale image of the fraction of the available direct sunlight that reaches the ground. A value of one means nothing blocks the sun’s uncovered part. The command prints the centre and width of the comparison square in metres.

```sh
tests/build/shadow_reference pinhole 0.5 256 platforms/web/build/debug/card.pgm > tests/build/square.txt
cp tests/build/square.txt tools/page_checks.js platforms/web/build/debug/
```

Expect `square.txt` to contain `-1.11153819 4.02466546 1.2` and the tool to report a mean of 0.7652. Up to 0.99, the shadow reference takes **obscuration**, the fraction of the solar disc the moon covers on the way into totality. Here it is 0.5. Above 0.99 the input moves the moon’s centre linearly to mid-totality. The **Eclipse slider position** on the page runs from 0 to 1, with 0.5 at mid-totality. Up to 99% obscuration on the way in, use obscuration × 0.40 / 0.99 for the Eclipse slider position.

Start the debug page's server with `make -C platforms/web DEBUG=1 serve`. Open [the eight-bit page](http://localhost:8000/?hdr=0), wait for Start and run this block in the browser console. It sets Path to the reference place (0.800656319), where maximum is at 19:15:41 UT on the central line. The eight-bit canvas preserves the numeric codes during readback.

```js
await new Promise((resolve, reject) => {
  const script = document.createElement('script');
  script.src = 'page_checks.js';
  script.onload = resolve;
  script.onerror = reject;
  document.head.append(script);
});
const square = (await (await fetch('square.txt')).text()).trim().split(/\s+/).map(Number);
Module._platform_set_playing(0);
Module._platform_set_path(ECLIPSE_REFERENCE_PATH);
Module._platform_set_eclipse(0.5 * 0.40 / 0.99);
await checkShadow('card.pgm', ...square);
```

Expect both image means near 0.765 and a mean absolute pixel difference (`meanAbsDiff`) of about 0.001 of the available direct sunlight. Use a canvas at least as wide and tall as the reference image so every reference pixel gets a sample. The check inserts the card, turns Wind off and waits for 1,024 sun samples in the accumulated shadow. Different sun samples and finite texels leave some difference near edges. Reload the page to restore the controls after console checks.

### Tree and bench seat

For a pixel comparison, generate the tree with Emscripten. Small differences in the host math library can change which flowers fit between branches. The following commands give the reference and the page the same tree.

```sh
emcc -std=c17 -O2 -Isrc tests/shadow_reference.c src/core/*.c src/world/*.c -sNODERAWFS=1 -sINITIAL_MEMORY=268435456 -o tests/build/shadow_reference.js
node tests/build/shadow_reference.js ground .9 512 3.6 -2.2 1.2 platforms/web/build/debug/tree.pgm
node tests/build/shadow_reference.js seat .9 256 1.41 -.55 .44 platforms/web/build/debug/seat.pgm
```

In the same console, compare these squares at 90% obscuration at the reference Path.

```js
Module._platform_set_playing(0);
Module._platform_set_eclipse(.9 * .40 / .99);
await checkShadow('tree.pgm', 3.6, -2.2, 1.2);
await checkShadow('seat.pgm', 1.41, -.55, .44, 1);
```

On open ground, expect both means near 0.561 and a mean absolute difference of about 0.01 of the available direct sunlight. The seat reference has a mean of 0.121. It contains only the tree’s shadow. The page includes the backrest’s shadow, so expect a darker patch behind the backrest. An error across the rest of the seat needs investigation.

### Independent render in Blender

The OBJ export contains the card and the tree’s shadow meshes. The host pinhole image contains only the card’s shadow. With Blender and Cycles installed, render the same square with the same sun. Run the block in one shell so the three coordinates reach Blender.

```sh
tests/build/shadow_reference obj tests/build/card.obj
tests/build/shadow_reference params 0.5 > tests/build/sun.json
read -r cx cz side < tests/build/square.txt
blender -b --factory-startup --python-exit-code 1 --python tools/blender_reference.py -- --obj tests/build/card.obj --params tests/build/sun.json --cx "$cx" --cz "$cz" --side "$side" --size 256 --samples 256 --out tests/build/blender.pgm
python3 tools/compare_pgm.py platforms/web/build/debug/card.pgm tests/build/blender.pgm --png tests/build/comparison.png
```

Expect the crescents in the same positions and a mean lit fraction near the host value of 0.765. Cycles includes sampling noise and the card’s physical thickness. Inspect differences along the outlines. The PNG shows the host calculation, Cycles and four times their absolute difference. To inspect the tree mesh and materials separately, render a view of the exported tree. Allow about 1.6 GB for the OBJ.

```sh
tests/build/shadow_reference tree-obj tests/build/tree.obj
blender -b --factory-startup --python-exit-code 1 --python tools/blender_tree.py -- --obj tests/build/tree.obj --params tests/build/sun.json --eye -2.5 1.65 3.5 --target 2.6 3.2 -2.6 --out tests/build/tree.png
```

Expect a still image of the tree from that camera position. This is a visual comparison.

## Sky and ground light

The `single` reference integrates light scattered once along each ray. It takes obscuration, as the pinhole reference does. The `second` mode isolates the next bounce in air and from the ground. The **all-orders reference** (`all`) traces light through any number of scattering events. It takes the Eclipse slider position. All three runs below use the reference Path (0.800656319). Each all-orders run traces four million paths per direction and colour channel. Allow about 80 seconds per all-orders run on an Apple silicon Mac. With only 20,000 paths, sampling noise can be larger than the model error.

```sh
tests/build/sky_reference single .9 > platforms/web/build/debug/single.json
tests/build/sky_reference all .5 > platforms/web/build/debug/totality.json
tests/build/sky_reference all .475 > platforms/web/build/debug/contact.json
```

Use the eight-bit page and load the console helpers as above. The single-scattering check sets Path from the file. The all-orders check sets both sliders from its file.

```js
Module._platform_set_playing(0);
Module._platform_set_eclipse(.9 * .40 / .99);
await checkSkySingle('single.json');
await checkSkyAll('totality.json');
await checkSkyAll('contact.json');
```

The calibration block must read `0x123456` before the console helper will report any numbers. Read the errors as fractions of the reference value. These are comparison values from the **host sky sampler**, which evaluates the page’s sky shaders on the CPU with the same texture formats and filtering. Canvas resolution and GPU precision affect the page results.

| Comparison at the reference Path | Worst directional error (red, green, blue) | Mean directional error (red, green, blue) |
|---|---|---|
| Single scattering at 90% obscuration | 0.8%, 0.6%, 0.5% | 0.1% per channel |
| All scattering orders at mid-totality | 7.6%, 4.6%, 6.8% | 3.4%, 1.8%, 4.0% |
| All scattering orders at second contact | 4.5%, 4.7%, 7.7% | 2.5%, 2.1%, 4.2% |

The single-scattering comparison counts channel values of at least 0.1 cd/m². At these two all-orders reference points, expect the light from the upper hemisphere and the total light on open ground to agree within about 4% in each channel. Inspect the worst direction as well as the mean, allowing for the reference’s reported standard error. For changes affecting low sun, also compare places near both ends of the central line. [Atmospheric model](rendering.md#wind-and-sky-tables)

Use the host sky sampler (`page`) to compare the light on open ground with the value used by the animals and cricket sound. To regenerate the animals’ committed ground-light table after changing its inputs, use the Make target.

```sh
tests/build/sky_reference page .5
make -C tests ground-light
```

At the reference place, expect 4.34 lux for `ground_lux`, 4.31 lux for `animals_lux` and 0.506 cd/m² for overhead sky luminance at mid-totality. The generator updates the ground-light values and the checksum of their inputs in [sky.c](../src/world/sky.c). Running it again with the same inputs should leave the file identical.

If the corona changes, check its brightness profile against the integral used for sky light. Before the outer fade, each term *a r*⁻ⁿ contributes 2*a*/(*n* − 2) times *r*²⁻ⁿ to the integral outside radius *r*. Compare these three terms with `sky_corona_beam_share`. The host sky sampler also integrates the light lost to the outer fade. Its `corona_tail` should match the subtraction in that function, currently 0.08017824. [Shader profile](../src/graphics/shaders/scene.glsl) · [Integral](../src/world/sky.c)

## GPU pass timings

Open the debug page with `?debug=1`. When the browser supports timestamp queries,
the readout shows each pass group's median and 90th percentile in
milliseconds from the latest sampled frames in which the group ran.
Call `crescentsGpuTimings()` in the console or through DevTools for the same
measurements as JSON, with a sample count for each group.

On Apple GPUs these intervals come from a shared GPU timeline and can include work outside the named pass.
Compare the same pass in the same state across builds on one device, and avoid adding or comparing different passes.

## Page images

The page builds with the committed images. To replace the **poster**, use three terminals at the repository root.

1. In terminal 1, start the debug page's server and leave it running. The capture uses its fixed camera.

   ```sh
   make -C platforms/web DEBUG=1 serve
   ```

2. In terminal 2, set `BROWSER` to the path of a Chromium-family browser executable. Start it with a private profile and leave it running.

   ```sh
   "$BROWSER" --headless=new --user-data-dir="$(mktemp -d)" --remote-debugging-port=9345 --enable-unsafe-webgpu --mute-audio about:blank
   ```

3. In terminal 3, capture the title view.

   ```sh
   node tools/capture_poster.mjs 9345 http://localhost:8000/ platforms/web/assets/poster.jpg
   ```

Expect a 2400 × 1260 JPEG of the title view without the page controls. The capture needs Node.js with global WebSocket support and a working WebGPU device.

To replace the **material textures**, install Pillow and libwebp (`cwebp`), and obtain the 2K JPEG colour (`diff`), OpenGL normal (`nor_gl`) and packed occlusion/roughness/metal (`arm`) maps for each material. Put the originals at `assets/ID/ID_MAP_2k.jpg`, substituting the Poly Haven identifier and map name. The seven sources are [Sakura Bark](https://polyhaven.com/a/sakura_bark), [Forrest Ground 01](https://polyhaven.com/a/forrest_ground_01), [Rock Surface](https://polyhaven.com/a/rock_surface), [Gravel Floor 02](https://polyhaven.com/a/gravel_floor_02), [Mossy Rock](https://polyhaven.com/a/mossy_rock), [Excavated Soil Wall](https://polyhaven.com/a/excavated_soil_wall) and [Oak Veneer 01](https://polyhaven.com/a/oak_veneer_01).

```sh
python3 tools/prepare_textures.py
```

Expect three WebP files per material in `platforms/web/assets/`. To redraw the **home-screen icons**, use the same Python environment.

```sh
python3 tools/make_icons.py
```

Expect three opaque PNGs beside the poster. The manifest names the two Android sizes. The page links the Apple touch icon separately.
