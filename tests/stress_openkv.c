/*
 * Long randomized model test on a real file. Uses only the public API. Each
 * operation is checked against an array model; the full state is verified
 * periodically and after every reopen and compaction.
 *
 * usage: test_openkv_stress [seed [steps [directory]]]
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openkv.h"

#define STRESS_KEY_COUNT 64u
#define STRESS_DEFAULT_STEPS 200000UL
#define STRESS_VERIFY_INTERVAL 1000UL

static uint32_t stress_seed;

#define CHECK(condition)                                          \
    do {                                                          \
        if (!(condition)) {                                       \
            fprintf(stderr,                                       \
                    "stress test failed (seed 0x%08" PRIx32       \
                    "): %s at %s:%d\n",                           \
                    stress_seed, #condition, __FILE__, __LINE__); \
            abort();                                              \
        }                                                         \
    } while (0)

struct visit_totals {
    size_t count;
    long long sum;
};

static void visit_sum(const char *key, int value, void *context)
{
    struct visit_totals *totals = context;
    CHECK(key != NULL);
    totals->count++;
    totals->sum += value;
}

static uint32_t next_random(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void verify_all(const struct openkv *s, char keys[][32],
                       const int present[], const int expected[])
{
    size_t model_size = 0;
    long long model_sum = 0;
    struct visit_totals totals = { 0, 0 };

    for (unsigned i = 0; i < STRESS_KEY_COUNT; i++) {
        int value = 0x13572468;
        enum okv_status status = okv_get(s, keys[i], &value);
        if (present[i]) {
            CHECK(status == OKV_OK);
            CHECK(value == expected[i]);
            model_size++;
            model_sum += expected[i];
        } else {
            CHECK(status == OKV_NOT_FOUND);
            CHECK(value == 0x13572468);
        }
    }
    CHECK(okv_size(s) == model_size);
    CHECK(okv_foreach(s, visit_sum, &totals) == OKV_OK);
    CHECK(totals.count == model_size);
    CHECK(totals.sum == model_sum);
}

static int parse_u32(const char *text, uint32_t *out_value)
{
    char *end = NULL;
    unsigned long long value = strtoull(text, &end, 0);
    if (text[0] == '\0' || end == NULL || *end != '\0' || value == 0 ||
        value > UINT32_MAX) {
        return -1;
    }
    *out_value = (uint32_t)value;
    return 0;
}

static int parse_steps(const char *text, unsigned long *out_steps)
{
    char *end = NULL;
    unsigned long value = strtoul(text, &end, 0);
    if (text[0] == '\0' || end == NULL || *end != '\0' || value == 0) {
        return -1;
    }
    *out_steps = value;
    return 0;
}

static struct openkv *open_store(const char *path, int create)
{
    struct okv_options options;
    struct openkv *s = NULL;
    options.create_if_missing = create;
    options.tail_policy = OKV_TAIL_STRICT;
    options.sync_policy = OKV_SYNC_MANUAL;
    CHECK(okv_open(path, &options, &s) == OKV_OK);
    CHECK(s != NULL);
    return s;
}

int main(int argc, char **argv)
{
    uint32_t seed = UINT32_C(0x9e3779b9);
    unsigned long steps = STRESS_DEFAULT_STEPS;
    const char *directory = ".";
    char path[512];
    static char keys[STRESS_KEY_COUNT][32];
    static int present[STRESS_KEY_COUNT];
    static int expected[STRESS_KEY_COUNT];
    uint32_t random_state;
    struct openkv *s;

    if (argc > 4) {
        fprintf(stderr, "usage: %s [seed [steps [directory]]]\n", argv[0]);
        return 1;
    }
    if (argc >= 2 && parse_u32(argv[1], &seed) != 0) {
        fprintf(stderr, "invalid seed: %s\n", argv[1]);
        return 1;
    }
    if (argc >= 3 && parse_steps(argv[2], &steps) != 0) {
        fprintf(stderr, "invalid step count: %s\n", argv[2]);
        return 1;
    }
    if (argc == 4) {
        directory = argv[3];
    }
    stress_seed = seed;

    if (snprintf(path, sizeof(path), "%s/okv-stress-%08" PRIx32 ".kv",
                 directory, seed) <= 0) {
        return 1;
    }
    (void)remove(path);

    for (unsigned i = 0; i < STRESS_KEY_COUNT; i++) {
        snprintf(keys[i], sizeof(keys[i]), "stress-key-%u", i);
    }

    s = open_store(path, 1);
    random_state = seed;

    for (unsigned long step = 0; step < steps; step++) {
        unsigned index = next_random(&random_state) % STRESS_KEY_COUNT;
        uint32_t operation = next_random(&random_state) % 100;

        if (operation < 40) {
            int value = (int)(next_random(&random_state) % 200001u) - 100000;
            CHECK(okv_put(s, keys[index], value) == OKV_OK);
            present[index] = 1;
            expected[index] = value;
        } else if (operation < 65) {
            enum okv_status status = okv_remove(s, keys[index]);
            if (present[index]) {
                CHECK(status == OKV_OK);
                present[index] = 0;
            } else {
                CHECK(status == OKV_NOT_FOUND);
            }
        } else if (operation < 85) {
            int value = 0x13572468;
            enum okv_status status = okv_get(s, keys[index], &value);
            if (present[index]) {
                CHECK(status == OKV_OK);
                CHECK(value == expected[index]);
            } else {
                CHECK(status == OKV_NOT_FOUND);
                CHECK(value == 0x13572468);
            }
        } else if (operation < 90) {
            CHECK(okv_sync(s) == OKV_OK);
        } else if (operation < 95) {
            /* Reopen replays the appended log. */
            okv_close(s);
            s = open_store(path, 0);
            verify_all(s, keys, present, expected);
        } else if (operation < 99) {
            CHECK(okv_compact(s) == OKV_OK);
            verify_all(s, keys, present, expected);
        } else {
            verify_all(s, keys, present, expected);
        }

        if (step % STRESS_VERIFY_INTERVAL == 0) {
            verify_all(s, keys, present, expected);
        }
    }

    verify_all(s, keys, present, expected);
    okv_close(s);

    s = open_store(path, 0);
    verify_all(s, keys, present, expected);
    okv_close(s);
    (void)remove(path);

    printf("stress test passed (seed 0x%08" PRIx32 ", steps %lu)\n", seed,
           steps);
    return 0;
}
