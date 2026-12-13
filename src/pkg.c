/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * PS4 pkg reader: header, entry table, encrypted entries, param.sfo. */
/* PS4 pkg reader: header, entry table, encrypted entries, param.sfo. */
#include "pkg.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "crypto.h"
#include "keys.h"
#include "mem.h"

static int unwrap_key3(pkg_t *pkg);

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

static int in_prefix(const pkg_t *pkg, uint64_t off, size_t len) {
    return off <= pkg->prefix_len && len <= pkg->prefix_len - off;
}

static int read_at(pkg_t *pkg, void *buf, size_t len, uint64_t off) {
    if (!len)
        return 0;
    if (pkg->prefix) {
        if (!in_prefix(pkg, off, len))
            return -1;
        memcpy(buf, pkg->prefix + off, len);
        return 0;
    }
    uint8_t *p = buf;
    while (len) {
        ssize_t n = pread(pkg->fd, p, len, (off_t)off);
        pkg->read_ops++;
        if (n <= 0)
            return -1;
        pkg->bytes_read += (uint64_t)n;
        p += n;
        len -= (size_t)n;
        off += (uint64_t)n;
    }
    return 0;
}

int pkg_has_entry_key(pkg_t *pkg) {
    if (!pkg->dk3_tried) {
        pkg->dk3_tried = 1;
        unwrap_key3(pkg);
    }
    return pkg->have_dk3;
}

static int unwrap_key3(pkg_t *pkg) {
    size_t len;
    uint8_t *keys = pkg_entry(pkg, 0x10, &len);
    if (!keys || len < 0x20 + 7 * 0x20 + 4 * 0x100) {
        mem_free(keys);
        return -1;
    }
    uint8_t block[256];
    rsa2048_modexp(keys + 0x20 + 7 * 0x20 + 3 * 0x100, k_pkg_key3_d, k_pkg_key3_n, block);
    mem_free(keys);
    if (block[0] != 0 || block[1] != 2)
        return -1;
    int i = 2;
    while (i < 256 && block[i])
        i++;
    if (256 - (i + 1) != 32)
        return -1;
    memcpy(pkg->dk3, block + i + 1, 32);
    pkg->have_dk3 = 1;
    return 0;
}

uint64_t pkg_declared_size(const uint8_t *header, size_t len) {
    if (!header || len < 0x438)
        return 0;
    uint64_t sz = be64(header + 0x430);
    if (sz)
        return sz;
    if (header[0x77] == 0x1c && be64(header + 0x410) == 0 && be64(header + 0x418) == 0) {
        uint64_t body_off = be64(header + 0x20);
        uint64_t body_size = be64(header + 0x28);
        if (body_off >= 0x2000 && body_size > 0 && body_off <= UINT64_MAX - body_size)
            return body_off + body_size;
    }
    return 0;
}

static int parse_pkg(pkg_t *pkg) {
    uint8_t header[0x1000];
    if (read_at(pkg, header, sizeof(header), 0) || be32(header) != 0x7f434e54)
        goto fail;
    pkg->content_type = header[0x77];
    memcpy(pkg->content_id, header + 0x40, 36);
    /* content_id lands in file names and paths (licenses, playgo dirs): only the
     * characters a real one uses, so a damaged pkg cannot climb out of them.
     * Homebrew pkgs may have shorter NUL-padded IDs (at least 21 chars so title_id
     * at +7..+15 and the label at +20 are present). */
    int nul = 0;
    for (int i = 0; i < 36; i++) {
        char c = pkg->content_id[i];
        if (nul) {
            if (c != 0)
                goto fail;
            continue;
        }
        if (c == 0) {
            if (i < 21)
                goto fail;
            nul = 1;
            continue;
        }
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            goto fail;
    }
    memcpy(pkg->title_id, pkg->content_id + 7, 9);
    pkg->pfs_offset = be64(header + 0x410);
    pkg->pfs_size = be64(header + 0x418);
    pkg->pkg_size = pkg_declared_size(header, sizeof(header));
    memcpy(pkg->digest, header + 0xfe0, 32);
    uint32_t count = be32(header + 0x10), table = be32(header + 0x18);
    if (count > PKG_MAX_ENTRIES || (count && pkg->prefix && !in_prefix(pkg, table, count * 32u)))
        goto fail;
    pkg->entries = count ? malloc(count * sizeof(*pkg->entries)) : NULL;
    if (count && !pkg->entries)
        goto fail;
    if (read_at(pkg, pkg->entries, count * 32u, table))
        goto fail;
    pkg->nentries = (int)count;
    return 0;
fail:
    pkg_close(pkg);
    return -1;
}

int pkg_open(pkg_t *pkg, const char *path) {
    memset(pkg, 0, sizeof(*pkg));
    pkg->fd = open(path, O_RDONLY);
    return pkg->fd < 0 ? -1 : parse_pkg(pkg);
}

int pkg_open_bytes(pkg_t *pkg, const void *data, size_t len) {
    *pkg = (pkg_t){.fd = -1, .prefix = data, .prefix_len = len};
    return data ? parse_pkg(pkg) : -1;
}

void pkg_close(pkg_t *pkg) {
    if (pkg->fd >= 0)
        close(pkg->fd);
    pkg->fd = -1;
    pkg->prefix = NULL;
    pkg->prefix_len = 0;
    free(pkg->entries);
    pkg->entries = NULL;
    pkg->nentries = 0;
}

uint8_t *pkg_entry(pkg_t *pkg, uint32_t id, size_t *len) {
    for (int i = 0; i < pkg->nentries; i++) {
        pkg_entry_t *e = &pkg->entries[i];
        if (be32(e->raw) != id)
            continue;
        uint32_t flags1 = be32(e->raw + 8), flags2 = be32(e->raw + 12);
        uint32_t offset = be32(e->raw + 16), size = be32(e->raw + 20);
        /* the size comes from the file: the entries read here (param.sfo, artwork, sound,
         * PlayGo data) are far smaller, and a bigger one is a damaged pkg */
        if (size > PKG_MAX_ENTRY_SIZE)
            return NULL;
        size_t padded = ((size_t)size + 15u) & ~(size_t)15u;
        if (padded && pkg->prefix && !in_prefix(pkg, offset, padded))
            return NULL;
        uint8_t *buf = mem_alloc(padded + 1);
        if (!buf || read_at(pkg, buf, padded, offset)) {
            mem_free(buf);
            return NULL;
        }
        if (flags1 & 0x80000000u) {
            if (!pkg_has_entry_key(pkg) || ((flags2 >> 12) & 0xf) != 3) {
                mem_free(buf);
                return NULL;
            }
            uint8_t seed[64], ivk[32];
            memcpy(seed, e->raw, 32);
            memcpy(seed + 32, pkg->dk3, 32);
            sha256(seed, sizeof(seed), ivk);
            aes128_cbc_decrypt(ivk + 16, ivk, buf, padded);
        }
        buf[size] = 0;
        *len = size;
        return buf;
    }
    return NULL;
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int sfo_parse(const uint8_t *d, size_t len, sfo_t *out) {
    memset(out, 0, sizeof(*out));
    if (len < 20 || le32(d) != 0x46535000)
        return -1;
    uint32_t ko = le32(d + 8), dof = le32(d + 12), n = le32(d + 16);
    if (n > (len - 20) / 16)
        return -1;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *ent = d + 20 + (size_t)i * 16;
        uint16_t kof = le16(ent), fmt = le16(ent + 2);
        uint32_t ln = le32(ent + 4), vof = le32(ent + 12);
        /* offsets and lengths come from the file: everything must lie inside it */
        uint64_t key = (uint64_t)ko + kof, val = (uint64_t)dof + vof;
        if (key >= len || val > len || (fmt == 0x404 ? 4 : ln) > len - val)
            return -1;
        if (fmt == 0x404 && ln != 4)
            return -1;
        size_t kl = strnlen((const char *)d + key, len - key);
        if (kl == len - key)
            return -1;
        const uint8_t *v = d + val;
        if (fmt == 0x0204 && (!ln || v[ln - 1]))
            return -1;
        if ((size_t)out->count == sizeof(out->items) / sizeof(out->items[0]))
            continue;
        sfo_item_t *it = &out->items[out->count++];
        if (kl > sizeof(it->key) - 1)
            kl = sizeof(it->key) - 1;
        memcpy(it->key, d + key, kl);
        it->key[kl] = 0;
        if (fmt == 0x404) {
            it->is_int = 1;
            it->ival = le32(v);
        } else {
            size_t l = ln < sizeof(it->sval) - 1 ? ln : sizeof(it->sval) - 1;
            memcpy(it->sval, v, l);
            it->sval[l] = 0;
        }
    }
    return 0;
}

const sfo_item_t *sfo_get(const sfo_t *sfo, const char *key) {
    for (int i = 0; i < sfo->count; i++)
        if (!strcmp(sfo->items[i].key, key))
            return &sfo->items[i];
    return NULL;
}

static void meta_str(char *out, size_t cap, const sfo_item_t *it) {
    if (!it)
        return;
    snprintf(out, cap, "%s", it->sval);
}

void sfo_meta(const sfo_t *sfo, pkg_meta_t *out) {
    memset(out, 0, sizeof(*out));
    const sfo_item_t *title = sfo_get(sfo, "TITLE"), *version = sfo_get(sfo, "VERSION");
    const sfo_item_t *app_ver = sfo_get(sfo, "APP_VER"), *system_ver = sfo_get(sfo, "SYSTEM_VER");
    const sfo_item_t *category = sfo_get(sfo, "CATEGORY");
    out->has_title = title != NULL;
    out->has_version = version != NULL;
    out->has_app_ver = app_ver != NULL;
    out->has_system_ver = system_ver != NULL;
    out->has_category = category != NULL;
    meta_str(out->title, sizeof(out->title), title);
    meta_str(out->version, sizeof(out->version), version);
    meta_str(out->app_ver, sizeof(out->app_ver), app_ver);
    meta_str(out->category, sizeof(out->category), category);
    out->title_valid = title && !title->is_int;
    out->version_valid = version && !version->is_int;
    out->app_ver_valid = app_ver && !app_ver->is_int;
    out->system_ver_valid = system_ver && system_ver->is_int;
    out->system_ver = out->system_ver_valid ? system_ver->ival : 0;
}
