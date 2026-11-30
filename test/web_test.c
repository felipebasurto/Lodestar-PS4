/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Peer authorization edges of the web panel server (src/web.c) that the main socketpair
 * harness cannot reach: an IPv6 peer is not the local IPv4 network and must not write. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "stubs.h"
#include "web.h"
#include "webnet.h"

extern uint32_t stub_announced_user;

static int g_failed, g_checks;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                   \
        }                                                                                                              \
    } while (0)

static int status_is(const char *resp, const char *code) {
    char want[40];
    snprintf(want, sizeof(want), "HTTP/1.1 %s", code);
    return !strncmp(resp, want, strlen(want));
}

/* REG-6: only a well-formed real user id in the header block is an announcement. */
static void test_user_header(void) {
    static const struct {
        const char *header;
        uint32_t want;
    } t[] = {
        {"X-Lodestar-User: 1a2b3c4d\r\n", 0x1a2b3c4d},
        {"x-lodestar-user:1A2B3C4D\r\n", 0x1a2b3c4d},
        {"", 0},
        {"X-Lodestar-User: 00000000\r\n", 0},
        {"X-Lodestar-User: 000000ff\r\n", 0},
        {"X-Lodestar-User: ffffffff\r\n", 0},
        {"X-Lodestar-User: 80000000\r\n", 0},
        {"X-Lodestar-User: 1a2b3c4\r\n", 0},
        {"X-Lodestar-User: 1a2b3c4d5\r\n", 0},
        {"X-Lodestar-User: 1a2b3c4d \r\n", 0},
        {"X-Lodestar-User: -a2b3c4d\r\n", 0},
        {"X-Lodestar-User: 1a2b3c4d\r\nX-Lodestar-User: 1a2b3c4d\r\n", 0},
    };
    printf("announced user header\n");
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        char req[256];
        snprintf(req, sizeof(req), "GET /api/status HTTP/1.1\r\n%s\r\n", t[i].header);
        CHECK(web_user_header(req) == t[i].want);
    }
    CHECK(!web_user_header("POST /x HTTP/1.1\r\n\r\nX-Lodestar-User: 1a2b3c4d\r\n")); /* body, not a header */
}

/* Send req over an IPv6 loopback TCP connection and run the server end synchronously. */
static int ask_v6(const char *req, char *resp, size_t cap) {
    int ls = socket(AF_INET6, SOCK_STREAM, 0);
    if (ls < 0)
        return -1;
    struct sockaddr_in6 a = {0};
    a.sin6_family = AF_INET6;
    a.sin6_addr = in6addr_loopback;
    if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 1)) {
        close(ls);
        return -1;
    }
    socklen_t al = sizeof(a);
    if (getsockname(ls, (struct sockaddr *)&a, &al)) {
        close(ls);
        return -1;
    }
    int c = socket(AF_INET6, SOCK_STREAM, 0);
    if (c < 0 || connect(c, (struct sockaddr *)&a, sizeof(a))) {
        if (c >= 0)
            close(c);
        close(ls);
        return -1;
    }
    int s = accept(ls, NULL, NULL);
    close(ls);
    if (s < 0 || write(c, req, strlen(req)) != (ssize_t)strlen(req)) {
        if (s >= 0)
            close(s);
        close(c);
        return -1;
    }
    shutdown(c, SHUT_WR);
    g_stub_calls = 0;
    g_stub_call[0] = 0;
    web_handle(s); /* owns s */
    size_t n = 0;
    ssize_t r;
    while (n + 1 < cap && (r = read(c, resp + n, cap - 1 - n)) > 0)
        n += (size_t)r;
    resp[n] = 0;
    close(c);
    return 0;
}

/* The control case: the host harness's local Unix socket remains allowed. */
static int ask_unix(const char *req, char *resp, size_t cap) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv))
        return -1;
    if (write(sv[0], req, strlen(req)) != (ssize_t)strlen(req)) {
        close(sv[0]);
        close(sv[1]);
        return -1;
    }
    shutdown(sv[0], SHUT_WR);
    g_stub_calls = 0;
    g_stub_call[0] = 0;
    web_handle(sv[1]);
    size_t n = 0;
    ssize_t r;
    while (n + 1 < cap && (r = read(sv[0], resp + n, cap - 1 - n)) > 0)
        n += (size_t)r;
    resp[n] = 0;
    close(sv[0]);
    return 0;
}

int main(void) {
    static const char req[] = "POST /api/config HTTP/1.1\r\nHost: panel\r\nX-Lodestar: 1\r\nContent-Length: 3\r\n\r\nx=1";
    char resp[8192];

    printf("unix socket control: the panel header may write\n");
    CHECK(!ask_unix(req, resp, sizeof(resp)));
    CHECK(status_is(resp, "200 OK") && g_stub_calls == 1 && !strcmp(g_stub_call, "config"));

    test_user_header();

    static const char announce[] = "GET /api/agent HTTP/1.1\r\nX-Lodestar-User: 1a2b3c4d\r\n\r\n";
    printf("a peer that is not this console cannot announce a user\n");
    CHECK(!ask_v6(announce, resp, sizeof(resp)));
    CHECK(!stub_announced_user);

    printf("a local peer announces the user\n");
    CHECK(!ask_unix(announce, resp, sizeof(resp)));
    CHECK(stub_announced_user == 0x1a2b3c4d);

    printf("IPv6 peer: not the panel's IPv4 local network, so no write\n");
    CHECK(!ask_v6(req, resp, sizeof(resp)));
    CHECK(status_is(resp, "403 Forbidden"));
    CHECK(!g_stub_calls);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
