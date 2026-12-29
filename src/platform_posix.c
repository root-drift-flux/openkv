/* Feature-test macros must be defined by the source. */
/* NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */
/* macOS hides O_NOFOLLOW unless _DARWIN_C_SOURCE is set. */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif /* __APPLE__ */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif /* _POSIX_C_SOURCE */
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif /* _XOPEN_SOURCE */
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif /* _FILE_OFFSET_BITS */
/* NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "openkv_internal.h"

#if !defined(INT64_MAX)
#error "openkv POSIX adapter requires a 64-bit signed off_t range"
#endif /* INT64_MAX */

/*
 * Every descriptor is close-on-exec. O_NONBLOCK and O_NOCTTY keep a FIFO or a
 * terminal from blocking the open or becoming the controlling terminal. Such
 * files are refused right after the open, before any read or write.
 */
static int okv_posix_retry_open(const char *path, int flags, mode_t mode)
{
	int fd;
	do {
		fd = open(path, flags | O_CLOEXEC | O_NONBLOCK | O_NOCTTY,
			  mode);
	} while (fd < 0 && errno == EINTR);
	return fd;
}

/* Returns OKV_OK only for a regular file. Pipes, devices, and sockets fail. */
static enum okv_status okv_posix_require_regular(int fd)
{
	struct stat info;
	int result;

	do {
		result = fstat(fd, &info);
	} while (result != 0 && errno == EINTR);
	if (result != 0 || !S_ISREG(info.st_mode))
		return OKV_IO_ERROR;
	return OKV_OK;
}

static enum okv_status okv_posix_open(void *context, const char *path,
				      enum okv_open_mode mode,
				      struct okv_file *out_file,
				      int *out_created)
{
	int fd = -1;
	int created = 0;

	(void)context;
	if (path == NULL || out_file == NULL || out_created == NULL)
		return OKV_INVALID_ARGUMENT;
	out_file->native = -1;
	*out_created = 0;

	if (mode == OKV_OPEN_EXISTING) {
		/*
		 * The path is already canonical, so a symbolic link at it now
		 * means it was swapped in after resolution. Refuse to follow
		 * that rather than hand back a file the store never validated.
		 */
		fd = okv_posix_retry_open(path, O_RDWR | O_NOFOLLOW, 0);
		if (fd < 0) {
			return (errno == ENOENT || errno == ELOOP)
				       ? OKV_NOT_FOUND
				       : OKV_IO_ERROR;
		}
	} else if (mode == OKV_OPEN_TRUNCATE) {
		/* unlink removes a leftover symbolic link itself, not its
		 * target. */
		if (unlink(path) != 0 && errno != ENOENT)
			return OKV_IO_ERROR;
		fd = okv_posix_retry_open(
			path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
		if (fd < 0)
			return OKV_IO_ERROR;
	} else {
		fd = okv_posix_retry_open(path, O_RDWR | O_CREAT | O_EXCL,
					  0600);
		if (fd >= 0) {
			created = 1;
		} else if (errno == EEXIST) {
			fd = okv_posix_retry_open(path, O_RDWR | O_NOFOLLOW, 0);
			if (fd < 0)
				return OKV_IO_ERROR;
		} else {
			return OKV_IO_ERROR;
		}
	}

	if (okv_posix_require_regular(fd) != OKV_OK) {
		(void)close(fd);
		return OKV_IO_ERROR;
	}
	out_file->native = fd;
	*out_created = created;
	return OKV_OK;
}

static enum okv_status okv_posix_close(void *context, struct okv_file *file)
{
	(void)context;
	if (file == NULL || file->native < 0)
		return OKV_INVALID_ARGUMENT;
	int result = close((int)file->native);
	file->native = -1;
	return result == 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_posix_read_at(void *context, struct okv_file *file,
					 uint64_t offset, unsigned char *buffer,
					 size_t length, size_t *out_read)
{
	size_t total = 0;

	(void)context;
	if (file == NULL || buffer == NULL || out_read == NULL)
		return OKV_INVALID_ARGUMENT;
	*out_read = 0;
	if (offset > (uint64_t)INT64_MAX ||
	    (uint64_t)length > (uint64_t)INT64_MAX - offset)
		return OKV_IO_ERROR;
	while (total < length) {
		ssize_t count = pread((int)file->native, buffer + total,
				      length - total, (off_t)(offset + total));
		if (count < 0) {
			if (errno == EINTR)
				continue;
			return OKV_IO_ERROR;
		}
		if (count == 0)
			break;
		total += (size_t)count;
	}
	*out_read = total;
	return OKV_OK;
}

static enum okv_status
okv_posix_write_all_at(void *context, struct okv_file *file, uint64_t offset,
		       const unsigned char *buffer, size_t length)
{
	size_t total = 0;

	(void)context;
	if (file == NULL || (buffer == NULL && length > 0))
		return OKV_INVALID_ARGUMENT;
	if (offset > (uint64_t)INT64_MAX ||
	    (uint64_t)length > (uint64_t)INT64_MAX - offset) {
		return OKV_IO_ERROR;
	}
	while (total < length) {
		ssize_t count = pwrite((int)file->native, buffer + total,
				       length - total, (off_t)(offset + total));
		if (count < 0) {
			if (errno == EINTR)
				continue;
			return OKV_IO_ERROR;
		}
		if (count == 0)
			return OKV_IO_ERROR;
		total += (size_t)count;
	}
	return OKV_OK;
}

static enum okv_status okv_posix_sync(void *context, struct okv_file *file)
{
	int result;

	(void)context;
	if (file == NULL)
		return OKV_INVALID_ARGUMENT;
	do {
		result = fsync((int)file->native);
	} while (result != 0 && errno == EINTR);
	return result == 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_posix_truncate(void *context, struct okv_file *file,
					  uint64_t length)
{
	int result;

	(void)context;
	if (file == NULL)
		return OKV_INVALID_ARGUMENT;
	if (length > (uint64_t)INT64_MAX)
		return OKV_IO_ERROR;
	do {
		result = ftruncate((int)file->native, (off_t)length);
	} while (result != 0 && errno == EINTR);
	return result == 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_posix_size(void *context, struct okv_file *file,
				      uint64_t *out_size)
{
	struct stat info;
	int result;

	(void)context;
	if (file == NULL || out_size == NULL)
		return OKV_INVALID_ARGUMENT;
	do {
		result = fstat((int)file->native, &info);
	} while (result != 0 && errno == EINTR);
	if (result != 0 || info.st_size < 0)
		return OKV_IO_ERROR;
	*out_size = (uint64_t)info.st_size;
	return OKV_OK;
}

static enum okv_status okv_posix_replace(void *context, const char *from,
					 const char *to)
{
	(void)context;
	if (from == NULL || to == NULL)
		return OKV_INVALID_ARGUMENT;
	return rename(from, to) == 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_posix_remove(void *context, const char *path)
{
	(void)context;
	if (path == NULL)
		return OKV_INVALID_ARGUMENT;
	return unlink(path) == 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_posix_sync_parent(void *context, const char *path)
{
	const char *slash;
	char *directory = NULL;
	const char *dir_path = ".";
	int fd;
	int sync_result;

	(void)context;
	if (path == NULL)
		return OKV_INVALID_ARGUMENT;
	slash = strrchr(path, '/');
	if (slash == path) {
		dir_path = "/";
	} else if (slash != NULL) {
		size_t length = (size_t)(slash - path);
		directory = malloc(length + 1);
		if (directory == NULL)
			return OKV_IO_ERROR;
		memcpy(directory, path, length);
		directory[length] = '\0';
		dir_path = directory;
	}

	fd = okv_posix_retry_open(dir_path, O_RDONLY, 0);
	if (fd < 0) {
		free(directory);
		return OKV_IO_ERROR;
	}
	do {
		sync_result = fsync(fd);
	} while (sync_result != 0 && errno == EINTR);
	/* Closing a read-only directory fd cannot undo a successful fsync. */
	(void)close(fd);
	free(directory);
	return sync_result == 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status
okv_posix_get_attributes(void *context, struct okv_file *file,
			 struct okv_attributes *out_attributes)
{
	struct stat info;
	int result;

	(void)context;
	if (file == NULL || out_attributes == NULL || file->native < 0)
		return OKV_INVALID_ARGUMENT;
	do {
		result = fstat((int)file->native, &info);
	} while (result != 0 && errno == EINTR);
	if (result != 0)
		return OKV_IO_ERROR;
	out_attributes->mode = (uint32_t)(info.st_mode & 0777);
	out_attributes->uid = info.st_uid;
	out_attributes->gid = info.st_gid;
	return OKV_OK;
}

static enum okv_status
okv_posix_set_attributes(void *context, struct okv_file *file,
			 const struct okv_attributes *attributes)
{
	struct stat info;
	mode_t mode;
	int fd;

	(void)context;
	if (file == NULL || attributes == NULL || file->native < 0 ||
	    attributes->mode > 0777u) {
		return OKV_INVALID_ARGUMENT;
	}
	fd = (int)file->native;
	if (fstat(fd, &info) != 0)
		return OKV_IO_ERROR;
	mode = (mode_t)attributes->mode;
	if (fchown(fd, (uid_t)attributes->uid, (gid_t)attributes->gid) != 0 &&
	    (info.st_uid != attributes->uid ||
	     info.st_gid != attributes->gid)) {
		/*
		 * The owner or group cannot be restored, so the file is now in
		 * a class the original did not have. Keep only the bits that
		 * all three classes share, so no user gains access the original
		 * did not grant.
		 */
		mode_t shared = (mode >> 6) & (mode >> 3) & mode & 07u;
		mode = (mode_t)((shared << 6) | (shared << 3) | shared);
	}
	return fchmod(fd, mode) == 0 ? OKV_OK : OKV_IO_ERROR;
}

/*
 * Resolves path to an absolute path. A final component that does not exist yet
 * is appended to its resolved directory instead, so a store created through
 * this path and a later open of it agree on one path. A directory that cannot
 * be resolved is reported as missing.
 */
static enum okv_status okv_posix_resolve(void *context, const char *path,
					 char **out_path)
{
	char *resolved;
	char *parent_path;
	char *parent;
	char *joined;
	char *prefix = NULL;
	const char *leaf;
	size_t parent_len;
	size_t leaf_len;
	size_t used;
	int failure;

	(void)context;
	if (path == NULL || out_path == NULL)
		return OKV_INVALID_ARGUMENT;
	*out_path = NULL;

	resolved = realpath(path, NULL);
	if (resolved != NULL) {
		*out_path = resolved;
		return OKV_OK;
	}
	failure = errno;
	if (failure == ENOMEM)
		return OKV_OUT_OF_MEMORY;
	if (failure != ENOENT)
		return OKV_IO_ERROR;

	leaf = strrchr(path, '/');
	if (leaf == NULL) {
		parent_path = ".";
		leaf = path;
	} else if (leaf == path) {
		parent_path = "/";
		leaf = path + 1;
	} else {
		parent_len = (size_t)(leaf - path);
		prefix = malloc(parent_len + 1);
		if (prefix == NULL)
			return OKV_OUT_OF_MEMORY;
		memcpy(prefix, path, parent_len);
		prefix[parent_len] = '\0';
		parent_path = prefix;
		leaf = path + parent_len + 1;
	}

	parent = realpath(parent_path, NULL);
	failure = errno;
	free(prefix);
	if (parent == NULL) {
		if (failure == ENOMEM)
			return OKV_OUT_OF_MEMORY;
		if (failure == ENOENT)
			return OKV_NOT_FOUND;
		return OKV_IO_ERROR;
	}

	leaf_len = strlen(leaf);
	parent_len = strlen(parent);
	joined = malloc(parent_len + leaf_len + 2);
	if (joined == NULL) {
		free(parent);
		return OKV_OUT_OF_MEMORY;
	}
	memcpy(joined, parent, parent_len);
	used = parent_len;
	if (joined[used - 1] != '/')
		joined[used++] = '/';
	memcpy(joined + used, leaf, leaf_len + 1);
	free(parent);
	*out_path = joined;
	return OKV_OK;
}

static const struct okv_io_ops okv_platform_posix_ops = {
	NULL,
	okv_posix_open,
	okv_posix_close,
	okv_posix_read_at,
	okv_posix_write_all_at,
	okv_posix_sync,
	okv_posix_truncate,
	okv_posix_size,
	okv_posix_replace,
	okv_posix_remove,
	okv_posix_sync_parent,
	okv_posix_resolve,
	okv_posix_get_attributes,
	okv_posix_set_attributes,
};

const struct okv_io_ops *okv_platform_io_ops(void)
{
	return &okv_platform_posix_ops;
}
