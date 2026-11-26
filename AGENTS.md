# Working on Crescents

Crescents is a C17 garden rendered with WebGPU in the browser. The tree casts computed crescent shadows during a total solar eclipse.

## Commands

From the repository root, run the host tests and lints after each change. Allow a few seconds for a warm check and longer for compilation.

```sh
make -C tests check
```

Build the page or start the local server with the web Makefile. [Build prerequisites](README.md#build-and-run)

```sh
make -C platforms/web
make -C platforms/web serve
```

The page checks need the debug page. Build or serve it with `DEBUG=1` added to either command. [Checks](docs/checks.md)

## Layout

| Directory | Responsibility |
|---|---|
| `src/core` | Types, assertions, arenas, logging, math and frame pacing. |
| `src/input` | Keyboard, mouse and touch state. |
| `src/world` | Camera, eclipse, sky data, garden geometry, shadow selection and animal behaviour. |
| `src/audio` | Stereo synthesis for music, wind and crickets. |
| `src/graphics` | GPU resources, shaders and rendering passes. |
| `src/app` | Connects input, simulation, sound and drawing. |
| `src/platform` | Browser events, display refresh, audio delivery and functions called by the page. |

[Code guide](docs/modules.md) · [Allowed dependencies](tools/layers.yaml)

## Constraints

1. Allocate from fixed arenas at startup. Heap allocation in `src/` is allowed only in `platform/` and `core/arena.c`. Create geometry buffers once. Material textures arrive once per file. Rebuild size-dependent render targets only for a settled resize. Avoid per-frame allocations. The browser stack is 64 kB. Keep individual stack arrays under about 1 kB.
2. Include sokol headers only in `src/graphics/*.c`, `src/graphics/*_internal.h` and `src/platform/`.
3. World, input and audio can depend only on core and their own layer. Keep GPU access and mutable global state out of world, input and audio.
4. Instance repeated geometry. Send per-frame changes as uniforms and keep geometry on the GPU.
5. Number uniform-block bindings consecutively from zero within each shader program. The pinned WebGPU backend misbinds sparse slots.
6. Preserve the vendored sokol headers outside the fenced patches. Keep the patches and diffs in the [patch inventory](third_party/sokol/PATCHES.md).
7. Keep only the code, files and options needed for the task.
8. Keep light in physical units up to exposure and the tone map. Define physical constants of the atmosphere and eclipse once in [sky.h](src/world/sky.h) or [eclipse.h](src/world/eclipse.h). Pass them to shaders as uniforms. Keep the camera’s exposure and tone-map calibration in the shaders, each value in one place. Compare sky changes with the host sky reference and page readback.
9. Preserve whole blocked-sample counts under GPU rounding in the frame count texture (RG8) and the accumulated shadow (RG16F). Check shadow changes against the host reference, the page and Blender. [Reference procedures](docs/checks.md)

## Delivery

Stay within the requested scope. Stop and report an incorrect or blocked requirement. Leave changes in the working tree without committing. Keep tests that check breakable behaviour against an independent calculation, published value or brute-force result. Remove redundant tests when changing the code they cover. Report changed files, the host check result and anything unverified. Rendering requires a separate GPU check.
