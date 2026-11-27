/*
 * libFuzzer harness. Uses only the in-memory mock adapter, so it never writes
 * to the file system.
 *
 * Input byte 0 selects the mode:
 *   bit 0: repair tail policy (recovery mode) or unused
 *   bit 1: operation mode (write round trip) instead of recovery mode
 *   bit 2: sync after each write (operation mode only)
 * Recovery mode: the remaining bytes are a candidate log file. An independent
 * parser decides whether strict open must succeed, and what repair must keep.
 * Operation mode: the remaining bytes drive put/remove/compact/reopen. The
 * file bytes are checked against encoded records, and reopening must match the
 * model.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mock_io.h"
#include "openkv.h"
#include "openkv_internal.h"

#define FZ_PATH "/fuzz/kv"
#define FZ_MAX_ENTRIES 512u
/* libFuzzer's default max_len is 4096; this bound keeps the model within
 * FZ_MAX_ENTRIES. */
#define FZ_MAX_INPUT 4096u

#define FUZZ_CHECK(condition)                                               \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "fuzz check failed: %s at %s:%d\n", #condition, \
                    __FILE__, __LINE__);                                    \
            abort();                                                        \
        }                                                                   \
    } while (0)

/* Bitwise CRC-32 reference, independent of the implementation's table. */
static uint32_t ref_crc32(const unsigned char *data, size_t length)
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

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

struct fz_entry {
    size_t key_offset;
    size_t key_len;
    int32_t value;
    int present;
};

struct fz_model {
    struct fz_entry entries[FZ_MAX_ENTRIES];
    size_t count;
    size_t valid_end;
    int header_ok;
    int complete;
};

static struct fz_entry *find_entry(struct fz_model *m,
                                   const unsigned char *data, size_t key_offset,
                                   size_t key_len)
{
    for (size_t i = 0; i < m->count; i++) {
        if (m->entries[i].key_len == key_len &&
            memcmp(data + m->entries[i].key_offset, data + key_offset,
                   key_len) == 0) {
            return &m->entries[i];
        }
    }
    return NULL;
}

/* Independent replay of a candidate log. Stops at the first invalid record. */
static void fz_parse(const unsigned char *data, size_t size, struct fz_model *m)
{
    static const unsigned char magic[8] = { 'O', 'P', 'E', 'N',
                                            'K', 'V', '0', '1' };
    size_t offset = 13;

    memset(m, 0, sizeof(*m));
    m->valid_end = 13;
    m->header_ok = size >= 13 && memcmp(data, magic, 8) == 0 &&
                   le32(data + 8) == 1 && data[12] == 0;
    if (!m->header_ok) {
        return;
    }
    while (offset < size) {
        uint8_t type;
        uint32_t key_len;
        uint32_t raw_value;
        size_t total;
        struct fz_entry *entry;

        if (size - offset < 9) {
            break;
        }
        type = data[offset];
        key_len = le32(data + offset + 1);
        raw_value = le32(data + offset + 5);
        if (type != 1 && type != 2) {
            break;
        }
        if (key_len > (uint32_t)(1024u * 1024u)) {
            break;
        }
        if (type == 2 && raw_value != 0) {
            break;
        }
        total = 9u + (size_t)key_len + 4u;
        if (size - offset < total) {
            break;
        }
        if (ref_crc32(data + offset, 9u + (size_t)key_len) !=
            le32(data + offset + 9 + key_len)) {
            break;
        }
        if (memchr(data + offset + 9, 0, key_len) != NULL) {
            break;
        }

        entry = find_entry(m, data, offset + 9, key_len);
        if (type == 1) {
            if (entry == NULL) {
                if (m->count >= FZ_MAX_ENTRIES) {
                    abort();
                }
                entry = &m->entries[m->count++];
                entry->key_offset = offset + 9;
                entry->key_len = key_len;
                entry->present = 0;
            }
            entry->present = 1;
            entry->value = (int32_t)raw_value;
        } else if (entry != NULL) {
            entry->present = 0;
        }
        offset += total;
        m->valid_end = offset;
    }
    m->complete = m->valid_end == size;
}

static void check_store_matches(const struct openkv *s,
                                const unsigned char *data,
                                const struct fz_model *m)
{
    size_t present = 0;
    for (size_t i = 0; i < m->count; i++) {
        const struct fz_entry *e = &m->entries[i];
        char *key = malloc(e->key_len + 1);
        int value = 0x2468ACE;
        enum okv_status st;
        FUZZ_CHECK(key != NULL);
        memcpy(key, data + e->key_offset, e->key_len);
        key[e->key_len] = '\0';
        st = okv_get(s, key, &value);
        if (e->present) {
            FUZZ_CHECK(st == OKV_OK);
            FUZZ_CHECK(value == e->value);
            present++;
        } else {
            FUZZ_CHECK(st == OKV_NOT_FOUND);
            FUZZ_CHECK(value == 0x2468ACE);
        }
        free(key);
    }
    FUZZ_CHECK(okv_size(s) == present);
}

static void fuzz_recovery(const unsigned char *data, size_t size, int repair)
{
    struct okv_mock_io io;
    struct okv_options options;
    struct openkv *s = NULL;
    struct fz_model m;
    enum okv_status st;

    fz_parse(data, size, &m);
    okv_mock_init(&io);
    if (size > 0) {
        FUZZ_CHECK(okv_mock_set_file(&io, FZ_PATH, data, size));
    } else {
        FUZZ_CHECK(okv_mock_set_file(&io, FZ_PATH, NULL, 0));
    }
    options.create_if_missing = 0;
    options.tail_policy = repair ? OKV_TAIL_REPAIR : OKV_TAIL_STRICT;
    options.sync_policy = OKV_SYNC_MANUAL;

    st = okv_open_with_ops(FZ_PATH, &options, &s, okv_mock_ops(&io));
    if (!m.header_ok) {
        FUZZ_CHECK(st == OKV_CORRUPT);
    } else if (repair) {
        const unsigned char *file = NULL;
        size_t file_size = 0;
        FUZZ_CHECK(st == OKV_OK);
        FUZZ_CHECK(okv_mock_get_file(&io, FZ_PATH, &file, &file_size));
        FUZZ_CHECK(file_size == m.valid_end);
    } else {
        FUZZ_CHECK(st == (m.complete ? OKV_OK : OKV_CORRUPT));
    }

    if (st == OKV_OK) {
        FUZZ_CHECK(s != NULL);
        check_store_matches(s, data, &m);
        FUZZ_CHECK(okv_sync(s) == OKV_OK);
        okv_close(s);
        FUZZ_CHECK(okv_mock_open_count(&io, FZ_PATH) == 0);
    } else {
        FUZZ_CHECK(s == NULL);
        FUZZ_CHECK(okv_mock_open_count(&io, FZ_PATH) == 0);
    }
    okv_mock_destroy(&io);
}

/* Key table for operation mode: empty, ASCII, high bytes, and UTF-8 keys. */
static const char *const FZ_KEYS[16] = {
    "",    "a",        "b",        "ab",  "ba",        "aa",
    "bb",  "\xc3\xa9", "\xff",     "aab", "\303\251b", "b\xc3\xa9",
    "abb", "bab",      "\xff\xff", "ccc",
};

struct fz_ops_model {
    int present[16];
    int32_t value[16];
};

static void append_bytes(unsigned char *file, size_t *length,
                         const unsigned char *record, size_t record_size)
{
    memcpy(file + *length, record, record_size);
    *length += record_size;
}

static void fuzz_operations(const unsigned char *data, size_t size,
                            int sync_each_write)
{
    struct okv_mock_io io;
    struct okv_options options;
    struct openkv *s = NULL;
    struct fz_ops_model model;
    unsigned char *expected = NULL;
    size_t expected_length = 0;
    size_t expected_capacity = 0;
    int bytes_known = 1;
    size_t pos = 0;
    size_t operations = 0;

    expected_capacity = 13 + 4096u * 32u;
    expected = malloc(expected_capacity);
    FUZZ_CHECK(expected != NULL);
    okv_encode_header(expected);
    expected_length = 13;
    memset(&model, 0, sizeof(model));

    okv_mock_init(&io);
    options.create_if_missing = 1;
    options.tail_policy = OKV_TAIL_STRICT;
    options.sync_policy =
        sync_each_write ? OKV_SYNC_EACH_WRITE : OKV_SYNC_MANUAL;
    FUZZ_CHECK(okv_open_with_ops(FZ_PATH, &options, &s, okv_mock_ops(&io)) ==
               OKV_OK);

    while (pos + 2 <= size && operations < 512) {
        unsigned op = data[pos] % 8u;
        unsigned k = data[pos + 1] % 16u;
        operations++;
        pos += 2;
        if (op < 3) {
            uint32_t raw;
            int32_t value;
            if (pos + 2 > size) {
                break;
            }
            raw = ((uint32_t)data[pos] << 8) | (uint32_t)data[pos + 1];
            value = raw >= 0x8000u ? (int32_t)raw - 0x10000 : (int32_t)raw;
            pos += 2;
            FUZZ_CHECK(okv_put(s, FZ_KEYS[k], value) == OKV_OK);
            model.present[k] = 1;
            model.value[k] = value;
            if (bytes_known) {
                unsigned char record[64];
                size_t record_size = 0;
                FUZZ_CHECK(okv_encode_record(record, sizeof(record),
                                             OKV_RECORD_TYPE_PUT, FZ_KEYS[k],
                                             (uint32_t)strlen(FZ_KEYS[k]),
                                             value, &record_size) == OKV_OK);
                append_bytes(expected, &expected_length, record, record_size);
            }
        } else if (op < 5) {
            enum okv_status st = okv_remove(s, FZ_KEYS[k]);
            if (model.present[k]) {
                FUZZ_CHECK(st == OKV_OK);
                model.present[k] = 0;
                if (bytes_known) {
                    unsigned char record[64];
                    size_t record_size = 0;
                    FUZZ_CHECK(okv_encode_record(record, sizeof(record),
                                                 OKV_RECORD_TYPE_REMOVE,
                                                 FZ_KEYS[k],
                                                 (uint32_t)strlen(FZ_KEYS[k]),
                                                 0, &record_size) == OKV_OK);
                    append_bytes(expected, &expected_length, record,
                                 record_size);
                }
            } else {
                FUZZ_CHECK(st == OKV_NOT_FOUND);
            }
        } else if (op == 5) {
            FUZZ_CHECK(okv_compact(s) == OKV_OK);
            bytes_known = 0;
        } else if (op == 6) {
            okv_close(s);
            s = NULL;
            options.create_if_missing = 0;
            FUZZ_CHECK(okv_open_with_ops(FZ_PATH, &options, &s,
                                         okv_mock_ops(&io)) == OKV_OK);
        } else {
            FUZZ_CHECK(okv_sync(s) == OKV_OK);
        }

        {
            int value_read = 0;
            enum okv_status st = okv_get(s, FZ_KEYS[k], &value_read);
            if (model.present[k]) {
                FUZZ_CHECK(st == OKV_OK && value_read == model.value[k]);
            } else {
                FUZZ_CHECK(st == OKV_NOT_FOUND);
            }
        }
    }

    FUZZ_CHECK(okv_sync(s) == OKV_OK);
    okv_close(s);
    s = NULL;

    {
        const unsigned char *file = NULL;
        size_t file_size = 0;
        struct fz_model parsed;

        FUZZ_CHECK(okv_mock_get_file(&io, FZ_PATH, &file, &file_size));
        fz_parse(file, file_size, &parsed);
        FUZZ_CHECK(parsed.header_ok && parsed.complete);
        if (bytes_known) {
            FUZZ_CHECK(file_size == expected_length);
            FUZZ_CHECK(memcmp(file, expected, expected_length) == 0);
        }
    }

    /* Reopen strictly and compare with the operation model. */
    options.create_if_missing = 0;
    options.tail_policy = OKV_TAIL_STRICT;
    FUZZ_CHECK(okv_open_with_ops(FZ_PATH, &options, &s, okv_mock_ops(&io)) ==
               OKV_OK);
    {
        size_t present = 0;
        for (int i = 0; i < 16; i++) {
            int value_read = 0;
            enum okv_status st = okv_get(s, FZ_KEYS[i], &value_read);
            if (model.present[i]) {
                FUZZ_CHECK(st == OKV_OK && value_read == model.value[i]);
                present++;
            } else {
                FUZZ_CHECK(st == OKV_NOT_FOUND);
            }
        }
        FUZZ_CHECK(okv_size(s) == present);
    }
    okv_close(s);
    FUZZ_CHECK(okv_mock_open_count(&io, FZ_PATH) == 0);
    okv_mock_destroy(&io);
    free(expected);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t mode;

    if (size == 0 || size > FZ_MAX_INPUT) {
        return 0;
    }
    mode = data[0];
    if (mode & 0x02u) {
        fuzz_operations(data + 1, size - 1, (mode & 0x04u) != 0);
    } else {
        fuzz_recovery(data + 1, size - 1, (mode & 0x01u) != 0);
    }
    return 0;
}
