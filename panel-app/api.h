/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stddef.h>
#include <stdint.h>

enum { GAME_LIMIT = 4096, DRIVE_LIMIT = 16 };
enum game_state { UNKNOWN, READY, RESTART, RUNNING, REMOVED, OFFLINE, INTERNAL, PENDING, DUPLICATE };

typedef struct {
    char id[10], name[192], source[384], storage[48], version[24], firmware[24], issue[160];
    enum game_state state;
    long long bytes, dlc;
    int in_place, restore_pending;
} game;

typedef struct {
    char label[48];
    long long free_bytes;
} drive;

typedef struct {
    int busy, done, total, group, groups;
    char phase[24], drive[64], title[128];
} activity_info;

typedef struct {
    int ps4mount_installed, ps4mount_autorun, coexist_ack, can_ack, auto_register_blocked;
    char detected[32];
} coexist_info;

typedef struct {
    int count, drive_count, spanish, setup, overflow, db_corrupt;
    char version[48], db_corrupt_reason[160];
    int64_t notice_ts;
    char notice_text[256];
    activity_info activity;
    coexist_info coexist;
    drive drives[DRIVE_LIMIT];
    game games[GAME_LIMIT];
} library;

typedef struct {
    int organize, internal, dlc_mode, dlc_big, language, autorun, batch, batch_size, klog, restored_count;
} settings;

enum { API_ERR_NONE = 0, API_ERR_SOCKET = 1, API_ERR_CONNECT = 2, API_ERR_EXCHANGE = 3 };

typedef struct {
    int status;
    size_t size;
    char *body;
    int err_stage;
    int err_no;
} response;

enum { API_PORT = 8780 };
/* The signed-in user the app got from the system; sent with every later request so the
 * payload can install add-ons for it (REG-6). Call before the request threads start. */
void api_set_user(int32_t user);
/* fd is an already connected stream. It stays owned by the caller. */
response api_exchange(int fd, const char *path, const char *form, size_t limit, int timeout_ms);
response api_exchange_ex(int fd, const char *path, const char *form, size_t limit, int timeout_ms, const int *stop);
response api_request(const char *path, const char *form, size_t limit, int timeout_ms);
response api_request_ex(const char *path, const char *form, size_t limit, int timeout_ms, const int *stop);
int api_library(const response *res, library *out);
int api_settings(const response *res, settings *out);
int api_result(const response *res, char *message, size_t size);
int api_scan_active(const response *res);
int api_status(const response *res, activity_info *act, coexist_info *cx, int *db_corrupt,
               char *db_reason, size_t db_reason_cap);
int api_latest_notice(const response *res, int64_t *ts, char *text, size_t cap);

enum { DOWNLOAD_LIMIT = 32 };

typedef struct {
    char name[128], state[16], error[160];
} download;

typedef struct {
    int configured, count, active;
    char name[128], phase[24], message[160];
    long long done, total;
    download jobs[DOWNLOAD_LIMIT];
} downloads;

typedef struct {
    int count;
    struct { char id[16], label[48]; } items[DRIVE_LIMIT];
} destinations;

enum { LOG_TEXT_LIMIT = 16384 };

int api_downloads(const response *res, downloads *out);
int api_destinations(const response *res, destinations *out);
int api_log(const response *res, char *out, size_t cap);
