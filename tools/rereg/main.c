/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * rereg: re-register titles that are still installed under /user/app but lost their
 * database rows, typically after the system rebuilt a database it had flagged as
 * corrupted. The rebuild runs without the jailbreak's patches, so packages signed
 * for it are not picked up again: the files stay on disk, the menu entries are gone.
 *
 * Registration is the system's own work: rereg only asks for it, one title at a time,
 * through sceAppInstUtilAppInstallTitleDir. Nothing is copied and no database file is
 * touched by this payload; ShellCore writes its rows itself. Titles already registered
 * answer 0x80990002 ("already known") and nothing changes for them.
 *
 * Guards, both fail-closed: it refuses to run while a mount daemon holds the shared
 * lock port 9032 (registration must not race a daemon's own scan), or while the
 * system keeps any app/appinfo/addcont database-corrupt marker. The per-title result
 * is in /data/rereg.log. */
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <ps4/kernel.h>

typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
int sceKernelLoadStartModule(const char *, size_t, const void *, uint32_t, void *, int *);
int sceAppInstUtilInitialize(void);
int sceUserServiceInitialize(void *);

typedef int (*title_dir_fn)(const char *title_id, const char *dir, void *reserved);

#define LOCK_PORT 9032 /* shared with Lodestar and PS4Mount on purpose */
#define MAX_TITLES 128

static int logfd = -1;

static void lg(const char *msg) {
    if (logfd >= 0) {
        write(logfd, msg, strlen(msg));
        write(logfd, "\n", 1);
    }
}

static void notify(const char *msg) {
    notify_request_t req;
    bzero(&req, sizeof req);
    strncpy(req.message, msg, sizeof req.message - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

/* The shared lock itself, held for the whole run. Probing and closing it would leave a
 * race in which a mount daemon could start after the probe and register concurrently. */
static int daemon_lock(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1; /* cannot tell: fail closed */
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(LOCK_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

int main(void) {
    logfd = open("/data/rereg.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    lg("rereg: start");

    int lock = daemon_lock();
    if (lock < 0) {
        lg("rereg: a mount daemon holds the lock port, aborting");
        notify("rereg: hay un gestor de montaje en marcha. Deténlo antes");
        return 0;
    }
    static const char *const corrupt_markers[] = {
        "/system_data/priv/mms/app.db-corrupt",
        "/system_data/priv/mms/appinfo.db-corrupt",
        "/system_data/priv/mms/addcont.db-corrupt",
    };
    for (int i = 0; i < 3; i++) {
        if (file_exists(corrupt_markers[i])) {
            lg("rereg: system database corrupt marker present, aborting");
            notify("rereg: la base está marcada como dañada; no se hace nada");
            close(lock);
            return 0;
        }
    }

    sceUserServiceInitialize(0);
    sceAppInstUtilInitialize();

    uint32_t h = 0;
    if (kernel_dynlib_handle(getpid(), "libSceAppInstUtil.sprx", &h)) {
        int res = 0;
        int lh = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, &res);
        if (lh > 0)
            h = (uint32_t)lh;
    }
    title_dir_fn title_dir = NULL;
    if (h)
        title_dir = (title_dir_fn)kernel_dynlib_dlsym(getpid(), h, "sceAppInstUtilAppInstallTitleDir");
    if (!title_dir) {
        lg("rereg: sceAppInstUtilAppInstallTitleDir not found, aborting");
        notify("rereg: no se encontró el registro del sistema");
        close(lock);
        return 0;
    }
    lg("rereg: sceAppInstUtilAppInstallTitleDir resolved");

    DIR *d = opendir("/user/app");
    if (!d) {
        lg("rereg: cannot open /user/app");
        close(lock);
        return 0;
    }

    /* collect the ids first: registration may change the folder while scanning */
    char tids[MAX_TITLES][10];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < MAX_TITLES) {
        if (strlen(e->d_name) != 9)
            continue;
        char pkg[64];
        snprintf(pkg, sizeof pkg, "/user/app/%s/app.pkg", e->d_name);
        if (!file_exists(pkg))
            continue; /* empty leftovers of unmounted games: nothing to register */
        snprintf(tids[n++], 10, "%s", e->d_name);
    }
    closedir(d);

    char line[256];
    snprintf(line, sizeof line, "rereg: %d title(s) with content under /user/app", n);
    lg(line);
    notify("rereg: re-registrando lo instalado, un momento...");

    int ok = 0, already = 0, fail = 0;
    for (int i = 0; i < n; i++) {
        int rc = title_dir(tids[i], "/user/app/", NULL);
        if (rc == 0)
            ok++;
        else if (rc == (int)0x80990002)
            already++;
        else
            fail++;
        snprintf(line, sizeof line, "rereg: %s rc=0x%08x", tids[i], rc);
        lg(line);
    }

    snprintf(line, sizeof line, "rereg: done ok=%d already=%d fail=%d of %d", ok, already, fail, n);
    lg(line);
    if (fail)
        notify("rereg: terminado con errores, mira /data/rereg.log");
    else
        notify("rereg: re-registro terminado. Comprueba el menú de inicio");
    close(lock);
    if (logfd >= 0)
        close(logfd);
    return 0;
}
