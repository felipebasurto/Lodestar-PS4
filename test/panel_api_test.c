/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PANEL-5: the controller client speaks the same HTTP/JSON contract as the browser. */
#include "../panel-app/api.h"
#include "web.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

_Static_assert((int)API_PORT == WEB_PORT, "the native app uses the daemon's port");

typedef struct {
    int fd;
    const char *reply;
} server;

static void *serve(void *arg) {
    server *s = arg;
    char req[512] = {0};
    size_t used = 0;
    while (!strstr(req, "\r\n\r\n") || !strstr(req, "dlc_mode=external")) {
        assert(used + 1 < sizeof(req));
        ssize_t n = read(s->fd, req + used, sizeof(req) - used - 1);
        assert(n > 0);
        used += (size_t)n;
    }
    assert(!strncmp(req, "POST /api/config HTTP/1.1\r\n", 27));
    assert(strstr(req, "\r\nX-Lodestar: 1\r\n"));
    assert(strstr(req, "\r\nContent-Length: 17\r\n\r\ndlc_mode=external"));
    size_t n = strlen(s->reply);
    for (size_t i = 0; i < n; ++i)
        assert(write(s->fd, s->reply + i, 1) == 1);
    close(s->fd);
    return NULL;
}

static response exchange(const char *wire, size_t limit) {
    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd));
    server s = {fd[1], wire};
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, serve, &s));
    response r = api_exchange(fd[0], "/api/config", "dlc_mode=external", limit, 2000);
    assert(!pthread_join(thread, NULL));
    close(fd[0]);
    return r;
}

static response json(const char *text) {
    return (response){.status = 200, .size = strlen(text), .body = (char *)text};
}

typedef struct {
    int fd;
    int stop;
    response res;
} abort_args;

static void *run_abortable_exchange(void *arg) {
    abort_args *a = arg;
    a->res = api_exchange_ex(a->fd, "/api/games", NULL, 4096, 10000, &a->stop);
    return NULL;
}

/* REG-6: the app tells the payload who is signed in, and says nothing for a pseudo user. */
static void check_user_header(int32_t user, const char *want) {
    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd));
    api_set_user(user);
    static const char reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    assert(write(fd[1], reply, sizeof(reply) - 1) == (ssize_t)sizeof(reply) - 1);
    response r = api_exchange(fd[0], "/api/status", NULL, 32, 2000);
    assert(r.status == 200);
    free(r.body);
    char req[512] = {0};
    assert(read(fd[1], req, sizeof(req) - 1) > 0);
    if (want)
        assert(strstr(req, want));
    else
        assert(!strstr(req, "X-Lodestar-User"));
    close(fd[0]);
    close(fd[1]);
}

int main(void) {
    check_user_header(0x1a2b3c4d, "\r\nX-Lodestar-User: 1a2b3c4d\r\n");
    check_user_header(0xFF, NULL);
    check_user_header(-1, NULL);
    response r = exchange("HTTP/1.1 200 OK\r\nContent-Length: 33\r\nConnection: close\r\n\r\n"
                          "{\"ok\":true,\"message\":\"All saved\"}", 512);
    char message[32];
    assert(r.status == 200 && !api_result(&r, message, sizeof(message)));
    assert(!strcmp(message, "All saved"));
    free(r.body);
    r = exchange("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort", 512);
    assert(!r.body && !r.status);
    r = exchange("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n", 32);
    assert(!r.body && !r.status);
    r = exchange("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nContent-Length: 1\r\n\r\n", 32);
    assert(!r.body && !r.status);
    r = json("{\"ok\":false,\"error\":\"Drive unavailable\"}");
    r.status = 400;
    assert(api_result(&r, message, sizeof(message)) && !strcmp(message, "Drive unavailable"));

    library *games = calloc(1, sizeof(*games));
    assert(games);
    r = json("{\"lang\":\"es\",\"setup\":true,\"version\":\"Lodestar 3.0.0\",\"drives\":["
             "{\"label\":\"usb0\",\"free\":100000000000}],\"games\":["
             "{\"title_id\":\"CUSA00023\",\"name\":\"Título \\\"A\\\"\",\"state\":\"restart\",\"in_place\":true},"
             "{\"title_id\":\"a/invalid\",\"state\":\"ready\"},"
             "{\"title_id\":\"CUSA12345\",\"state\":\"offline\",\"source\":\"/mnt/usb1/ps4\"}]}");
    assert(!api_library(&r, games));
    assert(games->spanish && games->setup && games->count == 2);
    assert(games->drive_count == 1 && games->drives[0].free_bytes == 100000000000LL);
    assert(!strcmp(games->games[0].name, "Título \"A\"") && games->games[0].state == RESTART);
    assert(games->games[0].in_place && games->games[1].state == OFFLINE);
    assert(!strcmp(games->games[1].id, "CUSA12345"));
    memset(games, 0, sizeof(*games));
    r = json("{\"games\":[]}");
    assert(!api_library(&r, games) && !games->count);
    r = json("{\"games\":{}}");
    assert(api_library(&r, games));
    free(games);

    /* Reusing a library struct without zeroing it must not accumulate stale games/drives. */
    library *reuse = calloc(1, sizeof(*reuse));
    assert(reuse);
    r = json("{\"drives\":[{\"label\":\"usb0\",\"free\":5}],\"games\":["
             "{\"title_id\":\"CUSA00023\",\"state\":\"ready\"},{\"title_id\":\"CUSA00024\",\"state\":\"ready\"}]}");
    assert(!api_library(&r, reuse) && reuse->count == 2 && reuse->drive_count == 1);
    r = json("{\"games\":[{\"title_id\":\"CUSA00025\",\"state\":\"offline\"}]}");
    assert(!api_library(&r, reuse));
    assert(reuse->count == 1 && !strcmp(reuse->games[0].id, "CUSA00025") && reuse->drive_count == 0);
    free(reuse);

    settings c;
    r = json("{\"dlc_mode\":\"external\",\"lang\":\"es\",\"batch_size\":12,\"internal\":true,\"restored_count\":2}");
    assert(!api_settings(&r, &c) && c.internal && !c.dlc_mode && c.language == 2 && c.batch_size == 12 &&
           c.restored_count == 2);
    r = json("{\"activity\":{\"phase\":\"scanning\"}}");
    assert(api_scan_active(&r) == 1);

    /* PANEL-13 / PANEL-14: full status/library parsing of activity, coexist and db_corrupt. */
    {
        activity_info act = {0};
        coexist_info cx = {0};
        int corrupt = 0;
        char reason[64] = "";
        r = json("{\"db_corrupt\":true,\"db_corrupt_reason\":\"app.db-corrupt\","
                 "\"coexist\":{\"ps4mount_installed\":true,\"ps4mount_autorun\":false,"
                 "\"coexist_ack\":false,\"can_ack\":true,\"auto_register_blocked\":true,\"detected\":\"PS4Mount\"},"
                 "\"activity\":{\"busy\":true,\"phase\":\"registering\",\"drive\":\"usb0\","
                 "\"title\":\"Bloodborne\",\"done\":6,\"total\":21,\"group\":2,\"groups\":5}}");
        assert(!api_status(&r, &act, &cx, &corrupt, reason, sizeof(reason)));
        assert(corrupt == 1 && !strcmp(reason, "app.db-corrupt"));
        assert(act.busy && !strcmp(act.phase, "registering") && !strcmp(act.drive, "usb0"));
        assert(!strcmp(act.title, "Bloodborne") && act.done == 6 && act.total == 21 && act.group == 2 && act.groups == 5);
        assert(cx.auto_register_blocked && cx.can_ack && !cx.ps4mount_autorun && !strcmp(cx.detected, "PS4Mount"));

        library *lib2 = calloc(1, sizeof(*lib2));
        assert(lib2);
        r = json("{\"lang\":\"es\",\"db_corrupt\":false,"
                 "\"coexist\":{\"ps4mount_installed\":true,\"ps4mount_autorun\":false,\"auto_register_blocked\":true},"
                 "\"activity\":{\"busy\":true,\"phase\":\"scanning\",\"drive\":\"usb0\"},\"games\":[]}");
        assert(!api_library(&r, lib2));
        assert(lib2->activity.busy && !strcmp(lib2->activity.phase, "scanning"));
        assert(lib2->coexist.auto_register_blocked && lib2->coexist.can_ack && !strcmp(lib2->coexist.detected, "PS4Mount"));
        free(lib2);

        int64_t nts = 0;
        char ntxt[128] = "";
        r = json("{\"notices\":[{\"ts\":1795981234,\"kind\":\"ready\",\"text\":\"USB conectado: 20 juego(s) listo(s)\"}]}");
        assert(!api_latest_notice(&r, &nts, ntxt, sizeof(ntxt)));
        assert(nts == 1795981234 && !strcmp(ntxt, "USB conectado: 20 juego(s) listo(s)"));
    }

    downloads list = {0};
    r = json("{\"configured\":true,\"jobs\":[{\"name\":\"Game.zip\",\"state\":\"running\"}],"
             "\"job\":{\"busy\":true,\"name\":\"Game.zip\",\"done\":2000,\"total\":3000}}");
    assert(!api_downloads(&r, &list) && list.configured && list.count == 1 && list.active);
    assert(list.done == 2000 && list.total == 3000 && !strcmp(list.jobs[0].name, "Game.zip"));
    destinations targets;
    r = json("{\"dests\":[{\"id\":\"usb0&x=1\",\"label\":\"Bad\"},{\"id\":\"usb0\",\"label\":\"USB 0\"},"
             "{\"id\":\"internal\",\"label\":\"Console\"}]}");
    assert(!api_destinations(&r, &targets) && targets.count == 2);
    assert(!strcmp(targets.items[0].id, "usb0") && !strcmp(targets.items[1].label, "Console"));

    /* PANEL-15: /api/log parsing for the native PS4 log viewer. */
    {
        char logbuf[256] = "";
        r = json("{\"log\":\"line1\\nline2\\n[notify] ready\",\"bytes\":28,\"truncated\":false}");
        assert(!api_log(&r, logbuf, sizeof(logbuf)));
        assert(!strcmp(logbuf, "line1\nline2\n[notify] ready"));
        r = json("{\"other\":\"missing\"}");
        assert(api_log(&r, logbuf, sizeof(logbuf)) != 0);
    }

    /* PANEL-10: cooperative stop aborts an in-flight blocked HTTP read promptly. */
    {
        int fd[2];
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd));
        abort_args a = {.fd = fd[0], .stop = 0};
        pthread_t client;
        assert(!pthread_create(&client, NULL, run_abortable_exchange, &a));
        char req[256] = {0};
        size_t used = 0;
        while (!strstr(req, "\r\n\r\n")) {
            ssize_t n = read(fd[1], req + used, sizeof(req) - used - 1);
            assert(n > 0);
            used += (size_t)n;
        }
        /* Server received request and is now silent. Signal cooperative abort. */
        __atomic_store_n(&a.stop, 1, __ATOMIC_RELEASE);
        assert(!pthread_join(client, NULL));
        assert(!a.res.body && !a.res.status);
        close(fd[0]);
        close(fd[1]);
    }
    puts("PANEL-5 native HTTP client and API responses hold");
    return 0;
}
