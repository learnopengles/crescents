#ifndef CRESCENTS_TESTS_TAP_H
#define CRESCENTS_TESTS_TAP_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

static int g_tap_count, g_tap_failures;

static void tap_begin(const char *label) {
    printf("# %s\n", label);
}

static void tap_result(bool passed, const char *message, const char *file, int line) {
    g_tap_count++;
    if (passed) {
        printf("ok %d - %s\n", g_tap_count, message);
    } else {
        printf("not ok %d - %s\n  ---\n  at: %s:%d\n  ---\n", g_tap_count, message, file, line);
        g_tap_failures++;
    }
}

#define TAP_OK(cond, msg) tap_result((cond), (msg), __FILE__, __LINE__)

static void tap_end(void) {
    printf("1..%d\n", g_tap_count);
    if (g_tap_failures > 0) {
        fprintf(stderr, "FAIL: %d/%d assertions failed\n", g_tap_failures, g_tap_count);
        exit(1);
    }
}

#endif
