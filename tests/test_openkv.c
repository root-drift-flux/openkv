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

#include "hashmap_internal.h"
#include "mock_io.h"
#include "openkv.h"
#include "openkv_internal.h"

#define MP "/kv/test.kv"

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

/* Key table: indices 0..5 map to these strings. */
static const char *const KEYS[6] = {
    "alpha", "beta", "", "gamma", "delta", "kk"
};
#define KEY_COUNT 6

struct model {
    int present[KEY_COUNT];
    int value[KEY_COUNT];
};

static size_t model_count(const struct model *m)
{
    size_t count = 0;
    for (int i = 0; i < KEY_COUNT; i++) {
        count += m->present[i] ? 1u : 0u;
    }
    return count;
}

struct visit_totals {
    size_t count;
    long long sum;
};

static void visit_totals_fn(const char *key, int value, void *context)
{
    struct visit_totals *totals = context;
    CHECK(key != NULL);
    totals->count++;
    totals->sum += value;
}

static void verify_store(const struct openkv *s, const struct model *m)
{
    struct visit_totals totals = { 0, 0 };
    long long expected_sum = 0;

    CHECK(okv_size(s) == model_count(m));
    for (int i = 0; i < KEY_COUNT; i++) {
        int value = 424242;
        enum okv_status st = okv_get(s, KEYS[i], &value);
        if (m->present[i]) {
            CHECK(st == OKV_OK);
            CHECK(value == m->value[i]);
            expected_sum += m->value[i];
        } else {
            CHECK(st == OKV_NOT_FOUND);
            CHECK(value == 424242);
        }
    }
    CHECK(okv_foreach(s, visit_totals_fn, &totals) == OKV_OK);
    CHECK(totals.count == model_count(m));
    CHECK(totals.sum == expected_sum);
}

struct bytes {
    unsigned char *data;
    size_t size;
};

static struct bytes snapshot(const struct okv_mock_io *io, const char *path)
{
    struct bytes b = { NULL, 0 };
    const unsigned char *data = NULL;
    size_t size = 0;
    CHECK(okv_mock_get_file(io, path, &data, &size));
    b.size = size;
    b.data = malloc(size > 0 ? size : 1);
    CHECK(b.data != NULL);
    if (size > 0) {
        memcpy(b.data, data, size);
    }
    return b;
}

static void expect_same_bytes(const struct okv_mock_io *io, const char *path,
                              struct bytes expected)
{
    const unsigned char *data = NULL;
    size_t size = 0;
    CHECK(okv_mock_get_file(io, path, &data, &size));
    CHECK(size == expected.size);
    CHECK(size == 0 || memcmp(data, expected.data, size) == 0);
}

static void free_bytes(struct bytes b)
{
    free(b.data);
}

static struct openkv *open_mock(struct okv_mock_io *io, const char *path,
                                int create, enum okv_tail_policy tail,
                                enum okv_sync_policy sync)
{
    struct okv_options options;
    struct openkv *s = NULL;
    options.create_if_missing = create;
    options.tail_policy = tail;
    options.sync_policy = sync;
    CHECK(okv_open_with_ops(path, &options, &s, okv_mock_ops(io)) == OKV_OK);
    CHECK(s != NULL);
    return s;
}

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

/*
 * CRC-32 of each single byte value. A one-byte input starts the table lookup
 * at (~b) & 0xFF, so these 256 values use every table entry exactly once.
 * The expected values come from python3 zlib.crc32(bytes([b])), not from
 * this code.
 */
static const uint32_t CRC_SINGLE_BYTE[256] = {
    UINT32_C(0xD202EF8D), UINT32_C(0xA505DF1B), UINT32_C(0x3C0C8EA1),
    UINT32_C(0x4B0BBE37), UINT32_C(0xD56F2B94), UINT32_C(0xA2681B02),
    UINT32_C(0x3B614AB8), UINT32_C(0x4C667A2E), UINT32_C(0xDCD967BF),
    UINT32_C(0xABDE5729), UINT32_C(0x32D70693), UINT32_C(0x45D03605),
    UINT32_C(0xDBB4A3A6), UINT32_C(0xACB39330), UINT32_C(0x35BAC28A),
    UINT32_C(0x42BDF21C), UINT32_C(0xCFB5FFE9), UINT32_C(0xB8B2CF7F),
    UINT32_C(0x21BB9EC5), UINT32_C(0x56BCAE53), UINT32_C(0xC8D83BF0),
    UINT32_C(0xBFDF0B66), UINT32_C(0x26D65ADC), UINT32_C(0x51D16A4A),
    UINT32_C(0xC16E77DB), UINT32_C(0xB669474D), UINT32_C(0x2F6016F7),
    UINT32_C(0x58672661), UINT32_C(0xC603B3C2), UINT32_C(0xB1048354),
    UINT32_C(0x280DD2EE), UINT32_C(0x5F0AE278), UINT32_C(0xE96CCF45),
    UINT32_C(0x9E6BFFD3), UINT32_C(0x0762AE69), UINT32_C(0x70659EFF),
    UINT32_C(0xEE010B5C), UINT32_C(0x99063BCA), UINT32_C(0x000F6A70),
    UINT32_C(0x77085AE6), UINT32_C(0xE7B74777), UINT32_C(0x90B077E1),
    UINT32_C(0x09B9265B), UINT32_C(0x7EBE16CD), UINT32_C(0xE0DA836E),
    UINT32_C(0x97DDB3F8), UINT32_C(0x0ED4E242), UINT32_C(0x79D3D2D4),
    UINT32_C(0xF4DBDF21), UINT32_C(0x83DCEFB7), UINT32_C(0x1AD5BE0D),
    UINT32_C(0x6DD28E9B), UINT32_C(0xF3B61B38), UINT32_C(0x84B12BAE),
    UINT32_C(0x1DB87A14), UINT32_C(0x6ABF4A82), UINT32_C(0xFA005713),
    UINT32_C(0x8D076785), UINT32_C(0x140E363F), UINT32_C(0x630906A9),
    UINT32_C(0xFD6D930A), UINT32_C(0x8A6AA39C), UINT32_C(0x1363F226),
    UINT32_C(0x6464C2B0), UINT32_C(0xA4DEAE1D), UINT32_C(0xD3D99E8B),
    UINT32_C(0x4AD0CF31), UINT32_C(0x3DD7FFA7), UINT32_C(0xA3B36A04),
    UINT32_C(0xD4B45A92), UINT32_C(0x4DBD0B28), UINT32_C(0x3ABA3BBE),
    UINT32_C(0xAA05262F), UINT32_C(0xDD0216B9), UINT32_C(0x440B4703),
    UINT32_C(0x330C7795), UINT32_C(0xAD68E236), UINT32_C(0xDA6FD2A0),
    UINT32_C(0x4366831A), UINT32_C(0x3461B38C), UINT32_C(0xB969BE79),
    UINT32_C(0xCE6E8EEF), UINT32_C(0x5767DF55), UINT32_C(0x2060EFC3),
    UINT32_C(0xBE047A60), UINT32_C(0xC9034AF6), UINT32_C(0x500A1B4C),
    UINT32_C(0x270D2BDA), UINT32_C(0xB7B2364B), UINT32_C(0xC0B506DD),
    UINT32_C(0x59BC5767), UINT32_C(0x2EBB67F1), UINT32_C(0xB0DFF252),
    UINT32_C(0xC7D8C2C4), UINT32_C(0x5ED1937E), UINT32_C(0x29D6A3E8),
    UINT32_C(0x9FB08ED5), UINT32_C(0xE8B7BE43), UINT32_C(0x71BEEFF9),
    UINT32_C(0x06B9DF6F), UINT32_C(0x98DD4ACC), UINT32_C(0xEFDA7A5A),
    UINT32_C(0x76D32BE0), UINT32_C(0x01D41B76), UINT32_C(0x916B06E7),
    UINT32_C(0xE66C3671), UINT32_C(0x7F6567CB), UINT32_C(0x0862575D),
    UINT32_C(0x9606C2FE), UINT32_C(0xE101F268), UINT32_C(0x7808A3D2),
    UINT32_C(0x0F0F9344), UINT32_C(0x82079EB1), UINT32_C(0xF500AE27),
    UINT32_C(0x6C09FF9D), UINT32_C(0x1B0ECF0B), UINT32_C(0x856A5AA8),
    UINT32_C(0xF26D6A3E), UINT32_C(0x6B643B84), UINT32_C(0x1C630B12),
    UINT32_C(0x8CDC1683), UINT32_C(0xFBDB2615), UINT32_C(0x62D277AF),
    UINT32_C(0x15D54739), UINT32_C(0x8BB1D29A), UINT32_C(0xFCB6E20C),
    UINT32_C(0x65BFB3B6), UINT32_C(0x12B88320), UINT32_C(0x3FBA6CAD),
    UINT32_C(0x48BD5C3B), UINT32_C(0xD1B40D81), UINT32_C(0xA6B33D17),
    UINT32_C(0x38D7A8B4), UINT32_C(0x4FD09822), UINT32_C(0xD6D9C998),
    UINT32_C(0xA1DEF90E), UINT32_C(0x3161E49F), UINT32_C(0x4666D409),
    UINT32_C(0xDF6F85B3), UINT32_C(0xA868B525), UINT32_C(0x360C2086),
    UINT32_C(0x410B1010), UINT32_C(0xD80241AA), UINT32_C(0xAF05713C),
    UINT32_C(0x220D7CC9), UINT32_C(0x550A4C5F), UINT32_C(0xCC031DE5),
    UINT32_C(0xBB042D73), UINT32_C(0x2560B8D0), UINT32_C(0x52678846),
    UINT32_C(0xCB6ED9FC), UINT32_C(0xBC69E96A), UINT32_C(0x2CD6F4FB),
    UINT32_C(0x5BD1C46D), UINT32_C(0xC2D895D7), UINT32_C(0xB5DFA541),
    UINT32_C(0x2BBB30E2), UINT32_C(0x5CBC0074), UINT32_C(0xC5B551CE),
    UINT32_C(0xB2B26158), UINT32_C(0x04D44C65), UINT32_C(0x73D37CF3),
    UINT32_C(0xEADA2D49), UINT32_C(0x9DDD1DDF), UINT32_C(0x03B9887C),
    UINT32_C(0x74BEB8EA), UINT32_C(0xEDB7E950), UINT32_C(0x9AB0D9C6),
    UINT32_C(0x0A0FC457), UINT32_C(0x7D08F4C1), UINT32_C(0xE401A57B),
    UINT32_C(0x930695ED), UINT32_C(0x0D62004E), UINT32_C(0x7A6530D8),
    UINT32_C(0xE36C6162), UINT32_C(0x946B51F4), UINT32_C(0x19635C01),
    UINT32_C(0x6E646C97), UINT32_C(0xF76D3D2D), UINT32_C(0x806A0DBB),
    UINT32_C(0x1E0E9818), UINT32_C(0x6909A88E), UINT32_C(0xF000F934),
    UINT32_C(0x8707C9A2), UINT32_C(0x17B8D433), UINT32_C(0x60BFE4A5),
    UINT32_C(0xF9B6B51F), UINT32_C(0x8EB18589), UINT32_C(0x10D5102A),
    UINT32_C(0x67D220BC), UINT32_C(0xFEDB7106), UINT32_C(0x89DC4190),
    UINT32_C(0x49662D3D), UINT32_C(0x3E611DAB), UINT32_C(0xA7684C11),
    UINT32_C(0xD06F7C87), UINT32_C(0x4E0BE924), UINT32_C(0x390CD9B2),
    UINT32_C(0xA0058808), UINT32_C(0xD702B89E), UINT32_C(0x47BDA50F),
    UINT32_C(0x30BA9599), UINT32_C(0xA9B3C423), UINT32_C(0xDEB4F4B5),
    UINT32_C(0x40D06116), UINT32_C(0x37D75180), UINT32_C(0xAEDE003A),
    UINT32_C(0xD9D930AC), UINT32_C(0x54D13D59), UINT32_C(0x23D60DCF),
    UINT32_C(0xBADF5C75), UINT32_C(0xCDD86CE3), UINT32_C(0x53BCF940),
    UINT32_C(0x24BBC9D6), UINT32_C(0xBDB2986C), UINT32_C(0xCAB5A8FA),
    UINT32_C(0x5A0AB56B), UINT32_C(0x2D0D85FD), UINT32_C(0xB404D447),
    UINT32_C(0xC303E4D1), UINT32_C(0x5D677172), UINT32_C(0x2A6041E4),
    UINT32_C(0xB369105E), UINT32_C(0xC46E20C8), UINT32_C(0x72080DF5),
    UINT32_C(0x050F3D63), UINT32_C(0x9C066CD9), UINT32_C(0xEB015C4F),
    UINT32_C(0x7565C9EC), UINT32_C(0x0262F97A), UINT32_C(0x9B6BA8C0),
    UINT32_C(0xEC6C9856), UINT32_C(0x7CD385C7), UINT32_C(0x0BD4B551),
    UINT32_C(0x92DDE4EB), UINT32_C(0xE5DAD47D), UINT32_C(0x7BBE41DE),
    UINT32_C(0x0CB97148), UINT32_C(0x95B020F2), UINT32_C(0xE2B71064),
    UINT32_C(0x6FBF1D91), UINT32_C(0x18B82D07), UINT32_C(0x81B17CBD),
    UINT32_C(0xF6B64C2B), UINT32_C(0x68D2D988), UINT32_C(0x1FD5E91E),
    UINT32_C(0x86DCB8A4), UINT32_C(0xF1DB8832), UINT32_C(0x616495A3),
    UINT32_C(0x1663A535), UINT32_C(0x8F6AF48F), UINT32_C(0xF86DC419),
    UINT32_C(0x660951BA), UINT32_C(0x110E612C), UINT32_C(0x88073096),
    UINT32_C(0xFF000000),
};

static void test_crc_table(void)
{
    unsigned char all[256];
    for (unsigned b = 0; b < 256; b++) {
        unsigned char c = (unsigned char)b;
        CHECK(okv_crc32(&c, 1) == CRC_SINGLE_BYTE[b]);
        all[b] = c;
    }
    /* python3 zlib.crc32(bytes(range(256))) */
    CHECK(okv_crc32(all, sizeof(all)) == UINT32_C(0x29058C73));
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
    struct okv_record_info info;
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

/* ------------------------------------------------------------------ */
/* Golden log: generated from the store API and compared with a fixture */
/* ------------------------------------------------------------------ */

struct golden_op {
    int is_remove;
    int key;
    int value;
};

static const struct golden_op GOLDEN[] = {
    { 0, 0, 1 },       { 0, 1, -2 }, { 0, 2, 7 },       { 0, 0, 3 },
    { 0, 3, INT_MAX }, { 1, 1, 0 },  { 0, 4, INT_MIN },
};
#define GOLDEN_COUNT (sizeof(GOLDEN) / sizeof(GOLDEN[0]))

static void golden_model(size_t applied, struct model *m)
{
    memset(m, 0, sizeof(*m));
    for (size_t i = 0; i < applied; i++) {
        if (GOLDEN[i].is_remove) {
            m->present[GOLDEN[i].key] = 0;
        } else {
            m->present[GOLDEN[i].key] = 1;
            m->value[GOLDEN[i].key] = GOLDEN[i].value;
        }
    }
}

/* Record boundaries: boundary[k] is the file offset after k records. */
static void golden_boundaries(size_t out[GOLDEN_COUNT + 1])
{
    out[0] = OKV_HEADER_SIZE;
    for (size_t i = 0; i < GOLDEN_COUNT; i++) {
        out[i + 1] = out[i] + OKV_RECORD_PREFIX_SIZE +
                     strlen(KEYS[GOLDEN[i].key]) + OKV_RECORD_CRC_SIZE;
    }
}

static struct bytes build_golden(void)
{
    struct okv_mock_io io;
    okv_mock_init(&io);
    struct openkv *s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    for (size_t i = 0; i < GOLDEN_COUNT; i++) {
        enum okv_status st =
            GOLDEN[i].is_remove
                ? okv_remove(s, KEYS[GOLDEN[i].key])
                : okv_put(s, KEYS[GOLDEN[i].key], GOLDEN[i].value);
        CHECK(st == OKV_OK);
    }
    CHECK(okv_sync(s) == OKV_OK);
    okv_close(s);
    struct bytes b = snapshot(&io, MP);
    okv_mock_destroy(&io);
    return b;
}

static unsigned char *read_file(const char *path, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf;
    long length;

    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    length = ftell(f);
    if (length < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc(length > 0 ? (size_t)length : 1);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    if (length > 0 && fread(buf, 1, (size_t)length, f) != (size_t)length) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)length;
    return buf;
}

static void test_golden_fixture(const char *fixture_path)
{
    struct bytes generated = build_golden();
    size_t expected_size = OKV_HEADER_SIZE;
    static const unsigned char first_record_prefix[9] = { 0x01, 0x05, 0x00,
                                                          0x00, 0x00, 0x01,
                                                          0x00, 0x00, 0x00 };
    size_t boundaries[GOLDEN_COUNT + 1];

    golden_boundaries(boundaries);
    expected_size = boundaries[GOLDEN_COUNT];
    CHECK(generated.size == expected_size);
    CHECK(memcmp(generated.data + OKV_HEADER_SIZE, first_record_prefix, 9) ==
          0);
    CHECK(memcmp(generated.data + OKV_HEADER_SIZE + 9, "alpha", 5) == 0);
    CHECK(okv_decode_u32le(generated.data + OKV_HEADER_SIZE + 14) ==
          reference_crc32(generated.data + OKV_HEADER_SIZE, 14));

    if (fixture_path != NULL) {
        size_t fixture_size = 0;
        unsigned char *fixture = read_file(fixture_path, &fixture_size);
        CHECK(fixture != NULL);
        CHECK(fixture_size == generated.size);
        CHECK(fixture_size == 0 ||
              memcmp(fixture, generated.data, fixture_size) == 0);
        free(fixture);

        /* Replay the committed fixture and compare with the model. */
        struct okv_mock_io io;
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, generated.data, generated.size));
        struct model final;
        golden_model(GOLDEN_COUNT, &final);
        struct openkv *s = NULL;
        struct okv_options strict = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
        CHECK(okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io)) == OKV_OK);
        verify_store(s, &final);
        okv_close(s);
        okv_mock_destroy(&io);
    }
    free_bytes(generated);
}

/* Writes the golden log to path. Used to regenerate tests/fixtures/golden.kv.
 */
static int emit_golden(const char *path)
{
    struct bytes generated = build_golden();
    FILE *f = fopen(path, "wb");
    int ok;
    if (f == NULL) {
        free_bytes(generated);
        return 1;
    }
    ok = fwrite(generated.data, 1, generated.size, f) == generated.size;
    ok = fclose(f) == 0 && ok;
    free_bytes(generated);
    return ok ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Truncation, bit flips, and crafted invalid records                  */
/* ------------------------------------------------------------------ */

/* Index of the largest boundary <= length, or -1 if none. */
static int prefix_records_for_length(const size_t *boundaries, size_t length)
{
    int best = -1;
    for (size_t k = 0; k <= GOLDEN_COUNT; k++) {
        if (boundaries[k] <= length) {
            best = (int)k;
        }
    }
    return best;
}

static void open_expect(struct okv_mock_io *io, const char *path,
                        enum okv_tail_policy tail, enum okv_status expected,
                        struct openkv **out)
{
    struct okv_options options = { 0, tail, OKV_SYNC_MANUAL };
    enum okv_status st =
        okv_open_with_ops(path, &options, out, okv_mock_ops(io));
    CHECK(st == expected);
    if (expected != OKV_OK) {
        CHECK(*out == NULL);
    } else {
        CHECK(*out != NULL);
    }
    CHECK(okv_mock_open_count(io, path) == (expected == OKV_OK ? 1u : 0u));
}

static void test_truncation_every_offset(void)
{
    struct bytes golden = build_golden();
    size_t boundaries[GOLDEN_COUNT + 1];
    golden_boundaries(boundaries);

    for (size_t length = 0; length <= golden.size; length++) {
        struct okv_mock_io io;
        struct openkv *s = NULL;
        struct model m;
        int k = prefix_records_for_length(boundaries, length);
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, golden.data, length));

        /* Strict: only a record boundary is a valid file. */
        if (length < OKV_HEADER_SIZE || k < 0 || boundaries[k] != length) {
            open_expect(&io, MP, OKV_TAIL_STRICT, OKV_CORRUPT, &s);
        } else {
            open_expect(&io, MP, OKV_TAIL_STRICT, OKV_OK, &s);
            golden_model((size_t)k, &m);
            verify_store(s, &m);
            okv_close(s);
            CHECK(okv_mock_open_count(&io, MP) == 0);
        }

        /* Repair: keep the valid prefix and truncate to its boundary. */
        if (length < OKV_HEADER_SIZE) {
            open_expect(&io, MP, OKV_TAIL_REPAIR, OKV_CORRUPT, &s);
        } else {
            const unsigned char *data = NULL;
            size_t size = 0;
            open_expect(&io, MP, OKV_TAIL_REPAIR, OKV_OK, &s);
            golden_model((size_t)k, &m);
            verify_store(s, &m);
            okv_close(s);
            CHECK(okv_mock_get_file(&io, MP, &data, &size));
            CHECK(size == boundaries[k]);
        }
        okv_mock_destroy(&io);
    }
    free_bytes(golden);
}

static void test_every_single_bit_flip(void)
{
    struct bytes golden = build_golden();
    size_t boundaries[GOLDEN_COUNT + 1];
    golden_boundaries(boundaries);

    for (size_t pos = 0; pos < golden.size; pos++) {
        for (int bit = 0; bit < 8; bit++) {
            struct okv_mock_io io;
            struct openkv *s = NULL;
            struct model m;
            unsigned char *damaged = malloc(golden.size);
            size_t record = 0;
            int in_header = pos < OKV_HEADER_SIZE;

            CHECK(damaged != NULL);
            memcpy(damaged, golden.data, golden.size);
            damaged[pos] ^= (unsigned char)(1u << bit);

            okv_mock_init(&io);
            CHECK(okv_mock_set_file(&io, MP, damaged, golden.size));
            /* Every flip is corrupt under strict policy. */
            open_expect(&io, MP, OKV_TAIL_STRICT, OKV_CORRUPT, &s);

            if (in_header) {
                open_expect(&io, MP, OKV_TAIL_REPAIR, OKV_CORRUPT, &s);
            } else {
                while (boundaries[record + 1] <= pos) {
                    record++;
                }
                open_expect(&io, MP, OKV_TAIL_REPAIR, OKV_OK, &s);
                golden_model(record, &m);
                verify_store(s, &m);
                okv_close(s);
                {
                    const unsigned char *data = NULL;
                    size_t size = 0;
                    CHECK(okv_mock_get_file(&io, MP, &data, &size));
                    CHECK(size == boundaries[record]);
                }
            }
            okv_mock_destroy(&io);
            free(damaged);
        }
    }
    free_bytes(golden);
}

/* Builds a record with an independent CRC, without validating the fields. */
static size_t raw_record(unsigned char *out, uint8_t type, const char *key,
                         size_t key_len, uint32_t value)
{
    out[0] = type;
    okv_encode_u32le(out + 1, (uint32_t)key_len);
    okv_encode_u32le(out + 5, value);
    if (key_len > 0) {
        memcpy(out + 9, key, key_len);
    }
    okv_encode_u32le(out + 9 + key_len, reference_crc32(out, 9 + key_len));
    return 9 + key_len + 4;
}

static void test_crafted_invalid_records(void)
{
    unsigned char log[256];
    size_t prefix_len;
    size_t rec_len;
    struct model m;

    /* Header plus one valid PUT "alpha"=1 (18 bytes). */
    okv_encode_header(log);
    rec_len = raw_record(log + 13, OKV_RECORD_TYPE_PUT, "alpha", 5, 1);
    prefix_len = 13 + rec_len;
    CHECK(rec_len == 18);

    struct {
        const char *name;
        size_t length;
        unsigned char bytes[64];
    } cases[6];
    memset(cases, 0, sizeof(cases));

    /* 0: unknown type 0x03 with a valid CRC. */
    cases[0].length = raw_record(cases[0].bytes, 0x03, "beta", 4, 2);
    /* 1: REMOVE with a nonzero value. */
    cases[1].length = raw_record(cases[1].bytes, 0x02, "beta", 4, 9);
    /* 2: key_len one past the maximum, with only the prefix present. */
    cases[2].bytes[0] = 0x01;
    okv_encode_u32le(cases[2].bytes + 1, (uint32_t)OKV_MAX_KEY_LENGTH + 1u);
    cases[2].length = 9;
    /* 3: key_len 0xFFFFFFFF. */
    cases[3].bytes[0] = 0x01;
    okv_encode_u32le(cases[3].bytes + 1, UINT32_C(0xFFFFFFFF));
    cases[3].length = 9;
    /* 4: embedded NUL in the key with a valid CRC. */
    cases[4].length = raw_record(cases[4].bytes, 0x01, "a\0b", 3, 4);
    /* 5: CRC does not match the record body. */
    cases[5].length = raw_record(cases[5].bytes, 0x01, "beta", 4, 6);
    cases[5].bytes[cases[5].length - 1] ^= 0x80;

    for (size_t c = 0; c < 6; c++) {
        struct okv_mock_io io;
        struct openkv *s = NULL;
        unsigned char *file = malloc(prefix_len + cases[c].length);

        CHECK(file != NULL);
        memcpy(file, log, prefix_len);
        memcpy(file + prefix_len, cases[c].bytes, cases[c].length);
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, file, prefix_len + cases[c].length));

        open_expect(&io, MP, OKV_TAIL_STRICT, OKV_CORRUPT, &s);
        open_expect(&io, MP, OKV_TAIL_REPAIR, OKV_OK, &s);
        memset(&m, 0, sizeof(m));
        m.present[0] = 1;
        m.value[0] = 1;
        verify_store(s, &m);
        okv_close(s);
        {
            const unsigned char *data = NULL;
            size_t size = 0;
            CHECK(okv_mock_get_file(&io, MP, &data, &size));
            CHECK(size == prefix_len);
        }
        okv_mock_destroy(&io);
        free(file);
    }

    /* A REMOVE of an absent key is a valid no-op during replay. */
    {
        struct okv_mock_io io;
        struct openkv *s = NULL;
        unsigned char file[128];
        size_t length = 13;
        okv_encode_header(file);
        length += raw_record(file + length, OKV_RECORD_TYPE_PUT, "alpha", 5, 1);
        length += raw_record(file + length, OKV_RECORD_TYPE_REMOVE, "zz", 2, 0);
        length += raw_record(file + length, OKV_RECORD_TYPE_PUT, "alpha", 5, 2);
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, file, length));
        open_expect(&io, MP, OKV_TAIL_STRICT, OKV_OK, &s);
        memset(&m, 0, sizeof(m));
        m.present[0] = 1;
        m.value[0] = 2;
        verify_store(s, &m);
        okv_close(s);
        okv_mock_destroy(&io);
    }

    /* Header variants are corrupt under both policies. */
    {
        unsigned char header_variants[4][13];
        for (int v = 0; v < 4; v++) {
            struct okv_mock_io io;
            struct openkv *s = NULL;
            okv_encode_header(header_variants[v]);
            if (v == 0) {
                header_variants[v][7] = '2';
            } else if (v == 1) {
                header_variants[v][8] = 2;
            } else if (v == 2) {
                header_variants[v][12] = 1;
            }
            okv_mock_init(&io);
            CHECK(okv_mock_set_file(&io, MP, header_variants[v],
                                    v == 3 ? 12 : 13));
            open_expect(&io, MP, OKV_TAIL_STRICT, OKV_CORRUPT, &s);
            open_expect(&io, MP, OKV_TAIL_REPAIR, OKV_CORRUPT, &s);
            okv_mock_destroy(&io);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Open and create                                                     */
/* ------------------------------------------------------------------ */

/* Out-of-range enum values are the point of these negative checks. */
/* NOLINTBEGIN(clang-analyzer-optin.core.EnumCastOutOfRange) */
static enum okv_tail_policy invalid_tail_policy(void)
{
    return (enum okv_tail_policy)7;
}

static enum okv_sync_policy invalid_sync_policy(void)
{
    return (enum okv_sync_policy)9;
}

static enum okv_status invalid_status(void)
{
    return (enum okv_status)99;
}
/* NOLINTEND(clang-analyzer-optin.core.EnumCastOutOfRange) */

static void test_open_and_create(void)
{
    struct okv_mock_io io;
    struct openkv *s = NULL;
    struct okv_options create_opts = { 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
    struct okv_options no_create = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
    struct okv_options bad = { 2, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
    struct okv_options bad_tail = { 0, invalid_tail_policy(), OKV_SYNC_MANUAL };
    struct okv_options bad_sync = { 0, OKV_TAIL_STRICT, invalid_sync_policy() };
    const struct okv_io_ops *ops;

    okv_mock_init(&io);
    ops = okv_mock_ops(&io);

    /* Argument validation. */
    CHECK(okv_open_with_ops(NULL, &create_opts, &s, ops) ==
          OKV_INVALID_ARGUMENT);
    CHECK(okv_open_with_ops("", &create_opts, &s, ops) == OKV_INVALID_ARGUMENT);
    CHECK(okv_open_with_ops(MP, &create_opts, NULL, ops) ==
          OKV_INVALID_ARGUMENT);
    CHECK(okv_open_with_ops(MP, &bad, &s, ops) == OKV_INVALID_ARGUMENT);
    CHECK(okv_open_with_ops(MP, &bad_tail, &s, ops) == OKV_INVALID_ARGUMENT);
    CHECK(okv_open_with_ops(MP, &bad_sync, &s, ops) == OKV_INVALID_ARGUMENT);
    CHECK(s == NULL);

    /* Missing file without creation is NOT_FOUND and creates nothing. */
    CHECK(okv_open_with_ops(MP, &no_create, &s, ops) == OKV_NOT_FOUND);
    CHECK(s == NULL);
    CHECK(okv_mock_file_count(&io) == 0);

    /* Creating writes the exact 13-byte header and nothing else. */
    CHECK(okv_open_with_ops(MP, &create_opts, &s, ops) == OKV_OK);
    {
        static const unsigned char header[13] = { 'O', 'P', 'E', 'N', 'K',
                                                  'V', '0', '1', 1,   0,
                                                  0,   0,   0 };
        struct bytes b = snapshot(&io, MP);
        CHECK(b.size == 13);
        CHECK(memcmp(b.data, header, 13) == 0);
        free_bytes(b);
    }
    okv_close(s);
    CHECK(okv_mock_open_count(&io, MP) == 0);

    /* Opening the existing file replays it; no_create also succeeds now. */
    CHECK(okv_open_with_ops(MP, &no_create, &s, ops) == OKV_OK);
    {
        struct model empty;
        memset(&empty, 0, sizeof(empty));
        verify_store(s, &empty);
    }
    okv_close(s);

    /* NULL close and NULL store queries are safe. */
    okv_close(NULL);
    CHECK(okv_size(NULL) == 0);
    CHECK(okv_sync(NULL) == OKV_INVALID_ARGUMENT);
    CHECK(okv_compact(NULL) == OKV_INVALID_ARGUMENT);
    CHECK(okv_put(NULL, "a", 1) == OKV_INVALID_ARGUMENT);
    CHECK(okv_remove(NULL, "a") == OKV_INVALID_ARGUMENT);
    CHECK(okv_foreach(NULL, visit_totals_fn, NULL) == OKV_INVALID_ARGUMENT);
    CHECK(okv_status_string(OKV_OK) != NULL);
    CHECK(strcmp(okv_status_string(invalid_status()), "unknown status") == 0);
    CHECK(strcmp(okv_status_string(OKV_CORRUPT), "corrupt") == 0);
    okv_mock_destroy(&io);
}

/* ------------------------------------------------------------------ */
/* Fault injection on open                                             */
/* ------------------------------------------------------------------ */

/*
 * Repair truncates a torn tail and sets the store's size to the repaired size.
 * A failed put after that must roll back to the repaired size, not the old one.
 */
static void test_repair_then_put(void)
{
    struct okv_mock_io io;
    struct openkv *s = NULL;
    unsigned char file[13 + 18 + 5];
    size_t length = 0;
    struct model m;
    struct bytes before;
    struct okv_options repair = { 0, OKV_TAIL_REPAIR, OKV_SYNC_MANUAL };

    okv_encode_header(file);
    length = 13;
    length += raw_record(file + length, OKV_RECORD_TYPE_PUT, "alpha", 5, 1);
    memset(file + length, 0xEE, 5);
    length += 5;

    okv_mock_init(&io);
    CHECK(okv_mock_set_file(&io, MP, file, length));
    CHECK(okv_open_with_ops(MP, &repair, &s, okv_mock_ops(&io)) == OKV_OK);
    CHECK(s != NULL);
    memset(&m, 0, sizeof(m));
    m.present[0] = 1;
    m.value[0] = 1;
    verify_store(s, &m);
    before = snapshot(&io, MP);
    CHECK(before.size == 13u + 18u);

    /* The write tears after 5 bytes. The rollback truncates to 31, not 36. */
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 5, 1);
    CHECK(okv_put(s, "beta", 2) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_WRITE));
    okv_mock_clear_failures(&io);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);
    verify_store(s, &m);

    /* A successful put appends at the repaired size; strict reopen succeeds. */
    CHECK(okv_put(s, "beta", 2) == OKV_OK);
    m.present[1] = 1;
    m.value[1] = 2;
    verify_store(s, &m);
    okv_close(s);

    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * The adapter may return fewer bytes than asked for. Open must keep reading
 * until each header and record is complete, for every chunk size tried here.
 */
static void test_short_reads(void)
{
    struct bytes golden = build_golden();
    size_t boundaries[GOLDEN_COUNT + 1];
    size_t torn = golden.size - 3;
    int k;

    golden_boundaries(boundaries);
    k = prefix_records_for_length(boundaries, torn);
    for (size_t chunk = 1; chunk <= 7; chunk++) {
        struct okv_mock_io io;
        struct openkv *s = NULL;
        struct model m;
        struct okv_options strict = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
        struct okv_options repair = { 0, OKV_TAIL_REPAIR, OKV_SYNC_MANUAL };

        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, golden.data, golden.size));
        okv_mock_set_max_read_chunk(&io, chunk);
        CHECK(okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io)) == OKV_OK);
        golden_model(GOLDEN_COUNT, &m);
        verify_store(s, &m);
        okv_close(s);
        okv_mock_destroy(&io);

        /* A torn tail under repair is read in pieces too, then truncated. */
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, golden.data, torn));
        okv_mock_set_max_read_chunk(&io, chunk);
        CHECK(okv_open_with_ops(MP, &repair, &s, okv_mock_ops(&io)) == OKV_OK);
        golden_model((size_t)k, &m);
        verify_store(s, &m);
        okv_close(s);
        CHECK(okv_mock_file_exists(&io, MP));
        {
            struct bytes after = snapshot(&io, MP);
            CHECK(after.size == boundaries[k]);
            free_bytes(after);
        }
        okv_mock_destroy(&io);
    }
    free_bytes(golden);
}

static void test_open_faults(void)
{

    struct okv_mock_io io;
    struct openkv *s = NULL;
    struct okv_options create_opts = { 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
    struct okv_options repair = { 0, OKV_TAIL_REPAIR, OKV_SYNC_MANUAL };
    struct okv_options strict = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };

    /* Open itself fails: IO_ERROR and no store. */
    okv_mock_init(&io);
    okv_mock_fail_on(&io, OKV_MOCK_OP_OPEN, 1, 0, 1);
    CHECK(okv_open_with_ops(MP, &create_opts, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(s == NULL && okv_mock_file_count(&io) == 0);
    okv_mock_destroy(&io);

    /* Header write fails during create: the new file is removed. */
    okv_mock_init(&io);
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 0, 1);
    CHECK(okv_open_with_ops(MP, &create_opts, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(s == NULL && !okv_mock_file_exists(&io, MP));
    okv_mock_destroy(&io);

    /* Partial header write: same cleanup. */
    okv_mock_init(&io);
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 4, 1);
    CHECK(okv_open_with_ops(MP, &create_opts, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(!okv_mock_file_exists(&io, MP));
    okv_mock_destroy(&io);

    /* Header sync fails during create: the new file is removed. */
    okv_mock_init(&io);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC, 1, 0, 1);
    CHECK(okv_open_with_ops(MP, &create_opts, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(!okv_mock_file_exists(&io, MP));
    okv_mock_destroy(&io);

    /* Parent directory sync fails during create: the new file is removed. */
    okv_mock_init(&io);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC_PARENT, 1, 0, 1);
    CHECK(okv_open_with_ops(MP, &create_opts, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(!okv_mock_file_exists(&io, MP) && okv_mock_open_count(&io, MP) == 0);
    okv_mock_destroy(&io);

    /* Replay read fails: IO_ERROR, the file is closed, nothing is returned. */
    {
        struct bytes golden = build_golden();
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, golden.data, golden.size));
        okv_mock_fail_on(&io, OKV_MOCK_OP_READ, 2, 0, 1);
        CHECK(okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io)) ==
              OKV_IO_ERROR);
        CHECK(s == NULL && okv_mock_open_count(&io, MP) == 0);
        okv_mock_destroy(&io);
        free_bytes(golden);
    }

    /* Size query fails. */
    {
        struct bytes golden = build_golden();
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, golden.data, golden.size));
        okv_mock_fail_on(&io, OKV_MOCK_OP_SIZE, 1, 0, 1);
        CHECK(okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io)) ==
              OKV_IO_ERROR);
        CHECK(okv_mock_open_count(&io, MP) == 0);
        okv_mock_destroy(&io);
        free_bytes(golden);
    }

    /* Repair truncate fails: IO_ERROR, file is not reported as repaired. */
    {
        unsigned char torn[40];
        size_t length = 0;
        okv_encode_header(torn);
        length = 13;
        length += raw_record(torn + length, 0x01, "alpha", 5, 1);
        memset(torn + length, 0xAB, 5);
        length += 5;
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, torn, length));
        okv_mock_fail_on(&io, OKV_MOCK_OP_TRUNCATE, 1, 0, 1);
        CHECK(okv_open_with_ops(MP, &repair, &s, okv_mock_ops(&io)) ==
              OKV_IO_ERROR);
        CHECK(s == NULL && okv_mock_open_count(&io, MP) == 0);
        okv_mock_destroy(&io);
    }

    /* Repair sync after truncate fails. */
    {
        unsigned char torn[40];
        size_t length = 13;
        okv_encode_header(torn);
        length += raw_record(torn + length, 0x01, "alpha", 5, 1);
        memset(torn + length, 0xAB, 5);
        length += 5;
        okv_mock_init(&io);
        CHECK(okv_mock_set_file(&io, MP, torn, length));
        okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC, 1, 0, 1);
        CHECK(okv_open_with_ops(MP, &repair, &s, okv_mock_ops(&io)) ==
              OKV_IO_ERROR);
        CHECK(s == NULL && okv_mock_open_count(&io, MP) == 0);
        okv_mock_destroy(&io);
    }
}

/* ------------------------------------------------------------------ */
/* Put and remove faults                                               */
/* ------------------------------------------------------------------ */

static void reset_hooks(void)
{
    okv_test_allow_all_allocations();
    hm_test_allow_all_allocations();
}

/* A path resolution failure at open cleans up like any other open failure. */
static void test_resolve_faults(void)
{
    struct okv_mock_io io;
    struct openkv *s = NULL;
    struct okv_options create_opts = { 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
    struct okv_options strict = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
    struct bytes before;

    /* Existing file: resolution fails, the file is kept and closed. */
    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_put(s, "alpha", 1) == OKV_OK);
    okv_close(s);
    before = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_RESOLVE, 1, 0, 1);
    CHECK(okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_RESOLVE));
    okv_mock_clear_failures(&io);
    CHECK(s == NULL && okv_mock_open_count(&io, MP) == 0);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);
    okv_mock_destroy(&io);

    /* Created file: resolution fails, so the file just created is removed. */
    okv_mock_init(&io);
    okv_mock_fail_on(&io, OKV_MOCK_OP_RESOLVE, 1, 0, 1);
    CHECK(okv_open_with_ops(MP, &create_opts, &s, okv_mock_ops(&io)) ==
          OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_RESOLVE));
    okv_mock_clear_failures(&io);
    CHECK(s == NULL);
    CHECK(!okv_mock_file_exists(&io, MP));
    CHECK(okv_mock_file_count(&io) == 0);
    CHECK(okv_mock_open_count(&io, MP) == 0);

    /* With the fault cleared the same open succeeds. */
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_size(s) == 0);
    okv_close(s);
    okv_mock_destroy(&io);
}

static void test_put_remove_faults(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes before;
    struct bytes after;
    int value;

    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_put(s, "alpha", 1) == OKV_OK);
    CHECK(okv_put(s, "beta", 2) == OKV_OK);
    memset(&m, 0, sizeof(m));
    m.present[0] = m.present[1] = 1;
    m.value[0] = 1;
    m.value[1] = 2;

    /* OOM on the record buffer leaves map and file unchanged. */
    before = snapshot(&io, MP);
    okv_test_fail_allocation_after(0);
    CHECK(okv_put(s, "gamma", 3) == OKV_OUT_OF_MEMORY);
    reset_hooks();
    verify_store(s, &m);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);

    /* OOM inside openhash on a new key's key copy: nothing is inserted. */
    before = snapshot(&io, MP);
    hm_test_fail_allocation_after(0);
    CHECK(okv_put(s, "gamma", 3) == OKV_OUT_OF_MEMORY);
    reset_hooks();
    verify_store(s, &m);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);

    /* Write fails after a partial write; truncate rolls the file back. */
    before = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 5, 1);
    CHECK(okv_put(s, "gamma", 3) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_WRITE));
    okv_mock_clear_failures(&io);
    verify_store(s, &m);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);
    CHECK(okv_put(s, "gamma", 3) == OKV_OK);
    m.present[3] = 1;
    m.value[3] = 3;
    verify_store(s, &m);

    /* Failed update of an existing key restores the old value. */
    before = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 0, 1);
    CHECK(okv_put(s, "alpha", 100) == OKV_IO_ERROR);
    okv_mock_clear_failures(&io);
    verify_store(s, &m);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);

    /* Failed remove leaves the key and the file unchanged. */
    before = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 3, 1);
    CHECK(okv_remove(s, "beta") == OKV_IO_ERROR);
    okv_mock_clear_failures(&io);
    verify_store(s, &m);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);

    /* OOM on remove's record buffer leaves everything unchanged. */
    before = snapshot(&io, MP);
    okv_test_fail_allocation_after(0);
    CHECK(okv_remove(s, "beta") == OKV_OUT_OF_MEMORY);
    reset_hooks();
    verify_store(s, &m);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);

    /* Removing a missing key appends nothing. */
    before = snapshot(&io, MP);
    CHECK(okv_remove(s, "kk") == OKV_NOT_FOUND);
    expect_same_bytes(&io, MP, before);
    free_bytes(before);

    /* Key length limits. */
    {
        char *long_key = malloc((size_t)OKV_MAX_KEY_LENGTH + 2u);
        CHECK(long_key != NULL);
        memset(long_key, 'q', (size_t)OKV_MAX_KEY_LENGTH + 1u);
        long_key[(size_t)OKV_MAX_KEY_LENGTH + 1u] = '\0';
        before = snapshot(&io, MP);
        CHECK(okv_put(s, long_key, 1) == OKV_CAPACITY_OVERFLOW);
        expect_same_bytes(&io, MP, before);
        free_bytes(before);
        long_key[(size_t)OKV_MAX_KEY_LENGTH] = '\0';
        CHECK(okv_put(s, long_key, 77) == OKV_OK);
        CHECK(okv_get(s, long_key, &value) == OKV_OK && value == 77);
        CHECK(okv_remove(s, long_key) == OKV_OK);
        free(long_key);
    }

    /* A failed truncate after a failed write poisons the store. */
    before = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 5, 1);
    okv_mock_fail_on(&io, OKV_MOCK_OP_TRUNCATE, 1, 0, 1);
    CHECK(okv_put(s, "kk", 9) == OKV_IO_ERROR);
    okv_mock_clear_failures(&io);
    CHECK(okv_put(s, "kk", 9) == OKV_IO_ERROR);
    CHECK(okv_remove(s, "alpha") == OKV_IO_ERROR);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    /* Reads still work on a poisoned store. */
    CHECK(okv_get(s, "alpha", &value) == OKV_OK && value == 1);
    CHECK(okv_size(s) == model_count(&m));
    okv_close(s);

    /* Reopen with repair removes the 5 torn bytes; the data is intact. */
    s = open_mock(&io, MP, 0, OKV_TAIL_REPAIR, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    after = snapshot(&io, MP);
    CHECK(after.size == before.size);
    expect_same_bytes(&io, MP, before);
    free_bytes(after);
    free_bytes(before);
    okv_mock_destroy(&io);
}

/*
 * A failed remove whose rollback truncate also fails poisons the store. Later
 * writes, removes, syncs, and compaction are refused without an adapter call.
 */
static void test_remove_rollback_poison(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    unsigned long writes;
    unsigned long opens;
    int value = 0;

    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_put(s, "alpha", 1) == OKV_OK);
    CHECK(okv_put(s, "beta", 2) == OKV_OK);

    okv_mock_fail_on(&io, OKV_MOCK_OP_WRITE, 1, 3, 1);
    okv_mock_fail_on(&io, OKV_MOCK_OP_TRUNCATE, 1, 0, 1);
    CHECK(okv_remove(s, "alpha") == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_WRITE));
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_TRUNCATE));
    okv_mock_clear_failures(&io);

    /* The failed remove left the key in the map. Reads still work. */
    CHECK(okv_get(s, "alpha", &value) == OKV_OK && value == 1);
    CHECK(okv_size(s) == 2);

    writes = okv_mock_call_count(&io, OKV_MOCK_OP_WRITE);
    opens = okv_mock_call_count(&io, OKV_MOCK_OP_OPEN);
    CHECK(okv_remove(s, "beta") == OKV_IO_ERROR);
    CHECK(okv_put(s, "gamma", 3) == OKV_IO_ERROR);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_WRITE) == writes);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_OPEN) == opens);
    CHECK(okv_get(s, "beta", &value) == OKV_OK && value == 2);
    okv_close(s);
    okv_mock_destroy(&io);
}

static void test_sync_each_write(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes before;
    int value = 0;
    unsigned long writes;

    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_EACH_WRITE);
    CHECK(okv_put(s, "alpha", 1) == OKV_OK);

    /*
     * A sync failure after a complete append keeps the record in the file and
     * the value in the map, and poisons the store.
     */
    before = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC, 1, 0, 1);
    CHECK(okv_put(s, "beta", 2) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_SYNC));
    okv_mock_clear_failures(&io);
    CHECK(okv_get(s, "beta", &value) == OKV_OK && value == 2);
    {
        struct bytes after = snapshot(&io, MP);
        CHECK(after.size == before.size + 17u);
        free_bytes(after);
    }
    free_bytes(before);

    /* Poisoned: writes and syncs are refused before any adapter write. */
    writes = okv_mock_call_count(&io, OKV_MOCK_OP_WRITE);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_put(s, "gamma", 3) == OKV_IO_ERROR);
    CHECK(okv_remove(s, "alpha") == OKV_IO_ERROR);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_WRITE) == writes);
    CHECK(okv_get(s, "alpha", &value) == OKV_OK && value == 1);
    okv_close(s);

    /* Reopen replays both records. */
    memset(&m, 0, sizeof(m));
    m.present[0] = 1;
    m.value[0] = 1;
    m.present[1] = 1;
    m.value[1] = 2;
    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);

    /*
     * A sync failure after remove keeps the removal in the file and the map,
     * and poisons the store.
     */
    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_EACH_WRITE);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC, 1, 0, 1);
    CHECK(okv_remove(s, "alpha") == OKV_IO_ERROR);
    okv_mock_clear_failures(&io);
    CHECK(okv_get(s, "alpha", &value) == OKV_NOT_FOUND);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    okv_close(s);

    memset(&m, 0, sizeof(m));
    m.present[1] = 1;
    m.value[1] = 2;
    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * After one failed okv_sync the fault is gone, but a second sync must still
 * fail: the store is poisoned. Nothing is retried against the adapter.
 */
static void test_sync_failure_poisons(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    unsigned long syncs;
    int value = 0;

    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_put(s, "alpha", 1) == OKV_OK);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC, 1, 0, 1);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_SYNC));
    okv_mock_clear_failures(&io);

    syncs = okv_mock_call_count(&io, OKV_MOCK_OP_SYNC);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_SYNC) == syncs);
    CHECK(okv_put(s, "beta", 2) == OKV_IO_ERROR);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_get(s, "alpha", &value) == OKV_OK && value == 1);
    okv_close(s);

    memset(&m, 0, sizeof(m));
    m.present[0] = 1;
    m.value[0] = 1;
    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/* ------------------------------------------------------------------ */
/* Allocation-failure sweeps                                           */
/* ------------------------------------------------------------------ */

static void test_allocation_sweeps(void)
{
    /* Sweep open over every openkv and openhash allocation. */
    struct bytes golden = build_golden();
    for (int hook = 0; hook < 2; hook++) {
        for (size_t i = 0; i < 64; i++) {
            struct okv_mock_io io;
            struct openkv *s = NULL;
            struct okv_options strict = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
            enum okv_status st;
            struct model m;

            okv_mock_init(&io);
            CHECK(okv_mock_set_file(&io, MP, golden.data, golden.size));
            if (hook == 0) {
                okv_test_fail_allocation_after(i);
            } else {
                hm_test_fail_allocation_after(i);
            }
            st = okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io));
            reset_hooks();
            if (st == OKV_OK) {
                golden_model(GOLDEN_COUNT, &m);
                verify_store(s, &m);
                okv_close(s);
                okv_mock_destroy(&io);
                break;
            }
            CHECK(st == OKV_OUT_OF_MEMORY);
            CHECK(s == NULL && okv_mock_open_count(&io, MP) == 0);
            okv_mock_destroy(&io);
            CHECK(i < 63);
        }
    }

    /* Sweep put of a new key over both allocators. */
    for (int hook = 0; hook < 2; hook++) {
        struct okv_mock_io io;
        struct openkv *s;
        size_t i;
        okv_mock_init(&io);
        s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
        CHECK(okv_put(s, "alpha", 1) == OKV_OK);
        for (i = 0; i < 64; i++) {
            struct bytes before = snapshot(&io, MP);
            enum okv_status st;
            if (hook == 0) {
                okv_test_fail_allocation_after(i);
            } else {
                hm_test_fail_allocation_after(i);
            }
            st = okv_put(s, "kk", 5);
            reset_hooks();
            if (st == OKV_OK) {
                free_bytes(before);
                break;
            }
            CHECK(st == OKV_OUT_OF_MEMORY);
            expect_same_bytes(&io, MP, before);
            free_bytes(before);
            {
                int value = 0;
                CHECK(okv_get(s, "kk", &value) == OKV_NOT_FOUND);
                CHECK(okv_size(s) == 1);
            }
        }
        CHECK(i < 64);
        okv_close(s);
        okv_mock_destroy(&io);
    }
    free_bytes(golden);
}

/* ------------------------------------------------------------------ */
/* Compaction                                                          */
/* ------------------------------------------------------------------ */

static void build_compact_store(struct okv_mock_io *io, struct openkv **out,
                                struct model *m)
{
    struct openkv *s = open_mock(io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_put(s, "alpha", 1) == OKV_OK);
    CHECK(okv_put(s, "beta", 2) == OKV_OK);
    CHECK(okv_put(s, "gamma", 3) == OKV_OK);
    CHECK(okv_remove(s, "beta") == OKV_OK);
    CHECK(okv_put(s, "alpha", 10) == OKV_OK);
    memset(m, 0, sizeof(*m));
    m->present[0] = 1;
    m->value[0] = 10;
    m->present[3] = 1;
    m->value[3] = 3;
    *out = s;
}

static void test_compact_basic(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes b;
    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    CHECK(okv_compact(s) == OKV_OK);
    verify_store(s, &m);
    /* Header plus two PUT records (18 + 18 bytes); no REMOVE records. */
    b = snapshot(&io, MP);
    CHECK(b.size == 13u + 18u + 18u);
    free_bytes(b);
    CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
    CHECK(okv_put(s, "kk", 4) == OKV_OK);
    okv_close(s);

    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    m.present[5] = 1;
    m.value[5] = 4;
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);

    /* A store with no live entries compacts to a header-only file. */
    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    CHECK(okv_put(s, "x", 1) == OKV_OK);
    CHECK(okv_remove(s, "x") == OKV_OK);
    CHECK(okv_compact(s) == OKV_OK);
    b = snapshot(&io, MP);
    CHECK(b.size == 13);
    free_bytes(b);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * Failing the read or the apply of attributes stops compaction before the
 * original is touched. The store keeps its mode after a successful compaction.
 */
static void test_attribute_faults(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes original;
    uint32_t mode = 0;

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    CHECK(okv_mock_set_mode(&io, MP, 0640));

    /* Reading the mode fails: no temp file is created. */
    original = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_GET_ATTRIBUTES, 1, 0, 1);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_GET_ATTRIBUTES));
    okv_mock_clear_failures(&io);
    CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
    expect_same_bytes(&io, MP, original);
    free_bytes(original);
    verify_store(s, &m);

    /* Applying the mode fails: the temp file is removed, the original stays. */
    original = snapshot(&io, MP);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SET_ATTRIBUTES, 1, 0, 1);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_SET_ATTRIBUTES));
    okv_mock_clear_failures(&io);
    CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
    expect_same_bytes(&io, MP, original);
    free_bytes(original);
    verify_store(s, &m);
    CHECK(okv_mock_get_mode(&io, MP, &mode) && mode == 0640);

    /* Without faults the compacted file has the store's mode. */
    CHECK(okv_compact(s) == OKV_OK);
    CHECK(okv_mock_get_mode(&io, MP, &mode) && mode == 0640);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * Index of the last log entry for op on path, or -1. A NULL target matches any
 * target.
 */
static long log_last(const struct okv_mock_io *io, enum okv_mock_op op,
                     const char *path, const char *target)
{
    size_t n = okv_mock_log_count(io);
    long found = -1;
    for (size_t i = 0; i < n; i++) {
        const struct okv_mock_log_entry *e = okv_mock_log_at(io, i);
        if (e->op == op && strcmp(e->path, path) == 0 &&
            (target == NULL || strcmp(e->target, target) == 0)) {
            found = (long)i;
        }
    }
    return found;
}

/*
 * Index of the first log entry after index after for op on path, or -1. A NULL
 * target matches any target.
 */
static long log_first_after(const struct okv_mock_io *io, enum okv_mock_op op,
                            const char *path, const char *target, long after)
{
    size_t n = okv_mock_log_count(io);
    for (size_t i = 0; i < n; i++) {
        const struct okv_mock_log_entry *e = okv_mock_log_at(io, i);
        if ((long)i > after && e->op == op && strcmp(e->path, path) == 0 &&
            (target == NULL || strcmp(e->target, target) == 0)) {
            return (long)i;
        }
    }
    return -1;
}

/*
 * The temporary file is synced after its last write and before it replaces the
 * store. Checked on the call log, so a skipped sync cannot pass silently.
 */
static void test_compact_temp_sync_order(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    long last_write;
    long sync;
    long replace;

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    okv_mock_log_start(&io);
    CHECK(okv_compact(s) == OKV_OK);
    CHECK(!okv_mock_log_overflowed(&io));

    last_write = log_last(&io, OKV_MOCK_OP_WRITE, MP ".tmp", NULL);
    replace = log_first_after(&io, OKV_MOCK_OP_REPLACE, MP ".tmp", MP, -1);
    CHECK(last_write >= 0);
    CHECK(replace > last_write);
    sync = log_first_after(&io, OKV_MOCK_OP_SYNC, MP ".tmp", NULL, last_write);
    CHECK(sync > last_write);
    CHECK(sync < replace);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * The parent directory is synced after the replace, not before. A failed sync
 * is reported as OKV_IO_ERROR, and the compacted store stays usable.
 */
static void test_compact_parent_sync(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    long replace;
    long parent;
    struct bytes compacted;

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    okv_mock_log_start(&io);
    CHECK(okv_compact(s) == OKV_OK);
    replace = log_first_after(&io, OKV_MOCK_OP_REPLACE, MP ".tmp", MP, -1);
    CHECK(replace >= 0);
    parent = log_first_after(&io, OKV_MOCK_OP_SYNC_PARENT, MP, NULL, replace);
    CHECK(parent > replace);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    okv_mock_fail_on(&io, OKV_MOCK_OP_SYNC_PARENT, 1, 0, 1);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_SYNC_PARENT));
    okv_mock_clear_failures(&io);
    CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
    compacted = snapshot(&io, MP);
    CHECK(compacted.size == 13u + 18u + 18u);
    free_bytes(compacted);
    verify_store(s, &m);
    CHECK(okv_put(s, "kk", 4) == OKV_OK);
    CHECK(okv_remove(s, "kk") == OKV_OK);
    okv_close(s);
    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * If reopening the compacted file fails, the store is poisoned. Writes,
 * removes, syncs, and compaction are then refused without any call to the
 * adapter.
 */
static void test_compact_reopen_poison(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes compacted;
    unsigned long writes;
    unsigned long opens;
    unsigned long syncs;

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    okv_mock_reset_counts(&io);
    /* Call 1 is the temporary file open; call 2 reopens the compacted file. */
    okv_mock_fail_on(&io, OKV_MOCK_OP_OPEN, 2, 0, 1);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_OPEN));
    okv_mock_clear_failures(&io);
    compacted = snapshot(&io, MP);
    CHECK(compacted.size == 13u + 18u + 18u);
    free_bytes(compacted);
    verify_store(s, &m);

    writes = okv_mock_call_count(&io, OKV_MOCK_OP_WRITE);
    opens = okv_mock_call_count(&io, OKV_MOCK_OP_OPEN);
    syncs = okv_mock_call_count(&io, OKV_MOCK_OP_SYNC);
    CHECK(okv_put(s, "kk", 4) == OKV_IO_ERROR);
    CHECK(okv_remove(s, "alpha") == OKV_IO_ERROR);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_WRITE) == writes);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_OPEN) == opens);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_SYNC) == syncs);
    verify_store(s, &m);
    okv_close(s);

    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * A failed replacement whose reopen of the original also fails leaves the store
 * without a handle. It must report poisoning for every later operation while
 * the file on disk stays a consistent store.
 */
static void test_compact_restore_poison(void)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes original;
    unsigned long writes;
    unsigned long opens;
    unsigned long syncs;

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    original = snapshot(&io, MP);
    okv_mock_reset_counts(&io);

    /*
     * Call 1 of OPEN is the temporary file, so call 2 is the reopen of the
     * original that runs only after the replacement has failed.
     */
    okv_mock_fail_on(&io, OKV_MOCK_OP_REPLACE, 1, 0, 1);
    okv_mock_fail_on(&io, OKV_MOCK_OP_OPEN, 2, 0, 1);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_REPLACE));
    CHECK(okv_mock_fired(&io, OKV_MOCK_OP_OPEN));
    okv_mock_clear_failures(&io);

    CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
    expect_same_bytes(&io, MP, original);
    free_bytes(original);

    /*
     * The store has no handle left, so it must refuse before reaching the
     * adapter. A failed write would report the same status, so the adapter
     * must not be called at all.
     */
    writes = okv_mock_call_count(&io, OKV_MOCK_OP_WRITE);
    opens = okv_mock_call_count(&io, OKV_MOCK_OP_OPEN);
    syncs = okv_mock_call_count(&io, OKV_MOCK_OP_SYNC);
    CHECK(okv_put(s, "probe", 99) == OKV_IO_ERROR);
    CHECK(okv_remove(s, "alpha") == OKV_IO_ERROR);
    CHECK(okv_sync(s) == OKV_IO_ERROR);
    CHECK(okv_compact(s) == OKV_IO_ERROR);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_WRITE) == writes);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_OPEN) == opens);
    CHECK(okv_mock_call_count(&io, OKV_MOCK_OP_SYNC) == syncs);
    verify_store(s, &m);
    okv_close(s);

    s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

/* A leftover temporary file from an earlier compaction is replaced. */

static void test_compact_leftover_temp(void)
{
    static const unsigned char junk[] = "stale temp bytes";
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    struct bytes b;

    okv_mock_init(&io);
    build_compact_store(&io, &s, &m);
    CHECK(okv_mock_set_file(&io, MP ".tmp", junk, sizeof(junk) - 1));
    CHECK(okv_compact(s) == OKV_OK);
    CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
    verify_store(s, &m);
    b = snapshot(&io, MP);
    CHECK(b.size == 13u + 18u + 18u);
    free_bytes(b);
    okv_close(s);
    okv_mock_destroy(&io);
}

/*
 * Sweeps a failure over every call of each adapter operation used by
 * compaction. Whatever happens, the reopened file must match the model. A
 * failure before replace must leave the original bytes and no temp file.
 */
static void test_compact_fault_sweep(void)
{
    static const enum okv_mock_op ops[] = {
        OKV_MOCK_OP_OPEN,           OKV_MOCK_OP_WRITE,
        OKV_MOCK_OP_SYNC,           OKV_MOCK_OP_CLOSE,
        OKV_MOCK_OP_REPLACE,        OKV_MOCK_OP_SYNC_PARENT,
        OKV_MOCK_OP_TRUNCATE,       OKV_MOCK_OP_GET_ATTRIBUTES,
        OKV_MOCK_OP_SET_ATTRIBUTES,
    };
    for (size_t o = 0; o < sizeof(ops) / sizeof(ops[0]); o++) {
        for (unsigned long n = 1; n < 64; n++) {
            struct okv_mock_io io;
            struct openkv *s;
            struct model m;
            struct bytes original;
            int post_replace;
            struct okv_options strict = { 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL };
            enum okv_status st;

            okv_mock_init(&io);
            build_compact_store(&io, &s, &m);
            original = snapshot(&io, MP);
            okv_mock_reset_counts(&io);
            okv_mock_fail_on(&io, ops[o], n, 4, 1);
            st = okv_compact(s);
            if (!okv_mock_fired(&io, ops[o])) {
                CHECK(st == OKV_OK);
                free_bytes(original);
                okv_close(s);
                okv_mock_destroy(&io);
                break;
            }
            okv_mock_clear_failures(&io);
            CHECK(st == OKV_IO_ERROR);
            CHECK(!okv_mock_file_exists(&io, MP ".tmp"));

            /*
             * Failures before the replacement (every op except the reopen after
             * replace and the parent sync) must leave the original bytes.
             */
            post_replace = ops[o] == OKV_MOCK_OP_SYNC_PARENT ||
                           (ops[o] == OKV_MOCK_OP_OPEN && n >= 2);
            if (!post_replace) {
                expect_same_bytes(&io, MP, original);
            }
            free_bytes(original);

            /* The store is usable unless it reports poisoning after replace. */
            if (okv_put(s, "probe", 99) == OKV_OK) {
                CHECK(okv_remove(s, "probe") == OKV_OK);
            } else {
                CHECK(ops[o] == OKV_MOCK_OP_OPEN && n >= 2);
            }
            verify_store(s, &m);
            okv_close(s);

            /* Reopen: the file must match the model in every case. */
            s = NULL;
            CHECK(okv_open_with_ops(MP, &strict, &s, okv_mock_ops(&io)) ==
                  OKV_OK);
            verify_store(s, &m);
            okv_close(s);
            okv_mock_destroy(&io);
        }
    }
}

static void test_compact_allocation_sweep(void)
{
    for (size_t i = 0; i < 64; i++) {
        struct okv_mock_io io;
        struct openkv *s;
        struct model m;
        struct bytes before;
        enum okv_status st;

        okv_mock_init(&io);
        build_compact_store(&io, &s, &m);
        before = snapshot(&io, MP);
        okv_test_fail_allocation_after(i);
        st = okv_compact(s);
        reset_hooks();
        if (st == OKV_OK) {
            verify_store(s, &m);
            free_bytes(before);
            okv_close(s);
            okv_mock_destroy(&io);
            break;
        }
        CHECK(st == OKV_OUT_OF_MEMORY);
        expect_same_bytes(&io, MP, before);
        CHECK(!okv_mock_file_exists(&io, MP ".tmp"));
        verify_store(s, &m);
        free_bytes(before);
        okv_close(s);
        okv_mock_destroy(&io);
    }
}

/* ------------------------------------------------------------------ */
/* Randomized reference model                                          */
/* ------------------------------------------------------------------ */

static uint32_t xorshift(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_random_model(uint32_t seed)
{
    struct okv_mock_io io;
    struct openkv *s;
    struct model m;
    uint32_t state = seed;

    okv_mock_init(&io);
    s = open_mock(&io, MP, 1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
    memset(&m, 0, sizeof(m));

    for (int step = 0; step < 4000; step++) {
        int k = (int)(xorshift(&state) % KEY_COUNT);
        uint32_t op = xorshift(&state) % 100;
        if (op < 45) {
            int v = (int)(xorshift(&state) % 2001u) - 1000;
            CHECK(okv_put(s, KEYS[k], v) == OKV_OK);
            m.present[k] = 1;
            m.value[k] = v;
        } else if (op < 75) {
            enum okv_status st = okv_remove(s, KEYS[k]);
            if (m.present[k]) {
                CHECK(st == OKV_OK);
                m.present[k] = 0;
            } else {
                CHECK(st == OKV_NOT_FOUND);
            }
        } else if (op < 85) {
            okv_close(s);
            s = open_mock(&io, MP, 0, OKV_TAIL_STRICT, OKV_SYNC_MANUAL);
        } else if (op < 93) {
            CHECK(okv_compact(s) == OKV_OK);
        } else {
            CHECK(okv_sync(s) == OKV_OK);
        }
        if (step % 50 == 0) {
            verify_store(s, &m);
        }
    }
    verify_store(s, &m);
    okv_close(s);
    okv_mock_destroy(&io);
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--emit") == 0) {
        return emit_golden(argv[2]);
    }
    if (argc != 2) {
        fprintf(stderr, "usage: %s golden_fixture_path\n", argv[0]);
        return 1;
    }

    test_crc_vectors();
    test_crc_table();
    test_header_bytes();
    test_record_encoding();
    test_record_prefix_decode();
    test_golden_fixture(argv[1]);
    test_short_reads();
    test_truncation_every_offset();

    test_every_single_bit_flip();
    test_crafted_invalid_records();
    test_open_and_create();
    test_open_faults();
    test_resolve_faults();
    test_repair_then_put();

    test_put_remove_faults();
    test_remove_rollback_poison();
    test_sync_each_write();
    test_sync_failure_poisons();

    test_allocation_sweeps();
    test_compact_basic();
    test_compact_leftover_temp();
    test_attribute_faults();
    test_compact_temp_sync_order();
    test_compact_parent_sync();
    test_compact_reopen_poison();
    test_compact_restore_poison();

    test_compact_fault_sweep();
    test_compact_allocation_sweep();
    test_random_model(UINT32_C(0x6d2b79f5));
    test_random_model(UINT32_C(0x1b873593));

    reset_hooks();
    printf("internal tests passed (%d checks)\n", checks_run);
    return 0;
}
