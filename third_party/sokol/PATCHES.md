# Local sokol patches

## Upstream files

The five sokol headers and their licence are pinned to upstream commit
`7cee0ba17c358985e4744fe8ac20b6829d328229` (18 August 2026).
Each SHA-256 digest below identifies one upstream file before local changes.

| File | Pristine SHA-256 |
|---|---|
| `sokol_app.h` | `9201ec333ab779a6a4fcaced1d3e003406bbde9c34cfd1d9ea45877c36809929` |
| `sokol_gfx.h` | `9335b9d67e7431da39364ea39ba35a58615e47edff5a16a68d94e8aa996e9c00` |
| `sokol_glue.h` | `6207d08f7ea5da43154f980c7fe314429eafb75922c6b41108ce2936f8240753` |
| `sokol_log.h` | `b1bf1403c738b8f18b09819d9190ac160298dd590440c9df57cb9d90b77eb29d` |
| `sokol_audio.h` | `e527091b2bc0c4ccbeb3f145489c0dbdbe74869247e30942c1e22bd580e2c4c7` |
| `LICENSE` | `72f9367756dba68918b8955092c14503934681862eee33cc16495a02f40025ef` |

## Local changes

Three headers have local changes marked `ECLIPSE-PATCH`. The patch check counts those blocks, undoes each patch in a temporary copy and verifies that the result matches the upstream file exactly.

| Header | Patch | ECLIPSE-PATCH blocks | Pristine SHA-256 |
|---|---|---:|---|
| `sokol_gfx.h` | `eclipse-patch.diff` | 9 | `9335b9d67e7431da39364ea39ba35a58615e47edff5a16a68d94e8aa996e9c00` |
| `sokol_app.h` | `eclipse-app-patch.diff` | 7 | `9201ec333ab779a6a4fcaced1d3e003406bbde9c34cfd1d9ea45877c36809929` |
| `sokol_audio.h` | `eclipse-audio-patch.diff` | 1 | `e527091b2bc0c4ccbeb3f145489c0dbdbe74869247e30942c1e22bd580e2c4c7` |

## WebGPU bind groups

A sokol WebGPU pipeline has two bind groups. Group 0 holds uniforms. Group 1 holds texture views and samplers. A shader such as `sky_transmittance` needs only uniforms, but the pipeline still requires an empty group 1. Without it Safari rejects the first command buffer and the page stays black. The change in `sokol_gfx.h` binds the cached empty group when the pipeline is selected. [Graphics patch](eclipse-patch.diff)

When updating sokol, check whether upstream already binds the empty group. Keep the change only if it is still needed. Verify that Safari draws the garden without a WebGPU validation error.

## WebGPU pass timings

The debug page (`make -C platforms/web DEBUG=1`) requests timestamp queries when the adapter offers them. The
app patch asks for the feature. The graphics patch adds the pass timestamps
before opening the encoder, resolves them in the frame's command buffer and
requests readback after submission. [App patch](eclipse-app-patch.diff) ·
[Graphics patch](eclipse-patch.diff)

When updating sokol, use any upstream hooks for these steps if available.
Check the debug page on a browser with timestamp queries and one without
them. The garden should draw in both cases. Without debug, confirm there
are no query resources or readback commands.

## WebGPU 16-bit depth

The frame count pass only needs to order a few distinct depth values. The
phone quality level also uses 16-bit depth for the tree sun shadow map.
The graphics patch exposes WebGPU's Depth16Unorm format to both.
[Graphics patch](eclipse-patch.diff)

When updating sokol, use its 16-bit depth format if available. Check the ground
and seat against the blocked-count references at both quality levels. At phone
quality, verify the tree sun shadow map uses Depth16Unorm and check direct
shadows on raised surfaces, such as the bench.

## Canvas tone mapping

The page chooses the canvas format at startup. On a floating-point canvas it requests extended range on an HDR screen and standard range on an SDR screen. Without the change in `sokol_app.h`, the mode stays fixed. On a Mac with both kinds of display attached, Safari can darken the garden on the SDR screen. Four blocks add the setter, store the requested mode and use it when configuring the canvas. [App patch](eclipse-app-patch.diff)

When updating sokol, check whether upstream can switch modes on an existing canvas. On a Mac with both displays, compare the floating-point canvas with `?hdr=0` on the SDR screen. Drag the window to the HDR screen and back. The midtones should match on SDR and the bright highlights should return on HDR without a reload.

## Canvas size and acquisition

In `sokol_app.h`, the framebuffer fits the device’s maximum 2D texture dimension at startup and on resize. Both dimensions and the input coordinate scale shrink together. The canvas keeps its CSS size. Without the change a wide, high-density window can request an invalid render target. A second change skips presentation if the browser returns no canvas texture. Otherwise sokol tries to create a view of the missing texture. [App patch](eclipse-app-patch.diff)

When updating sokol, check both behaviours independently. Resize a high-density window beyond the device limit and back. The garden should fill the window and touch should still track the finger. Simulate a failed texture acquisition followed by a successful one. The next draw should present normally.

## Web Audio startup

A browser can refuse to create an audio context or its processing node. The change in `sokol_audio.h` closes any partial context and reports that audio is unavailable. Without it the exception can interrupt startup. [Audio patch](eclipse-audio-patch.diff)

When updating sokol, check whether upstream handles both refusals. Try each one. The garden should start with both audio switches disabled. With audio available, check that the switches work after the first gesture.

For each change still needed after an update, refresh its marked block, diff and upstream digest. Run the host checks to verify the recorded files and patches.
