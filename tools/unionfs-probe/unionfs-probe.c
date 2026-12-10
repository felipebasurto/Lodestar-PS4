/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * One-shot probe for issue #44: does the 9.00 kernel accept unionfs mounts?
 * Standalone like benchdisk, deliberately separate from the daemon. Scratch files
 * live only under /data/lodestar-probe, every mount the probe makes is unmounted
 * before it returns, and game trees are only ever listed, never written. The full
 * record lands in /data/lodestar-probe/result.txt and one popup says the verdict. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <ps4/kernel.h>

#include "mem.h"

#ifndef PROBE_BUILD
#define PROBE_BUILD "unknown"
#endif

#define PROBE_VER 1
#define ROOT "/data/lodestar-probe"
#define LOWER ROOT "/lower"
#define UPPER ROOT "/upper"
#define RESULT ROOT "/result.txt"
#define LIST_CAP 24

#define IOV(s) {(void *)(s), strlen(s) + 1}

/* sceKernelSendNotificationRequest's request, the same OrbisNotificationRequest layout
 * the daemon uses: 3120 bytes, the text at offset 45. */
typedef struct {
    int32_t type;
    int32_t req_id;
    int32_t priority;
    int32_t msg_id;
    int32_t target_id;
    int32_t user_id;
    int32_t unk1;
    int32_t unk2;
    int32_t app_id;
    int32_t error_num;
    int32_t unk3;
    uint8_t use_icon_uri;
    char message[1024];
    char icon_uri[1024];
    char unk[1024];
} notify_request_t;
_Static_assert(sizeof(notify_request_t) == 3120, "notify_request_t must be 3120 bytes");
_Static_assert(offsetof(notify_request_t, message) == 45, "notify_request_t message offset must be 45");

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

/* --- output: every line goes to stdout and to result.txt --- */

static int g_out = -1;

static void emit(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    printf("%s\n", line);
    if (g_out >= 0) {
        write(g_out, line, (size_t)n);
        write(g_out, "\n", 1);
    }
}

static void popup(const char *text) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    req.target_id = -1;
    snprintf(req.message, sizeof(req.message), "%s", text);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

/* --- scratch setup --- */

static int mk_dir(const char *path) {
    if (mkdir(path, 0755) && errno != EEXIST)
        return errno;
    return 0;
}

static int write_file(const char *path, const char *data) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return errno;
    size_t len = strlen(data);
    ssize_t w = write(fd, data, len);
    int err = w == (ssize_t)len ? 0 : errno;
    close(fd);
    return err;
}

static int dir_has(const char *path, const char *name) {
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", path, name);
    struct stat st;
    return stat(p, &st) == 0;
}

static void emit_listing(const char *tag, const char *path) {
    DIR *d = opendir(path);
    if (!d) {
        emit("%s opendir errno=%d (%s)", tag, errno, strerror(errno));
        return;
    }
    char names[2048];
    size_t off = 0;
    int total = 0, shown = 0;
    names[0] = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        total++;
        if (shown < LIST_CAP && off + strlen(e->d_name) + 2 < sizeof(names)) {
            off += snprintf(names + off, sizeof(names) - off, "%s%s", shown ? "," : "", e->d_name);
            shown++;
        }
    }
    closedir(d);
    emit("%s ls entries=%d%s: %s", tag, total, total > shown ? " (truncated)" : "", names);
    emit("%s has upper.txt=%d lower.txt=%d shared.txt=%d", tag,
         dir_has(path, "upper.txt"), dir_has(path, "lower.txt"), dir_has(path, "shared.txt"));
}

static void emit_shared(const char *tag, const char *path) {
    char p[PATH_MAX], buf[64];
    snprintf(p, sizeof(p), "%s/shared.txt", path);
    int fd = open(p, O_RDONLY);
    if (fd < 0) {
        emit("%s shared.txt absent errno=%d (%s)", tag, errno, strerror(errno));
        return;
    }
    ssize_t r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r < 0) {
        emit("%s shared.txt read errno=%d (%s)", tag, errno, strerror(errno));
        return;
    }
    buf[r] = 0;
    char *nl = strchr(buf, '\n');
    if (nl)
        *nl = 0;
    emit("%s shared.txt content=\"%s\"", tag, buf);
}

/* --- the unionfs mount attempts --- */

/* FreeBSD mounts unionfs by covering the lower directory: fspath is the covered
 * (lower) directory and the upper layer arrives in the "unionfs" option, with "from"
 * carrying the same path for mount-table display. copymode is a string option;
 * notime is a flag, passed with a NULL value the way mount(8) passes flags. */
static int probe_mount(const char *tag, const char *upper, const char *target, int with_opts) {
    struct iovec iov[] = {
        IOV("fstype"), IOV("unionfs"),
        IOV("fspath"), IOV(target),
        IOV("from"), IOV(upper),
        IOV("unionfs"), IOV(upper),
        IOV("copymode"), IOV("transparent"),
        {"notime", sizeof("notime")}, {NULL, 0}
    };
    int n = with_opts ? 12 : 8;
    errno = 0;
    int rc = nmount(iov, n, 0);
    int err = rc ? errno : 0;
    emit("%s nmount unionfs target=%s upper=%s opts=%s rc=%d errno=%d (%s)",
         tag, target, upper, with_opts ? "copymode=transparent,notime" : "none",
         rc, err, err ? strerror(err) : "ok");
    if (rc)
        return 0;

    struct statfs sf;
    if (!statfs(target, &sf))
        emit("%s mounted fstype=%s mntfrom=%s", tag, sf.f_fstypename, sf.f_mntfromname);
    else
        emit("%s statfs errno=%d (%s)", tag, errno, strerror(errno));
    emit_listing(tag, target);
    emit_shared(tag, target);

    errno = 0;
    int urc = unmount(target, 0);
    int uerr = urc ? errno : 0;
    emit("%s unmount rc=%d errno=%d (%s)", tag, urc, uerr, uerr ? strerror(uerr) : "ok");
    if (urc) {
        /* Never leave a unionfs stacked: one immediate retry, all handles are closed. */
        errno = 0;
        urc = unmount(target, 0);
        uerr = urc ? errno : 0;
        emit("%s unmount retry rc=%d errno=%d (%s)", tag, urc, uerr, uerr ? strerror(uerr) : "ok");
    }
    if (!statfs(target, &sf))
        emit("%s after-unmount fstype=%s", tag, sf.f_fstypename);
    else
        emit("%s after-unmount statfs errno=%d (%s)", tag, errno, strerror(errno));
    return 1;
}

/* A running PS4 title keeps /mnt/sandbox/pfsmnt/<TID>-app0 mounted (same scan the
 * daemon uses). Returns the count and copies the first match into out. */
static int find_game_app0(char *out, size_t outlen) {
    int n = getfsstat(NULL, 0, MNT_NOWAIT);
    if (n <= 0)
        return 0;
    int cap = n + 16;
    struct statfs *list = mem_alloc(sizeof(*list) * (size_t)cap);
    if (!list)
        return 0;
    n = getfsstat(list, (long)(sizeof(*list) * (size_t)cap), MNT_NOWAIT);
    static const char prefix[] = "/mnt/sandbox/pfsmnt/";
    int count = 0;
    for (int i = 0; i < n; i++) {
        const char *on = list[i].f_mntonname;
        if (strlen(on) != sizeof(prefix) - 1 + 9 + 5 || strncmp(on, prefix, sizeof(prefix) - 1) ||
            strcmp(on + sizeof(prefix) - 1 + 9, "-app0"))
            continue;
        if (!strncmp(on + sizeof(prefix) - 1, "LODS00001", 9))
            continue; /* the Lodestar panel app itself is not a game */
        if (!count)
            snprintf(out, outlen, "%s", on);
        count++;
    }
    mem_free(list);
    return count;
}

static void fw_decode_local(uint32_t raw, unsigned *major, unsigned *minor) {
    *major = ((raw >> 28) & 0xf) * 10 + ((raw >> 24) & 0xf);
    *minor = ((raw >> 20) & 0xf) * 10 + ((raw >> 16) & 0xf);
}

int main(void) {
    /* The scratch root must exist before result.txt can be opened. */
    int err = mk_dir(ROOT);
    if (err)
        printf("setup mkdir %s errno=%d (%s)\n", ROOT, err, strerror(err));
    g_out = open(RESULT, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (g_out < 0)
        printf("setup open %s errno=%d (%s): results only on stdout\n", RESULT, errno, strerror(errno));

    uint32_t fw_raw = kernel_get_fw_version();
    unsigned fw_major = 0, fw_minor = 0;
    fw_decode_local(fw_raw, &fw_major, &fw_minor);
    emit("payload=unionfs-probe probe_ver=%d build=%s fw=%u.%02u fw_raw=0x%08x pid=%d realtime=%lld",
         PROBE_VER, PROBE_BUILD, fw_major, fw_minor, fw_raw, (int)getpid(), (long long)time(NULL));

    err = mk_dir(LOWER);
    emit("setup mkdir %s errno=%d%s", LOWER, err, err ? strerror(err) : "");
    err = mk_dir(UPPER);
    emit("setup mkdir %s errno=%d%s", UPPER, err, err ? strerror(err) : "");
    err = write_file(LOWER "/lower.txt", "only in lower\n");
    emit("setup write lower/lower.txt errno=%d", err);
    err = write_file(LOWER "/shared.txt", "shared: from lower\n");
    emit("setup write lower/shared.txt errno=%d", err);
    err = write_file(UPPER "/upper.txt", "only in upper\n");
    emit("setup write upper/upper.txt errno=%d", err);
    err = write_file(UPPER "/shared.txt", "shared: from upper\n");
    emit("setup write upper/shared.txt errno=%d", err);

    int ok_opts = probe_mount("variant-opts", UPPER, LOWER, 1);
    emit_listing("variant-opts-restored", LOWER);
    int ok_plain = probe_mount("variant-plain", UPPER, LOWER, 0);
    emit_listing("variant-plain-restored", LOWER);

    int mounted = ok_opts || ok_plain;
    emit("scratch verdict: unionfs %s", mounted ? "MOUNTED" : "REFUSED");
    if (!mounted) {
        emit("game step skipped: unionfs did not mount even over scratch dirs");
    } else {
        char game[PATH_MAX];
        int count = find_game_app0(game, sizeof(game));
        emit("game scan app0-mounts=%d", count);
        if (!count) {
            emit("game step skipped: no game running");
        } else {
            struct statfs sf;
            if (!statfs(game, &sf))
                emit("game before fstype=%s mntfrom=%s target=%s", sf.f_fstypename, sf.f_mntfromname, game);
            probe_mount("game", UPPER, game, ok_opts);
        }
    }

    const char *verdict_en = mounted ? "unionfs mounts WORK on this kernel"
                                     : "unionfs mounts are REFUSED on this kernel";
    const char *verdict_es = mounted ? "los montajes unionfs FUNCIONAN en este kernel"
                                     : "los montajes unionfs son RECHAZADOS en este kernel";
    emit("done verdict=\"%s\" details=%s", verdict_en, RESULT);

    char text[512];
    snprintf(text, sizeof(text),
             "unionfs probe: %s. Details in %s\n"
             "Sonda unionfs: %s. Detalles en %s",
             verdict_en, RESULT, verdict_es, RESULT);
    popup(text);

    if (g_out >= 0)
        close(g_out);
    return 0;
}
