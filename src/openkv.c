#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "hashmap.h"
#include "openkv.h"
#include "openkv_internal.h"

#if CHAR_BIT != 8
#error "openkv requires 8-bit bytes"
#endif /* CHAR_BIT != 8 */

#if !defined(UINT64_MAX)
#error "openkv requires an exact 64-bit unsigned integer type"
#endif /* UINT64_MAX */

#if INT_MAX != 2147483647
#error "openkv requires 32-bit int values"
#endif /* INT_MAX != 2147483647 */

#define OKV_TMP_SUFFIX ".tmp"
#define OKV_TMP_SUFFIX_LENGTH 4u

#ifdef OPENKV_TESTING
static int okv_test_failure_armed;
static size_t okv_test_successes_left;

void okv_test_fail_allocation_after(size_t successful_allocations)
{
    okv_test_failure_armed = 1;
    okv_test_successes_left = successful_allocations;
}

void okv_test_allow_all_allocations(void)
{
    okv_test_failure_armed = 0;
    okv_test_successes_left = 0;
}

static int okv_test_should_fail(void)
{
    if (!okv_test_failure_armed) {
        return 0;
    }
    if (okv_test_successes_left == 0) {
        okv_test_failure_armed = 0;
        return 1;
    }
    okv_test_successes_left--;
    return 0;
}

static void *okv_test_malloc(size_t size)
{
    return okv_test_should_fail() ? NULL : malloc(size);
}

#define OKV_MALLOC(size) okv_test_malloc(size)
#define OKV_FREE(ptr) free(ptr)
#else
#define OKV_MALLOC(size) malloc(size)
#define OKV_FREE(ptr) free(ptr)
#endif /* OPENKV_TESTING */

struct openkv {
    struct hashmap *map;
    struct okv_options options;
    char *path;
    struct okv_file file;
    int file_open;
    const struct okv_io_ops *io;
    uint64_t file_size;
    int poisoned;
};

const char *okv_status_string(enum okv_status status)
{
    switch (status) {
    case OKV_OK:
        return "ok";
    case OKV_NOT_FOUND:
        return "not found";
    case OKV_INVALID_ARGUMENT:
        return "invalid argument";
    case OKV_OUT_OF_MEMORY:
        return "out of memory";
    case OKV_IO_ERROR:
        return "I/O error";
    case OKV_CORRUPT:
        return "corrupt";
    case OKV_CAPACITY_OVERFLOW:
        return "capacity overflow";
    default:
        return "unknown status";
    }
}

static enum okv_status okv_map_status(enum hm_status status)
{
    switch (status) {
    case HM_OK:
        return OKV_OK;
    case HM_NOT_FOUND:
        return OKV_NOT_FOUND;
    case HM_INVALID_ARGUMENT:
        return OKV_INVALID_ARGUMENT;
    case HM_OUT_OF_MEMORY:
        return OKV_OUT_OF_MEMORY;
    case HM_CAPACITY_OVERFLOW:
        return OKV_CAPACITY_OVERFLOW;
    default:
        return OKV_IO_ERROR;
    }
}

/*
 * Copies the path the store keeps for its whole life, so a caller may reuse or
 * free its own buffer as soon as okv_open returns.
 */
static enum okv_status okv_copy_path(const char *path, char **out_path)
{
    size_t length = strlen(path);
    char *copy;

    if (length == SIZE_MAX) {
        return OKV_CAPACITY_OVERFLOW;
    }
    copy = OKV_MALLOC(length + 1);
    if (copy == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    memcpy(copy, path, length + 1);
    *out_path = copy;
    return OKV_OK;
}

/* Returns the key length, or OKV_CAPACITY_OVERFLOW when it is too long. */
static enum okv_status okv_key_length_checked(const char *key,
                                              uint32_t *out_length)
{
    size_t length = 0;
    while (key[length] != '\0') {
        if (length == (size_t)OKV_MAX_KEY_LENGTH) {
            return OKV_CAPACITY_OVERFLOW;
        }
        length++;
    }
    *out_length = (uint32_t)length;
    return OKV_OK;
}

static enum okv_status okv_file_write(struct openkv *store, uint64_t offset,
                                      const unsigned char *buffer,
                                      size_t length)
{
    return store->io->write_all_at(store->io->context, &store->file, offset,
                                   buffer, length);
}

static enum okv_status okv_file_truncate(struct openkv *store, uint64_t length)
{
    return store->io->truncate(store->io->context, &store->file, length);
}

static enum okv_status okv_file_sync(struct openkv *store)
{
    return store->io->sync(store->io->context, &store->file);
}

/*
 * Reads exactly length bytes unless the file ends first. complete is set to 1
 * only when every byte was read. Short reads from the adapter are retried.
 */
static enum okv_status okv_read_exact(struct openkv *store, uint64_t offset,
                                      unsigned char *buffer, size_t length,
                                      int *complete)
{
    size_t got = 0;

    *complete = 0;
    while (got < length) {
        size_t more = 0;
        enum okv_status status =
            store->io->read_at(store->io->context, &store->file, offset + got,
                               buffer + got, length - got, &more);
        if (status != OKV_OK || more > length - got) {
            return OKV_IO_ERROR;
        }
        if (more == 0) {
            break;
        }
        got += more;
    }
    *complete = got == length;
    return OKV_OK;
}

/* Encodes one record into a newly allocated buffer owned by the caller. */
static enum okv_status okv_build_record(const char *key, uint32_t key_len,
                                        uint8_t type, int32_t value,
                                        unsigned char **out_record,
                                        size_t *out_size)
{
    size_t size = 0;
    size_t encoded = 0;
    unsigned char *record;
    enum okv_status status = okv_record_total_size(key_len, &size);

    if (status != OKV_OK) {
        return status;
    }
    record = OKV_MALLOC(size);
    if (record == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    status =
        okv_encode_record(record, size, type, key, key_len, value, &encoded);
    if (status != OKV_OK || encoded != size) {
        OKV_FREE(record);
        return status != OKV_OK ? status : OKV_IO_ERROR;
    }
    *out_record = record;
    *out_size = size;
    return OKV_OK;
}

/*
 * The stored CRC covers the record prefix and the key. The four bytes that
 * follow the key carry it.
 */
static int okv_replay_crc_matches(const unsigned char *prefix,
                                  const unsigned char *body, uint32_t key_len)
{
    uint32_t crc = okv_crc32_init();
    uint32_t stored;

    crc = okv_crc32_update(crc, prefix, OKV_RECORD_PREFIX_SIZE);
    crc = okv_crc32_update(crc, body, key_len);
    crc = okv_crc32_final(crc);
    stored = okv_decode_u32le(body + key_len);
    return crc == stored;
}

/*
 * Applies one record the caller has already validated. A REMOVE for an absent
 * key is a valid no-op during replay.
 */
static enum okv_status okv_replay_apply(struct openkv *store,
                                        const struct okv_record_info *info,
                                        const char *key)
{
    enum hm_status status;

    if (info->type == OKV_RECORD_TYPE_PUT) {
        status = hm_put(store->map, key, info->value);
    } else {
        status = hm_remove(store->map, key);
        if (status == HM_NOT_FOUND) {
            status = HM_OK;
        }
    }
    return okv_map_status(status);
}

/*
 * Reads the record at offset, checks it against the file bounds, its CRC, and
 * the key, then applies it. Sets *out_invalid when the bytes are not a record,
 * which ends the replay; *out_next keeps its input value then. offset must be
 * less than file_size.
 */
static enum okv_status okv_replay_one(struct openkv *store, uint64_t offset,
                                      uint64_t file_size, uint64_t *out_next,
                                      int *out_invalid)
{
    unsigned char prefix[OKV_RECORD_PREFIX_SIZE];
    struct okv_record_info info;
    unsigned char *body;
    size_t body_len;
    size_t total = 0;
    int complete = 0;
    enum okv_status status;

    *out_invalid = 0;

    if (file_size - offset < OKV_RECORD_PREFIX_SIZE) {
        *out_invalid = 1;
        return OKV_OK;
    }
    status = okv_read_exact(store, offset, prefix, sizeof(prefix), &complete);
    if (status != OKV_OK) {
        return status;
    }
    if (!complete || okv_decode_record_prefix(prefix, &info) != OKV_OK) {
        *out_invalid = 1;
        return OKV_OK;
    }
    if (okv_record_total_size(info.key_len, &total) != OKV_OK ||
        total > file_size - offset) {
        *out_invalid = 1;
        return OKV_OK;
    }

    body_len = info.key_len + OKV_RECORD_CRC_SIZE;
    body = OKV_MALLOC(body_len + 1);
    if (body == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    status = okv_read_exact(store, offset + OKV_RECORD_PREFIX_SIZE, body,
                            body_len, &complete);
    if (status != OKV_OK) {
        OKV_FREE(body);
        return status;
    }
    if (!complete || !okv_replay_crc_matches(prefix, body, info.key_len) ||
        memchr(body, '\0', info.key_len) != NULL) {
        OKV_FREE(body);
        *out_invalid = 1;
        return OKV_OK;
    }

    body[info.key_len] = '\0';
    status = okv_replay_apply(store, &info, (const char *)body);
    OKV_FREE(body);
    if (status != OKV_OK) {
        return status;
    }

    *out_next = offset + total;
    return OKV_OK;
}

/*
 * Replays records from the file into the map. Strict policy fails on the first
 * invalid record. Repair policy truncates the file at the first invalid record.
 */
static enum okv_status okv_replay(struct openkv *store, uint64_t file_size)
{
    uint64_t offset = OKV_HEADER_SIZE;
    uint64_t valid_end = OKV_HEADER_SIZE;
    int invalid_tail = 0;

    while (offset < file_size) {
        uint64_t next = offset;
        int invalid = 0;
        enum okv_status status;

        status = okv_replay_one(store, offset, file_size, &next, &invalid);
        if (status != OKV_OK) {
            return status;
        }
        if (invalid) {
            invalid_tail = 1;
            break;
        }
        offset = next;
        valid_end = offset;
    }

    if (invalid_tail) {
        if (store->options.tail_policy != OKV_TAIL_REPAIR) {
            return OKV_CORRUPT;
        }
        if (okv_file_truncate(store, valid_end) != OKV_OK ||
            okv_file_sync(store) != OKV_OK) {
            return OKV_IO_ERROR;
        }
        store->file_size = valid_end;
        return OKV_OK;
    }
    store->file_size = file_size;
    return OKV_OK;
}

/*
 * Copies the caller's options, or fills in the defaults when options is NULL.
 * Each field must hold a legal value, because the store keeps the copy for
 * every later operation.
 */
static enum okv_status okv_parse_options(const struct okv_options *options,
                                         struct okv_options *out)
{
    if (options == NULL) {
        out->create_if_missing = 0;
        out->tail_policy = OKV_TAIL_STRICT;
        out->sync_policy = OKV_SYNC_MANUAL;
        return OKV_OK;
    }
    if (options->create_if_missing != 0 && options->create_if_missing != 1) {
        return OKV_INVALID_ARGUMENT;
    }
    if (options->tail_policy != OKV_TAIL_STRICT &&
        options->tail_policy != OKV_TAIL_REPAIR) {
        return OKV_INVALID_ARGUMENT;
    }
    if (options->sync_policy != OKV_SYNC_MANUAL &&
        options->sync_policy != OKV_SYNC_EACH_WRITE) {
        return OKV_INVALID_ARGUMENT;
    }
    *out = *options;
    return OKV_OK;
}

/*
 * Replaces the copied path with the resolved absolute path. Later operations,
 * including compaction, use it, so a chdir after open cannot redirect them and
 * a symbolic link is replaced only through its target.
 */
static enum okv_status okv_resolve_store_path(struct openkv *store,
                                              const char *path)
{
    char *resolved = NULL;
    enum okv_status status;

    status = store->io->resolve(store->io->context, path, &resolved);
    if (status != OKV_OK) {
        return status == OKV_OUT_OF_MEMORY ? OKV_OUT_OF_MEMORY : OKV_IO_ERROR;
    }
    OKV_FREE(store->path);
    store->path = resolved;
    return OKV_OK;
}

/*
 * Writes the header of a file this call created, then syncs the file and the
 * parent directory before the store is handed to the caller.
 */
static enum okv_status okv_create_header(struct openkv *store)
{
    const struct okv_io_ops *io = store->io;
    unsigned char header[OKV_HEADER_SIZE];

    okv_encode_header(header);
    if (okv_file_write(store, 0, header, sizeof(header)) != OKV_OK ||
        okv_file_sync(store) != OKV_OK ||
        io->sync_parent(io->context, store->path) != OKV_OK) {
        return OKV_IO_ERROR;
    }
    store->file_size = OKV_HEADER_SIZE;
    return OKV_OK;
}

/* Validates the header of an existing file and replays its records. */
static enum okv_status okv_load_existing(struct openkv *store)
{
    const struct okv_io_ops *io = store->io;
    uint64_t size = 0;
    unsigned char header[OKV_HEADER_SIZE];
    int complete = 0;
    enum okv_status status;

    if (io->size(io->context, &store->file, &size) != OKV_OK) {
        return OKV_IO_ERROR;
    }
    if (size < OKV_HEADER_SIZE) {
        return OKV_CORRUPT;
    }
    status = okv_read_exact(store, 0, header, sizeof(header), &complete);
    if (status != OKV_OK) {
        return status;
    }
    if (!complete || !okv_header_is_valid(header)) {
        return OKV_CORRUPT;
    }
    return okv_replay(store, size);
}

/*
 * Opens a store through the given adapter. okv_open and the testing hook both
 * end here, so every failure must leave no file behind that this call created.
 */
static enum okv_status okv_open_store(const char *path,
                                      const struct okv_options *options,
                                      struct openkv **out_store,
                                      const struct okv_io_ops *io)
{
    struct okv_options parsed;
    struct openkv *store = NULL;
    enum okv_status status = OKV_OK;
    enum okv_open_mode mode;
    int created = 0;

    if (out_store == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    *out_store = NULL;
    if (path == NULL || path[0] == '\0' || io == NULL) {
        return OKV_INVALID_ARGUMENT;
    }

    status = okv_parse_options(options, &parsed);
    if (status != OKV_OK) {
        return status;
    }
    mode = parsed.create_if_missing ? OKV_OPEN_OR_CREATE : OKV_OPEN_EXISTING;

    /* Allocate everything before touching the file so OOM leaves no file. */
    store = OKV_MALLOC(sizeof(*store));
    if (store == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    store->map = NULL;
    store->options = parsed;
    store->path = NULL;
    store->file.native = -1;
    store->file_open = 0;
    store->io = io;
    store->file_size = 0;
    store->poisoned = 0;

    status = okv_copy_path(path, &store->path);
    if (status != OKV_OK) {
        goto fail;
    }
    store->map = hm_create();
    if (store->map == NULL) {
        status = OKV_OUT_OF_MEMORY;
        goto fail;
    }

    status = io->open(io->context, path, mode, &store->file, &created);
    if (status != OKV_OK) {
        if (status != OKV_NOT_FOUND) {
            status = OKV_IO_ERROR;
        }
        goto fail;
    }
    store->file_open = 1;

    status = okv_resolve_store_path(store, path);
    if (status != OKV_OK) {
        goto fail_created;
    }

    if (created) {
        status = okv_create_header(store);
    } else {
        status = okv_load_existing(store);
    }
    if (status != OKV_OK) {
        goto fail_created;
    }

    *out_store = store;
    return OKV_OK;

fail_created:
    /*
     * A file this call created must not outlive the failure. A file that was
     * already there keeps its bytes and is only closed by the path below.
     */
    if (created) {
        (void)io->close(io->context, &store->file);
        store->file_open = 0;
        (void)io->remove(io->context, store->path);
    }

fail:
    if (store->file_open) {
        (void)io->close(io->context, &store->file);
        store->file_open = 0;
    }
    hm_free(store->map);
    OKV_FREE(store->path);
    OKV_FREE(store);
    return status;
}

enum okv_status okv_open(const char *path, const struct okv_options *options,
                         struct openkv **out_store)
{
    return okv_open_store(path, options, out_store, okv_platform_io_ops());
}

#ifdef OPENKV_TESTING
enum okv_status okv_open_with_ops(const char *path,
                                  const struct okv_options *options,
                                  struct openkv **out_store,
                                  const struct okv_io_ops *io)
{
    return okv_open_store(path, options, out_store, io);
}
#endif /* OPENKV_TESTING */
void okv_close(struct openkv *store)
{
    if (store == NULL) {
        return;
    }
    if (store->file_open) {
        (void)store->io->close(store->io->context, &store->file);
        store->file_open = 0;
    }
    hm_free(store->map);
    OKV_FREE(store->path);
    OKV_FREE(store);
}

enum okv_status okv_get(const struct openkv *store, const char *key,
                        int *out_value)
{
    if (store == NULL || key == NULL || out_value == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    return okv_map_status(hm_get(store->map, key, out_value));
}

/*
 * Syncs after a complete append when the store is configured for it. A failed
 * sync poisons the store: after a failed fsync the kernel may have dropped the
 * unwritten data and cleared the error, so a later sync is not evidence of
 * durability.
 */
static enum okv_status okv_sync_after_write(struct openkv *store)
{
    if (store->options.sync_policy == OKV_SYNC_EACH_WRITE &&
        okv_file_sync(store) != OKV_OK) {
        store->poisoned = 1;
        return OKV_IO_ERROR;
    }
    return OKV_OK;
}

enum okv_status okv_put(struct openkv *store, const char *key, int value)
{
    uint32_t key_len = 0;
    unsigned char *record = NULL;
    size_t record_size = 0;
    int existed = 0;
    int old_value = 0;
    enum hm_status hs;
    uint64_t prior_size;
    enum okv_status status;

    if (store == NULL || key == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    status = okv_key_length_checked(key, &key_len);
    if (status != OKV_OK) {
        return status;
    }
    if (store->poisoned) {
        return OKV_IO_ERROR;
    }
    status = okv_build_record(key, key_len, OKV_RECORD_TYPE_PUT, value, &record,
                              &record_size);
    if (status != OKV_OK) {
        return status;
    }
    if (store->file_size > UINT64_MAX - record_size) {
        OKV_FREE(record);
        return OKV_CAPACITY_OVERFLOW;
    }

    hs = hm_get(store->map, key, &old_value);
    if (hs == HM_OK) {
        existed = 1;
    } else if (hs != HM_NOT_FOUND) {
        OKV_FREE(record);
        return okv_map_status(hs);
    }

    /* The map is updated first; hm_put only allocates for a new key. */
    hs = hm_put(store->map, key, value);
    if (hs != HM_OK) {
        OKV_FREE(record);
        return okv_map_status(hs);
    }

    prior_size = store->file_size;
    if (okv_file_write(store, prior_size, record, record_size) != OKV_OK) {
        enum okv_status truncate_status = okv_file_truncate(store, prior_size);
        int restored;

        if (existed) {
            restored = hm_put(store->map, key, old_value) == HM_OK;
        } else {
            restored = hm_remove(store->map, key) == HM_OK;
        }
        if (truncate_status != OKV_OK || !restored) {
            store->poisoned = 1;
        }
        OKV_FREE(record);
        return OKV_IO_ERROR;
    }
    OKV_FREE(record);
    store->file_size = prior_size + record_size;
    return okv_sync_after_write(store);
}

enum okv_status okv_remove(struct openkv *store, const char *key)
{
    uint32_t key_len = 0;
    unsigned char *record = NULL;
    size_t record_size = 0;
    int present;
    enum hm_status hs;
    uint64_t prior_size;
    enum okv_status status;

    if (store == NULL || key == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    status = okv_key_length_checked(key, &key_len);
    if (status != OKV_OK) {
        return status;
    }
    if (store->poisoned) {
        return OKV_IO_ERROR;
    }

    /* Removal needs only presence, never the value being removed. */
    present = hm_contains(store->map, key);
    if (present == 0) {
        return OKV_NOT_FOUND;
    }
    if (present < 0) {
        return OKV_INVALID_ARGUMENT;
    }

    status = okv_build_record(key, key_len, OKV_RECORD_TYPE_REMOVE, 0, &record,
                              &record_size);
    if (status != OKV_OK) {
        return status;
    }
    if (store->file_size > UINT64_MAX - record_size) {
        OKV_FREE(record);
        return OKV_CAPACITY_OVERFLOW;
    }

    prior_size = store->file_size;
    if (okv_file_write(store, prior_size, record, record_size) != OKV_OK) {
        if (okv_file_truncate(store, prior_size) != OKV_OK) {
            store->poisoned = 1;
        }
        OKV_FREE(record);
        return OKV_IO_ERROR;
    }
    OKV_FREE(record);
    store->file_size = prior_size + record_size;

    hs = hm_remove(store->map, key);
    if (hs != HM_OK) {
        store->poisoned = 1;
        return OKV_IO_ERROR;
    }
    return okv_sync_after_write(store);
}

enum okv_status okv_sync(struct openkv *store)
{
    if (store == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (store->poisoned) {
        return OKV_IO_ERROR;
    }
    if (okv_file_sync(store) != OKV_OK) {
        store->poisoned = 1;
        return OKV_IO_ERROR;
    }
    return OKV_OK;
}

struct okv_compact_context {
    struct openkv *store;
    struct okv_file *file;
    uint64_t offset;
    enum okv_status status;
};

/*
 * Writes one live entry as a PUT record. The first failure is kept in the
 * context so the remaining visits return at once and the caller aborts.
 */
static void okv_compact_visit(const char *key, int value, void *context)
{
    struct okv_compact_context *ctx = context;
    size_t key_len_size;
    unsigned char *record = NULL;
    size_t record_size = 0;
    enum okv_status status;

    if (ctx->status != OKV_OK) {
        return;
    }
    key_len_size = strlen(key);
    if (key_len_size > (size_t)OKV_MAX_KEY_LENGTH) {
        ctx->status = OKV_CAPACITY_OVERFLOW;
        return;
    }
    status = okv_build_record(key, (uint32_t)key_len_size, OKV_RECORD_TYPE_PUT,
                              value, &record, &record_size);
    if (status != OKV_OK) {
        ctx->status = status;
        return;
    }
    if (ctx->offset > UINT64_MAX - record_size) {
        OKV_FREE(record);
        ctx->status = OKV_CAPACITY_OVERFLOW;
        return;
    }
    if (ctx->store->io->write_all_at(ctx->store->io->context, ctx->file,
                                     ctx->offset, record,
                                     record_size) != OKV_OK) {
        ctx->status = OKV_IO_ERROR;
    } else {
        ctx->offset += record_size;
    }
    OKV_FREE(record);
}

/*
 * Reopens the original path after a failed replacement so the store keeps a
 * usable handle. If that fails the store is poisoned.
 */
static void okv_restore_original(struct openkv *store, const char *temp_path)
{
    int created = 0;

    (void)store->io->remove(store->io->context, temp_path);
    if (store->io->open(store->io->context, store->path, OKV_OPEN_EXISTING,
                        &store->file, &created) == OKV_OK) {
        store->file_open = 1;
    } else {
        store->file_open = 0;
        store->poisoned = 1;
    }
}

/*
 * The store reserves <path>.tmp for compaction, so the caller removes it on
 * every path out of okv_compact.
 */
static enum okv_status okv_compact_temp_path(const char *path, char **out_path)
{
    size_t path_len = strlen(path);
    char *temp_path;

    if (path_len > SIZE_MAX - OKV_TMP_SUFFIX_LENGTH - 1) {
        return OKV_CAPACITY_OVERFLOW;
    }
    temp_path = OKV_MALLOC(path_len + OKV_TMP_SUFFIX_LENGTH + 1);
    if (temp_path == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    memcpy(temp_path, path, path_len);
    memcpy(temp_path + path_len, OKV_TMP_SUFFIX, OKV_TMP_SUFFIX_LENGTH + 1);
    *out_path = temp_path;
    return OKV_OK;
}

/*
 * Writes the header and every live entry to the temporary file, and reports
 * the size of the compacted log.
 */
static enum okv_status okv_compact_fill(struct openkv *store,
                                        struct okv_file *file,
                                        uint64_t *out_size)
{
    const struct okv_io_ops *io = store->io;
    unsigned char header[OKV_HEADER_SIZE];
    struct okv_compact_context ctx;
    enum okv_status status;

    okv_encode_header(header);
    status = io->write_all_at(io->context, file, 0, header, sizeof(header));
    if (status != OKV_OK) {
        return OKV_IO_ERROR;
    }

    ctx.store = store;
    ctx.file = file;
    ctx.offset = OKV_HEADER_SIZE;
    ctx.status = OKV_OK;
    if (hm_foreach(store->map, okv_compact_visit, &ctx) != HM_OK) {
        ctx.status = OKV_IO_ERROR;
    }
    if (ctx.status != OKV_OK) {
        return ctx.status;
    }

    *out_size = ctx.offset;
    return OKV_OK;
}

/*
 * Builds the whole compacted log in a temporary file and returns with that
 * file closed. It takes the store's attributes before any byte is written, so
 * it is never looser than the file it replaces, and it is synced before the
 * caller renames it into place. A failure removes the temporary file.
 */
static enum okv_status okv_compact_build_temp(struct openkv *store,
                                              const char *temp_path,
                                              uint64_t *out_size)
{
    const struct okv_io_ops *io = store->io;
    struct okv_attributes attributes;
    struct okv_file temp_file;
    int temp_open = 0;
    int created = 0;
    enum okv_status status;
    enum okv_status close_status;

    /* Read the store's mode first, so a failure here creates no temp file. */
    status = io->get_attributes(io->context, &store->file, &attributes);
    if (status != OKV_OK) {
        return OKV_IO_ERROR;
    }

    status = io->open(io->context, temp_path, OKV_OPEN_TRUNCATE, &temp_file,
                      &created);
    if (status != OKV_OK) {
        (void)io->remove(io->context, temp_path);
        return OKV_IO_ERROR;
    }
    temp_open = 1;

    status = io->set_attributes(io->context, &temp_file, &attributes);
    if (status != OKV_OK) {
        status = OKV_IO_ERROR;
        goto abort;
    }

    status = okv_compact_fill(store, &temp_file, out_size);
    if (status != OKV_OK) {
        goto abort;
    }

    status = io->sync(io->context, &temp_file);
    if (status != OKV_OK) {
        status = OKV_IO_ERROR;
        goto abort;
    }

    close_status = io->close(io->context, &temp_file);
    temp_open = 0;
    if (close_status != OKV_OK) {
        status = OKV_IO_ERROR;
        goto abort;
    }
    return OKV_OK;

abort:
    if (temp_open) {
        (void)io->close(io->context, &temp_file);
    }
    (void)io->remove(io->context, temp_path);
    return status;
}

enum okv_status okv_compact(struct openkv *store)
{
    const struct okv_io_ops *io;
    char *temp_path = NULL;
    int created = 0;
    enum okv_status status;
    enum okv_status close_status;
    uint64_t compacted_size = 0;

    if (store == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (store->poisoned) {
        return OKV_IO_ERROR;
    }
    io = store->io;

    status = okv_compact_temp_path(store->path, &temp_path);
    if (status != OKV_OK) {
        return status;
    }
    status = okv_compact_build_temp(store, temp_path, &compacted_size);
    if (status != OKV_OK) {
        OKV_FREE(temp_path);
        return status;
    }

    /*
     * Release the store handle before replacing the target. Windows refuses to
     * replace an open file, so the handle is closed on every platform.
     */
    close_status = io->close(io->context, &store->file);
    store->file_open = 0;
    if (close_status != OKV_OK) {
        goto restore;
    }
    status = io->replace(io->context, temp_path, store->path);
    if (status != OKV_OK) {
        goto restore;
    }

    if (io->open(io->context, store->path, OKV_OPEN_EXISTING, &store->file,
                 &created) != OKV_OK) {
        store->poisoned = 1;
        OKV_FREE(temp_path);
        return OKV_IO_ERROR;
    }
    store->file_open = 1;
    store->file_size = compacted_size;
    OKV_FREE(temp_path);

    /*
     * The compacted file is complete and in place at this point. A failed
     * parent-directory sync is reported with this status but leaves the store
     * usable and the file consistent.
     */
    return io->sync_parent(io->context, store->path) == OKV_OK ? OKV_OK
                                                               : OKV_IO_ERROR;

restore:
    okv_restore_original(store, temp_path);
    OKV_FREE(temp_path);
    return OKV_IO_ERROR;
}

size_t okv_size(const struct openkv *store)
{
    return store == NULL ? 0 : hm_size(store->map);
}

enum okv_status okv_foreach(const struct openkv *store, okv_visit_fn visit,
                            void *context)
{
    if (store == NULL || visit == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    return okv_map_status(hm_foreach(store->map, visit, context));
}
