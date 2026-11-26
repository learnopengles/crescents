#include "platform/gpu_timer.h"

#include <emscripten/emscripten.h>

enum { MAX_PASSES = 48, QUERY_COUNT = 2 * MAX_PASSES, SAMPLE_INTERVAL = 8 };
#define QUERY_BYTES (QUERY_COUNT * sizeof(uint64_t))

static struct {
    WGPUPassTimestampWrites writes;
    WGPUBuffer resolve, readback;
    const char *labels[MAX_PASSES];
    unsigned count, frame;
    bool enabled, pending;
} timer;

EM_JS(int, debug_gpu_timing, (void), { return Module['gpuTiming'] ? 1 : 0; })

EM_JS(void, publish_gpu_timing, (int count, const char *const *labels, const double *ms), {
    var groups = Object.create(null);
    for (var i = 0; i < count; i++) {
        var label = UTF8ToString(HEAPU32[(labels >>> 2) + i]);
        groups[label] = (groups[label] || 0) + HEAPF64[(ms >>> 3) + i];
    }
    Module['gpuCapture'](groups);
})

bool gpu_timer_request_feature(WGPUAdapter adapter) {
    timer.enabled = debug_gpu_timing() && wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    return timer.enabled;
}

const WGPUPassTimestampWrites *gpu_timer_pass(WGPUDevice device, const char *label) {
    if (!timer.enabled || timer.pending || timer.frame % SAMPLE_INTERVAL || !label || timer.count == MAX_PASSES)
        return NULL;
    if (!timer.writes.querySet) {
        timer.writes.querySet = wgpuDeviceCreateQuerySet(device, &(WGPUQuerySetDescriptor){
            .type = WGPUQueryType_Timestamp, .count = QUERY_COUNT,
        });
        timer.resolve = wgpuDeviceCreateBuffer(device, &(WGPUBufferDescriptor){
            .usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc, .size = QUERY_BYTES,
        });
        timer.readback = wgpuDeviceCreateBuffer(device, &(WGPUBufferDescriptor){
            .usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead, .size = QUERY_BYTES,
        });
    }
    /* Pass labels are string literals. They outlive the asynchronous readback. */
    timer.labels[timer.count] = label;
    timer.writes.beginningOfPassWriteIndex = 2 * timer.count;
    timer.writes.endOfPassWriteIndex = 2 * timer.count + 1;
    timer.count++;
    return &timer.writes;
}

void gpu_timer_resolve(WGPUCommandEncoder encoder) {
    if (!timer.count || timer.pending)
        return;
    unsigned queries = 2 * timer.count;
    wgpuCommandEncoderResolveQuerySet(encoder, timer.writes.querySet, 0, queries, timer.resolve, 0);
    wgpuCommandEncoderCopyBufferToBuffer(encoder, timer.resolve, 0, timer.readback, 0, queries * sizeof(uint64_t));
}

static void read_timestamps(WGPUMapAsyncStatus status, WGPUStringView message, void *user1, void *user2) {
    (void)message;
    (void)user1;
    (void)user2;
    if (status == WGPUMapAsyncStatus_Success && timer.readback) {
        const uint64_t *ticks = wgpuBufferGetConstMappedRange(timer.readback, 0, 2 * timer.count * sizeof(uint64_t));
        double ms[MAX_PASSES];
        unsigned i = 0;
        while (ticks && i < timer.count && ticks[2 * i + 1] >= ticks[2 * i]) {
            ms[i] = (double)(ticks[2 * i + 1] - ticks[2 * i]) * 1e-6;
            i++;
        }
        wgpuBufferUnmap(timer.readback);
        if (i == timer.count)
            publish_gpu_timing((int)i, timer.labels, ms);
    }
    timer.count = 0;
    timer.pending = false;
}

void gpu_timer_submitted(void) {
    if (!timer.enabled)
        return;
    timer.frame++;
    if (!timer.count || timer.pending)
        return;
    timer.pending = true;
    wgpuBufferMapAsync(timer.readback, WGPUMapMode_Read, 0, 2 * timer.count * sizeof(uint64_t),
                       (WGPUBufferMapCallbackInfo){
                           .mode = WGPUCallbackMode_AllowSpontaneous, .callback = read_timestamps,
                       });
}

void gpu_timer_shutdown(void) {
    if (timer.readback) {
        WGPUBuffer readback = timer.readback;
        timer.readback = NULL;
        wgpuBufferDestroy(readback);
        wgpuBufferRelease(readback);
        wgpuBufferRelease(timer.resolve);
        wgpuQuerySetRelease(timer.writes.querySet);
    }
}
