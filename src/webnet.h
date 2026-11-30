/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Which IPv4 peers may make write requests to the panel. This boundary is pure so a host
 * test can check the exact network ranges; the panel has no password. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

/* a: IPv4 address in host byte order. Private LANs, loopback and link-local may write;
 * every public address is refused. */
static inline int web_net_ok(uint32_t a) {
    return (a >> 24) == 10 ||    /* 10.0.0.0/8 */
           (a >> 24) == 127 ||   /* loopback */
           (a >> 20) == 0xac1 || /* 172.16.0.0/12 */
           (a >> 16) == 0xc0a8 || /* 192.168.0.0/16 */
           (a >> 16) == 0xa9fe || /* 169.254.0.0/16 link-local */
           (a >> 22) == 0x191;    /* 100.64.0.0/10 carrier-grade NAT */
}

/* REG-6: the user the panel app announces in a request ("X-Lodestar-User: 1a2b3c4d"). req is
 * the request from its first line; only the header block is read. 0 when the header is
 * absent, repeated, not exactly 8 hex digits, or names a pseudo user (<= 0xFF) or a
 * negative id. The caller accepts it from a loopback peer only. */
static inline uint32_t web_user_header(const char *req) {
    static const char name[] = "X-Lodestar-User:";
    uint32_t found = 0;
    int seen = 0;
    const char *h = req;
    while ((h = strchr(h, '\n'))) {
        h++;
        if (*h == '\r' || *h == '\n')
            break;
        if (strncasecmp(h, name, sizeof(name) - 1))
            continue;
        if (seen++)
            return 0;
        const char *v = h + sizeof(name) - 1;
        while (*v == ' ' || *v == '\t')
            v++;
        uint32_t id = 0;
        int n = 0;
        for (; n < 8; n++) {
            char c = v[n];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                    : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0)
                break;
            id = id << 4 | (uint32_t)d;
        }
        if (n == 8 && v[8] == '\r' && id > 0xFF && id <= 0x7FFFFFFFu)
            found = id;
    }
    return found;
}
