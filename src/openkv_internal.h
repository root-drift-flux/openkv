#ifndef OPENKV_INTERNAL_H
#define OPENKV_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "openkv.h"

#define OKV_HEADER_SIZE 13u
#define OKV_RECORD_PREFIX_SIZE 9u
#define OKV_RECORD_CRC_SIZE 4u
#define OKV_FORMAT_VERSION 1u
#define OKV_HEADER_FLAGS 0u
#define OKV_RECORD_TYPE_PUT 0x01u
#define OKV_RECORD_TYPE_REMOVE 0x02u

/*
 * Platform file handle stored by value. The adapter writes a file descriptor
 * or HANDLE into native, so opening a file never allocates.
 */
typedef struct okv_file {
    intptr_t native;
} okv_file;

/*
 * Permission bits and ownership of a file. mode holds only the rwx bits, 0 to
 * 0777. Adapters without POSIX ownership report zero and ignore the values.
 */
typedef struct okv_attributes {
    uint32_t mode;
    uint64_t uid;
    uint64_t gid;
} okv_attributes;

typedef enum {
    OKV_OPEN_EXISTING = 0,  /* Missing file -> OKV_NOT_FOUND. */
    OKV_OPEN_OR_CREATE = 1, /* Open or create; out_created reports creation. */
    OKV_OPEN_TRUNCATE = 2   /* Create a new empty file. Any leftover entry at
                               path, including a symbolic link, is removed first
                               and never followed. */
} okv_open_mode;

typedef struct okv_io_ops {
    void *context;
    enum okv_status (*open)(void *context, const char *path, okv_open_mode mode,
                            okv_file *out_file, int *out_created);
    enum okv_status (*close)(void *context, okv_file *file);
    enum okv_status (*read_at)(void *context, okv_file *file, uint64_t offset,
                               unsigned char *buffer, size_t length,
                               size_t *out_read);
    enum okv_status (*write_all_at)(void *context, okv_file *file,
                                    uint64_t offset,
                                    const unsigned char *buffer, size_t length);
    enum okv_status (*sync)(void *context, okv_file *file);
    enum okv_status (*truncate)(void *context, okv_file *file, uint64_t length);
    enum okv_status (*size)(void *context, okv_file *file, uint64_t *out_size);
    enum okv_status (*replace)(void *context, const char *from, const char *to);
    enum okv_status (*remove)(void *context, const char *path);
    enum okv_status (*sync_parent)(void *context, const char *path);
    /*
     * Returns a newly allocated absolute path for an existing file. The caller
     * releases it with free(). Symbolic links are followed on POSIX.
     */
    enum okv_status (*resolve)(void *context, const char *path,
                               char **out_path);
    /* Reads the permission bits, owner, and group of an open file. */
    enum okv_status (*get_attributes)(void *context, okv_file *file,
                                      okv_attributes *out_attributes);
    /*
     * Applies attributes to an open file. Owner and group are restored where
     * the platform allows it. If they cannot be, no access is granted that
     * the original file did not already grant.
     */
    enum okv_status (*set_attributes)(void *context, okv_file *file,
                                      const okv_attributes *attributes);
} okv_io_ops;

/* Returns the platform adapter for the current build. */
const okv_io_ops *okv_platform_io_ops(void);

uint32_t okv_crc32_init(void);
uint32_t okv_crc32_update(uint32_t crc, const void *data, size_t length);
uint32_t okv_crc32_final(uint32_t crc);
uint32_t okv_crc32(const void *data, size_t length);

void okv_encode_u32le(unsigned char out[4], uint32_t value);
uint32_t okv_decode_u32le(const unsigned char in[4]);

void okv_encode_header(unsigned char out[OKV_HEADER_SIZE]);
int okv_header_is_valid(const unsigned char in[OKV_HEADER_SIZE]);

typedef struct {
    uint8_t type;
    uint32_t key_len;
    int32_t value;
} okv_record_info;

/* Returns OKV_CORRUPT when key_len exceeds OKV_MAX_KEY_LENGTH. */
enum okv_status okv_record_total_size(uint32_t key_len, size_t *out_size);

/*
 * Encodes one record into out. capacity must be at least the total size.
 * key must point to key_len bytes (may be any pointer when key_len is 0).
 */
enum okv_status okv_encode_record(unsigned char *out, size_t capacity,
                                  uint8_t type, const char *key,
                                  uint32_t key_len, int32_t value,
                                  size_t *out_size);

/* Decodes and validates the fixed 9-byte prefix. Does not check the key or CRC.
 */
enum okv_status
okv_decode_record_prefix(const unsigned char in[OKV_RECORD_PREFIX_SIZE],
                         okv_record_info *out);

#ifdef OPENKV_TESTING
enum okv_status okv_open_with_ops(const char *path,
                                  const struct okv_options *options,
                                  struct openkv **out_store,
                                  const okv_io_ops *io);
void okv_test_fail_allocation_after(size_t successful_allocations);
void okv_test_allow_all_allocations(void);
#endif

#endif
