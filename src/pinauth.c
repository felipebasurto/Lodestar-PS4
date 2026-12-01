/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Optional per-run PIN authentication shared by the panel and the links relay. */
#include "pinauth.h"

#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <stdlib.h>

static pthread_mutex_t g_pin_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_enabled;
static char g_pin[PANEL_PIN_DIGITS + 1];
static char g_session[PANEL_SESSION_HEX + 1];

static int pin_digits(const char *pin) {
    if (!pin)
        return 0;
    for (int i = 0; i < PANEL_PIN_DIGITS; i++)
        if (pin[i] < '0' || pin[i] > '9')
            return 0;
    return pin[PANEL_PIN_DIGITS] == 0;
}

static void random_hex(char *out, size_t hex) {
    uint8_t b[64];
    size_t bytes = hex / 2;
    if (bytes > sizeof(b))
        bytes = sizeof(b);
    arc4random_buf(b, bytes);
    /* as in the TLS client: mix the clock in case the operating system's source gave nothing */
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    for (size_t i = 0; i < sizeof(ts) && i < bytes; i++)
        b[i] ^= ((const uint8_t *)&ts)[i];
    static const char hexv[] = "0123456789abcdef";
    for (size_t i = 0; i < hex; i++)
        out[i] = hexv[(b[i / 2] >> ((i & 1) ? 0 : 4)) & 15];
    out[hex] = 0;
    memset(b, 0, sizeof(b));
}

void panel_pin_configure(int enabled, const char *pin) {
    pthread_mutex_lock(&g_pin_mu);
    int valid = enabled && pin_digits(pin);
    if (valid && g_enabled && !strcmp(g_pin, pin)) {
        pthread_mutex_unlock(&g_pin_mu);
        return;
    }
    if (valid) {
        memcpy(g_pin, pin, PANEL_PIN_DIGITS + 1);
        random_hex(g_session, PANEL_SESSION_HEX);
        g_enabled = 1;
    } else {
        memset(g_pin, 0, sizeof(g_pin));
        memset(g_session, 0, sizeof(g_session));
        g_enabled = 0;
    }
    pthread_mutex_unlock(&g_pin_mu);
}

int panel_pin_required(void) {
    pthread_mutex_lock(&g_pin_mu);
    int on = g_enabled;
    pthread_mutex_unlock(&g_pin_mu);
    return on;
}

static int ct_equal(const char *a, const char *b, size_t n) {
    unsigned diff = 0;
    for (size_t i = 0; i < n; i++)
        diff |= (unsigned)((unsigned char)a[i] ^ (unsigned char)b[i]);
    return diff == 0;
}

int panel_pin_check(const char *pin) {
    if (!pin || strlen(pin) != PANEL_PIN_DIGITS)
        return 0;
    pthread_mutex_lock(&g_pin_mu);
    int ok = g_enabled && pin_digits(g_pin) && ct_equal(pin, g_pin, PANEL_PIN_DIGITS);
    pthread_mutex_unlock(&g_pin_mu);
    return ok;
}

/* The exact lodestar_session value in a Cookie header. Duplicate cookies fail closed. */
int panel_pin_cookie_ok(const char *cookie) {
    if (!cookie)
        return 0;
    static const char name[] = "lodestar_session";
    char value[PANEL_SESSION_HEX + 1];
    int seen = 0, duplicate = 0;
    for (const char *p = cookie; *p;) {
        while (*p == ' ' || *p == '\t')
            p++;
        const char *end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t'))
            len--;
        if (len > sizeof(name) - 1 + 1 && !strncmp(p, name, sizeof(name) - 1) && p[sizeof(name) - 1] == '=') {
            const char *v = p + sizeof(name);
            size_t vl = len - sizeof(name);
            if (seen)
                duplicate = 1;
            else if (vl == PANEL_SESSION_HEX && vl < sizeof(value)) {
                memcpy(value, v, vl);
                value[vl] = 0;
                seen = 1;
            } else
                seen = -1;
        }
        if (!end)
            break;
        p = end + 1;
    }
    if (!seen || seen < 0 || duplicate)
        return 0;
    pthread_mutex_lock(&g_pin_mu);
    int ok = g_enabled && ct_equal(value, g_session, PANEL_SESSION_HEX);
    pthread_mutex_unlock(&g_pin_mu);
    memset(value, 0, sizeof(value));
    return ok;
}

int panel_pin_session(char *out, size_t n) {
    if (!out || n <= PANEL_SESSION_HEX)
        return -1;
    pthread_mutex_lock(&g_pin_mu);
    int ok = g_enabled;
    if (ok)
        memcpy(out, g_session, PANEL_SESSION_HEX + 1);
    pthread_mutex_unlock(&g_pin_mu);
    return ok ? 0 : -1;
}
