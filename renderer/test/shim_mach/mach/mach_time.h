/* SPDX-License-Identifier: MIT
 * For tests on Linux: the clock of a Mac, 24 MHz */
#pragma once
#include <stdint.h>
#include <time.h>
static inline uint64_t mach_absolute_time(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 24000000u + (uint64_t)t.tv_nsec * 24u / 1000u;
}
