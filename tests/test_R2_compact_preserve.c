/* test-flags: -DOPENKV_TESTING -DOPENHASH_TESTING */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

#include "okv_test_helper.h"

static int real_chown_count;
static uid_t seen_owner;
static gid_t seen_group;

int fchown(int fd, uid_t owner, gid_t group)
{
	(void)fd;
	real_chown_count++;
	seen_owner = owner;
	seen_group = group;
	return 0;
}

int main(void)
{
	struct okv_mock_io io;
	struct okv_options opts = {1, OKV_TAIL_STRICT, OKV_SYNC_MANUAL};
	struct openkv *store = NULL, *reopened = NULL;
	struct okv_mock_entry *entry = NULL;
	unsigned long uid = 0, gid = 0;
	int value = -1;
	const char *path = "r2-preserve";

	okv_mock_init(&io);
	OKV_CHECK(okv_open_with_ops(path, &opts, &store, okv_mock_ops(&io)) ==
		  OKV_OK);
	if (store != NULL) {
		OKV_CHECK(okv_put(store, "alpha", 31) == OKV_OK);
		OKV_CHECK(okv_put(store, "beta", -8) == OKV_OK);
		for (size_t i = 0; i < OKV_MOCK_MAX_FILES; ++i)
			if (io.files[i].used &&
			    strcmp(io.files[i].path, path) == 0)
				entry = &io.files[i];
		OKV_CHECK(entry != NULL);
		if (entry != NULL) {
			entry->mode = 0640;
			entry->uid = 1234;
			entry->gid = 5678;
			uid = entry->uid;
			gid = entry->gid;
		}
		OKV_CHECK(okv_compact(store) == OKV_OK);
		entry = NULL;
		for (size_t i = 0; i < OKV_MOCK_MAX_FILES; ++i)
			if (io.files[i].used &&
			    strcmp(io.files[i].path, path) == 0)
				entry = &io.files[i];
		OKV_CHECK(entry != NULL && (entry->mode & 0777) == 0640);
		OKV_CHECK(entry != NULL && entry->uid == uid &&
			  entry->gid == gid);
		okv_close(store);
		store = NULL;
		OKV_CHECK(okv_open_with_ops(path, &opts, &reopened,
					    okv_mock_ops(&io)) == OKV_OK);
		if (reopened != NULL) {
			OKV_CHECK(okv_get(reopened, "alpha", &value) ==
					  OKV_OK &&
				  value == 31);
			OKV_CHECK(okv_get(reopened, "beta", &value) == OKV_OK &&
				  value == -8);
			OKV_CHECK(okv_size(reopened) == 2);
			okv_close(reopened);
		}
	}
	okv_mock_destroy(&io);
	{
		char dir[256], path[512], tmp[520];
		struct okv_options real_opts = {1, OKV_TAIL_STRICT,
						OKV_SYNC_MANUAL};
		struct openkv *real_store = NULL, *real_reopened = NULL;
		struct stat before, after;
		int real_value = -1;
		if (okv_test_temp_dir(dir, sizeof(dir)) != 0) {
			OKV_CHECK(0);
		} else {
			snprintf(path, sizeof(path), "%s/store.kv", dir);
			snprintf(tmp, sizeof(tmp), "%s.tmp", path);
			OKV_CHECK(okv_open(path, &real_opts, &real_store) ==
				  OKV_OK);
			if (real_store != NULL) {
				OKV_CHECK(okv_put(real_store, "live", 77) ==
					  OKV_OK);
				OKV_CHECK(chmod(path, 0640) == 0);
				OKV_CHECK(stat(path, &before) == 0);
				real_chown_count = 0;
				OKV_CHECK(okv_compact(real_store) == OKV_OK);
				OKV_CHECK(real_chown_count > 0);
				OKV_CHECK(seen_owner == before.st_uid &&
					  seen_group == before.st_gid);
				OKV_CHECK(stat(path, &after) == 0);
				OKV_CHECK((after.st_mode & 0777) ==
					  (before.st_mode & 0777));
				OKV_CHECK(after.st_uid == before.st_uid &&
					  after.st_gid == before.st_gid);
				OKV_CHECK(okv_get(real_store, "live",
						  &real_value) == OKV_OK &&
					  real_value == 77);
				okv_close(real_store);
				OKV_CHECK(okv_open(path, &real_opts,
						   &real_reopened) == OKV_OK);
				if (real_reopened != NULL) {
					OKV_CHECK(okv_get(real_reopened, "live",
							  &real_value) ==
							  OKV_OK &&
						  real_value == 77);
					okv_close(real_reopened);
				}
			}
			(void)unlink(path);
			(void)unlink(tmp);
			(void)rmdir(dir);
		}
	}
	return okv_test_finish("test_R2_compact_preserve");
}
