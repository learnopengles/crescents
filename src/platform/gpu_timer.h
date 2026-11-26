#ifndef PLATFORM_GPU_TIMER_H
#define PLATFORM_GPU_TIMER_H

#include <stdbool.h>
#include <webgpu/webgpu.h>

bool gpu_timer_request_feature(WGPUAdapter adapter);
const WGPUPassTimestampWrites *gpu_timer_pass(WGPUDevice device, const char *label);
void gpu_timer_resolve(WGPUCommandEncoder encoder);
void gpu_timer_submitted(void);
void gpu_timer_shutdown(void);

#endif
