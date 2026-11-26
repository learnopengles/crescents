#include "core/log.h"
#include <stdarg.h>
#include <stdio.h>

static void default_stderr_sink(log_level_t level, const char *category, const char *message) {
    fprintf(stderr, "[%s] %s: %s\n", level == LOG_INFO ? "INFO" : "WARN", category, message);
}

static log_sink_fn g_sink = default_stderr_sink;

void log_set_sink(log_sink_fn fn) {
    g_sink = fn;
}

void log_event_impl(log_level_t level, const char *category, const char *fmt, ...) {
    char    buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_sink(level, category, buf);
}
