/* test-flags: -DOPENKV_TESTING -DOPENHASH_TESTING */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "okv_test_helper.h"

static int fchown_armed;
static int fchown_failed_calls;

int fchown(int fd, uid_t owner, gid_t group)
{
	(void)fd;
	(void)owner;
	(void)group;
	if (!fchown_armed)
		return 0; /* the IDs already match here */
	fchown_failed_calls++;
	errno = EPERM;
	return -1;
}

int main(void)
{
	struct okv_options options = {1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL};
	struct openkv *store = NULL;
	struct stat before, after;
	char dir[256], path[512], tmppath[520];
	int value = 0;
	enum okv_status status;

	if (okv_test_temp_dir(dir, sizeof(dir)) != 0)
		return 2;
	snprintf(path, sizeof(path), "%s/r4.kv", dir);
	snprintf(tmppath, sizeof(tmppath), "%s.tmp", path);

	OKV_CHECK(okv_open(path, &options, &store) == OKV_OK);
	if (store == NULL) {
		(void)rmdir(dir);
		return okv_test_finish("R4 matching IDs");
	}
	OKV_CHECK(okv_put(store, "keep", 1) == OKV_OK);
	OKV_CHECK(okv_put(store, "discard", 9) == OKV_OK);
	OKV_CHECK(okv_remove(store, "discard") == OKV_OK);
	OKV_CHECK(okv_put(store, "keep", 41) == OKV_OK);
	OKV_CHECK(okv_sync(store) == OKV_OK);
	OKV_CHECK(chmod(path, 0640) == 0);
	OKV_CHECK(stat(path, &before) == 0);
	OKV_CHECK((before.st_mode & 0777) == 0640);

	/* Temp file is created by this same process, so its uid and gid already
	 * match the store's; only fchown is refused with EPERM. */
	fchown_failed_calls = 0;
	fchown_armed = 1;
	status = okv_compact(store);
	fchown_armed = 0;

	OKV_CHECK(status == OKV_OK);
	OKV_CHECK(stat(path, &after) == 0);
	if (stat(path, &after) == 0) {
		OKV_CHECK((after.st_mode & 0777) == 0640);
		OKV_CHECK(after.st_uid == before.st_uid);
		OKV_CHECK(after.st_gid == before.st_gid);
	}
	OKV_CHECK(access(tmppath, F_OK) != 0);
	OKV_CHECK(okv_size(store) == 1);
	OKV_CHECK(okv_get(store, "keep", &value) == OKV_OK && value == 41);
	OKV_CHECK(okv_get(store, "discard", &value) == OKV_NOT_FOUND);

	okv_close(store);
	store = NULL;
	OKV_CHECK(okv_open(path, &options, &store) == OKV_OK);
	if (store != NULL) {
		value = 0;
		OKV_CHECK(okv_size(store) == 1);
		OKV_CHECK(okv_get(store, "keep", &value) == OKV_OK &&
			  value == 41);
		OKV_CHECK(okv_get(store, "discard", &value) == OKV_NOT_FOUND);
		okv_close(store);
	}

	(void)unlink(path);
	(void)unlink(tmppath);
	(void)rmdir(dir);
	return okv_test_finish("R4 matching IDs");
}
