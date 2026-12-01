/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Durable retry state for installer-refused copies (STORE-7). This header is only the
 * state machine and the state-file format; callers own the filesystem IO. */
#pragma once

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "stage.h"

#define INSTALL_RETRY_MAX 256
#define INSTALL_RETRY_NAME_SIZE 256

typedef struct {
    char name[INSTALL_RETRY_NAME_SIZE]; /* file name inside INSTALL_DIR, never a path */
    long first;                         /* first refusal, seconds since the epoch */
    long last;                          /* latest refusal */
    int rejections;                     /* installer refusals recorded so far */
} install_retry_t;

typedef struct {
    install_retry_t item[INSTALL_RETRY_MAX];
    int n;
} install_retries_t;

static inline void install_retries_init(install_retries_t *r) { r->n = 0; }

static inline int install_retry_name_ok(const char *name, size_t len) {
    if (!len || len >= INSTALL_RETRY_NAME_SIZE)
        return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\')
            return 0;
    }
    return 1;
}

static inline int install_retry_find_index(const install_retries_t *r, const char *name) {
    for (int i = 0; i < r->n; i++)
        if (!strcmp(r->item[i].name, name))
            return i;
    return -1;
}

static inline const install_retry_t *install_retry_find(const install_retries_t *r, const char *name) {
    int i = install_retry_find_index(r, name);
    return i < 0 ? NULL : &r->item[i];
}

/* Adds or refreshes a refusal. Returns the refusal count, or 0 when the name is invalid or
 * the bounded state table is full. */
static inline int install_retry_mark(install_retries_t *r, const char *name, time_t now) {
    size_t len = strlen(name);
    if (!install_retry_name_ok(name, len) || now <= 0)
        return 0;
    int i = install_retry_find_index(r, name);
    if (i >= 0) {
        install_retry_t *e = &r->item[i];
        if (e->rejections < 1000000)
            e->rejections++;
        e->last = (long)now;
        return e->rejections;
    }
    if (r->n >= INSTALL_RETRY_MAX)
        return 0;
    install_retry_t *e = &r->item[r->n++];
    snprintf(e->name, sizeof(e->name), "%s", name);
    e->first = e->last = (long)now;
    e->rejections = 1;
    return 1;
}

static inline int install_retry_remove(install_retries_t *r, const char *name) {
    int i = install_retry_find_index(r, name);
    if (i < 0)
        return 0;
    r->item[i] = r->item[--r->n];
    return 1;
}

/* 1 when the entry is inside its retention window and its next retry time has arrived. */
static inline int install_retry_due(const install_retry_t *e, time_t now) {
    if (now < e->last || now - e->first >= INSTALL_REJECTED_EXPIRE_SECONDS)
        return 0;
    return now - e->last >= stage_retry_interval(e->rejections);
}

static inline int install_retry_number(const char *s, size_t len, long *out) {
    if (!len || len > 18)
        return 0;
    long v = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return 1;
}

/* Reads the tab-separated state file: name, first refusal, last refusal, count. Malformed
 * lines are ignored: they are not evidence that any copy may be deleted or retried. */
static inline void install_retries_parse(install_retries_t *r, const char *data, size_t len) {
    install_retries_init(r);
    size_t pos = 0;
    while (pos < len && r->n < INSTALL_RETRY_MAX) {
        size_t end = pos;
        while (end < len && data[end] != '\n')
            end++;
        size_t tabs[3], ntabs = 0;
        for (size_t i = pos; i < end; i++)
            if (data[i] == '\t') {
                if (ntabs < 3)
                    tabs[ntabs] = i;
                ntabs++;
            }
        if (ntabs == 3) {
            size_t nl = tabs[0] - pos, fl = tabs[1] - tabs[0] - 1, ll = tabs[2] - tabs[1] - 1,
                   cl = end - tabs[2] - 1;
            long first = 0, last = 0, count = 0;
            char name[INSTALL_RETRY_NAME_SIZE];
            if (nl < sizeof(name) && install_retry_number(data + tabs[0] + 1, fl, &first) &&
                install_retry_number(data + tabs[1] + 1, ll, &last) &&
                install_retry_number(data + tabs[2] + 1, cl, &count) && first > 0 && last >= first && count > 0 &&
                count <= 1000000) {
                memcpy(name, data + pos, nl);
                name[nl] = 0;
                if (install_retry_name_ok(name, nl) && install_retry_find_index(r, name) < 0) {
                    install_retry_t *e = &r->item[r->n++];
                    memcpy(e->name, name, nl + 1);
                    e->first = first;
                    e->last = last;
                    e->rejections = (int)count;
                }
            }
        }
        pos = end + 1;
    }
}

static inline size_t install_retry_format_cap(void) {
    return INSTALL_RETRY_MAX * (INSTALL_RETRY_NAME_SIZE + 80) + 1;
}

/* Returns the bytes written, or -1 when out cannot hold the whole state. */
static inline int install_retries_format(const install_retries_t *r, char *out, size_t cap) {
    size_t used = 0;
    for (int i = 0; i < r->n; i++) {
        const install_retry_t *e = &r->item[i];
        if (used >= cap)
            return -1;
        int n = snprintf(out + used, cap - used, "%s\t%ld\t%ld\t%d\n", e->name, e->first, e->last, e->rejections);
        if (n < 0 || (size_t)n >= cap - used)
            return -1;
        used += (size_t)n;
    }
    return (int)used;
}
