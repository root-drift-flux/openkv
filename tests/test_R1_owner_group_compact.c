/* test-flags: -DOPENKV_TESTING -DOPENHASH_TESTING */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "okv_test_helper.h"

enum fault_kind { FAULT_NONE, FAULT_BOTH, FAULT_OWNER, FAULT_GROUP };
static enum fault_kind fault;
static int failed_chowns;
static int fault_errno = EPERM;
static struct okv_test_io_wrap real_wrap;

static enum okv_status
mismatching_get_attributes(void *ctx, struct okv_file *file,
			   struct okv_attributes *out_attributes)
{
	enum okv_status st;

	(void)ctx;
	st = real_wrap.base->get_attributes(real_wrap.base_context, file,
					    out_attributes);
	if (st != OKV_OK)
		return st;
	if (fault == FAULT_BOTH || fault == FAULT_OWNER)
		out_attributes->uid += 1;
	if (fault == FAULT_BOTH || fault == FAULT_GROUP)
		out_attributes->gid += 1;
	return OKV_OK;
}

int fchown(int fd, uid_t owner, gid_t group)
{
	struct stat info;

	if (fstat(fd, &info) != 0)
		return -1;
	if (info.st_uid == owner && info.st_gid == group)
		return 0;
	failed_chowns++;
	errno = fault_errno;
	return -1;
}

static void run_real_case(const char *dir, enum fault_kind kind)
{
	struct okv_options opts = {1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL};
	struct openkv *store = NULL, *reopened = NULL;
	struct stat before, after;
	char path[512], tmp[520];
	unsigned char bytes_before[512], bytes_after[512];
	ssize_t n_before, n_after;
	int fd, value = -1;

	snprintf(path, sizeof(path), "%s/real-%d.kv", dir, (int)kind);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	OKV_CHECK(okv_open(path, &opts, &store) == OKV_OK);
	if (store == NULL)
		return;
	OKV_CHECK(okv_put(store, "keep", 1) == OKV_OK);
	OKV_CHECK(okv_put(store, "gone", 9) == OKV_OK);
	OKV_CHECK(okv_remove(store, "gone") == OKV_OK);
	OKV_CHECK(okv_put(store, "keep", 42) == OKV_OK);
	OKV_CHECK(okv_sync(store) == OKV_OK);
	OKV_CHECK(chmod(path, 0640) == 0);
	okv_close(store);
	store = NULL;

	fault = kind;
	OKV_CHECK(okv_open_with_ops(path, &opts, &store, &real_wrap.ops) ==
		  OKV_OK);
	if (store == NULL)
		return;
	fault = FAULT_NONE;
	fd = open(path, O_RDONLY);
	OKV_CHECK(fd >= 0);
	n_before = fd >= 0 ? read(fd, bytes_before, sizeof(bytes_before)) : -1;
	if (fd >= 0)
		close(fd);
	OKV_CHECK(stat(path, &before) == 0);
	failed_chowns = 0;
	fault = kind;
	OKV_CHECK(okv_compact(store) != OKV_OK);
	fault = FAULT_NONE;
	OKV_CHECK(failed_chowns > 0);
	OKV_CHECK(stat(path, &after) == 0 && after.st_ino == before.st_ino);
	OKV_CHECK((after.st_mode & 07777) == (before.st_mode & 07777));
	OKV_CHECK(after.st_uid == before.st_uid &&
		  after.st_gid == before.st_gid);
	fd = open(path, O_RDONLY);
	n_after = fd >= 0 ? read(fd, bytes_after, sizeof(bytes_after)) : -1;
	if (fd >= 0)
		close(fd);
	OKV_CHECK(n_after == n_before && n_after >= 0 &&
		  memcmp(bytes_before, bytes_after, (size_t)n_before) == 0);
	OKV_CHECK(access(tmp, F_OK) != 0);
	OKV_CHECK(okv_size(store) == 1);
	OKV_CHECK(okv_get(store, "keep", &value) == OKV_OK && value == 42);
	value = -1;
	OKV_CHECK(okv_get(store, "gone", &value) == OKV_NOT_FOUND);
	OKV_CHECK(okv_put(store, "new", 23) == OKV_OK);
	OKV_CHECK(okv_sync(store) == OKV_OK);
	OKV_CHECK(okv_remove(store, "new") == OKV_OK);
	OKV_CHECK(okv_compact(store) == OKV_OK);
	okv_close(store);
	OKV_CHECK(okv_open(path, &opts, &reopened) == OKV_OK);
	if (reopened != NULL) {
		OKV_CHECK(okv_size(reopened) == 1);
		OKV_CHECK(okv_get(reopened, "keep", &value) == OKV_OK &&
			  value == 42);
		OKV_CHECK(okv_get(reopened, "gone", &value) == OKV_NOT_FOUND);
		okv_close(reopened);
	}
	(void)unlink(path);
	(void)unlink(tmp);
}

int main(void)
{
	struct okv_mock_io io;
	struct okv_test_io_wrap wrap;
	struct okv_options opts = {1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL};
	struct openkv *store = NULL, *reopened = NULL;
	struct okv_mock_entry *before = NULL, *after = NULL;
	char path[128], tmp[136];
	unsigned char bytes_before[256];
	size_t bytes_size = 0;
	unsigned int mode_before = 0, uid_before = 0, gid_before = 0;
	int value = -1;
	enum okv_status st;

	snprintf(path, sizeof(path), "r1-owner-group");
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	okv_mock_init(&io);
	okv_test_io_wrap_init(&wrap, okv_mock_ops(&io), &io);
	OKV_CHECK(okv_open_with_ops(path, &opts, &store, &wrap.ops) == OKV_OK);
	if (store == NULL) {
		okv_mock_destroy(&io);
		return okv_test_finish("test_R1_owner_group_compact");
	}
	OKV_CHECK(okv_put(store, "keep", 1) == OKV_OK);
	OKV_CHECK(okv_put(store, "gone", 9) == OKV_OK);
	OKV_CHECK(okv_remove(store, "gone") == OKV_OK);
	OKV_CHECK(okv_put(store, "keep", 42) == OKV_OK);
	for (size_t i = 0; i < OKV_MOCK_MAX_FILES; ++i)
		if (io.files[i].used && strcmp(io.files[i].path, path) == 0)
			before = &io.files[i];
	OKV_CHECK(before != NULL);
	if (before != NULL)
		before->mode = 0640;
	if (before != NULL && before->size <= sizeof(bytes_before)) {
		bytes_size = before->size;
		memcpy(bytes_before, before->data, bytes_size);
		mode_before = before->mode;
		uid_before = before->uid;
		gid_before = before->gid;
	}
	/* Model ownership restoration failing after a partial attribute update.
	 */
	wrap.attr_action = OKV_TEST_ATTR_DELEGATE_THEN_STATUS;
	wrap.attr_status = OKV_IO_ERROR;
	okv_mock_log_start(&io);
	st = okv_compact(store);
	OKV_CHECK(st != OKV_OK);
	for (size_t i = 0; i < OKV_MOCK_MAX_FILES; ++i)
		if (io.files[i].used && strcmp(io.files[i].path, path) == 0)
			after = &io.files[i];
	OKV_CHECK(after != NULL && after->size == bytes_size &&
		  memcmp(bytes_before, after->data, bytes_size) == 0);
	OKV_CHECK(after != NULL && after->mode == mode_before &&
		  after->uid == uid_before && after->gid == gid_before);
	OKV_CHECK(okv_mock_file_exists(&io, tmp) == 0);
	OKV_CHECK(okv_test_log_call_index(&io, OKV_MOCK_OP_SET_ATTRIBUTES, tmp,
					  1) >= 0);
	OKV_CHECK(okv_test_log_call_index(&io, OKV_MOCK_OP_REPLACE, NULL, 1) <
		  0);
	OKV_CHECK(!okv_mock_log_overflowed(&io));
	OKV_CHECK(okv_size(store) == 1);
	OKV_CHECK(okv_get(store, "keep", &value) == OKV_OK && value == 42);
	OKV_CHECK(okv_get(store, "gone", &value) == OKV_NOT_FOUND);
	wrap.attr_action = OKV_TEST_ATTR_DELEGATE;
	OKV_CHECK(okv_put(store, "new", 23) == OKV_OK);
	OKV_CHECK(okv_sync(store) == OKV_OK);
	okv_close(store);
	store = NULL;
	OKV_CHECK(okv_open_with_ops(path, &opts, &reopened, &wrap.ops) ==
		  OKV_OK);
	if (reopened != NULL) {
		OKV_CHECK(okv_get(reopened, "keep", &value) == OKV_OK &&
			  value == 42);
		OKV_CHECK(okv_get(reopened, "gone", &value) == OKV_NOT_FOUND);
		OKV_CHECK(okv_get(reopened, "new", &value) == OKV_OK &&
			  value == 23);
		okv_close(reopened);
	}
	okv_mock_destroy(&io);
	{
		char dir[256];
		const struct okv_io_ops *platform = okv_platform_io_ops();

		okv_test_io_wrap_init(&real_wrap, platform, platform->context);
		real_wrap.ops.get_attributes = mismatching_get_attributes;
		if (okv_test_temp_dir(dir, sizeof(dir)) == 0) {
			run_real_case(dir, FAULT_BOTH);
			fault_errno = EINVAL;
			run_real_case(dir, FAULT_BOTH);
			fault_errno = EPERM;
			run_real_case(dir, FAULT_OWNER);
			run_real_case(dir, FAULT_GROUP);
			(void)rmdir(dir);
		} else {
			OKV_CHECK(0);
		}
	}
	return okv_test_finish("test_R1_owner_group_compact");
}
