/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Origin records of moved pkgs and the list of restored pkgs. */
#include "origin.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* Appends one line and forces it to disk: a record lost in a power cut would leave a pkg
 * that cannot be moved back to its name. */
static int append_line(const char *path, const char *line) {
    int fd = open(path, O_RDWR | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0666);
    if (fd < 0)
        return -1;
    struct stat st;
    int rc = fstat(fd, &st);
    if (!rc && (!S_ISREG(st.st_mode) || st.st_nlink != 1)) {
        errno = EINVAL;
        rc = -1;
    }
    if (!rc && st.st_size) {
        /* Keep complete records and truncate only an unterminated suffix, so a
         * later append cannot complete a previous interrupted write. */
        off_t end = st.st_size;
        char buf[512];
        while (end > 0) {
            size_t span = end < (off_t)sizeof(buf) ? (size_t)end : sizeof(buf);
            off_t start = end - (off_t)span;
            ssize_t n = pread(fd, buf, span, start);
            if (n < 0 && errno == EINTR)
                continue;
            if (n != (ssize_t)span) {
                rc = -1;
                break;
            }
            while (n > 0 && buf[n - 1] != '\n')
                n--;
            end = start + n;
            if (n)
                break;
        }
        if (!rc && end != st.st_size)
            rc = ftruncate(fd, end);
    }
    size_t len = strlen(line), done = 0;
    while (!rc && done < len) {
        ssize_t n = write(fd, line + done, len - done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            rc = -1;
            break;
        }
        if (!n) {
            rc = -1;
            break;
        }
        done += (size_t)n;
    }
    if (!rc && fsync(fd))
        rc = -1;
    if (close(fd))
        rc = -1;
    return rc;
}

int origin_add(const char *game_dir, const char *rel, const char *orig) {
    char path[1024], line[2048];
    if (strchr(rel, '\t') || strchr(rel, '\n') || strchr(orig, '\t') || strchr(orig, '\n'))
        return -1;
    int pn = snprintf(path, sizeof(path), "%s/" ORIGIN_FILE, game_dir);
    int ln = snprintf(line, sizeof(line), "%s\t%s\n", rel, orig);
    if (pn < 0 || pn >= (int)sizeof(path) || ln < 0 || ln >= (int)sizeof(line))
        return -1;
    return append_line(path, line);
}

int origin_find(const char *game_dir, const char *rel, char *orig, size_t n) {
    char path[1024], line[2048];
    int pn = snprintf(path, sizeof(path), "%s/" ORIGIN_FILE, game_dir);
    if (pn < 0 || pn >= (int)sizeof(path))
        return -1;
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t rl = strlen(rel);
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        if (!len || line[len - 1] != '\n')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, rel, rl) && line[rl] == '\t' && line[rl + 1]) {
            snprintf(orig, n, "%s", line + rl + 1);
            found = 1;
        }
    }
    fclose(f);
    return found ? 0 : -1;
}

int restored_add(const char *list, const char *rel, uint64_t size) {
    char line[1200];
    if (strchr(rel, '\t') || strchr(rel, '\n'))
        return -1;
    int ln = snprintf(line, sizeof(line), "%s\t%llu\n", rel, (unsigned long long)size);
    if (ln < 0 || ln >= (int)sizeof(line))
        return -1;
    return append_line(list, line);
}

int restored_has(const char *list, const char *rel, uint64_t size) {
    char line[1200], want[1200];
    FILE *f = fopen(list, "r");
    if (!f)
        return 0;
    int wn = snprintf(want, sizeof(want), "%s\t%llu", rel, (unsigned long long)size);
    if (wn < 0 || wn >= (int)sizeof(want)) {
        fclose(f);
        return 0;
    }
    int found = 0;
    while (!found && fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        if (!len || line[len - 1] != '\n')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        found = !strcmp(line, want);
    }
    fclose(f);
    return found;
}

int restored_count(const char *list) {
    char line[1200];
    FILE *f = fopen(list, "r");
    if (!f)
        return 0;
    int n = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        if (!len || line[len - 1] != '\n')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        if (line[0])
            n++;
    }
    fclose(f);
    return n;
}

int origin_free_path(const char *root, const char *orig, char *out, size_t n) {
    struct stat st;
    int rn = snprintf(out, n, "%s/%s", root, orig);
    if (rn < 0 || (size_t)rn >= n)
        return -1;
    if (stat(out, &st))
        return 0;
    const char *name = strrchr(orig, '/');
    name = name ? name + 1 : orig;
    const char *dot = strrchr(name, '.');
    size_t base = dot && dot != name ? (size_t)(dot - orig) : strlen(orig);
    for (int i = 1; i < 100; i++) {
        rn = snprintf(out, n, "%s/%.*s (%d)%s", root, (int)base, orig, i, orig + base);
        if (rn < 0 || (size_t)rn >= n)
            return -1;
        if (stat(out, &st))
            return 0;
    }
    return -1;
}

int origin_archive_patch(const char *game_dir, long seconds) {
    int game = open(game_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (game < 0)
        return -1;
    int dir = -1, fd = -1, rc = -1;
    char name[64], rel[80], was[1024];
    if (mkdirat(game, "replaced", 0777) && errno != EEXIST)
        goto done;
    dir = openat(game, "replaced", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dir < 0)
        goto done;
    for (int i = 0; i < 1000; i++) {
        if (i)
            snprintf(name, sizeof(name), "patch-%ld-%d.pkg", seconds, i);
        else
            snprintf(name, sizeof(name), "patch-%ld.pkg", seconds);
        fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0666);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    if (fd < 0)
        goto done;
    snprintf(rel, sizeof(rel), "replaced/%s", name);
    if (!close(fd) &&
        (origin_find(game_dir, "patch.pkg", was, sizeof(was)) || !origin_add(game_dir, rel, was)) &&
        !renameat(game, "patch.pkg", dir, name)) {
        rc = 0;
    } else {
        int err = errno;
        if (!unlinkat(dir, name, 0))
            printf("[clean] %s/%s (unused update archive reservation, 0 bytes)\n", game_dir, rel);
        errno = err;
    }
done:
    if (dir >= 0)
        close(dir);
    close(game);
    return rc;
}
