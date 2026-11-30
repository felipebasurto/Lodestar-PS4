/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * License-only add-ons (P4N-34): the system's install writes only the license. */
#ifndef DLCLIC_H
#define DLCLIC_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 1 when the idx of a license prefix (build_license() in build.c has the layout) lists the
 * add-on of this content ID: its prefix is the content ID's, and an entry holds its label. */
static inline int lic_idx_lists(const uint8_t *idx, size_t len, const char *content_id) {
    if (!idx || len < 0x20 || strlen(content_id) <= 20 || memcmp(idx, "ridx", 4) || memcmp(idx + 9, content_id, 19))
        return 0;
    uint32_t count = idx[4] | (uint32_t)idx[5] << 8 | (uint32_t)idx[6] << 16 | (uint32_t)idx[7] << 24;
    if (count > (len - 0x20) / 0x30)
        return 0;
    for (uint32_t i = 0; i < count; i++)
        if (!strncmp((const char *)idx + 0x20 + i * 0x30, content_id + 20, 16))
            return 1;
    return 0;
}

#endif
