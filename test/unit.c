/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Unit tests for the parts that run without a console: crypto, the install file
 * builders and the param.sfo parser. Build and run with: bash test/run.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "autorun.h"
#include "bgftinfo.h"
#include "bgftscan.h"
#include "delete.h"
#include "dlcvec.h"
#include "dlclic.h"
#include "build.h"
#include "check.h"
#include "crypto.h"
#include "emu.h"
#include "bootplan.h"
#include "installretry.h"
#include "lang.h"
#include "mem.h"
#include "pkgmake.h"
#include "origin.h"
#include "pkg.h"
#include "mountplan.h"
#include "retention.h"
#include "restore.h"
#include "scanfilter.h"
#include "scanreq.h"
#include "stage.h"
#include "telemetry.h"
#include "webnet.h"
#include "pdb_template.h"

static int g_failed, g_checks;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                   \
        }                                                                                                              \
    } while (0)

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32; }

static void hex(const char *s, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++)
        sscanf(s + 2 * i, "%2hhx", &out[i]);
}

/* A pkg with only the fields the builders use. */
static void test_pkg(pkg_t *p, const char *content_id, uint64_t size) {
    memset(p, 0, sizeof(*p));
    snprintf(p->content_id, sizeof(p->content_id), "%s", content_id);
    memcpy(p->title_id, content_id + 7, 9);
    p->pkg_size = size;
    for (int i = 0; i < 32; i++)
        p->digest[i] = (uint8_t)(0xa0 + i);
}

static void test_crypto(void) {
    printf("crypto\n");
    uint8_t h[32], want[32];
    sha256("abc", 3, h);
    hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want, 32);
    CHECK(!memcmp(h, want, 32));
    sha256("", 0, h);
    hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", want, 32);
    CHECK(!memcmp(h, want, 32));
    /* the same digest fed in pieces */
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, "a", 1);
    sha256_update(&c, "bc", 2);
    sha256_final(&c, h);
    hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want, 32);
    CHECK(!memcmp(h, want, 32));
    CHECK(crc32c("123456789", 9) == 0xe3069283u);
    /* NIST SP 800-38A F.2.2 AES-128-CBC decrypt (2 blocks) */
    uint8_t key[16], iv[16], ct[32], pt[32];
    hex("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
    hex("000102030405060708090a0b0c0d0e0f", iv, 16);
    hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2", ct, 32);
    hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51", pt, 32);
    aes128_cbc_decrypt(key, iv, ct, sizeof(ct));
    CHECK(!memcmp(ct, pt, sizeof(pt)));

    /* PKG-7: Python pow(int.from_bytes(x, 'big'), int.from_bytes(d, 'big'), int.from_bytes(n, 'big')).
     * Synthetic modulus and exponent, independent of the package fixture generator. */
    uint8_t x[256], d[256], n[256], actual[256], expected[256];
    for (int i = 0; i < 256; i++) {
        x[i] = (uint8_t)(17 * i + 31);
        d[i] = (uint8_t)(71 * i + 11);
        n[i] = (uint8_t)(253 - 19 * i);
    }
    n[255] |= 1;
    hex("5b005e8f5c0465b9836fb7ff812a39d510ce905f2dcebef1173fc6bed369f5a41bf546679781d5f05ee836a3c8e46a84"
        "37cab857238cbae0860c00adad56e31c0e85904ba79997426acf48a63ed939dc3d211528826cd824e64a475c317330ee"
        "4b133629dce70b283dee0fbf04a9397fb8df12115b1c78de9b48614fa00a490efd3200492c509ce22f2969352de5185c"
        "4f33db86403c9b974deeb5b41dd1ac2357a550187806718cd7922f3b0e4295c0bd3a36c9efd4044c40d58908aa7f07d8"
        "dce2cfd8823e19f8e3e51aeb488cb1d2e6f40e47f50982a956d3d20eba0dbb65c0b212ed570f24bfb31e54d09c8fbe29"
        "8629ef0bd8392663c9270d01472eeb57", expected, sizeof(expected));
    rsa2048_modexp(x, d, n, actual);
    CHECK(!memcmp(actual, expected, sizeof(actual)));
    /* (2^2048 - 1)^2 mod (2^2048 - 3) = 4. */
    memset(x, 0xff, sizeof(x));
    memset(n, 0xff, sizeof(n));
    n[255] = 0xfd;
    memset(d, 0, sizeof(d));
    d[255] = 2;
    memset(expected, 0, sizeof(expected));
    expected[255] = 4;
    rsa2048_modexp(x, d, n, actual);
    CHECK(!memcmp(actual, expected, sizeof(actual)));
}

static void test_app_json(void) {
    printf("app.json / ac.json\n");
    pkg_t p;
    test_pkg(&p, "UP0000-CUSA00001_00-TESTGAME00000000", 1234567);
    buf_t b = {0};
    build_app_json(&b, &p, "/mnt/usb0/ps4/CUSA00001/app.pkg");
    const char *want = "{\"numberOfSplitFiles\":1,\"originalFileSize\":1234567,\"packageDigest\":"
                       "\"A0A1A2A3A4A5A6A7A8A9AAABACADAEAFB0B1B2B3B4B5B6B7B8B9BABBBCBDBEBF\",\"pieces\":[{\"fileOffset\":0,"
                       "\"fileSize\":1234567,\"url\":\"\\/mnt\\/usb0\\/ps4\\/CUSA00001\\/app.pkg\"}]}";
    CHECK(b.len == strlen(want) && !memcmp(b.data, want, b.len));
    buf_free(&b);

    /* control bytes from an external path never become raw JSON control characters */
    buf_t c = {0};
    build_app_json(&c, &p, "/mnt/usb0/ps4/CUSA00001/a\001b.pkg");
    CHECK(strstr((char *)c.data, "\\u0001") && !strchr((char *)c.data, '\x01'));
    buf_free(&c);
}

static void putle32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void putle64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/* Minimal playgo-chunk data whose inner-size table starts at 0x100. */
static size_t make_inner_playgo(uint8_t *pg, const uint64_t *sizes, int n) {
    memset(pg, 0, 0x100 + (size_t)n * 16);
    memcpy(pg, "plgo", 4);
    pg[0x0a] = 1; /* one chunk */
    putle32(pg + 0xc0 + 7 * 8, 0x100);
    putle32(pg + 0xc4 + 7 * 8, (uint32_t)n * 16);
    for (int i = 0; i < n; i++)
        putle64(pg + 0x100 + i * 16 + 8, sizes[i]);
    return 0x100 + (size_t)n * 16;
}

static void test_pfs_pbm(void) {
    printf("PlayGo inner-size overflow\n");
    pkg_t p;
    test_pkg(&p, "UP0000-CUSA00001_00-TESTGAME00000000", 0x30000);
    p.pfs_offset = 0x10000;
    p.pfs_size = 0x20000;
    uint8_t pg[0x120];
    uint64_t one = 0x10000;
    size_t len = make_inner_playgo(pg, &one, 1);
    buf_t b = {0};
    CHECK(build_pfs_pbm(&b, &p, pg, len, NULL) == 0 && b.len > 0x100);
    buf_free(&b);
    uint64_t two[] = {UINT64_MAX - 3, 5}; /* wraps to 1 without the overflow check */
    len = make_inner_playgo(pg, two, 2);
    CHECK(build_pfs_pbm(&b, &p, pg, len, NULL) != 0 && b.len == 0);
}

static void check_pbm(const pkg_t *p, int type) {
    buf_t b = {0};
    build_app_pbm(&b, p, "01.02", type);
    uint64_t blocks = (p->pkg_size + 0xffff) / 0x10000;
    size_t bitmap = (size_t)((blocks + 7) / 8);
    CHECK(b.len == 0x100 + bitmap + 32);
    CHECK(!memcmp(b.data, "pdbm", 4));
    CHECK(!memcmp(b.data + 4, p->title_id, 9));
    CHECK(!memcmp(b.data + 0x0e, "01.02", 5));
    CHECK(le32(b.data + 0x1e) == (uint32_t)type);
    CHECK(le64(b.data + 0x22) == blocks);
    CHECK(!memcmp(b.data + 0x60, p->digest, 32));
    CHECK(le32(b.data + 0xac) == bitmap);
    /* all blocks present; bits past the last block stay clear */
    CHECK(b.data[0x100] == 0xff);
    if (blocks % 8)
        CHECK(b.data[0x100 + bitmap - 1] == (uint8_t)(0xff << (8 - blocks % 8)));
    uint8_t h[32];
    sha256(b.data, b.len - 32, h);
    CHECK(!memcmp(b.data + b.len - 32, h, 32));
    buf_free(&b);
}

static void test_pbm(void) {
    printf("app.pbm / patch.pbm / ac.pbm\n");
    pkg_t p;
    test_pkg(&p, "UP0000-CUSA00001_00-TESTGAME00000000", 82706432); /* whole blocks */
    check_pbm(&p, PBM_APP);
    check_pbm(&p, PBM_PATCH);
    test_pkg(&p, "UP0000-CUSA00001_00-TESTADDON0000001", 524288 + 100); /* partial last block */
    check_pbm(&p, PBM_ADDCONT);
    check_pbm(&p, PBM_LICENSE);
}

/* Records of a pdb: u32 version, then (u32 key, u32 len, u32 len, data), CRC32C trailer. */
typedef struct {
    uint32_t key, len;
    const uint8_t *data;
} rec_t;

static int parse_pdb(const uint8_t *d, size_t n, rec_t *out, int max) {
    int c = 0;
    size_t off = 4;
    while (off + 12 <= n - 4 && c < max) {
        out[c].key = le32(d + off);
        out[c].len = le32(d + off + 4);
        out[c].data = d + off + 12;
        off += 12 + out[c].len;
        c++;
    }
    return off == n - 4 ? c : -1;
}

static const rec_t *find(const rec_t *r, int n, uint32_t key) {
    for (int i = 0; i < n; i++)
        if (r[i].key == key)
            return &r[i];
    return NULL;
}

static void test_pdb_version(void) {
    printf("pdb malformed versions\n");
    pkg_t p;
    test_pkg(&p, "UP0000-CUSA00001_00-TESTGAME00000000", 1234567);
    uint8_t pg[16] = {0};
    memcpy(pg, "plgo", 4);
    pg[0x0a] = 1;
    buf_t json = {0}, pdb = {0};
    build_app_json(&json, &p, "/mnt/usb0/ps4/CUSA00001/app.pkg");
    static rec_t r[256];
    CHECK(build_pdb(&pdb, &p, "01.02", "/mnt/usb0/ps4/CUSA00001/app.pkg", &json, pg, sizeof(pg), NULL) == 0);
    int n = parse_pdb(pdb.data, pdb.len, r, 256);
    const rec_t *v = n > 0 ? find(r, n, 0xf42bb) : NULL;
    CHECK(v && v->len == 4 && le32(v->data) == 0x102);
    buf_free(&pdb);
    memset(&pdb, 0, sizeof(pdb));
    /* a short malformed version is never read past its terminator: it becomes zero */
    CHECK(build_pdb(&pdb, &p, "1", "/mnt/usb0/ps4/CUSA00001/app.pkg", &json, pg, sizeof(pg), NULL) == 0);
    n = parse_pdb(pdb.data, pdb.len, r, 256);
    v = n > 0 ? find(r, n, 0xf42bb) : NULL;
    CHECK(v && v->len == 4 && le32(v->data) == 0);
    buf_free(&json);
    buf_free(&pdb);
}


static void test_ac_pdb(void) {
    printf("add-on PlayGo record\n");
    pkg_t p;
    test_pkg(&p, "UP0000-CUSA00001_00-TESTADDON0000001", 31129600);
    const char *url = "/mnt/usb0/ps4/CUSA00001/addcont/CUSA00001/TESTADDON0000001/ac.pkg";
    buf_t json = {0}, pdb = {0};
    build_app_json(&json, &p, url);
    build_ac_pdb(&pdb, &p, url, &json);
    static rec_t got[256], tmpl[256];
    int n = parse_pdb(pdb.data, pdb.len, got, 256);
    int nt = parse_pdb(k_pdb_addcont_template, sizeof(k_pdb_addcont_template), tmpl, 256);
    CHECK(n > 0 && n == nt);
    for (int i = 0; n > 0 && i < n && i < nt; i++)
        CHECK(got[i].key == tmpl[i].key); /* same records in the same order as the installer */
    CHECK(le32(pdb.data) == le32(k_pdb_addcont_template));
    CHECK(le32(pdb.data + pdb.len - 4) == crc32c(pdb.data, pdb.len - 4));
    const rec_t *r;
    CHECK((r = find(got, n, 0xf4241)) && r->len == 36 && !memcmp(r->data, p.content_id, 36));
    CHECK((r = find(got, n, 0xf42a6)) && r->len == strlen(url) && !memcmp(r->data, url, r->len));
    CHECK((r = find(got, n, 0xf42a7)) && r->len == json.len && !memcmp(r->data, json.data, r->len));
    for (uint32_t k = 0xf4246; k <= 0xf4249; k++)
        CHECK((r = find(got, n, k)) && r->len == 8 && le64(r->data) == p.pkg_size);
    CHECK((r = find(got, n, 0xf431b)) && r->len == 53 && !memcmp(r->data, "0000000000000000-", 17) &&
          !memcmp(r->data + 17, p.content_id, 36));
    buf_free(&json);
    buf_free(&pdb);
}

/* PS4 BGFT tasks: u32 0, then records to the end of the file (no trailer). */
static int parse_task(const uint8_t *d, size_t n, rec_t *out, int max) {
    int c = 0;
    size_t off = 4;
    while (off + 12 <= n && c < max) {
        out[c].key = le32(d + off);
        out[c].len = le32(d + off + 4);
        out[c].data = d + off + 12;
        off += 12 + out[c].len;
        c++;
    }
    return off == n ? c : -1;
}

static int rec_is(const rec_t *r, int n, uint32_t key, const void *data, size_t len) {
    const rec_t *f = find(r, n, key);
    return f && f->len == len && !memcmp(f->data, data, len);
}

static void test_bgft_task(void) {
    printf("BGFT game task\n");
    pkg_t app, pat;
    test_pkg(&app, "UP0000-CUSA00001_00-TESTGAME00000000", 271384576);
    test_pkg(&pat, "UP0000-CUSA00001_00-TESTGAME00000000", 21430272);
    const char *url = "/mnt/usb0/ps4/CUSA00001/app.pkg", *purl = "/mnt/usb0/ps4/CUSA00001/patch.pkg";
    buf_t json = {0}, pjson = {0};
    build_app_json(&json, &app, url);
    build_app_json(&pjson, &pat, purl);
    patch_ref_t pr = {&pat, NULL, 0, "01.14", purl, &pjson};
    static rec_t r[128];
    uint8_t v[8];
    for (int with_patch = 0; with_patch < 2; with_patch++)
        for (int d1 = 0; d1 < 2; d1++) {
            bgft_task_t t = {d1, 0x13520001, 0x00e31e2713ddac1eull, 0xf092, &app, "app.pkg", url, &json,
                             with_patch ? &pr : NULL};
            buf_t b = {0};
            build_bgft_task(&b, &t);
            int n = parse_task(b.data, b.len, r, 128);
            CHECK(n == (with_patch ? 47 : 41));
            CHECK(le32(b.data) == 0);
            CHECK(r[0].key == 0x95 && le32(r[0].data) == 0x13520001);
            /* the creation time sits where place_bgft reads it back */
            CHECK(le32(b.data + 152) == 0x76 && le64(b.data + 164) == 0x00e31e2713ddac1eull);
            CHECK(rec_is(r, n, 0x74, app.content_id, 36));
            CHECK(rec_is(r, n, 0x7c, "CUSA00001", 9));
            CHECK(rec_is(r, n, 0x1388, url, strlen(url)));
            CHECK(rec_is(r, n, 0x1389, "/user/app/CUSA00001/app.pkg", 27));
            CHECK(rec_is(r, n, 0x1390, json.data, json.len));
            CHECK(find(r, n, 0x1a3) && le64(find(r, n, 0x1a3)->data) == app.pkg_size);
            uint64_t total = app.pkg_size + (with_patch ? pat.pkg_size : 0);
            CHECK(find(r, n, 0x7a) && le64(find(r, n, 0x7a)->data) == total);
            CHECK(find(r, n, 0x7b) && le64(find(r, n, 0x7b)->data) == total);
            CHECK(find(r, n, 0x1f4) && le32(find(r, n, 0x1f4)->data) == (with_patch ? 2u : 1u));
            CHECK(find(r, n, 0x1a4) && le32(find(r, n, 0x1a4)->data) == 0xf092);
            CHECK(find(r, n, 0x9a) && le64(find(r, n, 0x9a)->data) == (d1 ? 0x8000000000000000ull : 0));
            memset(v, 0, 8);
            v[7] = 0x10;
            CHECK(rec_is(r, n, 0x193, v, 8));
            CHECK(!with_patch == !find(r, n, 0x13a9));
            if (with_patch) {
                CHECK(rec_is(r, n, 0x13a8, purl, strlen(purl)));
                CHECK(rec_is(r, n, 0x13a9, "/user/patch/CUSA00001/patch.pkg", 31));
                CHECK(rec_is(r, n, 0x13b0, pjson.data, pjson.len));
                CHECK(rec_is(r, n, 0x84, "01.14", 5));
            }
            buf_free(&b);
        }
    buf_free(&json);
    buf_free(&pjson);
}

static void slot(uint8_t *lic, uint8_t v) { memset(lic, v, 0x400); }

static int idx_count(const buf_t *idx) { return (int)le32(idx->data + 4); }

static const uint8_t *idx_label(const buf_t *idx, int i) { return idx->data + 0x20 + i * 0x30; }

static void test_license(void) {
    printf("license files (rif/idx)\n");
    static uint8_t a[0x400], b[0x400], c[0x400];
    slot(a, 0x11);
    slot(b, 0x22);
    slot(c, 0x33);
    const char *game = "UP0000-CUSA00001_00-TESTGAME00000000", *dlc = "UP0000-CUSA00001_00-TESTADDON0000001";

    buf_t r1 = {0}, i1 = {0};
    build_license(&r1, &i1, NULL, 0, NULL, 0, game, a);
    CHECK(r1.len == 0x800 && !memcmp(r1.data, "rifa", 4) && !memcmp(r1.data + 4, game, 19));
    CHECK(!memcmp(r1.data + 0x400, a, 0x400));
    CHECK(i1.len == 0x50 && !memcmp(i1.data, "ridx", 4) && idx_count(&i1) == 1);
    CHECK(!memcmp(i1.data + 9, game, 19) && !memcmp(idx_label(&i1, 0), game + 20, 16));
    CHECK(le64(idx_label(&i1, 0) + 0x10) == 0x400 && le64(idx_label(&i1, 0) + 0x18) == 0x400);

    /* an add-on gets a second slot, the game keeps its own */
    buf_t r2 = {0}, i2 = {0};
    build_license(&r2, &i2, r1.data, r1.len, i1.data, i1.len, dlc, b);
    CHECK(r2.len == 0xc00 && idx_count(&i2) == 2 && i2.len == 0x80);
    CHECK(!memcmp(r2.data + 0x400, a, 0x400) && !memcmp(r2.data + 0x800, b, 0x400));
    CHECK(!memcmp(idx_label(&i2, 1), dlc + 20, 16) && le64(idx_label(&i2, 1) + 0x10) == 0x800);

    /* P4N-34: an add-on counts as licensed only when this prefix's idx lists its label */
    CHECK(lic_idx_lists(i2.data, i2.len, dlc) && !lic_idx_lists(i1.data, i1.len, dlc));
    CHECK(!lic_idx_lists(i2.data, i2.len, "UP0000-CUSA00001_00-TESTADDON0000002"));
    CHECK(!lic_idx_lists(i2.data, i2.len, "UP0000-CUSA00002_00-TESTADDON0000001"));
    CHECK(!lic_idx_lists(i2.data, i2.len - 1, dlc) && !lic_idx_lists(r2.data, r2.len, dlc));

    /* writing the game again replaces its slot and keeps the add-on */
    buf_t r3 = {0}, i3 = {0};
    build_license(&r3, &i3, r2.data, r2.len, i2.data, i2.len, game, c);
    CHECK(r3.len == 0xc00 && idx_count(&i3) == 2);
    CHECK(!memcmp(r3.data + 0x400, c, 0x400) && !memcmp(r3.data + 0x800, b, 0x400));

    /* files of another content ID prefix, or damaged ones, are replaced */
    buf_t r4 = {0}, i4 = {0};
    build_license(&r4, &i4, r2.data, r2.len, i2.data, i2.len, "UP0000-CUSA00002_00-OTHERGAME0000000", a);
    CHECK(r4.len == 0x800 && idx_count(&i4) == 1);
    buf_t r5 = {0}, i5 = {0};
    build_license(&r5, &i5, r2.data, 0x500, i2.data, i2.len, dlc, b); /* rif shorter than its slots */
    CHECK(r5.len == 0x800 && idx_count(&i5) == 1);

    buf_t *all[] = {&r1, &i1, &r2, &i2, &r3, &i3, &r4, &i4, &r5, &i5};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
        buf_free(all[i]);
}

/* A param.sfo with one string and one integer. */
static size_t make_sfo(uint8_t *d) {
    memset(d, 0, 256);
    const char keys[] = "TITLE\0ATTRIBUTE\0";
    uint32_t ko = 20 + 2 * 16, dof = ko + (uint32_t)sizeof(keys);
    memcpy(d, "\0PSF", 4);
    d[4] = 1, d[5] = 1;
    d[8] = (uint8_t)ko, d[12] = (uint8_t)dof, d[16] = 2;
    uint8_t *e = d + 20;
    e[0] = 0, e[2] = 0x04, e[3] = 0x02, e[4] = 6, e[8] = 8, e[12] = 0; /* TITLE: utf8, "Title\0" */
    e += 16;
    e[0] = 6, e[2] = 0x04, e[3] = 0x04, e[4] = 4, e[8] = 4, e[12] = 8; /* ATTRIBUTE: int32 at 8 */
    memcpy(d + ko, keys, sizeof(keys));
    memcpy(d + dof, "Title", 6);
    d[dof + 8] = 0x34, d[dof + 9] = 0x12;
    return dof + 12;
}

static void test_sfo(void) {
    printf("param.sfo\n");
    uint8_t d[256];
    size_t n = make_sfo(d);
    sfo_t s;
    CHECK(sfo_parse(d, n, &s) == 0 && s.count == 2);
    const sfo_item_t *t = sfo_get(&s, "TITLE"), *a = sfo_get(&s, "ATTRIBUTE");
    CHECK(t && !t->is_int && !strcmp(t->sval, "Title"));
    CHECK(a && a->is_int && a->ival == 0x1234);
    CHECK(!sfo_get(&s, "CATEGORY"));
    /* decision strings are bounded: a long unknown/title value is truncated evidence,
     * never an unbounded allocation or a missing terminator */
    n = make_sfo(d);
    d[20 + 4] = 120; /* TITLE's value length, including its NUL */
    memset(d + (size_t)d[12], 'a', 119);
    d[(size_t)d[12] + 119] = 0;
    n = (size_t)d[12] + 120;
    CHECK(sfo_parse(d, n, &s) == 0);
    t = sfo_get(&s, "TITLE");
    CHECK(t && strlen(t->sval) == sizeof(t->sval) - 1);

    /* malformed external records are rejected whole, not partially trusted (PKG-3) */
    n = make_sfo(d);
    d[20 + 16 + 4] = 3; /* ATTRIBUTE is int32 but declares 3 bytes */
    CHECK(sfo_parse(d, n, &s) != 0);
    n = make_sfo(d);
    d[20 + 4] = 0; /* an empty TITLE string */
    CHECK(sfo_parse(d, n, &s) != 0);
    n = make_sfo(d);
    d[(size_t)d[12] + 5] = 'X'; /* TITLE's value loses its final NUL */
    CHECK(sfo_parse(d, n, &s) != 0);

    /* a key without any NUL inside the file is malformed evidence */
    memset(d, 0, sizeof(d));
    memcpy(d, "\0PSF", 4);
    d[4] = 1, d[5] = 1;
    uint32_t ko2 = 0x50, dof2 = 0x40;
    d[8] = (uint8_t)ko2, d[12] = (uint8_t)dof2, d[16] = 1;
    uint8_t *e = d + 20;
    e[0] = 0, e[2] = 0x04, e[3] = 0x02, e[4] = 6, e[8] = 0, e[12] = 0;
    memcpy(d + dof2, "Title", 6);
    memcpy(d + ko2, "TITLE", 5); /* file ends before the key's NUL */
    CHECK(sfo_parse(d, ko2 + 5, &s) != 0);

    n = make_sfo(d);
    d[1] = 'X'; /* not an SFO */
    CHECK(sfo_parse(d, n, &s) != 0);
    enum { entries = 129, keys = 20 + 16 * entries, values = keys + 2 };
    uint8_t many[values + 4] = {0};
    memcpy(many, "\0PSF", 4);
    many[8] = keys & 255;
    many[9] = keys >> 8;
    many[12] = values & 255;
    many[13] = values >> 8;
    many[keys] = 'K';
    for (int i = 0; i < entries; i++) {
        uint8_t *entry = many + 20 + 16 * i;
        entry[2] = entry[3] = entry[4] = entry[8] = 4;
    }
    for (int i = entries - 2; i <= entries; i++) {
        many[16] = i;
        CHECK(sfo_parse(many, sizeof(many), &s) == 0 && s.count == (i > 128 ? 128 : i));
    }
    many[20 + 16 * (entries - 1) + 12] = 5; /* only the unretained entry is broken */
    CHECK(sfo_parse(many, sizeof(many), &s) != 0);
    CHECK(sfo_parse(many, 20 + 16 * entries - 1, &s) != 0);

    n = make_sfo(d);
    d[1] = 'X'; /* not an SFO */
    CHECK(sfo_parse(d, n, &s) != 0);
}


/* REG-1/REG-2 (specs/registration.md): registration distills only decision keys and
 * preserves the difference between absent keys, empty strings and wrong value types. */
static void test_pkg_meta(void) {
    printf("registration metadata distillation\n");
    sfo_t s;
    memset(&s, 0, sizeof(s));
    s.count = 5;
    snprintf(s.items[0].key, sizeof(s.items[0].key), "TITLE");
    snprintf(s.items[0].sval, sizeof(s.items[0].sval), "Game");
    snprintf(s.items[1].key, sizeof(s.items[1].key), "VERSION");
    snprintf(s.items[1].sval, sizeof(s.items[1].sval), "01.04");
    snprintf(s.items[2].key, sizeof(s.items[2].key), "APP_VER");
    s.items[2].is_int = 1; /* wrong type: present, but not valid string metadata */
    s.items[2].ival = 7;
    snprintf(s.items[3].key, sizeof(s.items[3].key), "SYSTEM_VER");
    s.items[3].is_int = 1;
    s.items[3].ival = 0x09008000;
    snprintf(s.items[4].key, sizeof(s.items[4].key), "CATEGORY");
    snprintf(s.items[4].sval, sizeof(s.items[4].sval), "ac");
    pkg_meta_t m;
    sfo_meta(&s, &m);
    CHECK(m.has_title && m.title_valid && !strcmp(m.title, "Game"));
    CHECK(m.has_version && m.version_valid && !strcmp(m.version, "01.04"));
    CHECK(m.has_app_ver && !m.app_ver_valid); /* absence and wrong type stay different */
    CHECK(m.has_system_ver && m.system_ver_valid && m.system_ver == 0x09008000);
    CHECK(m.has_category && !strcmp(m.category, "ac"));
    /* decision widths are bounded, but a too-long malformed category cannot become valid */
    snprintf(s.items[4].sval, sizeof(s.items[4].sval), "ac-long-malformed");
    sfo_meta(&s, &m);
    CHECK(m.has_category && strcmp(m.category, "ac"));
    snprintf(s.items[4].sval, sizeof(s.items[4].sval), "gdOxxxx");
    sfo_meta(&s, &m);
    CHECK(m.has_category && strcmp(m.category, "gdO"));
    snprintf(s.items[4].sval, sizeof(s.items[4].sval), "ac");
    memset(&s, 0, sizeof(s));
    sfo_meta(&s, &m);
    CHECK(!m.has_title && !m.title_valid && !m.has_version && !m.version_valid);
    CHECK(!m.has_app_ver && !m.app_ver_valid && !m.has_system_ver && !m.system_ver_valid);
    CHECK(sizeof(pkg_meta_t) < 160);
}

static void touch(const char *path) {
    FILE *f = fopen(path, "w");
    if (f)
        fclose(f);
}

/* PKG-1 (specs/pkg.md): the reader keeps the entries a pkg really has; the worst-case
 * entry cap does not make every open pkg carry a fixed 512-entry table. */
static void test_pkg_reader(void) {
    printf("pkg reader memory\n");
    char root[] = "/tmp/ps4mount-pkgreader-XXXXXX", p[256];
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(p, sizeof(p), "%s/x.pkg", root);
    make_pkg(p, "UP0000-CUSA00001_00-TESTGAME00000000", "gd", 0x09008000, 1, 0x100000, 0x100000);
    pkg_t pkg;
    CHECK(pkg_open(&pkg, p) == 0);
    CHECK(pkg.nentries == 2 && pkg.entries != NULL);
    size_t len = 0;
    uint8_t *sfo = pkg_entry(&pkg, 0x1000, &len);
    CHECK(sfo != NULL && len > 20);
    mem_free(sfo);
    pkg_close(&pkg);
    CHECK(pkg.entries == NULL && pkg.nentries == 0);
    /* memory regression bounds: the measured library has 11..54 entries; these objects
     * used to reserve 512 entries (pkg) and 512-byte strings (sfo) for every parse */
    CHECK(sizeof(pkg_entry_t) == 32);
    CHECK(sizeof(pkg_t) < 512);
    CHECK(sizeof(sfo_t) < 20480);
    unlink(p);

    /* PKG-5: license-only add-on (0x1c, no PFS) with 0x430 == 0 derives size from 0x20 + 0x28. */
    uint8_t h[0x438] = {0};
    h[0x77] = 0x1c;
    put_be64(h + 0x20, 0x2000);
    put_be64(h + 0x28, 0xae000);
    CHECK(pkg_declared_size(h, sizeof(h)) == 0xb0000);
    /* Non-0x1c with 0x430 == 0 stays 0 (damaged). */
    h[0x77] = 0x1b;
    CHECK(pkg_declared_size(h, sizeof(h)) == 0);
    /* 0x1c with invalid body_offset or overflow stays 0. */
    h[0x77] = 0x1c;
    put_be64(h + 0x20, 0x1000);
    CHECK(pkg_declared_size(h, sizeof(h)) == 0);
    put_be64(h + 0x20, 0x2000);
    put_be64(h + 0x28, UINT64_MAX);
    CHECK(pkg_declared_size(h, sizeof(h)) == 0);
    /* End-to-end pkg_open on a 0x1c add-on whose 0x430 header field is 0. */
    snprintf(p, sizeof(p), "%s/bo2dlc.pkg", root);
    make_pkg(p, "UP0002-CUSA57548_00-CODBO2SEASONPASS", "ac", 0, 1, 0, 0x4000);
    {
        FILE *f = fopen(p, "r+b");
        CHECK(f != NULL);
        if (f) {
            uint8_t ct = 0x1c, z16[16] = {0}, b16[16] = {0};
            put_be64(b16, 0x2000);
            put_be64(b16 + 8, 0x2000);
            fseek(f, 0x20, SEEK_SET);
            fwrite(b16, 1, 16, f);
            fseek(f, 0x77, SEEK_SET);
            fwrite(&ct, 1, 1, f);
            fseek(f, 0x410, SEEK_SET);
            fwrite(z16, 1, 16, f);
            fclose(f);
        }
    }
    CHECK(pkg_open(&pkg, p) == 0);
    CHECK(pkg.content_type == 0x1c && pkg.pkg_size == 0x4000);
    pkg_close(&pkg);
    unlink(p);
    rmdir(root);
}

/* PKG-6: these fixtures fit their metadata in the first 16 KiB. */
static int check_both(const char *path, uint32_t fw, pkg_check_t *disk) {
    uint8_t bytes[0x4000], original[sizeof(bytes)];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    if (!f)
        return -1;
    size_t len = fread(bytes, 1, sizeof(bytes), f);
    fclose(f);
    memcpy(original, bytes, len);
    pkg_check_t memory;
    int rc = pkg_check(path, fw, disk);
    CHECK(pkg_check_bytes(bytes, len, fw, &memory) == rc && !memcmp(disk, &memory, sizeof(memory)));
    CHECK(!memcmp(original, bytes, len));
    return rc;
}

static void test_check(void) {
    printf("pkg check\n");
    char root[] = "/tmp/ps4mount-test-XXXXXX", p[256];
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(p, sizeof(p), "%s/x.pkg", root);
    const char *cid = "UP0000-CUSA00001_00-TESTGAME00000000";
    pkg_check_t c;

    make_pkg(p, cid, "gd", 0x09008000, 1, 0x100000, 0x100000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && c.ok && c.entry_key && c.kind == PKG_KIND_GAME && !c.problem[0]);
    CHECK(!strcmp(c.content_id, cid) && !strcmp(c.title_id, "CUSA00001") && !strcmp(c.title, "Test Game"));
    CHECK(!strcmp(c.app_ver, "01.04") && !strcmp(c.version, "01.00") && c.system_ver == 0x09008000);
    CHECK(c.pkg_size == 0x100000);
    {
        uint8_t bytes[0x4000] = {0}, sfo[1024];
        FILE *input = fopen(p, "rb");
        CHECK(input && fread(bytes, 1, sizeof(bytes), input) == sizeof(bytes));
        if (input)
            fclose(input);
        size_t end = 0x2000 + ((make_check_sfo(sfo, "gd", 0x09008000, "01.04") + 15) & ~(size_t)15);
        CHECK(pkg_check_bytes(bytes, end, 0, &c) == 0 && c.ok);
        CHECK(pkg_check_bytes(bytes, end - 1, 0, &c) == 0 && !c.ok && strstr(c.problem, "param.sfo"));
        CHECK(pkg_check_bytes(bytes, 4095, 0, &c) == -1);
        CHECK(pkg_check_bytes(bytes, 0x103f, 0, &c) == -1);
        put_be32(bytes + 0x1020 + 16, UINT32_MAX);
        CHECK(pkg_check_bytes(bytes, sizeof(bytes), 0, &c) == 0 && !c.ok);
        put_be32(bytes + 0x18, UINT32_MAX);
        CHECK(pkg_check_bytes(bytes, sizeof(bytes), 0, &c) == -1);
        CHECK(pkg_check_bytes(NULL, 0, 0, &c) == -1);
    }

    /* only the start of a big pkg: everything is known already */
    make_pkg(p, cid, "gp", 0x09008000, 1, 30ull << 30, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && c.ok && c.kind == PKG_KIND_UPDATE && c.pkg_size == 30ull << 30);

    make_pkg(p, cid, "ac", 0, 1, 0x4000, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && c.ok && c.kind == PKG_KIND_ADDON);

    /* built for a newer firmware than the console's */
    make_pkg(p, cid, "gd", 0x13500000, 1, 0x4000, 0x4000);
    CHECK(check_both(p, 0x12520001, &c) == 0 && c.ok && strstr(c.warning, "firmware 13.50") &&
          strstr(c.warning, "12.52") && strstr(c.warning, "backport"));
    CHECK(check_both(p, 0x13500001, &c) == 0 && c.ok && !c.warning[0]); /* same firmware */
    CHECK(check_both(p, 0, &c) == 0 && c.ok && !c.warning[0]);          /* no firmware check */

    make_pkg(p, cid, "gd", 0x09008000, 0, 0x4000, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && !c.ok && !c.entry_key && strstr(c.problem, "unsupported PS4 package format"));
    CHECK(!c.installable); /* no usable entry key: nothing to offer */

    /* homebrew ports and apps have title IDs of their own */
    make_pkg(p, "IV0000-SSBU00001_00-SSBURECOMPPS4000", "gd", 0, 1, 0x4000, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && !c.ok && c.kind == PKG_KIND_GAME && strstr(c.problem, "homebrew app") &&
          strstr(c.problem, "SSBU00001") && c.installable); /* a few KB: an app, for the installer */
    CHECK(homebrew_small("SSBU00001", 600ull << 20) && !homebrew_small("SSBU00001", 5ull << 30) &&
          !homebrew_small("CUSA00001", 1 << 20)); /* a port is big; CUSA games are never held back */
    /* PS1/PS2/PSP Classic packages (Sony prefixes) under 1 GB are games, not small homebrew apps */
    CHECK(!homebrew_small("SLUS20071", 600ull << 20) && !homebrew_small("SCUS94163", 400ull << 20) &&
          !homebrew_small("ULUS10041", 300ull << 20) && !homebrew_small("NPUJ00001", 200ull << 20));
    CHECK(homebrew_small("PCSX20007", 50ull << 20)); /* emulator app: installable homebrew */
    /* GET /api/games "platform" (idea 10: the panel's filter): public, the panel reads it */
    CHECK(!strcmp(game_platform("CUSA00001"), "ps4") && !strcmp(game_platform("SLUS20071"), "classic") &&
          !strcmp(game_platform("NPUJ00001"), "classic") && !strcmp(game_platform("SMWR00001"), "homebrew") &&
          !strcmp(game_platform("PCSX20007"), "homebrew"));
    CHECK(pkg_cat_is_game("gd") && pkg_cat_is_game("gdO") && pkg_cat_is_game("gdo") && !pkg_cat_is_game("gdc") &&
          !pkg_cat_is_game("gp") && !pkg_cat_is_game("ac"));
    make_pkg(p, "UP9000-SLUS20071_00-SLUS200710000001", "gdO", 0x05050000, 1, 600ull << 20, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && c.ok && c.kind == PKG_KIND_GAME && !strcmp(c.title_id, "SLUS20071"));
    /* multi-chunk bitmap (> 4096 bytes) in build_app_pbm */
    {
        pkg_t big = {0};
        snprintf(big.title_id, sizeof(big.title_id), "CUSA00001");
        big.pkg_size = (4ull << 30) + 0x10000ull; /* 65537 blocks -> 8193 bitmap bytes, last byte 0x80 */
        buf_t b = {0};
        build_app_pbm(&b, &big, "", 0);
        CHECK(b.len == 0x100 + 8193 + 32);
        CHECK(b.data[0x100] == 0xff && b.data[0x100 + 4096] == 0xff && b.data[0x100 + 8191] == 0xff &&
              b.data[0x100 + 8192] == 0x80);
        buf_free(&b);
    }
    CHECK(is_game_id("CUSA00001") && is_game_id("SSBU00001") && is_game_id("PCSX20007"));
    CHECK(!is_game_id("NPXS00001") && !is_game_id("PPSA00001") && !is_game_id("cusa00001") && !is_game_id("CUSA0001") &&
          !is_game_id("CUSA000011") && !is_game_id("CUS100001") && !is_game_id("CUSA0000X") && !is_game_id(""));
    CHECK(game_id_at("SSBU00001.src") && !game_id_at("SSBU0001"));

    make_pkg(p, "UP0000-NPXS00001_00-TESTGAME00000000", "gd", 0, 1, 0x4000, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && !c.ok && strstr(c.problem, "not a game") && strstr(c.problem, "NPXS00001"));
    /* the same refusal in Spanish, with the same argument in it */
    g_lang = LANG_ES;
    CHECK(check_both(p, 0x13520001, &c) == 0 && !c.ok && strstr(c.problem, "no un juego") && strstr(c.problem, "NPXS00001"));
    lang_set(LANG_EN);

    make_pkg(p, cid, "gdc", 0, 1, 0x4000, 0x4000);
    CHECK(check_both(p, 0x13520001, &c) == 0 && !c.ok && c.kind == PKG_KIND_OTHER);

    /* cut before param.sfo */
    make_pkg(p, cid, "gd", 0, 1, 0x100000, 0x1800);
    CHECK(check_both(p, 0x13520001, &c) == 0 && !c.ok && strstr(c.problem, "param.sfo"));

    FILE *o = fopen(p, "wb");
    fputs("not a pkg at all", o);
    fclose(o);
    CHECK(check_both(p, 0x13520001, &c) == -1);

    char v[16];
    ver_text(0x13520001, v, sizeof(v));
    CHECK(!strcmp(v, "13.52"));
    ver_text(0x05050000, v, sizeof(v));
    CHECK(!strcmp(v, "5.05"));
    CHECK(fw_runs(0x09008000, 0x13520001) && !fw_runs(0x13500000, 0x13020001) && fw_runs(0x13500000, 0x13520001));

    unlink(p);
    rmdir(root);
}

static void test_origin(void) {
    printf("origin records and restored list\n");
    char root[] = "/tmp/ps4mount-test-XXXXXX", game[128], list[128], out[256], p[256];
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(game, sizeof(game), "%s/ps4", root);
    mkdir(game, 0777);
    snprintf(game, sizeof(game), "%s/ps4/CUSA00001", root);
    mkdir(game, 0777);

    CHECK(origin_find(game, "app.pkg", out, sizeof(out)) != 0); /* nothing recorded yet */
    CHECK(origin_add(game, "app.pkg", "games/My Game [v1.00].pkg") == 0);
    CHECK(origin_add(game, "patch.pkg", "Update 1.01.pkg") == 0);
    CHECK(origin_add(game, "addcont/CUSA00001/TESTADDON0000001/ac.pkg", "dlc/Pack.pkg") == 0);
    CHECK(origin_find(game, "app.pkg", out, sizeof(out)) == 0 && !strcmp(out, "games/My Game [v1.00].pkg"));
    CHECK(origin_find(game, "addcont/CUSA00001/TESTADDON0000001/ac.pkg", out, sizeof(out)) == 0 &&
          !strcmp(out, "dlc/Pack.pkg"));
    /* a newer update in the same place: the last record wins, the old one is kept aside */
    CHECK(origin_add(game, "replaced/patch-1.pkg", "Update 1.01.pkg") == 0);
    CHECK(origin_add(game, "patch.pkg", "Update 1.02.pkg") == 0);
    CHECK(origin_find(game, "patch.pkg", out, sizeof(out)) == 0 && !strcmp(out, "Update 1.02.pkg"));
    CHECK(origin_find(game, "replaced/patch-1.pkg", out, sizeof(out)) == 0 && !strcmp(out, "Update 1.01.pkg"));
    CHECK(origin_find(game, "patch", out, sizeof(out)) != 0); /* whole names only */
    CHECK(origin_add(game, "bad\tname", "x.pkg") != 0);

    /* free names in the original folder */
    snprintf(p, sizeof(p), "%s/Game.pkg", root);
    CHECK(origin_free_path(root, "Game.pkg", out, sizeof(out)) == 0 && !strcmp(out, p));
    touch(p);
    snprintf(p, sizeof(p), "%s/Game (1).pkg", root);
    CHECK(origin_free_path(root, "Game.pkg", out, sizeof(out)) == 0 && !strcmp(out, p));
    touch(p);
    snprintf(p, sizeof(p), "%s/Game (2).pkg", root);
    CHECK(origin_free_path(root, "Game.pkg", out, sizeof(out)) == 0 && !strcmp(out, p));
    snprintf(p, sizeof(p), "%s/v1.0/noext", root);
    CHECK(origin_free_path(root, "v1.0/noext", out, sizeof(out)) == 0 && !strcmp(out, p));

    /* restored pkgs are matched by path and size */
    snprintf(list, sizeof(list), "%s/restored.txt", root);
    CHECK(restored_count(list) == 0);
    CHECK(!restored_has(list, "Game.pkg", 100));
    CHECK(restored_add(list, "Game.pkg", 100) == 0);
    CHECK(restored_add(list, "games/Other.pkg", 5000000000ull) == 0);
    CHECK(restored_count(list) == 2);
    CHECK(restored_has(list, "Game.pkg", 100));
    CHECK(restored_has(list, "games/Other.pkg", 5000000000ull));
    CHECK(!restored_has(list, "Game.pkg", 101));    /* changed */
    CHECK(!restored_has(list, "Game2.pkg", 100));   /* renamed */
    CHECK(!restored_has(list, "x/Game.pkg", 100));  /* moved */

    /* a torn final line left by a crash/power cut is not valid restore evidence */
    FILE *tf = fopen(list, "w");
    CHECK(tf != NULL);
    if (tf) {
        CHECK(fputs("Torn.pkg\t100", tf) >= 0 && fclose(tf) == 0);
        CHECK(!restored_has(list, "Torn.pkg", 100) && restored_count(list) == 0);
    }
    snprintf(p, sizeof(p), "%s/" ORIGIN_FILE, game);
    tf = fopen(p, "w");
    CHECK(tf != NULL);
    if (tf) {
        CHECK(fputs("app.pkg\tTorn.pkg", tf) >= 0 && fclose(tf) == 0);
        CHECK(origin_find(game, "app.pkg", out, sizeof(out)) != 0);
    }

    /* REST-7: reopen after a write interrupted before/after its tab and deep in its value. */
    char torn[1200];
    memset(torn, 'x', sizeof(torn));
    memcpy(torn, "patch.pkg\t", sizeof("patch.pkg\t") - 1);
    static const size_t cuts[] = {3, 10, sizeof(torn)};
    snprintf(p, sizeof(p), "%s/" ORIGIN_FILE, game);
    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {
        FILE *interrupted = fopen(p, "w");
        CHECK(interrupted != NULL);
        if (!interrupted)
            break;
        CHECK(fputs("original.pkg\tkeep.pkg\n", interrupted) >= 0);
        CHECK(fwrite(torn, 1, cuts[i], interrupted) == cuts[i] && !fclose(interrupted));
        CHECK(!origin_add(game, "app.pkg", "base.pkg"));
        CHECK(!origin_add(game, "patch.pkg", "update.pkg"));
        CHECK(!origin_find(game, "original.pkg", out, sizeof(out)) && !strcmp(out, "keep.pkg"));
        CHECK(!origin_find(game, "app.pkg", out, sizeof(out)) && !strcmp(out, "base.pkg"));
        CHECK(!origin_find(game, "patch.pkg", out, sizeof(out)) && !strcmp(out, "update.pkg"));
    }

    /* P4N-25: add-on delivery decision (pure 0x1c installs via BGFT even in external mode). */
    const uint64_t cap = 256ull << 20;
    CHECK(dlc_should_install(1, 0, 0, 720896, cap, 0) == 1);      /* external + pure 0x1c -> BGFT */
    CHECK(dlc_should_install(1, 0, 0, 0, cap, 0) == 0);           /* external + damaged 0-byte -> never */
    CHECK(dlc_should_install(1, 0, 0, cap + 1, cap, 0) == 0);     /* external + oversized -> never copy */
    CHECK(dlc_should_install(1, 0, 1, 8ull << 30, cap, 1) == 0);  /* external + 0x1b data -> mount from USB */
    CHECK(dlc_should_install(1, 0, 0, 1048576, cap, 1) == 0);     /* external + 0x1c sharing dtid with 0x1b -> keep mount */
    CHECK(dlc_should_install(2, 0, 1, 100ull << 20, cap, 1) == 1);/* internal <= 256M -> BGFT */
    CHECK(dlc_should_install(2, 0, 1, 8ull << 30, cap, 1) == 0);  /* internal > 256M without dlc_big -> skip */
    CHECK(dlc_should_install(2, 1, 1, 8ull << 30, cap, 1) == 1);  /* internal > 256M with dlc_big -> BGFT */
    CHECK(dlc_should_install(0, 1, 0, 720896, cap, 0) == 0);      /* off -> never */

    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
    CHECK(system(cmd) == 0);
}

static int ini_ours(const char *s) { return autorun_is_ours(s, strlen(s)); }

/* autorun_edit_ini(raw, on) must give want, byte for byte (raw NULL: empty). */
static void ini_result(const char *raw, const char *path, int on, const char *want) {
    buf_t b = {0};
    CHECK(autorun_edit_ini((const uint8_t *)raw, raw ? strlen(raw) : 0, path, on, &b) == 0);
    size_t wl = strlen(want);
    int same = b.len == wl && !memcmp(b.data ? b.data : (const uint8_t *)"", want, wl);
    CHECK(same);
    if (!same)
        printf("    wanted %zu bytes \"%s\", got %zu\n", wl, want, b.len);
    buf_free(&b);
}

static size_t slurp(const char *path, char *out, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    return n;
}

static void test_autorun(void) {
    printf("autorun ini\n");
    const char *me = "/data/payloads/lodestar-ps4.bin";

    /* the matcher: our file, any path and case; not comments, look-alikes nor the foreign
     * PS4Mount payload names. */
    CHECK(ini_ours("/data/payloads/lodestar-ps4.bin = 1"));
    CHECK(ini_ours("/data/GoldHEN/payloads/lodestar-ps4.elf=1"));
    CHECK(ini_ours("lodestar-ps4.bin"));
    CHECK(ini_ours("/x/LODESTAR-PS4.BIN\r"));
    CHECK(!ini_ours("/data/payloads/ps4mount-ps4.bin = 1"));
    CHECK(!ini_ours("/data/GoldHEN/payloads/ps4mount-ps4.elf=1"));
    CHECK(!ini_ours("ps4mount-ps4.bin"));
    CHECK(!ini_ours("/x/PS4MOUNT-PS4.BIN\r"));
    CHECK(!ini_ours("/x/ps4mount-ps4.bin\t= 1"));
    CHECK(!ini_ours("  ps4mount-ps4.bin = 1"));
    CHECK(!ini_ours("# /data/payloads/ps4mount-ps4.bin = 1"));
    CHECK(!ini_ours("   ; ps4mount-ps4.elf was here"));
    CHECK(!ini_ours("/x/myps4mount-ps4.bin = 1"));
    CHECK(!ini_ours("/x/ps4mount-ps4.binfoo = 1"));
    CHECK(!ini_ours("/x/ps4mount-ps4.bin.bak = 1"));
    CHECK(!ini_ours("/x/other.bin = 1"));
    CHECK(!ini_ours("backup = /x/ps4mount-ps4.bin"));
    CHECK(!ini_ours("/x/ps4mount-ps4.bin/other.bin = 1"));
    CHECK(!ini_ours("[AutoRun]"));

    /* on with nothing there: a new section; off: nothing */
    ini_result(NULL, me, 1, "[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n");
    ini_result("", me, 1, "[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n");
    ini_result(NULL, NULL, 0, "");
    ini_result("", NULL, 0, "");
    {
        buf_t b = {0};
        CHECK(autorun_edit_ini(NULL, 0, NULL, 1, &b) == -1);
        CHECK(autorun_edit_ini(NULL, 0, "", 1, &b) == -1);
        CHECK(b.len == 0);
        buf_free(&b);
    }

    /* an existing [AutoRun]: ours goes right under the header, the rest stays */
    ini_result("[AutoRun]\n/data/payloads/other.bin = 1\n", me, 1,
               "[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n/data/payloads/other.bin = 1\n");

    /* [autorun] any case, spaces round it, CRLF endings */
    ini_result("  [AuToRun]  \r\n/data/other/x.bin = 1\r\n", me, 1,
               "  [AuToRun]  \r\n/data/payloads/lodestar-ps4.bin = 1\n/data/other/x.bin = 1\r\n");

    /* PS4Mount entries are foreign: kept verbatim, never replaced or duplicated */
    ini_result("[AutoRun]\n/data/payloads/PS4Mount-PS4.bin = 1\n"
               "/data/GoldHEN/payloads/ps4mount-ps4.elf = 1\n"
               "/data/payloads/other.bin = 1\n",
               me, 1,
               "[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n/data/payloads/PS4Mount-PS4.bin = 1\n"
               "/data/GoldHEN/payloads/ps4mount-ps4.elf = 1\n/data/payloads/other.bin = 1\n");

    /* other sections and comments stay verbatim, including foreign PS4Mount entries */
    ini_result("# mine\n[Other]\n/foo.bin = 1\n/old/ps4mount-ps4.bin = 1\n"
               "[AutoRun]\n# /data/ps4mount-ps4.bin = 1\n   ; ps4mount-ps4.elf\n/x.bin = 1\n",
               me, 1,
               "# mine\n[Other]\n/foo.bin = 1\n/old/ps4mount-ps4.bin = 1\n[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n"
               "# /data/ps4mount-ps4.bin = 1\n   ; ps4mount-ps4.elf\n/x.bin = 1\n");

    /* off: ours goes, everything else stays; foreign PS4Mount entries stay too */
    ini_result("[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n/data/payloads/ps4mount-ps4.bin = 1\n"
               "/data/GoldHEN/payloads/PS4MOUNT-PS4.ELF = 1\n"
               "/data/payloads/other.bin = 1\n[Other]\n# c\n",
               NULL, 0,
               "[AutoRun]\n/data/payloads/ps4mount-ps4.bin = 1\n/data/GoldHEN/payloads/PS4MOUNT-PS4.ELF = 1\n"
               "/data/payloads/other.bin = 1\n[Other]\n# c\n");

    /* a last line without a line end stays without one; a bare header gets one */
    ini_result("[AutoRun]\n/x.bin = 1", NULL, 0, "[AutoRun]\n/x.bin = 1");
    ini_result("[AutoRun]", me, 1, "[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n");
    ini_result("tail", me, 1, "tail\n\n[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n");
    ini_result("[X]\n", me, 1, "[X]\n\n[AutoRun]\n/data/payloads/lodestar-ps4.bin = 1\n");

    /* applying it twice changes nothing the second time */
    {
        static const char *const raws[] = {"# c\n[Other]\n/o.bin = 1\n[AutoRun]\n/old/ps4mount-ps4.bin = 1\n/p.bin = 1\n",
                                           "/x.bin = 1\n"};
        for (size_t i = 0; i < sizeof(raws) / sizeof(raws[0]); i++) {
            buf_t a = {0}, b = {0};
            CHECK(autorun_edit_ini((const uint8_t *)raws[i], strlen(raws[i]), me, 1, &a) == 0);
            CHECK(autorun_edit_ini(a.data, a.len, me, 1, &b) == 0);
            CHECK(a.len == b.len && !memcmp(a.data, b.data, a.len));
            buf_free(&a);
            buf_free(&b);
        }
    }

    /* the file is replaced whole: tmp + rename, nothing left behind */
    {
        char root[] = "/tmp/ps4mount-autorun-XXXXXX", ini[256], tmp[256], got[64];
        if (!mkdtemp(root)) {
            CHECK(0);
            return;
        }
        snprintf(ini, sizeof(ini), "%s/payloads.ini", root);
        snprintf(tmp, sizeof(tmp), "%s/payloads.ini.tmp", root);
        CHECK(autorun_write_atomic(ini, "first\n", 6) == 0);
        CHECK(access(tmp, F_OK) != 0);
        CHECK(slurp(ini, got, sizeof(got)) == 6 && !memcmp(got, "first\n", 6));
        CHECK(autorun_write_atomic(ini, "second, longer\n", 15) == 0);
        CHECK(access(tmp, F_OK) != 0);
        CHECK(slurp(ini, got, sizeof(got)) == 15 && !memcmp(got, "second, longer\n", 15));
        CHECK(autorun_write_atomic("/nonexistent-ps4mount-dir/f.ini", "x", 1) == -1);
        char cmd[300];
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
        CHECK(system(cmd) == 0);
    }
}

static void test_lang(void) {
    printf("languages\n");
    CHECK(lang_current() == LANG_EN && !strcmp(TR("Yes", "Sí"), "Yes"));
    lang_set(LANG_ES);
    CHECK(!strcmp(TR("Yes", "Sí"), "Sí"));
    CHECK(!strcmp(TR("Only English"), "Only English")); /* a language a text lacks: English */
    lang_set(LANG_COUNT);                            /* one with no column anywhere */
    CHECK(!strcmp(TR("Yes", "Sí"), "Yes"));
    g_lang = LANG_EN;
    CHECK(lang_from_console(3) == LANG_ES && lang_from_console(20) == LANG_ES);
    CHECK(lang_from_console(1) == LANG_EN && lang_from_console(7) == LANG_EN && lang_from_console(-1) == LANG_EN);
    CHECK(lang_from_tag("es") == LANG_ES && lang_from_tag("en") == LANG_EN && lang_from_tag("auto") == -1);
    CHECK(!strcmp(lang_tag(LANG_ES), "es") && !strcmp(lang_tag(-1), "en"));
}

/* STORE-1, STORE-3, STORE-4, STORE-5, STORE-7 (specs/storage.md): when PS4Mount may delete
 * its own copy of a pkg sent from the panel. A wrong row here deletes a file the system still
 * needs, deletes a refused copy before its retry, or leaves gigabytes on the console's drive. */
static void test_stage(void) {
    printf("storage: when a staged copy may be deleted\n");
    static const struct {
        const char *name;
        long age;
        int receiving;
        int rejected;
        long rejected_age;
        stage_action_t want;
    } rows[] = {
        /* a whole pkg: left alone for 10 minutes, then deleted only if the system has the app, and
         * deleted whatever the system says once it is 3 days old */
        {"game.pkg", 0, 0, 0, 0, STAGE_KEEP},
        {"game.pkg", 599, 0, 0, 0, STAGE_KEEP},
        {"game.pkg", 600, 0, 0, 0, STAGE_VERIFY},
        {"game.pkg", 3 * 86400 - 1, 0, 0, 0, STAGE_VERIFY},
        {"game.pkg", 3 * 86400, 0, 0, 0, STAGE_DELETE_ABANDONED},
        {"game.pkg", 3 * 86400, 1, 0, 0, STAGE_DELETE_ABANDONED}, /* another pkg arriving does not protect it */
        {"game.pkg", -5, 0, 0, 0, STAGE_KEEP},                     /* the clock went back: never deleted */
        /* a refused copy is kept for its bounded retries, then deleted after 6 hours */
        {"game.pkg", 100 * 86400, 0, 1, 0, STAGE_KEEP},
        {"game.pkg", 100 * 86400, 0, 1, 6 * 3600 - 1, STAGE_KEEP},
        {"game.pkg", 100 * 86400, 0, 1, 6 * 3600, STAGE_DELETE_REJECTED},
        {"game.pkg", 100 * 86400, 1, 1, 6 * 3600, STAGE_DELETE_REJECTED},
        {"game.pkg", 100 * 86400, 0, 1, -5, STAGE_KEEP}, /* the clock went back: never deleted */
        /* the part being received: only when nothing is being received, and not at once */
        {".ps4mount-upload.part", 7199, 0, 0, 0, STAGE_KEEP},
        {".ps4mount-upload.part", 7200, 0, 0, 0, STAGE_DELETE_PART},
        {".ps4mount-upload.part", 7200, 1, 0, 0, STAGE_KEEP},
        {"lodestar-panel.part", 100 * 86400, 1, 0, 0, STAGE_KEEP},
        {"lodestar-panel.part", 7200, 0, 0, 0, STAGE_DELETE_PART},
        {"ps4mount-panel.part", 7200, 0, 0, 0, STAGE_DELETE_PART},
        /* anything else in the folder is not PS4Mount's to delete */
        {".install-retry", 100 * 86400, 0, 0, 0, STAGE_KEEP},
        {"notes.txt", 100 * 86400, 0, 0, 0, STAGE_KEEP},
        {"game.pkg.bak", 100 * 86400, 0, 0, 0, STAGE_KEEP},
        {"other-tool.part", 100 * 86400, 0, 0, 0, STAGE_KEEP},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        stage_action_t got = stage_action(rows[i].name, rows[i].age, rows[i].receiving, rows[i].rejected, rows[i].rejected_age);
        if (got != rows[i].want)
            printf("  \"%s\" age %ld receiving %d rejected %d age %ld: %d, wanted %d\n", rows[i].name, rows[i].age,
                   rows[i].receiving, rows[i].rejected, rows[i].rejected_age, got, rows[i].want);
        CHECK(got == rows[i].want);
    }

    /* STORE-7: the first retry is due after 10 minutes; later refusals back off to one hour,
     * and the 6 hour retention window stops another retry. */
    CHECK(stage_retry_interval(1) == 600);
    CHECK(stage_retry_interval(2) == 3600);
    CHECK(stage_retry_interval(8) == 3600);
    install_retries_t rs;
    install_retries_init(&rs);
    CHECK(install_retry_mark(&rs, "game.pkg", 1000) == 1);
    const install_retry_t *ri = install_retry_find(&rs, "game.pkg");
    CHECK(ri && ri->first == 1000 && ri->last == 1000 && ri->rejections == 1);
    CHECK(!install_retry_due(ri, 1599));
    CHECK(install_retry_due(ri, 1600));
    CHECK(install_retry_mark(&rs, "game.pkg", 1600) == 2);
    ri = install_retry_find(&rs, "game.pkg");
    CHECK(ri && ri->first == 1000 && ri->last == 1600 && ri->rejections == 2);
    CHECK(!install_retry_due(ri, 5199));
    CHECK(install_retry_due(ri, 5200));
    CHECK(!install_retry_due(ri, 1000 + 6 * 3600));
    CHECK(install_retry_remove(&rs, "game.pkg"));
    CHECK(!install_retry_find(&rs, "game.pkg"));

    /* STORE-7: the durable state file round-trips its records; malformed lines and names that
     * could leave the install folder are not retry evidence. */
    CHECK(install_retry_mark(&rs, "game.pkg", 1000) == 1);
    CHECK(install_retry_mark(&rs, "other game.pkg", 2000) == 1);
    size_t cap = install_retry_format_cap();
    char *text = malloc(cap);
    CHECK(text != NULL);
    int len = text ? install_retries_format(&rs, text, cap) : -1;
    CHECK(len > 0);
    install_retries_t rt;
    install_retries_parse(&rt, text, (size_t)len);
    free(text);
    CHECK(rt.n == 2);
    ri = install_retry_find(&rt, "game.pkg");
    CHECK(ri && ri->first == 1000 && ri->last == 1000 && ri->rejections == 1);
    ri = install_retry_find(&rt, "other game.pkg");
    CHECK(ri && ri->first == 2000 && ri->rejections == 1);
    install_retries_parse(&rt, "bad/name.pkg\t1\t1\t1\nmissing-fields\t1\t1\nneg.pkg\t-1\t1\t1\n"
                               "out-of-order.pkg\t2000\t1000\t1\nvalid.pkg\t1000\t1600\t2\nvalid.pkg\t2000\t2000\t1\n",
                          strlen("bad/name.pkg\t1\t1\t1\nmissing-fields\t1\t1\nneg.pkg\t-1\t1\t1\n"
                                 "out-of-order.pkg\t2000\t1000\t1\nvalid.pkg\t1000\t1600\t2\nvalid.pkg\t2000\t2000\t1\n"));
    CHECK(rt.n == 1);
    ri = install_retry_find(&rt, "valid.pkg");
    CHECK(ri && ri->first == 1000 && ri->last == 1600 && ri->rejections == 2);

    /* STORE-3: every piece of positive install evidence is required; removing any one keeps the copy. */
    CHECK(stage_installed_ok(1, 1, 1, 1, 1234567, 1234567));
    CHECK(!stage_installed_ok(0, 1, 1, 1, 1234567, 1234567)); /* malformed title id */
    CHECK(!stage_installed_ok(1, 0, 1, 1, 1234567, 1234567)); /* mounted or absent, not an internal install */
    CHECK(!stage_installed_ok(1, 1, 0, 1, 1234567, 1234567)); /* no confirmed fresh database row */
    CHECK(!stage_installed_ok(1, 1, 1, 0, 1234567, 1234567)); /* app.pkg missing or not regular */
    CHECK(!stage_installed_ok(1, 1, 1, 1, 1234567, 1234568)); /* size mismatch */
    CHECK(!stage_installed_ok(1, 1, 1, 1, 0, 0));             /* zero bytes is not a whole app */

    char root[96], target[160];
    CHECK(stage_install_paths(PKG_KIND_GAME, "CUSA00001", "UP0000-CUSA00001_00-GAME000000000000",
                              root, sizeof(root), target, sizeof(target)) == 0);
    CHECK(!strcmp(root, "/user/app/CUSA00001") && !strcmp(target, "/user/app/CUSA00001/app.pkg"));
    CHECK(stage_install_paths(PKG_KIND_UPDATE, "CUSA00001", "UP0000-CUSA00001_00-GAME000000000000",
                              root, sizeof(root), target, sizeof(target)) == 0);
    CHECK(!strcmp(root, "/user/patch/CUSA00001") && !strcmp(target, "/user/patch/CUSA00001/patch.pkg"));
    CHECK(stage_install_paths(PKG_KIND_ADDON, "CUSA00001", "UP0000-CUSA00001_00-ADDON00000000000",
                              root, sizeof(root), target, sizeof(target)) == 0);
    CHECK(!strcmp(root, "/user/addcont/CUSA00001") &&
          !strcmp(target, "/user/addcont/CUSA00001/ADDON00000000000/ac.pkg"));
    CHECK(stage_install_paths(PKG_KIND_OTHER, "CUSA00001", "UP0000-CUSA00001_00-GAME000000000000",
                              root, sizeof(root), target, sizeof(target)));
    CHECK(stage_install_paths(PKG_KIND_GAME, "cusa00001", "UP0000-CUSA00001_00-GAME000000000000",
                              root, sizeof(root), target, sizeof(target)));
    CHECK(stage_install_paths(PKG_KIND_ADDON, "CUSA00002", "UP0000-CUSA00001_00-ADDON00000000000",
                              root, sizeof(root), target, sizeof(target))); /* content id is for another game */
    CHECK(stage_install_paths(PKG_KIND_ADDON, "CUSA00001", "UP0000-CUSA00001_00-ADDON0000000000",
                              root, sizeof(root), target, sizeof(target))); /* 35-byte content id */
    CHECK(stage_install_paths(PKG_KIND_ADDON, "CUSA00001", "UP0000-CUSA00001_00-ADDON00/0000000",
                              root, sizeof(root), target, sizeof(target))); /* slash is not path evidence */
}


/* DEL-1 (specs/delete.md): the console-delete path may remove only the exact organized
 * library folder of the game. Anything else is user data or foreign data. */
static void test_delete_target(void) {
    printf("delete: which folder a console delete may remove\n");
    static const struct {
        const char *root, *tid, *dir;
        int ok;
    } rows[] = {
        {"/mnt/usb0", "CUSA00001", "/mnt/usb0/ps4/CUSA00001", 1},
        {"/mnt/ext0", "SLUS20071", "/mnt/ext0/ps4/SLUS20071", 1},
        {"/mnt/usb0", "CUSA00001", "/mnt/usb0/ps4/CUSA00001/", 0},
        {"/mnt/usb0", "CUSA00001", "/mnt/usb0/ps4/cusa00001", 0},
        {"/mnt/usb0", "CUSA00001", "/mnt/usb0/Games/CUSA00001/app.pkg", 0},
        {"/mnt/usb0", "CUSA00001", "/mnt/usb0/ps4/CUSA00002", 0},
        {"/mnt/usb1", "CUSA00001", "/mnt/usb0/ps4/CUSA00001", 0},
        {"/mnt/usb0", "CUSA0001", "/mnt/usb0/ps4/CUSA0001", 0},
        {"/mnt/usb0", "NPXS00001", "/mnt/usb0/ps4/NPXS00001", 0},
        {"/mnt/usb0", "../..", "/mnt/usb0/ps4/../..", 0},
        {NULL, "CUSA00001", "/mnt/usb0/ps4/CUSA00001", 0},
        {"/mnt/usb0", NULL, "/mnt/usb0/ps4/CUSA00001", 0},
        {"/mnt/usb0", "CUSA00001", NULL, 0},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        int got = delete_target_ok(rows[i].root, rows[i].tid, rows[i].dir);
        if (got != rows[i].ok)
            printf("  %s %s %s: %d, wanted %d\n", rows[i].root, rows[i].tid, rows[i].dir, got, rows[i].ok);
        CHECK(got == rows[i].ok);
    }
}

/* DEL-3 (specs/delete.md): the two PS4 delete flows open and keep the delete window;
 * unrelated screens close it. */
static void test_delete_scene(void) {
    printf("delete: which scenes open or keep the delete window\n");
    static const struct {
        const char *scene;
        int kind;
    } rows[] = {
        {"ConfirmContentDeleteScene", 2},
        {"storage_data#application", 2},
        {"storage_data#application_delete", 2}, /* the delete page contains the list page's prefix */
        {"Parent_ContentDeleteScene", 1},
        {"storage management", 1},
        {"OptionMenu : Delete", 1},
        {"Parent_NormalStack", 1},
        {"AppDeleteConfirmScene", 2}, /* inherited PS5 names: harmless, not PS4 evidence */
        {"DeleteDialogScreen", 2},
        {"ReactPopupMenu", 1},
        {"game scene CUSA00001", 0},
        {"main scene", 0},
        {"PSMT00001", 0},
        {"", 0},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        int got = delete_scene_kind(rows[i].scene);
        if (got != rows[i].kind)
            printf("  scene %s: %d, wanted %d\n", rows[i].scene, got, rows[i].kind);
        CHECK(got == rows[i].kind);
    }
}




/* DEL-4 (specs/delete.md): window state decides whether an uninstall-looking kernel event is
 * a user delete. The table includes the ordering cases that previously caused data loss. */
static void test_delete_window(void) {
    printf("delete: when kernel uninstall events are user deletes\n");
    static const struct {
        int kind, open, want;
    } trans[] = {
        {2, 0, 2}, {2, 1, 2}, /* confirmed screens open or refresh the window */
        {1, 1, 1},            /* dialogs keep it open */
        {1, 0, 0},            /* a dialog alone does not open it */
        {0, 1, -1},           /* an unrelated scene closes it */
        {0, 0, 0},
    };
    for (size_t i = 0; i < sizeof(trans) / sizeof(trans[0]); i++) {
        int got = delete_window_transition(trans[i].kind, trans[i].open);
        if (got != trans[i].want)
            printf("  kind %d open %d: %d, wanted %d\n", trans[i].kind, trans[i].open, got, trans[i].want);
        CHECK(got == trans[i].want);
    }
    CHECK(delete_live_scene_kind("ConfirmContentDeleteScene : ShellUI]") == 2);
    CHECK(delete_live_scene_kind("Parent_NormalStack : ShellUI]") == 1);
    CHECK(delete_live_scene_kind("HomeScene : ShellUI]") == 0);
    CHECK(delete_live_scene_kind("HomeScene : ShellUI") == -1);
    CHECK(delete_live_scene_kind(" : ShellUI]") == -1);
    CHECK(delete_live_scene_kind("HomeScene : ]") == -1);
    CHECK(delete_live_scene_kind(NULL) == -1);
    CHECK(delete_mount_allowed(1, 1, 1, 0, 1));
    CHECK(!delete_mount_allowed(0, 1, 1, 0, 1)); /* settings changed during a scan */
    CHECK(!delete_mount_allowed(1, 0, 1, 0, 1)); /* reader lost */
    CHECK(!delete_mount_allowed(1, 1, 0, 0, 1)); /* backlog drained, scene still unknown */
    CHECK(!delete_mount_allowed(1, 1, 1, 1, 1)); /* observed delete scene */
    CHECK(!delete_mount_allowed(1, 1, 1, 0, 0)); /* detach still unverified */
    CHECK(delete_user_event_ok(1, 1));
    CHECK(!delete_user_event_ok(0, 1));
    CHECK(!delete_user_event_ok(1, 0));
    CHECK(!delete_user_event_ok(0, 0));
    CHECK(delete_playgo_event_kind(1, 1, 0) == 2);
    CHECK(delete_playgo_event_kind(1, 1, 1) == 2); /* the base content id is not treated as an add-on */
    CHECK(delete_playgo_event_kind(1, 0, 1) == 1);
    CHECK(delete_playgo_event_kind(1, 0, 0) == 0);
    CHECK(delete_playgo_event_kind(0, 1, 1) == 0); /* panel/system uninstall work is not a user delete */
    CHECK(delete_content_id_plain("UP0000-CUSA00001_00-TESTGAME00000000"));
    CHECK(!delete_content_id_plain("UP0000-CUSA00001_00-../GAME"));
    CHECK(!delete_content_id_plain("UP0000/CUSA00001"));
    CHECK(!delete_content_id_plain(""));

    /* DEL-6: intent waits; only a confirmed registered-to-absent app.db transition
     * commits. An unbound AppUnInstallMainExecute ret = [0] line never commits deletion
     * on its own. Failure and age can only roll generated pending state back. */
    static const struct {
        int report, db, seen;
        long since_report, since_intent, want;
    } pend[] = {
        {-1, 0, 0, 0, 0, 0},  /* no evidence yet */
        {-1, 1, 0, 0, 0, 0},  /* still registered is not failure proof */
        {-1, 2, 0, 0, 0, 0},  /* absence without a seen transition may be pre-existing */
        {-1, 2, 1, 0, 0, 1},  /* normal successful PS4 delete writes no result line */
        {0, 0, 0, 0, 0, 0},   /* unbound zero result with unknown db must NOT delete user files */
        {0, 1, 0, 0, 0, 0},   /* unbound zero result while still registered must NOT delete */
        {0, 1, 1, 0, 0, 0},   /* unbound zero result while still registered (after seen) must NOT delete */
        {0, 2, 0, 0, 0, 0},   /* zero result without confirmed registered->absent transition must NOT delete */
        {0, 2, 1, 0, 0, 1},   /* confirmed app.db transition commits */
        {1, 0, 0, 0, 0, 0},   /* let the database settle after a nonzero result */
        {1, 0, 0, DELETE_RESULT_SETTLE_SEC - 1, 0, 0},
        {1, 0, 0, DELETE_RESULT_SETTLE_SEC, 0, -1},
        {1, 2, 1, DELETE_RESULT_SETTLE_SEC, 0, 1}, /* confirmed transition wins over a confusing rc */
        {1, 2, 0, DELETE_RESULT_SETTLE_SEC, 0, -1},
        {-1, 0, 0, 0, DELETE_PENDING_MAX_SEC - 1, 0},
        {-1, 0, 0, 0, DELETE_PENDING_MAX_SEC, -1}, /* expiry is rollback only */
        {-1, 1, 1, 0, DELETE_PENDING_MAX_SEC, -1},
    };
    for (size_t i = 0; i < sizeof(pend) / sizeof(pend[0]); i++) {
        int got = delete_pending_decision(pend[i].report, pend[i].db, pend[i].seen, pend[i].since_report, pend[i].since_intent);
        if (got != pend[i].want)
            printf("  pending row %zu: %d, wanted %ld\n", i, got, pend[i].want);
        CHECK(got == pend[i].want);
    }
}

/* DEL-5 (specs/delete.md): a valid title id is not ownership. The panel may remove only
 * a title with PS4Mount evidence, and a real internal install always wins over stale state. */
static void test_remove_admission(void) {
    printf("delete: panel removal ownership\n");
    CHECK(remove_owned_ok(0, 1, 0, 0));
    CHECK(remove_owned_ok(0, 0, 1, 0));
    CHECK(remove_owned_ok(0, 0, 0, 1));
    CHECK(remove_owned_ok(0, 1, 1, 1));
    CHECK(!remove_owned_ok(0, 0, 0, 0));
    CHECK(!remove_owned_ok(1, 1, 1, 1));
    CHECK(!remove_owned_ok(1, 0, 0, 0));
    CHECK(remove_detached_ok(0, 0, 0));
    CHECK(!remove_detached_ok(1, 0, 0));
    CHECK(!remove_detached_ok(0, 1, 0));
    CHECK(!remove_detached_ok(0, 0, 1));
}

/* P4N-13 (specs/ps4-native.md): the BGFT parser is strict about the external PDB frame and
 * extracts only the canonical launch metadata used by scans. */
static void test_bgft_info(void) {
    printf("BGFT game task parser\n");
    pkg_t app;
    test_pkg(&app, "UP0000-CUSA00001_00-TESTGAME00000000", 271384576);
    const char *url = "/mnt/usb0/ps4/CUSA00001/app.pkg";
    buf_t json = {0}, b = {0};
    build_app_json(&json, &app, url);
    bgft_task_t t = {0, 0x13520001, 0x00e31e2713ddac1eull, 0xf092, &app, "app.pkg", url, &json, NULL};
    build_bgft_task(&b, &t);
    bgft_info_t info;
    CHECK(bgft_task_parse(b.data, b.len, &info) == 0);
    CHECK(info.records == 41);
    CHECK(info.has_title && !strcmp(info.title_id, "CUSA00001"));
    CHECK(info.has_url && info.url_len == strlen(url) && !memcmp(info.url, url, info.url_len));
    CHECK(info.error_present && info.error == 0);
    CHECK(bgft_info_url_is(&info, url));
    CHECK(!bgft_info_url_is(&info, "/mnt/usb0/ps4/CUSA00001/other.pkg"));
    bgft_info_t longer = info;
    longer.url_len = strlen(url) + 1; /* a trailing NUL is a different length-delimited value */
    CHECK(!bgft_info_url_is(&longer, url));
    char legacy_tid[10] = "";
    CHECK(bgft_legacy_title_id(b.data, b.len, legacy_tid));
    CHECK(!strcmp(legacy_tid, "CUSA00001"));

    uint8_t *bad = mem_alloc(b.len);
    CHECK(bad != NULL);
    memcpy(bad, b.data, b.len);
    bad[0] = 1;
    CHECK(bgft_task_parse(bad, b.len, &info) == -1);
    memcpy(bad, b.data, b.len);
    bad[8] ^= 1; /* first length no longer equals the repeated length */
    CHECK(bgft_task_parse(bad, b.len, &info) == -1);
    memcpy(bad, b.data, b.len);
    CHECK(bgft_task_parse(bad, b.len - 1, &info) == -1);
    mem_free(bad);

    /* Canonical keys present with the wrong width are malformed, not absent. */
    static const uint8_t bad_error_width[] = {
        0, 0, 0, 0,
        0x68, 0, 0, 0, 3, 0, 0, 0, 3, 0, 0, 0,
        1, 2, 3,
    };
    CHECK(bgft_task_parse(bad_error_width, sizeof(bad_error_width), &info) == -1);
    static const uint8_t bad_title_width[] = {
        0, 0, 0, 0,
        0x7c, 0, 0, 0, 8, 0, 0, 0, 8, 0, 0, 0,
        'C', 'U', 'S', 'A', '0', '0', '0', '1',
    };
    CHECK(bgft_task_parse(bad_title_width, sizeof(bad_title_width), &info) == -1);
    buf_free(&json);
    buf_free(&b);
}


static void write_bin(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        CHECK(fwrite(data, 1, len, f) == len);
        CHECK(fclose(f) == 0);
    }
}

static void test_dlcvec(void) {
    printf("registration add-on array growth\n");
    CHECK(dlcvec_next_cap(0, 0, 64) == 10); /* ten 1600-byte descriptors still fit one page */
    CHECK(dlcvec_next_cap(9, 10, 64) == 10);
    CHECK(dlcvec_next_cap(10, 10, 64) == 20);
    CHECK(dlcvec_next_cap(20, 20, 64) == 40);
    CHECK(dlcvec_next_cap(40, 40, 64) == 64);
    CHECK(dlcvec_next_cap(64, 64, 64) == -1);
    CHECK(dlcvec_next_cap(3, 0, 4) == 4); /* a smaller caller cap is never crossed */
}

/* P4N-13 integration (specs/ps4-native.md): one directory load answers title, URL and error
 * queries for every task, including a malformed legacy task, without rereading PDB files. */
static void test_bgft_scan(void) {
    printf("BGFT scan snapshot\n");
    char root[] = "/tmp/ps4mount-bgftscan-XXXXXX";
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    pkg_t app, app2, app3;
    test_pkg(&app, "UP0000-CUSA00001_00-TESTGAME00000000", 271384576);
    test_pkg(&app2, "UP0000-CUSA00002_00-TESTGAME00000000", 271384576);
    test_pkg(&app3, "UP0000-CUSA00004_00-TESTGAME00000000", 271384576);
    const char *url = "/mnt/usb0/ps4/CUSA00001/app.pkg";
    buf_t json = {0}, one = {0}, two = {0}, three = {0};
    build_app_json(&json, &app, url);
    bgft_task_t t = {0, 0x13520001, 1, 0xf000, &app, "app.pkg", url, &json, NULL};
    bgft_task_t t2 = {0, 0x13520001, 1, 0xf002, &app2, "app.pkg", url, &json, NULL};
    bgft_task_t t3 = {0, 0x13520001, 1, 0xf004, &app3, "app.pkg", url, &json, NULL};
    build_bgft_task(&one, &t);
    build_bgft_task(&two, &t2);
    build_bgft_task(&three, &t3);
    /* put a nonzero error in the second task's canonical error record, walking the PDB
     * frame rather than relying on where its key bytes happen to occur */
    int patched = 0;
    for (size_t off = 4; off + 12 <= two.len;) {
        uint32_t key = le32(two.data + off), n = le32(two.data + off + 4);
        if (n != le32(two.data + off + 8) || n > two.len - off - 12)
            break;
        if (key == 0x68 && n == 4) {
            two.data[off + 12] = 0x19;
            patched = 1;
            break;
        }
        off += 12 + n;
    }
    CHECK(patched);
    char dir[256], file[320];
    snprintf(dir, sizeof(dir), "%s/0000f001", root);
    CHECK(mkdir(dir, 0777) == 0);
    snprintf(file, sizeof(file), "%s/d0.pdb", dir);
    write_bin(file, one.data, one.len);
    snprintf(dir, sizeof(dir), "%s/0000f003", root);
    CHECK(mkdir(dir, 0777) == 0);
    snprintf(file, sizeof(file), "%s/d0.pdb", dir);
    write_bin(file, two.data, two.len);
    const char legacy[] = "xx/user/app/CUSA00003/app.pkg yy";
    snprintf(dir, sizeof(dir), "%s/0000f005", root);
    CHECK(mkdir(dir, 0777) == 0);
    snprintf(file, sizeof(file), "%s/d0.pdb", dir);
    write_bin(file, legacy, sizeof(legacy) - 1);
    snprintf(dir, sizeof(dir), "%s/0000f000", root); /* install task id: outside the game range */
    CHECK(mkdir(dir, 0777) == 0);
    bgftscan_t scan;
    bgftscan_init(&scan);
    bgftscan_load(&scan, root, 0xf001, 0xffff);
    CHECK(scan.usable);
    CHECK(scan.count == 3);
    CHECK(scan.dirs_scanned == 4); /* P4N-22: 0xf000..0xf005 */
    CHECK(scan.pdb_reads == 3);
    CHECK(scan.pdb_bytes == (uint64_t)(one.len + two.len + sizeof(legacy) - 1));
    /* occupancy is physical directory evidence, not successful parsing: the install id
     * 0xf000 has no d0.pdb here but still makes its pair unavailable */
    CHECK(bgftscan_id_used(&scan, 0xf000));
    CHECK(bgftscan_id_used(&scan, 0xf001));
    CHECK(!bgftscan_id_used(&scan, 0xf002));
    /* BGFT-4: installer ids taken after the snapshot are occupied even before their task
     * directories exist. 0xf07b therefore must not be handed to a game. */
    bgft_taken_t taken = {0};
    CHECK(bgftscan_alloc_id(&scan, &taken, root, 0xf001, 0xffff) == 0xf007);
    for (uint32_t id = 0xf078; id <= 0xf07c; id++)
        bgft_taken_add(&taken, id);
    CHECK(bgftscan_alloc_id(&scan, &taken, root, 0xf001, 0xffff) == 0xf07f);
    scan.usable = 0; /* same answer from direct directory evidence plus reservations */
    CHECK(bgftscan_alloc_id(&scan, &taken, root, 0xf001, 0xffff) == 0xf07f);
    scan.usable = 1;
    const bgftscan_entry_t *e = bgftscan_find(&scan, "CUSA00001");
    CHECK(e && e->id == 0xf001 && !e->malformed);
    CHECK(bgftscan_names(e, url));
    CHECK(!bgftscan_names(e, "/mnt/usb0/ps4/CUSA00001/other.pkg"));
    CHECK(e && e->error == 0);
    e = bgftscan_find(&scan, "CUSA00002");
    CHECK(e && e->id == 0xf003 && e->error == 0x19);
    e = bgftscan_find(&scan, "CUSA00003");
    CHECK(e && e->malformed && e->error != 0);
    CHECK(!bgftscan_names(e, "/user/app/CUSA00003/app.pkg"));
    CHECK(!bgftscan_find(&scan, "CUSA00009"));
    /* REG-14: an add-on's install task naming the same title is not the game's task */
    snprintf(dir, sizeof(dir), "%s/0000f007", root);
    CHECK(mkdir(dir, 0777) == 0);
    snprintf(file, sizeof(file), "%s/d0.pdb", dir);
    write_bin(file, three.data, three.len);
    snprintf(file, sizeof(file), "%s/ac.pbm", dir);
    write_bin(file, "x", 1);
    bgftscan_load(&scan, root, 0xf001, 0xffff);
    CHECK(scan.count == 3 && !bgftscan_find(&scan, "CUSA00004") && bgftscan_id_used(&scan, 0xf007));
    CHECK(unlink(file) == 0);
    snprintf(file, sizeof(file), "%s/d0.pdb", dir);
    CHECK(unlink(file) == 0 && rmdir(dir) == 0);
    bgftscan_load(&scan, root, 0xf001, 0xffff);
    /* BGFT-1/2: bytes written during the epoch are indexed synchronously, and removal by
     * task id drops only that task. */
    CHECK(bgftscan_update(&scan, 0xf007, one.data, one.len));
    CHECK(scan.count == 4);
    CHECK(bgftscan_id_used(&scan, 0xf007));
    e = bgftscan_find(&scan, "CUSA00001");
    CHECK(e && e->id == 0xf001); /* the first task with that title remains first */
    bgftscan_remove_id(&scan, 0xf007);
    CHECK(scan.count == 3);
    CHECK(!bgftscan_id_used(&scan, 0xf007));
    CHECK(bgftscan_update(&scan, 0xf001, three.data, three.len));
    e = bgftscan_find(&scan, "CUSA00004");
    CHECK(e && e->id == 0xf001 && !e->malformed);
    CHECK(!bgftscan_find(&scan, "CUSA00001"));
    bgftscan_free(&scan);
    CHECK(scan.entries == NULL && scan.count == 0 && !scan.usable);

    /* enough extra valid tasks to cross the scanner's initial allocation growth boundary */
    for (int i = 0; i < 20; i++) {
        snprintf(dir, sizeof(dir), "%s/0000f1%02x", root, i * 2 + 1);
        CHECK(mkdir(dir, 0777) == 0);
        snprintf(file, sizeof(file), "%s/d0.pdb", dir);
        write_bin(file, one.data, one.len);
    }
    bgftscan_load(&scan, root, 0xf001, 0xffff);
    CHECK(scan.usable);
    CHECK(scan.count == 23);
    CHECK(scan.capacity >= scan.count);
    bgftscan_free(&scan);

    char cmd[384];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
    CHECK(system(cmd) == 0);
    buf_free(&json);
    buf_free(&one);
    buf_free(&two);
    buf_free(&three);
}

/* PANEL-4 (specs/panel.md): the unauthenticated panel's write boundary is the exact set of
 * local IPv4 networks. These rows include every mask boundary. */
static void test_web_net(void) {
    printf("panel: which network peers may write\n");
#define IP(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
    static const struct {
        uint32_t addr;
        int ok;
    } rows[] = {
        {IP(9, 255, 255, 255), 0}, {IP(10, 0, 0, 0), 1}, {IP(10, 255, 255, 255), 1}, {IP(11, 0, 0, 0), 0},
        {IP(126, 255, 255, 255), 0}, {IP(127, 0, 0, 1), 1}, {IP(128, 0, 0, 0), 0},
        {IP(172, 15, 255, 255), 0}, {IP(172, 16, 0, 0), 1}, {IP(172, 31, 255, 255), 1}, {IP(172, 32, 0, 0), 0},
        {IP(192, 167, 255, 255), 0}, {IP(192, 168, 0, 1), 1}, {IP(192, 168, 255, 255), 1}, {IP(192, 169, 0, 0), 0},
        {IP(169, 253, 255, 255), 0}, {IP(169, 254, 0, 1), 1}, {IP(169, 255, 0, 0), 0},
        {IP(100, 63, 255, 255), 0}, {IP(100, 64, 0, 0), 1}, {IP(100, 127, 255, 255), 1}, {IP(100, 128, 0, 0), 0},
        {IP(8, 8, 8, 8), 0}, {IP(0, 0, 0, 0), 0}, {IP(255, 255, 255, 255), 0},
    };
#undef IP
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        int got = web_net_ok(rows[i].addr);
        if (got != rows[i].ok)
            printf("  0x%08x: %d, wanted %d\n", rows[i].addr, got, rows[i].ok);
        CHECK(got == rows[i].ok);
    }
}


/* MNT-1, MNT-2, MNT-3, MNT-4 (specs/mount.md): what proves a nullfs layer is PS4Mount's,
 * and when an observed stack may be replaced, detached or must be left alone. */
static void test_mountplan(void) {
    printf("mount ownership and fail-closed mount decisions\n");
    char tid[10];
    CHECK(mount_target_kind("/user/app/CUSA00001", tid) == MOUNT_TARGET_APP && !strcmp(tid, "CUSA00001"));
    CHECK(mount_target_kind("/user/patch/CUSA00001", tid) == MOUNT_TARGET_PATCH);
    CHECK(mount_target_kind("/user/addcont/CUSA00001", tid) == MOUNT_TARGET_ADDCONT);
    CHECK(mount_target_kind("/user/app/CUSA00001/extra", NULL) == MOUNT_TARGET_NONE);
    CHECK(mount_target_kind("/user/app/cusa00001", NULL) == MOUNT_TARGET_NONE);
    CHECK(mount_target_kind("/data/PCSX2/games", NULL) == MOUNT_TARGET_NONE);

    const char *target = "/user/app/CUSA00001";
    const char *expected = "/system_data/lodestar/app/CUSA00001";
    CHECK(mount_layer_owner(target, expected, "nullfs", expected, NULL) == MOUNT_OWNER_EXACT);
    CHECK(mount_layer_owner(target, expected, "nullfs", "/mnt/usb0/ps4/CUSA00001", "/mnt/usb0/ps4/CUSA00001") ==
          MOUNT_OWNER_LEGACY);
    CHECK(mount_layer_owner("/user/patch/CUSA00001", expected, "nullfs", "/mnt/usb0/ps4/CUSA00001",
                            "/mnt/usb0/ps4/CUSA00001") == MOUNT_OWNER_LEGACY);
    CHECK(mount_layer_owner("/user/addcont/CUSA00001", expected, "nullfs", "/mnt/usb0/ps4/CUSA00001",
                            "/mnt/usb0/ps4/CUSA00001") == MOUNT_OWNER_FOREIGN);
    CHECK(mount_layer_owner(target, expected, "nullfs", "/mnt/usb0/ps4/CUSA00001", NULL) == MOUNT_OWNER_FOREIGN);
    CHECK(mount_layer_owner(target, expected, "nullfs", "/mnt/usb0/ps4/CUSA00001", "/mnt/usb0/ps4/CUSA00002") ==
          MOUNT_OWNER_FOREIGN);
    CHECK(mount_layer_owner(target, expected, "nullfs", "/system_data/lodestar/app/CUSA00002", NULL) ==
          MOUNT_OWNER_FOREIGN);
    CHECK(mount_layer_owner(target, expected, "exfat", expected, NULL) == MOUNT_OWNER_FOREIGN);
    CHECK(mount_layer_owner("/user/app/CUSA00001/extra", expected, "nullfs", expected, NULL) == MOUNT_OWNER_FOREIGN);
    CHECK(!mount_owner_owned(MOUNT_OWNER_FOREIGN));
    CHECK(mount_owner_owned(MOUNT_OWNER_EXACT));
    CHECK(mount_owner_owned(MOUNT_OWNER_LEGACY));

    static const struct {
        int table, layers, top, exact, owned, all, prepare, detach;
    } rows[] = {
        /* no observation: never mutate */
        {0, 0, 0, 0, 0, 0, MOUNT_PREPARE_UNKNOWN, MOUNT_STEP_UNKNOWN},
        {0, 1, 1, 1, 1, 1, MOUNT_PREPARE_UNKNOWN, MOUNT_STEP_UNKNOWN},
        /* empty table */
        {1, 0, 0, 0, 0, 1, MOUNT_PREPARE_MOUNT, MOUNT_STEP_DONE},
        /* a live top missing from the table is inconsistency, not absence */
        {1, 0, 1, 0, 1, 1, MOUNT_PREPARE_UNKNOWN, MOUNT_STEP_UNKNOWN},
        {1, 0, 1, 1, 1, 1, MOUNT_PREPARE_UNKNOWN, MOUNT_STEP_UNKNOWN},
        /* exact live top is already mounted */
        {1, 1, 1, 1, 1, 1, MOUNT_PREPARE_ALREADY, MOUNT_STEP_UNMOUNT},
        /* live owned non-exact top may be replaced or detached */
        {1, 1, 1, 0, 1, 1, MOUNT_PREPARE_UNMOUNT, MOUNT_STEP_UNMOUNT},
        /* live foreign top blocks even when lower layers are owned */
        {1, 2, 1, 0, 0, 0, MOUNT_PREPARE_REFUSE, MOUNT_STEP_REFUSE},
        /* a foreign lower layer makes replacement impossible: routine mount refuses without
         * disturbing the owned top, while delete still strips owned exposure first */
        {1, 2, 1, 0, 1, 0, MOUNT_PREPARE_REFUSE, MOUNT_STEP_UNMOUNT},
        /* invisible top: safe only when every visible layer is owned */
        {1, 1, 0, 0, 0, 1, MOUNT_PREPARE_UNMOUNT, MOUNT_STEP_UNMOUNT},
        {1, 2, 0, 0, 0, 0, MOUNT_PREPARE_REFUSE, MOUNT_STEP_REFUSE},
        /* exact beneath a foreign live top is not reachable and does not count as mounted */
        {1, 2, 1, 0, 0, 0, MOUNT_PREPARE_REFUSE, MOUNT_STEP_REFUSE},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        int prepare = mount_prepare_step(rows[i].table, rows[i].layers, rows[i].top, rows[i].exact, rows[i].owned,
                                         rows[i].all);
        int detach = mount_detach_step(rows[i].table, rows[i].layers, rows[i].top, rows[i].owned, rows[i].all);
        if (prepare != rows[i].prepare || detach != rows[i].detach)
            printf("  row %zu: prepare %d wanted %d, detach %d wanted %d\n", i, prepare, rows[i].prepare, detach,
                   rows[i].detach);
        CHECK(prepare == rows[i].prepare);
        CHECK(detach == rows[i].detach);
    }
}


/* DEL-7 (specs/delete.md): .removed filenames are state input, and only a valid marker's
 * own embedded title id may decide which DLC retention it clears. */
static void test_retention_marks(void) {
    printf("retention: which .removed markers belong to a title\n");
    char tid[10];
    CHECK(retention_marker("CUSA00001.removed", tid) == RETENTION_MARK_BASE && !strcmp(tid, "CUSA00001"));
    CHECK(retention_marker("UP0000-CUSA00001_00-ADDON00000000000.removed", tid) == RETENTION_MARK_DLC &&
          !strcmp(tid, "CUSA00001"));
    CHECK(retention_marker("EP0001-CUSA00002_00-ADDON00000000000.removed", tid) == RETENTION_MARK_DLC &&
          !strcmp(tid, "CUSA00002"));
    CHECK(retention_clear_dlc_for_tid("UP0000-CUSA00001_00-ADDON00000000000.removed", "CUSA00001"));
    CHECK(!retention_clear_dlc_for_tid("UP0000-CUSA00001_00-ADDON00000000000.removed", "CUSA00002"));
    CHECK(!retention_clear_dlc_for_tid("CUSA00001.removed", "CUSA00001")); /* base markers are not DLC */
    CHECK(!retention_clear_dlc_for_tid("UP0000-CUSA00001_00-ADDON000/00000.removed", "CUSA00001"));
    static const char *bad[] = {
        "cusa00001.removed", "CUSA00001.removedx", "xCUSA00001.removed", "CUSA00001.remove",
        "UP0000-CUSA00001_00-ADDON0000000000.removed",  /* 35-byte content id */
        "UP0000-CUSA00001_00-ADDON000000000000.removed", /* 37-byte content id */
        "UP0000-CUSA00001_00-ADDON00000000..removed",
        "UP0000-CUSA00001_00-ADDON000/00000.removed",
        "UP0000-cusa00001_00-ADDON0000000000.removed",
        "", ".removed",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (retention_marker(bad[i], tid) != RETENTION_MARK_NONE)
            printf("  bad marker accepted: %s\n", bad[i]);
        CHECK(retention_marker(bad[i], tid) == RETENTION_MARK_NONE);
    }
}


/* REST-2/3/4 (specs/restore.md): state cleanup follows the per-title uninstall commit, and
 * origin.txt paths are external input that must stay relative to the drive root. */
static void test_restore_plan(void) {
    printf("restore: commit ordering and original path admission\n");
    CHECK(!restore_clear_state_ok(0, 0));  /* never unregistered */
    CHECK(!restore_clear_state_ok(0, 1));  /* failed before the commit boundary */
    CHECK(restore_clear_state_ok(1, 0));   /* unregistered, every move that existed succeeded */
    CHECK(!restore_clear_state_ok(1, 1));  /* unregistered but a pkg could not move: stay suppressed */
    static const char *good[] = {
        "Game.pkg", "games/My Game [v1.00].pkg", "a/.hidden/file.pkg", "d1/d2/d3/update.pkg",
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++)
        CHECK(restore_orig_path_ok(good[i]));
    static const char *bad[] = {
        "", "/Game.pkg", "\\Game.pkg", "a\\Game.pkg", "../Game.pkg", "a/../Game.pkg",
        "./Game.pkg", "a/./Game.pkg", ".", "..", "a//Game.pkg", "a/", "/",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (restore_orig_path_ok(bad[i]))
            printf("  unsafe restore path accepted: %s\n", bad[i]);
        CHECK(!restore_orig_path_ok(bad[i]));
    }
}

static void test_emu(void) {
    printf("emulators: which names are mounted over the console's folders\n");
    CHECK(emu_mount_step(1, 1, 1, 0, 0, 0, 0) == EMU_STEP_ALREADY);
    CHECK(emu_mount_step(1, 1, 0, 1, 0, 0, 0) == EMU_STEP_MKDIR_MOUNT);
    CHECK(emu_mount_step(1, 1, 0, 0, 0, 1, 1) == EMU_STEP_MOUNT);
    CHECK(emu_mount_step(1, 1, 0, 0, 0, 1, 0) == EMU_STEP_REFUSE); /* console files are never hidden */
    CHECK(emu_mount_step(1, 1, 0, 0, 0, 0, 0) == EMU_STEP_REFUSE); /* not a real folder */
    CHECK(emu_mount_step(1, 1, -1, 0, 0, 1, 1) == EMU_STEP_REFUSE); /* foreign mount */
    CHECK(emu_mount_step(1, 1, 0, 0, 1, 0, 0) == EMU_STEP_REFUSE); /* unknown stat error is not absence */
    CHECK(emu_mount_step(1, 0, 0, 1, 0, 0, 0) == EMU_STEP_REFUSE); /* start the app once first */
    CHECK(emu_mount_step(0, 1, 0, 1, 0, 0, 0) == EMU_STEP_REFUSE);

    CHECK(emu_mount_owned("/mnt/usb0", "/mnt/usb0/Lodestar/emulators/PCSX2/games", "/data/PCSX2/games"));
    CHECK(emu_mount_owned("/mnt/ext1", "/mnt/ext1/Lodestar/emulators/retro/bios", "/data/retro/bios"));
    CHECK(!emu_mount_owned("/mnt/usb0", "/mnt/usb0/Lodestar/emulators/PCSX2/games", "/data/PCSX2/roms"));
    CHECK(!emu_mount_owned("/mnt/usb0", "/mnt/usb0x/Lodestar/emulators/PCSX2/games", "/data/PCSX2/games"));
    CHECK(!emu_mount_owned("/mnt/usb0", "/mnt/usb0/Lodestar/emulators/PCSX2/games/extra", "/data/PCSX2/games"));
    CHECK(!emu_mount_owned("/mnt/usb0", "/mnt/usb0/Lodestar/emulators/PCSX2/games", "/user/data/PCSX2/games"));

    CHECK(emu_stale_unmount_ok(0, 0, 1));  /* source gone, single layer */
    CHECK(emu_stale_unmount_ok(0, 1, 1));  /* disconnected/dead layer */
    CHECK(!emu_stale_unmount_ok(1, 0, 1)); /* live source */
    CHECK(!emu_stale_unmount_ok(0, 0, 0)); /* table cannot prove the layer count */
    CHECK(!emu_stale_unmount_ok(0, 0, 2)); /* another layer is above or below */
    static const struct {
        const char *name;
        int ok;
    } names[] = {
        {"PS4SX2", 1}, {"roms", 1}, {"my roms_2.0-b", 1}, {"a", 1},
        {"", 0}, {".", 0}, {"..", 0}, {".hidden", 0},
        {"a/b", 0}, {"../x", 0}, {"/etc", 0}, {"a\\b", 0}, {"a\nb", 0}, {"caf\xc3\xa9", 0},
        {"123456789012345678901234567890123456789012345678", 1},  /* 48 */
        {"1234567890123456789012345678901234567890123456789", 0}, /* 49 */
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (emu_name_ok(names[i].name) != names[i].ok)
            printf("  name \"%s\" wanted %d\n", names[i].name, names[i].ok);
        CHECK(emu_name_ok(names[i].name) == names[i].ok);
    }
    char out[128];
    CHECK(emu_target("PS4SX2", "roms", out, sizeof(out)) == 0 && !strcmp(out, "/data/PS4SX2/roms"));
    CHECK(emu_target("PS4SX2", "..", out, sizeof(out)) == -1);
    CHECK(emu_target("..", "roms", out, sizeof(out)) == -1);
    /* the folders PS4Mount and the system use, in any case */
    const char *reserved[] = {"PS4Mount", "ps4mount", "Lodestar", "lodestar", "PS4", "pkg", "GoldHEN", "goldhen", "payloads", "PAYLOADS"};
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++)
        CHECK(emu_target(reserved[i], "roms", out, sizeof(out)) == -1);
    CHECK(emu_target("PS4Mounts", "roms", out, sizeof(out)) == 0); /* only the exact names */
    char tiny[16];
    CHECK(emu_target("PS4SX2", "roms", tiny, sizeof(tiny)) == -1); /* does not fit: not cut */
    /* the folder the games searches leave alone, and nothing else */
    CHECK(emu_is_dir("/mnt/usb0/Lodestar/emulators"));
    CHECK(emu_is_dir("/mnt/usb0/lodestar/Emulators"));
    CHECK(!emu_is_dir("/mnt/usb0/Lodestar/emulators2"));
    CHECK(!emu_is_dir("/mnt/usb0/Lodestar/Games/emulators"));
    CHECK(!emu_is_dir("Lodestar/emulators/PS4SX2"));
    CHECK(!emu_is_dir(""));
}


/* WEBAPI-4 (specs/webapi.md): scan requests arriving during a scan survive end-of-scan
 * scheduling, and manual requests are consumed exactly once unless the scan never ran. */
static void test_scanreq(void) {
    printf("scan requests: cross-thread intent ordering\n");
    CHECK(scanreq_period(0) == SCANREQ_IDLE_SECONDS);
    CHECK(scanreq_period(1) == SCANREQ_GAMEPLAY_SECONDS);
    CHECK(SCANREQ_IDLE_SECONDS == 10 && SCANREQ_GAMEPLAY_SECONDS == 10); /* P4N-20: always responsive 10 s */
    CHECK(!strcmp(scanreq_trigger_name(SCAN_TRIG_DRIVE), "drive"));
    scanreq_t q;
    scanreq_init(&q);
    CHECK(scanreq_due(&q, 0)); /* the first scan is due at start */
    int manual = -1, hard = -1;
    unsigned seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 0 && hard == 0);
    scanreq_finish(&q, seq, 10, 10);
    CHECK(!scanreq_due(&q, 19) && scanreq_due(&q, 20));

    scanreq_init(&q);
    seq = scanreq_begin(&q, &manual, &hard);
    scanreq_finish(&q, seq, 10, scanreq_period(1));
    CHECK(!scanreq_due(&q, 19) && scanreq_due(&q, 20)); /* P4N-20: no 120 s throttle */
    /* USB hot-plug wakes immediately even before the 10 s routine timer expires. */
    scanreq_request_why(&q, 0, SCAN_TRIG_DRIVE);
    CHECK(scanreq_due(&q, 11));

    scanreq_request(&q, 1);
    CHECK(scanreq_due(&q, 1));
    seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 1);
    seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 0); /* consumed by one epoch only */

    scanreq_init(&q);
    scanreq_request(&q, 1);
    seq = scanreq_begin(&q, &manual, &hard);
    scanreq_request(&q, 0); /* an upload finishes while the scan is still walking */
    scanreq_finish(&q, seq, 30, 10);
    CHECK(scanreq_due(&q, 30)); /* not overwritten by routine scheduling */

    scanreq_init(&q);
    scanreq_request(&q, 1);
    seq = scanreq_begin(&q, &manual, &hard);
    scanreq_keep_request(&q, manual, hard); /* app.db unreadable: the scan never ran */
    scanreq_finish(&q, seq, 40, 10);
    CHECK(!scanreq_due(&q, 41)); /* no immediate retry loop */
    seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 1); /* but the next scheduled scan is still fresh/manual */

    scanreq_init(&q);
    scanreq_request_hard(&q);
    CHECK(scanreq_due(&q, 1));
    seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 1 && hard == 1); /* owner invalidates inside this epoch */
    seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 0 && hard == 0); /* consumed once */

    scanreq_init(&q);
    scanreq_request_hard(&q);
    seq = scanreq_begin(&q, &manual, &hard);
    scanreq_keep_request(&q, manual, hard); /* app.db unreadable: the epoch never ran */
    scanreq_finish(&q, seq, 50, 10);
    seq = scanreq_begin(&q, &manual, &hard);
    CHECK(manual == 1 && hard == 1); /* hard invalidation is not lost either */

    /* P4N-22: trigger reason classification across startup, routine and explicit intents */
    scan_trigger_t trig = SCAN_TRIG_ROUTINE;
    scanreq_init(&q);
    seq = scanreq_begin_why(&q, &manual, &hard, &trig);
    CHECK(trig == SCAN_TRIG_STARTUP && !strcmp(scanreq_trigger_name(trig), "startup"));
    scanreq_finish(&q, seq, 10, 10);
    seq = scanreq_begin_why(&q, &manual, &hard, &trig);
    CHECK(trig == SCAN_TRIG_ROUTINE && !strcmp(scanreq_trigger_name(trig), "routine"));
    scanreq_request_why(&q, 1, SCAN_TRIG_UPLOAD);
    seq = scanreq_begin_why(&q, &manual, &hard, &trig);
    CHECK(manual == 1 && trig == SCAN_TRIG_UPLOAD && !strcmp(scanreq_trigger_name(trig), "upload"));
    scanreq_request_why(&q, 1, SCAN_TRIG_LINKS);
    seq = scanreq_begin_why(&q, &manual, &hard, &trig);
    CHECK(manual == 1 && trig == SCAN_TRIG_LINKS && !strcmp(scanreq_trigger_name(trig), "links"));
    scanreq_request_hard(&q);
    scanreq_request_why(&q, 0, SCAN_TRIG_CONFIG); /* must not downgrade hard trigger */
    seq = scanreq_begin_why(&q, &manual, &hard, &trig);
    CHECK(manual == 1 && hard == 1 && trig == SCAN_TRIG_HARD);
    scanreq_keep_request_why(&q, manual, hard, trig);
    seq = scanreq_begin_why(&q, &manual, &hard, &trig);
    CHECK(manual == 1 && hard == 1 && trig == SCAN_TRIG_HARD);
}

/* P4N-21 (specs/ps4-native.md): dotfiles and macOS AppleDouble sidecars are never PKG
 * adoption candidates; they are skipped before stat/pkg_open. */
static void test_scanfilter(void) {
    printf("scan filter: dotfiles and AppleDouble sidecars rejected\n");
    static const struct {
        const char *name;
        int cand;
        int ad;
    } cases[] = {
        {"game.pkg", 1, 0},
        {"UPDATE.PKG", 1, 0},
        {"a.pkg", 1, 0},
        {"game.v1.05.Pkg", 1, 0},
        {"_game.pkg", 1, 0},
        {"", 0, 0},
        {".", 0, 0},
        {"..", 0, 0},
        {".pkg", 0, 0},
        {".hidden.pkg", 0, 0},
        {".DS_Store", 0, 0},
        {"._.pkg", 0, 1},
        {"._game.pkg", 0, 1},
        {"._[SPSX]-COD.Black.Ops.3-CUSA02624-EUR-Game-PS4.pkg", 0, 1},
        {"._DRAGON.BALL.FighterZ_CUSA08992_Broly.PKG", 0, 1},
        {"._archive.rar", 0, 0},
        {"game.pkg.part", 0, 0},
        {"game.rar", 0, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (scan_pkg_candidate(cases[i].name) != cases[i].cand)
            printf("  candidate(\"%s\") wanted %d\n", cases[i].name, cases[i].cand);
        CHECK(scan_pkg_candidate(cases[i].name) == cases[i].cand);
        if (scan_is_appledouble_pkg(cases[i].name) != cases[i].ad)
            printf("  appledouble(\"%s\") wanted %d\n", cases[i].name, cases[i].ad);
        CHECK(scan_is_appledouble_pkg(cases[i].name) == cases[i].ad);
    }
    CHECK(scan_pkg_candidate(NULL) == 0);
    CHECK(scan_is_appledouble_pkg(NULL) == 0);
}

/* P4N-22 (specs/ps4-native.md): compact key=value telemetry formatting and USB path
 * accounting for scan epochs and /api/games. */
static void test_telemetry(void) {
    printf("telemetry: scan epoch and /api/games key=value lines\n");
    CHECK(is_usb_storage_path("/mnt/usb0/ps4/CUSA23827/app.pkg"));
    CHECK(is_usb_storage_path("/mnt/ext1/PS4Mount/game.pkg"));
    CHECK(!is_usb_storage_path("/data/ps4/CUSA23827/app.pkg"));
    CHECK(!is_usb_storage_path("/user/app/CUSA23827/app.pkg"));
    CHECK(!is_usb_storage_path(NULL));

    scan_metrics_t sm;
    memset(&sm, 0, sizeof(sm));
    sm.seq = 7;
    sm.trigger = SCAN_TRIG_ROUTINE;
    sm.gameplay_running = 1;
    sm.wall_ms = 42;
    sm.usb_stat = 10;
    sm.usb_open = 1;
    sm.usb_read = 2;
    sm.usb_bytes = 4096;
    sm.adopt_cand = 3;
    sm.adopt_appledouble = 82;
    fp_counts_note_stat(&sm.fp, FP_STAT_APP, "/mnt/usb0/ps4/CUSA23827/app.pkg");
    fp_counts_note_stat(&sm.fp, FP_STAT_PATCH, "/mnt/usb0/ps4/CUSA23827/patch.pkg");
    fp_counts_note_stat(&sm.fp, FP_STAT_BADPATCH, "/data/ps4mount/CUSA23827.badpatch");
    fp_counts_note_stat(&sm.fp, FP_STAT_AC, "/mnt/usb0/ps4/CUSA23827/addcont/CUSA23827/L1/ac.pkg");
    fp_counts_note_usb_io(&sm.fp, "/mnt/usb0/ps4/CUSA23827/app.pkg", 3, 8192);
    fp_counts_note_usb_io(&sm.fp, "/data/ps4/CUSA00001/app.pkg", 5, 16384); /* internal: ignored */
    sm.hold_ready = 37;
    sm.bgft_dirs = 33;
    sm.bgft_pdb_reads = 33;
    sm.bgft_pdb_bytes = 41258;
    sm.mount_reads = 3;

    char line[512];
    scan_metrics_format(&sm, line, sizeof(line));
    CHECK(strstr(line, "[scan] epoch seq=7 trigger=routine gameplay=1 wall_ms=42 ") != NULL);
    CHECK(strstr(line, "usb_stat=13 ") != NULL); /* 10 + 3 USB fp stats (not badpatch) */
    CHECK(strstr(line, "usb_open=2 usb_read=5 usb_bytes=12288 ") != NULL);
    CHECK(strstr(line, "adopt_cand=3 adopt_appledouble=82 ") != NULL);
    CHECK(strstr(line, "fp_app=1 fp_patch=1 fp_badpatch=1 fp_ac=1 ") != NULL);
    CHECK(strstr(line, "hold_ready=37 bgft_dirs=33 bgft_pdb_reads=33 bgft_pdb_bytes=41258 mount_reads=3") != NULL);

    api_games_metrics_t am;
    memset(&am, 0, sizeof(am));
    am.wall_ms = 19;
    am.titles = 21;
    fp_counts_note_stat(&am.fp, FP_STAT_APP, "/mnt/usb0/ps4/CUSA23827/app.pkg");
    fp_counts_note_stat(&am.fp, FP_STAT_PATCH, "/mnt/usb0/ps4/CUSA23827/patch.pkg");
    fp_counts_note_stat(&am.fp, FP_STAT_AC, "/mnt/usb0/ps4/CUSA23827/addcont/CUSA23827/L1/ac.pkg");
    am.fp.cache_miss = 1;
    api_games_metrics_format(&am, line, sizeof(line));
    CHECK(!strcmp(line, "[api] games wall_ms=19 titles=21 usb_stats=3 fp_app=1 fp_patch=1 fp_ac=1 cache_miss=1"));
}

/* P4N-31 (specs/ps4-native.md): instance lock conflict classification. */
static void test_lock_conflict(void) {
    printf("lock port 9032 conflict classification\n");
    const char *lodestar_reply = "HTTP/1.0 200 OK\r\nContent-Type: application/json\r\n\r\n"
                                 "{\"product\":\"Lodestar\",\"version\":\"Lodestar 0.1.2\"}";
    CHECK(lock_conflict_classify(EADDRINUSE, lodestar_reply) == LOCK_CONFLICT_LODESTAR_RUNNING);
    CHECK(lock_conflict_classify(EADDRINUSE, "") == LOCK_CONFLICT_OTHER_OR_UNKNOWN);
    CHECK(lock_conflict_classify(EADDRINUSE, NULL) == LOCK_CONFLICT_OTHER_OR_UNKNOWN);
    CHECK(lock_conflict_classify(EADDRINUSE, "{\"product\":\"Other\"}") == LOCK_CONFLICT_OTHER_OR_UNKNOWN);
    CHECK(lock_conflict_classify(EACCES, lodestar_reply) == LOCK_CONFLICT_SYS_ERROR);
    CHECK(lock_conflict_classify(EPERM, NULL) == LOCK_CONFLICT_SYS_ERROR);
}

int main(void) {
    test_crypto();
    test_app_json();
    test_pbm();
    test_pfs_pbm();
    test_pdb_version();
    test_ac_pdb();
    test_bgft_task();
    test_bgft_info();
    test_dlcvec();
    test_bgft_scan();
    test_pkg_reader();
    test_check();
    test_lang();
    test_license();
    test_sfo();
    test_pkg_meta();
    test_origin();
    test_autorun();
    test_stage();
    test_delete_target();
    test_delete_scene();
    test_delete_window();
    test_remove_admission();
    test_web_net();
    test_mountplan();
    test_retention_marks();
    test_restore_plan();
    test_emu();
    test_scanreq();
    test_scanfilter();
    test_telemetry();
    test_lock_conflict();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
