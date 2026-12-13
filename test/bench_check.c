/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host replay of the bounded body copy + package decision in POST /api/check.
 * Run via test/bench-transfer.sh. No console, network, or user package writes. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "catalog.h"
#include "check.h"
#include "durable.h"
#include "pkgmake.h"

/* Count the exact mapped lengths, including mem.c page rounding, not process RSS. */
static size_t live, peak;
static void *track_map(void *p, size_t n, int prot, int flags, int fd, off_t off) {
    void *m = mmap(p, n, prot, flags, fd, off);
    if (m != MAP_FAILED && (live += n) > peak)
        peak = live;
    return m;
}
static int track_unmap(void *p, size_t n) {
    assert(n <= live);
    live -= n;
    return munmap(p, n);
}
#define mmap track_map
#define munmap track_unmap
#include "mem.c"

static double ms(clockid_t clock) {
    struct timespec t;
    assert(!clock_gettime(clock, &t));
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static int compare(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Replay the distribution in the local 2026-11-30 games snapshot, using only
 * synthetic packages and IDs. Both revisions walk exactly the same files. */
static void catalog_bench(void) {
    static const int dlc[] = {0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 2, 3, 6, 6, 33};
    if (!mkdir("library", 0700)) {
        for (int i = 0; i < 21; i++) {
            for (int j = -1; j <= dlc[i]; j++) {
                if (j == 0 && i < 5)
                    continue;
                char path[80], cid[64];
                snprintf(path, sizeof(path), "library/%d-%d.pkg", i, j);
                snprintf(cid, sizeof(cid), "UP0000-CUSA%05d_00-TESTGAME%08d", i, j > 0 ? j : 0);
                make_pkg_ver(path, cid, j < 0 ? "gd" : j ? "ac" : "gp", 0x09008000, 1,
                             0x4000, 0x4000, j == 0 ? "01.05" : "01.00");
            }
        }
    }
    enum { RUNS = 5 };
    double wall[RUNS], cpu[RUNS], warm[RUNS];
    for (int i = 0; i < RUNS; i++) {
        catalog_t cat = {0};
        double t = ms(CLOCK_MONOTONIC), c = ms(CLOCK_PROCESS_CPUTIME_ID);
        assert(catalog_walk(&cat, "library", NULL, NULL, NULL, 0) == 91);
        assert(catalog_read(&cat) == 91);
        catalog_group(&cat, NULL);
        cpu[i] = ms(CLOCK_PROCESS_CPUTIME_ID) - c;
        wall[i] = ms(CLOCK_MONOTONIC) - t;
        assert(cat.ngames == 21);
        for (int k = 0; k < cat.ngames; k++) {
            int id = atoi(cat.games[k].title_id + 4);
            assert(id >= 0 && id < 21 && cat.games[k].ndlc == dlc[id]);
            assert((cat.games[k].patch >= 0) == (id >= 5));
        }
        t = ms(CLOCK_MONOTONIC);
        assert(!catalog_walk(&cat, "library", NULL, NULL, NULL, 0) && !catalog_read(&cat));
        catalog_group(&cat, NULL);
        warm[i] = ms(CLOCK_MONOTONIC) - t;
        catalog_free(&cat);
        assert(live == 0);
    }
    qsort(cpu, RUNS, sizeof(double), compare);
    qsort(wall, RUNS, sizeof(double), compare);
    qsort(warm, RUNS, sizeof(double), compare);
    printf("catalog_runs=%d packages=91 median_ms=%.3f median_cpu_ms=%.3f warm_ms=%.3f\n",
           RUNS, wall[RUNS / 2], cpu[RUNS / 2], warm[RUNS / 2]);
}

int main(int argc, char **argv) {
    if (argc == 1) {
        make_pkg("fixture.pkg", "UP0000-CUSA00001_00-TESTGAME00000000", "gd", 0x09008000, 1, 6 << 20, 6 << 20);
        return 0;
    }
    assert(argc == 3);
    static unsigned char input[4 << 20];
    size_t len = strtoul(argv[2], NULL, 10);
    FILE *f = fopen(argv[1], "rb");
    assert(f && len && len <= sizeof(input) && fread(input, 1, len, f) == len);
    fclose(f);
    pkg_check_t expected, result;
    assert(pkg_check(argv[1], 0x13520001, &expected) == 0 && expected.entry_key && (expected.ok || expected.installable));
    peak = 0;
    enum { RUNS = 31 };
    size_t written = 0;
    double wall[RUNS], cpu[RUNS];
    for (int i = 0; i < RUNS; ++i) {
        double t = ms(CLOCK_MONOTONIC), c = ms(CLOCK_PROCESS_CPUTIME_ID);
        unsigned char *body = mem_alloc(len);
        assert(body);
        memcpy(body, input, len);
#ifdef DISK_CHECK
        assert(!durable_replace("check.part", body, len, 0666));
        written = len;
        assert(!pkg_check("check.part", 0x13520001, &result));
        assert(!unlink("check.part"));
#else
        assert(!pkg_check_bytes(body, len, 0x13520001, &result));
#endif
        mem_free(body);
        cpu[i] = ms(CLOCK_PROCESS_CPUTIME_ID) - c;
        wall[i] = ms(CLOCK_MONOTONIC) - t;
        assert(live == 0 && !memcmp(&expected, &result, sizeof(result)));
    }
    /* Compare the complete decision between builds, without logging any metadata. */
    uint8_t digest[32];
    sha256((const uint8_t *)&result, sizeof(result), digest);
    printf("decision=");
    for (size_t i = 0; i < sizeof(digest); i++)
        printf("%02x", digest[i]);
    printf("\n");
    qsort(cpu, RUNS, sizeof(double), compare);
    qsort(wall, RUNS, sizeof(double), compare);
    printf("runs=%d body=%zu peak_mapped=%zu temp_write=%zu median_ms=%.3f median_cpu_ms=%.3f\n",
           RUNS, len, peak, written, wall[RUNS / 2], cpu[RUNS / 2]);
    catalog_bench();
}
