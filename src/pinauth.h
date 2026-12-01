/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Optional per-run PIN authentication shared by the panel and the links relay. */
#pragma once

#include <stddef.h>

#define PANEL_PIN_DIGITS 6
#define PANEL_SESSION_HEX 32

/* Enables/disables protection. pin is exactly PANEL_PIN_DIGITS ASCII digits and is copied;
 * the session token is kept only in memory and rotates when protection is enabled anew or
 * the PIN changes. Passing NULL/invalid pin disables protection (fail closed). */
void panel_pin_configure(int enabled, const char *pin);
int panel_pin_required(void);
/* Exact constant-time comparisons. Neither function logs nor exposes the secret. */
int panel_pin_check(const char *pin);
int panel_pin_cookie_ok(const char *cookie_header);
/* Copies the current session token (PANEL_SESSION_HEX lowercase hex chars) when enabled. */
int panel_pin_session(char *out, size_t n);
