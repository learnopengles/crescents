# Crescents

Crescents is a garden you can walk through in a browser during a total solar eclipse. Gaps between the blossoms project images of the partly covered sun onto the stone path.

[Try it in your browser](https://learnopengles.github.io/crescents/). It needs WebGPU.

[![The garden seen from above, with a cherry tree in blossom beside a stone path and a bench](platforms/web/assets/poster.jpg)](https://learnopengles.github.io/crescents/)

## Explore the garden

Choose **Start** to descend to the path and start the eclipse clock. With reduced motion enabled, the page skips the flight.

- **Walk** with W, A, S and D. Hold Shift to run.
- **Look with the keyboard** by holding an arrow key to turn or tilt. Zoom in for finer turns.
- **Look with the mouse** by clicking in the garden to capture the pointer. Press Esc to release it. If capture is unavailable, hold the mouse button and drag.
- **On a touch screen**, drag from the lower left corner to walk and drag anywhere else to look. Pinch to zoom. Tap the lower half of the screen to see these controls again.

Open **Eclipse and time**, the button showing the percentage of the sun that the moon covers.

- **Eclipse** moves from the first touch of the discs to the last. The middle of the slider is the middle of totality, when the moon covers the whole solar disc. Pause with Space or the play button to study the changing shadows. Q and E move the slider, with Shift for finer steps.
- **Path** chooses a place on the central line, the track of the centre of the moon’s shadow across Earth. The garden stays the same as you move along the line. The sun’s height, the local clock and the duration of totality change.
- Use **Zoom**, the mouse wheel or a pinch to look closely at the sun. Turn on **Solar filter** with the switch or F to see the thin crescent just before totality.

Open **Settings** for **Wind**, **Sound** (wind and crickets) and **Music** (singing bowls and a drone). Wind starts off on a touch screen, and rests on a computer while the frame rate allows only a few sun samples. Sound starts after a click, tap or keypress. Watch the flowers as daylight fades. Bees head home, butterflies settle and fireflies begin to flash.

In **Settings**, **Share** makes a link to the current view: the place, the moment, where you stand and look, the zoom and the solar filter. The link opens paused at that moment unless time was running. A place far from the central line is ignored, and every value is limited to what the controls can reach.

## Build and run

The garden uses WebGPU. Open it over HTTPS or on localhost in a browser with WebGPU and hardware acceleration. A browser without WebGPU shows the poster without downloading the garden.

The web build runs only on an Apple silicon Mac. It downloads a pinned macOS arm64 build of the sokol-shdc shader compiler on first use and checks its SHA-256 digest. You also need GNU Make, Emscripten with its WebGPU port, Node.js and Python 3. For an offline build, the compiler and the Emscripten port and system libraries must already be cached. The material textures ship with the source.

The web build runs the stalk clearance, tree seat caster and ground cover ray searches in Node.js. WebAssembly holds the results.

From the repository root, run the following command and open [localhost:8000](http://localhost:8000/).

```sh
make -C platforms/web serve
```

## Publish

Build the static site from the repository root. Replace the example address with the public HTTPS address of the folder where the page will live.

```sh
make -C platforms/web dist SITE_URL=https://example.org/crescents/
```

Upload the **contents** of `platforms/web/build/dist/` together. They include the page, JavaScript, WebAssembly, images, home-screen manifest, licence and notices. The page loads its files relative to its own folder. The build uses `SITE_URL` for the social share image and page URL. Use the final folder address without a query or fragment. Check the address in a share preview after publishing. You can omit `SITE_URL` for a local preview.

## How it works

The C code computes the sun and moon for the selected place and time. The renderer samples points on the sun’s uncovered part and projects the tree along each direction onto the ground. Where more directions pass through the canopy, the path receives more light. The sky has its own calculation because air outside the moon’s shadow can still scatter daylight into the garden during totality.

- [Rendering the eclipse](docs/rendering.md) follows the light from the eclipse geometry to a display pixel.
- [Code guide](docs/modules.md) follows input through the C code to the picture and sound.
- [Shader guide](docs/shaders.md) matches each shader file to its passes, inputs and outputs.

## Why C, sokol and WebGPU

The browser and the host tests use the same C17 eclipse model. Emscripten compiles it to WebAssembly for the page, and the native tests check the duration of totality against NASA’s predictions at six places along the path. [Web build](platforms/web/Makefile) · [Eclipse tests](tests/unit_tests.c)

The sokol headers let the C code receive browser input, draw with WebGPU and play stereo sound. The five headers ship with the source at one pinned revision, with each local change recorded. [sokol](https://github.com/floooh/sokol) · [Local patches](third_party/sokol/PATCHES.md)

Chrome, Edge, Firefox and Safari ship WebGPU on supported systems. Its floating-point textures let the renderer store sky brightness in physical units from daylight through totality. Where the browser and screen support high dynamic range, the garden can show brighter highlights in the sun’s corona. [Browser support](https://web.dev/blog/webgpu-supported-major-browsers) · [Rendering the eclipse](docs/rendering.md)

## Checks and limits

Run the host tests and source checks from the repository root. They need a C17 compiler with address and undefined-behaviour sanitizers, GNU Make, Python 3 and the `patch` utility.

```sh
make -C tests check
```

The host tests check eclipse geometry, shadows, garden behaviour, sound and frame pacing. To compare actual canvas pixels against independent calculations, see [Checks and generated data](docs/checks.md).

The model uses a cloudless atmosphere with light haze over a smooth Earth. The predicted times when the discs touch assume a smooth lunar edge and omit atmospheric refraction. The visible lunar mountains and corona streamers are illustrative. The animals respond to light on a compressed timescale, and the fireflies appear a few weeks early for the season.

## Sources and licence

Fred Espenak’s NASA/GSFC eclipse predictions supply the path and contact geometry. The atmosphere follows Bruneton and Neyret and Hillaire. The planets come from JPL Horizons and the stars from the Yale Bright Star Catalogue. The cricket song follows Bertram et al. (2013, PLoS ONE 8:e69247) and *The Singing Insects of North America*. [Eclipse elements](https://eclipse.gsfc.nasa.gov/SEbeselm/SEbeselm2001/SE2024Apr08Tbeselm.html) · [Rendering the eclipse](docs/rendering.md) · [Sound synthesis](src/audio/audio.c)

The garden was modelled on this [reference picture](docs/reference_diorama.webp), created with ChatGPT.

Kevin Brothaler directed the work, and AI coding agents wrote most of the code: Anthropic’s Claude through Claude Code, and OpenAI’s Codex.

Kevin Brothaler’s project code is licensed under Apache-2.0. The page uses Andre Weissflog’s sokol headers under the zlib licence and scanned materials from Poly Haven under CC0. The texture preparation script lists the seven materials and their source identifiers. [Licence](LICENSE) · [Third-party notices](platforms/web/assets/NOTICES.txt) · [Texture sources](tools/prepare_textures.py)
