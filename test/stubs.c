/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * The app_* calls of the web panel, recorded instead of done, for the host tests. */
#include <stdio.h>
#include <string.h>

#include "links.h"
#include "stubs.h"
#include "web.h"

char g_stub_call[64], g_stub_arg[4096];
int g_stub_calls;
int g_stub_games_pad;
unsigned char g_stub_check_first, g_stub_check_last;
const char *g_stub_games_json;
const char *g_stub_config_json;
const char *g_stub_dests_json;
const char *g_stub_links_json;
const uint8_t *g_stub_icon_bytes;
size_t g_stub_icon_len;

static int record(const char *call, const char *arg, char *msg, size_t cap) {
    snprintf(g_stub_call, sizeof(g_stub_call), "%s", call);
    snprintf(g_stub_arg, sizeof(g_stub_arg), "%s", arg ? arg : "(null)");
    g_stub_calls++;
    snprintf(msg, cap, "done \"%s\"", call);
    return 0;
}

void app_games_json(buf_t *out) {
    if (g_stub_games_json) {
        buf_put(out, g_stub_games_json, strlen(g_stub_games_json));
        return;
    }
    buf_printf(out, "{\"version\":\"test\",\"games\":[],\"pad\":\"");
    for (int i = 0; i < g_stub_games_pad; i++)
        buf_put(out, "x", 1);
    buf_printf(out, "\"}");
}
int app_add(const char *tid, char *msg, size_t cap) { return record("add", tid, msg, cap); }
int app_remove(const char *tid, char *msg, size_t cap) { return record("remove", tid, msg, cap); }
void app_rescan(void) {
    char m[8];
    record("rescan", NULL, m, sizeof(m));
}
void app_rescan_hard(void) {
    char m[8];
    record("rescan-hard", NULL, m, sizeof(m));
}
uint32_t stub_announced_user;

void app_user_announced(uint32_t user) { stub_announced_user = user; }

void app_panel_close(void) {
}

void app_stop(void) {
    char m[8];
    record("stop", NULL, m, sizeof(m));
}
int app_restore(const char *tids, char *msg, size_t cap) { return record("restore", tids, msg, cap); }
const char *g_stub_forget_error;
int app_restored_forget(char *msg, size_t cap) {
    record("forget", NULL, msg, cap);
    if (!g_stub_forget_error)
        return 0;
    snprintf(msg, cap, "%s", g_stub_forget_error);
    return -1;
}
void app_config_json(buf_t *out) {
    const char *s = g_stub_config_json ? g_stub_config_json : "{\"batch\":true}";
    buf_put(out, s, strlen(s));
}
int app_config_set(const char *body, char *msg, size_t cap) { return record("config", body, msg, cap); }
int app_icon(const char *tid, buf_t *out) {
    char m[8];
    record("icon", tid, m, sizeof(m));
    if (g_stub_icon_bytes && g_stub_icon_len)
        buf_put(out, g_stub_icon_bytes, g_stub_icon_len);
    else
        buf_put(out, "PNG", 3);
    return 0;
}
int app_pic(const char *tid, buf_t *out) {
    char m[8];
    record("pic", tid, m, sizeof(m));
    buf_put(out, "PNG", 3);
    return 0;
}
void app_check(const void *data, size_t len, uint64_t size, buf_t *out) {
    char arg[64], m[8];
    const uint8_t *bytes = data;
    g_stub_check_first = len ? bytes[0] : 0;
    g_stub_check_last = len ? bytes[len - 1] : 0;
    snprintf(arg, sizeof(arg), "%zu %llu", len, (unsigned long long)size);
    record("check", arg, m, sizeof(m));
    buf_printf(out, "{\"ok\":true}");
}
int app_upload(int fd, const char *query, const void *pre, size_t pre_len, uint64_t length, char *msg, size_t cap) {
    (void)fd, (void)pre, (void)pre_len, (void)length;
    record("upload", query, msg, cap);
    return -1; /* refused: the panel answers with msg */
}
void app_uploads_json(buf_t *out) { buf_printf(out, "{\"state\":\"idle\"}"); }
void app_dests_json(buf_t *out) {
    const char *s = g_stub_dests_json ? g_stub_dests_json : "{\"dests\":[]}";
    buf_put(out, s, strlen(s));
}
void app_storage_json(buf_t *out) { buf_printf(out, "{\"free\":1,\"total\":2,\"games\":0,\"items\":[]}"); }

void links_status_json(buf_t *out) {
    const char *s = g_stub_links_json ? g_stub_links_json : "{\"configured\":true,\"jobs\":[]}";
    buf_put(out, s, strlen(s));
}
int links_add(const char *text, const char *dest, const char *password, char *msg, size_t n) {
    char arg[4096];
    snprintf(arg, sizeof(arg), "%s|%zu|%.40s|%s", dest, strlen(text), text, password ? password : "");
    return record("links_add", arg, msg, n);
}
int links_cancel(int id, char *msg, size_t n) {
    char arg[16];
    snprintf(arg, sizeof(arg), "%d", id);
    return record("links_cancel", arg, msg, n);
}
int links_retry(int id, const char *password, char *msg, size_t n) {
    char arg[160];
    snprintf(arg, sizeof(arg), "%d|%s", id, password ? password : "");
    return record("links_retry", arg, msg, n);
}

/* update.c is not linked into the web tests (its own test covers it): the routes record their
 * calls, the state reads as idle. */
int update_start_check(char *msg, size_t cap) { return record("update-check", "", msg, cap); }
int update_start_bin(char *msg, size_t cap) { return record("update-bin", "", msg, cap); }
int update_start_app(char *msg, size_t cap) { return record("update-app", "", msg, cap); }
void update_status_json(buf_t *out) { buf_printf(out, "{\"state\":\"idle\"}"); }
