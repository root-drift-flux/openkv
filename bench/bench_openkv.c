/*
 * Benchmark runner for the public openkv API on real files. Each workload
 * creates its own temporary file in the current directory and removes it.
 *
 * usage: openkv_bench [runs]   (default 5, maximum 100)
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "openkv.h"

#define MAX_RUNS 100
#define BENCH_FILE "openkv-bench-tmp.kv"

#define OPENKV_STRINGIFY_IMPL(value) #value
#define OPENKV_STRINGIFY(value) OPENKV_STRINGIFY_IMPL(value)

/* Bytes of one PUT record with a 7-byte key: 9 + 7 + 4. */
#define RECORD_BYTES_7 20ULL
#define HEADER_BYTES 13ULL

struct bench_result {
    double seconds;
    unsigned long long operations;
    unsigned long long bytes;
    long long checksum;
};

struct benchmark {
    const char *name;
    struct bench_result (*run)(void);
};

static void fail(const char *message)
{
    fprintf(stderr, "benchmark failure: %s\n", message);
    exit(1);
}

static void check_ok(enum okv_status status, const char *what)
{
    if (status != OKV_OK) {
        fprintf(stderr, "benchmark failure: %s returned %s\n", what,
                okv_status_string(status));
        exit(1);
    }
}

static double now_seconds(void)
{
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC) {
        fail("timespec_get failed");
    }
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

#define BENCH_MAX_KEYS 100000u

/* Keys are built before any timed region so formatting is not measured. */
static char bench_keys[BENCH_MAX_KEYS][8];
static char bench_miss_keys[BENCH_MAX_KEYS][8];

static void init_keys(void)
{
    for (unsigned i = 0; i < BENCH_MAX_KEYS; i++) {
        if (snprintf(bench_keys[i], sizeof(bench_keys[i]), "k%06u", i) != 7 ||
            snprintf(bench_miss_keys[i], sizeof(bench_miss_keys[i]), "m%06u",
                     i) != 7) {
            fail("key formatting failed");
        }
    }
}

static struct openkv *open_store(int create)
{
    struct okv_options options;
    struct openkv *s = NULL;
    options.create_if_missing = create;
    options.tail_policy = OKV_TAIL_STRICT;
    options.sync_policy = OKV_SYNC_MANUAL;
    check_ok(okv_open(BENCH_FILE, &options, &s), "okv_open");
    if (s == NULL) {
        fail("okv_open returned no store");
    }
    return s;
}

static void remove_bench_file(void)
{
    (void)remove(BENCH_FILE);
}

/* Fills a new store with count PUT records, not timed. */
static void populate(unsigned count)
{
    struct openkv *s;

    remove_bench_file();
    s = open_store(1);
    for (unsigned i = 0; i < count; i++) {
        const char *key = bench_keys[i];
        check_ok(okv_put(s, key, (int)i), "okv_put");
    }
    check_ok(okv_sync(s), "okv_sync");
    okv_close(s);
}

static struct bench_result bench_put_sequential(unsigned count)
{
    struct openkv *s;
    double start;
    double elapsed;

    remove_bench_file();
    s = open_store(1);
    start = now_seconds();
    for (unsigned i = 0; i < count; i++) {
        const char *key = bench_keys[i];
        check_ok(okv_put(s, key, (int)i), "okv_put");
    }
    elapsed = now_seconds() - start;

    {
        long long checksum = (long long)okv_size(s);
        okv_close(s);
        remove_bench_file();
        return (struct bench_result){ elapsed, count,
                                      HEADER_BYTES + (unsigned long long)count *
                                                         RECORD_BYTES_7,
                                      checksum };
    }
}

static struct bench_result bench_put_10k(void)
{
    return bench_put_sequential(10000);
}

static struct bench_result bench_put_100k(void)
{
    return bench_put_sequential(100000);
}

static struct bench_result bench_replay(unsigned count)
{
    struct openkv *s;
    double start;
    double elapsed;
    long long checksum;

    populate(count);
    start = now_seconds();
    s = open_store(0);
    elapsed = now_seconds() - start;
    checksum = (long long)okv_size(s);
    okv_close(s);
    remove_bench_file();
    return (struct bench_result){ elapsed, count,
                                  HEADER_BYTES + (unsigned long long)count *
                                                     RECORD_BYTES_7,
                                  checksum };
}

static struct bench_result bench_replay_10k(void)
{
    return bench_replay(10000);
}

static struct bench_result bench_replay_100k(void)
{
    return bench_replay(100000);
}

static struct bench_result bench_lookup(int hit)
{
    enum { N = 100000 };
    struct openkv *s;
    long long checksum = 0;
    double start;
    double elapsed;

    populate(N);
    s = open_store(0);
    start = now_seconds();
    for (unsigned i = 0; i < N; i++) {
        int value = 0;
        if (hit) {
            const char *key = bench_keys[i];
            check_ok(okv_get(s, key, &value), "okv_get hit");
            checksum += value;
        } else {
            const char *key = bench_miss_keys[i];
            if (okv_get(s, key, &value) != OKV_NOT_FOUND) {
                fail("missing key was found");
            }
            checksum += value;
        }
    }
    elapsed = now_seconds() - start;
    okv_close(s);
    remove_bench_file();
    return (struct bench_result){ elapsed, N, 0, checksum };
}

static struct bench_result bench_get_hit_100k(void)
{
    return bench_lookup(1);
}

static struct bench_result bench_get_miss_100k(void)
{
    return bench_lookup(0);
}

/* Removes every other key, then compacts. One cycle is one operation. */
static struct bench_result bench_remove_compact(void)
{
    enum { N = 100000 };
    struct openkv *s;
    double start;
    double elapsed;
    long long checksum;

    populate(N);
    s = open_store(0);
    start = now_seconds();
    for (unsigned i = 0; i < N; i += 2) {
        const char *key = bench_keys[i];
        check_ok(okv_remove(s, key), "okv_remove");
    }
    check_ok(okv_compact(s), "okv_compact");
    elapsed = now_seconds() - start;
    checksum = (long long)okv_size(s);
    okv_close(s);
    remove_bench_file();
    return (struct bench_result){ elapsed, 1,
                                  HEADER_BYTES + (unsigned long long)(N / 2) *
                                                     RECORD_BYTES_7,
                                  checksum };
}

/* Explicit sync calls after a batch of unsynced writes. Reported separately. */
static struct bench_result bench_sync(void)
{
    enum { SYNCS = 100 };
    struct openkv *s;
    double elapsed = 0.0;
    long long checksum;

    populate(0);
    s = open_store(1);
    for (unsigned i = 0; i < 10000; i++) {
        const char *key = bench_keys[i];
        check_ok(okv_put(s, key, (int)i), "okv_put");
    }
    for (unsigned i = 0; i < SYNCS; i++) {
        double start = now_seconds();
        check_ok(okv_sync(s), "okv_sync");
        elapsed += now_seconds() - start;
    }
    checksum = (long long)okv_size(s);
    okv_close(s);
    remove_bench_file();
    return (struct bench_result){ elapsed, SYNCS, 0, checksum };
}

static int compare_double(const void *left, const void *right)
{
    double a = *(const double *)left;
    double b = *(const double *)right;
    return (a > b) - (a < b);
}

static const char *compiler_description(void)
{
#if defined(__clang__)
    return "Clang " __clang_version__;
#elif defined(_MSC_VER)
    return "MSVC " OPENKV_STRINGIFY(_MSC_VER);
#elif defined(__GNUC__)
    return "GCC " __VERSION__;
#else
    return "unknown";
#endif
}

static const char *optimization_status(void)
{
#if defined(__OPTIMIZE__)
    return "enabled";
#elif defined(__GNUC__) || defined(__clang__)
    return "disabled";
#else
    return "not reported";
#endif
}

int main(int argc, char **argv)
{
    int runs = 5;

    if (argc > 2) {
        fprintf(stderr, "usage: %s [runs]\n", argv[0]);
        return 1;
    }
    init_keys();
    if (argc == 2) {
        char *end = NULL;
        long value = strtol(argv[1], &end, 10);
        if (argv[1][0] == '\0' || end == NULL || *end != '\0' || value < 1 ||
            value > MAX_RUNS) {
            fprintf(stderr, "invalid run count: %s\n", argv[1]);
            return 1;
        }
        runs = (int)value;
    }

    static const struct benchmark benchmarks[] = {
        { "put_sequential_10k", bench_put_10k },
        { "put_sequential_100k", bench_put_100k },
        { "replay_10k", bench_replay_10k },
        { "replay_100k", bench_replay_100k },
        { "get_hit_100k", bench_get_hit_100k },
        { "get_miss_100k", bench_get_miss_100k },
        { "remove_compact_100k", bench_remove_compact },
        { "explicit_sync_100", bench_sync },
    };

    printf("compiler: %s\n", compiler_description());
    printf("optimization: %s\n", optimization_status());
    printf("runs: %d (median)\n", runs);
    printf("%-22s %12s %12s %14s %10s\n", "benchmark", "median_ms",
           "operations", "ns_per_op", "MB_per_s");

    for (size_t b = 0; b < sizeof(benchmarks) / sizeof(benchmarks[0]); b++) {
        double times[MAX_RUNS];
        unsigned long long operations = 0;
        unsigned long long bytes = 0;
        double median;
        double ns_per_op;
        double mb_per_s = 0.0;

        for (int run = 0; run < runs; run++) {
            struct bench_result result = benchmarks[b].run();
            times[run] = result.seconds;
            operations = result.operations;
            bytes = result.bytes;
        }
        qsort(times, (size_t)runs, sizeof(times[0]), compare_double);
        median = times[runs / 2];
        ns_per_op = operations == 0 ? 0.0 : median * 1e9 / (double)operations;
        if (bytes > 0 && median > 0.0) {
            mb_per_s = (double)bytes / median / 1e6;
            printf("%-22s %12.3f %12llu %14.2f %10.2f\n", benchmarks[b].name,
                   median * 1000.0, operations, ns_per_op, mb_per_s);
        } else {
            printf("%-22s %12.3f %12llu %14.2f %10s\n", benchmarks[b].name,
                   median * 1000.0, operations, ns_per_op, "-");
        }
    }

    remove_bench_file();
    return 0;
}
