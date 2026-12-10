/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Updates from GitHub releases (specs/updates.md). Every request is a GET of the release
 * page's API or of an asset of the release; no other data leaves the console. */
#include "update.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "crypto.h"
#include "https.h"
#include "json.h"
#include "lang.h"
#include "mem.h"
#include "web.h"

#define UPDATE_MIN_BYTES 4096
#define UPDATE_JSON_MAX (256u << 10)  /* GitHub's answer for one release */
#define UPDATE_SUMS_MAX (64u << 10)   /* SHA256SUMS of the release */
#define UPDATE_REDIRECTS 5
#define UPDATE_MSG_MAX 384
#define UPDATE_URL_MAX 512
#define UPDATE_PATH_MAX 512
#define UPDATE_MB (1u << 20)

enum { KIND_BIN, KIND_PKG };
enum { ST_IDLE, ST_CHECKING, ST_CURRENT, ST_AVAILABLE, ST_ERROR, ST_INSTALLING, ST_UPDATED };
enum { APP_IDLE, APP_INSTALLING, APP_QUEUED, APP_ERROR };

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_busy;                         /* a check or an install runs on its thread */
static int g_state = ST_IDLE;
static char g_message[UPDATE_MSG_MAX];     /* why the last step failed */
static update_release_t g_rel;             /* the release of the last check */
static uint64_t g_done, g_total;           /* bytes of the file being downloaded */
static int g_app = APP_IDLE;
static char g_app_message[UPDATE_MSG_MAX];
static char g_target[UPDATE_PATH_MAX] = UPDATE_DEFAULT_BIN;
static int g_target_known;
static char g_install_dir[UPDATE_PATH_MAX];
static int (*g_install_pkg)(const char *path);

/* ---- versions ---- */

typedef struct {
    long long num[3];
    char pre[64];                          /* the prerelease: "rc1", "rc.2"; "" for a release */
} ver_t;

static int digits_num(const char **p, long long *out) {
    const char *s = *p;
    long long v = 0;
    int k = 0;
    while (isdigit((unsigned char)*s)) {
        if (++k > 9)
            return -1;
        v = v * 10 + (*s++ - '0');
    }
    if (!k)
        return -1;
    *out = v;
    *p = s;
    return 0;
}

static int ver_parse(const char *s, ver_t *v) {
    const char *p = s;
    memset(v, 0, sizeof(*v));
    if (!strncmp(p, "Lodestar ", 9))
        p += 9;
    if (*p == 'v' || *p == 'V')
        p++;
    for (int i = 0; i < 3; i++) {
        if (digits_num(&p, &v->num[i]))
            return -1;
        if (i < 2 && *p++ != '.')
            return -1;
    }
    if (*p == '-') {
        p++;
        size_t k = 0;
        while (*p && *p != '+') {
            char c = *p++;
            if (!isalnum((unsigned char)c) && c != '.' && c != '-')
                return -1;
            if (k + 1 >= sizeof(v->pre))
                return -1;
            v->pre[k++] = c;
        }
        if (!k)
            return -1;
        v->pre[k] = 0;
    }
    if (*p == '+') {
        for (p++; *p; p++)
            if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-')
                return -1;
    }
    return *p ? -1 : 0;
}

static int all_digits(const char *s, size_t n) {
    if (!n)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!isdigit((unsigned char)s[i]))
            return 0;
    return 1;
}

/* One dot-separated identifier of a prerelease: numbers compare as numbers, below text. */
static int ident_cmp(const char *a, size_t al, const char *b, size_t bl) {
    int an = all_digits(a, al), bn = all_digits(b, bl);
    if (an && bn) {
        while (al > 1 && *a == '0')
            a++, al--;
        while (bl > 1 && *b == '0')
            b++, bl--;
        if (al != bl)
            return al < bl ? -1 : 1;
        int c = memcmp(a, b, al);
        return c < 0 ? -1 : c > 0;
    }
    if (an)
        return -1;
    if (bn)
        return 1;
    size_t m = al < bl ? al : bl;
    int c = memcmp(a, b, m);
    if (c)
        return c < 0 ? -1 : 1;
    return al == bl ? 0 : (al < bl ? -1 : 1);
}

/* Semver order of prereleases: "" (a release) is above any prerelease. */
static int pre_cmp(const char *a, const char *b) {
    if (!*a && !*b)
        return 0;
    if (!*a)
        return 1;
    if (!*b)
        return -1;
    for (;;) {
        size_t al = strcspn(a, "."), bl = strcspn(b, ".");
        int c = ident_cmp(a, al, b, bl);
        if (c)
            return c;
        if (a[al] == '.' && b[bl] == '.') {
            a += al + 1;
            b += bl + 1;
            continue;
        }
        if (a[al] == b[bl])
            return 0;
        return a[al] == '\0' ? -1 : 1;
    }
}

int update_version_cmp(const char *a, const char *b, int *cmp) {
    ver_t va, vb;
    if (ver_parse(a, &va) || ver_parse(b, &vb))
        return -1;
    int c = 0;
    for (int i = 0; i < 3 && !c; i++)
        c = va.num[i] < vb.num[i] ? -1 : va.num[i] > vb.num[i];
    if (!c)
        c = pre_cmp(va.pre, vb.pre);
    *cmp = c;
    return 0;
}

/* ---- the release's JSON and SHA256SUMS ---- */

static int json_flag(jv_t obj, const char *key) {
    jv_t v;
    if (jv_get(obj, key, &v))
        return 0;
    while (v.n && isspace((unsigned char)v.p[0])) {
        v.p++;
        v.n--;
    }
    return v.n >= 4 && !memcmp(v.p, "true", 4);
}

/* The string member key as a URL: a raw value that fits out (quotes included). */
static int json_url(jv_t obj, const char *key, char *out, size_t n) {
    jv_t v;
    if (jv_get(obj, key, &v) || v.n + 1 > n)
        return -1;
    return jv_string(v, out, n) ? -1 : 0;
}

int update_release_parse(const char *json, size_t len, const char *dl_prefix, update_release_t *out, char *err, size_t n) {
    memset(out, 0, sizeof(*out));
    jv_t root = jv_of(json, len), assets, cur, el;
    if (json_flag(root, "draft") || json_flag(root, "prerelease")) {
        snprintf(err, n, "%s", TR("the latest release is a draft or a prerelease", "la última versión es un borrador o una preversión"));
        return -1;
    }
    if (json_url(root, "tag_name", out->tag, sizeof(out->tag)) || !out->tag[0]) {
        snprintf(err, n, "%s", TR("the release has no version", "la versión no tiene número"));
        return -1;
    }
    /* the release page only opens on GitHub: a link from anywhere else is left out */
    if (json_url(root, "html_url", out->page, sizeof(out->page)) || strncmp(out->page, "https://github.com/", 19))
        out->page[0] = 0;
    if (jv_get(root, "assets", &assets))
        return 0;
    cur = assets;
    while (!jv_array_next(&cur, &el)) {
        char name[96], url[UPDATE_URL_MAX];
        if (json_url(el, "name", name, sizeof(name)))
            continue;
        int mine = !strcmp(name, UPDATE_BIN_NAME) || !strcmp(name, UPDATE_PKG_NAME) || !strcmp(name, UPDATE_SUMS_NAME);
        if (!mine)
            continue;
        if (json_url(el, "browser_download_url", url, sizeof(url)) || strncmp(url, dl_prefix, strlen(dl_prefix)) ||
            strstr(url, "..")) {
            snprintf(err, n, "%s", TR("a file of the release is not on its download page", "un archivo de la versión no está en su página de descargas"));
            return -1;
        }
        uint64_t size = (uint64_t)jv_get_int(el, "size", 0);
        if (!strcmp(name, UPDATE_BIN_NAME) && !out->has_bin) {
            snprintf(out->bin_url, sizeof(out->bin_url), "%s", url);
            out->bin_size = size;
            out->has_bin = 1;
        } else if (!strcmp(name, UPDATE_PKG_NAME) && !out->has_pkg) {
            snprintf(out->pkg_url, sizeof(out->pkg_url), "%s", url);
            out->pkg_size = size;
            out->has_pkg = 1;
        } else if (!strcmp(name, UPDATE_SUMS_NAME) && !out->has_sums) {
            snprintf(out->sums_url, sizeof(out->sums_url), "%s", url);
            out->has_sums = 1;
        }
    }
    return 0;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int update_sums_find(const char *text, size_t len, const char *name, uint8_t out[32]) {
    size_t nl = strlen(name), i = 0;
    while (i < len) {
        size_t e = i;
        while (e < len && text[e] != '\n')
            e++;
        size_t le = e;
        if (le > i && text[le - 1] == '\r')
            le--;
        /* "<64 hex>  name" or "<64 hex> *name" */
        if (le - i == 66 + nl && text[i + 64] == ' ' && (text[i + 65] == ' ' || text[i + 65] == '*') &&
            !memcmp(text + i + 66, name, nl)) {
            int bad = 0;
            for (int k = 0; k < 32 && !bad; k++) {
                int hi = hexval(text[i + 2 * k]), lo = hexval(text[i + 2 * k + 1]);
                if (hi < 0 || lo < 0)
                    bad = 1;
                else
                    out[k] = (uint8_t)(hi * 16 + lo);
            }
            if (!bad)
                return 0;
        }
        i = e + 1;
    }
    return -1;
}

/* ---- files ---- */

int update_file_sha256(const char *path, uint8_t out[32], uint64_t *size) {
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    uint8_t buf[8192];
    sha256_ctx c;
    sha256_init(&c);
    uint64_t total = 0;
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) {
        sha256_update(&c, buf, (size_t)r);
        total += (uint64_t)r;
    }
    close(fd);
    if (r < 0)
        return -1;
    sha256_final(&c, out);
    if (size)
        *size = total;
    return 0;
}

int update_commit(const char *tmp, const char *dst) {
    int fd = open(tmp, O_RDONLY);
    if (fd < 0)
        return -1;
    int rc = fsync(fd);
    close(fd);
    if (rc || rename(tmp, dst))
        return -1;
    /* the rename itself must survive a power cut: sync the directory it went into */
    char dir[UPDATE_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", dst);
    char *slash = strrchr(dir, '/');
    if (!slash)
        snprintf(dir, sizeof(dir), ".");
    else if (slash == dir)
        slash[1] = 0; /* "/name": the root */
    else
        *slash = 0;
    int d = open(dir, O_RDONLY);
    if (d >= 0) {
        fsync(d);
        close(d);
    }
    return 0;
}

static int magic_ok(const char *path, int kind) {
    uint8_t m[4] = {0};
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    ssize_t r = read(fd, m, sizeof(m));
    close(fd);
    if (r < 2)
        return 0;
    if (kind == KIND_BIN) /* the loader's first bytes, as main.c finds the payload */
        return m[0] == 'U' && m[1] == 'H';
    return r == 4 && m[0] == 0x7f && m[1] == 'C' && m[2] == 'N' && m[3] == 'T'; /* a pkg */
}

/* ---- HTTP: GETs that follow redirects, into a sink ---- */

static void progress_set(uint64_t done) {
    pthread_mutex_lock(&g_mu);
    g_done = done;
    pthread_mutex_unlock(&g_mu);
}

typedef struct {
    FILE *f;
    uint64_t bytes;
    uint64_t logged;  /* the last megabyte written to the log */
} file_sink_t;

static int file_sink(void *ctx, const uint8_t *d, size_t len) {
    file_sink_t *s = ctx;
    if (fwrite(d, 1, len, s->f) != len)
        return 1;
    s->bytes += len;
    progress_set(s->bytes);
    if (s->bytes / UPDATE_MB != s->logged / UPDATE_MB) {
        s->logged = s->bytes;
        printf("[update] downloaded %llu MB\n", (unsigned long long)(s->bytes / UPDATE_MB));
    }
    return 0;
}

/* A redirect's own body is not the file: it is dropped before the next request. */
static void file_reset(void *ctx) {
    file_sink_t *s = ctx;
    rewind(s->f);
    if (ftruncate(fileno(s->f), 0))
        s->bytes = UINT64_MAX; /* the size check fails the download */
    else
        s->bytes = 0;
    s->logged = 0;
    progress_set(0);
}

typedef struct {
    uint8_t *buf;
    size_t len, cap;
} mem_sink_t;

static int mem_sink(void *ctx, const uint8_t *d, size_t len) {
    mem_sink_t *s = ctx;
    if (len > s->cap - s->len)
        return 1;
    memcpy(s->buf + s->len, d, len);
    s->len += len;
    return 0;
}

static void mem_reset(void *ctx) {
    ((mem_sink_t *)ctx)->len = 0;
}

int update_redirect_ok(const char *from, const char *to) {
    if (!strncmp(to, "https://", 8))
        return 1;
    return strncmp(from, "https://", 8) && !strncmp(to, "http://", 7);
}

/* GET url, following its redirects; the body of the last answer goes to sink. url is updated
 * to the last address. 0 when an answer arrived (status tells which), -1 otherwise. */
static int get_follow(char *url, size_t un, http_sink_t sink, void *ctx, void (*reset)(void *), int *status, char *err, size_t n) {
    for (int hop = 0; hop <= UPDATE_REDIRECTS; hop++) {
        http_req_t q;
        memset(&q, 0, sizeof(q));
        q.method = "GET";
        q.url = url;
        q.sink = sink;
        q.sink_ctx = ctx;
        http_resp_t r;
        memset(&r, 0, sizeof(r));
        if (http_request(&q, &r, err, n)) {
            http_resp_free(&r);
            return -1;
        }
        *status = r.status;
        char next[sizeof(r.location)] = "";
        int redirect = r.status / 100 == 3 && r.location[0];
        if (redirect)
            snprintf(next, sizeof(next), "%s", r.location);
        http_resp_free(&r);
        if (!redirect)
            return 0;
        if (!update_redirect_ok(url, next)) {
            snprintf(err, n, "%s", TR("a redirect to an address that is not allowed", "una redirección a una dirección no permitida"));
            return -1;
        }
        snprintf(url, un, "%s", next);
        if (reset)
            reset(ctx);
    }
    snprintf(err, n, "%s", TR("too many redirects", "demasiadas redirecciones"));
    return -1;
}

/* A small text file of the release (its SHA256SUMS). */
static int fetch_text(const char *url, uint8_t *buf, size_t cap, size_t *len, char *err, size_t n) {
    mem_sink_t s = {buf, 0, cap};
    char u[UPDATE_URL_MAX];
    int status = 0;
    snprintf(u, sizeof(u), "%s", url);
    if (get_follow(u, sizeof(u), mem_sink, &s, mem_reset, &status, err, n))
        return -1;
    if (status != 200) {
        snprintf(err, n, TR("GitHub answered %d", "GitHub respondió %d"), status);
        return -1;
    }
    *len = s.len;
    return 0;
}

/* Downloads url to dst.part, checks its size, its kind, and its SHA-256, and only then
 * renames it over dst. On any failure dst is left as it was, and the .part file is removed. */
static int install_file(const char *url, uint64_t want_size, const uint8_t want[32], int kind, const char *dst, char *err, size_t n) {
    char part[UPDATE_PATH_MAX + 8], u[UPDATE_URL_MAX];
    snprintf(part, sizeof(part), "%s.part", dst);
    snprintf(u, sizeof(u), "%s", url);
    unlink(part);
    /* created 0644, not fopen's 0666: the file is world-readable, never world-writable */
    int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!f) {
        if (fd >= 0)
            close(fd);
        snprintf(err, n, TR("could not write the new file (%s)", "no se pudo escribir el archivo nuevo (%s)"), strerror(errno));
        return -1;
    }
    file_sink_t s = {f, 0, 0};
    int status = 0;
    int rc = get_follow(u, sizeof(u), file_sink, &s, file_reset, &status, err, n);
    if (!rc && status != 200) {
        snprintf(err, n, TR("the server answered %d", "el servidor respondió %d"), status);
        rc = -1;
    }
    if (!rc && (fflush(f) || fsync(fileno(f)))) {
        snprintf(err, n, "%s", TR("the disk did not keep the file", "el disco no guardó el archivo"));
        rc = -1;
    }
    if (fclose(f) && !rc) {
        snprintf(err, n, "%s", TR("the disk did not keep the file", "el disco no guardó el archivo"));
        rc = -1;
    }
    if (!rc && want_size && s.bytes != want_size) {
        snprintf(err, n, TR("the download is %llu bytes; the release has %llu",
                            "la descarga tiene %llu bytes; la versión tiene %llu"),
                 (unsigned long long)s.bytes, (unsigned long long)want_size);
        rc = -1;
    }
    if (!rc && (s.bytes < UPDATE_MIN_BYTES || !magic_ok(part, kind))) {
        snprintf(err, n, "%s", TR("the download is not a Lodestar file", "la descarga no es un archivo de Lodestar"));
        rc = -1;
    }
    uint8_t got[32];
    if (!rc && (update_file_sha256(part, got, NULL) || memcmp(got, want, sizeof(got)))) {
        snprintf(err, n, "%s", TR("the checksum does not match SHA256SUMS", "la suma no coincide con SHA256SUMS"));
        rc = -1;
    }
    if (!rc && update_commit(part, dst)) {
        snprintf(err, n, TR("could not put the new file in place (%s)", "no se pudo poner el archivo nuevo (%s)"), strerror(errno));
        rc = -1;
    }
    if (rc) {
        unlink(part);
        printf("[update] not installed: %s\n", err);
    }
    return rc;
}

/* ---- the state the panel shows ---- */

static void set_state(int state, const char *msg) {
    pthread_mutex_lock(&g_mu);
    g_state = state;
    snprintf(g_message, sizeof(g_message), "%s", msg ? msg : "");
    pthread_mutex_unlock(&g_mu);
}

static void set_app(int state, const char *msg) {
    pthread_mutex_lock(&g_mu);
    g_app = state;
    snprintf(g_app_message, sizeof(g_app_message), "%s", msg ? msg : "");
    pthread_mutex_unlock(&g_mu);
}

/* 1 when the step may start on the release checked last. */
static int ready_for(int kind) {
    pthread_mutex_lock(&g_mu);
    int ok;
    if (kind == KIND_BIN)
        ok = g_state == ST_AVAILABLE && g_rel.has_bin && g_rel.has_sums;
    else
        ok = (g_state == ST_AVAILABLE || g_state == ST_UPDATED) && g_rel.has_pkg && g_rel.has_sums;
    pthread_mutex_unlock(&g_mu);
    return ok;
}

void update_configure(const char *running, const char *install_dir, int (*install_pkg)(const char *path)) {
    char target[UPDATE_PATH_MAX];
    int known = 0;
    size_t l = running ? strlen(running) : 0;
    const char *slash = running ? strrchr(running, '/') : NULL;
    /* the new file goes next to the one this payload was loaded from */
    if (l > 4 && !strcmp(running + l - 4, ".bin") && slash) {
        /* the directory part of running ("" for "/name.bin", which gives "/lodestar-ps4.bin") */
        snprintf(target, sizeof(target), "%.*s/%s", (int)(slash - running), running, UPDATE_BIN_NAME);
        known = 1;
    } else
        snprintf(target, sizeof(target), "%s", UPDATE_DEFAULT_BIN);
    pthread_mutex_lock(&g_mu);
    snprintf(g_target, sizeof(g_target), "%s", target);
    g_target_known = known;
    snprintf(g_install_dir, sizeof(g_install_dir), "%s", install_dir ? install_dir : "");
    g_install_pkg = install_pkg;
    pthread_mutex_unlock(&g_mu);
    printf("[update] the payload file is %s (%s)\n", target, known ? "found" : "not known: the default is used");
}

/* ---- the steps ---- */

int update_check_run(const char *api_url, const char *dl_prefix, char *msg, size_t n) {
    set_state(ST_CHECKING, "");
    printf("[update] checking for a newer release\n");
    char err[256] = "";
    uint8_t *buf = mem_alloc(UPDATE_JSON_MAX);
    update_release_t rel;
    size_t len = 0;
    int rc = -1;
    if (!buf)
        snprintf(err, sizeof(err), "%s", TR("no memory for the check", "no hay memoria para la comprobación"));
    else if (!fetch_text(api_url, buf, UPDATE_JSON_MAX, &len, err, sizeof(err)))
        rc = update_release_parse((const char *)buf, len, dl_prefix, &rel, err, sizeof(err));
    mem_free(buf);
    int cmp = 0;
    if (!rc && update_version_cmp(LODESTAR_VERSION, rel.tag, &cmp)) {
        snprintf(err, sizeof(err), "%s", TR("the release's version is not a version number", "el número de versión de la release no es válido"));
        rc = -1;
    }
    if (!rc && cmp < 0 && (!rel.has_bin || !rel.has_sums)) {
        snprintf(err, sizeof(err), TR("the release has no %s or %s, so it cannot be checked", "la versión no tiene %s ni %s, así que no se puede comprobar"),
                 UPDATE_BIN_NAME, UPDATE_SUMS_NAME);
        rc = -1;
    }
    if (rc) {
        set_state(ST_ERROR, err);
        printf("[update] check failed: %s\n", err);
        snprintf(msg, n, "%s", err);
        return -1;
    }
    pthread_mutex_lock(&g_mu);
    g_rel = rel;
    pthread_mutex_unlock(&g_mu);
    if (cmp < 0) {
        set_state(ST_AVAILABLE, "");
        printf("[update] %s is available (running %s)\n", rel.tag, LODESTAR_VERSION);
    } else {
        set_state(ST_CURRENT, "");
        printf("[update] up to date (running %s, latest %s)\n", LODESTAR_VERSION, rel.tag);
    }
    msg[0] = 0;
    return 0;
}

/* The SHA-256 the release lists for name. 0 when found, -1 with err otherwise. */
static int release_sha(const char *sums_url, const char *name, uint8_t sha[32], char *err, size_t n) {
    uint8_t *buf = mem_alloc(UPDATE_SUMS_MAX);
    size_t len = 0;
    int rc = -1;
    if (!buf)
        snprintf(err, n, "%s", TR("no memory for the checksums", "no hay memoria para las sumas"));
    else if (!fetch_text(sums_url, buf, UPDATE_SUMS_MAX, &len, err, n)) {
        if (update_sums_find((const char *)buf, len, name, sha))
            snprintf(err, n, TR("SHA256SUMS has no line for %s", "SHA256SUMS no tiene línea para %s"), name);
        else
            rc = 0;
    }
    mem_free(buf);
    return rc;
}

int update_bin_run(char *msg, size_t n) {
    if (!ready_for(KIND_BIN)) {
        snprintf(msg, n, "%s", TR("check for updates first", "busca actualizaciones primero"));
        return -1;
    }
    pthread_mutex_lock(&g_mu);
    update_release_t rel = g_rel;
    char target[UPDATE_PATH_MAX];
    snprintf(target, sizeof(target), "%s", g_target);
    g_done = 0;
    g_total = rel.bin_size;
    pthread_mutex_unlock(&g_mu);
    set_state(ST_INSTALLING, "");
    printf("[update] downloading %s of %s to %s\n", UPDATE_BIN_NAME, rel.tag, target);

    char err[256] = "";
    uint8_t sha[32] = {0};
    int rc = release_sha(rel.sums_url, UPDATE_BIN_NAME, sha, err, sizeof(err));
    if (!rc)
        rc = install_file(rel.bin_url, rel.bin_size, sha, KIND_BIN, target, err, sizeof(err));
    if (rc) {
        char m[UPDATE_MSG_MAX];
        snprintf(m, sizeof(m), TR("Not updated: %s. The current file was kept.", "No se actualizó: %s. Se mantuvo el archivo actual."), err);
        set_state(ST_ERROR, m);
        snprintf(msg, n, "%s", m);
        return -1;
    }
    set_state(ST_UPDATED, "");
    printf("[update] %s installed at %s: restart the console or reload the payload to use it\n", rel.tag, target);
    msg[0] = 0;
    return 0;
}

int update_app_run(char *msg, size_t n) {
    if (!ready_for(KIND_PKG)) {
        snprintf(msg, n, "%s", TR("check for updates first", "busca actualizaciones primero"));
        return -1;
    }
    pthread_mutex_lock(&g_mu);
    update_release_t rel = g_rel;
    char dir[UPDATE_PATH_MAX], dst[UPDATE_PATH_MAX + 32];
    snprintf(dir, sizeof(dir), "%s", g_install_dir);
    int (*install)(const char *) = g_install_pkg;
    g_done = 0;
    g_total = rel.pkg_size;
    pthread_mutex_unlock(&g_mu);
    set_app(APP_INSTALLING, "");
    snprintf(dst, sizeof(dst), "%s/%s", dir, UPDATE_PKG_NAME);

    char err[256] = "";
    uint8_t sha[32] = {0};
    int rc = -1;
    if (!install || !dir[0])
        snprintf(err, sizeof(err), "%s", TR("the installer is not ready", "el instalador no está listo"));
    else
        rc = release_sha(rel.sums_url, UPDATE_PKG_NAME, sha, err, sizeof(err));
    if (!rc) {
        mkdir(dir, 0777);
        rc = install_file(rel.pkg_url, rel.pkg_size, sha, KIND_PKG, dst, err, sizeof(err));
    }
    if (!rc && install(dst)) {
        unlink(dst);
        rc = -1;
        snprintf(err, sizeof(err), "%s", TR("the installer is busy with another pkg: try again later", "el instalador está ocupado con otro pkg: inténtalo más tarde"));
    }
    if (rc) {
        char m[UPDATE_MSG_MAX];
        snprintf(m, sizeof(m), TR("Not installed: %s.", "No se instaló: %s."), err);
        set_app(APP_ERROR, m);
        snprintf(msg, n, "%s", m);
        printf("[update] panel app: %s\n", m);
        return -1;
    }
    set_app(APP_QUEUED, TR("Queued for the console's installer. It starts when the console is ready (see the log).",
                           "En cola para el instalador de la consola. Empieza cuando la consola esté lista (mira el log)."));
    printf("[update] panel app of %s queued for install: %s\n", rel.tag, dst);
    msg[0] = 0;
    return 0;
}

/* ---- threads, one job at a time ---- */

static void job_done(void) {
    pthread_mutex_lock(&g_mu);
    g_busy = 0;
    pthread_mutex_unlock(&g_mu);
}

static void *check_thread(void *arg) {
    (void)arg;
    char msg[UPDATE_MSG_MAX];
    update_check_run(UPDATE_API_URL, UPDATE_DOWNLOAD_PREFIX, msg, sizeof(msg));
    job_done();
    return NULL;
}

static void *bin_thread(void *arg) {
    (void)arg;
    char msg[UPDATE_MSG_MAX];
    update_bin_run(msg, sizeof(msg));
    job_done();
    return NULL;
}

static void *app_thread(void *arg) {
    (void)arg;
    char msg[UPDATE_MSG_MAX];
    update_app_run(msg, sizeof(msg));
    job_done();
    return NULL;
}

/* kind: KIND_BIN, KIND_PKG, or -1 for the check (which needs no release). */
static int start_job(void *(*fn)(void *), int kind, char *msg, size_t n) {
    pthread_mutex_lock(&g_mu);
    int busy = g_busy;
    if (!busy)
        g_busy = 1;
    pthread_mutex_unlock(&g_mu);
    if (busy) {
        snprintf(msg, n, "%s", TR("an update step is already running", "ya hay un paso de la actualización en marcha"));
        return -1;
    }
    if (kind >= 0 && !ready_for(kind)) {
        job_done();
        snprintf(msg, n, "%s", TR("check for updates first", "busca actualizaciones primero"));
        return -1;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, fn, NULL)) {
        job_done();
        snprintf(msg, n, "%s", TR("could not start the update", "no se pudo iniciar la actualización"));
        return -1;
    }
    pthread_detach(th);
    msg[0] = 0;
    return 0;
}

int update_start_check(char *msg, size_t n) {
    return start_job(check_thread, -1, msg, n);
}

int update_start_bin(char *msg, size_t n) {
    return start_job(bin_thread, KIND_BIN, msg, n);
}

int update_start_app(char *msg, size_t n) {
    return start_job(app_thread, KIND_PKG, msg, n);
}

/* ---- GET /api/update ---- */

static const char *state_name(int s) {
    switch (s) {
    case ST_CHECKING: return "checking";
    case ST_CURRENT: return "current";
    case ST_AVAILABLE: return "available";
    case ST_ERROR: return "error";
    case ST_INSTALLING: return "installing";
    case ST_UPDATED: return "updated";
    default: return "idle";
    }
}

static const char *app_name(int s) {
    switch (s) {
    case APP_INSTALLING: return "installing";
    case APP_QUEUED: return "queued";
    case APP_ERROR: return "error";
    default: return "idle";
    }
}

/* A JSON string's content (no quotes): what the panel shows, never markup. */
static void put_json(buf_t *b, const char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            buf_put(b, "\\", 1);
            buf_put(b, s, 1);
        } else if (c < 0x20)
            buf_put(b, " ", 1);
        else
            buf_put(b, s, 1);
    }
}

void update_status_json(buf_t *out) {
    pthread_mutex_lock(&g_mu);
    const char *latest = g_rel.tag[0] == 'v' ? g_rel.tag + 1 : g_rel.tag;
    int offered = (g_state == ST_AVAILABLE || g_state == ST_UPDATED) && g_rel.has_pkg;
    buf_printf(out, "{\"version\":\"%s\",\"state\":\"%s\",\"latest\":\"", LODESTAR_VERSION, state_name(g_state));
    put_json(out, g_state == ST_IDLE ? "" : latest);
    buf_put(out, "\",\"release_url\":\"", 17);
    put_json(out, g_rel.page);
    buf_put(out, "\",\"message\":\"", 13);
    put_json(out, g_message);
    buf_printf(out, "\",\"progress\":{\"done\":%llu,\"total\":%llu},", (unsigned long long)g_done, (unsigned long long)g_total);
    buf_put(out, "\"target\":\"", 10);
    put_json(out, g_target);
    buf_printf(out, "\",\"target_known\":%s,", g_target_known ? "true" : "false");
    buf_printf(out, "\"app\":{\"available\":%s,\"state\":\"%s\",\"message\":\"", offered ? "true" : "false", app_name(g_app));
    put_json(out, g_app_message);
    buf_put(out, "\"}}", 3);
    pthread_mutex_unlock(&g_mu);
}
