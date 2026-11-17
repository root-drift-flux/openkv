#ifndef OPENKV_MOCK_IO_H
#define OPENKV_MOCK_IO_H

#include <stddef.h>
#include <stdint.h>

#include "openkv_internal.h"

#define OKV_MOCK_MAX_PATH 256u
#define OKV_MOCK_MAX_FILES 8u
#define OKV_MOCK_LOG_MAX 128u

/* Operations that can be made to fail deterministically. */
typedef enum {
    OKV_MOCK_OP_OPEN = 0,
    OKV_MOCK_OP_CLOSE,
    OKV_MOCK_OP_READ,
    OKV_MOCK_OP_WRITE,
    OKV_MOCK_OP_SYNC,
    OKV_MOCK_OP_TRUNCATE,
    OKV_MOCK_OP_SIZE,
    OKV_MOCK_OP_REPLACE,
    OKV_MOCK_OP_REMOVE,
    OKV_MOCK_OP_SYNC_PARENT,
    OKV_MOCK_OP_RESOLVE,
    OKV_MOCK_OP_GET_ATTRIBUTES,
    OKV_MOCK_OP_SET_ATTRIBUTES,
    OKV_MOCK_OP_COUNT
} okv_mock_op;

/* One adapter call in the ordered log. target is used by replace only. */
typedef struct {
    okv_mock_op op;
    char path[OKV_MOCK_MAX_PATH];
    char target[OKV_MOCK_MAX_PATH];
    int failed;
} okv_mock_log_entry;

typedef struct {
    int used;
    char path[OKV_MOCK_MAX_PATH];
    unsigned char *data;
    size_t size;
    size_t capacity;
    unsigned open_count;
    uint32_t mode;
    uint64_t uid;
    uint64_t gid;
} okv_mock_entry;

/*
 * In-memory file system for tests and fuzzing. Replace follows Windows
 * semantics: it fails when the target is still open, so compaction must close
 * the store handle before replacing the file.
 */
typedef struct okv_mock_io {
    okv_io_ops ops;
    okv_mock_entry files[OKV_MOCK_MAX_FILES];
    unsigned long op_counts[OKV_MOCK_OP_COUNT];
    int fail_armed[OKV_MOCK_OP_COUNT];
    unsigned long fail_call[OKV_MOCK_OP_COUNT];
    size_t fail_partial[OKV_MOCK_OP_COUNT];
    int fail_once[OKV_MOCK_OP_COUNT];
    int fired[OKV_MOCK_OP_COUNT];
    size_t max_read_chunk;
    int log_enabled;
    int log_overflow;
    size_t log_count;
    okv_mock_log_entry log[OKV_MOCK_LOG_MAX];
} okv_mock_io;

void okv_mock_init(okv_mock_io *io);
void okv_mock_destroy(okv_mock_io *io);
const okv_io_ops *okv_mock_ops(okv_mock_io *io);

int okv_mock_set_file(okv_mock_io *io, const char *path,
                      const unsigned char *data, size_t size);
int okv_mock_get_file(const okv_mock_io *io, const char *path,
                      const unsigned char **data, size_t *size);
int okv_mock_file_exists(const okv_mock_io *io, const char *path);
size_t okv_mock_file_count(const okv_mock_io *io);
unsigned okv_mock_open_count(const okv_mock_io *io, const char *path);
/* Mode bits of a mock file: new files get 0644, temp files start at 0600. */
int okv_mock_get_mode(const okv_mock_io *io, const char *path,
                      uint32_t *out_mode);
int okv_mock_set_mode(okv_mock_io *io, const char *path, uint32_t mode);

/*
 * Arms a failure for the call_number-th call (1-based) of op after the last
 * reset of that op's counter. once = 1 fails only that call; once = 0 fails
 * every call from that point on. partial_write_bytes applies to writes only.
 */
void okv_mock_fail_on(okv_mock_io *io, okv_mock_op op,
                      unsigned long call_number, size_t partial_write_bytes,
                      int once);
void okv_mock_clear_failures(okv_mock_io *io);
int okv_mock_fired(const okv_mock_io *io, okv_mock_op op);
void okv_mock_reset_counts(okv_mock_io *io);
unsigned long okv_mock_call_count(const okv_mock_io *io, okv_mock_op op);
void okv_mock_set_max_read_chunk(okv_mock_io *io, size_t chunk);

/*
 * Ordered log of adapter calls. Logging starts empty and stops recording when
 * OKV_MOCK_LOG_MAX calls have been made; okv_mock_log_overflowed reports that.
 */
void okv_mock_log_start(okv_mock_io *io);
size_t okv_mock_log_count(const okv_mock_io *io);
const okv_mock_log_entry *okv_mock_log_at(const okv_mock_io *io, size_t index);
int okv_mock_log_overflowed(const okv_mock_io *io);

#endif
