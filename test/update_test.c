/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Updates (specs/updates.md, UPDATE-*): version order, the release's JSON and SHA256SUMS, and
 * the replacement of the payload file over a real loopback HTTP server the test controls. A
 * checksum mismatch, an interrupted download and a short file keep the old file; the old file
 * is still in place while the new one arrives. Build and run: bash test/run.sh */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "build.h"
#include "crypto.h"
#include "json.h"
#include "update.h"
#include "web.h"

static int g_fails, g_checks;
#define CHECK(c, ...)                                  \
    do {                                               \
        g_checks++;                                    \
        if (!(c)) {                                    \
            g_fails++;                                 \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                       \
            printf("\n");                              \
        }                                              \
    } while (0)

/* ---- fixtures: the old file, the new file, a wrong file of the same size, a pkg ---- */

#define OLD_LEN 5000
#define NEW_LEN 9000
#define PKG_LEN 7000
static uint8_t g_old[OLD_LEN], g_good[NEW_LEN], g_bad[NEW_LEN], g_pkg[PKG_LEN];
static char g_sums[512];
static int g_sums_len;

static void hex(const uint8_t h[32], char *out) {
    static const char d[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = d[h[i] >> 4];
        out[2 * i + 1] = d[h[i] & 15];
    }
    out[64] = 0;
}

static void make_fixtures(void) {
    uint8_t h[32];
    char hx[65];
    memset(g_old, 'O', sizeof(g_old));
    memset(g_good, 'N', sizeof(g_good));
    memset(g_bad, 'X', sizeof(g_bad));
    memset(g_pkg, 'P', sizeof(g_pkg));
    memcpy(g_old, "UH", 2);   /* the loader's first bytes, as main.c looks for them */
    memcpy(g_good, "UH", 2);
    memcpy(g_bad, "UH", 2);
    g_pkg[0] = 0x7f;           /* a pkg starts with its magic */
    g_pkg[1] = 'C';
    g_pkg[2] = 'N';
    g_pkg[3] = 'T';
    sha256(g_good, sizeof(g_good), h);
    hex(h, hx);
    g_sums_len = snprintf(g_sums, sizeof(g_sums), "%s  lodestar-ps4.bin\r\n", hx);
    sha256(g_pkg, sizeof(g_pkg), h);
    hex(h, hx);
    g_sums_len += snprintf(g_sums + g_sums_len, sizeof(g_sums) - (size_t)g_sums_len, "%s *lodestar-panel.pkg\n", hx);
}

/* ---- the loopback server ---- */

enum { MODE_GOOD, MODE_BAD, MODE_CUT, MODE_SHORT };
static int g_listen, g_port;
static int g_mode;                              /* how /dl/lodestar-ps4.bin answers */
static int g_no_sums;                           /* the release lists no SHA256SUMS */
static char g_tag[32];
static char g_bin_path[64] = "/dl/lodestar-ps4.bin"; /* where the release's bin asset points */
static char g_target[512];                      /* the payload file, read during a transfer */
static int g_saw_old, g_saw_new;
static pthread_mutex_t g_smu = PTHREAD_MUTEX_INITIALIZER;

static void send_all(int fd, const void *p, size_t n) {
    const uint8_t *b = p;
    while (n) {
        ssize_t w = send(fd, b, n, 0);
        if (w <= 0)
            return;
        b += w;
        n -= (size_t)w;
    }
}

static void head(int fd, int status, const char *what, size_t len, const char *extra) {
    char h[512];
    int k = snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s\r\n", status, what, len,
                     extra ? extra : "");
    send_all(fd, h, (size_t)k);
}

/* What the payload file holds while the new one is on its way: the old bytes, never a mix. */
static void note_target(void) {
    static uint8_t cur[NEW_LEN + 1];
    int fd = open(g_target, O_RDONLY);
    ssize_t r = fd >= 0 ? read(fd, cur, sizeof(cur)) : -1;
    if (fd >= 0)
        close(fd);
    pthread_mutex_lock(&g_smu);
    if (r == (ssize_t)OLD_LEN && !memcmp(cur, g_old, OLD_LEN))
        g_saw_old++;
    else if (r == (ssize_t)NEW_LEN && !memcmp(cur, g_good, NEW_LEN))
        g_saw_new++;
    pthread_mutex_unlock(&g_smu);
}

static void answer(int fd, const char *path) {
    char body[2048], extra[256];
    if (!strcmp(path, "/api/latest")) {
        int bl = snprintf(body, sizeof(body),
                          "{\"tag_name\":\"%s\",\"html_url\":\"https://github.com/felipebasurto/Lodestar-PS4/releases/tag/%s\","
                          "\"draft\":false,\"prerelease\":false,\"name\":\"Lodestar\",\"body\":\"Notes \\\"here\\\"\",\"assets\":["
                          "{\"name\":\"lodestar-ps4.bin\",\"size\":%d,\"browser_download_url\":\"http://127.0.0.1:%d%s\"},"
                          "{\"name\":\"lodestar-panel.pkg\",\"size\":%d,\"browser_download_url\":\"http://127.0.0.1:%d/dl/lodestar-panel.pkg\"}",
                          g_tag, g_tag, NEW_LEN, g_port, g_bin_path, PKG_LEN, g_port);
        if (!g_no_sums)
            bl += snprintf(body + bl, sizeof(body) - (size_t)bl,
                           ",{\"name\":\"SHA256SUMS\",\"size\":%d,\"browser_download_url\":\"http://127.0.0.1:%d/dl/SHA256SUMS\"}",
                           g_sums_len, g_port);
        bl += snprintf(body + bl, sizeof(body) - (size_t)bl, "]}");
        head(fd, 200, "OK", (size_t)bl, NULL);
        send_all(fd, body, (size_t)bl);
        return;
    }
    if (!strcmp(path, "/dl/SHA256SUMS")) {
        head(fd, 200, "OK", (size_t)g_sums_len, NULL);
        send_all(fd, g_sums, (size_t)g_sums_len);
        return;
    }
    if (!strcmp(path, "/dl/lodestar-panel.pkg")) {
        head(fd, 200, "OK", PKG_LEN, NULL);
        send_all(fd, g_pkg, PKG_LEN);
        return;
    }
    if (!strcmp(path, "/redir/lodestar-ps4.bin")) {
        snprintf(extra, sizeof(extra), "Location: http://127.0.0.1:%d/dl/lodestar-ps4.bin\r\n", g_port);
        head(fd, 302, "Found", 0, extra);
        return;
    }
    if (!strcmp(path, "/dl/lodestar-ps4.bin")) {
        note_target();
        if (g_mode == MODE_GOOD) {
            head(fd, 200, "OK", NEW_LEN, NULL);
            send_all(fd, g_good, NEW_LEN);
        } else if (g_mode == MODE_BAD) { /* the right size, other bytes */
            head(fd, 200, "OK", NEW_LEN, NULL);
            send_all(fd, g_bad, NEW_LEN);
        } else if (g_mode == MODE_CUT) { /* promises the whole file, sends a third, then closes */
            head(fd, 200, "OK", NEW_LEN, NULL);
            send_all(fd, g_good, NEW_LEN / 3);
        } else { /* MODE_SHORT: a complete answer of a file shorter than the release lists */
            head(fd, 200, "OK", NEW_LEN - 2000, NULL);
            send_all(fd, g_good, NEW_LEN - 2000);
        }
        return;
    }
    head(fd, 404, "Not Found", 0, NULL);
}

static void *conn_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    char req[1024] = "";
    size_t have = 0;
    while (have < sizeof(req) - 1) {
        ssize_t r = recv(fd, req + have, sizeof(req) - 1 - have, 0);
        if (r <= 0)
            break;
        have += (size_t)r;
        req[have] = 0;
        if (strstr(req, "\r\n\r\n"))
            break;
    }
    char path[256] = "/";
    if (!strncmp(req, "GET ", 4)) {
        const char *sp = strchr(req + 4, ' ');
        size_t l = sp ? (size_t)(sp - (req + 4)) : 0;
        if (l && l < sizeof(path)) {
            memcpy(path, req + 4, l);
            path[l] = 0;
        }
    }
    answer(fd, path);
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
    listen(g_listen, 16);
    pthread_t t;
    pthread_create(&t, NULL, accept_thread, NULL);
}

/* ---- files and steps ---- */

static char g_payload[600], g_part[640], g_install[600], g_pkg_path[640];
static char g_api[256], g_prefix[300], g_base[256];
static int g_pkg_queued, g_pkg_busy;

static void write_file(const char *path, const void *p, size_t n) {
    /* 0644, as update.c creates its files (fopen would be 0666) */
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "wb");
    if (f) {
        fwrite(p, 1, n, f);
        fclose(f);
    } else if (fd >= 0) {
        close(fd);
    }
}

static int file_is(const char *path, const void *want, size_t n) {
    uint8_t *cur = malloc(n + 1);
    if (!cur)
        return 0;
    FILE *f = fopen(path, "rb");
    size_t got = f ? fread(cur, 1, n + 1, f) : 0;
    if (f)
        fclose(f);
    int same = got == n && !memcmp(cur, want, n);
    free(cur);
    return same;
}

static int exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static ino_t inode(const char *path) {
    struct stat st;
    return stat(path, &st) ? 0 : st.st_ino;
}

/* A payload with the old file in place, and the release the server offers. */
static void scenario(int mode, int no_sums, const char *tag) {
    unlink(g_payload);
    unlink(g_part);
    write_file(g_payload, g_old, sizeof(g_old));
    g_mode = mode;
    g_no_sums = no_sums;
    snprintf(g_tag, sizeof(g_tag), "%s", tag);
    snprintf(g_bin_path, sizeof(g_bin_path), "/dl/lodestar-ps4.bin");
    pthread_mutex_lock(&g_smu);
    g_saw_old = g_saw_new = 0;
    pthread_mutex_unlock(&g_smu);
}

static void check_state(const char *want, const char *what) {
    buf_t b = {0};
    update_status_json(&b);
    buf_put(&b, "", 1); /* a NUL after the text, for strstr */
    char state[32] = "";
    jv_get_string(jv_of((const char *)b.data, b.len - 1), "state", state, sizeof(state));
    CHECK(!strcmp(state, want), "%s: state is %s, expected %s (%s)", what, state, want, (char *)b.data);
    buf_free(&b);
}

static int status_has(const char *needle) {
    buf_t b = {0};
    update_status_json(&b);
    buf_put(&b, "", 1);
    int found = strstr((char *)b.data, needle) != NULL;
    if (!found)
        printf("  status: %s\n", (char *)b.data);
    buf_free(&b);
    return found;
}

static int install_stub(const char *path) {
    snprintf(g_pkg_path, sizeof(g_pkg_path), "%s", path);
    if (g_pkg_busy)
        return -1;
    g_pkg_queued++;
    return 0;
}

int main(void) {
    /* UPDATE-3: a download never goes from https to http (http to http is the test server's) */
    CHECK(update_redirect_ok("https://github.com/a", "https://objects.githubusercontent.com/b"), "https to https is followed");
    CHECK(update_redirect_ok("http://127.0.0.1/a", "http://127.0.0.1/b"), "http to http is followed");
    CHECK(update_redirect_ok("http://127.0.0.1/a", "https://github.com/b"), "http to https is followed");
    CHECK(!update_redirect_ok("https://github.com/a", "http://evil.example/b"), "https to http is refused");
    CHECK(!update_redirect_ok("https://github.com/a", "ftp://x/b"), "a redirect to something that is not a web address is refused");

    make_fixtures();
    start_server();
    snprintf(g_base, sizeof(g_base), "http://127.0.0.1:%d", g_port);
    snprintf(g_api, sizeof(g_api), "%s/api/latest", g_base);
    snprintf(g_prefix, sizeof(g_prefix), "%s/", g_base); /* the release's assets: anywhere on this server */

    /* the test's folder: a payload directory and the panel app's install folder */
    const char *work = "build/test/update-work";
    mkdir("build", 0777);
    mkdir("build/test", 0777);
    mkdir(work, 0777);
    snprintf(g_payload, sizeof(g_payload), "%s/lodestar-ps4.bin", work);
    snprintf(g_part, sizeof(g_part), "%s.part", g_payload);
    snprintf(g_install, sizeof(g_install), "%s/install", work);
    mkdir(g_install, 0777);
    snprintf(g_target, sizeof(g_target), "%s", g_payload);

    char msg[384] = "";

    /* ---- the starts refuse before a release is checked, and leave nothing busy ---- */
    update_configure(g_payload, g_install, install_stub);
    CHECK(update_start_bin(msg, sizeof(msg)) < 0 && strstr(msg, "check"), "the bin cannot be installed before a check: %s", msg);
    CHECK(update_start_app(msg, sizeof(msg)) < 0 && strstr(msg, "check"),
          "a refused start does not leave the module busy (the next refusal says why, not 'already running'): %s", msg);

    /* ---- versions (UPDATE-1) ---- */
    int c = 99;
    CHECK(!update_version_cmp("Lodestar 3.1.1", "3.2.0-rc1", &c) && c < 0, "3.1.1 is below 3.2.0-rc1");
    CHECK(!update_version_cmp("3.2.0-rc1", "3.2.0", &c) && c < 0, "3.2.0-rc1 is below 3.2.0");
    CHECK(!update_version_cmp("v3.2.0", "Lodestar 3.2.0", &c) && c == 0, "v3.2.0 equals Lodestar 3.2.0");
    CHECK(!update_version_cmp("3.2.0", "3.2.0-rc1", &c) && c > 0, "3.2.0 is above 3.2.0-rc1");
    CHECK(!update_version_cmp("3.2.0-rc.10", "3.2.0-rc.9", &c) && c > 0, "rc.10 is above rc.9 (numbers compare as numbers)");
    CHECK(!update_version_cmp("3.2.0-alpha", "3.2.0-rc1", &c) && c < 0, "alpha is below rc1");
    CHECK(!update_version_cmp("3.10.0", "3.9.9", &c) && c > 0, "3.10.0 is above 3.9.9");
    CHECK(!update_version_cmp("3.1.1+build7", "3.1.1", &c) && c == 0, "build metadata does not change the order");
    CHECK(update_version_cmp("abc", "3.1.1", &c) < 0, "text is not a version");
    CHECK(update_version_cmp("3.1", "3.1.1", &c) < 0, "two numbers are not a version");
    CHECK(update_version_cmp("3.2.0-", "3.2.0", &c) < 0, "an empty prerelease is not a version");

    /* ---- the release and SHA256SUMS (UPDATE-2, UPDATE-3) ---- */
    const char *ok_json =
        "{\"tag_name\":\"v3.2.0\",\"html_url\":\"https://github.com/felipebasurto/Lodestar-PS4/releases/tag/v3.2.0\","
        "\"draft\":false,\"prerelease\":false,\"assets\":[{\"name\":\"lodestar-ps4.bin\",\"size\":42,"
        "\"browser_download_url\":\"https://github.com/felipebasurto/Lodestar-PS4/releases/download/v3.2.0/lodestar-ps4.bin\"},"
        "{\"name\":\"SHA256SUMS\",\"size\":7,\"browser_download_url\":\"https://github.com/felipebasurto/Lodestar-PS4/releases/download/v3.2.0/SHA256SUMS\"}]}";
    update_release_t rel;
    char err[256] = "";
    CHECK(!update_release_parse(ok_json, strlen(ok_json), UPDATE_DOWNLOAD_PREFIX, &rel, err, sizeof(err)), "a normal release parses: %s", err);
    CHECK(rel.has_bin && rel.has_sums && !rel.has_pkg, "the bin and the sums are found, no pkg");
    CHECK(rel.bin_size == 42 && !strcmp(rel.tag, "v3.2.0"), "the tag and the bin size are read");
    CHECK(!strcmp(rel.page, "https://github.com/felipebasurto/Lodestar-PS4/releases/tag/v3.2.0"), "the release page is kept");
    const char *draft_json = "{\"tag_name\":\"v9.0.0\",\"draft\":true,\"prerelease\":false,\"assets\":[]}";
    CHECK(update_release_parse(draft_json, strlen(draft_json), UPDATE_DOWNLOAD_PREFIX, &rel, err, sizeof(err)) < 0, "a draft is refused");
    const char *pre_json = "{\"tag_name\":\"v9.0.0-rc1\",\"draft\":false,\"prerelease\":true,\"assets\":[]}";
    CHECK(update_release_parse(pre_json, strlen(pre_json), UPDATE_DOWNLOAD_PREFIX, &rel, err, sizeof(err)) < 0, "a prerelease is refused");
    const char *far_json =
        "{\"tag_name\":\"v3.2.0\",\"draft\":false,\"prerelease\":false,\"assets\":[{\"name\":\"lodestar-ps4.bin\",\"size\":42,"
        "\"browser_download_url\":\"https://example.com/lodestar-ps4.bin\"}]}";
    CHECK(update_release_parse(far_json, strlen(far_json), UPDATE_DOWNLOAD_PREFIX, &rel, err, sizeof(err)) < 0,
          "an asset outside the release page is refused");
    const char *notag_json = "{\"draft\":false,\"prerelease\":false}";
    CHECK(update_release_parse(notag_json, strlen(notag_json), UPDATE_DOWNLOAD_PREFIX, &rel, err, sizeof(err)) < 0,
          "a release without a tag is refused");

    const char *sums = "aa112233445566778899aabbccddeeff00112233445566778899aabbccddeeff  lodestar-ps4.bin.old\r\n"
                       "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff *lodestar-ps4.bin\r\n";
    uint8_t got[32];
    CHECK(update_sums_find(sums, strlen(sums), "lodestar-ps4.bin", got) == 0, "the line with a * marker is found");
    CHECK(got[0] == 0x00 && got[1] == 0x11 && got[31] == 0xff, "the hash is decoded from hex (%02x %02x %02x)", got[0], got[1], got[31]);
    CHECK(update_sums_find(sums, strlen(sums), "lodestar-ps4", got) < 0, "a name is matched whole, not as a prefix");
    CHECK(update_sums_find(sums, strlen(sums), "lodestar-panel.pkg", got) < 0, "a name with no line is not found");

    /* ---- the commit is a rename (UPDATE-5) ---- */
    write_file(g_payload, g_old, sizeof(g_old));
    write_file(g_part, g_good, sizeof(g_good));
    ino_t before = inode(g_payload);
    CHECK(update_commit(g_part, g_payload) == 0, "the commit renames the new file in place");
    CHECK(file_is(g_payload, g_good, sizeof(g_good)), "the payload has the new bytes after the commit");
    CHECK(!exists(g_part), "no .part is left after the commit");
    CHECK(inode(g_payload) != before, "the commit replaces the file (a rename), it does not rewrite it");
    unlink(g_part);
    CHECK(update_commit(g_part, g_payload) < 0 && file_is(g_payload, g_good, sizeof(g_good)),
          "a commit with no new file leaves the payload as it was");

    /* ---- the check (UPDATE-2) ---- */
    /* Keep both scenarios meaningful when the build version changes. */
    char current_tag[32], newer_tag[32], expected_latest[64];
    unsigned major = 0;
    CHECK(sscanf(LODESTAR_VERSION, LODESTAR_PRODUCT " %u.", &major) == 1, "read the build's major version");
    snprintf(current_tag, sizeof(current_tag), "v%s", &LODESTAR_VERSION[sizeof(LODESTAR_PRODUCT)]);
    snprintf(newer_tag, sizeof(newer_tag), "v%u.0.0", major + 1);
    snprintf(expected_latest, sizeof(expected_latest), "\"latest\":\"%s\"", newer_tag + 1);
    scenario(MODE_GOOD, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "a newer release is checked: %s", msg);
    check_state("available", "a newer release");
    CHECK(status_has(expected_latest) && status_has("\"available\":true"), "the status names the release and offers its panel app");
    scenario(MODE_GOOD, 0, current_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "the same version is checked: %s", msg);
    check_state("current", "the same version");
    scenario(MODE_GOOD, 1, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) < 0 && strstr(msg, "SHA256SUMS"),
          "a release without checksums is not offered: %s", msg);
    check_state("error", "a release without checksums");

    /* ---- the payload file (UPDATE-4, UPDATE-5) ---- */
    scenario(MODE_GOOD, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before the good install");
    CHECK(update_bin_run(msg, sizeof(msg)) == 0, "the good file installs: %s", msg);
    CHECK(file_is(g_payload, g_good, sizeof(g_good)), "the payload is the new file");
    CHECK(!exists(g_part), "no .part after a good install");
    CHECK(g_saw_old >= 1 && g_saw_new == 0, "the old file stayed in place during the download (old %d, new %d)", g_saw_old, g_saw_new);
    check_state("updated", "after the good install");

    scenario(MODE_BAD, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before a mismatch");
    CHECK(update_bin_run(msg, sizeof(msg)) < 0 && strstr(msg, "checksum"), "a checksum mismatch is refused: %s", msg);
    CHECK(file_is(g_payload, g_old, sizeof(g_old)), "a checksum mismatch keeps the old file");
    CHECK(!exists(g_part), "a checksum mismatch removes its .part");
    check_state("error", "after a checksum mismatch");

    scenario(MODE_CUT, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before a cut download");
    CHECK(update_bin_run(msg, sizeof(msg)) < 0, "an interrupted download is refused: %s", msg);
    CHECK(file_is(g_payload, g_old, sizeof(g_old)), "an interrupted download keeps the old file");
    CHECK(!exists(g_part), "an interrupted download removes its .part");

    scenario(MODE_SHORT, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before a short file");
    CHECK(update_bin_run(msg, sizeof(msg)) < 0 && strstr(msg, "bytes"), "a short file is refused: %s", msg);
    CHECK(file_is(g_payload, g_old, sizeof(g_old)), "a short file keeps the old file");
    CHECK(!exists(g_part), "a short file removes its .part");

    /* the bin's address redirects: the redirect is followed, and its own body is not the file */
    scenario(MODE_GOOD, 0, newer_tag);
    snprintf(g_bin_path, sizeof(g_bin_path), "/redir/lodestar-ps4.bin");
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before a redirect");
    CHECK(update_bin_run(msg, sizeof(msg)) == 0, "a redirected download installs: %s", msg);
    CHECK(file_is(g_payload, g_good, sizeof(g_good)), "the redirected download holds the file's bytes only");

    /* the release lists no line for the bin: nothing changes */
    scenario(MODE_GOOD, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before a missing line");
    char saved_sums[512];
    int saved_len = g_sums_len;
    memcpy(saved_sums, g_sums, sizeof(saved_sums));
    g_sums_len = snprintf(g_sums, sizeof(g_sums), "%064d  lodestar-panel.pkg\n", 0);
    CHECK(update_bin_run(msg, sizeof(msg)) < 0 && strstr(msg, "lodestar-ps4.bin"), "SHA256SUMS without the bin is refused: %s", msg);
    CHECK(file_is(g_payload, g_old, sizeof(g_old)), "without a checksum line the old file stays");
    memcpy(g_sums, saved_sums, sizeof(saved_sums));
    g_sums_len = saved_len;

    /* ---- the panel app's pkg goes to the installer, once (UPDATE-6) ---- */
    scenario(MODE_GOOD, 0, newer_tag);
    CHECK(update_check_run(g_api, g_prefix, msg, sizeof(msg)) == 0, "check before the pkg");
    char pkg_file[700];
    snprintf(pkg_file, sizeof(pkg_file), "%s/lodestar-panel.pkg", g_install);
    g_pkg_busy = 1;
    CHECK(update_app_run(msg, sizeof(msg)) < 0, "a busy installer is reported: %s", msg);
    CHECK(!exists(pkg_file) && g_pkg_queued == 0, "a busy installer leaves no pkg behind");
    g_pkg_busy = 0;
    CHECK(update_app_run(msg, sizeof(msg)) == 0, "the panel app is handed to the installer: %s", msg);
    CHECK(g_pkg_queued == 1 && !strcmp(g_pkg_path, pkg_file), "the installer gets lodestar-panel.pkg in the install folder");
    CHECK(file_is(g_pkg_path, g_pkg, sizeof(g_pkg)), "the pkg has the release's bytes");
    CHECK(status_has("\"state\":\"queued\""), "the status says the pkg is queued");

    /* ---- where the payload's file is (UPDATE-4) ---- */
    update_configure("/data/GoldHEN/payloads/Lodestar-PS4.elf", g_install, install_stub);
    CHECK(status_has("\"target\":\"/data/payloads/lodestar-ps4.bin\"") && status_has("\"target_known\":false"),
          "an ELF payload means the default file is replaced");
    update_configure("/mnt/usb0/payloads/lodestar-ps4.bin", g_install, install_stub);
    CHECK(status_has("\"target\":\"/mnt/usb0/payloads/lodestar-ps4.bin\"") && status_has("\"target_known\":true"),
          "the .bin next to the running payload is the one replaced");

    printf("update: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
