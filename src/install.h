/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Installs with the system's background transfer service (BGFT), as its own installer
 * does: for add-ons, whose record in addcont.db only the system may write. */
#pragma once

#include <stdint.h>


/* Space reservation accounting for queued installer work (P4N-18). Bytes conservatively stay
 * reserved for the whole payload run, even after an install finishes or fails, because BGFT's
 * copy/install lifecycle is system-owned and a later payload load reevaluates the real disk. */
static inline uint64_t install_reserve_add(uint64_t reserved, uint64_t size) {
    return UINT64_MAX - reserved < size ? UINT64_MAX : reserved + size;
}

static inline int install_space_ok(uint64_t pkg_size, uint64_t free_bytes, uint64_t margin, uint64_t reserved) {
    uint64_t usable = free_bytes > margin ? free_bytes - margin : 0;
    return pkg_size <= usable && reserved <= usable - pkg_size;
}

/* Starts installing the pkg at path (as the system names it: /user/data/..., /mnt/usb0/...)
 * for user, shown as name. Returns the BGFT task id, or -1 (msg says why). The install
 * runs in the system: its result shows in /user/addcont. */
int install_pkg(const char *path, const char *name, int user, char *msg, unsigned long n);

/* Closes the installer service, when it was opened: the next payload in this process
 * finds it closed. */
void install_close(void);

/* Called by install.c for every positive task id the system returns, even when registration
 * or start later fails: the id is occupied for the rest of the payload run. */
void bgft_task_id_taken(uint32_t id);
