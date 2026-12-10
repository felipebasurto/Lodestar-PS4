/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Read-only itemzflow detection (PANEL-17). A user report says a scan or database repair of
 * itemzflow can corrupt the system database while games registered by Lodestar are present;
 * the cause is not confirmed on a console. Never writes, locks or deletes anything. */
#include "itemzflow.h"

#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>

int itemzflow_present(int db_registered, const char *user_app_dir) {
    if (db_registered)
        return 1;
    if (!user_app_dir || !*user_app_dir)
        return 0;
    char p[PATH_MAX];
    int n = snprintf(p, sizeof(p), "%s/%s", user_app_dir, ITEMZFLOW_TID);
    if (n <= 0 || (size_t)n >= sizeof(p))
        return 0;
    struct stat st;
    return !stat(p, &st) && S_ISDIR(st.st_mode);
}
