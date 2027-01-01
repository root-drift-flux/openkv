#define _POSIX_C_SOURCE 200809L
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE /* mkdtemp on macOS */
#endif

#include "okv_test_helper.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

void okv_test_check(int cond, const char *expr, const char *file, int line)
{
	if (!cond) {
		failures++;
		fprintf(stderr, "%s:%d: check failed: %s\n", file, line, expr);
	}
}

int okv_test_failures(void)
{
	return failures;
}

int okv_test_finish(const char *suite_name)
{
	if (failures != 0) {
		fprintf(stderr, "%s: FAIL (%d failed checks)\n", suite_name,
			failures);
		return 1;
	}
	printf("%s: PASS\n", suite_name);
	return 0;
}

int okv_test_temp_dir(char *buf, size_t size)
{
	const char *tmp = getenv("TMPDIR");
	int n;

	if (tmp == NULL || tmp[0] == '\0')
		tmp = "/tmp";
	n = snprintf(buf, size, "%s/okv-test-XXXXXX", tmp);
	if (n < 0 || (size_t)n >= size)
		return -1;
	return mkdtemp(buf) != NULL ? 0 : -1;
}

long okv_test_log_call_index(const struct okv_mock_io *io, enum okv_mock_op op,
			     const char *path, size_t occurrence)
{
	size_t seen = 0;
	size_t n = okv_mock_log_count(io);

	for (size_t i = 0; i < n; i++) {
		const struct okv_mock_log_entry *e = okv_mock_log_at(io, i);
		if (e == NULL || e->op != op)
			continue;
		if (path != NULL && strcmp(e->path, path) != 0)
			continue;
		seen++;
		if (seen == occurrence)
			return (long)i;
	}
	return -1;
}

static enum okv_status wrap_open(void *ctx, const char *path,
				 enum okv_open_mode mode,
				 struct okv_file *out_file, int *out_created)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->open(w->base_context, path, mode, out_file,
			     out_created);
}

static enum okv_status wrap_close(void *ctx, struct okv_file *file)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->close(w->base_context, file);
}

static enum okv_status wrap_read_at(void *ctx, struct okv_file *file,
				    uint64_t offset, unsigned char *buffer,
				    size_t length, size_t *out_read)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->read_at(w->base_context, file, offset, buffer, length,
				out_read);
}

static enum okv_status wrap_write_all_at(void *ctx, struct okv_file *file,
					 uint64_t offset,
					 const unsigned char *buffer,
					 size_t length)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->write_all_at(w->base_context, file, offset, buffer,
				     length);
}

static enum okv_status wrap_sync(void *ctx, struct okv_file *file)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->sync(w->base_context, file);
}

static enum okv_status wrap_truncate(void *ctx, struct okv_file *file,
				     uint64_t length)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->truncate(w->base_context, file, length);
}

static enum okv_status wrap_size(void *ctx, struct okv_file *file,
				 uint64_t *out_size)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->size(w->base_context, file, out_size);
}

static enum okv_status wrap_replace(void *ctx, const char *from, const char *to)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->replace(w->base_context, from, to);
}

static enum okv_status wrap_remove(void *ctx, const char *path)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->remove(w->base_context, path);
}

static enum okv_status wrap_sync_parent(void *ctx, const char *path)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->sync_parent(w->base_context, path);
}

static enum okv_status wrap_resolve(void *ctx, const char *path,
				    char **out_path)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->resolve(w->base_context, path, out_path);
}

static enum okv_status
wrap_get_attributes(void *ctx, struct okv_file *file,
		    struct okv_attributes *out_attributes)
{
	struct okv_test_io_wrap *w = ctx;
	return w->base->get_attributes(w->base_context, file, out_attributes);
}

static enum okv_status
wrap_set_attributes(void *ctx, struct okv_file *file,
		    const struct okv_attributes *attributes)
{
	struct okv_test_io_wrap *w = ctx;

	if (w->attr_action == OKV_TEST_ATTR_RETURN_STATUS)
		return w->attr_status;
	if (w->attr_action == OKV_TEST_ATTR_DELEGATE_THEN_STATUS) {
		(void)w->base->set_attributes(w->base_context, file,
					      attributes);
		return w->attr_status;
	}
	return w->base->set_attributes(w->base_context, file, attributes);
}

void okv_test_io_wrap_init(struct okv_test_io_wrap *wrap,
			   const struct okv_io_ops *base, void *base_context)
{
	memset(wrap, 0, sizeof(*wrap));
	wrap->base = base;
	wrap->base_context = base_context;
	wrap->attr_action = OKV_TEST_ATTR_DELEGATE;
	wrap->attr_status = OKV_IO_ERROR;
	wrap->ops.context = wrap;
	wrap->ops.open = wrap_open;
	wrap->ops.close = wrap_close;
	wrap->ops.read_at = wrap_read_at;
	wrap->ops.write_all_at = wrap_write_all_at;
	wrap->ops.sync = wrap_sync;
	wrap->ops.truncate = wrap_truncate;
	wrap->ops.size = wrap_size;
	wrap->ops.replace = wrap_replace;
	wrap->ops.remove = wrap_remove;
	wrap->ops.sync_parent = wrap_sync_parent;
	wrap->ops.resolve = wrap_resolve;
	wrap->ops.get_attributes = wrap_get_attributes;
	wrap->ops.set_attributes = wrap_set_attributes;
}
