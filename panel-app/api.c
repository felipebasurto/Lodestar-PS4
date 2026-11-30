/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "api.h"
#include "clock.h"
#include "../src/json.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#if !defined(__has_include) || __has_include(<sys/ioctl.h>)
#include <sys/ioctl.h>
#endif
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifdef PANEL_HOST_TEST
extern int panel_host_api_port(void);
#define API_CONNECT_PORT panel_host_api_port()
#else
#define API_CONNECT_PORT API_PORT
#endif

static int64_t now_ms(void) { return panel_mono_ms(); }

static int32_t g_user; /* 0: none; set once, before the request threads */

void api_set_user(int32_t user) { g_user = user > 0xFF ? user : 0; }

static int stopped(const int *stop) {
    return stop && __atomic_load_n(stop, __ATOMIC_ACQUIRE);
}

static int set_nonblocking(int fd) {
#if defined(PANEL_PS4)
    int nb = 1;
    if (setsockopt(fd, SOL_SOCKET, 0x1200, &nb, sizeof(nb)) == 0)
        return 1;
#endif
#ifdef FIONBIO
    int one = 1;
    if (ioctl(fd, FIONBIO, &one) == 0)
        return 1;
#endif
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0)
        return 1;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) == 0)
        return 1;
    return 0;
}

static int wait_io(int fd, short events, int64_t until, const int *stop) {
    struct pollfd p = {.fd = fd, .events = events};
    int64_t left;
    while (!stopped(stop) && (left = until - now_ms()) > 0) {
        int slice = (stop && left > 50) ? 50 : (int)left;
        int n = poll(&p, 1, slice);
        if (n > 0)
            return !stopped(stop) && (p.revents & (events | POLLHUP | POLLERR));
        if (n == 0) {
            if (!stop)
                return 0;
            continue;
        }
        if (errno != EINTR)
            break;
    }
    return 0;
}

static int send_all(int fd, const char *p, size_t size, int64_t until, const int *stop) {
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
    while (size && wait_io(fd, POLLOUT, until, stop)) {
        ssize_t n = send(fd, p, size, flags);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (n <= 0)
            break;
        p += n;
        size -= (size_t)n;
    }
    return size == 0;
}

static ssize_t receive(int fd, char *buf, size_t size, int64_t until, const int *stop) {
    while (wait_io(fd, POLLIN, until, stop)) {
        ssize_t n = recv(fd, buf, size, 0);
        if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            return n;
    }
    return -1;
}

response api_exchange_ex(int fd, const char *path, const char *form, size_t limit, int timeout_ms, const int *stop) {
    if (stopped(stop))
        return (response){0};
    int64_t until = now_ms() + timeout_ms;
    char header[2048];
    size_t form_size = form ? strlen(form) : 0;
    char user[32] = "";
    if (g_user)
        snprintf(user, sizeof(user), "X-Lodestar-User: %08x\r\n", (unsigned)g_user);
    int len = snprintf(header, sizeof(header),
                       "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n"
                       "%s%sContent-Length: %zu\r\n\r\n",
                       form ? "POST" : "GET", path, API_CONNECT_PORT,
                       form ? "X-Lodestar: 1\r\nContent-Type: application/x-www-form-urlencoded\r\n" : "",
                       user, form_size);
    if (len < 0 || (size_t)len >= sizeof(header) || !send_all(fd, header, (size_t)len, until, stop) ||
        (form_size && !send_all(fd, form, form_size, until, stop)))
        return (response){0};

    size_t used = 0;
    char *start = NULL;
    while (!start && used < sizeof(header) - 1) {
        ssize_t n = receive(fd, header + used, sizeof(header) - 1 - used, until, stop);
        if (n <= 0)
            return (response){0};
        used += (size_t)n;
        header[used] = 0;
        start = strstr(header, "\r\n\r\n");
    }
    int status;
    if (!start || sscanf(header, "HTTP/1.%*1[01] %3d", &status) != 1 || status < 100 || status > 599)
        return (response){0};
    long long length = -1;
    const char *first_nl = strchr(header, '\n');
    for (const char *p = first_nl ? first_nl + 1 : start; p < start;) {
        if (!strncasecmp(p, "Transfer-Encoding:", 18))
            return (response){0};
        if (!strncasecmp(p, "Content-Length:", 15)) {
            const char *v = p + 15;
            while (*v == ' ' || *v == '\t')
                v++;
            if (length != -1 || *v < '0' || *v > '9')
                return (response){0};
            char *end;
            errno = 0;
            length = strtoll(v, &end, 10);
            while (*end == ' ' || *end == '\t')
                end++;
            if (errno || *end != '\r')
                return (response){0};
        }
        const char *nl = strchr(p, '\n');
        if (!nl)
            break;
        p = nl + 1;
    }
    if (length < 0 || (unsigned long long)length > limit)
        return (response){0};
    start += 4;
    size_t have = used - (size_t)(start - header);
    if (have > (size_t)length)
        return (response){0};
    char *body = malloc((size_t)length + 1);
    if (!body)
        return (response){0};
    memcpy(body, start, have);
    while (have < (size_t)length) {
        ssize_t n = receive(fd, body + have, (size_t)length - have, until, stop);
        if (n <= 0) {
            free(body);
            return (response){0};
        }
        have += (size_t)n;
    }
    body[have] = 0;
    return (response){.status = status, .size = have, .body = body};
}

response api_exchange(int fd, const char *path, const char *form, size_t limit, int timeout_ms) {
    return api_exchange_ex(fd, path, form, limit, timeout_ms, NULL);
}

response api_request_ex(const char *path, const char *form, size_t limit, int timeout_ms, const int *stop) {
    if (stopped(stop))
        return (response){0};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return (response){.err_stage = API_ERR_SOCKET, .err_no = errno};
#ifdef SO_NOSIGPIPE
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
#endif
    struct timeval tv = {.tv_sec = 0, .tv_usec = 100000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in loopback;
    memset(&loopback, 0, sizeof(loopback));
    loopback.sin_family = AF_INET;
    loopback.sin_port = htons((uint16_t)API_CONNECT_PORT);
    loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    response res = {0};
    int nonblock = set_nonblocking(fd);
    int rc = connect(fd, (struct sockaddr *)&loopback, sizeof(loopback));
    int conn_err = rc < 0 ? errno : 0;
    if (rc < 0 && nonblock && (conn_err == EINPROGRESS || conn_err == EWOULDBLOCK)) {
        if (wait_io(fd, POLLOUT, now_ms() + 1000, stop)) {
            int error = 0;
            socklen_t len = sizeof(error);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0) {
                rc = 0;
                conn_err = 0;
            } else {
                rc = -1;
                conn_err = error ? error : errno;
            }
        } else {
            rc = -1;
            conn_err = ETIMEDOUT;
        }
    }
    if (!rc && !stopped(stop)) {
        res = api_exchange_ex(fd, path, form, limit, timeout_ms, stop);
        if (!res.status) {
            res.err_stage = API_ERR_EXCHANGE;
            res.err_no = errno;
        }
    } else if (rc < 0) {
        res.err_stage = API_ERR_CONNECT;
        res.err_no = conn_err;
    }
    close(fd);
    return res;
}

response api_request(const char *path, const char *form, size_t limit, int timeout_ms) {
    return api_request_ex(path, form, limit, timeout_ms, NULL);
}

static int object(const response *res, int status, jv_t *root) {
    if (res->status != status || res->size < 2 || res->body[0] != '{' ||
        res->body[res->size - 1] != '}' || memchr(res->body, 0, res->size))
        return -1;
    *root = jv_of(res->body, res->size);
    return 0;
}

static int boolean(jv_t obj, const char *key, int fallback) {
    jv_t v;
    if (!jv_get(obj, key, &v)) {
        if (v.n == 4 && !memcmp(v.p, "true", 4))
            return 1;
        if (v.n == 5 && !memcmp(v.p, "false", 5))
            return 0;
    }
    return fallback;
}

static int valid_id(const char *id) {
    if (strlen(id) != 9)
        return 0;
    for (size_t i = 0; i < 9; ++i)
        if ((id[i] < 'A' || id[i] > 'Z') && (id[i] < '0' || id[i] > '9'))
            return 0;
    return 1;
}

static enum game_state parse_state(const char *value) {
    const char *names[] = {"", "ready", "restart", "running", "removed",
                           "offline", "internal", "pending", "duplicate"};
    for (int i = READY; i <= DUPLICATE; i++)
        if (!strcmp(value, names[i]))
            return (enum game_state)i;
    return UNKNOWN;
}

static void parse_activity_obj(jv_t root, activity_info *out) {
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    jv_t act;
    if (jv_get(root, "activity", &act))
        return;
    jv_get_string(act, "phase", out->phase, sizeof(out->phase));
    out->busy = boolean(act, "busy", out->phase[0] != 0);
    if (out->phase[0] != 0)
        out->busy = 1;
    jv_get_string(act, "drive", out->drive, sizeof(out->drive));
    jv_get_string(act, "title", out->title, sizeof(out->title));
    out->done = (int)jv_get_int(act, "done", 0);
    out->total = (int)jv_get_int(act, "total", 0);
    out->group = (int)jv_get_int(act, "group", 0);
    out->groups = (int)jv_get_int(act, "groups", 0);
}

static void parse_coexist_obj(jv_t root, coexist_info *out) {
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    jv_t cx;
    if (jv_get(root, "coexist", &cx))
        return;
    out->ps4mount_installed = boolean(cx, "ps4mount_installed", 0);
    out->ps4mount_autorun = boolean(cx, "ps4mount_autorun", 0);
    out->coexist_ack = boolean(cx, "coexist_ack", 0);
    out->auto_register_blocked = boolean(cx, "auto_register_blocked", 0);
    out->can_ack = boolean(cx, "can_ack",
                           out->auto_register_blocked && out->ps4mount_installed && !out->ps4mount_autorun && !out->coexist_ack);
    jv_get_string(cx, "detected", out->detected, sizeof(out->detected));
    if (!out->detected[0] && (out->ps4mount_installed || out->ps4mount_autorun))
        snprintf(out->detected, sizeof(out->detected), "PS4Mount");
}

static void parse_latest_notice(jv_t root, int64_t *ts, char *text, size_t cap) {
    if (ts)
        *ts = 0;
    if (text && cap)
        text[0] = 0;
    jv_t list, first;
    if (!jv_get(root, "notices", &list) && !jv_array_next(&list, &first)) {
        if (ts)
            *ts = (int64_t)jv_get_int(first, "ts", 0);
        if (text && cap)
            jv_get_string(first, "text", text, cap);
    }
}

int api_latest_notice(const response *res, int64_t *ts, char *text, size_t cap) {
    jv_t root;
    if (object(res, 200, &root))
        return -1;
    parse_latest_notice(root, ts, text, cap);
    return 0;
}

int api_library(const response *res, library *out) {
    jv_t root, games, drives, row;
    if (object(res, 200, &root) || jv_get(root, "games", &games) || games.n < 2 ||
        games.p[0] != '[' || games.p[games.n - 1] != ']')
        return -1;
    /* Reset the accumulators so a caller can reuse a struct without zeroing it first. */
    out->count = 0;
    out->drive_count = 0;
    out->overflow = 0;
    char lang[8];
    jv_get_string(root, "lang", lang, sizeof(lang));
    out->spanish = !strcmp(lang, "es");
    out->setup = boolean(root, "setup", 0);
    out->db_corrupt = boolean(root, "db_corrupt", 0);
    jv_get_string(root, "db_corrupt_reason", out->db_corrupt_reason, sizeof(out->db_corrupt_reason));
    jv_get_string(root, "version", out->version, sizeof(out->version));
    parse_activity_obj(root, &out->activity);
    parse_coexist_obj(root, &out->coexist);
    parse_latest_notice(root, &out->notice_ts, out->notice_text, sizeof(out->notice_text));

    if (!jv_get(root, "drives", &drives)) {
        for (; out->drive_count < DRIVE_LIMIT && !jv_array_next(&drives, &row); out->drive_count++) {
            drive *d = &out->drives[out->drive_count];
            jv_get_string(row, "label", d->label, sizeof(d->label));
            d->free_bytes = jv_get_int(row, "free", 0);
        }
    }
    while (!jv_array_next(&games, &row)) {
        if (out->count == GAME_LIMIT) {
            out->overflow = 1;
            break;
        }
        game *g = &out->games[out->count];
        char state[24], id[24];
        jv_get_string(row, "title_id", id, sizeof(id));
        if (!valid_id(id))
            continue;
        memcpy(g->id, id, sizeof(g->id));
        jv_get_string(row, "state", state, sizeof(state));
        g->state = parse_state(state);
        jv_get_string(row, "name", g->name, sizeof(g->name));
        jv_get_string(row, "source", g->source, sizeof(g->source));
        jv_get_string(row, "storage", g->storage, sizeof(g->storage));
        jv_get_string(row, "version", g->version, sizeof(g->version));
        jv_get_string(row, "system_ver", g->firmware, sizeof(g->firmware));
        jv_get_string(row, "update_issue", g->issue, sizeof(g->issue));
        g->bytes = jv_get_int(row, "size", 0);
        g->dlc = jv_get_int(row, "dlc", 0);
        g->in_place = boolean(row, "in_place", 1);
        g->restore_pending = boolean(row, "restore_pending", 0);
        out->count++;
    }
    return 0;
}

int api_settings(const response *res, settings *out) {
    jv_t root;
    char mode[24], lang[8];
    if (object(res, 200, &root) || jv_get_string(root, "dlc_mode", mode, sizeof(mode)) ||
        jv_get_string(root, "lang", lang, sizeof(lang)))
        return -1;
    int batch_size = (int)jv_get_int(root, "batch_size", 5);
    *out = (settings){
        .organize = boolean(root, "organize", 0),
        .internal = boolean(root, "internal", 0),
        .dlc_big = boolean(root, "dlc_big", 0),
        .dlc_mode = !strcmp(mode, "internal") ? 1 : !strcmp(mode, "off") ? 2 : 0,
        .language = !strcmp(lang, "en") ? 1 : !strcmp(lang, "es") ? 2 : 0,
        .autorun = boolean(root, "autorun", 0),
        .klog = boolean(root, "klog", 0),
        .batch = boolean(root, "batch", 0),
        .batch_size = batch_size >= 1 && batch_size <= 50 ? batch_size : 5,
        .restored_count = (int)jv_get_int(root, "restored_count", 0),
    };
    return 0;
}

int api_result(const response *res, char *message, size_t size) {
    jv_t root;
    if (!object(res, 400, &root)) {
        jv_get_string(root, "error", message, size);
        return -1;
    }
    if (object(res, 200, &root) || !boolean(root, "ok", 0))
        return -1;
    jv_get_string(root, "message", message, size);
    return 0;
}

int api_scan_active(const response *res) {
    jv_t root, activity;
    char phase[24];
    if (object(res, 200, &root) || jv_get(root, "activity", &activity) ||
        jv_get_string(activity, "phase", phase, sizeof(phase)))
        return -1;
    return *phase != 0;
}

int api_status(const response *res, activity_info *act, coexist_info *cx, int *db_corrupt,
               char *db_reason, size_t db_reason_cap) {
    jv_t root, activity;
    if (object(res, 200, &root) || jv_get(root, "activity", &activity))
        return -1;
    parse_activity_obj(root, act);
    parse_coexist_obj(root, cx);
    if (db_corrupt)
        *db_corrupt = boolean(root, "db_corrupt", 0);
    if (db_reason && db_reason_cap) {
        db_reason[0] = 0;
        jv_get_string(root, "db_corrupt_reason", db_reason, db_reason_cap);
    }
    return 0;
}

int api_downloads(const response *res, downloads *out) {
    jv_t root, jobs, job, row;
    if (object(res, 200, &root) || jv_get(root, "jobs", &jobs) || jv_get(root, "job", &job))
        return -1;
    out->configured = boolean(root, "configured", 0);
    out->active = boolean(job, "busy", 0);
    jv_get_string(job, "name", out->name, sizeof(out->name));
    jv_get_string(job, "phase", out->phase, sizeof(out->phase));
    jv_get_string(root, "result", out->message, sizeof(out->message));
    out->done = jv_get_int(job, "done", 0);
    out->total = jv_get_int(job, "total", 0);
    for (out->count = 0; out->count < DOWNLOAD_LIMIT && !jv_array_next(&jobs, &row); out->count++) {
        download *item = &out->jobs[out->count];
        jv_get_string(row, "name", item->name, sizeof(item->name));
        jv_get_string(row, "state", item->state, sizeof(item->state));
        jv_get_string(row, "error", item->error, sizeof(item->error));
    }
    return 0;
}

int api_destinations(const response *res, destinations *out) {
    jv_t root, list, row;
    if (object(res, 200, &root) || jv_get(root, "dests", &list))
        return -1;
    out->count = 0;
    while (out->count < DRIVE_LIMIT && !jv_array_next(&list, &row)) {
        char id[32];
        jv_get_string(row, "id", id, sizeof(id));
        size_t n = strlen(id);
        if (strcmp(id, "internal") && (n < 4 || n > 5 || strncmp(id, "usb", 3) ||
                                       strspn(id + 3, "0123456789") != n - 3))
            continue;
        memcpy(out->items[out->count].id, id, n + 1);
        jv_get_string(row, "label", out->items[out->count].label, sizeof(out->items[out->count].label));
        out->count++;
    }
    return 0;
}

int api_log(const response *res, char *out, size_t cap) {
    if (!out || !cap)
        return -1;
    out[0] = 0;
    jv_t root;
    if (object(res, 200, &root) || jv_get_string(root, "log", out, cap))
        return -1;
    return 0;
}
