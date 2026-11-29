/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stdint.h>

/* PANEL-14: OpenOrbis defines CLOCK_MONOTONIC as 1 (Linux), which maps to FreeBSD CLOCK_VIRTUAL
 * (process CPU time) on PS4 and stalls timers while sleeping. Use libkernel's monotonic
 * microsecond clock on PS4 builds. */
#if defined(PANEL_PS4)
#include <orbis/libkernel.h>
static inline int64_t panel_mono_ms(void) {
    return (int64_t)(sceKernelGetProcessTime() / 1000ULL);
}
#else
#include <time.h>
static inline int64_t panel_mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif
