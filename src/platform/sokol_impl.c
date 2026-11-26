/* The one translation unit that compiles the sokol implementations.
   Web only, WebGPU only. */

#if !defined(__EMSCRIPTEN__)
#  error "This project builds for the web (Emscripten) only"
#endif

/* The debug page times its passes (third_party/sokol/PATCHES.md). */
#ifdef CRESCENTS_DEBUG
#include "platform/gpu_timer.h"
#define ECLIPSE_GPU_TIMER
#endif
#define SOKOL_IMPL
#define SOKOL_WGPU

#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include "sokol_audio.h"
