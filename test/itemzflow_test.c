/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * itemzflow detection tests (specs/panel.md PANEL-17): ITEM00001 in the read-only app.db
 * lookup or a folder under /user/app means installed; anything else means absent.
 * Run with: bash test/run.sh */
#include "itemzflow.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_pass, g_fail;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (cond) {                                                                \
            g_pass++;                                                              \
        } else {                                                                   \
            g_fail++;                                                              \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));      \
        }                                                                          \
    } while (0)

int main(void) {
    char root[128], user_app[256], tid_dir[288], tid_file[288];
    snprintf(root, sizeof(root), "/tmp/lodestar-itemzflow-XXXXXX");
    if (!mkdtemp(root))
        return 2;
    snprintf(user_app, sizeof(user_app), "%s/user_app", root);
    snprintf(tid_dir, sizeof(tid_dir), "%s/%s", user_app, ITEMZFLOW_TID);
    snprintf(tid_file, sizeof(tid_file), "%s-file", tid_dir);
    if (mkdir(user_app, 0755))
        return 2;

    /* nothing installed: neither the database nor /user/app know ITEM00001 */
    CHECK(!itemzflow_present(0, user_app), "absent when neither signal is present");

    /* registered in app.db alone (the folder may be gone after a database rebuild) */
    CHECK(itemzflow_present(1, user_app), "present when the database registers ITEM00001");

    /* a real folder under /user/app alone (the database may not have been read yet) */
    if (!mkdir(tid_dir, 0755))
        CHECK(itemzflow_present(0, user_app), "present when /user/app/ITEM00001 exists");
    else
        CHECK(0, "fixture: mkdir ITEM00001");

    /* a regular file of that name is not an installed app folder */
    if (rmdir(tid_dir))
        return 2;
    int fd = open(tid_file, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return 2;
    close(fd);
    if (rename(tid_file, tid_dir))
        return 2;
    CHECK(!itemzflow_present(0, user_app), "a regular file named ITEM00001 does not count");
    if (unlink(tid_dir))
        return 2;

    /* a missing or empty base never crashes nor counts */
    CHECK(!itemzflow_present(0, root), "absent when the base folder does not exist");
    CHECK(!itemzflow_present(0, ""), "absent for an empty base path");
    CHECK(!itemzflow_present(0, NULL), "absent for no base path");

    if (rmdir(user_app) || rmdir(root))
        return 2;
    printf("itemzflow: %d checks, %d failed\n", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
