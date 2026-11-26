#ifndef ECLIPSE_CORE_LOG_H
#define ECLIPSE_CORE_LOG_H

#include "core/types.h"

typedef enum {
    LOG_INFO = 0,
    LOG_WARN = 1,
} log_level_t;

typedef void (*log_sink_fn)(log_level_t level, const char *category, const char *message);

void log_set_sink(log_sink_fn fn);

void log_event_impl(log_level_t level, const char *category, const char *fmt, ...);

/* Information events print only in a CRESCENTS_DEBUG build. Elsewhere the
   arguments are still checked but never evaluated, and their text is left out. */
#ifdef CRESCENTS_DEBUG
#define log_event(category, ...)  log_event_impl(LOG_INFO,  (category), __VA_ARGS__)
#else
#define log_event(category, ...)                                                                   \
    do {                                                                                           \
        if (0)                                                                                     \
            log_event_impl(LOG_INFO, (category), __VA_ARGS__);                                     \
    } while (0)
#endif
#define log_warn(category, ...)   log_event_impl(LOG_WARN,  (category), __VA_ARGS__)

#endif
