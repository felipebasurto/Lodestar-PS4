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
/* Exact constant-time comparisons. Neither function logs nor exposes the secret.
 * panel_pin_check is throttled: after PANEL_PIN_FAIL_LIMIT wrong PINs inside a
 * PANEL_PIN_FAIL_WINDOW seconds window every comparison fails (even a correct one)
 * until the window ends, so online guessing stays out of reach. A correct PIN inside
 * budget, or any reconfiguration, resets the counter. The cookie check is not throttled. */
#define PANEL_PIN_FAIL_LIMIT 5
#define PANEL_PIN_FAIL_WINDOW 60
int panel_pin_check(const char *pin);
int panel_pin_cookie_ok(const char *cookie_header);
/* Copies the current session token (PANEL_SESSION_HEX lowercase hex chars) when enabled. */
int panel_pin_session(char *out, size_t n);
#ifdef PANEL_PIN_HOST_TEST
/* Replaces the throttle's monotonic clock for host tests (NULL restores it). */
void panel_pin_test_clock(long (*now)(void));
#endif
