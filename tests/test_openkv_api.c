/*
 * Public API tests on real files. Only openkv.h is included. Files are created
 * in the directory given as the first argument (default ".") and removed before
 * and after each test. These tests run on Linux, macOS, and Windows in CI.
 * POSIX-only tests are guarded by !defined(_WIN32).
 */
/* NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
/* NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */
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

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include "openkv.h"

/* An out-of-range status is the point of this check. */
/* NOLINTBEGIN(clang-analyzer-optin.core.EnumCastOutOfRange) */
static enum okv_status invalid_status(void)
{
	return (enum okv_status)42;
}
/* NOLINTEND(clang-analyzer-optin.core.EnumCastOutOfRange) */

static const char *test_dir = ".";
static int checks_run;

static void check_fail(const char *expr, const char *file, int line)
{
	fprintf(stderr, "check failed: %s at %s:%d\n", expr, file, line);
	exit(1);
}

#define CHECK(condition)                                            \
	do {                                                        \
		checks_run++;                                       \
		if (!(condition)) {                                 \
			check_fail(#condition, __FILE__, __LINE__); \
		}                                                   \
	} while (0)

static void make_path(char *out, size_t capacity, const char *name)
{
	int written =
		snprintf(out, capacity, "%s/okv-api-%s.kv", test_dir, name);
	CHECK(written > 0 && (size_t)written < capacity);
}

static void remove_file(const char *path)
{
	(void)remove(path);
}

static void remove_test_files(const char *path)
{
	static const char suffix[] = ".tmp";
	char tmp[1024];
	size_t length = strlen(path);

	remove_file(path);
	CHECK(length < sizeof(tmp) - sizeof(suffix));
	memcpy(tmp, path, length + 1);
	memcpy(tmp + length, suffix, sizeof(suffix));
	remove_file(tmp);
}

static long file_size_of(const char *path)
{
	FILE *f = fopen(path, "rb");
	long size;
	if (f == NULL)
		return -1;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	size = ftell(f);
	fclose(f);
	return size;
}

static void write_bytes(const char *path, const unsigned char *data,
			size_t length)
{
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (length > 0)
		CHECK(fwrite(data, 1, length, f) == length);
	CHECK(fclose(f) == 0);
}

static int file_exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f == NULL)
		return 0;
	fclose(f);
	return 1;
}

static struct okv_options default_options(void)
{
	struct okv_options options;
	options.create_if_missing = 0;
	options.tail_policy = OKV_TAIL_STRICT;
	options.sync_policy = OKV_SYNC_MANUAL;
	return options;
}

static struct openkv *open_ok(const char *path,
			      const struct okv_options *options)
{
	struct openkv *s = NULL;
	CHECK(okv_open(path, options, &s) == OKV_OK);
	CHECK(s != NULL);
	return s;
}

struct totals {
	size_t count;
	long long sum;
};

static void visit_totals(const char *key, int value, void *context)
{
	struct totals *t = context;
	CHECK(key != NULL);
	if (t != NULL) {
		t->count++;
		t->sum += value;
	}
}

static void expect_value(const struct openkv *s, const char *key, int expected)
{
	int value = 0;
	CHECK(okv_get(s, key, &value) == OKV_OK);
	CHECK(value == expected);
}

static void expect_absent(const struct openkv *s, const char *key)
{
	int value = 777;
	CHECK(okv_get(s, key, &value) == OKV_NOT_FOUND);
	CHECK(value == 777);
}

static void test_arguments_and_statuses(void)
{
	char path[512];
	struct openkv *s = NULL;
	struct okv_options create = default_options();
	struct okv_options bad = default_options();

	make_path(path, sizeof(path), "args");
	remove_test_files(path);

	CHECK(okv_open(NULL, &create, &s) == OKV_INVALID_ARGUMENT);
	CHECK(okv_open("", &create, &s) == OKV_INVALID_ARGUMENT);
	CHECK(okv_open(path, &create, NULL) == OKV_INVALID_ARGUMENT);
	CHECK(s == NULL);
	bad.create_if_missing = 3;
	CHECK(okv_open(path, &bad, &s) == OKV_INVALID_ARGUMENT);
	CHECK(s == NULL);

	CHECK(okv_status_string(OKV_OK) != NULL);
	CHECK(strcmp(okv_status_string(OKV_NOT_FOUND), "not found") == 0);
	CHECK(strcmp(okv_status_string(OKV_IO_ERROR), "I/O error") == 0);
	CHECK(strcmp(okv_status_string(OKV_INVALID_ARGUMENT),
		     "invalid argument") == 0);
	CHECK(strcmp(okv_status_string(OKV_OUT_OF_MEMORY), "out of memory") ==
	      0);
	CHECK(strcmp(okv_status_string(OKV_CAPACITY_OVERFLOW),
		     "capacity overflow") == 0);
	CHECK(strcmp(okv_status_string(invalid_status()), "unknown status") ==
	      0);

	/* Missing file without creation: NOT_FOUND, and no file is created. */
	CHECK(okv_open(path, NULL, &s) == OKV_NOT_FOUND);
	CHECK(s == NULL && !file_exists(path));

	/* With creation: a 13-byte header file. */
	create.create_if_missing = 1;
	s = open_ok(path, &create);
	okv_close(s);
	CHECK(file_size_of(path) == 13);
	remove_test_files(path);
}

static void test_basic_round_trip(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options create = default_options();
	struct okv_options no_create = default_options();
	struct totals t = {0, 0};
	int value = 0;

	make_path(path, sizeof(path), "basic");
	remove_test_files(path);
	create.create_if_missing = 1;

	s = open_ok(path, &create);
	CHECK(okv_size(s) == 0);
	expect_absent(s, "one");
	CHECK(okv_put(s, "one", 1) == OKV_OK);
	CHECK(okv_put(s, "two", 2) == OKV_OK);
	CHECK(okv_put(s, "two", -20) == OKV_OK);
	CHECK(okv_put(s, "", 5) == OKV_OK);
	CHECK(okv_put(s, "caf\xc3\xa9", 66) == OKV_OK);
	CHECK(okv_remove(s, "one") == OKV_OK);
	CHECK(okv_remove(s, "one") == OKV_NOT_FOUND);
	CHECK(okv_size(s) == 3);
	expect_value(s, "two", -20);
	expect_value(s, "", 5);
	CHECK(okv_sync(s) == OKV_OK);
	CHECK(okv_foreach(s, visit_totals, &t) == OKV_OK);
	CHECK(t.count == 3 && t.sum == -20 + 5 + 66);
	CHECK(okv_foreach(s, visit_totals, NULL) == OKV_OK);
	CHECK(okv_foreach(s, NULL, &t) == OKV_INVALID_ARGUMENT);
	value = -7;
	CHECK(okv_get(s, NULL, &value) == OKV_INVALID_ARGUMENT);
	CHECK(okv_get(s, "two", NULL) == OKV_INVALID_ARGUMENT);
	CHECK(okv_get(NULL, "two", &value) == OKV_INVALID_ARGUMENT);
	CHECK(value == -7);
	okv_close(s);

	no_create.create_if_missing = 0;
	s = open_ok(path, &no_create);
	CHECK(okv_size(s) == 3);
	expect_value(s, "caf\xc3\xa9", 66);
	expect_absent(s, "one");
	okv_close(s);
	remove_test_files(path);
}

static void test_sync_each_write(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options options = default_options();

	make_path(path, sizeof(path), "each");
	remove_test_files(path);
	options.create_if_missing = 1;
	options.sync_policy = OKV_SYNC_EACH_WRITE;

	s = open_ok(path, &options);
	CHECK(okv_put(s, "k", 3) == OKV_OK);
	CHECK(okv_remove(s, "k") == OKV_OK);
	CHECK(okv_put(s, "j", 4) == OKV_OK);
	okv_close(s);

	options.create_if_missing = 0;
	s = open_ok(path, &options);
	expect_absent(s, "k");
	expect_value(s, "j", 4);
	okv_close(s);
	remove_test_files(path);
}

/* Real compaction on a real file. This is the Windows replace-while-open case.
 */
static void test_compaction_real_file(void)
{
	char path[512];
	char tmp[520];
	char key[32];
	struct openkv *s;
	struct okv_options options = default_options();
	long expected;
	struct totals t = {0, 0};

	make_path(path, sizeof(path), "compact");
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	remove_test_files(path);
	options.create_if_missing = 1;

	s = open_ok(path, &options);
	for (int i = 0; i < 300; i++) {
		snprintf(key, sizeof(key), "key-%03d", i);
		CHECK(okv_put(s, key, i * 3) == OKV_OK);
	}
	for (int i = 0; i < 300; i += 2) {
		snprintf(key, sizeof(key), "key-%03d", i);
		CHECK(okv_remove(s, key) == OKV_OK);
	}
	CHECK(okv_sync(s) == OKV_OK);
	long before = file_size_of(path);
	CHECK(before > 0);

	/* A stale temp file from a previous failed compaction is overwritten.
	 */
	write_bytes(tmp, (const unsigned char *)"stale", 5);
	CHECK(okv_compact(s) == OKV_OK);
	CHECK(!file_exists(tmp));

	/* 150 live PUT records of length 7 (9 + 7 + 4 = 20) plus the header. */
	expected = 13 + 150 * 20;
	CHECK(file_size_of(path) == expected);
	CHECK(file_size_of(path) < before);
	CHECK(okv_size(s) == 150);
	expect_value(s, "key-001", 3);
	expect_absent(s, "key-000");

	/* The store is still writable after compaction. */
	CHECK(okv_put(s, "after", 9) == OKV_OK);
	CHECK(okv_foreach(s, visit_totals, &t) == OKV_OK);
	CHECK(t.count == 151);
	okv_close(s);

	options.create_if_missing = 0;
	s = open_ok(path, &options);
	CHECK(okv_size(s) == 151);
	expect_value(s, "after", 9);
	expect_value(s, "key-299", 897);
	okv_close(s);

	/* Compacting an empty store leaves only the header. */
	options.create_if_missing = 0;
	s = open_ok(path, &options);
	for (int i = 0; i < 300; i++) {
		snprintf(key, sizeof(key), "key-%03d", i);
		(void)okv_remove(s, key);
	}
	(void)okv_remove(s, "after");
	CHECK(okv_size(s) == 0);
	CHECK(okv_compact(s) == OKV_OK);
	okv_close(s);
	CHECK(file_size_of(path) == 13);
	remove_test_files(path);
}

static void test_recovery_on_real_file(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options strict = default_options();
	struct okv_options repair = default_options();
	static const unsigned char valid_prefix[] = {
		'O',
		'P',
		'E',
		'N',
		'K',
		'V',
		'0',
		'1',
		1,
		0,
		0,
		0,
		0,
		/* PUT "a" = 7; CRC-32 (zlib) of the 10 preceding record bytes.
		 */
		0x01,
		0x01,
		0x00,
		0x00,
		0x00,
		0x07,
		0x00,
		0x00,
		0x00,
		'a',
		0xd5,
		0x9a,
		0xa6,
		0x93,
	};
	unsigned char file[sizeof(valid_prefix) + 5];

	make_path(path, sizeof(path), "recover");
	remove_test_files(path);
	memcpy(file, valid_prefix, sizeof(valid_prefix));
	memset(file + sizeof(valid_prefix), 0xEE, 5);
	write_bytes(path, file, sizeof(file));

	strict.create_if_missing = 0;
	CHECK(okv_open(path, &strict, &s) == OKV_CORRUPT);
	CHECK(s == NULL);

	repair.tail_policy = OKV_TAIL_REPAIR;
	s = open_ok(path, &repair);
	expect_value(s, "a", 7);
	CHECK(okv_size(s) == 1);
	okv_close(s);
	CHECK(file_size_of(path) == (long)sizeof(valid_prefix));

	/* Header damage is corrupt under repair too. */
	file[0] = 'X';
	write_bytes(path, file, sizeof(valid_prefix));
	CHECK(okv_open(path, &repair, &s) == OKV_CORRUPT);
	CHECK(s == NULL);

	/* A file shorter than the header is corrupt. */
	write_bytes(path, file, 7);
	CHECK(okv_open(path, &strict, &s) == OKV_CORRUPT);
	CHECK(okv_open(path, &repair, &s) == OKV_CORRUPT);
	remove_test_files(path);
}

static void test_io_failure_paths(void)
{
	char path[512];
	struct openkv *s = NULL;
	struct okv_options create = default_options();

	/* A missing parent directory is an I/O error, not NOT_FOUND. */
	snprintf(path, sizeof(path), "%s/okv-api-no-such-dir/x.kv", test_dir);
	create.create_if_missing = 1;
	CHECK(okv_open(path, &create, &s) == OKV_IO_ERROR);
	CHECK(s == NULL);
}

/* Reads a whole file into a newly allocated buffer. The caller frees it. */
static unsigned char *read_all(const char *path, size_t *out_size)
{
	long size = file_size_of(path);
	unsigned char *buffer;
	FILE *f;

	*out_size = 0;
	if (size < 0)
		return NULL;
	buffer = malloc((size_t)size + 1u);
	if (buffer == NULL)
		return NULL;
	f = fopen(path, "rb");
	if (f == NULL) {
		free(buffer);
		return NULL;
	}
	*out_size = fread(buffer, 1, (size_t)size, f);
	fclose(f);
	return buffer;
}

/*
 * Opening an existing store with create_if_missing set reopens it. The file is
 * not treated as new: its records stay and its bytes do not change. This holds
 * because the create is exclusive, so an existing file is never re-initialized.
 */
static void test_create_over_existing_store(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options options = default_options();
	unsigned char *before;
	unsigned char *after;
	size_t before_size = 0;
	size_t after_size = 0;

	make_path(path, sizeof(path), "exclusive");
	remove_test_files(path);
	options.create_if_missing = 1;
	s = open_ok(path, &options);
	CHECK(okv_put(s, "a", 1) == OKV_OK);
	CHECK(okv_put(s, "b", 2) == OKV_OK);
	okv_close(s);

	before = read_all(path, &before_size);
	CHECK(before != NULL && before_size > 13);
	s = open_ok(path, &options);
	CHECK(okv_size(s) == 2);
	expect_value(s, "a", 1);
	expect_value(s, "b", 2);
	okv_close(s);

	after = read_all(path, &after_size);
	CHECK(after != NULL);
	CHECK(after_size == before_size);
	CHECK(after != NULL && before != NULL &&
	      memcmp(after, before, before_size) == 0);
	free(before);
	free(after);
	remove_test_files(path);
}

static void test_utf8_path(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options create = default_options();

	/* A UTF-8 file name: native UTF-8 on POSIX, converted to UTF-16 on
	 * Windows.
	 */
	make_path(path, sizeof(path), "caf\xc3\xa9-utf8");
	remove_test_files(path);
	create.create_if_missing = 1;
	s = open_ok(path, &create);
	CHECK(okv_put(s, "u", 1) == OKV_OK);
	CHECK(okv_compact(s) == OKV_OK);
	okv_close(s);
	create.create_if_missing = 0;
	s = open_ok(path, &create);
	expect_value(s, "u", 1);
	okv_close(s);
	remove_test_files(path);
}

static void test_key_limits(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options create = default_options();
	char *key = malloc((size_t)OKV_MAX_KEY_LENGTH + 2u);
	int value = 0;

	CHECK(key != NULL);
	make_path(path, sizeof(path), "limits");
	remove_test_files(path);
	create.create_if_missing = 1;
	s = open_ok(path, &create);

	memset(key, 'm', (size_t)OKV_MAX_KEY_LENGTH + 1u);
	key[(size_t)OKV_MAX_KEY_LENGTH + 1u] = '\0';
	CHECK(okv_put(s, key, 1) == OKV_CAPACITY_OVERFLOW);
	value = 123;
	CHECK(okv_get(s, key, &value) == OKV_CAPACITY_OVERFLOW);
	CHECK(value == 123);
	CHECK(okv_remove(s, key) == OKV_CAPACITY_OVERFLOW);
	key[(size_t)OKV_MAX_KEY_LENGTH] = '\0';
	CHECK(okv_put(s, key, -1) == OKV_OK);
	CHECK(okv_sync(s) == OKV_OK);
	okv_close(s);

	create.create_if_missing = 0;
	s = open_ok(path, &create);
	CHECK(okv_get(s, key, &value) == OKV_OK && value == -1);
	okv_close(s);
	free(key);
	remove_test_files(path);
}

static uint32_t xorshift(uint32_t *state)
{
	uint32_t x = *state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return x;
}

/* Short model run on real files: reopen and compaction are mixed in. */
static void test_model_on_real_file(uint32_t seed)
{
	static const char *const names[8] = {"k0", "k1", "k2", "k3",
					     "k4", "k5", "k6", ""};
	char path[512];
	struct openkv *s;
	struct okv_options options = default_options();
	int present[8] = {0};
	int expected[8] = {0};
	uint32_t state = seed;

	make_path(path, sizeof(path), "model");
	remove_test_files(path);
	options.create_if_missing = 1;
	s = open_ok(path, &options);
	options.create_if_missing = 0;

	for (int step = 0; step < 1500; step++) {
		int k = (int)(xorshift(&state) % 8u);
		uint32_t op = xorshift(&state) % 100u;
		if (op < 45) {
			int v = (int)(xorshift(&state) % 1000u) - 500;
			CHECK(okv_put(s, names[k], v) == OKV_OK);
			present[k] = 1;
			expected[k] = v;
		} else if (op < 75) {
			enum okv_status st = okv_remove(s, names[k]);
			CHECK(st == (present[k] ? OKV_OK : OKV_NOT_FOUND));
			present[k] = 0;
		} else if (op < 85) {
			okv_close(s);
			s = open_ok(path, &options);
		} else if (op < 92) {
			CHECK(okv_compact(s) == OKV_OK);
		} else {
			CHECK(okv_sync(s) == OKV_OK);
		}
		if (step % 100 == 0) {
			size_t count = 0;
			for (int i = 0; i < 8; i++) {
				if (present[i]) {
					expect_value(s, names[i], expected[i]);
					count++;
				} else {
					expect_absent(s, names[i]);
				}
			}
			CHECK(okv_size(s) == count);
		}
	}
	okv_close(s);
	remove_test_files(path);
}

#if !defined(_WIN32)
/* True when the file holds exactly the given bytes. */
static int file_holds(const char *path, const char *data, size_t length)
{
	unsigned char buffer[64];
	FILE *f = fopen(path, "rb");
	size_t got;
	int same;

	if (f == NULL || length > sizeof(buffer)) {
		if (f != NULL)
			fclose(f);
		return 0;
	}
	got = fread(buffer, 1, sizeof(buffer), f);
	fclose(f);
	same = got == length && memcmp(buffer, data, length) == 0;
	return same;
}

/*
 * A relative store path is resolved when the store is opened. A chdir after
 * open must not redirect compaction to a same-named file in the new directory.
 */
static void test_relative_path_after_chdir(void)
{
	static const char store_name[] = "okv-api-rel.kv";
	static const char other_dir[] = "okv-api-rel-dir";
	static const char other_file[] = "okv-api-rel-dir/okv-api-rel.kv";
	static const char unrelated[] = "unrelated";
	char saved[4096];
	char key[32];
	struct openkv *s;
	struct okv_options create = default_options();
	long before;

	CHECK(getcwd(saved, sizeof(saved)) != NULL);
	CHECK(chdir(test_dir) == 0);
	remove_test_files(store_name);
	(void)remove(other_file);
	(void)rmdir(other_dir);
	CHECK(mkdir(other_dir, 0700) == 0);
	write_bytes(other_file, (const unsigned char *)unrelated,
		    sizeof(unrelated) - 1);

	create.create_if_missing = 1;
	s = open_ok(store_name, &create);
	for (int i = 0; i < 40; i++) {
		snprintf(key, sizeof(key), "rel-%03d", i);
		CHECK(okv_put(s, key, i) == OKV_OK);
	}
	for (int i = 0; i < 20; i++) {
		snprintf(key, sizeof(key), "rel-%03d", i);
		CHECK(okv_remove(s, key) == OKV_OK);
	}
	CHECK(okv_sync(s) == OKV_OK);
	before = file_size_of(store_name);

	CHECK(chdir(other_dir) == 0);
	CHECK(okv_compact(s) == OKV_OK);
	CHECK(chdir("..") == 0);

	CHECK(file_holds(other_file, unrelated, sizeof(unrelated) - 1));
	CHECK(file_size_of(store_name) < before);
	CHECK(okv_size(s) == 20);
	expect_value(s, "rel-039", 39);
	CHECK(okv_put(s, "after-chdir", 5) == OKV_OK);
	okv_close(s);

	create.create_if_missing = 0;
	s = open_ok(store_name, &create);
	CHECK(okv_size(s) == 21);
	expect_value(s, "after-chdir", 5);
	okv_close(s);

	remove_test_files(store_name);
	(void)remove(other_file);
	CHECK(rmdir(other_dir) == 0);
	CHECK(chdir(saved) == 0);
}

/*
 * Finds the open descriptors that refer to the file at path, by device and
 * inode. Sets *out_count to how many there are and *out_cloexec to 1 when every
 * match has FD_CLOEXEC set. Returns 0 when path cannot be examined.
 */
static int find_store_descriptors(const char *path, int *out_count,
				  int *out_cloexec)
{
	struct stat target;
	long limit = sysconf(_SC_OPEN_MAX);

	*out_count = 0;
	*out_cloexec = 1;
	if (stat(path, &target) != 0)
		return 0;
	if (limit < 0 || limit > 65536)
		limit = 65536;
	for (int fd = 0; fd < (int)limit; fd++) {
		struct stat info;
		int flags;
		if (fstat(fd, &info) != 0)
			continue;
		if (info.st_dev != target.st_dev ||
		    info.st_ino != target.st_ino) {
			continue;
		}
		flags = fcntl(fd, F_GETFD);
		(*out_count)++;
		if (flags < 0 || (flags & FD_CLOEXEC) == 0) {
			*out_cloexec = 0;
		}
	}
	return 1;
}

/* The store descriptor is close-on-exec after open and after compaction. */
static void test_store_descriptor_cloexec(void)
{
	char path[512];
	struct openkv *s;
	struct okv_options options = default_options();
	int count = 0;
	int cloexec = 0;

	make_path(path, sizeof(path), "cloexec");
	remove_test_files(path);
	options.create_if_missing = 1;
	s = open_ok(path, &options);
	CHECK(find_store_descriptors(path, &count, &cloexec));
	CHECK(count == 1);
	CHECK(cloexec == 1);

	CHECK(okv_put(s, "fd", 1) == OKV_OK);
	CHECK(okv_remove(s, "fd") == OKV_OK);
	CHECK(okv_compact(s) == OKV_OK);
	CHECK(find_store_descriptors(path, &count, &cloexec));
	CHECK(count == 1);
	CHECK(cloexec == 1);
	okv_close(s);
	remove_test_files(path);
}

/*
 * The compacted file keeps the store's permission bits, even under a umask that
 * would otherwise give new files 0644.
 */
static void test_permissions_kept_by_compaction(void)
{
	static const mode_t modes[2] = {0600, 0640};
	char path[512];
	struct openkv *s;
	struct okv_options options = default_options();
	struct stat info;
	mode_t old_umask;

	old_umask = umask(022);
	make_path(path, sizeof(path), "perm");
	/* A newly created store is private to its owner. */
	remove_test_files(path);
	options.create_if_missing = 1;
	s = open_ok(path, &options);
	CHECK(stat(path, &info) == 0);
	CHECK((info.st_mode & 0777) == 0600);
	okv_close(s);
	for (size_t i = 0; i < 2; i++) {
		remove_test_files(path);
		options.create_if_missing = 1;
		s = open_ok(path, &options);
		for (int k = 0; k < 5; k++) {
			char key[16];
			snprintf(key, sizeof(key), "p-%d", k);
			CHECK(okv_put(s, key, k) == OKV_OK);
		}
		CHECK(okv_remove(s, "p-0") == OKV_OK);
		okv_close(s);

		CHECK(chmod(path, modes[i]) == 0);
		options.create_if_missing = 0;
		s = open_ok(path, &options);
		CHECK(okv_compact(s) == OKV_OK);
		CHECK(stat(path, &info) == 0);
		CHECK((info.st_mode & 0777) == modes[i]);
		CHECK(info.st_uid == geteuid());
		expect_value(s, "p-4", 4);
		expect_absent(s, "p-0");
		okv_close(s);
	}
	(void)umask(old_umask);
	remove_test_files(path);
}

/*
 * A leftover <path>.tmp is replaced. A leftover symbolic link at that name is
 * removed as a link, and the file it points to is not touched.
 */
static void test_compaction_reserved_temp_name(void)
{
	char path[512];
	char tmp[520];
	char victim[512];
	char key[32];
	struct openkv *s;
	struct okv_options options = default_options();
	static const char victim_name[] = "okv-api-victim.kv";

	make_path(path, sizeof(path), "reserved");
	make_path(victim, sizeof(victim), "victim");
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	remove_test_files(path);
	remove_test_files(victim);
	options.create_if_missing = 1;
	s = open_ok(path, &options);
	for (int i = 0; i < 10; i++) {
		snprintf(key, sizeof(key), "r-%02d", i);
		CHECK(okv_put(s, key, i) == OKV_OK);
	}
	for (int i = 0; i < 4; i++) {
		snprintf(key, sizeof(key), "r-%02d", i);
		CHECK(okv_remove(s, key) == OKV_OK);
	}

	/* A leftover regular file is replaced by the new temporary file. */
	write_bytes(tmp, (const unsigned char *)"stale", 5);
	CHECK(okv_compact(s) == OKV_OK);
	CHECK(!file_exists(tmp));
	CHECK(okv_size(s) == 6);
	expect_value(s, "r-09", 9);

	/* A leftover symbolic link is removed; its target keeps its bytes. */
	write_bytes(victim, (const unsigned char *)"victim-bytes", 12);
	CHECK(okv_put(s, "r-10", 10) == OKV_OK);
	CHECK(symlink(victim_name, tmp) == 0);
	CHECK(okv_compact(s) == OKV_OK);
	CHECK(file_holds(victim, "victim-bytes", 12));
	CHECK(!file_exists(tmp));
	CHECK(okv_size(s) == 7);
	okv_close(s);

	options.create_if_missing = 0;
	s = open_ok(path, &options);
	CHECK(okv_size(s) == 7);
	expect_value(s, "r-10", 10);
	expect_absent(s, "r-00");
	okv_close(s);
	(void)remove(victim);
	remove_test_files(path);
}

/*
 * A FIFO, a directory, or a character device at the store path is refused in
 * both open modes, and the object is neither modified nor removed.
 */
static void test_special_files_refused(void)
{
	char path[512];
	struct stat info;
	struct okv_options create = default_options();
	struct openkv *s = NULL;

	create.create_if_missing = 1;

	make_path(path, sizeof(path), "special-fifo");
	remove_test_files(path);
	CHECK(mkfifo(path, 0600) == 0);
	CHECK(okv_open(path, NULL, &s) == OKV_IO_ERROR);
	CHECK(s == NULL);
	CHECK(okv_open(path, &create, &s) == OKV_IO_ERROR);
	CHECK(s == NULL);
	CHECK(lstat(path, &info) == 0 && S_ISFIFO(info.st_mode));
	(void)remove(path);

	make_path(path, sizeof(path), "special-dir");
	(void)rmdir(path);
	CHECK(mkdir(path, 0700) == 0);
	CHECK(okv_open(path, NULL, &s) == OKV_IO_ERROR);
	CHECK(s == NULL);
	CHECK(okv_open(path, &create, &s) == OKV_IO_ERROR);
	CHECK(s == NULL);
	CHECK(lstat(path, &info) == 0 && S_ISDIR(info.st_mode));
	CHECK(rmdir(path) == 0);

	CHECK(okv_open("/dev/null", &create, &s) == OKV_IO_ERROR);
	CHECK(s == NULL);
}

/*
 * Compacting through a symbolic link keeps the link and compacts the target.
 */
static void test_compaction_through_symlink(void)
{
	static const char target_name[] = "okv-api-symtarget.kv";
	char target[512];
	char link_path[512];
	char key[32];
	struct stat info;
	char link_value[64];
	ssize_t link_length;
	struct openkv *s;
	struct okv_options options = default_options();
	long before;

	make_path(target, sizeof(target), "symtarget");
	make_path(link_path, sizeof(link_path), "symlink");
	remove_test_files(target);
	remove_test_files(link_path);
	(void)remove(link_path);

	options.create_if_missing = 1;
	s = open_ok(target, &options);
	for (int i = 0; i < 40; i++) {
		snprintf(key, sizeof(key), "key-%03d", i);
		CHECK(okv_put(s, key, i) == OKV_OK);
	}
	for (int i = 0; i < 20; i++) {
		snprintf(key, sizeof(key), "key-%03d", i);
		CHECK(okv_remove(s, key) == OKV_OK);
	}
	okv_close(s);
	before = file_size_of(target);

	CHECK(symlink(target_name, link_path) == 0);
	options.create_if_missing = 0;
	s = open_ok(link_path, &options);
	CHECK(okv_size(s) == 20);
	CHECK(okv_compact(s) == OKV_OK);

	CHECK(lstat(link_path, &info) == 0 && S_ISLNK(info.st_mode));
	link_length = readlink(link_path, link_value, sizeof(link_value) - 1);
	CHECK(link_length == (ssize_t)(sizeof(target_name) - 1));
	CHECK(memcmp(link_value, target_name, sizeof(target_name) - 1) == 0);
	/* 20 live PUT records of 20 bytes each plus the 13-byte header. */
	CHECK(file_size_of(target) == 13 + 20 * 20);
	CHECK(file_size_of(target) < before);
	CHECK(okv_put(s, "after-link", 3) == OKV_OK);
	okv_close(s);

	s = open_ok(target, &options);
	CHECK(okv_size(s) == 21);
	expect_value(s, "key-039", 39);
	expect_value(s, "after-link", 3);
	okv_close(s);

	(void)remove(link_path);
	remove_test_files(target);
}

/*
 * A store whose final component is missing is created in the directory the
 * path resolves to, so a path running through a symbolic link to a directory
 * still lands in that directory. With creation disabled the same path is not
 * found and nothing is created.
 */
static void test_create_in_resolved_directory(void)
{
	char dir[512];
	char other[512];
	char link[512];
	char store_path[600];
	char dir_store[600];
	char other_store[600];
	char key[32];
	const char *dir_name;
	const char *other_name;
	struct openkv *s;
	struct okv_options create = default_options();
	struct okv_options strict = default_options();
	struct stat info;

	make_path(dir, sizeof(dir), "sym-dir");
	make_path(other, sizeof(other), "sym-other");
	make_path(link, sizeof(link), "sym-link");
	/* A link target is read against the link's own directory. */
	dir_name = strrchr(dir, '/');
	dir_name = dir_name == NULL ? dir : dir_name + 1;
	other_name = strrchr(other, '/');
	other_name = other_name == NULL ? other : other_name + 1;
	snprintf(store_path, sizeof(store_path), "%s/store.kv", link);
	snprintf(dir_store, sizeof(dir_store), "%s/store.kv", dir);
	snprintf(other_store, sizeof(other_store), "%s/store.kv", other);
	remove_test_files(store_path);
	remove_test_files(dir_store);
	remove_test_files(other_store);
	(void)remove(link);
	(void)rmdir(other);
	(void)rmdir(dir);

	CHECK(mkdir(dir, 0700) == 0);
	CHECK(mkdir(other, 0700) == 0);
	CHECK(symlink(dir_name, link) == 0);

	/* The leaf is missing and a component of the path is that link. */
	create.create_if_missing = 1;
	s = open_ok(store_path, &create);
	for (int i = 0; i < 4; i++) {
		snprintf(key, sizeof(key), "key-%d", i);
		CHECK(okv_put(s, key, i) == OKV_OK);
	}
	CHECK(stat(dir_store, &info) == 0);
	CHECK(lstat(link, &info) == 0 && S_ISLNK(info.st_mode));

	/*
	 * Retarget the link: later operations must keep using the directory the
	 * path resolved to rather than whatever the link points at now.
	 */
	CHECK(unlink(link) == 0);
	CHECK(symlink(other_name, link) == 0);
	CHECK(okv_compact(s) == OKV_OK);
	okv_close(s);
	CHECK(stat(dir_store, &info) == 0);
	CHECK(!file_exists(other_store));

	/* Creation disabled: not found, and nothing is written anywhere. */
	remove_test_files(dir_store);
	s = NULL;
	CHECK(okv_open(store_path, &strict, &s) == OKV_NOT_FOUND);
	CHECK(s == NULL);
	CHECK(!file_exists(dir_store));
	CHECK(!file_exists(other_store));

	(void)remove(link);
	remove_test_files(dir_store);
	remove_test_files(other_store);
	(void)rmdir(other);
	(void)rmdir(dir);
}
#endif

int main(int argc, char **argv)
{
	if (argc > 2) {
		fprintf(stderr, "usage: %s [directory]\n", argv[0]);
		return 1;
	}
	if (argc == 2)
		test_dir = argv[1];

	test_arguments_and_statuses();
	test_basic_round_trip();
	test_sync_each_write();
	test_compaction_real_file();
	test_recovery_on_real_file();
	test_io_failure_paths();
	test_utf8_path();
	test_create_over_existing_store();

	test_key_limits();
	test_model_on_real_file(UINT32_C(0x9e3779b9));
	test_model_on_real_file(UINT32_C(0x85ebca6b));
#if !defined(_WIN32)
	test_relative_path_after_chdir();
	test_create_in_resolved_directory();
	test_compaction_through_symlink();
	test_compaction_reserved_temp_name();
	test_store_descriptor_cloexec();
	test_permissions_kept_by_compaction();
	test_special_files_refused();
#endif

	printf("API tests passed (%d checks)\n", checks_run);
	return 0;
}
