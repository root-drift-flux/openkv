#ifndef OKV_TEST_HELPER_H
#define OKV_TEST_HELPER_H

#include <stddef.h>
#include <stdint.h>

#include "mock_io.h"
#include "openkv.h"
#include "openkv_internal.h"

/* Non-fatal check: records the failure, prints file:line, and continues. */
void okv_test_check(int cond, const char *expr, const char *file, int line);
#define OKV_CHECK(cond) okv_test_check((cond) != 0, #cond, __FILE__, __LINE__)

int okv_test_failures(void);
/* Returns 0 when no OKV_CHECK failed, else 1 (and prints a summary line). */
int okv_test_finish(const char *suite_name);

/* mkdtemp under $TMPDIR (fallback /tmp); returns 0 on success, -1 on error. */
int okv_test_temp_dir(char *buf, size_t size);

/* 1-based call index of the n-th occurrence (1-based) of op on path in the
 * mock log, or -1 if not present. path == NULL matches any path. */
long okv_test_log_call_index(const struct okv_mock_io *io,
			     enum okv_mock_op op, const char *path,
			     size_t occurrence);

/* Wrapper around an adapter (e.g. okv_mock_ops(io)) that delegates every op
 * and gives tests control over set_attributes. Pass &wrap->ops to
 * okv_open_with_ops; do not call the wrapper's set_attributes directly. */
enum okv_test_attr_action {
	OKV_TEST_ATTR_DELEGATE = 0,
	OKV_TEST_ATTR_RETURN_STATUS = 1,	 /* return attr_status, no base call */
	OKV_TEST_ATTR_DELEGATE_THEN_STATUS = 2	 /* call base, then attr_status */
};

struct okv_test_io_wrap {
	struct okv_io_ops ops;
	const struct okv_io_ops *base;
	void *base_context;
	enum okv_test_attr_action attr_action;
	enum okv_status attr_status;
};

void okv_test_io_wrap_init(struct okv_test_io_wrap *wrap,
			   const struct okv_io_ops *base,
			   void *base_context);

#endif
