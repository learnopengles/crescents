#ifndef ECLIPSE_CORE_ASSERT_H
#define ECLIPSE_CORE_ASSERT_H

#include <stdio.h>
#include <stdlib.h>

/* A failed assertion stops the app, in every build. The page's build (NDEBUG)
   says only where, without the condition's text. */
#ifdef NDEBUG
#define ASSERT(cond)                                                                               \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "ASSERT FAILED at %s:%d\n", __FILE__, __LINE__);                       \
            abort();                                                                               \
        }                                                                                          \
    } while (0)
#define ASSERT_MSG(cond, msg) ASSERT(cond)
#else
#define ASSERT(cond)                                                                               \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "ASSERT FAILED: %s\n  at %s:%d in %s\n", #cond, __FILE__, __LINE__,    \
                    __func__);                                                                     \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

#define ASSERT_MSG(cond, msg)                                                                      \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "ASSERT FAILED: %s\n  %s\n  at %s:%d in %s\n", #cond, (msg), __FILE__, \
                    __LINE__, __func__);                                                           \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

#endif

#define STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)

#endif
