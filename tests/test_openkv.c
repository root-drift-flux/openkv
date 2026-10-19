/*
 * Internal tests. Built with OPENKV_TESTING and OPENHASH_TESTING. Every file
 * operation goes through the in-memory mock adapter, so these tests never write
 * to the file system. Expected values come from docs/DESIGN.md, never from
 * the code.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif

#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <limits.h>

#include <stdint.h>

#include <stdio.h>

#include <stdlib.h>

#include <string.h>

#include "openkv.h"

#include "openkv_internal.h"

static int checks_run;

static void check_fail(const char *expr, const char *file, int line)
{
    fprintf(stderr, "check failed: %s at %s:%d\n", expr, file, line);
    exit(1);
}

#define CHECK(condition)                                \
    do {                                                \
        checks_run++;                                   \
        if (!(condition)) {                             \
            check_fail(#condition, __FILE__, __LINE__); \
        }                                               \
    } while (0)

/* Independent bitwise CRC-32 (IEEE, reflected) used as the reference. */
static uint32_t reference_crc32(const unsigned char *data, size_t length)
{
    uint32_t crc = UINT32_C(0xFFFFFFFF);
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 1) ? (crc >> 1) ^ UINT32_C(0xEDB88320) : crc >> 1;
        }
    }
    return crc ^ UINT32_C(0xFFFFFFFF);
}

typedef struct {
    unsigned char *data;
    size_t size;
} bytes;

/* ------------------------------------------------------------------ */
/* Format and CRC                                                      */
/* ------------------------------------------------------------------ */

static void test_crc_vectors(void)
{
    const unsigned char nine[] = "123456789";
    CHECK(okv_crc32(nine, 9) == UINT32_C(0xCBF43926));
    CHECK(reference_crc32(nine, 9) == UINT32_C(0xCBF43926));
    CHECK(okv_crc32(NULL, 0) == 0);
    CHECK(okv_crc32_final(okv_crc32_init()) == 0);

    unsigned char rec[] = "record bytes for a bit-flip check";
    uint32_t base = okv_crc32(rec, sizeof(rec) - 1);
    for (size_t i = 0; i + 1 < sizeof(rec); i++) {
        for (int bit = 0; bit < 8; bit++) {
            rec[i] ^= (unsigned char)(1u << bit);
            CHECK(okv_crc32(rec, sizeof(rec) - 1) != base);
            rec[i] ^= (unsigned char)(1u << bit);
        }
    }
}

static void test_header_bytes(void)
{
    static const unsigned char expected[13] = { 'O', 'P', 'E', 'N', 'K',
                                                'V', '0', '1', 1,   0,
                                                0,   0,   0 };
    unsigned char header[OKV_HEADER_SIZE];
    okv_encode_header(header);
    CHECK(memcmp(header, expected, sizeof(expected)) == 0);
    CHECK(okv_header_is_valid(header));

    for (size_t i = 0; i < sizeof(expected); i++) {
        unsigned char bad[13];
        memcpy(bad, expected, sizeof(expected));
        bad[i] ^= 0x01;
        CHECK(!okv_header_is_valid(bad));
    }
}

static void test_record_encoding(void)
{
    unsigned char out[32];
    size_t size = 0;

    /* PUT "a" = 1: type, key_len LE, value LE, key, CRC LE. */
    CHECK(okv_encode_record(out, sizeof(out), OKV_RECORD_TYPE_PUT, "a", 1, 1,
                            &size) == OKV_OK);
    CHECK(size == 14);
    CHECK(out[0] == 0x01);
    CHECK(out[1] == 1 && out[2] == 0 && out[3] == 0 && out[4] == 0);
    CHECK(out[5] == 1 && out[6] == 0 && out[7] == 0 && out[8] == 0);
    CHECK(out[9] == 'a');
    CHECK(okv_decode_u32le(out + 10) == reference_crc32(out, 10));

    /* Empty key is valid and has a 13-byte record. */
    CHECK(okv_encode_record(out, sizeof(out), OKV_RECORD_TYPE_REMOVE, "", 0, 0,
                            &size) == OKV_OK);
    CHECK(size == 13);

    /* REMOVE with a nonzero value cannot be encoded. */
    CHECK(okv_encode_record(out, sizeof(out), OKV_RECORD_TYPE_REMOVE, "a", 1, 5,
                            &size) == OKV_INVALID_ARGUMENT);
    CHECK(okv_encode_record(out, sizeof(out), 0x03, "a", 1, 0, &size) ==
          OKV_INVALID_ARGUMENT);
    CHECK(okv_encode_record(out, 13, OKV_RECORD_TYPE_PUT, "a", 1, 0, &size) ==
          OKV_CAPACITY_OVERFLOW);

    size_t total = 0;
    CHECK(okv_record_total_size(OKV_MAX_KEY_LENGTH, &total) == OKV_OK);
    CHECK(total == (size_t)OKV_MAX_KEY_LENGTH + 13u);
    CHECK(okv_record_total_size(OKV_MAX_KEY_LENGTH + 1u, &total) ==
          OKV_CORRUPT);
}

static void test_record_prefix_decode(void)
{
    okv_record_info info;
    unsigned char prefix[9] = { 0x01, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF };
    CHECK(okv_decode_record_prefix(prefix, &info) == OKV_OK);
    CHECK(info.type == 0x01 && info.key_len == 0 && info.value == -1);

    prefix[0] = 0x03;
    CHECK(okv_decode_record_prefix(prefix, &info) == OKV_CORRUPT);
    prefix[0] = 0x02;
    CHECK(okv_decode_record_prefix(prefix, &info) == OKV_CORRUPT);
    prefix[5] = prefix[6] = prefix[7] = prefix[8] = 0;
    CHECK(okv_decode_record_prefix(prefix, &info) == OKV_OK);
    prefix[0] = 0x01;
    prefix[1] = 0x01;
    prefix[2] = 0x00;
    prefix[3] = 0x10;
    prefix[4] = 0x00;
    CHECK(okv_decode_record_prefix(prefix, &info) == OKV_CORRUPT);
}

int main(void)
{
    test_crc_vectors();
    test_header_bytes();
    test_record_encoding();
    test_record_prefix_decode();

    printf("internal tests passed (%d checks)\n", checks_run);
    return 0;
}
