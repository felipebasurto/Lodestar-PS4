/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Downloads from links (src/links.c) against a local web server: a RAR in volumes (in any
 * order, through redirects, both namings), a ZIP, a pkg (also from a server without
 * ranges, and named by the server), cuts, a server that limits connections, an address
 * that expires, a stop and a resume, little space, a cancel, and what must fail (a pkg
 * whose entry key cannot be unwrapped, a web page, a password, no pkg inside, a missing file, missing parts).
 * The archives are in test/data/links (made by test/data/links/make.sh).
 * Run with: bash test/run.sh
 *   links_test --make-pkgs <dir>   writes the pkgs the archives hold */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "https.h"
#include "json.h"
#include "links.h"
#include "pinauth.h"
#include "pkgmake.h"
#include "rar5dec.h"

static int g_failed, g_checks;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                   \
        }                                                                                                              \
    } while (0)

#define DATA "test/data/links"
#define GAME_CID "UP0000-CUSA12345_00-TESTGAME00000000"

/* --- the pkgs inside the archives --- */

/* A pkg as make_pkg writes it, with pseudo-random bytes at at (len of them) so the archives
 * hold more than zeros. */
static void write_pkg(const char *path, const char *cat, int entry_key, size_t size, size_t at, size_t len) {
    make_pkg(path, GAME_CID, cat, 0x09008000, entry_key, size, size);
    FILE *f = fopen(path, "r+b");
    uint32_t x = 2463534242u ^ (uint32_t)size;
    fseek(f, (long)at, SEEK_SET);
    for (size_t i = 0; i < len; i++) {
        x ^= x << 13, x ^= x >> 17, x ^= x << 5;
        fputc((int)(x & 0xff), f);
    }
    fclose(f);
}

static void make_pkgs(const char *dir) {
    char p[512];
    snprintf(p, sizeof(p), "%s/game.pkg", dir);
    write_pkg(p, "gd", 1, 5u << 20, 0x100000, 0x10000); /* past 4 MB: checked midway */
    snprintf(p, sizeof(p), "%s/update.pkg", dir);
    write_pkg(p, "gp", 1, 300000, 0x10000, 0x8000); /* under 4 MB: checked at its end */
    snprintf(p, sizeof(p), "%s/readme.txt", dir);
    FILE *f = fopen(p, "w");
    fputs("not a pkg: left out\n", f);
    fclose(f);
}

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(l > 0 ? (size_t)l : 1);
    *n = fread(d, 1, (size_t)l, f);
    fclose(f);
    return d;
}

/* --- the web server --- */

#define MAXF 64
typedef struct {
    char name[160];
    uint8_t *data;
    size_t size;
    int no_ranges, html;
    char disp[160];
} sfile_t;

static sfile_t g_sf[MAXF];
static int g_nsf, g_port, g_listen;
static pthread_mutex_t g_smu = PTHREAD_MUTEX_INITIALIZER;
/* faults, each used once */
static int g_cut_once;    /* the next ranged answer: half of it, then the connection closes */
static int g_throttle;    /* the next ranged requests get 429 */
static int g_expire_after; /* after this many ranged requests, signed addresses so far stop working */
static int g_slow_us;     /* a pause every 16 KB sent */
static int g_sig = 1, g_sig_valid; /* /e/ hands out ?sig=g_sig; one under g_sig_valid gets 403 */
static int g_cuts, g_429s, g_resolves, g_ranged, g_403s;

static void add_file(const char *name, const uint8_t *data, size_t size) {
    sfile_t *f = &g_sf[g_nsf++];
    memset(f, 0, sizeof(*f));
    snprintf(f->name, sizeof(f->name), "%s", name);
    f->data = malloc(size ? size : 1);
    memcpy(f->data, data, size);
    f->size = size;
}

static void add_path(const char *name, const char *path) {
    size_t n;
    uint8_t *d = slurp(path, &n);
    if (!d) {
        printf("  missing %s\n", path);
        exit(1);
    }
    add_file(name, d, n);
    free(d);
}

static sfile_t *find_file(const char *name) {
    for (int i = 0; i < g_nsf; i++)
        if (!strcmp(g_sf[i].name, name))
            return &g_sf[i];
    return NULL;
}

/* A small RAR5 header builder for the decoder's format-edge tests. */
static size_t test_vint(uint8_t *out, uint64_t v) {
    size_t n = 0;
    do {
        out[n] = (uint8_t)(v & 0x7f);
        v >>= 7;
        if (v)
            out[n] |= 0x80;
        n++;
    } while (v);
    return n;
}

static size_t test_vlen(uint64_t v) {
    size_t n = 1;
    while ((v >>= 7))
        n++;
    return n;
}

static uint32_t test_crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xffffffffu;
}

static size_t test_rar_head(uint8_t *out, uint64_t type, uint64_t flags, uint64_t data, const uint8_t *extra, size_t xn,
                            const uint8_t *body, size_t bn) {
    uint64_t size = test_vlen(type) + test_vlen(flags) + bn + xn;
    if (flags & 1)
        size += test_vlen(xn);
    if (flags & 2)
        size += test_vlen(data);
    size_t o = 4;
    o += test_vint(out + o, size);
    o += test_vint(out + o, type);
    o += test_vint(out + o, flags);
    if (flags & 1)
        o += test_vint(out + o, xn);
    if (flags & 2)
        o += test_vint(out + o, data);
    if (bn)
        memcpy(out + o, body, bn);
    o += bn;
    if (xn)
        memcpy(out + o, extra, xn);
    o += xn;
    uint32_t c = test_crc32(out + 4, o - 4);
    out[0] = (uint8_t)c;
    out[1] = (uint8_t)(c >> 8);
    out[2] = (uint8_t)(c >> 16);
    out[3] = (uint8_t)(c >> 24);
    return o;
}

static int send_all(int fd, const void *p, size_t n, int slow) {
    for (size_t o = 0; o < n;) {
        size_t l = n - o < 16384 ? n - o : 16384;
        if (slow && g_slow_us)
            usleep((useconds_t)g_slow_us);
        ssize_t w = send(fd, (const char *)p + o, l, MSG_NOSIGNAL);
        if (w <= 0)
            return -1;
        o += (size_t)w;
    }
    return 0;
}

static void head(int fd, int status, const char *extra, size_t len) {
    char h[1024];
    int n = snprintf(h, sizeof(h), "HTTP/1.1 %d X\r\nContent-Length: %zu\r\n%s\r\n", status, len, extra ? extra : "");
    send_all(fd, h, (size_t)n, 0);
}

/* One request; 0 to keep the connection. */
static int serve(int fd, const char *req) {
    char path[512] = "", extra[512] = "";
    sscanf(req, "GET %511s", path);
    const char *rg = strstr(req, "Range: bytes=");
    unsigned long long a = 0, b = 0;
    int ranged = rg && sscanf(rg + 13, "%llu-%llu", &a, &b) == 2;
    if (!strncmp(path, "/r/", 3)) {
        snprintf(extra, sizeof(extra), "Location: /f/%s\r\n", path + 3);
        head(fd, 302, extra, 0);
        return 0;
    }
    if (!strncmp(path, "/rr/", 4)) {
        snprintf(extra, sizeof(extra), "Location: http://127.0.0.1:%d/r/%s\r\n", g_port, path + 4);
        head(fd, 301, extra, 0);
        return 0;
    }
    if (!strncmp(path, "/e/", 3)) {
        pthread_mutex_lock(&g_smu);
        g_resolves++;
        snprintf(extra, sizeof(extra), "Location: /f/%s?sig=%d\r\n", path + 3, g_sig);
        pthread_mutex_unlock(&g_smu);
        head(fd, 302, extra, 0);
        return 0;
    }
    if (!strcmp(path, "/host")) {
        const char *h = strstr(req, "Host: ");
        char v[128] = "";
        if (h)
            snprintf(v, sizeof(v), "%.*s", (int)strcspn(h + 6, "\r\n"), h + 6);
        head(fd, 200, NULL, strlen(v));
        send_all(fd, v, strlen(v), 0);
        return -1;
    }
    if (!strcmp(path, "/dup-length")) {
        static const char answer[] = "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 4\r\nConnection: close\r\n\r\nabc";
        send_all(fd, answer, sizeof(answer) - 1, 0);
        return -1;
    }
    if (!strcmp(path, "/te-length")) {
        static const char answer[] = "HTTP/1.1 200 OK\r\nContent-Length: 9\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n1\r\na\r\n0\r\n\r\n";
        send_all(fd, answer, sizeof(answer) - 1, 0);
        return -1;
    }
    if (!strcmp(path, "/te-word")) {
        static const char answer[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: xchunked\r\nConnection: close\r\n\r\n1\r\na\r\n0\r\n\r\n";
        send_all(fd, answer, sizeof(answer) - 1, 0);
        return -1;
    }
    if (!strcmp(path, "/te-dup")) {
        static const char answer[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n1\r\na\r\n0\r\n\r\n";
        send_all(fd, answer, sizeof(answer) - 1, 0);
        return -1;
    }
    if (!strcmp(path, "/long-length")) {
        char digits[65], answer[256];
        memset(digits, '0', 63);
        digits[63] = '1';
        digits[64] = 0;
        int an = snprintf(answer, sizeof(answer), "HTTP/1.1 200 OK\r\nContent-Length: %s\r\nConnection: close\r\n\r\n", digits);
        send_all(fd, answer, (size_t)an, 0);
        return -1;
    }
    if (!strcmp(path, "/bad-length")) {
        static const char answer[] = "HTTP/1.1 200 OK\r\nContent-Length: 12x\r\nConnection: close\r\n\r\n012345678912";
        send_all(fd, answer, sizeof(answer) - 1, 0);
        return -1;
    }
    if (!strcmp(path, "/long-header")) {
        char h[4600];
        int n = snprintf(h, sizeof(h), "HTTP/1.1 200 OK\r\nX-Long: ");
        memset(h + n, 'a', sizeof(h) - n - 8);
        memcpy(h + sizeof(h) - 8, "\r\n\r\nabc", 7);
        send_all(fd, h, sizeof(h) - 1, 0);
        return -1;
    }
    if (!strcmp(path, "/connection-id")) {
        struct sockaddr_in peer;
        socklen_t len = sizeof(peer);
        if (getpeername(fd, (struct sockaddr *)&peer, &len))
            return -1;
        char id[16];
        int n = snprintf(id, sizeof(id), "%u", ntohs(peer.sin_port));
        head(fd, 200, NULL, (size_t)n);
        return send_all(fd, id, (size_t)n, 0);
    }
    if (!strcmp(path, "/chunk-bad-keep")) {
        static const char answer[] =
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: keep-alive\r\n\r\n"
            "3\r\nabc\n0\r\n\r\n";
        return send_all(fd, answer, sizeof(answer) - 1, 0);
    }
    if (!strcmp(path, "/chunk-good") || !strcmp(path, "/chunk-no-crlf") || !strcmp(path, "/chunk-cut") ||
        !strcmp(path, "/chunk-bad-size") || !strcmp(path, "/chunk-double-cr") ||
        !strcmp(path, "/chunk-cr-cut")) {
        static const char head_chunk[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n";
        send_all(fd, head_chunk, sizeof(head_chunk) - 1, 0);
        const char *body = !strcmp(path, "/chunk-good")   ? "4\r\nWiki\r\n5\r\npedia\r\n0\r\n\r\n"
                           : !strcmp(path, "/chunk-no-crlf") ? "3\r\nabc0\r\n\r\n"
                           : !strcmp(path, "/chunk-double-cr") ? "3\r\nabc\r\r\n0\r\n\r\n"
                           : !strcmp(path, "/chunk-cr-cut") ? "3\r\nabc\r"
                           : !strcmp(path, "/chunk-cut")     ? "3\r\nabc\r\n0\r\n"
                                                             : "z\r\nabc\r\n0\r\n\r\n";
        send_all(fd, body, strlen(body), 0);
        return -1;
    }
    if (strncmp(path, "/f/", 3)) {
        head(fd, 404, NULL, 0);
        return 0;
    }
    char name[256];
    snprintf(name, sizeof(name), "%.*s", (int)strcspn(path + 3, "?"), path + 3);
    const char *sig = strstr(path, "?sig=");
    pthread_mutex_lock(&g_smu);
    int probe = ranged && a == 0 && b == 15;
    if (ranged && !probe) {
        g_ranged++;
        if (g_expire_after && g_ranged >= g_expire_after) {
            g_expire_after = 0;
            g_sig_valid = ++g_sig; /* every address handed out so far stops working */
        }
    }
    int expired = sig && atoi(sig + 5) < g_sig_valid;
    int throttled = ranged && !probe && !expired && g_throttle > 0;
    if (throttled)
        g_throttle--, g_429s++;
    if (expired)
        g_403s++;
    pthread_mutex_unlock(&g_smu);
    if (expired) {
        head(fd, 403, NULL, 0);
        return 0;
    }
    if (throttled) {
        head(fd, 429, NULL, 0);
        return 0;
    }
    sfile_t *f = find_file(name);
    if (!f && !strcmp(name, "huge.rar")) {
        /* declares so large a file that the space arithmetic wraps unless it saturates */
        sfile_t *seed = find_file("stray.rar");
        unsigned long long huge = 1ull << 63;
        if (ranged && a == 0 && b == 15 && seed && seed->size >= 16) {
            snprintf(extra, sizeof(extra), "Content-Range: bytes 0-15/%llu\r\nETag: \"huge\"\r\n", huge);
            head(fd, 206, extra, 16);
            send_all(fd, seed->data, 16, 0);
        }
        return -1;
    }
    if (!f) {
        head(fd, 404, NULL, 0);
        return 0;
    }
    if (f->html) {
        static const char page[] = "<!doctype html><html><body>Click here to download</body></html>";
        head(fd, 200, "Content-Type: text/html; charset=utf-8\r\n", sizeof(page) - 1);
        send_all(fd, page, sizeof(page) - 1, 0);
        return 0;
    }
    char disp[256] = "";
    if (f->disp[0])
        snprintf(disp, sizeof(disp), "Content-Disposition: attachment; filename=\"%s\"\r\n", f->disp);
    /* g_slow_us slows only the console's own connections (kept alive between blocks):
       a helper's fetches stay fast, so it can take blocks while they are slow */
    int kept = strstr(req, "Connection: keep-alive") != NULL;
    if (!ranged || f->no_ranges) {
        snprintf(extra, sizeof(extra), "Content-Type: application/octet-stream\r\n%s", disp);
        head(fd, 200, extra, f->size);
        return send_all(fd, f->data, f->size, kept) ? -1 : 0;
    }
    if (a >= f->size) {
        snprintf(extra, sizeof(extra), "Content-Range: bytes */%zu\r\n", f->size);
        head(fd, 416, extra, 0);
        return 0;
    }
    if (b >= f->size)
        b = f->size - 1;
    size_t len = (size_t)(b - a + 1);
    snprintf(extra, sizeof(extra), "Content-Range: bytes %llu-%llu/%zu\r\nETag: \"v1\"\r\nContent-Type: application/octet-stream\r\n%s", a,
             b, f->size, disp);
    head(fd, 206, extra, len);
    pthread_mutex_lock(&g_smu);
    int cut = g_cut_once && !probe && len > 2;
    if (cut)
        g_cut_once = 0, g_cuts++;
    pthread_mutex_unlock(&g_smu);
    if (cut) {
        send_all(fd, f->data + a, len / 2, kept);
        return -1;
    }
    return send_all(fd, f->data + a, len, kept) ? -1 : 0;
}

static void *conn_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    char req[8192];
    size_t have = 0;
    for (;;) {
        char *end;
        while (!(end = strstr(req, "\r\n\r\n"))) {
            if (have + 1 >= sizeof(req))
                goto out;
            ssize_t r = recv(fd, req + have, sizeof(req) - 1 - have, 0);
            if (r <= 0)
                goto out;
            have += (size_t)r;
            req[have] = 0;
        }
        size_t used = (size_t)(end + 4 - req);
        char one[8192];
        memcpy(one, req, used);
        one[used] = 0;
        memmove(req, req + used, have - used + 1);
        have -= used;
        if (serve(fd, one))
            break;
    }
out:
    close(fd);
    return NULL;
}

static void *accept_thread(void *arg) {
    (void)arg;
    for (;;) {
        int fd = accept(g_listen, NULL, NULL);
        if (fd < 0)
            continue;
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_create(&t, &at, conn_thread, (void *)(intptr_t)fd);
        pthread_attr_destroy(&at);
    }
    return NULL;
}

static void start_server(void) {
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(g_listen, (struct sockaddr *)&sa, sizeof(sa));
    socklen_t sl = sizeof(sa);
    getsockname(g_listen, (struct sockaddr *)&sa, &sl);
    g_port = ntohs(sa.sin_port);
    listen(g_listen, 64);
    pthread_t t;
    pthread_create(&t, NULL, accept_thread, NULL);
}

/* --- PS4Mount's side --- */

static char g_scan[512], g_state[512], g_replaced_output[512];
static uint64_t g_free = UINT64_MAX / 4;
static int g_arrived, g_notes;
static char g_arrived_dir[1024], g_last_note[600], g_note_log[65536];
static pthread_mutex_t g_hmu = PTHREAD_MUTEX_INITIALIZER;

static int h_dest(const char *dest, char *dir, size_t n) {
    if (strcmp(dest, "usb0"))
        return -1;
    snprintf(dir, n, "%s", g_scan);
    mkdir(dir, 0777);
    return 0;
}

static uint64_t h_free(const char *dir) {
    (void)dir;
    return g_free;
}

static int h_check(const char *path, uint64_t size, char *problem, size_t n) {
    if (g_replaced_output[0] && strstr(path, "/out/game.pkg")) {
        char out[1024], old[1030];
        const char *base = strrchr(path, '/');
        snprintf(out, sizeof(out), "%.*s", (int)(base - path), path);
        snprintf(old, sizeof(old), "%s.saved", out);
        if (rename(out, old) || symlink(g_replaced_output, out))
            abort();
        snprintf(problem, n, "output changed during extraction");
        return -1;
    }
    pkg_check_t c;
    if (pkg_check(path, 0, &c)) {
        snprintf(problem, n, "not a PS4 pkg");
        return -1;
    }
    if (c.problem[0]) {
        snprintf(problem, n, "%s", c.problem);
        return -1;
    }
    if (size && size != c.pkg_size) {
        snprintf(problem, n, "incomplete");
        return -1;
    }
    return 0;
}

static void h_arrived(const char *dir) {
    pthread_mutex_lock(&g_hmu);
    g_arrived++;
    snprintf(g_arrived_dir, sizeof(g_arrived_dir), "%s", dir);
    pthread_mutex_unlock(&g_hmu);
}

static void h_notify(const char *m) {
    pthread_mutex_lock(&g_hmu);
    g_notes++;
    snprintf(g_last_note, sizeof(g_last_note), "%s", m);
    size_t used = strlen(g_note_log);
    if (used < sizeof(g_note_log) - 2)
        snprintf(g_note_log + used, sizeof(g_note_log) - used, "%s\n", m);
    pthread_mutex_unlock(&g_hmu);
    printf("    [notify] %s\n", m);
}

static int note_seen(const char *needle) {
    pthread_mutex_lock(&g_hmu);
    int seen = strstr(g_note_log, needle) != NULL;
    pthread_mutex_unlock(&g_hmu);
    return seen;
}

static const links_host_t k_host = {h_dest, h_free, h_check, h_arrived, h_notify};

/* --- helpers --- */

static char g_status[65536];

static void status(void) {
    buf_t b = {0};
    links_status_json(&b);
    snprintf(g_status, sizeof(g_status), "%.*s", (int)b.len, (const char *)b.data);
    buf_free(&b);
}

static int njobs(void) {
    jv_t v = jv_of(g_status, strlen(g_status)), jobs, j;
    int n = 0;
    if (!jv_get(v, "jobs", &jobs))
        while (!jv_index(jobs, n, &j))
            n++;
    return n;
}

static void job_field(int i, const char *key, char *out, size_t n) {
    jv_t v = jv_of(g_status, strlen(g_status)), jobs, j;
    out[0] = 0;
    if (!jv_get(v, "jobs", &jobs) && !jv_index(jobs, i, &j))
        jv_get_string(j, key, out, n);
}

static int busy(void) {
    jv_t v = jv_of(g_status, strlen(g_status)), job, b;
    return !jv_get(v, "job", &job) && !jv_get(job, "busy", &b) && b.n == 4 && !memcmp(b.p, "true", 4);
}

static void result(char *out, size_t n) { jv_get_string(jv_of(g_status, strlen(g_status)), "result", out, n); }

/* Waits until nothing runs or waits (a failed download stays in the list). */
static int wait_idle(int seconds) {
    for (int i = 0; i < seconds * 20; i++) {
        status();
        int waiting = 0;
        for (int k = 0; k < njobs(); k++) {
            char st[16];
            job_field(k, "state", st, sizeof(st));
            waiting |= strcmp(st, "failed") != 0;
        }
        if (!busy() && !waiting)
            return 0;
        usleep(50000);
    }
    printf("  still busy: %s\n", g_status);
    return -1;
}

static long long job_num(const char *key) {
    status();
    jv_t v = jv_of(g_status, strlen(g_status)), job;
    return jv_get(v, "job", &job) ? -1 : jv_get_int(job, key, -1);
}

static int same_as(const char *path, const char *expected) {
    size_t a, b;
    uint8_t *x = slurp(path, &a), *y = slurp(expected, &b);
    int same = x && y && a == b && !memcmp(x, y, a);
    if (!same)
        printf("  %s differs from %s (%zu / %zu bytes)\n", path, expected, x ? a : 0, y ? b : 0);
    free(x);
    free(y);
    return same;
}

static int exists(const char *p) {
    struct stat st;
    return !stat(p, &st);
}

static char g_pkgs[512];

static int add(const char *text, char *msg, size_t n) { return links_add(text, "usb0", NULL, msg, n); }

/* --- a helper like the browser extension: takes blocks, fetches them, hands them over --- */

static int g_helper_stop, g_helper_vanish = -1, g_helper_drop_every; /* set before it runs, but stop */
static int g_helper_put, g_helper_dropped;

static int relay_post(const char *path, const void *body, size_t len, char *out, size_t n) {
    char url[256], err[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d%s", links_relay_port(), path);
    http_req_t q = {0};
    q.method = "POST";
    q.url = url;
    q.headers = "X-Lodestar: 1\r\n";
    q.body = body;
    q.body_len = len;
    q.stall = 10;
    http_resp_t r;
    if (http_request(&q, &r, err, sizeof(err)))
        return -1;
    snprintf(out, n, "%.*s", (int)r.body.len, r.body.data ? (const char *)r.body.data : "");
    int st = r.status;
    http_resp_free(&r);
    return st;
}

/* One raw relay request written whole: a body byte pattern must not become a header. */
static int relay_raw_status(const char *req, size_t len) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)links_relay_port());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a))) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    size_t at = 0;
    while (at < len) {
        ssize_t w = write(fd, req + at, len - at);
        if (w <= 0) {
            close(fd);
            return -1;
        }
        at += (size_t)w;
    }
    char resp[128];
    ssize_t r = read(fd, resp, sizeof(resp) - 1);
    close(fd);
    if (r <= 0)
        return -1;
    resp[r] = 0;
    int status = 0;
    return sscanf(resp, "HTTP/1.1 %d", &status) == 1 ? status : -1;
}

static void *helper(void *arg) {
    (void)arg;
    int taken = 0;
    while (!__atomic_load_n(&g_helper_stop, __ATOMIC_RELAXED)) {
        char j[4096], u[2048], q[128], range[96], err[256], ack[256];
        if (relay_post("/claim", NULL, 0, j, sizeof(j)) != 200 || strstr(j, "\"idle\"") || strstr(j, "\"wait\"")) {
            usleep(20000);
            continue;
        }
        jv_t v = jv_of(j, strlen(j));
        long long from = jv_get_int(v, "from", -1), to = jv_get_int(v, "to", -1);
        jv_get_string(v, "url", u, sizeof(u));
        snprintf(q, sizeof(q), "?job=%lld&vol=%lld&block=%lld", jv_get_int(v, "job", -1), jv_get_int(v, "vol", -1),
                 jv_get_int(v, "block", -1));
        if (++taken == g_helper_vanish)
            break; /* gone with a block taken */
        char path[160];
        if (g_helper_drop_every && taken % g_helper_drop_every == 0) {
            snprintf(path, sizeof(path), "/drop%s", q);
            relay_post(path, NULL, 0, ack, sizeof(ack));
            g_helper_dropped++;
            continue;
        }
        snprintf(range, sizeof(range), "Range: bytes=%lld-%lld\r\n", from, to - 1);
        http_req_t g = {0};
        g.method = "GET";
        g.url = u;
        g.headers = range;
        g.stall = 10;
        http_resp_t r;
        if (http_request(&g, &r, err, sizeof(err)))
            continue;
        snprintf(path, sizeof(path), "/put%s", q);
        if (r.status == 206 && (long long)r.body.len == to - from && relay_post(path, r.body.data, r.body.len, ack, sizeof(ack)) == 200)
            g_helper_put++;
        http_resp_free(&r);
    }
    return NULL;
}

static void helper_run(pthread_t *t, int vanish, int drop_every) {
    g_helper_stop = 0;
    g_helper_vanish = vanish;
    g_helper_drop_every = drop_every;
    g_helper_put = g_helper_dropped = 0;
    pthread_create(t, NULL, helper, NULL);
}

static void helper_end(pthread_t t) {
    __atomic_store_n(&g_helper_stop, 1, __ATOMIC_RELAXED);
    pthread_join(t, NULL);
}


static void url(char *out, size_t n, const char *kind, const char *name) {
    snprintf(out, n, "http://127.0.0.1:%d/%s/%s", g_port, kind, name);
}

static void reset_scan(void) {
    char cmd[1200];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", g_scan, g_scan);
    (void)!system(cmd);
    g_arrived = 0;
    g_arrived_dir[0] = 0;
}

static int has_game(const char *folder, int update) {
    char p[1200], e[1200];
    snprintf(p, sizeof(p), "%s/%s/game.pkg", g_scan, folder);
    snprintf(e, sizeof(e), "%s/game.pkg", g_pkgs);
    int ok = same_as(p, e);
    if (update) {
        snprintf(p, sizeof(p), "%s/%s/update.pkg", g_scan, folder);
        snprintf(e, sizeof(e), "%s/update.pkg", g_pkgs);
        ok &= same_as(p, e);
    }
    snprintf(p, sizeof(p), "%s/%s/readme.txt", g_scan, folder);
    return ok && !exists(p);
}

static int work_gone(void) {
    char p[1200];
    snprintf(p, sizeof(p), "%s/.ps4mount-links", g_scan);
    return !exists(p);
}

static int g_nvol;

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--make-pkgs")) {
        make_pkgs(argv[2]);
        return 0;
    }
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    char base[] = "/tmp/links_test.XXXXXX";
    if (!mkdtemp(base))
        return 1;
    snprintf(g_scan, sizeof(g_scan), "%s/scan", base);
    snprintf(g_state, sizeof(g_state), "%s/state", base);
    snprintf(g_pkgs, sizeof(g_pkgs), "%s/pkgs", base);
    mkdir(g_state, 0777);
    mkdir(g_pkgs, 0777);
    make_pkgs(g_pkgs);

    /* the files the server has */
    char p[1200];
    DIR *d = opendir(DATA);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.' || strstr(e->d_name, ".sh") || strstr(e->d_name, ".txt"))
            continue;
        snprintf(p, sizeof(p), DATA "/%s", e->d_name);
        add_path(e->d_name, p);
        if (!strncmp(e->d_name, "game.part", 9)) {
            g_nvol++;
            /* the same volumes with the older naming: old.rar, old.r00, old.r01... */
            char old[64];
            int k = atoi(e->d_name + 9);
            if (k == 1)
                snprintf(old, sizeof(old), "old.rar");
            else
                snprintf(old, sizeof(old), "old.r%02d", k - 2);
            add_path(old, p);
            /* and with a host's code before each name, a different one for each part */
            snprintf(old, sizeof(old), "c%dX%d-dl-Coded.part%03d.rar", k * 7, k, k);
            add_path(old, p);
        }
    }
    if (d)
        closedir(d);
    printf("  %d files served, game.rar in %d volumes\n", g_nsf, g_nvol);
    snprintf(p, sizeof(p), "%s/game.pkg", g_pkgs);
    add_path("Direct%20Game.pkg", p);
    add_path("getfile", p);
    snprintf(find_file("getfile")->disp, sizeof(find_file("getfile")->disp), "Cool Game.pkg");
    add_path("plain.pkg", p);
    find_file("plain.pkg")->no_ranges = 1;
    add_path("page.pkg", p);
    find_file("page.pkg")->html = 1;
    snprintf(p, sizeof(p), "%s/real.pkg", g_pkgs);
    make_pkg(p, GAME_CID, "gd", 0x09008000, 0, 0x8000, 0x8000); /* no usable entry key */
    add_path("real.pkg", p);
    start_server();

    g_links_block = 8192;
    g_links_threads = 4;
    g_links_retry_seconds = 0;
    g_links_relay_port = 0;
    g_links_relay_claim = 1;
    g_links_relay_gone = 1;
    reset_scan();
    links_start(g_state, &k_host);

    char text[8192], msg[512], u[600], res[700];

    printf("== links that are refused\n");
    CHECK(add("", msg, sizeof(msg)) && strstr(msg, "paste"));
    CHECK(add("ftp://example.com/game.pkg", msg, sizeof(msg)) && strstr(msg, "http"));
    CHECK(links_add("http://example.com/a.pkg", "../x", NULL, msg, sizeof(msg)) && strstr(msg, "where"));
    CHECK(add("http://example.com/a.part1.rar\nhttp://example.com/a.part3.rar", msg, sizeof(msg)) && strstr(msg, "part 2 is missing"));
    CHECK(add("http://example.com/a.part2.rar\nhttp://example.com/a.part1.rar\nhttp://example.com/a.part2.rar", msg, sizeof(msg)) &&
          strstr(msg, "part 2 is there twice"));
    CHECK(add("http://example.com/b.r00\nhttp://example.com/b.r01", msg, sizeof(msg)) && strstr(msg, "first volume"));
    status();
    CHECK(njobs() == 0);

    printf("== HTTP URLs and chunked answers are strict\n");
    {
        http_url_t pu;
        CHECK(!http_parse_url("http://example.com:8080/a%20b?x=1", &pu) && pu.port == 8080 && !strcmp(pu.path, "/a%20b?x=1"));
        CHECK(http_parse_url("http://example.com:80x/a", &pu) != 0);
        CHECK(http_parse_url("http://example.com:/a", &pu) != 0);
        CHECK(http_parse_url("http://evil\r\nX-Injected: 1/a", &pu) != 0);
        CHECK(http_parse_url("http://example.com/a b", &pu) != 0);
        char cu[256], ce[256];
        http_req_t q = {0};
        q.method = "GET";
        http_resp_t hr;
        snprintf(cu, sizeof(cu), "http://127.0.0.1:%d/chunk-good", g_port);
        q.url = cu;
        CHECK(!http_request(&q, &hr, ce, sizeof(ce)) && hr.status == 200 && hr.body.len == 9 && !memcmp(hr.body.data, "Wikipedia", 9));
        http_resp_free(&hr);
        const char *bad[] = {"chunk-no-crlf", "chunk-cut", "chunk-cr-cut", "chunk-double-cr", "chunk-bad-size", "bad-length", "long-length", "long-header", "dup-length", "te-length", "te-word", "te-dup"};
        for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
            snprintf(cu, sizeof(cu), "http://127.0.0.1:%d/%s", g_port, bad[k]);
            ce[0] = 0;
            CHECK(http_request(&q, &hr, ce, sizeof(ce)) != 0);
            http_resp_free(&hr);
        }
        /* A healthy response is reused. A damaged one on that same socket is discarded. */
        char probe[256], previous[16] = "";
        snprintf(probe, sizeof(probe), "http://127.0.0.1:%d/connection-id", g_port);
        q.keep = http_keep_new();
        CHECK(q.keep != NULL);
        q.url = probe;
        CHECK(!http_request(&q, &hr, ce, sizeof(ce)) && hr.body.len > 0 && hr.body.len < sizeof(previous));
        if (hr.body.len < sizeof(previous) && hr.body.data)
            memcpy(previous, hr.body.data, hr.body.len);
        http_resp_free(&hr);
        CHECK(!http_request(&q, &hr, ce, sizeof(ce)) && hr.body.len == strlen(previous) &&
              hr.body.data && !memcmp(hr.body.data, previous, hr.body.len));
        http_resp_free(&hr);
        snprintf(cu, sizeof(cu), "http://127.0.0.1:%d/chunk-bad-keep", g_port);
        q.url = cu;
        CHECK(http_request(&q, &hr, ce, sizeof(ce)) != 0);
        http_resp_free(&hr);
        q.url = probe;
        CHECK(!http_request(&q, &hr, ce, sizeof(ce)) && hr.body.data &&
              (hr.body.len != strlen(previous) || memcmp(hr.body.data, previous, hr.body.len)));
        http_resp_free(&hr);
        http_keep_free(q.keep);
        q.keep = NULL;
        q.url = cu;
        snprintf(cu, sizeof(cu), "http://127.0.0.1:%d/host", g_port);
        CHECK(!http_request(&q, &hr, ce, sizeof(ce)) && hr.status == 200);
        char want_host[64];
        snprintf(want_host, sizeof(want_host), "127.0.0.1:%d", g_port);
        CHECK(hr.body.len == strlen(want_host) && !memcmp(hr.body.data, want_host, hr.body.len));
        http_resp_free(&hr);
    }

    printf("== an encrypted RAR size that would wrap is rejected\n");
    {
        uint8_t stream[256], xrec[37], body[3] = {0, 0, 0};
        memset(xrec, 0, sizeof(xrec));
        xrec[0] = 36; /* record payload: type + version + flags + lg + salt + iv */
        xrec[1] = 1;  /* encryption record, without a password check (the first key is tried) */
        for (int k = 0; k < 16; k++) {
            xrec[5 + k] = (uint8_t)(0x30 + k);
            xrec[21 + k] = (uint8_t)(0x50 + k);
        }
        size_t n = 0;
        memcpy(stream, "Rar!\x1a\x07\x01\x00", 8);
        n += 8;
        n += test_rar_head(stream + n, 1, 0, 0, NULL, 0, NULL, 0);             /* main */
        n += test_rar_head(stream + n, 2, 0x13, 1, xrec, sizeof(xrec), body, sizeof(body)); /* to next */
        stream[n++] = 0x42;                                                   /* one byte cut across volumes */
        n += test_rar_head(stream + n, 2, 0x0b, UINT64_MAX, xrec, sizeof(xrec), body, sizeof(body));
        rar5keys_t *keys = rar5keys_new();
        rar5keys_add(keys, "x");
        rar5dec_t *dec = rar5dec_new(keys);
        const uint8_t *plain = NULL;
        ssize_t rr = rar5dec_feed(dec, stream, n, &plain);
        CHECK(rr < 0 && strstr(rar5dec_error(dec), "damaged") != NULL);
        rar5dec_free(dec);
        rar5keys_free(keys);
    }

    printf("== JSON unicode escapes become UTF-8\n");
    {
        char js[32];
        static const char emoji[] = "\"\\uD83D\\uDE00\"";
        static const char unpaired[] = "\"\\uD83Dx\"";
        CHECK(!jv_string(jv_of(emoji, sizeof(emoji) - 1), js, sizeof(js)) && !memcmp(js, "\xf0\x9f\x98\x80", 5));
        CHECK(!jv_string(jv_of(unpaired, sizeof(unpaired) - 1), js, sizeof(js)) && !strcmp(js, "?x"));
    }

    printf("== a link left as a part file is removed, never written through\n");
    reset_scan();
    char victim[1200], trap[1200];
    snprintf(victim, sizeof(victim), "%s/victim-created.bin", g_scan);
    snprintf(trap, sizeof(trap), "%s/.ps4mount-links/1/v000.dl", g_scan);
    snprintf(p, sizeof(p), "%s/.ps4mount-links", g_scan);
    mkdir(p, 0777);
    snprintf(p, sizeof(p), "%s/.ps4mount-links/1", g_scan);
    mkdir(p, 0777);
    unlink(victim);
    CHECK(!symlink(victim, trap));
    url(u, sizeof(u), "f", "bundle.zip");
    CHECK(!add(u, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    struct stat vst;
    CHECK(lstat(victim, &vst) != 0);
    CHECK(has_game("bundle", 1));
    CHECK(work_gone());
    reset_scan();

    printf("== download cleanup refuses linked work directories\n");
    char outside[] = "/tmp/lodestar-links-outside-XXXXXX";
    CHECK(mkdtemp(outside) != NULL);
    for (int level = 0; level < 3; level++) {
        const int id = level + 2; /* job 1 was the part-file case above */
        char hidden[1200], job[1200], external_job[1200];
        snprintf(hidden, sizeof(hidden), "%s/.ps4mount-links", g_scan);
        snprintf(job, sizeof(job), "%s/.ps4mount-links/%d", g_scan, id);
        snprintf(external_job, sizeof(external_job), "%s/%d", outside, id);
        if (level == 0)
            CHECK(mkdir(external_job, 0777) == 0);
        snprintf(victim, sizeof(victim), "%s/keep.pkg", level ? outside : external_job);
        FILE *sentinel = fopen(victim, "wb");
        CHECK(sentinel != NULL);
        if (sentinel) {
            fputs("outside", sentinel);
            fclose(sentinel);
        }
        if (level)
            CHECK(mkdir(hidden, 0777) == 0);
        if (level == 2)
            CHECK(mkdir(job, 0777) == 0);
        if (level == 2)
            snprintf(trap, sizeof(trap), "%s/.ps4mount-links/%d/out", g_scan, id);
        else
            snprintf(trap, sizeof(trap), "%s", level ? job : hidden);
        CHECK(!symlink(outside, trap));
        CHECK(!add(u, msg, sizeof(msg)));
        CHECK(!wait_idle(60));
        CHECK(exists(victim));
        CHECK(!has_game("bundle", 1));
        status();
        jv_t jobs_after_trap, trapped;
        jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs_after_trap);
        CHECK(jv_index(jobs_after_trap, 0, &trapped) == 0);
        int trapped_id = (int)jv_get_int(trapped, "id", 0);
        CHECK(trapped_id == id);
        CHECK(!links_retry(trapped_id, NULL, msg, sizeof(msg)));
        CHECK(!wait_idle(60));
        CHECK(exists(victim));
        CHECK(!links_cancel(trapped_id, msg, sizeof(msg)));
        CHECK(exists(victim));
        reset_scan();
        unlink(victim);
        if (level == 0)
            rmdir(external_job);
    }
    rmdir(outside);

    printf("== a RAR in %d volumes, pasted out of order, through redirects\n", g_nvol);
    text[0] = 0;
    for (int k = g_nvol; k >= 1; k--) {
        char name[64];
        snprintf(name, sizeof(name), "game.part%03d.rar", k);
        url(u, sizeof(u), k == 2 ? "rr" : "r", name);
        size_t l = strlen(text);
        snprintf(text + l, sizeof(text) - l, "  %s  \r\n", u);
    }
    CHECK(!add(text, msg, sizeof(msg)) && strstr(msg, "1 download"));
    status();
    char name[256];
    job_field(0, "name", name, sizeof(name));
    CHECK(!strcmp(name, "game"));
    CHECK(add(text, msg, sizeof(msg)) && strstr(msg, "already"));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "game was downloaded: 2 pkg(s)") != NULL);
    CHECK(has_game("game", 1));
    CHECK(work_gone());
    CHECK(g_arrived == 1 && strstr(g_arrived_dir, "/scan/game"));
    CHECK(strstr(g_last_note, "was downloaded") != NULL);
    snprintf(p, sizeof(p), "%s/links_queue.txt", g_state);
    CHECK(!exists(p));


    printf("== failed extraction cleans only the opened output directory\n");
    reset_scan();
    snprintf(g_replaced_output, sizeof(g_replaced_output), "%s/replacement", base);
    CHECK(mkdir(g_replaced_output, 0777) == 0);
    snprintf(victim, sizeof(victim), "%s/game.pkg", g_replaced_output);
    FILE *sentinel = fopen(victim, "wb");
    CHECK(sentinel != NULL);
    if (sentinel) {
        fputs("outside", sentinel);
        fclose(sentinel);
    }
    url(u, sizeof(u), "f", "bundle.zip");
    CHECK(!add(u, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "output changed during extraction") != NULL);
    CHECK(exists(victim));
    g_replaced_output[0] = 0;
    status();
    jv_t jobs_after_swap, swapped;
    jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs_after_swap);
    CHECK(jv_index(jobs_after_swap, 0, &swapped) == 0);
    CHECK(!links_cancel((int)jv_get_int(swapped, "id", 0), msg, sizeof(msg)));
    CHECK(exists(victim));

    printf("== a helper on the network fetches the blocks (the browser extension)\n");
    {
        pthread_t ht;
        CHECK(links_relay_port() > 0);
        status();
        CHECK(jv_get_int(jv_of(g_status, strlen(g_status)), "relay_port", 0) == links_relay_port());
        /* it brings blocks alongside the console's own connection (one here, so it gets some);
           the console's fetches are slow, so the helper has time to take blocks before it */
        g_links_threads = 1;
        g_slow_us = 100000;
        reset_scan();
        helper_run(&ht, -1, 0);
        text[0] = 0;
        for (int k = 1; k <= g_nvol; k++) {
            char nm[64];
            snprintf(nm, sizeof(nm), "game.part%03d.rar", k);
            url(u, sizeof(u), "f", nm);
            snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
        }
        usleep(100000); /* heard from before the download starts */
        CHECK(!add(text, msg, sizeof(msg)));
        CHECK(!wait_idle(60));
        helper_end(ht);
        result(res, sizeof(res));
        CHECK(strstr(res, "game was downloaded: 2 pkg(s)") != NULL);
        CHECK(has_game("game", 1));
        printf("  the helper brought %d blocks\n", g_helper_put);
        CHECK(g_helper_put >= 3);
        CHECK(work_gone());
        /* it gives some back: the console fetches those */
        reset_scan();
        helper_run(&ht, -1, 2);
        usleep(100000);
        CHECK(!add(text, msg, sizeof(msg)));
        CHECK(!wait_idle(60));
        helper_end(ht);
        result(res, sizeof(res));
        CHECK(strstr(res, "game was downloaded: 2 pkg(s)") != NULL && g_helper_dropped > 0);
        CHECK(has_game("game", 1));
        CHECK(work_gone());
        /* it goes away holding a block: the console takes it again and goes on alone */
        reset_scan();
        helper_run(&ht, 4, 0);
        usleep(100000);
        CHECK(!add(text, msg, sizeof(msg)));
        CHECK(!wait_idle(60));
        helper_end(ht);
        result(res, sizeof(res));
        CHECK(strstr(res, "game was downloaded: 2 pkg(s)") != NULL);
        CHECK(has_game("game", 1));
        CHECK(work_gone());
        /* a request without the panel's header is refused */
        char url2[128], err[200];
        snprintf(url2, sizeof(url2), "http://127.0.0.1:%d/claim", links_relay_port());
        http_req_t q = {0};
        q.method = "POST";
        q.url = url2;
        http_resp_t r;
        CHECK(!http_request(&q, &r, err, sizeof(err)) && r.status == 403);
        http_resp_free(&r);
        /* the same bytes in the body are not the panel's header either */
        static const char smuggle[] = "POST /claim HTTP/1.1\r\nHost: relay\r\nContent-Length: 15\r\n\r\n\r\nX-Lodestar: 1";
        CHECK(relay_raw_status(smuggle, sizeof(smuggle) - 1) == 403);
        /* the optional PIN is an additional header credential: absent, wrong or smuggled in
         * the body fails closed even on loopback; the exact header passes */
        panel_pin_configure(1, "123456");
        static const char nopin[] = "POST /claim HTTP/1.1\r\nHost: relay\r\nX-Lodestar: 1\r\nContent-Length: 0\r\n\r\n";
        CHECK(relay_raw_status(nopin, sizeof(nopin) - 1) == 401);
        static const char wrongpin[] = "POST /claim HTTP/1.1\r\nHost: relay\r\nX-Lodestar: 1\r\nX-Lodestar-PIN: 000000\r\nContent-Length: 0\r\n\r\n";
        CHECK(relay_raw_status(wrongpin, sizeof(wrongpin) - 1) == 401);
        static const char bodypin[] = "POST /claim HTTP/1.1\r\nHost: relay\r\nX-Lodestar: 1\r\nContent-Length: 24\r\n\r\nX-Lodestar-PIN: 123456";
        CHECK(relay_raw_status(bodypin, sizeof(bodypin) - 1) == 401);
        static const char goodpin[] = "POST /claim HTTP/1.1\r\nHost: relay\r\nX-Lodestar: 1\r\nX-Lodestar-PIN: 123456\r\nContent-Length: 0\r\n\r\n";
        CHECK(relay_raw_status(goodpin, sizeof(goodpin) - 1) == 200);
        /* the relay is inside the same guessing budget: five wrong PINs close it even
         * to the right one until the window ends (PANEL-16) */
        for (int i = 0; i < PANEL_PIN_FAIL_LIMIT; i++)
            CHECK(relay_raw_status(wrongpin, sizeof(wrongpin) - 1) == 401);
        CHECK(relay_raw_status(goodpin, sizeof(goodpin) - 1) == 401);
        panel_pin_configure(0, NULL);
        g_slow_us = 0;
        g_links_threads = 4;
    }

    printf("== the same volumes named old.rar, old.r00...\n");
    reset_scan();
    text[0] = 0;
    for (int k = 0; k < g_nvol; k++) {
        char nm[64];
        if (k)
            snprintf(nm, sizeof(nm), "old.r%02d", k - 1);
        else
            snprintf(nm, sizeof(nm), "old.rar");
        url(u, sizeof(u), "f", nm);
        size_t l = strlen(text);
        snprintf(text + l, sizeof(text) - l, "%s\n", u);
    }
    CHECK(!add(text, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    CHECK(has_game("old", 1));

    printf("== the same volumes with a host's code before each name\n");
    reset_scan();
    text[0] = 0;
    for (int k = 1; k <= g_nvol; k++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "c%dX%d-dl-Coded.part%03d.rar", k * 7, k, k);
        url(u, sizeof(u), "f", nm);
        size_t l = strlen(text);
        snprintf(text + l, sizeof(text) - l, "%s\n", u);
    }
    CHECK(!add(text, msg, sizeof(msg)) && strstr(msg, "1 download"));
    status();
    job_field(0, "name", name, sizeof(name));
    CHECK(!strcmp(name, "dl-Coded"));
    CHECK(!wait_idle(60));
    CHECK(has_game("dl-Coded", 1));
    CHECK(add("http://example.com/c1-a.part1.rar\nhttp://example.com/c2-a.part3.rar", msg, sizeof(msg)) &&
          strstr(msg, "is missing"));

    printf("== a ZIP, a pkg, a pkg named by the server, a server without ranges\n");
    reset_scan();
    url(u, sizeof(u), "f", "bundle.zip");
    snprintf(text, sizeof(text), "%s\n", u);
    url(u, sizeof(u), "f", "Direct%20Game.pkg");
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    url(u, sizeof(u), "f", "getfile");
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    url(u, sizeof(u), "f", "plain.pkg");
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s | My Plain Game.pkg\n", u);
    CHECK(!add(text, msg, sizeof(msg)) && strstr(msg, "4 download"));
    CHECK(!wait_idle(60));
    CHECK(has_game("bundle", 1));
    snprintf(p, sizeof(p), "%s/Direct Game/Direct Game.pkg", g_scan);
    snprintf(u, sizeof(u), "%s/game.pkg", g_pkgs);
    CHECK(same_as(p, u));
    snprintf(p, sizeof(p), "%s/Cool Game/Cool Game.pkg", g_scan);
    CHECK(same_as(p, u));
    snprintf(p, sizeof(p), "%s/My Plain Game/My Plain Game.pkg", g_scan);
    CHECK(same_as(p, u));
    CHECK(g_arrived == 4);
    CHECK(work_gone());

    printf("== what fails, and stays in the list\n");
    reset_scan();
    url(u, sizeof(u), "f", "real.pkg");
    snprintf(text, sizeof(text), "%s\n", u);
    url(u, sizeof(u), "f", "page.pkg");
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    url(u, sizeof(u), "f", "locked.rar");
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    url(u, sizeof(u), "f", "missing.pkg");
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    text[strlen(text)] = 0;
    for (int k = 1; k <= 3; k++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "rar4.part%d.rar", k);
        url(u, sizeof(u), "f", nm);
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    }
    CHECK(!add(text, msg, sizeof(msg)) && strstr(msg, "5 download"));
    CHECK(!wait_idle(60));
    CHECK(njobs() == 5);
    char err[600], st[16];
    for (int k = 0; k < njobs(); k++) {
        job_field(k, "name", name, sizeof(name));
        job_field(k, "error", err, sizeof(err));
        job_field(k, "state", st, sizeof(st));
        printf("  %s: %s\n", name, err);
        CHECK(!strcmp(st, "failed"));
        if (!strcmp(name, "real"))
            CHECK(strstr(err, "real.pkg: ") && strstr(err, "unsupported PS4 package format"));
        else if (!strcmp(name, "page"))
            CHECK(strstr(err, "web page") != NULL);
        else if (!strcmp(name, "locked"))
            CHECK(strstr(err, "password") != NULL);
        else if (!strcmp(name, "missing"))
            CHECK(strstr(err, "not there any more (404)") != NULL);
        else if (!strcmp(name, "rar4"))
            CHECK(strstr(err, "no pkg inside") != NULL);
        else
            CHECK(!"an unexpected download");
    }
    CHECK(g_arrived == 0);
    /* once more: it fails the same way; then it goes, with what it left */
    jv_t v = jv_of(g_status, strlen(g_status)), jobs, j0;
    jv_get(v, "jobs", &jobs);
    jv_index(jobs, 0, &j0);
    int id0 = (int)jv_get_int(j0, "id", 0);
    CHECK(!links_retry(id0, NULL, msg, sizeof(msg)));
    CHECK(links_retry(id0 + 1000, NULL, msg, sizeof(msg)) && strstr(msg, "not in the list"));
    CHECK(!wait_idle(60));
    job_field(0, "error", err, sizeof(err));
    CHECK(strstr(err, "unsupported PS4 package format") != NULL);
    snprintf(p, sizeof(p), "%s/.ps4mount-links/%d", g_scan, id0);
    CHECK(exists(p));
    while (njobs()) {
        jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs);
        jv_index(jobs, 0, &j0);
        CHECK(!links_cancel((int)jv_get_int(j0, "id", 0), msg, sizeof(msg)) && strstr(msg, "removed"));
        status();
    }
    CHECK(work_gone());

    printf("== archives with a password\n");
    reset_scan();
    snprintf(p, sizeof(p), "%s/passwords.txt", g_state);
    unlink(p);
    /* none known: it stops at once, and says to give it */
    url(u, sizeof(u), "f", "locked.rar");
    CHECK(!add(u, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    job_field(0, "error", err, sizeof(err));
    CHECK(strstr(err, "has a password") && strstr(err, "Try again"));
    CHECK(strstr(g_status, "\"locked\":true") != NULL);
    jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs);
    jv_index(jobs, 0, &j0);
    id0 = (int)jv_get_int(j0, "id", 0);
    /* a wrong one, then the right one: it opens, and is kept for the next archives */
    CHECK(!links_retry(id0, "nope", msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    job_field(0, "error", err, sizeof(err));
    CHECK(strstr(err, "does not open") != NULL);
    CHECK(!links_retry(id0, "ps4mount", msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    CHECK(njobs() == 0);
    result(res, sizeof(res));
    CHECK(strstr(res, "locked was downloaded: 1 pkg(s)") != NULL);
    snprintf(p, sizeof(p), "%s/locked/update.pkg", g_scan);
    CHECK(exists(p));
    snprintf(p, sizeof(p), "%s/passwords.txt", g_state);
    {
        size_t pl;
        char *kept = (char *)slurp(p, &pl);
        CHECK(kept && pl == 9 && !memcmp(kept, "ps4mount\n", 9));
        free(kept);
    }
    CHECK(work_gone());
    /* headers encrypted too, in volumes: the kept password opens it by itself */
    reset_scan();
    text[0] = 0;
    for (int k = 1; k <= 6; k++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "secret.part%03d.rar", k);
        url(u, sizeof(u), "f", nm);
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    }
    CHECK(!add(text, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "secret was downloaded: 2 pkg(s)") != NULL);
    CHECK(has_game("secret", 1));
    CHECK(work_gone());
    /* the site in brackets at the start of the name ([SITE]-game) is tried too */
    reset_scan();
    unlink(p);
    url(u, sizeof(u), "f", "guess.rar");
    snprintf(text, sizeof(text), "%s | [GUESS.SITE]-guess.rar\n", u);
    CHECK(!add(text, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "was downloaded: 1 pkg(s)") != NULL);
    unlink(p);
    CHECK(work_gone());
    /* ZIPs with a password: the classic one, and AES (BearSSL under libarchive) */
    reset_scan();
    url(u, sizeof(u), "f", "zipcrypto.zip");
    CHECK(!links_add(u, "usb0", "ps4mount", msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "zipcrypto was downloaded: 1 pkg(s)") != NULL);
    CHECK(work_gone());
    reset_scan();
    url(u, sizeof(u), "f", "zipaes.zip");
    CHECK(!add(u, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    job_field(0, "error", err, sizeof(err));
    printf("  zipaes without its password: %s\n", err);
    CHECK(strstr(err, "has a password") != NULL && strstr(g_status, "\"locked\":true") != NULL);
    jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs);
    jv_index(jobs, 0, &j0);
    CHECK(!links_retry((int)jv_get_int(j0, "id", 0), "ps4mount", msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "zipaes was downloaded: 1 pkg(s)") != NULL);
    snprintf(p, sizeof(p), "%s/zipaes/update.pkg", g_scan);
    CHECK(exists(p));
    snprintf(p, sizeof(p), "%s/passwords.txt", g_state);
    unlink(p);
    CHECK(work_gone());
    /* a service header whose password check is stray bytes (seen in the wild): not a check */
    reset_scan();
    url(u, sizeof(u), "f", "stray.rar");
    CHECK(!links_add(u, "usb0", "guess.site", msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    result(res, sizeof(res));
    CHECK(strstr(res, "stray was downloaded: 1 pkg(s)") != NULL);
    unlink(p);
    CHECK(work_gone());

    printf("== a cut, a server that limits connections, an address that expires\n");
    reset_scan();
    g_cut_once = 1;
    g_throttle = 3;
    g_expire_after = 4;
    text[0] = 0;
    for (int k = 1; k <= g_nvol; k++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "game.part%03d.rar", k);
        url(u, sizeof(u), "e", nm);
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    }
    int resolves = g_resolves;
    CHECK(!add(text, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    CHECK(has_game("game", 1));
    CHECK(g_cuts == 1 && g_429s == 3 && g_403s >= 1);
    CHECK(g_resolves > resolves + g_nvol); /* the expired address was asked for again */

    printf("== PS4Mount stops midway, and goes on at its next start\n");
    reset_scan();
    g_slow_us = 40000;
    text[0] = 0;
    for (int k = 1; k <= g_nvol; k++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "game.part%03d.rar", k);
        url(u, sizeof(u), "f", nm);
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s\n", u);
    }
    CHECK(!add(text, msg, sizeof(msg)));
    long long total = 0, done = 0;
    for (int i = 0; i < 400 && (done = job_num("done")) * 3 < (total = job_num("total")) * 1 + 1; i++)
        usleep(25000);
    printf("  stopping at %lld of %lld bytes\n", done, total);
    CHECK(done > 0 && done < total);
    links_stop();
    snprintf(p, sizeof(p), "%s/links_queue.txt", g_state);
    CHECK(exists(p));
    g_slow_us = 0;
    links_start(g_state, &k_host);
    CHECK(note_seen("Going on with 1 download"));
    CHECK(!wait_idle(60));
    CHECK(has_game("game", 1));
    CHECK(work_gone());

    printf("== little space: each volume goes once read\n");
    reset_scan();
    uint64_t sum = 0, largest = 0;
    for (int k = 1; k <= g_nvol; k++) {
        char nm[64];
        snprintf(nm, sizeof(nm), "game.part%03d.rar", k);
        sum += find_file(nm)->size;
        if (find_file(nm)->size > largest)
            largest = find_file(nm)->size;
    }
    g_free = sum + 2 * largest + (64ull << 20) + 4096;
    CHECK(!add(text, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    CHECK(has_game("game", 1));
    printf("== not enough space\n");
    reset_scan();
    g_free = 1 << 20;
    CHECK(!add(text, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    job_field(0, "error", err, sizeof(err));
    CHECK(strstr(err, "not enough space") != NULL);
    jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs);
    jv_index(jobs, 0, &j0);
    CHECK(!links_cancel((int)jv_get_int(j0, "id", 0), msg, sizeof(msg)));
    g_free = UINT64_MAX / 4;

    printf("== a size that would overflow the space arithmetic\n");
    reset_scan();
    url(u, sizeof(u), "f", "huge.rar");
    CHECK(!add(u, msg, sizeof(msg)));
    CHECK(!wait_idle(60));
    job_field(0, "error", err, sizeof(err));
    CHECK(strstr(err, "not enough space") != NULL);
    jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs);
    jv_index(jobs, 0, &j0);
    CHECK(!links_cancel((int)jv_get_int(j0, "id", 0), msg, sizeof(msg)));

    printf("== a download cancelled while it runs\n");
    reset_scan();
    g_slow_us = 40000;
    CHECK(!add(text, msg, sizeof(msg)));
    for (int i = 0; i < 400 && job_num("done") <= 0; i++)
        usleep(25000);
    status();
    jv_get(jv_of(g_status, strlen(g_status)), "jobs", &jobs);
    jv_index(jobs, 0, &j0);
    CHECK(!links_cancel((int)jv_get_int(j0, "id", 0), msg, sizeof(msg)) && strstr(msg, "will stop"));
    g_slow_us = 0;
    CHECK(!wait_idle(60));
    CHECK(njobs() == 0);
    result(res, sizeof(res));
    CHECK(strstr(res, "cancelled") != NULL);
    CHECK(work_gone());
    CHECK(!links_active());

    printf("== queue persistence is required before accepting links\n");
    snprintf(p, sizeof(p), "%s/links_queue.txt", g_state);
    char state_off[600];
    snprintf(state_off, sizeof(state_off), "%s.off", g_state);
    CHECK(rename(g_state, state_off) == 0);
    url(u, sizeof(u), "f", "absent.pkg");
    CHECK(add(u, msg, sizeof(msg)) != 0 && strstr(msg, "save the download queue"));
    status();
    CHECK(njobs() == 0);
    CHECK(rename(state_off, g_state) == 0);
    CHECK(mkdir(p, 0777) == 0); /* atomic rename cannot replace a directory */
    url(u, sizeof(u), "f", "absent.pkg");
    CHECK(add(u, msg, sizeof(msg)) != 0);
    status();
    CHECK(njobs() == 0);
    CHECK(rmdir(p) == 0);

    links_stop();
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", base);
    (void)!system(cmd);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
