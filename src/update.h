/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Updates from GitHub releases (specs/updates.md, UPDATE-*). Nothing here runs on its own: a
 * check starts when the panel asks for one, and the payload file or the panel app is replaced
 * only after its SHA-256 matches the release's SHA256SUMS. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "build.h"

#define UPDATE_API_URL "https://api.github.com/repos/felipebasurto/Lodestar-PS4/releases/latest"
#define UPDATE_DOWNLOAD_PREFIX "https://github.com/felipebasurto/Lodestar-PS4/releases/download/"
#define UPDATE_BIN_NAME "lodestar-ps4.bin"
#define UPDATE_PKG_NAME "lodestar-panel.pkg"
#define UPDATE_SUMS_NAME "SHA256SUMS"
/* Used when the running payload's file is not known (it is the ELF, or none was found). */
#define UPDATE_DEFAULT_BIN "/data/payloads/lodestar-ps4.bin"

/* Compares two versions: "Lodestar 3.1.1", "3.2.0-rc1", "v3.2.0" (a prerelease is below its
 * release, as semver orders them). *cmp is -1, 0 or 1 for a < b, a == b, a > b. -1 when
 * either is not a version. */
int update_version_cmp(const char *a, const char *b, int *cmp);

typedef struct {
    char tag[64];                    /* tag_name, e.g. v3.2.0 */
    char page[512];                  /* html_url: the release notes */
    char bin_url[512], sums_url[512], pkg_url[512];
    uint64_t bin_size, pkg_size;     /* from the asset list (0 when not given) */
    int has_bin, has_sums, has_pkg;
} update_release_t;

/* Reads GitHub's answer for the latest release. -1 when it is a draft or a prerelease, has
 * no tag, or an asset URL is not under dl_prefix; err says why. Only the three assets
 * Lodestar uses are kept. */
int update_release_parse(const char *json, size_t len, const char *dl_prefix, update_release_t *out, char *err, size_t n);

/* The SHA-256 of file name in SHA256SUMS text ("<64 hex>  name" or "<64 hex> *name" lines).
 * 0 when found, -1 when the name has no line. */
int update_sums_find(const char *text, size_t len, const char *name, uint8_t out[32]);

/* Whether a download at from may be redirected to to: an https address to another https one,
 * or an http one to http (the test server). Never https to http (UPDATE-3). 1 when allowed,
 * 0 otherwise (also when to is not a web address). */
int update_redirect_ok(const char *from, const char *to);

/* SHA-256 and size of a file. -1 on error. */
int update_file_sha256(const char *path, uint8_t out[32], uint64_t *size);

/* Makes tmp the file at dst: fsync of tmp, rename over dst, fsync of the directory. Either dst
 * keeps its old content or it has the new one: there is no moment with neither. 0 on success. */
int update_commit(const char *tmp, const char *dst);

/* Configures the update module at start. running: the payload file this process was loaded
 * from, or NULL (an ELF or unknown: the default .bin is used, and the status says so).
 * install_dir: where the panel app's pkg is written before the installer takes it.
 * install_pkg: hands a verified pkg to the system's installer; 0 when queued, -1 when the
 * installer is busy with another pkg. */
void update_configure(const char *running, const char *install_dir, int (*install_pkg)(const char *path));

/* Checks the release at api_url (dl_prefix: where its assets must be) and remembers it for
 * update_bin_run / update_app_run. The status says what it found. 0 on success. */
int update_check_run(const char *api_url, const char *dl_prefix, char *msg, size_t n);
/* Installs lodestar-ps4.bin of the checked release over the running payload's file. */
int update_bin_run(char *msg, size_t n);
/* Downloads the checked release's panel app and hands it to the installer. */
int update_app_run(char *msg, size_t n);

/* Start the same work on a thread, from the panel (one at a time). 0 when started; -1 with
 * msg when another job runs or the work cannot start yet. */
int update_start_check(char *msg, size_t n);
int update_start_bin(char *msg, size_t n);
int update_start_app(char *msg, size_t n);

/* GET /api/update: the state of the last check and of the installs. Makes no network request. */
void update_status_json(buf_t *out);
