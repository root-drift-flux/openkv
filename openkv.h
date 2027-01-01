#ifndef OPENKV_H
#define OPENKV_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum key length in bytes, excluding the terminating NUL byte. */
#define OKV_MAX_KEY_LENGTH (1024u * 1024u)

enum okv_status {
	OKV_OK = 0,
	OKV_NOT_FOUND = 1,
	OKV_INVALID_ARGUMENT = -1,
	OKV_OUT_OF_MEMORY = -2,
	OKV_IO_ERROR = -3,
	OKV_CORRUPT = -4,
	OKV_CAPACITY_OVERFLOW = -5
};

/* Returns a stable string for a known status, or "unknown status". */
const char *okv_status_string(enum okv_status status);

enum okv_tail_policy { OKV_TAIL_STRICT = 0, OKV_TAIL_REPAIR = 1 };

/* OKV_SYNC_EACH_WRITE: a failed sync after a write poisons the store
 * (okv_sync). */
enum okv_sync_policy { OKV_SYNC_MANUAL = 0, OKV_SYNC_EACH_WRITE = 1 };

struct okv_options {
	int create_if_missing;		  /* 0 = fail if missing, 1 = create */
	enum okv_tail_policy tail_policy; /* strict default */
	enum okv_sync_policy sync_policy; /* manual default */
};

/*
 * Opaque persistent string-to-int store. A store owns its file handle, its
 * in-memory map, and its copied path. A store is not thread-safe; callers must
 * provide external synchronization when sharing it between threads.
 *
 * There is no file lock. Two stores open on the same file, in one process or
 * several, overwrite each other's records, and a put that returned OKV_OK can
 * be lost. Open each file with one store at a time.
 */
struct openkv;

/*
 * Opens a store at path. path must be a nonempty NUL-terminated path. options
 * may be NULL for defaults: create_if_missing = 0, OKV_TAIL_STRICT, and
 * OKV_SYNC_MANUAL. out_store must be non-NULL and is set to NULL on error.
 * Returns OKV_NOT_FOUND when the file is missing and creation is disabled.
 * Existing files are validated and replayed. A missing file is created with a
 * synced header when create_if_missing is 1; on POSIX a new file is created
 * with mode 0600 subject to the umask. An interrupted creation can leave an
 * empty file, which later opens report as corrupt. Opening the same file twice
 * does not lock it; see the note on the store type. The path is resolved to an
 * absolute path before the file is opened, following symbolic links on POSIX,
 * and that resolved path is the one opened; on POSIX a symbolic link appearing
 * at it afterwards is refused rather than followed. Later operations, including
 * compaction, use the resolved path, so changing the working directory after
 * open does not affect the store.
 */
enum okv_status okv_open(const char *path, const struct okv_options *options,
			 struct openkv **out_store);

/*
 * Closes the store and frees all memory it owns. Passing NULL is allowed.
 * Closing does not implicitly sync; call okv_sync first when needed. A close
 * requested from an okv_foreach callback is held until that traversal returns.
 */
void okv_close(struct openkv *store);

/*
 * Inserts or updates a key and appends a PUT record. Keys are NUL-terminated
 * strings; the empty key is valid. Returns OKV_CAPACITY_OVERFLOW when the key
 * is longer than OKV_MAX_KEY_LENGTH. A failed write is rolled back by
 * truncating the log and restoring the map when possible.
 */
enum okv_status okv_put(struct openkv *store, const char *key, int value);

/*
 * Looks up key and writes *out_value when found. Returns OKV_NOT_FOUND and
 * leaves *out_value unchanged when absent, and OKV_CAPACITY_OVERFLOW when the
 * key is longer than OKV_MAX_KEY_LENGTH.
 */
enum okv_status okv_get(const struct openkv *store, const char *key,
			int *out_value);

/*
 * Removes an existing key and appends a REMOVE record. Returns OKV_NOT_FOUND
 * without appending a record when the key is absent, and OKV_CAPACITY_OVERFLOW
 * when the key is longer than OKV_MAX_KEY_LENGTH.
 */
enum okv_status okv_remove(struct openkv *store, const char *key);

/*
 * Flushes the file with the platform durability operation. Calling this on a
 * clean store is allowed. Returns OKV_IO_ERROR if the platform sync fails.
 *
 * A failed sync poisons the store. This call and later writes, removes, syncs,
 * and compaction then return OKV_IO_ERROR, and reads still work. After a failed
 * sync the durable contents are unknown, so close the store and reopen the file
 * to see what it holds. A retry does not clear the poison.
 */
enum okv_status okv_sync(struct openkv *store);

/*
 * Atomically compacts the log to a header plus PUT records for all live
 * entries. On failure before replacement, the original file and map remain
 * intact and the temporary file is removed when possible.
 *
 * The compacted file keeps the store's permission bits. On POSIX, compaction
 * fails with OKV_IO_ERROR if the store's owner or group cannot be preserved;
 * the original file, including its permissions, owner, group, and contents, is
 * left unchanged and the store remains usable. On Windows the file gets the
 * ACL it inherits from its directory instead. See docs/DESIGN.md for why
 * compaction fails instead of reducing permissions.
 *
 * The temporary file is <path>.tmp, and the store reserves that name. Any entry
 * already at that name, including a symbolic link, is deleted before the new
 * temporary file is created exclusively. A symbolic link is removed, and its
 * target is not touched. Do not use <path>.tmp for other data.
 */
enum okv_status okv_compact(struct openkv *store);

/* Returns the live entry count, or 0 when store is NULL. */
size_t okv_size(const struct openkv *store);

/*
 * Visits every live entry in unspecified order. Keys are borrowed for the
 * duration of the callback and must not be retained. Calling okv_put,
 * okv_remove, or okv_compact from the callback returns OKV_INVALID_ARGUMENT.
 * okv_close from the callback takes effect once the traversal returns, so the
 * store stays alive for the rest of it. context may be NULL.
 */
typedef void (*okv_visit_fn)(const char *key, int value, void *context);

/* Returns OKV_INVALID_ARGUMENT when store or visit is NULL. */
enum okv_status okv_foreach(const struct openkv *store, okv_visit_fn visit,
			    void *context);

#ifdef __cplusplus
}
#endif

#endif
